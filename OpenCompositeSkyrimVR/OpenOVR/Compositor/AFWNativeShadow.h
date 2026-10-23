#pragma once
#include "AFWNativeMaterial.h"

// Request-gated lighting dependency experiment, NOT a production native layer.
// Learn t14 only at a validated original player material reader, then retain
// original writes to that exact resource in the NEXT frame. No persistent IDs,
// new shaders, synthetic clears, draw replay, or broad world-color exemption.
namespace afw_native_shadow {
inline constexpr char DrawExport[]="OCUAFWNativeShadowDrawV1";
struct RequestV1 {
    uint32_t byteSize=sizeof(RequestV1),version=1,sequence=0,reserved=0;
    uint64_t mainDepthIdentity=0,shadowIdentity=0;
    afw_scene_depth::DrawCallback draw=nullptr;
    void* user=nullptr;
    afw_scene_depth::RequestV1 Original()const {
        afw_scene_depth::RequestV1 r;r.sequence=sequence;r.mainDepthIdentity=mainDepthIdentity;r.draw=draw;r.user=user;return r;
    }
};
static_assert(sizeof(RequestV1)==48);
using DrawFn=HRESULT(__cdecl*)(ID3D11DeviceContext*,const RequestV1*);
inline bool Valid(const RequestV1& r){return r.byteSize==sizeof(r)&&r.version==1&&!r.reserved&&r.mainDepthIdentity&&r.shadowIdentity&&r.draw;}
enum class Reject {None, Domain, Target, Layout, Depth, Shader, SideEffects, Blend, Predicate, Count};

class Reader {
    Microsoft::WRL::ComPtr<ID3D11Resource> shadow_,depth_;
    ID3D11DeviceContext* context_=nullptr;
    uint32_t sequence_=0;
    UINT width_=0,height_=0;
public:
    uint64_t Identity()const{return reinterpret_cast<uint64_t>(shadow_.Get());}
    ID3D11Resource* Resource()const{return shadow_.Get();}
    void Reset(){shadow_.Reset();depth_.Reset();context_=nullptr;width_=height_=0;}
    // Caller must have classified the full eight-MRT player material layout.
    // Close the producer window even on invalid/missing input. Relearning is
    // cheap (six hand draws/frame) and strong refs prevent address recycling.
    bool Observe(ID3D11DeviceContext* c,uint32_t seq,uint64_t main,UINT width,UINT height){
        Reset();sequence_=seq;
        if(!c||!main||!width||width%2||!height||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> ds;c->OMGetRenderTargets(0,nullptr,&ds);
        if(ds)ds->GetResource(&depth_);
        if(reinterpret_cast<uint64_t>(depth_.Get())!=main){Reset();return false;}
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;c->PSGetShaderResources(14,1,&srv);
        if(!srv){Reset();return false;}
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};srv->GetDesc(&v);srv->GetResource(&shadow_);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        if(FAILED(shadow_.As(&tex))){Reset();return false;}
        D3D11_TEXTURE2D_DESC d{};tex->GetDesc(&d);
        if(v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||v.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||
           v.Texture2D.MostDetailedMip||v.Texture2D.MipLevels!=1||d.Format!=v.Format||
           d.Width!=width||d.Height!=height||d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||shadow_==depth_){Reset();return false;}
        context_=c;width_=width;height_=height;return true;
    }
    bool Open(ID3D11DeviceContext* c,uint32_t seq,uint64_t main)const{
        // Exactly the immediately preceding reader frame: never accept a stale
        // lease after a pause/loading/phase transition, or a write AFTER reader.
        return shadow_&&c==context_&&main==reinterpret_cast<uint64_t>(depth_.Get())&&uint32_t(seq-sequence_)==1;
    }
    bool Bound(ID3D11DeviceContext* c,uint32_t seq,uint64_t main)const{
        if(!Open(c,seq,main))return false;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rt;c->OMGetRenderTargets(1,&rt,nullptr);
        Microsoft::WRL::ComPtr<ID3D11Resource> r;if(rt)rt->GetResource(&r);return r==shadow_;
    }
    Reject Classify(ID3D11DeviceContext* c,const RequestV1& r)const{
        using Microsoft::WRL::ComPtr;
        if(!Valid(r)||!Open(c,r.sequence,r.mainDepthIdentity)||r.shadowIdentity!=Identity())return Reject::Domain;
        ComPtr<ID3D11DepthStencilView> ds;ID3D11RenderTargetView* raw[8]{};c->OMGetRenderTargets(8,raw,&ds);
        std::array<ComPtr<ID3D11RenderTargetView>,8> rt;for(unsigned i=0;i<8;++i)rt[i].Attach(raw[i]);
        ComPtr<ID3D11Resource> z,t;if(ds)ds->GetResource(&z);if(rt[0])rt[0]->GetResource(&t);
        if(z!=depth_||t!=shadow_)return Reject::Target;
        for(unsigned i=1;i<8;++i)if(rt[i])return Reject::Target;
        D3D11_RENDER_TARGET_VIEW_DESC rv{};rt[0]->GetDesc(&rv);
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};ds->GetDesc(&dv);
        if(rv.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||rv.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||rv.Texture2D.MipSlice||
           dv.Format!=DXGI_FORMAT_D24_UNORM_S8_UINT||dv.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||dv.Texture2D.MipSlice)return Reject::Layout;
        ComPtr<ID3D11DepthStencilState> state;UINT ref{};c->OMGetDepthStencilState(&state,&ref);
        D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;if(state)state->GetDesc(&dd);
        const auto keep=[](const D3D11_DEPTH_STENCILOP_DESC& f){return f.StencilFailOp==D3D11_STENCIL_OP_KEEP&&f.StencilDepthFailOp==D3D11_STENCIL_OP_KEEP&&f.StencilPassOp==D3D11_STENCIL_OP_KEEP;};
        if((dd.DepthEnable&&dd.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ZERO)||
           (dd.StencilEnable&&dd.StencilWriteMask&&(!keep(dd.FrontFace)||!keep(dd.BackFace))))return Reject::Depth;
        ComPtr<ID3D11PixelShader> ps;c->PSGetShader(&ps,nullptr,nullptr);if(!ps)return Reject::Shader;
        ComPtr<ID3D11BlendState> bs;FLOAT factors[4]{};UINT mask{};c->OMGetBlendState(&bs,factors,&mask);
        D3D11_BLEND_DESC bd{};bd.RenderTarget[0].RenderTargetWriteMask=15;if(bs)bs->GetDesc(&bd);
        // Original blending is safe only with separately verified game clear.
        if(bd.AlphaToCoverageEnable||!bd.RenderTarget[0].RenderTargetWriteMask||!mask)return Reject::Blend;
        ComPtr<ID3D11Predicate> pred;BOOL value{};c->GetPredication(&pred,&value);if(pred)return Reject::Predicate;
        ID3D11Buffer* so[4]{};c->SOGetTargets(4,so);bool side=false;for(auto* p:so)if(p){side=true;p->Release();}
        ComPtr<ID3D11Device> dev;c->GetDevice(&dev);const UINT slots=dev->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        ID3D11UnorderedAccessView* uavs[64]{};c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,slots,uavs);
        for(auto* p:uavs)if(p){side=true;p->Release();}
        return side?Reject::SideEffects:Reject::None;
    }
};
} // namespace afw_native_shadow
