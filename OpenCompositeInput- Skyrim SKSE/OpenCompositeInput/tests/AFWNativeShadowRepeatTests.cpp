#include "AFWCompactFeatureFixture.h"
#include "../src/AFWImageComparison.h"
#include "../src/AFWShadowRepeatProbe.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
#include "AFWShadowWriterAudit.h"

// Execute the captured, unmodified shadow shaders repeatedly against identical
// immutable depth and exact captured constants. This measures native variation;
// it does not authorize a tolerance for the companion renderer.
int main(int argc,char** argv)try{
    Check(argc==4||argc==5,"usage: hardware|warp job report [nativeSourceForWriterAudit]");bool warp=std::string(argv[1])=="warp";
    auto job=JSON::parse(Read(argv[2]));
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    if(argc==5){auto report=ShadowWriterAudit(d.Get(),c.Get(),job,argv[4]);unsigned warnings=0;
        for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> data(n);
            auto message=reinterpret_cast<D3D11_MESSAGE*>(data.data());queue->GetMessage(i,message,&n);
            if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<message->pDescription<<'\n';}}
        report["debugWarnings"]=warnings;std::ofstream(argv[3])<<report.dump(2);Check(!warnings,"writer audit D3D warnings");return 0;}
    const UINT width=job.at("width"),height=job.at("height");
    std::vector<uint32_t> depth(size_t(width)*height);
    for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){
        const UINT lx=x%(width/2);float z=.997f+float((lx/31+y/37)%5)*.00045f;
        if((lx/109+y/113)%3==0)z=.975f+float((lx+y)%13)*.0003f;
        depth[size_t(y)*width+x]=uint32_t(std::round(z*16777215.f));
    }
    D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{depth.data(),width*4,0};Ptr<ID3D11Texture2D> input;
    HR(d->CreateTexture2D(&td,&init,&input),"depth");
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;Ptr<ID3D11ShaderResourceView> srv;
    HR(d->CreateShaderResourceView(input.Get(),&sv,&srv),"depth view");
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_BORDER;sd.MaxLOD=D3D11_FLOAT32_MAX;sd.MaxAnisotropy=1;
    std::fill(std::begin(sd.BorderColor),std::end(sd.BorderColor),1.f);Ptr<ID3D11SamplerState> sampler;
    HR(d->CreateSamplerState(&sd,&sampler),"sampler");
    struct Command {Ptr<ID3D11ComputeShader> shader;std::vector<std::pair<UINT,Ptr<ID3D11Buffer>>> constants;std::array<UINT,3> groups;};
    std::vector<Command> commands;
    for(auto& row:job.at("commands")){
        Command cmd;auto code=Read(row.at("path").get<std::string>());afw_compact_shader::Digest digest{};
        Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(code.data()),code.size()},digest)&&
            afw_compact_shader::Hex(digest)==row.at("sha256").get<std::string>(),"native shader identity");
        HR(d->CreateComputeShader(code.data(),code.size(),nullptr,&cmd.shader),"native shader");cmd.groups=row.at("groups");
        for(auto& constant:row.at("constants")){
            auto data=Read(constant.at("path").get<std::string>());
            Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(data.data()),data.size()},digest)&&
                afw_compact_shader::Hex(digest)==constant.at("sha256").get<std::string>(),"constant identity");
            D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(data.size());bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.Usage=D3D11_USAGE_IMMUTABLE;
            D3D11_SUBRESOURCE_DATA initial{data.data()};Ptr<ID3D11Buffer> buffer;
            HR(d->CreateBuffer(&bd,&initial,&buffer),"captured constants");cmd.constants.emplace_back(constant.at("slot"),buffer);
        }
        commands.push_back(cmd);
    }
    auto reference=Tex(d.Get(),width,height,1,nullptr,DXGI_FORMAT_R8_UNORM);
    auto repeat=Tex(d.Get(),width,height,1,nullptr,DXGI_FORMAT_R8_UNORM);
    auto run=[&](Texture& target){c->ClearState();const float white[4]{1,1,1,1};c->ClearUnorderedAccessViewFloat(target.uavs[0].Get(),white);
        auto source=srv.Get();auto output=target.uavs[0].Get();auto s=sampler.Get();
        c->CSSetShaderResources(0,1,&source);c->CSSetUnorderedAccessViews(0,1,&output,nullptr);c->CSSetSamplers(0,1,&s);
        for(auto& cmd:commands){c->CSSetShader(cmd.shader.Get(),nullptr,0);for(auto& [slot,b]:cmd.constants){auto p=b.Get();c->CSSetConstantBuffers(slot,1,&p);}
            c->Dispatch(cmd.groups[0],cmd.groups[1],cmd.groups[2]);}c->ClearState();};
    run(reference);JSON comparisons=JSON::array();
    for(unsigned i=0;i<6;++i){run(repeat);auto r=afw_native_mirror::ImageComparison::Compare(c.Get(),reference.texture.Get(),repeat.texture.Get());
        Check(r.at("available"),"comparison");r.erase("changedPixelsPerTile16x16");r.erase("examples");comparisons.push_back(r);}
    // Exercise the live probe with real captured DXBC. Its three executions
    // retain the same native input, shader, samplers and constant bindings.
    td.Usage=D3D11_USAGE_DEFAULT;Ptr<ID3D11Texture2D> mutableDepth;Ptr<ID3D11ShaderResourceView> mutableView;
    HR(d->CreateTexture2D(&td,&init,&mutableDepth),"probe depth");HR(d->CreateShaderResourceView(mutableDepth.Get(),&sv,&mutableView),"probe depth view");
    afw_compact_resources::Map map;std::vector<afw_compact_resources::Allocation> allocations;
    for(auto t:{mutableDepth.Get(),repeat.texture.Get()}){afw_compact_resources::Allocation a;a.native=t;t->GetDesc(&a.rule.native);
        a.rule.compact=a.rule.native;a.rule.storage=afw_compact_work::Storage::IndependentNative;
        a.rule.key={afw_compact_targets::Kind::Provider,UINT(allocations.size())};allocations.push_back(a);}
    Check(map.Prepare(d.Get(),1,allocations),"probe map");
    for(auto& a:allocations)c->CopyResource(map.Texture(a.native),a.native);
    auto& cmd=commands.front();c->CSSetShader(cmd.shader.Get(),nullptr,0);auto depthView=mutableView.Get();auto target=repeat.uavs[0].Get();auto point=sampler.Get();
    c->CSSetShaderResources(0,1,&depthView);c->CSSetUnorderedAccessViews(0,1,&target,nullptr);c->CSSetSamplers(0,1,&point);
    for(auto& [slot,b]:cmd.constants){auto p=b.Get();c->CSSetConstantBuffers(slot,1,&p);}
    JSON state={{"cs",{{"sha256",job.at("commands").at(0).at("sha256")}}}},command={{"kind","Dispatch"},{"groups",cmd.groups}};
    afw_native_mirror::ShadowRepeatProbe probe;Check(probe.Begin(c.Get(),map,state,command),"live probe begins");
    Ptr<ID3D11UnorderedAccessView> restored;c->CSGetUnorderedAccessViews(0,1,&restored);Check(restored==repeat.uavs[0],"probe restores native UAV");
    c->Dispatch(cmd.groups[0],cmd.groups[1],cmd.groups[2]);auto live=probe.Finish(c.Get());
    Check(live["inputComparisons"]["depth"]["changedBytes"]==0&&live["inputComparisons"]["outputBefore"]["changedBytes"]==0,"live probe verifies identical inputs");
    // Deliberately contaminate one companion depth texel, never the native one.
    // The probe must distinguish this from variation within the native shader.
    D3D11_BOX one{0,0,0,1,1,1};uint32_t bad=0;c->UpdateSubresource(map.Texture(mutableDepth.Get()),0,&one,&bad,4,4);
    Check(probe.Begin(c.Get(),map,state,command),"negative probe begins");c->Dispatch(cmd.groups[0],cmd.groups[1],cmd.groups[2]);
    auto negative=probe.Finish(c.Get());Check(negative["inputComparisons"]["depth"]["changedPixels"]==1,"companion input error localized");
    c->ClearState();
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&n),"debug message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"unmodifiedNativeShader",true},{"immutableIdenticalInputs",true},
        {"proceduralDepth",true},{"commands",commands.size()},{"comparisons",comparisons},{"debugWarnings",0},
        {"liveProbePreservesBindings",true},{"liveProbe",live},{"companionInputErrorDetected",true}};
    std::ofstream(argv[3])<<report.dump(2)<<'\n';report.erase("liveProbe");std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
