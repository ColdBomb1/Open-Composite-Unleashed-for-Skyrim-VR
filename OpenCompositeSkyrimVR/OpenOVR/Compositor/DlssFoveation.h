#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace dlss_foveation {
struct Settings {
    bool enabled=false;
    float centerScale=.6f, feather=.05f, horizontalScale=1.f;
    bool sharpCenter=true;
    float peripheralAA=.75f;
};
struct Plan {
    uint32_t fullRW=0,fullRH=0,fullOW=0,fullOH=0;
    uint32_t x=0,y=0,rw=0,rh=0,ow=0,oh=0;
    bool active=false;
    bool operator==(const Plan&) const = default;
};
inline Plan MakePlan(uint32_t rw,uint32_t rh,uint32_t ow,uint32_t oh,const Settings& s) {
    Plan p{rw,rh,ow,oh,0,0,rw,rh,ow,oh,false};
    if(!s.enabled || !rw || !rh || !ow || !oh || ow<rw || oh<rh ||
       !std::isfinite(s.centerScale)||!std::isfinite(s.feather)||!std::isfinite(s.horizontalScale)||
       s.centerScale<.25f||s.centerScale>1.f||s.feather<0.f||s.feather>.15f||
       s.horizontalScale<1.f||s.horizontalScale>2.f)return p;
    // Crop in integer INPUT pixels, then compose using the exact affine map.
    // Do not assume rounded input/output crop origins describe the same ray.
    // Eight input pixels beyond the feather keep reconstruction boundaries hidden.
    auto axis=[](uint32_t input,uint32_t output,double extent,uint32_t& start,uint32_t& size,uint32_t& target) {
        start=uint32_t(std::max(0.0,std::floor((.5-extent*.5)*input)-8.0));
        const auto end=uint32_t(std::min(double(input),std::ceil((.5+extent*.5)*input)+8.0));
        size=end-start;
        target=uint32_t((uint64_t(size)*output+input-1)/input);
    };
    axis(rw,ow,(double(s.centerScale)+2*s.feather)*s.horizontalScale,p.x,p.rw,p.ow);
    axis(rh,oh,double(s.centerScale)+2*s.feather,p.y,p.rh,p.oh);
    p.active=(p.rw<rw || p.rh<rh) && p.rw>=32 && p.rh>=32;
    if(!p.active)return {rw,rh,ow,oh,0,0,rw,rh,ow,oh,false};
    return p;
}

inline constexpr char Shader[]=R"(
Texture2D<float4> FullColor : register(t0);
Texture2D<float4> CenterColor : register(t1);
Texture2D<float2> FullMotion : register(t2);
RWTexture2D<float4> Composite : register(u0);
RWTexture2D<float2> CropMotion : register(u1);
SamplerState LinearClamp : register(s0);
cbuffer Params : register(b0) {
    float2 RenderSize; float2 OutputSize;
    float2 CropOrigin; float2 CropSize;
    float2 CropOutputSize; float2 RasterJitter;
    float CenterScale; float Feather; float HorizontalScale; float PeripheralAA;
    uint SharpCenter; float3 Padding;
};
[numthreads(8,8,1)] void Motion(uint3 id:SV_DispatchThreadID) {
    if(any(id.xy>=uint2(CropOutputSize)))return;
    float2 fullUV=(CropOrigin+(float2(id.xy)+.5)*CropSize/CropOutputSize)/RenderSize;
    uint2 source=min(uint2(fullUV*OutputSize),uint2(OutputSize)-1);
    // Keep original eye-UV units. NGX gets fullRW * cropOW / cropRW scales.
    CropMotion[id.xy]=FullMotion.Load(int3(source,0));
}
float4 CenterSample(float2 uv) {
    if(!SharpCenter)return CenterColor.SampleLevel(LinearClamp,uv,0);
    // The input-aligned crop generally has a fractional output-pixel origin.
    // Bilinear resampling softens an already reconstructed image. Catmull-Rom
    // retains the affine mapping and substantially more high-frequency contrast.
    // Combine the two positive middle weights into one hardware-linear sample.
    float2 pixel=uv*CropOutputSize-.5;
    float2 base=floor(pixel),f=pixel-base;
    float2 w0=f*(-.5+f*(1-.5*f));
    float2 w1=1+f*f*(-2.5+1.5*f);
    float2 w2=f*(.5+f*(2-1.5*f));
    float2 w3=f*f*(-.5+.5*f),w12=w1+w2;
    float2 a=(base-.5)/CropOutputSize;
    float2 b=(base+.5+w2/w12)/CropOutputSize;
    float2 e=(base+2.5)/CropOutputSize;
    float4 c00=CenterColor.SampleLevel(LinearClamp,float2(a.x,a.y),0);
    float4 c10=CenterColor.SampleLevel(LinearClamp,float2(b.x,a.y),0);
    float4 c20=CenterColor.SampleLevel(LinearClamp,float2(e.x,a.y),0);
    float4 c01=CenterColor.SampleLevel(LinearClamp,float2(a.x,b.y),0);
    float4 c11=CenterColor.SampleLevel(LinearClamp,b,0);
    float4 c21=CenterColor.SampleLevel(LinearClamp,float2(e.x,b.y),0);
    float4 c02=CenterColor.SampleLevel(LinearClamp,float2(a.x,e.y),0);
    float4 c12=CenterColor.SampleLevel(LinearClamp,float2(b.x,e.y),0);
    float4 c22=CenterColor.SampleLevel(LinearClamp,e,0);
    float4 result=(c00*w0.x+c10*w12.x+c20*w3.x)*w0.y
                +(c01*w0.x+c11*w12.x+c21*w3.x)*w12.y
                +(c02*w0.x+c12*w12.x+c22*w3.x)*w3.y;
    // Bound by actual neighboring texels, not the already filtered c11 value:
    // clamping to filtered values would undo the recovered fine-detail contrast.
    int2 last=int2(CropOutputSize)-1;
    float4 q00=CenterColor.Load(int3(clamp(int2(base),int2(0,0),last),0));
    float4 q10=CenterColor.Load(int3(clamp(int2(base)+int2(1,0),int2(0,0),last),0));
    float4 q01=CenterColor.Load(int3(clamp(int2(base)+int2(0,1),int2(0,0),last),0));
    float4 q11=CenterColor.Load(int3(clamp(int2(base)+int2(1,1),int2(0,0),last),0));
    float3 lo=min(min(q00.rgb,q10.rgb),min(q01.rgb,q11.rgb));
    float3 hi=max(max(q00.rgb,q10.rgb),max(q01.rgb,q11.rgb));
    return float4(clamp(result.rgb,lo,hi),lerp(lerp(q00.a,q10.a,f.x),lerp(q01.a,q11.a,f.x),f.y));
}
float4 PeripheralSample(float2 uv) {
    // Our NGX jitter is raster displacement: sample +j to undo that shift.
    float2 sampleUV=clamp(uv+RasterJitter/RenderSize,.5/RenderSize,1-.5/RenderSize);
    float4 color=FullColor.SampleLevel(LinearClamp,sampleUV,0);
    [branch] if(PeripheralAA>0) {
        // Spatial, contrast-adaptive subpixel AA. Filter only high-contrast
        // details in the non-temporal region, with a one-input-pixel footprint.
        // No history or velocity dilation: cannot leave a temporal wake.
        float3 n=FullColor.SampleLevel(LinearClamp,sampleUV+float2(0,-1)/RenderSize,0).rgb;
        float3 s=FullColor.SampleLevel(LinearClamp,sampleUV+float2(0, 1)/RenderSize,0).rgb;
        float3 w=FullColor.SampleLevel(LinearClamp,sampleUV+float2(-1,0)/RenderSize,0).rgb;
        float3 e=FullColor.SampleLevel(LinearClamp,sampleUV+float2( 1,0)/RenderSize,0).rgb;
        float3 lo=min(color.rgb,min(min(n,s),min(w,e))),hi=max(color.rgb,max(max(n,s),max(w,e)));
        float contrast=max(max(hi.r-lo.r,hi.g-lo.g),hi.b-lo.b);
        float peak=max(max(hi.r,hi.g),hi.b);
        float amount=PeripheralAA*smoothstep(.04,.20,contrast/max(peak,.1));
        color.rgb=lerp(color.rgb,color.rgb*.5+(n+s+w+e)*.125,amount);
    }
    return color;
}
[numthreads(8,8,1)] void Compose(uint3 id:SV_DispatchThreadID) {
    if(any(id.xy>=uint2(OutputSize)))return;
    float2 uv=(float2(id.xy)+.5)/OutputSize;
    float2 n=abs((uv-.5)/(float2(CenterScale*HorizontalScale,CenterScale)*.5));
    float2 n2=n*n;
    float distance=sqrt(sqrt(dot(n2,n2)));
    float weight=Feather>0 ? 1-smoothstep(1,1+2*Feather/CenterScale,distance) : (distance<=1);
    float2 centerUV=(uv*RenderSize-CropOrigin)/CropSize;
    // Avoid paying for either sampler in the region that does not use it.
    [branch] if(weight>=1)Composite[id.xy]=CenterSample(centerUV);
    else if(weight<=0)Composite[id.xy]=PeripheralSample(uv);
    else Composite[id.xy]=lerp(PeripheralSample(uv),CenterSample(centerUV),weight);
}
)";

class Resources {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11ComputeShader> motionShader,composeShader;
    Ptr<ID3D11Buffer> constants;
    Ptr<ID3D11SamplerState> sampler;
    Ptr<ID3D11Texture2D> motionCrop,output[2];
    Ptr<ID3D11UnorderedAccessView> motionUav,outputUav[2];
    Ptr<ID3D11ShaderResourceView> motionView,colorView,centerView[2];
    Ptr<ID3D11Texture2D> motionSource,colorSource,centerSource[2];
    bool ShaderReady(ID3D11Device* d,Ptr<ID3D11ComputeShader>& shader,const char* entry) {
        if(shader)return true;
        Ptr<ID3DBlob> code,errors;
        if(FAILED(D3DCompile(Shader,sizeof(Shader)-1,"DlssFoveation",nullptr,nullptr,entry,"cs_5_0",
            D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors)))return false;
        return SUCCEEDED(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));
    }
    bool Target(ID3D11Device* d,Ptr<ID3D11Texture2D>& texture,Ptr<ID3D11UnorderedAccessView>& uav,uint32_t w,uint32_t h,DXGI_FORMAT fmt) {
        D3D11_TEXTURE2D_DESC desc{};if(texture)texture->GetDesc(&desc);
        if(texture && desc.Width==w && desc.Height==h && desc.Format==fmt)return bool(uav);
        texture.Reset();uav.Reset();desc={};desc.Width=w;desc.Height=h;
        desc.Format=fmt;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        if(FAILED(d->CreateTexture2D(&desc,nullptr,&texture)))return false;
        if(FAILED(d->CreateUnorderedAccessView(texture.Get(),nullptr,&uav))){texture.Reset();return false;}
        return true;
    }
    bool View(ID3D11Device* d,ID3D11Texture2D* source,Ptr<ID3D11Texture2D>& cached,Ptr<ID3D11ShaderResourceView>& view) {
        if(!source)return false;
        if(cached.Get()==source && view)return true;
        view.Reset();cached.Reset();D3D11_TEXTURE2D_DESC td{};source->GetDesc(&td);
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels=1;sd.Format=td.Format;
        // Match the wrapper's storage/color contract: LDR SR operates on encoded colors.
        if(sd.Format==DXGI_FORMAT_R8G8B8A8_TYPELESS||sd.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)sd.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        if(sd.Format==DXGI_FORMAT_B8G8R8A8_TYPELESS||sd.Format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB)sd.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        if(FAILED(d->CreateShaderResourceView(source,&sd,&view)))return false;
        cached=source;return true;
    }
    bool Dispatch(ID3D11Device* d,ID3D11DeviceContext* ctx,const Plan& p,const Settings& s,
        float jx,float jy,ID3D11ComputeShader* shader,ID3D11ShaderResourceView* color,
        ID3D11ShaderResourceView* center,ID3D11ShaderResourceView* motion,
        ID3D11UnorderedAccessView* composed,ID3D11UnorderedAccessView* cropped,uint32_t w,uint32_t h) {
        if(!constants){D3D11_BUFFER_DESC b{};b.ByteWidth=80;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            if(FAILED(d->CreateBuffer(&b,nullptr,&constants)))return false;}
        if(!sampler){D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
            if(FAILED(d->CreateSamplerState(&sd,&sampler)))return false;}
        ID3D11ComputeShader* oldShader=nullptr;ID3D11ClassInstance* instances[256]{};UINT count=256;
        ID3D11ShaderResourceView* oldViews[3]{};ID3D11UnorderedAccessView* oldUavs[2]{};
        ID3D11Buffer* oldConstants=nullptr;ID3D11SamplerState* oldSampler=nullptr;
        ctx->CSGetShader(&oldShader,instances,&count);ctx->CSGetShaderResources(0,3,oldViews);
        ctx->CSGetUnorderedAccessViews(0,2,oldUavs);ctx->CSGetConstantBuffers(0,1,&oldConstants);ctx->CSGetSamplers(0,1,&oldSampler);
        struct Constants {float values[16];uint32_t sharpCenter,padding[3];};
        static_assert(sizeof(Constants)==80);
        const Constants data{{float(p.fullRW),float(p.fullRH),float(p.fullOW),float(p.fullOH),float(p.x),float(p.y),
            float(p.rw),float(p.rh),float(p.ow),float(p.oh),jx,jy,s.centerScale,s.feather,s.horizontalScale,
            std::isfinite(s.peripheralAA)?std::clamp(s.peripheralAA,0.f,1.f):.75f},uint32_t(s.sharpCenter),{}};
        ctx->UpdateSubresource(constants.Get(),0,nullptr,&data,0,0);
        ID3D11ShaderResourceView* views[]{color,center,motion};ID3D11UnorderedAccessView* targets[]{composed,cropped};
        auto* cb=constants.Get();auto* ss=sampler.Get();
        ctx->CSSetShader(shader,nullptr,0);ctx->CSSetShaderResources(0,3,views);ctx->CSSetUnorderedAccessViews(0,2,targets,nullptr);
        ctx->CSSetConstantBuffers(0,1,&cb);ctx->CSSetSamplers(0,1,&ss);ctx->Dispatch((w+7)/8,(h+7)/8,1);
        ID3D11ShaderResourceView* none[3]{};ID3D11UnorderedAccessView* noUav[2]{};
        ctx->CSSetShaderResources(0,3,none);ctx->CSSetUnorderedAccessViews(0,2,noUav,nullptr);
        ctx->CSSetShader(oldShader,instances,count);ctx->CSSetShaderResources(0,3,oldViews);
        ctx->CSSetUnorderedAccessViews(0,2,oldUavs,nullptr);ctx->CSSetConstantBuffers(0,1,&oldConstants);ctx->CSSetSamplers(0,1,&oldSampler);
        if(oldShader)oldShader->Release();if(oldConstants)oldConstants->Release();if(oldSampler)oldSampler->Release();
        for(auto* v:oldViews)if(v)v->Release();for(auto* u:oldUavs)if(u)u->Release();for(UINT i=0;i<count;++i)if(instances[i])instances[i]->Release();
        return true;
    }
public:
    void Reset(){*this=Resources{};}
    ID3D11Texture2D* Motion()const{return motionCrop.Get();}
    ID3D11Texture2D* Output(int eye)const{return eye>=0&&eye<2?output[eye].Get():nullptr;}
    bool CropMotion(ID3D11Device* d,ID3D11DeviceContext* ctx,const Plan& p,ID3D11Texture2D* source) {
        return ShaderReady(d,motionShader,"Motion") && View(d,source,motionSource,motionView) &&
            Target(d,motionCrop,motionUav,p.ow,p.oh,DXGI_FORMAT_R16G16_FLOAT) &&
            Dispatch(d,ctx,p,{},0,0,motionShader.Get(),nullptr,nullptr,motionView.Get(),nullptr,motionUav.Get(),p.ow,p.oh);
    }
    bool Compose(ID3D11Device* d,ID3D11DeviceContext* ctx,int eye,const Plan& p,const Settings& s,float jx,float jy,
        ID3D11Texture2D* fullColor,ID3D11Texture2D* center) {
        if(eye<0||eye>=2)return false;D3D11_TEXTURE2D_DESC cd{};center->GetDesc(&cd);
        return ShaderReady(d,composeShader,"Compose") && View(d,fullColor,colorSource,colorView) &&
            View(d,center,centerSource[eye],centerView[eye]) && Target(d,output[eye],outputUav[eye],p.fullOW,p.fullOH,cd.Format) &&
            Dispatch(d,ctx,p,s,jx,jy,composeShader.Get(),colorView.Get(),centerView[eye].Get(),nullptr,outputUav[eye].Get(),nullptr,p.fullOW,p.fullOH);
    }
};
}
