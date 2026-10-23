#pragma once
#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactWaterBlendCoverage.h"

inline nlohmann::json WaterBlendCoverageFixture(ID3D11Device* d,ID3D11DeviceContext* c){
    using afw_compact_trial::WaterBlendCoverage;using afw_compact_trial::Bytes;
    nlohmann::json cases=nlohmann::json::array();UINT negatives=0;
    auto compile=[&](const char* source,const char* profile){Ptr<ID3DBlob> code,error;
        HR(D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,"main",profile,0,0,&code,&error),"coverage fixture shader");return code;};
    auto code=compile("struct I{float4 p:POSITION;float2 t:TEXCOORD;};struct O{float4 p:SV_POSITION;float2 t:TEXCOORD;}; O main(I i){O o;o.p=float4(i.p.xyz,1);o.t=i.t;return o;}","vs_5_0");
    Ptr<ID3D11VertexShader> vs;HR(d->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs),"coverage VS");
    const D3D11_INPUT_ELEMENT_DESC elements[]={{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
    Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(elements,2,code->GetBufferPointer(),code->GetBufferSize(),&layout),"coverage layout");
    auto pixel=compile("float4 main():SV_Target{return float4(1,2,3,4);}","ps_5_0");Ptr<ID3D11PixelShader> ps;
    HR(d->CreatePixelShader(pixel->GetBufferPointer(),pixel->GetBufferSize(),nullptr,&ps),"coverage PS");
    auto buffer=[&](UINT size,UINT bind,const void* data){D3D11_BUFFER_DESC bd{};bd.ByteWidth=size;bd.BindFlags=bind;
        D3D11_SUBRESOURCE_DATA init{data};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,data?&init:nullptr,&b),"coverage buffer");return b;};
    const uint16_t indices[]{0,1,2,2,1,3};auto ib=buffer(sizeof(indices),D3D11_BIND_INDEX_BUFFER,indices);
    struct V{float x,y,z,w,u,v;};std::array<V,4> vertices;
    auto vb=buffer(sizeof(vertices),D3D11_BIND_VERTEX_BUFFER,nullptr);
    Bytes frame(2048);auto cb=buffer(UINT(frame.size()),D3D11_BIND_CONSTANT_BUFFER,frame.data());
    Ptr<ID3D11DeviceContext1> c1;HR(c->QueryInterface(IID_PPV_ARGS(&c1)),"coverage context1");
    auto reader=[&](ID3D11Buffer* b)->const Bytes*{return b==cb.Get()?&frame:nullptr;};
    auto make=[&](UINT w,UINT h,DXGI_FORMAT format){D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;
        td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=format;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,nullptr,&t),"coverage texture");return t;};
    auto srv=[&](auto t){Ptr<ID3D11ShaderResourceView> v;HR(d->CreateShaderResourceView(t,nullptr,&v),"coverage SRV");return v;};
    auto rtv=[&](auto t){Ptr<ID3D11RenderTargetView> v;HR(d->CreateRenderTargetView(t,nullptr,&v),"coverage RTV");return v;};
    D3D11_SAMPLER_DESC sd{};sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=FLT_MAX;
    Ptr<ID3D11SamplerState> point,linear;sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;HR(d->CreateSamplerState(&sd,&point),"coverage point");
    sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;HR(d->CreateSamplerState(&sd,&linear),"coverage linear");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_WIREFRAME;rd.CullMode=D3D11_CULL_BACK;rd.DepthClipEnable=true;rd.ScissorEnable=true;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"coverage saved raster");
    for(UINT w:{257u,3647u})for(UINT origin:{0u,1u})for(bool filtered:{false,true}){
        constexpr UINT h=13;const UINT center=w/2;
        auto water=make(w,h,DXGI_FORMAT_R11G11B10_FLOAT),mask=make(w,h,DXGI_FORMAT_R8G8B8A8_UNORM),native=make(w,h,DXGI_FORMAT_R11G11B10_FLOAT);
        auto ws=srv(water.Get()),ms=srv(mask.Get());auto nativeRT=rtv(native.Get());
        const float sentinel[]{4,2,1,0};c->ClearRenderTargetView(nativeRT.Get(),sentinel);
        auto saved=make(w,h,DXGI_FORMAT_R11G11B10_FLOAT);c->CopyResource(saved.Get(),native.Get());
        std::vector<uint32_t> waterPixels(w*h,0x781e03c0),maskPixels(w*h,0);
        for(UINT y=0;y<h;++y)maskPixels[y*w+center]=0xff0000;
        c->UpdateSubresource(mask.Get(),0,nullptr,maskPixels.data(),w*4,0);
        c->IASetInputLayout(layout.Get());c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);
        UINT stride=sizeof(V),offset=0;c->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
        c->OMSetRenderTargets(1,nativeRT.GetAddressOf(),nullptr);c->PSSetShaderResources(0,1,ws.GetAddressOf());c->PSSetShaderResources(4,1,ms.GetAddressOf());
        auto sampler=filtered?linear:point;c->PSSetSamplers(0,1,sampler.GetAddressOf());c->PSSetSamplers(4,1,point.GetAddressOf());
        c->RSSetState(raster.Get());const D3D11_VIEWPORT oldVP{2,3,21,17,.1f,.9f};c->RSSetViewports(1,&oldVP);
        const D3D11_RECT rect{1,2,7,9};c->RSSetScissorRects(1,&rect);
        const float factors[]{.25f,.5f,.75f,1};c->OMSetBlendState(nullptr,factors,0x13579bdf);
        const UINT first=origin?16:0,count=96;
        std::fill(frame.begin(),frame.end(),0);const float dynamic[]{1,1,1,1,0,0,1,1};memcpy(frame.data()+first*16+85*16,dynamic,sizeof(dynamic));
        c->UpdateSubresource(cb.Get(),0,nullptr,frame.data(),0,0);c1->PSSetConstantBuffers1(12,1,cb.GetAddressOf(),&first,&count);
        for(unsigned test=0;test<4;++test){
            std::fill(waterPixels.begin(),waterPixels.end(),0x781e03c0);
            // Far poison is never sampled. Missing center always is; a missing
            // neighbor becomes a dependency only with a fractional linear tap.
            if(test)for(UINT y=0;y<h;++y)waterPixels[y*w+(test==1?center+9:test==2?center:center+1)]=0xffffffff;
            c->UpdateSubresource(water.Get(),0,nullptr,waterPixels.data(),w*4,0);
            const float shift=test==3?.25f/float(w):0;
            vertices={V{-1,1,0,1,shift,0},V{1,1,0,1,1+shift,0},V{-1,-1,0,1,shift,1},V{1,-1,0,1,1+shift,1}};
            c->UpdateSubresource(vb.Get(),0,nullptr,vertices.data(),0,0);
            auto proof=WaterBlendCoverage::Audit(c,water.Get(),mask.Get(),origin,reader);
            const bool expected=test!=2&&!(test==3&&filtered);
            Check(proof["available"]&&proof["certified"]==expected,"filtered source coverage certificate");
            Check(proof["rasterizedPixels"]==uint64_t(w)*h&&proof["sampledPixels"].get<UINT>()>=h,"all probe pixels and active mask visited");
            Check(!proof["fullImageValidity"].get<bool>(),"partial proof cannot promote whole image");
            if(!expected){Check(proof["undefinedFilteredSamples"].get<UINT>()>=h,"missing sample detected");++negatives;}
            cases.push_back({{"width",w},{"origin",origin},{"linear",filtered},{"scenario",test},{"proof",proof}});
            Ptr<ID3D11RenderTargetView> restoredRT;c->OMGetRenderTargets(1,&restoredRT,nullptr);Check(restoredRT==nativeRT,"probe output restored");
            Ptr<ID3D11PixelShader> restoredPS;c->PSGetShader(&restoredPS,nullptr,nullptr);Check(restoredPS==ps,"probe shader restored");
            Ptr<ID3D11ShaderResourceView> restoredWater,restoredMask;c->PSGetShaderResources(0,1,&restoredWater);c->PSGetShaderResources(4,1,&restoredMask);
            Check(restoredWater==ws&&restoredMask==ms,"probe inputs restored");Ptr<ID3D11RasterizerState> restoredRS;c->RSGetState(&restoredRS);Check(restoredRS==raster,"probe raster restored");
            D3D11_VIEWPORT vp{};UINT n=1;c->RSGetViewports(&n,&vp);Check(n==1&&!memcmp(&vp,&oldVP,sizeof(vp)),"probe viewport restored");
            float restoredFactors[4]{};UINT restoredSampleMask=0;c->OMGetBlendState(nullptr,restoredFactors,&restoredSampleMask);
            Check(restoredSampleMask==0x13579bdf&&!memcmp(factors,restoredFactors,sizeof(factors)),"probe blend factors restored");
            auto comparison=afw_compact_trial::SceneComparison::Compare(c,native.Get(),saved.Get());Check(comparison["available"]&&comparison["changedPixels"]==0,"native target never written");
        }
        auto unavailable=WaterBlendCoverage::Audit(c,water.Get(),mask.Get(),origin,[](auto*)->const Bytes*{return nullptr;});
        Check(!unavailable["available"].get<bool>()&&!unavailable["certified"].get<bool>(),"missing current framebuffer upload rejected");++negatives;
        vertices.fill(V{0,0,0,1,0,0});c->UpdateSubresource(vb.Get(),0,nullptr,vertices.data(),0,0);
        auto incomplete=WaterBlendCoverage::Audit(c,water.Get(),mask.Get(),origin,reader);
        Check(incomplete["available"]&&!incomplete["certified"].get<bool>()&&incomplete["rasterizedPixels"]==0,"missing raster coverage cannot certify");++negatives;
        c->ClearState();
    }
    return {{"passed",true},{"cases",cases},{"negativeCases",negatives},{"nativeStateRestored",true},{"nativeColorUnchanged",true}};
}
