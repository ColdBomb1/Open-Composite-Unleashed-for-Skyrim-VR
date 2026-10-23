#pragma once
#include "AFWNativeCoverage.h"
#include "AFWPlayerMaskContract.h"
#ifdef OCU_AFW_DEPTH_HANDS_BYTECODE
#include "AFWDepthHandsBytecode.h"
#endif

// Narrow AFW-only post-Submit experiment. NOT the shaded-pre-temporal native
// layer contract: DLSS endpoints, transparent player draws and HUD are not
// certified. Color/depth/MV come from the SAME current target-eye cache; this
// export supplies only original opaque-write coverage validated at Submit.
namespace afw_native_hands {
using Microsoft::WRL::ComPtr;
using RequestV1=afw_player::RequestV1;
inline constexpr char ExportName[]="OCUAFWNativeHandsAtSubmitV1";
struct ResultV1 {
    uint32_t byteSize=sizeof(ResultV1),version=1,sequence=0,eye=0;
    uint64_t mainDepthIdentity=0;
    ID3D11Texture2D* mask=nullptr; // owned reference; only requested rect defined
};
using ResolveFn=HRESULT(__cdecl*)(ID3D11DeviceContext*,const RequestV1*,ResultV1*);
inline bool Usable(const RequestV1& r,const ResultV1& o){return o.byteSize==sizeof(o)&&o.version==1&&o.mask&&
    o.sequence==r.sequence&&o.eye==r.eye&&r.mainDepthIdentity&&o.mainDepthIdentity==r.mainDepthIdentity;}
static_assert(sizeof(ResultV1)==32);

// Optional fused producer. The input is the live D24 main depth, not the R32
// intermediate accepted by Resolve. Each result owns two references; only the
// requested rectangle is defined and must be consumed before another Extract.
struct ExtractRequestV1 {
    uint32_t byteSize=sizeof(ExtractRequestV1),version=1,sequence=0,eye=0;
    uint64_t mainDepthIdentity=0;
    ID3D11Texture2D* mainDepth=nullptr;
    D3D11_BOX rect{};
};
struct ExtractResultV1 {
    uint32_t byteSize=sizeof(ExtractResultV1),version=1,sequence=0,eye=0;
    uint64_t mainDepthIdentity=0;
    ID3D11Texture2D* depth=nullptr;
    ID3D11Texture2D* mask=nullptr;
};
static_assert(sizeof(ExtractRequestV1)==56 && sizeof(ExtractResultV1)==40);
inline constexpr char ExtractExportName[]="OCUAFWNativeHandsExtractDepthV1";
using ExtractFn=HRESULT(__cdecl*)(ID3D11DeviceContext*,const ExtractRequestV1*,ExtractResultV1*);
inline bool Usable(const ExtractRequestV1& r,const ExtractResultV1& o){return o.byteSize==sizeof(o)&&o.version==1&&o.depth&&o.mask&&
    o.sequence==r.sequence&&o.eye==r.eye&&r.mainDepthIdentity&&o.mainDepthIdentity==r.mainDepthIdentity;}
inline constexpr char ExtractShader[]=R"(
Texture2D<uint> coverage:register(t0); Texture2D<float> materialZ:register(t1);
Texture2D<float> finalZ:register(t2); RWTexture2D<uint> result:register(u0);
RWTexture2D<float> extracted:register(u1);
cbuffer Bounds:register(b0){uint2 origin;uint2 extent;};
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){
 if(any(id.xy>=extent))return;uint2 p=id.xy+origin;float b=finalZ[p];
 extracted[p]=b;
 [branch]if(coverage[p]!=255 || !(b>=0 && b<1)){result[p]=0;return;}
 float a=materialZ[p];
 result[p]=(a>=0 && a<1 && abs(a-b)<=1.1920928955078125e-7)?255:0;
})";

class Visibility {
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> deferred_;
    ComPtr<ID3D11Texture2D> depth_,mask_,coverage_,final_;
    ComPtr<ID3D11ShaderResourceView> depthView_,coverageView_,finalView_;
    ComPtr<ID3D11UnorderedAccessView> output_;
    ComPtr<ID3D11ComputeShader> shader_;
    ComPtr<ID3D11Buffer> bounds_;
    ComPtr<ID3D11Texture2D> extracted_,rawFinal_;
    ComPtr<ID3D11UnorderedAccessView> extractedOutput_;
    ComPtr<ID3D11ShaderResourceView> rawFinalView_;
    ComPtr<ID3D11ComputeShader> extractShader_;
    ID3D11DeviceContext* context_=nullptr;
    uint32_t sequence_=0;uint64_t identity_=0;UINT width_=0,height_=0;bool valid_=false;
    bool Allocate(ID3D11Device* d,UINT w,UINT h){
        if(device_.Get()==d&&width_==w&&height_==h&&shader_&&mask_)return true;
        Release();device_=d;width_=w;height_=h;
        D3D11_TEXTURE2D_DESC t{};t.Width=w;t.Height=h;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
        t.Format=DXGI_FORMAT_R24G8_TYPELESS;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SHADER_RESOURCE_VIEW_DESC s{};s.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        s.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;s.Texture2D.MipLevels=1;
        if(FAILED(d->CreateTexture2D(&t,nullptr,&depth_))||FAILED(d->CreateShaderResourceView(depth_.Get(),&s,&depthView_)))return false;
        t.Format=DXGI_FORMAT_R8_UINT;t.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        if(FAILED(d->CreateTexture2D(&t,nullptr,&mask_))||FAILED(d->CreateUnorderedAccessView(mask_.Get(),nullptr,&output_))||
           FAILED(d->CreateDeferredContext(0,&deferred_)))return false;
        D3D11_BUFFER_DESC b{};b.ByteWidth=16;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(d->CreateBuffer(&b,nullptr,&bounds_)))return false;
        constexpr char text[]=R"(
Texture2D<uint> coverage:register(t0); Texture2D<float> materialZ:register(t1);
Texture2D<float> finalZ:register(t2); RWTexture2D<uint> result:register(u0);
cbuffer Bounds:register(b0){uint2 origin;uint2 extent;};
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){
 if(any(id.xy>=extent))return;uint2 p=id.xy+origin;float a=materialZ[p],b=finalZ[p];
 result[p]=(coverage[p]==255 && a>=0 && a<1 && b>=0 && b<1 &&
  abs(a-b)<=1.1920928955078125e-7)?255:0;
})";
        ComPtr<ID3DBlob> code,error;
        return SUCCEEDED(D3DCompile(text,sizeof(text)-1,nullptr,nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_IEEE_STRICTNESS,0,&code,&error))&&
            SUCCEEDED(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader_));
    }
public:
    uint64_t snapshots=0,resolves=0;
    void Release(){device_.Reset();deferred_.Reset();depth_.Reset();mask_.Reset();coverage_.Reset();final_.Reset();
        depthView_.Reset();coverageView_.Reset();finalView_.Reset();output_.Reset();shader_.Reset();bounds_.Reset();
        extracted_.Reset();extractedOutput_.Reset();rawFinal_.Reset();rawFinalView_.Reset();extractShader_.Reset();
        context_=nullptr;width_=height_=0;valid_=false;}
    void Invalidate(){valid_=false;}
    uint64_t Bytes()const{return uint64_t(width_)*height_*(extracted_?9:5);}
    bool Snapshot(ID3D11DeviceContext* c,uint32_t seq,uint64_t identity,ID3D11Texture2D* coverage,ID3D11Texture2D* depth){
        valid_=false;
        if(!c||!coverage||!depth||!identity||identity!=reinterpret_cast<uint64_t>(depth)||
           c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!afw_native_coverage::Unpredicated(c))return false;
        D3D11_TEXTURE2D_DESC z{},m{};depth->GetDesc(&z);coverage->GetDesc(&m);
        if(!z.Width||z.Width%2||!z.Height||uint64_t(z.Width)*z.Height*10>256ull*1024*1024||
           z.Format!=DXGI_FORMAT_R24G8_TYPELESS||z.ArraySize!=1||z.MipLevels!=1||z.SampleDesc.Count!=1||
           m.Format!=DXGI_FORMAT_R8_UINT||m.Width!=z.Width||m.Height!=z.Height||m.ArraySize!=1||m.MipLevels!=1||m.SampleDesc.Count!=1)return false;
        ComPtr<ID3D11Device> dev,zd,md;c->GetDevice(&dev);depth->GetDevice(&zd);coverage->GetDevice(&md);
        if(dev!=zd||dev!=md||!Allocate(dev.Get(),z.Width,z.Height))return false;
        if(coverage_.Get()!=coverage){coverageView_.Reset();coverage_=coverage;
            if(FAILED(dev->CreateShaderResourceView(coverage,nullptr,&coverageView_)))return false;}
        if(!coverageView_)return false;
        // CopyResource changes no caller pipeline bindings. The source is the
        // retained original depth at the first downstream material boundary.
        c->CopyResource(depth_.Get(),depth);context_=c;sequence_=seq;identity_=identity;valid_=true;++snapshots;return true;
    }
    HRESULT Resolve(ID3D11DeviceContext* c,const RequestV1& r,ResultV1& out){
        out=ResultV1{};
        if(!valid_||c!=context_||r.byteSize!=sizeof(r)||r.version!=1||r.sequence!=sequence_||r.eye>1||
           r.mainDepthIdentity!=identity_||!r.finalDepth||!afw_native_coverage::Unpredicated(c))return S_FALSE;
        D3D11_TEXTURE2D_DESC z{};r.finalDepth->GetDesc(&z);ComPtr<ID3D11Device> dev;r.finalDepth->GetDevice(&dev);
        const D3D11_BOX rect{r.eye*width_/2,0,0,(r.eye+1)*width_/2,height_,1};
        if(dev!=device_||z.Width!=width_||z.Height!=height_||z.Format!=DXGI_FORMAT_R32_FLOAT||z.ArraySize!=1||z.MipLevels!=1||
           z.SampleDesc.Count!=1||memcmp(&r.rect,&rect,sizeof(rect)))return E_INVALIDARG;
        if(final_.Get()!=r.finalDepth){finalView_.Reset();final_=r.finalDepth;
            if(FAILED(device_->CreateShaderResourceView(final_.Get(),nullptr,&finalView_)))return E_FAIL;}
        if(!finalView_)return E_FAIL;
        const UINT bounds[]{rect.left,rect.top,width_/2,height_};
        deferred_->SetPredication(nullptr,FALSE);deferred_->UpdateSubresource(bounds_.Get(),0,nullptr,bounds,0,0);
        ID3D11ShaderResourceView* srvs[]{coverageView_.Get(),depthView_.Get(),finalView_.Get()};
        auto* uav=output_.Get();auto* cb=bounds_.Get();deferred_->CSSetShader(shader_.Get(),nullptr,0);
        deferred_->CSSetShaderResources(0,3,srvs);deferred_->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
        deferred_->CSSetConstantBuffers(0,1,&cb);deferred_->Dispatch((width_/2+7)/8,(height_+7)/8,1);
        ComPtr<ID3D11CommandList> list;if(FAILED(deferred_->FinishCommandList(FALSE,&list)))return E_FAIL;
        c->ExecuteCommandList(list.Get(),TRUE);++resolves;
        out.sequence=sequence_;out.eye=r.eye;out.mainDepthIdentity=identity_;out.mask=mask_.Get();out.mask->AddRef();return S_OK;
    }
    HRESULT Extract(ID3D11DeviceContext* c,const ExtractRequestV1& r,ExtractResultV1& out){
        out=ExtractResultV1{};
        if(!valid_||c!=context_||r.byteSize!=sizeof(r)||r.version!=1||r.sequence!=sequence_||r.eye>1||
           r.mainDepthIdentity!=identity_||!r.mainDepth||reinterpret_cast<uint64_t>(r.mainDepth)!=identity_||
           !afw_native_coverage::Unpredicated(c))return S_FALSE;
        D3D11_TEXTURE2D_DESC z{};r.mainDepth->GetDesc(&z);ComPtr<ID3D11Device> dev;r.mainDepth->GetDevice(&dev);
        const D3D11_BOX rect{r.eye*width_/2,0,0,(r.eye+1)*width_/2,height_,1};
        if(dev!=device_||z.Width!=width_||z.Height!=height_||z.Format!=DXGI_FORMAT_R24G8_TYPELESS||
           !(z.BindFlags&D3D11_BIND_SHADER_RESOURCE)||z.ArraySize!=1||z.MipLevels!=1||z.SampleDesc.Count!=1||
           memcmp(&r.rect,&rect,sizeof(rect)))return E_INVALIDARG;
        // A failed optional allocation leaves the existing Resolve path usable.
        if(!extractShader_){
#ifdef OCU_AFW_DEPTH_HANDS_BYTECODE
            if(FAILED(device_->CreateComputeShader(afw_depth_hands_bytecode::Code,
                sizeof(afw_depth_hands_bytecode::Code),nullptr,&extractShader_)))return E_FAIL;
#else
            // Standalone/reference builds only. The SKSE target embeds bytecode.
            ComPtr<ID3DBlob> code,error;
            if(FAILED(D3DCompile(ExtractShader,sizeof(ExtractShader)-1,nullptr,nullptr,nullptr,"main","cs_5_0",
                D3DCOMPILE_IEEE_STRICTNESS,0,&code,&error))||FAILED(device_->CreateComputeShader(
                code->GetBufferPointer(),code->GetBufferSize(),nullptr,&extractShader_)))return E_FAIL;
#endif
        }
        if(!extracted_||!extractedOutput_){
            extracted_.Reset();extractedOutput_.Reset();
            D3D11_TEXTURE2D_DESC d{};d.Width=width_;d.Height=height_;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_R32_FLOAT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
            if(FAILED(device_->CreateTexture2D(&d,nullptr,&extracted_))||
               FAILED(device_->CreateUnorderedAccessView(extracted_.Get(),nullptr,&extractedOutput_)))return E_FAIL;
        }
        if(rawFinal_.Get()!=r.mainDepth||!rawFinalView_){
            rawFinalView_.Reset();rawFinal_=r.mainDepth;
            D3D11_SHADER_RESOURCE_VIEW_DESC s{};s.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            s.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;s.Texture2D.MipLevels=1;
            if(FAILED(device_->CreateShaderResourceView(rawFinal_.Get(),&s,&rawFinalView_)))return E_FAIL;
        }
        const UINT bounds[]{rect.left,rect.top,width_/2,height_};
        // Restore the entire immediate-context pipeline, including CB ranges,
        // shader class instances, predication and targets, exactly as Resolve.
        deferred_->ClearState();deferred_->SetPredication(nullptr,FALSE);
        deferred_->UpdateSubresource(bounds_.Get(),0,nullptr,bounds,0,0);
        ID3D11ShaderResourceView* srvs[]{coverageView_.Get(),depthView_.Get(),rawFinalView_.Get()};
        ID3D11UnorderedAccessView* uavs[]{output_.Get(),extractedOutput_.Get()};auto* cb=bounds_.Get();
        deferred_->CSSetShader(extractShader_.Get(),nullptr,0);deferred_->CSSetShaderResources(0,3,srvs);
        deferred_->CSSetUnorderedAccessViews(0,2,uavs,nullptr);deferred_->CSSetConstantBuffers(0,1,&cb);
        deferred_->Dispatch((width_/2+7)/8,(height_+7)/8,1);
        ComPtr<ID3D11CommandList> list;if(FAILED(deferred_->FinishCommandList(FALSE,&list)))return E_FAIL;
        c->ExecuteCommandList(list.Get(),TRUE);++resolves;
        out.sequence=sequence_;out.eye=r.eye;out.mainDepthIdentity=identity_;
        out.depth=extracted_.Get();out.depth->AddRef();out.mask=mask_.Get();out.mask->AddRef();return S_OK;
    }
};
}
