#pragma once
#include "AFWNativeMaterial.h"
#include <d3dcompiler.h>
#include <limits>

// Bounded diagnostic only, NOT a final-visible-player / native-layer ABI.
// An additional original PS draw into private MRT0 records finite color writes
// after shader discard and the ORIGINAL read-only EQUAL depth test. Black is
// coverage too. No replacement PS, geometric mask, dilation or stereo gather.
namespace afw_native_coverage {
using Microsoft::WRL::ComPtr;
inline constexpr char DrawExport[]="OCUAFWNativeCoverageDrawV1";
struct RequestV1 {
    uint32_t byteSize=sizeof(RequestV1),version=1;
    afw_scene_depth::RequestV1 original;
    ID3D11RenderTargetView* privateColor=nullptr;
    ID3D11BlendState* privateBlend=nullptr;
};
static_assert(sizeof(RequestV1)==64);
using DrawFn=HRESULT(__cdecl*)(ID3D11DeviceContext*,const RequestV1*);
using SetTargets=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,ID3D11RenderTargetView* const*,ID3D11DepthStencilView*);
inline bool Valid(const RequestV1& r){return r.byteSize==sizeof(r)&&r.version==1&&
    afw_scene_depth::Valid(r.original)&&r.privateColor&&r.privateBlend;}
inline bool ReadOnlyEqual(ID3D11DeviceContext* c){
    ComPtr<ID3D11DepthStencilState> ds;UINT ref{};c->OMGetDepthStencilState(&ds,&ref);
    if(!ds)return false;D3D11_DEPTH_STENCIL_DESC d{};ds->GetDesc(&d);
    return d.DepthEnable&&!d.StencilEnable&&d.DepthWriteMask==D3D11_DEPTH_WRITE_MASK_ZERO&&d.DepthFunc==D3D11_COMPARISON_EQUAL;
}
inline bool Unpredicated(ID3D11DeviceContext* c){ComPtr<ID3D11Predicate> p;BOOL v{};c->GetPredication(&p,&v);return !p;}
inline bool Classify(ID3D11DeviceContext* c,const RequestV1& r,afw_native_material::Targets& targets){
    if(!c||!Valid(r)||!ReadOnlyEqual(c)||!Unpredicated(c)||
       afw_native_material::Classify(c,r.original.mainDepthIdentity,targets)!=afw_native_material::Reject::None)return false;
    ComPtr<ID3D11Resource> resource;r.privateColor->GetResource(&resource);
    for(const auto& t:targets.resources)if(t==resource)return false;
    ComPtr<ID3D11Texture2D> tex;if(FAILED(resource.As(&tex)))return false;
    D3D11_TEXTURE2D_DESC d{};tex->GetDesc(&d);D3D11_RENDER_TARGET_VIEW_DESC v{};r.privateColor->GetDesc(&v);
    ComPtr<ID3D11Device> dev,owner,blendOwner;c->GetDevice(&dev);tex->GetDevice(&owner);r.privateBlend->GetDevice(&blendOwner);
    if(dev!=owner||dev!=blendOwner||d.Width!=targets.width||d.Height!=targets.height||d.Format!=DXGI_FORMAT_R11G11B10_FLOAT||
       d.ArraySize!=1||d.MipLevels!=1||d.SampleDesc.Count!=1||d.Usage!=D3D11_USAGE_DEFAULT||
       v.Format!=d.Format||v.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||v.Texture2D.MipSlice)return false;
    D3D11_BLEND_DESC b{};r.privateBlend->GetDesc(&b);
    if(b.AlphaToCoverageEnable||!b.IndependentBlendEnable)return false;
    for(unsigned i=0;i<8;++i)if(b.RenderTarget[i].BlendEnable||b.RenderTarget[i].RenderTargetWriteMask!=(i?0:7))return false;
    return true;
}
// Only after lease/domain + Classify. Public OM/RS setters are NOT suitable:
// OC's hooks would reapply one-eye clipping and change remembered game state.
// Exactly one additional callback, no writes to any original MRT or depth.
inline HRESULT Issue(ID3D11DeviceContext* c,const RequestV1& r,ID3D11RasterizerState* gameRaster,
    UINT n,const D3D11_RECT* rects,afw_scene_depth::SetRaster rs,afw_scene_depth::SetScissors sc,SetTargets om){
    if(!c||!Valid(r)||!rs||!sc||!om||n>16||(n&&!rects))return E_INVALIDARG;
    ID3D11RenderTargetView* raw[8]{};ComPtr<ID3D11DepthStencilView> ds;c->OMGetRenderTargets(8,raw,&ds);
    std::array<ComPtr<ID3D11RenderTargetView>,8> saved;for(unsigned i=0;i<8;++i)saved[i].Attach(raw[i]);
    ComPtr<ID3D11BlendState> blend;FLOAT factors[4]{};UINT samples{};c->OMGetBlendState(&blend,factors,&samples);
    struct Restore{ID3D11DeviceContext* c;SetTargets om;ID3D11RenderTargetView** rt;ID3D11DepthStencilView* ds;
        ID3D11BlendState* blend;const FLOAT* factors;UINT samples;
        ~Restore(){om(c,8,rt,ds);c->OMSetBlendState(blend,factors,samples);}
    } restore{c,om,raw,ds.Get(),blend.Get(),factors,samples};
    ID3D11RenderTargetView* privateTargets[8];for(unsigned i=0;i<8;++i)privateTargets[i]=i?raw[i]:r.privateColor;
    om(c,8,privateTargets,ds.Get());c->OMSetBlendState(r.privateBlend,factors,samples);
    return afw_scene_depth::Issue(c,r.original,gameRaster,n,rects,rs,sc);
}

// One reusable full SBS R11 surface + R8_UINT write-coverage surface. No game
// depth copy, readback, wait, or per-frame texture allocation. Resolve uses a private
// command list, preserving immediate-context state including CB ranges.
class Pass {
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11Texture2D> color_,mask_;
    ComPtr<ID3D11RenderTargetView> rt_;
    ComPtr<ID3D11ShaderResourceView> srv_;
    ComPtr<ID3D11UnorderedAccessView> uav_;
    ComPtr<ID3D11BlendState> blend_;
    ComPtr<ID3D11ComputeShader> resolve_;
    ComPtr<ID3D11DeviceContext> deferred_;
    ID3D11DeviceContext* context_=nullptr;
    UINT width_=0,height_=0;uint32_t sequence_=0;uint64_t identity_=0;
    bool active_=false,sealed_=false,failed_=false;
    uint64_t draws_=0;
    bool Allocate(ID3D11DeviceContext* c,UINT w,UINT h){
        if(!w||w%2||!h||uint64_t(w)*h*5>128ull*1024*1024)return false;
        ComPtr<ID3D11Device> dev;c->GetDevice(&dev);
        if(device_==dev&&width_==w&&height_==h&&rt_&&mask_&&resolve_&&deferred_)return true;
        Release();device_=dev;width_=w;height_=h;
        D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R11G11B10_FLOAT;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(dev->CreateTexture2D(&d,nullptr,&color_))||FAILED(dev->CreateRenderTargetView(color_.Get(),nullptr,&rt_))||
           FAILED(dev->CreateShaderResourceView(color_.Get(),nullptr,&srv_)))return false;
        d.Format=DXGI_FORMAT_R8_UINT;d.BindFlags=D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(dev->CreateTexture2D(&d,nullptr,&mask_))||FAILED(dev->CreateUnorderedAccessView(mask_.Get(),nullptr,&uav_)))return false;
        D3D11_BLEND_DESC b{};b.IndependentBlendEnable=TRUE;b.RenderTarget[0].RenderTargetWriteMask=7;
        if(FAILED(dev->CreateBlendState(&b,&blend_))||FAILED(dev->CreateDeferredContext(0,&deferred_)))return false;
        constexpr char shader[]=R"(
Texture2D<float3> WrittenColor:register(t0); RWTexture2D<uint> Coverage:register(u0);
[numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){uint w,h;Coverage.GetDimensions(w,h);
 if(p.x<w&&p.y<h)Coverage[p.xy]=all(isfinite(WrittenColor.Load(int3(p.xy,0))))?255:0;}
)";
        ComPtr<ID3DBlob> code,error;
        return SUCCEEDED(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_IEEE_STRICTNESS,0,&code,&error))&&
            SUCCEEDED(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&resolve_));
    }
public:
    uint64_t totalDraws=0,totalResolves=0,totalClears=0;
    void Release(){color_.Reset();mask_.Reset();rt_.Reset();srv_.Reset();uav_.Reset();blend_.Reset();resolve_.Reset();deferred_.Reset();device_.Reset();
        context_=nullptr;width_=height_=0;active_=sealed_=failed_=false;draws_=0;}
    bool Prepare(ID3D11DeviceContext* c,const afw_scene_depth::RequestV1& r,UINT w,UINT h,RequestV1& out){
        if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!afw_scene_depth::Valid(r)||!Unpredicated(c)||!ReadOnlyEqual(c))return false;
        if(active_&&sequence_==r.sequence){
            if(failed_||sealed_||context_!=c||identity_!=r.mainDepthIdentity||width_!=w||height_!=h){failed_=true;return false;}
        }else{
            if(!Allocate(c,w,h))return false;
            sequence_=r.sequence;identity_=r.mainDepthIdentity;context_=c;active_=true;sealed_=failed_=false;draws_=0;
            const float nan=std::numeric_limits<float>::quiet_NaN();const float clear[]{nan,nan,nan,nan};
            c->ClearRenderTargetView(rt_.Get(),clear);++totalClears;
        }
        out.original=r;out.privateColor=rt_.Get();out.privateBlend=blend_.Get();return true;
    }
    void Issued(bool success){if(success){++draws_;++totalDraws;}else failed_=true;}
    uint64_t Draws(uint32_t seq)const{return active_&&seq==sequence_&&!failed_?draws_:0;}
    bool Resolve(ID3D11DeviceContext* c,uint32_t seq){
        if(!active_||failed_||context_!=c||sequence_!=seq||!draws_||!Unpredicated(c))return false;
        if(sealed_)return true;
        // Deferred context owns ONLY these private resources. Finish(FALSE)
        // resets it; Execute(TRUE) restores the caller's complete D3D state.
        deferred_->SetPredication(nullptr,FALSE);deferred_->CSSetShader(resolve_.Get(),nullptr,0);
        auto* input=srv_.Get();auto* output=uav_.Get();deferred_->CSSetShaderResources(0,1,&input);
        deferred_->CSSetUnorderedAccessViews(0,1,&output,nullptr);deferred_->Dispatch((width_+7)/8,(height_+7)/8,1);
        ComPtr<ID3D11CommandList> list;
        if(FAILED(deferred_->FinishCommandList(FALSE,&list))){failed_=true;return false;}
        c->ExecuteCommandList(list.Get(),TRUE);sealed_=true;++totalResolves;return true;
    }
    ID3D11Texture2D* Mask(uint32_t seq)const{return active_&&sealed_&&!failed_&&seq==sequence_?mask_.Get():nullptr;}
    uint64_t Bytes()const{return uint64_t(width_)*height_*5;}
};
}
