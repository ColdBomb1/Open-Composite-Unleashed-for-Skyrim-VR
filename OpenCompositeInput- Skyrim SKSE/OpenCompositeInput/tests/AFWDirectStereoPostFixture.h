#pragma once
#include "../src/AFWDirectStereoPost.h"

static std::array<unsigned,2> PostTests(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Query* query){
    Includes inc;
    auto vertex=Compile(inc,"float4 main(uint id:SV_VertexID):SV_Position{return float4((id==1?3:-1),(id==2?3:-1),0,1);}",-1,{},"vs_5_0");
    auto pixel=Compile(inc,R"(
Texture2D<float4> source:register(t0);
float4 main(float4 p:SV_Position):SV_Target{
float4 v=source.Load(int3(p.xy,0));return float4(v.x,ddx(p.x),ddy(p.y),.4);})",-1,{},"ps_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    HR(d->CreateVertexShader(vertex->GetBufferPointer(),vertex->GetBufferSize(),nullptr,&vs),"post VS");
    HR(d->CreatePixelShader(pixel->GetBufferPointer(),pixel->GetBufferSize(),nullptr,&ps),"post PS");
    afw_direct_post::NotePixel(ps.Get(),pixel->GetBufferPointer(),pixel->GetBufferSize());
    afw_compact_shader::Digest actual{},expected{};UINT bytes=sizeof(actual);
    HR(ps->GetPrivateData(afw_direct_post::PixelIdentity,&bytes,actual.data()),"PS creation digest");
    Check(afw_compact_shader::Hash(Bytes(pixel.Get()),expected)&&actual==expected,"PS identity exact SHA256");
    c->ClearState();c->PSSetShader(ps.Get(),nullptr,0);Check(!afw_direct_post::Find(c),"unknown PS retained");
    unsigned cases=0,admission=1;uint64_t nativeInvocations=0,reducedInvocations=0;
    for(auto name:{"hdr_color","hdr_luminance","hdr_reduce","hdr_adapt","ui_composite"}){
        Check(!afw_direct_post::Allowed(name),"shared exposure and UI retained");++admission;}
    afw_direct_post::RasterHalf raster;
    for(UINT width:{346u,347u})for(unsigned scissor=0;scissor<3;++scissor)for(unsigned blend=0;blend<2;++blend){
        const UINT height=109;std::vector<F4> pixels(size_t(width)*height);
        for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x)pixels[size_t(y)*width+x]={float(x)/width,0,0,1};
        auto input=Tex(d,width,height,1,&pixels),out=Tex(d,width,height,1);
        Ptr<ID3D11RenderTargetView> rt;HR(d->CreateRenderTargetView(out.texture.Get(),nullptr,&rt),"post RTV");
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;rd.ScissorEnable=scissor!=0;
        Ptr<ID3D11RasterizerState> rs;HR(d->CreateRasterizerState(&rd,&rs),"post raster");
        D3D11_BLEND_DESC bd{};auto& b=bd.RenderTarget[0];b.RenderTargetWriteMask=15;b.BlendEnable=blend;
        b.SrcBlend=D3D11_BLEND_SRC_ALPHA;b.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;b.BlendOp=D3D11_BLEND_OP_ADD;
        b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlendAlpha=D3D11_BLEND_ZERO;b.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        Ptr<ID3D11BlendState> bs;HR(d->CreateBlendState(&bd,&bs),"post blend");
        const D3D11_RECT rect{LONG(scissor==2?width/2+15:7),5,LONG(width-9),LONG(height-3)};
        const D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};const F4 clear{.125f,.25f,.5f,1};
        auto bind=[&]{c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
            c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->RSSetState(rs.Get());
            c->RSSetViewports(1,&vp);c->RSSetScissorRects(1,&rect);c->OMSetBlendState(bs.Get(),nullptr,~0u);
            c->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);c->PSSetShaderResources(0,1,input.srv.GetAddressOf());
            c->ClearRenderTargetView(rt.Get(),reinterpret_cast<const float*>(&clear));};
        bind();c->Begin(query);c->Draw(3,0);c->End(query);const auto native=ReadStats(c,query);
        const auto reference=Readback(d,c,out);
        for(unsigned eye=0;eye<2;++eye){
            bind();bool prepared=false;Check(raster.Prepare(c,prepared),"prepare original raster");
            if(cases==0){
                bool again=false;Check(raster.Prepare(c,again)&&!again,"post cache reused");
                Check(!raster.Begin(c,2,width,height),"invalid eye retains native");++admission;
                Check(!raster.Begin(c,0,width+1,height),"viewport mismatch retains native");++admission;
                Ptr<ID3D11Predicate> predicate;D3D11_QUERY_DESC pd{D3D11_QUERY_OCCLUSION_PREDICATE,0};
                HR(d->CreatePredicate(&pd,&predicate),"post predicate");c->Begin(predicate.Get());c->End(predicate.Get());c->Flush();
                BOOL pred=FALSE;while(c->GetData(predicate.Get(),&pred,sizeof(pred),0)==S_FALSE)SwitchToThread();
                c->SetPredication(predicate.Get(),FALSE);Check(!raster.Begin(c,0,width,height),"predicated draw retained");++admission;c->SetPredication(nullptr,FALSE);
            }
            Check(raster.Begin(c,eye,width,height),"select post raster half");
            Check(!raster.Begin(c,eye,width,height),"nested post scope refused");
            c->Begin(query);c->Draw(3,0);c->End(query);raster.End();const auto reduced=ReadStats(c,query);
            Check(reduced.PSInvocations<=native.PSInvocations,"post PS work does not grow");
            nativeInvocations+=native.PSInvocations;reducedInvocations+=reduced.PSInvocations;
            Ptr<ID3D11RasterizerState> oldRS;Ptr<ID3D11VertexShader> oldVS;Ptr<ID3D11PixelShader> oldPS;
            Ptr<ID3D11BlendState> oldBlend;Ptr<ID3D11RenderTargetView> oldRT;Ptr<ID3D11ShaderResourceView> oldSRV;
            c->RSGetState(&oldRS);c->VSGetShader(&oldVS,nullptr,nullptr);c->PSGetShader(&oldPS,nullptr,nullptr);
            c->OMGetBlendState(&oldBlend,nullptr,nullptr);c->OMGetRenderTargets(1,&oldRT,nullptr);c->PSGetShaderResources(0,1,&oldSRV);
            D3D11_VIEWPORT restoredVP{};D3D11_RECT restoredSC{};UINT n=1;c->RSGetViewports(&n,&restoredVP);Check(n==1,"one viewport");
            n=1;c->RSGetScissorRects(&n,&restoredSC);
            Check(oldRS==rs&&oldVS==vs&&oldPS==ps&&oldBlend==bs&&oldRT==rt&&oldSRV==input.srv&&n==1&&
                !memcmp(&vp,&restoredVP,sizeof(vp))&&!memcmp(&rect,&restoredSC,sizeof(rect)),"post state completely restored");
            if(cases==0){
                // Registered target identity, not dimensions, is admission.
                std::array<uint8_t,0x4000> renderer{};auto* ip=input.texture.Get();auto* op=out.texture.Get();
                memcpy(renderer.data()+0xa60+41*0x30,&ip,sizeof(ip));memcpy(renderer.data()+0xa60+114*0x30,&op,sizeof(op));
                const auto* contract=afw_compact_trial::FindPostContract("fullscreen_vr");UINT w=0,h=0;
                Check(afw_direct_post::Attachments(c,renderer.data(),*contract,w,h)&&w==width&&h==height,"registered post pair accepted");++admission;
                memset(renderer.data()+0xa60+114*0x30,0,sizeof(op));
                Check(!afw_direct_post::Attachments(c,renderer.data(),*contract,w,h),"same size but unregistered output retained");++admission;
                memcpy(renderer.data()+0xa60+114*0x30,&op,sizeof(op));memset(renderer.data()+0xa60+41*0x30,0,sizeof(ip));
                Check(!afw_direct_post::Attachments(c,renderer.data(),*contract,w,h),"unregistered input retained");++admission;
            }
            const auto observed=Readback(d,c,out);
            for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){
                const bool selected=eye?x>=width/2:x<(width+1)/2;
                const auto want=selected?reference[size_t(y)*width+x]:clear;
                Check(!memcmp(&want,&observed[size_t(y)*width+x],sizeof(F4)),"post selected pixels exact, partner untouched");}
            ++cases;
        }
    }
    // Water's material output must follow the same selected rectangle as its
    // color output. Exercise actual MRT writes and identity admission together.
    auto waterCode=Compile(inc,"struct O{float4 a:SV_Target0;float4 b:SV_Target1;}; O main(float4 p:SV_Position){O o;o.a=float4(p.xy,.25,1);o.b=float4(p.yx,.75,1);return o;}",-1,{},"ps_5_0");
    Ptr<ID3D11PixelShader> waterPS;HR(d->CreatePixelShader(waterCode->GetBufferPointer(),waterCode->GetBufferSize(),nullptr,&waterPS),"MRT PS");
    auto waterA=Tex(d,346,109,1),waterB=Tex(d,346,109,1),waterInput=Tex(d,346,109,1);
    std::array<Ptr<ID3D11RenderTargetView>,2> waterRT;
    HR(d->CreateRenderTargetView(waterA.texture.Get(),nullptr,&waterRT[0]),"MRT0");
    HR(d->CreateRenderTargetView(waterB.texture.Get(),nullptr,&waterRT[1]),"MRT1");
    std::array<ID3D11RenderTargetView*,2> waterViews{waterRT[0].Get(),waterRT[1].Get()};
    std::array<uint8_t,0x4000> renderer{};
    for(auto pair:{std::pair{1u,waterA.texture.Get()},std::pair{89u,waterB.texture.Get()},std::pair{88u,waterInput.texture.Get()}})
        memcpy(renderer.data()+0xa60+pair.first*0x30,&pair.second,sizeof(pair.second));
    const auto* contract=afw_compact_trial::FindPostContract("water_blend");
    D3D11_RASTERIZER_DESC waterRD{};waterRD.FillMode=D3D11_FILL_SOLID;waterRD.CullMode=D3D11_CULL_NONE;waterRD.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> waterRS;HR(d->CreateRasterizerState(&waterRD,&waterRS),"water fixture raster");
    auto waterBind=[&]{c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(waterPS.Get(),nullptr,0);c->RSSetState(waterRS.Get());
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);D3D11_VIEWPORT vp{0,0,346,109,0,1};c->RSSetViewports(1,&vp);
        c->OMSetRenderTargets(2,waterViews.data(),nullptr);c->PSSetShaderResources(0,1,waterInput.srv.GetAddressOf());
        const float clear[4]{};for(auto& rt:waterRT)c->ClearRenderTargetView(rt.Get(),clear);};
    waterBind();UINT w=0,h=0;
    Check(afw_direct_post::Attachments(c,renderer.data(),*contract,w,h),"native water MRT contract admitted");++admission;
    memset(renderer.data()+0xa60+89*0x30,0,sizeof(void*));
    Check(!afw_direct_post::Attachments(c,renderer.data(),*contract,w,h),"unknown secondary MRT retained");++admission;
    waterBind();c->Draw(3,0);auto referenceA=Readback(d,c,waterA),referenceB=Readback(d,c,waterB);
    Check(referenceA[1000].w==1&&referenceB[1000].w==1,"nonempty native MRT output");
    for(unsigned eye=0;eye<2;++eye){waterBind();bool created=false;Check(raster.Prepare(c,created)&&raster.Begin(c,eye,346,109),"MRT raster lease");
        c->Draw(3,0);raster.End();auto a=Readback(d,c,waterA),b=Readback(d,c,waterB);
        for(UINT y=0;y<109;++y)for(UINT x=0;x<346;++x){const bool selected=x/173==eye;const F4 zero{};
            const auto i=size_t(y)*346+x;const F4 ea=selected?referenceA[i]:zero,eb=selected?referenceB[i]:zero;
            Check(!memcmp(&ea,&a[i],sizeof(F4))&&!memcmp(&eb,&b[i],sizeof(F4)),"both water outputs selected, partner untouched");}}
    Check(reducedInvocations<nativeInvocations*.6,"actual pixel shader invocations substantially reduced");
    c->ClearState();return {cases,admission};
}
