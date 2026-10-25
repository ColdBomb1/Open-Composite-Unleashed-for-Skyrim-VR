#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>

// Point expansion followed by radius-one OUTPUT-pixel nearest-depth selection.
// Input is a validated eye-local, undilated, jitter-cancelled native UV field.
// Integer mapping avoids float rounding changing ownership at half-pixel ties.
inline constexpr char kTemporalOutputMotionHLSL[] = R"(
Texture2D<float2> Motion : register(t0);
Texture2D<float> Depth : register(t1);
Texture2D<uint2> SkyRows : register(t2);
RWTexture2D<float2> Result : register(u0);
RWTexture2D<uint2> SkyRowResult : register(u1);
cbuffer Dimensions : register(b0) { uint2 RenderSize; uint2 OutputSize; uint SkyRadius; uint3 Padding; };
uint2 SourcePixel(uint2 p) {
    return min(((2*p+1)*RenderSize)/(2*OutputSize),RenderSize-1);
}
// Exact separable nearest-depth search. Strict comparisons retain the first
// row/column on depth ties, matching the direct row-major square search.
[numthreads(8,8,1)]
void CS_SkyRows(uint3 tid : SV_DispatchThreadID) {
    if(tid.x>=OutputSize.x || tid.y>=RenderSize.y)return;
    uint first=SourcePixel(uint2(max(int(tid.x)-int(SkyRadius),0),0)).x;
    uint last=SourcePixel(uint2(min(tid.x+SkyRadius,OutputSize.x-1),0)).x;
    float best=1.0; uint chosen=first;
    [loop] for(uint x=first;x<=last;++x) {
        float z=Depth.Load(int3(x,tid.y,0));
        if(z<best) {best=z;chosen=x;}
    }
    SkyRowResult[tid.xy]=uint2(asuint(best),chosen);
}
[numthreads(8,8,1)]
void CS_OutputMotion(uint3 tid : SV_DispatchThreadID) {
    if(any(tid.xy>=OutputSize))return;
    uint2 chosen=SourcePixel(tid.xy);
    float best=1.0;
    [unroll] for(int y=-1;y<=1;++y) {
        [unroll] for(int x=-1;x<=1;++x) {
            uint2 p=uint2(clamp(int2(tid.xy)+int2(x,y),int2(0,0),int2(OutputSize)-1));
            uint2 src=SourcePixel(p);
            float z=Depth.Load(int3(src,0));
            if(z<best) { best=z; chosen=src; }
        }
    }
    // Preserve every existing foreground winner. Extra coverage is restricted
    // to an all-sky inner kernel; never widen actor motion across ground/walls.
    // This does not recover geometry absent from every nearby render sample.
#if OCU_OUTPUT_SKY_EXTENSION
    if(best>=1.0) {
        // Point mapping is monotonic and output >= render. Visit each source
        // once, in the same strict-depth tie order as the square output scan.
        uint2 first=SourcePixel(uint2(max(int2(tid.xy)-int(SkyRadius),int2(0,0))));
        uint2 last=SourcePixel(min(tid.xy+SkyRadius,OutputSize-1));
        [loop] for(uint y=first.y;y<=last.y;++y) {
#if OCU_OUTPUT_SKY_EXTENSION == 2
            uint2 candidate=SkyRows.Load(int3(tid.x,y,0));
            float z=asfloat(candidate.x);
            if(z<best) {best=z;chosen=uint2(candidate.y,y);}
#else
            [loop] for(uint x=first.x;x<=last.x;++x) {
                uint2 src=uint2(x,y);
                float z=Depth.Load(int3(src,0));
                if(z<best) { best=z; chosen=src; }
            }
#endif
        }
    }
#endif
    Result[tid.xy]=Motion.Load(int3(chosen,0));
}
)";

// One scratch texture, reused in order on the immediate context. Callers must
// snapshot it before the next dispatch if retaining evidence. NGX evaluation
// and passive capture copies are queued before the next eye overwrites it.
class TemporalOutputMotion {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11ComputeShader> shaders[3],rowShader;
    Ptr<ID3D11Buffer> constants;
    Ptr<ID3D11Texture2D> output;
    Ptr<ID3D11UnorderedAccessView> uav;
    Ptr<ID3D11ShaderResourceView> motionView,depthView;
    Ptr<ID3D11Texture2D> motionSource,depthSource;
    Ptr<ID3D11Texture2D> rows;
    Ptr<ID3D11UnorderedAccessView> rowUav;
    Ptr<ID3D11ShaderResourceView> rowView;
    uint32_t width=0,height=0;
    uint32_t rowWidth=0,rowHeight=0;
public:
    void Reset() {
        for(auto& shader:shaders)shader.Reset();
        constants.Reset();output.Reset();uav.Reset();
        motionView.Reset();depthView.Reset();motionSource.Reset();depthSource.Reset();
        rowShader.Reset();rows.Reset();rowUav.Reset();rowView.Reset();rowWidth=rowHeight=0;
        width=height=0;
    }
    ID3D11Texture2D* Get() const {return output.Get();}
    bool Resolve(ID3D11Device* dev,ID3D11DeviceContext* ctx,ID3D11Texture2D* motion,
        ID3D11Texture2D* depth,uint32_t rw,uint32_t rh,uint32_t ow,uint32_t oh,bool extendSky=false,uint32_t skyRadius=4) {
        if(!dev||!ctx||!motion||!depth||ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE
            ||!rw||!rh||ow<rw||oh<rh||ow>16384||oh>16384
            ||(extendSky && (skyRadius<4 || skyRadius>12)))return false;
        D3D11_TEXTURE2D_DESC md{},dd{};motion->GetDesc(&md);depth->GetDesc(&dd);
        // Allow top-left subrects, but never sample outside the declared eye.
        if(md.Width<rw||md.Height<rh||dd.Width<rw||dd.Height<rh
            ||md.ArraySize!=1||dd.ArraySize!=1||md.MipLevels!=1||dd.MipLevels!=1
            ||md.SampleDesc.Count!=1||dd.SampleDesc.Count!=1
            ||md.Format!=DXGI_FORMAT_R16G16_FLOAT||dd.Format!=DXGI_FORMAT_R32_FLOAT)return false;
        const unsigned mode=extendSky?(skyRadius>4?2:1):0;
        auto& shader=shaders[mode];
        if(!shader) {
            Ptr<ID3DBlob> code,error;
            const D3D_SHADER_MACRO defines[]{{"OCU_OUTPUT_SKY_EXTENSION",mode==2?"2":mode==1?"1":"0"},{nullptr,nullptr}};
            if(FAILED(D3DCompile(kTemporalOutputMotionHLSL,sizeof(kTemporalOutputMotionHLSL)-1,
                "TemporalOutputMotion",defines,nullptr,"CS_OutputMotion","cs_5_0",
                D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error)))return false;
            if(FAILED(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader)))return false;
        }
        if(mode==2 && !rowShader) {
            Ptr<ID3DBlob> code,error;
            if(FAILED(D3DCompile(kTemporalOutputMotionHLSL,sizeof(kTemporalOutputMotionHLSL)-1,
                "TemporalSkyRows",nullptr,nullptr,"CS_SkyRows","cs_5_0",
                D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error)))return false;
            if(FAILED(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&rowShader)))return false;
        }
        if(!constants) {
            D3D11_BUFFER_DESC d{};d.ByteWidth=32;d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            if(FAILED(dev->CreateBuffer(&d,nullptr,&constants)))return false;
        }
        if(!output||width!=ow||height!=oh) {
            uav.Reset();output.Reset();width=height=0;
            D3D11_TEXTURE2D_DESC d{};d.Width=ow;d.Height=oh;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_R16G16_FLOAT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
            if(FAILED(dev->CreateTexture2D(&d,nullptr,&output)))return false;
            if(FAILED(dev->CreateUnorderedAccessView(output.Get(),nullptr,&uav))){output.Reset();return false;}
            width=ow;height=oh;
        }
        if(mode==2 && (!rows||rowWidth!=ow||rowHeight!=rh)) {
            rows.Reset();rowView.Reset();rowUav.Reset();rowWidth=rowHeight=0;
            D3D11_TEXTURE2D_DESC d{};d.Width=ow;d.Height=rh;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_R32G32_UINT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
            if(FAILED(dev->CreateTexture2D(&d,nullptr,&rows)))return false;
            if(FAILED(dev->CreateShaderResourceView(rows.Get(),nullptr,&rowView)) ||
                FAILED(dev->CreateUnorderedAccessView(rows.Get(),nullptr,&rowUav))){rows.Reset();return false;}
            rowWidth=ow;rowHeight=rh;
        }
        if(motionSource.Get()!=motion||!motionView) {
            motionView.Reset();motionSource.Reset();
            if(FAILED(dev->CreateShaderResourceView(motion,nullptr,&motionView)))return false;
            motionSource=motion;
        }
        if(depthSource.Get()!=depth||!depthView) {
            depthView.Reset();depthSource.Reset();
            if(FAILED(dev->CreateShaderResourceView(depth,nullptr,&depthView)))return false;
            depthSource=depth;
        }
        // Preserve every CS slot touched by this pass, including class instances.
        ID3D11ComputeShader* oldShader=nullptr;
        ID3D11ClassInstance* instances[256]{};UINT count=256;
        ID3D11ShaderResourceView* oldViews[3]{};
        ID3D11UnorderedAccessView* oldUavs[2]{};ID3D11Buffer* oldConstants=nullptr;
        ctx->CSGetShader(&oldShader,instances,&count);
        ctx->CSGetShaderResources(0,3,oldViews);
        ctx->CSGetUnorderedAccessViews(0,2,oldUavs);
        ctx->CSGetConstantBuffers(0,1,&oldConstants);
        const uint32_t dims[]{rw,rh,ow,oh,skyRadius,0,0,0};ctx->UpdateSubresource(constants.Get(),0,nullptr,dims,0,0);
        ID3D11ShaderResourceView* views[]{motionView.Get(),depthView.Get(),nullptr};
        auto* target=uav.Get();auto* cb=constants.Get();
        ID3D11UnorderedAccessView* targets[2]{};
        ctx->CSSetConstantBuffers(0,1,&cb);
        if(mode==2) {
            targets[1]=rowUav.Get();
            ctx->CSSetShaderResources(0,3,views);ctx->CSSetUnorderedAccessViews(0,2,targets,nullptr);
            ctx->CSSetShader(rowShader.Get(),nullptr,0);ctx->Dispatch((ow+7)/8,(rh+7)/8,1);
            targets[1]=nullptr;ctx->CSSetUnorderedAccessViews(0,2,targets,nullptr);
            views[2]=rowView.Get();
        }
        targets[0]=target;
        ctx->CSSetShader(shader.Get(),nullptr,0);ctx->CSSetConstantBuffers(0,1,&cb);
        ctx->CSSetShaderResources(0,3,views);ctx->CSSetUnorderedAccessViews(0,2,targets,nullptr);
        ctx->Dispatch((ow+7)/8,(oh+7)/8,1);
        ID3D11ShaderResourceView* none[3]{};ID3D11UnorderedAccessView* noUavs[2]{};
        ctx->CSSetShaderResources(0,3,none);ctx->CSSetUnorderedAccessViews(0,2,noUavs,nullptr);
        ctx->CSSetShader(oldShader,instances,count);ctx->CSSetConstantBuffers(0,1,&oldConstants);
        ctx->CSSetShaderResources(0,3,oldViews);ctx->CSSetUnorderedAccessViews(0,2,oldUavs,nullptr);
        if(oldShader)oldShader->Release();if(oldConstants)oldConstants->Release();
        for(auto* oldUav:oldUavs)if(oldUav)oldUav->Release();
        for(auto* view:oldViews)if(view)view->Release();
        for(UINT i=0;i<count;++i)if(instances[i])instances[i]->Release();
        return true;
    }
};
