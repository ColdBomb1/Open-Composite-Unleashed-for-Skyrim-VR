#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactInactiveInputs.h"
using afw_compact_trial::Program;
using afw_compact_trial::InactiveMaterialInput;
using afw_compact_trial::InactiveMaterialLease;
using afw_compact_trial::UploadReader;
using afw_compact_trial::Binary;
using afw_compact_trial::JSON;
using BufferBytes=afw_compact_trial::Bytes;
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp manifest report");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");Ptr<ID3D11DeviceContext1> c1;HR(c.As(&c1),"context1");
    JSON manifest;std::ifstream(argv[2])>>manifest;
    auto load=[&](const char* id){Program p;for(const auto& row:manifest.at("programs"))if(row.at("original").at("sha256")==id){
        p.original=Binary(row.at("original"));for(unsigned e=0;e<2;++e)p.cameras[e].bytes=Binary(row.at("cameras")[e]);return p;}
        throw std::runtime_error("missing test program");};
    auto water=load(InactiveMaterialInput::Water);InactiveMaterialInput w;
    Check(w.Prepare(water),"actual water shader contract");
    std::vector<std::pair<Program,const char*>> programs{{water,InactiveMaterialInput::Water}};
    std::vector<std::pair<InactiveMaterialInput,const char*>> lightingRules;
    for(const auto& contract:afw_compact_trial::LightingInputContracts){
        auto program=load(contract.native);InactiveMaterialInput rule;
        Check(rule.Prepare(program),"actual original and both camera lighting contracts");
        lightingRules.emplace_back(rule,contract.native);programs.emplace_back(std::move(program),contract.native);
    }
    JSON cases=JSON::array();unsigned negatives=0;
    const char* currentShader=InactiveMaterialInput::Water;
    BufferBytes bytes(2048);D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(bytes.size());bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"CB");
    UploadReader reader=[&](auto* buffer)->const BufferBytes*{return buffer==cb.Get()?&bytes:nullptr;};
    auto set=[&](UINT offset,auto value){memcpy(bytes.data()+offset,&value,4);c->UpdateSubresource(cb.Get(),0,nullptr,bytes.data(),0,0);};
    auto check=[&](const InactiveMaterialInput& rule,const char* name,bool expected,bool available=true){
        JSON proof;Check(rule.Evaluate(c.Get(),reader,proof)==expected,name);Check(proof["available"]==available,"availability");
        cases.push_back({{"case",name},{"program",currentShader},{"proof",proof}});};
    for(UINT first:{0u,16u}){
        currentShader=InactiveMaterialInput::Water;
        UINT count=32;c1->PSSetConstantBuffers1(6,1,cb.GetAddressOf(),&first,&count);
        const UINT base=first*16;
        set(base+420,0.f);set(base+488,1u);check(w,"dry flowmap",true);
        set(base+420,1.f);check(w,"rain active",false);++negatives;
        set(base+488,0u);check(w,"rain ripple disabled",true);
        set(base+420,std::numeric_limits<float>::quiet_NaN());check(w,"nonfinite rain",false,false);++negatives;
        set(base+420,1.f);set(base+488,1u);
        count=16;c1->PSSetConstantBuffers1(6,1,cb.GetAddressOf(),&first,&count);
        check(w,"range excludes feature fields",false,false);++negatives;
        count=32;c1->PSSetConstantBuffers1(4,1,cb.GetAddressOf(),&first,&count);
        for(const auto& [rule,id]:lightingRules){
            currentShader=id;
            set(base+4,0u);check(rule,"ordinary material",true);
            set(base+4,0x02000000u);check(rule,"emissive material",false);++negatives;
            set(base+4,0xc200ffffu);check(rule,"emissive masked descriptor",false);++negatives;
            set(base+4,0x03000000u);check(rule,"other material technique",true);
        }
    }
    JSON proof;Check(!w.Evaluate(c.Get(),[](auto*)->const BufferBytes*{return nullptr;},proof)&&!proof["available"],"missing CPU shadow");++negatives;
    c->ClearState();currentShader=InactiveMaterialInput::Water;check(w,"unbound feature CB",false,false);++negatives;
    for(const auto& [rule,id]:lightingRules){
        currentShader=id;check(rule,"unbound descriptor CB",false,false);++negatives;
    }
    InactiveMaterialInput bad;
    c->PSSetConstantBuffers(4,1,cb.GetAddressOf());c->PSSetConstantBuffers(6,1,cb.GetAddressOf());
    set(4,0u);set(420,0.f);set(488,0u);
    for(const auto& [program,id]:programs){
        auto altered=program;altered.original.back()^=1;
        Check(!bad.Prepare(altered),"changed native executable rejected");++negatives;
        for(unsigned eye=0;eye<2;++eye){altered=program;altered.cameras[eye].bytes.back()^=1;
            Check(!bad.Prepare(altered),"changed camera executable rejected");++negatives;}
        altered=program;altered.cameras=(id==InactiveMaterialInput::Water?programs[1].first:water).cameras;
        Check(!bad.Prepare(altered),"borrowed camera executable rejected");++negatives;
        Check(bad.Prepare(program)&&!bad.Prepare(altered),"failed prepare clears previous contract");
        Check(!bad.Evaluate(c.Get(),reader,proof)&&!proof["available"],"failed prepare cannot retain proof");++negatives;
    }
    unsigned nativeCases=0,nativeContracts=0;
    const char* nativeShaders[]{InactiveMaterialInput::Lighting,InactiveMaterialInput::LightingSkinned,
        "224441eabc2fc0566fb297266926268cee6ea50b6e52431e294b3d01db6c85d7",
        "0a9f91a2ba5456614f4815a9934705a16ecf922fb9ddac2482d178de7ade046a",
        "ce1a9a6032ca7350629a6d692d24d9b826147b84b8897c60dc7d8c2117a16f4e",
        "7d6c80fcb2fddf487584af0379fb0af585b23fdd8df5a7e1b85dc917e8483fd9"};
    for(const auto* id:nativeShaders)for(UINT slot:{6u,11u}){
        auto p=load(id);InactiveMaterialInput rule;
        const bool supported=slot==6?(std::string(id)==InactiveMaterialInput::Lighting||std::string(id)==InactiveMaterialInput::LightingSkinned):std::string(id)!=InactiveMaterialInput::Lighting;
        Check(rule.PrepareNative(p.original,slot)==supported,"exact native material recipe selection");
        if(!supported)continue;++nativeContracts;
        for(UINT first:{0u,16u}){
            UINT count=16;c1->PSSetConstantBuffers1(4,1,cb.GetAddressOf(),&first,&count);
            set(first*16+4,0u);Check(rule.Evaluate(c.Get(),reader,proof)&&proof["available"],"native branch disabled");
            set(first*16+4,slot==6?0x02000000u:0x00400000u);Check(!rule.Evaluate(c.Get(),reader,proof)&&proof["available"],"native branch active rejected");
            Check(!rule.Evaluate(c.Get(),[](auto*)->const BufferBytes*{return nullptr;},proof)&&!proof["available"],"missing native descriptor rejected");
            nativeCases+=3;
        }
        auto altered=p.original;altered.back()^=1;Check(!rule.PrepareNative(altered,slot)&&!rule.Evaluate(c.Get(),reader,proof),"mutated native shader clears proof");++nativeCases;
    }
    unsigned unqualified=0;
    for(const auto& row:manifest.at("programs")){
        if(row.at("stage")!=1)continue;
        const std::string id=row.at("original").at("sha256");
        if(std::any_of(programs.begin(),programs.end(),[&](const auto& p){return id==p.second;}))continue;
        Check(!bad.Prepare(load(id.c_str())),"unreviewed pixel shader remains unqualified");++unqualified;++negatives;
    }
    // Scoped nulling must remove the native dependency without changing the
    // independently mapped SSR slot, and restore both on an early return.
    D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=4;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    Ptr<ID3D11Texture2D> image;HR(d->CreateTexture2D(&td,nullptr,&image),"alias texture");
    Ptr<ID3D11ShaderResourceView> view;HR(d->CreateShaderResourceView(image.Get(),nullptr,&view),"alias view");
    c->PSSetShaderResources(6,1,view.GetAddressOf());c->PSSetShaderResources(10,1,view.GetAddressOf());
    [&](){InactiveMaterialLease lease;lease.Begin(c.Get());Ptr<ID3D11ShaderResourceView> a,b;
        c->PSGetShaderResources(6,1,&a);c->PSGetShaderResources(10,1,&b);Check(!a&&b==view,"only inactive slot unbound");}();
    Ptr<ID3D11ShaderResourceView> restored;c->PSGetShaderResources(6,1,&restored);Check(restored==view,"native binding restored on scope exit");
    c->PSSetShaderResources(11,1,view.GetAddressOf());
    {InactiveMaterialLease lease;lease.Begin(c.Get(),11);Ptr<ID3D11ShaderResourceView> a,b;c->PSGetShaderResources(11,1,&a);c->PSGetShaderResources(6,1,&b);
        Check(!a&&b==view,"slot11 lease preserves slot6");}
    c->PSGetShaderResources(11,1,&restored);Check(restored==view,"slot11 native binding restored");
    // V302 stopped on this real local-player shader. Exercise the renderer's
    // pruning decision, not just Evaluate(false): live/unproven inputs survive.
    auto player=load("ce1a9a6032ca7350629a6d692d24d9b826147b84b8897c60dc7d8c2117a16f4e");
    InactiveMaterialInput playerRule;Check(playerRule.PrepareNative(player.original,11),"V302 player rule");
    c->PSSetConstantBuffers(4,1,cb.GetAddressOf());set(4,0x00400000u);
    {
        InactiveMaterialLease lease;
        Check(!lease.TryBegin(c.Get(),11,playerRule,reader,proof)&&proof["available"],"active player branch retained");
        c->PSGetShaderResources(11,1,&restored);Check(restored==view,"active input remains bound");
        Check(!lease.TryBegin(c.Get(),11,playerRule,[](auto*)->const BufferBytes*{return nullptr;},proof)&&!proof["available"],"unreadable player branch retained");
        c->PSGetShaderResources(11,1,&restored);Check(restored==view,"unproven input remains bound");
        set(4,0u);Check(lease.TryBegin(c.Get(),11,playerRule,reader,proof),"inactive player branch pruned");
        c->PSGetShaderResources(11,1,&restored);Check(!restored,"proven inactive input removed");
    }
    c->PSGetShaderResources(11,1,&restored);Check(restored==view,"optional pruning restores input");
    c->ClearState();const auto warnings=info->GetNumStoredMessagesAllowedByRetrievalFilter();Check(warnings==0,"D3D debug clean");
    JSON result={{"passed",true},{"debugWarnings",warnings},{"actualShaderContracts",programs.size()},{"nativeAliasContracts",nativeContracts},{"nativeAliasCases",nativeCases},{"unqualifiedShaders",unqualified},{"negativeCases",negatives},
        {"currentDrawCases",cases},{"bindingStateRestored",true},{"optionalPruningCases",4},{"wholeMaterialPixelComparison",false}};
    std::ofstream(argv[3])<<result.dump(2);std::cout<<"inactive material inputs passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
