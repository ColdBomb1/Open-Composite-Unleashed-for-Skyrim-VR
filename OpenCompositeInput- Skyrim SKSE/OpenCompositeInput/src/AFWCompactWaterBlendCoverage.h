#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// Offscreen qualification only: execute the reviewed blend's mask and source
// sampling with its actual quad, samplers and framebuffer constants. Poison in
// the partial water image exposes undefined filtered samples. The certificate
// applies to this draw only; it never grants general validity to water color.
struct WaterBlendCoverage {
    static constexpr const char* Pixel="f3f81d3a33035d38140c304d17e3db542f72e8f87041abc062edc1ae2e2bfeb6";
    static constexpr const char* Camera="0ae0585cb2b0787357552a6628298fe12441f52b8c04f9fa48dd7b0f345606db";
    static constexpr const char* Vertex="390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30";
    static bool Identity(const Program& vs,const Program& ps){
        auto match=[](const auto& bytes,const char* expected){Digest d{};
            return afw_compact_shader::Hash(bytes,d)&&afw_compact_shader::Hex(d)==expected;};
        return match(vs.original,Vertex)&&match(ps.original,Pixel)&&
            match(ps.cameras[0].bytes,Camera)&&match(ps.cameras[1].bytes,Camera);
    }
    static constexpr const char* Source=R"(
Texture2D<float4> water : register(t0);
Texture2D<float4> mask : register(t4);
SamplerState waterSampler : register(s0);
SamplerState maskSampler : register(s4);
cbuffer FrameBuffer : register(b12) { float4 frame[87]; };
uint4 main(float4 position : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float2 adjusted = min(max(uv * frame[85].xy, float2(0,0)), float2(frame[86].z, frame[85].y));
    float m = mask.Sample(maskSampler, adjusted).z;
    // Keep implicit derivatives outside divergent flow, including helper lanes
    // at the native shader's discard boundary. Only live samples count.
    float3 color = water.Sample(waterSampler, adjusted).xyz;
    return uint4(m >= 0.0001, m >= 0.0001 && !all(isfinite(color)), 1, 0);
})";
    static JSON Sampler(ID3D11SamplerState* s){
        if(!s)return {{"default",true}};
        D3D11_SAMPLER_DESC d{};s->GetDesc(&d);
        return {{"default",false},{"filter",unsigned(d.Filter)},{"address",{unsigned(d.AddressU),unsigned(d.AddressV),unsigned(d.AddressW)}},
            {"lod",{d.MipLODBias,d.MinLOD,d.MaxLOD}},{"anisotropy",d.MaxAnisotropy},{"border",{d.BorderColor[0],d.BorderColor[1],d.BorderColor[2],d.BorderColor[3]}}};
    }
    // The caller qualifies exact programs and the native fullscreen draw, and
    // flushes any padded water/mask output before passing these logical images.
    static JSON Audit(ID3D11DeviceContext* c,ID3D11Texture2D* water,ID3D11Texture2D* mask,
        UINT origin,const UploadReader& reader){
        JSON result={{"available",false},{"certified",false},{"fullImageValidity",false},{"gpuReadback",true},{"stage","input_contract"}};
        if(!c||!water||!mask||origin>1||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return result;
        D3D11_TEXTURE2D_DESC wd{},md{};water->GetDesc(&wd);mask->GetDesc(&md);
        if(wd.Width!=md.Width||wd.Height!=md.Height||!wd.Width||!wd.Height||wd.Width>=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||
            wd.Format!=DXGI_FORMAT_R11G11B10_FLOAT||md.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||
            wd.MipLevels!=1||md.MipLevels!=1||wd.ArraySize!=1||md.ArraySize!=1||wd.SampleDesc.Count!=1||md.SampleDesc.Count!=1)return result;
        result["stage"]="framebuffer_upload";
        Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
        Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;
        if(c1)c1->PSGetConstantBuffers1(12,1,&cb,&first,&count);else c->PSGetConstantBuffers(12,1,&cb);
        const auto bytes=cb?reader(cb.Get()):nullptr;
        const size_t begin=size_t(first)*16+85*16;
        if(!bytes||count<87||begin+32>bytes->size())return result;
        std::array<float,8> dynamic{};memcpy(dynamic.data(),bytes->data()+begin,32);
        if(!std::all_of(dynamic.begin(),dynamic.end(),[](float x){return std::isfinite(x);})||
            dynamic[0]<=0||dynamic[1]<=0||dynamic[6]<=0)return result;
        result["dynamicResolution"]=dynamic;
        result["stage"]="probe_shader";
        Ptr<ID3D11Device> d;c->GetDevice(&d);
        Ptr<ID3DBlob> code,error;
        if(FAILED(D3DCompile(Source,strlen(Source),nullptr,nullptr,nullptr,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error)))return result;
        Ptr<ID3D11PixelShader> probe;
        if(FAILED(d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&probe)))return result;
        result["stage"]="probe_resources";
        Ptr<ID3D11ShaderResourceView> ws,ms;
        if(FAILED(d->CreateShaderResourceView(water,nullptr,&ws))||FAILED(d->CreateShaderResourceView(mask,nullptr,&ms)))return result;
        auto td=wd;td.Width+=origin;td.Format=DXGI_FORMAT_R8G8B8A8_UINT;td.BindFlags=D3D11_BIND_RENDER_TARGET;
        td.Usage=D3D11_USAGE_DEFAULT;td.CPUAccessFlags=td.MiscFlags=0;
        Ptr<ID3D11Texture2D> output,staging;Ptr<ID3D11RenderTargetView> rt;
        if(FAILED(d->CreateTexture2D(&td,nullptr,&output))||FAILED(d->CreateRenderTargetView(output.Get(),nullptr,&rt)))return result;
        td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(d->CreateTexture2D(&td,nullptr,&staging)))return result;
        result["stage"]="probe_state";
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=true;
        Ptr<ID3D11RasterizerState> raster;if(FAILED(d->CreateRasterizerState(&rd,&raster)))return result;
        D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthFunc=D3D11_COMPARISON_ALWAYS;
        dd.FrontFace.StencilFailOp=dd.FrontFace.StencilDepthFailOp=dd.FrontFace.StencilPassOp=D3D11_STENCIL_OP_KEEP;
        dd.FrontFace.StencilFunc=D3D11_COMPARISON_ALWAYS;dd.BackFace=dd.FrontFace;
        Ptr<ID3D11DepthStencilState> depth;
        if(FAILED(d->CreateDepthStencilState(&dd,&depth)))return result;
        // Every changed native binding is retained until restoration, including
        // blend factors/sample mask and stale viewport/scissor state.
        Ptr<ID3D11PixelShader> oldPS;UINT classes=0;c->PSGetShader(&oldPS,nullptr,&classes);if(classes)return result;
        Ptr<ID3D11ShaderResourceView> oldWater,oldMask;c->PSGetShaderResources(0,1,&oldWater);c->PSGetShaderResources(4,1,&oldMask);
        Ptr<ID3D11SamplerState> waterSampler,maskSampler;c->PSGetSamplers(0,1,&waterSampler);c->PSGetSamplers(4,1,&maskSampler);
        result["sourceSampler"]=Sampler(waterSampler.Get());result["maskSampler"]=Sampler(maskSampler.Get());
        std::array<ID3D11RenderTargetView*,8> raw{};std::array<Ptr<ID3D11RenderTargetView>,8> oldRT;
        Ptr<ID3D11DepthStencilView> oldDSV;c->OMGetRenderTargets(8,raw.data(),&oldDSV);for(UINT i=0;i<8;++i)oldRT[i].Attach(raw[i]);
        Ptr<ID3D11BlendState> oldBlend;std::array<float,4> factors{};UINT sampleMask=0;c->OMGetBlendState(&oldBlend,factors.data(),&sampleMask);
        Ptr<ID3D11DepthStencilState> oldDepth;UINT stencil=0;c->OMGetDepthStencilState(&oldDepth,&stencil);
        Ptr<ID3D11RasterizerState> oldRaster;c->RSGetState(&oldRaster);
        std::array<D3D11_VIEWPORT,16> viewports{};UINT n=16;c->RSGetViewports(&n,viewports.data());
        const D3D11_VIEWPORT viewport{float(origin),0,float(wd.Width),float(wd.Height),0,1};
        const float zero[4]{};c->ClearRenderTargetView(rt.Get(),zero);
        c->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);c->OMSetBlendState(nullptr,nullptr,UINT_MAX);c->OMSetDepthStencilState(depth.Get(),0);
        c->RSSetState(raster.Get());c->RSSetViewports(1,&viewport);c->PSSetShader(probe.Get(),nullptr,0);
        c->PSSetShaderResources(0,1,ws.GetAddressOf());c->PSSetShaderResources(4,1,ms.GetAddressOf());
        c->DrawIndexed(6,0,0);
        c->PSSetShaderResources(0,1,oldWater.GetAddressOf());c->PSSetShaderResources(4,1,oldMask.GetAddressOf());c->PSSetShader(oldPS.Get(),nullptr,0);
        c->OMSetRenderTargets(8,raw.data(),oldDSV.Get());c->OMSetBlendState(oldBlend.Get(),factors.data(),sampleMask);c->OMSetDepthStencilState(oldDepth.Get(),stencil);
        c->RSSetState(oldRaster.Get());c->RSSetViewports(n,viewports.data());
        result["stage"]="probe_readback";
        c->CopyResource(staging.Get(),output.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped)))return result;
        uint64_t sampled=0,undefined=0,rasterized=0;JSON examples=JSON::array();
        UINT minX=wd.Width,minY=wd.Height,maxX=0,maxY=0;
        for(UINT y=0;y<wd.Height;++y)for(UINT x=0;x<wd.Width;++x){
            const auto p=static_cast<const uint8_t*>(mapped.pData)+size_t(y)*mapped.RowPitch+(x+origin)*4;
            sampled+=p[0];undefined+=p[1];rasterized+=p[2];
            if(p[1]){minX=(std::min)(minX,x);minY=(std::min)(minY,y);maxX=(std::max)(maxX,x);maxY=(std::max)(maxY,y);
                if(examples.size()<16)examples.push_back({x,y});}
        }
        c->Unmap(staging.Get(),0);
        result["stage"]="complete";
        result["available"]=true;result["sampledPixels"]=sampled;result["undefinedFilteredSamples"]=undefined;
        result["rasterizedPixels"]=rasterized;result["expectedPixels"]=uint64_t(wd.Width)*wd.Height;
        result["undefinedExamples"]=examples;
        result["undefinedBounds"]=undefined?JSON::array({minX,minY,maxX,maxY}):JSON(nullptr);
        result["certified"]=undefined==0&&rasterized==uint64_t(wd.Width)*wd.Height;
        return result;
    }
};
}
