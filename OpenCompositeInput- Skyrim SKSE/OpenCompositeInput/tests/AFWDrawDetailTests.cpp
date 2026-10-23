#define NOMINMAX
#include "../src/AFWDrawObserver.h"
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include <vector>
#include <stdexcept>
#include <string>
#include <memory>
#include "../src/AFWEarlyDepthAudit.h"
using Microsoft::WRL::ComPtr;
static unsigned checks=0,enters=0,exits=0;
static ID3D11DeviceContext* owner=nullptr;
static bool enabled=true;
static std::vector<uint32_t> stack;
static void Check(bool b,const char* why){++checks;if(!b)throw std::runtime_error(why);}
static void HR(HRESULT hr){Check(SUCCEEDED(hr),"D3D operation failed");}
static bool Active(ID3D11DeviceContext* c){return enabled&&c==owner&&c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE;}
static bool Mark(ID3D11DeviceContext*,afw_runtime::Stage s,uint32_t id,bool enter){
    Check(s==afw_runtime::GameDraws&&id>0,"invalid draw stage/id");
    if(enter){stack.push_back(id);++enters;}else{Check(!stack.empty()&&stack.back()==id,"unbalanced draw span");stack.pop_back();++exits;}
    return true;
}
static void STDMETHODCALLTYPE ForwardDI(ID3D11DeviceContext* c,UINT n,UINT start,INT base){
    Check(afw_probe::drawObserverDepth>0,"ObservedDraw replay did not protect nested entry");
    afw_draw_detail::Issue<0>([](auto* ctx,UINT count,UINT s,INT b){ctx->DrawIndexed(count,s,b);},c,n,start,base);
}
int main(int argc,char**argv)try{
    const bool hw=argc>1&&std::string(argv[1])=="--hardware";
    ComPtr<ID3D11Device>d;ComPtr<ID3D11DeviceContext>c;
    HR(D3D11CreateDevice(nullptr,hw?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));owner=c.Get();
    const char source[]=R"(
float4 vs(uint v:SV_VertexID):SV_Position {return float4(v==2?3:-1,v==1?3:-1,.5,1);}
float4 ps():SV_Target {return float4(.25,.5,.75,1);})";
    ComPtr<ID3DBlob>vb,pb;HR(D3DCompile(source,sizeof(source),nullptr,nullptr,nullptr,"vs","vs_5_0",0,0,&vb,nullptr));
    HR(D3DCompile(source,sizeof(source),nullptr,nullptr,nullptr,"ps","ps_5_0",0,0,&pb,nullptr));
    ComPtr<ID3D11VertexShader>vs;ComPtr<ID3D11PixelShader>ps,otherPs;
    HR(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs));HR(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps));
    HR(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&otherPs));
    c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=16;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D>color,staging;HR(d->CreateTexture2D(&td,nullptr,&color));ComPtr<ID3D11RenderTargetView>rt;HR(d->CreateRenderTargetView(color.Get(),nullptr,&rt));
    c->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);D3D11_VIEWPORT vp{0,0,16,16,0,1};c->RSSetViewports(1,&vp);
    const UINT indices[]={0,1,2},ia[]={3,1,0,0,0},da[]={3,1,0,0};
    auto buf=[&](const void* p,UINT bytes,UINT flags,UINT misc){D3D11_BUFFER_DESC b{};b.ByteWidth=bytes;b.BindFlags=flags;b.MiscFlags=misc;D3D11_SUBRESOURCE_DATA init{p,0,0};ComPtr<ID3D11Buffer>v;HR(d->CreateBuffer(&b,&init,&v));return v;};
    auto ib=buf(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER,0),indexed=buf(ia,sizeof(ia),0,D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS),direct=buf(da,sizeof(da),0,D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R32_UINT,0);
    td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;td.BindFlags=0;HR(d->CreateTexture2D(&td,nullptr,&staging));
    const float clear[4]{};c->ClearRenderTargetView(rt.Get(),clear);c->Draw(3,0);
    auto read=[&]{c->CopyResource(staging.Get(),color.Get());D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m));std::vector<float> out(16*16*4);for(UINT y=0;y<16;++y)memcpy(out.data()+y*64,static_cast<char*>(m.pData)+y*m.RowPitch,64*4);c->Unmap(staging.Get(),0);return out;};
    const auto expected=read();Check(expected[0]==.25f,"triangle not rendered");
    // All six fixed-hook forms must forward nested calls with every original
    // argument intact, including base vertex, first instance and buffer offset.
    auto forwarding=[&]<uint32_t Kind>(auto... args){
        unsigned calls=0;
        auto driver=[&](auto* ctx,auto... values){++calls;Check(ctx==c.Get()&&std::tuple(values...)==std::tuple(args...),"nested arguments changed");
            Check(afw_probe::drawObserverDepth>0,"original dispatch unguarded");};
        Check(!afw_draw_detail::ForwardNested<Kind>(driver,c.Get(),args...)&&calls==0,"outer draw was bypassed");
        afw_draw_detail::Issue<Kind>([&](auto* ctx,auto... values){
            Check(afw_draw_detail::ForwardNested<Kind>(driver,ctx,values...),"nested draw not bypassed");
        },c.Get(),args...);
        Check(calls==1&&!afw_probe::drawObserverDepth,"unbalanced or repeated original dispatch");
    };
    forwarding.operator()<0>(3u,2u,-1);forwarding.operator()<1>(3u,4u);
    forwarding.operator()<2>(3u,2u,5u,-2,1u);forwarding.operator()<3>(3u,2u,4u,1u);
    forwarding.operator()<4>(indexed.Get(),4u);forwarding.operator()<5>(direct.Get(),8u);
    try{afw_draw_detail::Issue<1>([](auto*,UINT,UINT){throw std::runtime_error("test");},c.Get(),3u,0u);}catch(const std::runtime_error&){}
    Check(!afw_probe::drawObserverDepth,"exception leaked dispatch guard");
    afw_render_detail::mark=Mark;afw_draw_detail::active=Active;
    auto issue=[&](unsigned kind){
        c->ClearRenderTargetView(rt.Get(),clear);
        switch(kind){
        case 0:afw_draw_detail::Issue<0>([](auto*ctx,UINT n,UINT s,INT b){ctx->DrawIndexed(n,s,b);},c.Get(),3u,0u,0);break;
        case 1:afw_draw_detail::Issue<1>([](auto*ctx,UINT n,UINT s){ctx->Draw(n,s);},c.Get(),3u,0u);break;
        case 2:afw_draw_detail::Issue<2>([](auto*ctx,UINT n,UINT i,UINT s,INT b,UINT f){ctx->DrawIndexedInstanced(n,i,s,b,f);},c.Get(),3u,1u,0u,0,0u);break;
        case 3:afw_draw_detail::Issue<3>([](auto*ctx,UINT n,UINT i,UINT s,UINT f){ctx->DrawInstanced(n,i,s,f);},c.Get(),3u,1u,0u,0u);break;
        case 4:afw_draw_detail::Issue<4>([](auto*ctx,auto*a,UINT o){ctx->DrawIndexedInstancedIndirect(a,o);},c.Get(),indexed.Get(),0u);break;
        case 5:afw_draw_detail::Issue<5>([](auto*ctx,auto*a,UINT o){ctx->DrawInstancedIndirect(a,o);},c.Get(),direct.Get(),0u);break;
        }
        Check(read()==expected,"instrumentation changed draw output");
    };
    for(unsigned kind=0;kind<6;++kind)issue(kind);
    Check(enters==6&&exits==6&&afw_draw_detail::catalog.Events()==6,"six draw APIs not counted once");
    afw_probe::ObservedDraw replay;replay.kind=afw_probe::ObservedDraw::Kind::Indexed;replay.original=reinterpret_cast<uintptr_t>(ForwardDI);replay.count=3;
    replay.Replay(c.Get());Check(enters==7&&exits==7,"nested forwarding duplicated draw");
    enabled=false;issue(1);Check(enters==7&&afw_draw_detail::catalog.Events()==7,"ordinary draw profiled");enabled=true;
    {afw_draw_detail::Scope foreign(nullptr,1,3,1);}Check(enters==7,"foreign context profiled");
    ComPtr<ID3D11DeviceContext>deferred;HR(d->CreateDeferredContext(0,&deferred));
    {afw_draw_detail::Scope foreign(deferred.Get(),1,3,1);}Check(enters==7,"deferred context profiled");
    c->PSSetShader(otherPs.Get(),nullptr,0);issue(1);Check(afw_draw_detail::catalog.Draws()==7,"distinct shader objects aliased");
    // Null PS is a meaningful depth-only identity, not a missing catalog entry.
    c->PSSetShader(nullptr,nullptr,0);{afw_draw_detail::Scope emptyPs(c.Get(),1,0,1);}
    bool foundNull=false;uint64_t calls=0,indirect=0;
    afw_draw_detail::catalog.Emit([](auto,const auto&){},[&](auto,const auto& x){calls+=x.calls;indirect+=x.indirect;foundNull|=x.key.objects[1]==0;});
    Check(foundNull&&calls==9&&indirect==2&&enters==9&&exits==9&&stack.empty()&&afw_draw_detail::nesting==0,"catalog/marker conservation");
    Check(afw_draw_detail::catalog.Failures()==0,"collector failure");
    // V85 metadata must distinguish views, MRTs, raster state and pass context
    // without changing any actual GPU state. Use heap storage (large catalogs).
    afw_engine::TagDepthShader(vs.Get(),vb->GetBufferPointer(),vb->GetBufferSize());
    afw_engine::TagDepthShader(ps.Get(),pb->GetBufferPointer(),pb->GetBufferSize());
    const auto fingerprint=afw_engine::ReadDepthShader(ps.Get());
    Check(fingerprint.hash&&fingerprint.bytes==pb->GetBufferSize(),"graphics bytecode identity missing");
    Check(!afw_engine::ReadDepthShader(otherPs.Get()).hash,"untagged shader invented identity");
    auto resources=std::make_unique<afw_copy_ledger::Catalog>();
    auto audit=std::make_unique<afw_post_draw::Catalog>(*resources);
    D3D11_TEXTURE2D_DESC inputDesc{};inputDesc.Width=inputDesc.Height=32;inputDesc.MipLevels=2;inputDesc.ArraySize=inputDesc.SampleDesc.Count=1;
    inputDesc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;inputDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D>input;HR(d->CreateTexture2D(&inputDesc,nullptr,&input));
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=inputDesc.Format;sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;
    ComPtr<ID3D11ShaderResourceView>mip0,mip1;HR(d->CreateShaderResourceView(input.Get(),&sv,&mip0));sv.Texture2D.MostDetailedMip=1;HR(d->CreateShaderResourceView(input.Get(),&sv,&mip1));
    c->PSSetShader(ps.Get(),nullptr,0);c->PSSetShaderResources(127,1,mip0.GetAddressOf());
    const auto resource=resources->ResourceId(input.Get());
    audit->BeginFrame();audit->BindFrame(100,0);
    afw_post_draw::method=[]()->uint32_t{return 6;};
    audit->Capture(c.Get(),1,0,6);audit->Mark(afw_runtime::GameDraws,1);
    audit->Capture(c.Get(),1,0,6);audit->Mark(afw_runtime::GameDraws,1);
    Check(audit->States()==1,"identical post state was not deduplicated");
    c->PSSetShaderResources(127,1,mip1.GetAddressOf());audit->Capture(c.Get(),1,0,6);audit->Mark(afw_runtime::GameDraws,1);
    Check(audit->States()==2,"SRV mip identity was conflated");
    D3D11_VIEWPORT secondVp=vp;secondVp.Width=15;c->RSSetViewports(1,&secondVp);
    audit->Capture(c.Get(),1,0,6);audit->Mark(afw_runtime::GameDraws,1);Check(audit->States()==3,"viewport change was conflated");c->RSSetViewports(1,&vp);
    ComPtr<ID3D11Texture2D>mrt;inputDesc.Width=inputDesc.Height=16;inputDesc.MipLevels=1;inputDesc.BindFlags=D3D11_BIND_RENDER_TARGET;
    HR(d->CreateTexture2D(&inputDesc,nullptr,&mrt));ComPtr<ID3D11RenderTargetView>mrtView;HR(d->CreateRenderTargetView(mrt.Get(),nullptr,&mrtView));
    ID3D11RenderTargetView* outputs[]={rt.Get(),mrtView.Get()};c->OMSetRenderTargets(2,outputs,nullptr);
    audit->Capture(c.Get(),1,0,6);audit->Mark(afw_runtime::GameDraws,1);Check(audit->States()==4,"MRT1 change was conflated");
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;sd.ComparisonFunc=D3D11_COMPARISON_NEVER;sd.MaxAnisotropy=1;
    ComPtr<ID3D11SamplerState>sampler;HR(d->CreateSamplerState(&sd,&sampler));c->PSSetSamplers(15,1,sampler.GetAddressOf());
    audit->Capture(c.Get(),1,0,6);audit->Mark(afw_runtime::GameDraws,1);Check(audit->States()==5,"sampler change was conflated");
    afw_post_draw::method=[]()->uint32_t{return 7;};
    audit->Capture(c.Get(),1,0,6);audit->Mark(afw_runtime::GameDraws,1);Check(audit->States()==6,"named method change was conflated");
    audit->Mark(afw_runtime::GameOtherCompute,42);audit->Mark(afw_runtime::GameTransfers,1024);
    audit->Capture(c.Get(),1,0,9);audit->Mark(afw_runtime::GameDraws,1);
    audit->Capture(c.Get(),1,4,6);audit->Mark(afw_runtime::GameDraws,1);
    Check(audit->Events()==9&&audit->Calls()==7,"large/indirect draw inherited a small-draw state");
    audit->EndFrame();bool highSlot=false,mrtSlot=false;uint32_t eventCount=0;
    audit->Emit([&](auto,const auto& r){highSlot|=r.state.reads[127].resource==resource; mrtSlot|=r.state.colors[1].resource!=0;},
        [&](auto,const auto& f){Check(f.sequence==100&&f.eye==0&&f.events==9,"trace frame identity mismatch");},
        [&](auto,const auto& e){Check(e.frame==1&&e.ordinal==++eventCount,"trace order mismatch");});
    Check(highSlot&&mrtSlot&&audit->Failures()==0,"bound-view metadata incomplete");
    // Metadata only: get-state queries must leave output pixel-identical.
    c->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);c->ClearRenderTargetView(rt.Get(),clear);c->Draw(3,0);
    Check(read()==expected,"post audit changed pipeline state");
    for(unsigned i=0;i<1025;++i){secondVp.TopLeftX=float(i+1);c->RSSetViewports(1,&secondVp);audit->Capture(c.Get(),1,0,6);}
    Check(audit->States()==1024&&audit->Failures()>0,"bounded state overflow not reported");
    const char readSource[]="Texture2D<float4> tex:register(t127);SamplerState samp:register(s15);float4 main():SV_Target{return tex.SampleLevel(samp,float2(.5,.5),0);}";
    ComPtr<ID3DBlob>readBlob;HR(D3DCompile(readSource,sizeof(readSource),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&readBlob,nullptr));
    ComPtr<ID3D11PixelShader>readPs;HR(d->CreatePixelShader(readBlob->GetBufferPointer(),readBlob->GetBufferSize(),nullptr,&readPs));
    afw_post_draw::TagUsage(readPs.Get(),readBlob->GetBufferPointer(),readBlob->GetBufferSize());
    const auto usage=afw_post_draw::ReadUsage(readPs.Get());
    Check(usage.known&&usage.reads[3]==0x80000000&&usage.samplers==0x8000&&!usage.otherWrites,"reflection lost high declared slots");
    afw_post_draw::TagUsage(ps.Get(),pb->GetBufferPointer(),pb->GetBufferSize());
    const auto emptyUsage=afw_post_draw::ReadUsage(ps.Get());Check(emptyUsage.known&&!emptyUsage.reads[3]&&!emptyUsage.samplers,"unused slots invented dependencies");
    audit=std::make_unique<afw_post_draw::Catalog>(*resources);audit->Capture(c.Get(),1,0,6);
    audit->Emit([&](auto,const auto& r){Check(!r.state.reads[127].resource&&!r.state.samplerMask,"stale unused slots retained");},[](auto,const auto&){},[](auto,const auto&){});
    afw_post_draw::method=nullptr;
    afw_render_detail::mark=nullptr;afw_draw_detail::active=nullptr;c->ClearState();
    ComPtr<ID3D11InfoQueue>q;HR(d.As(&q));
    for(UINT64 i=0;i<q->GetNumStoredMessages();++i){SIZE_T n=0;HR(q->GetMessage(i,nullptr,&n));std::vector<char>b(n);auto*m=reinterpret_cast<D3D11_MESSAGE*>(b.data());HR(q->GetMessage(i,m,&n));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS draw detail checks="<<checks<<" events="<<calls<<" identities="<<afw_draw_detail::catalog.Draws()<<" hardware="<<hw<<" debug=1\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
