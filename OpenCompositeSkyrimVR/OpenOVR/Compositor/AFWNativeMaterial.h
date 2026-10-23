#pragma once
#include "AFWNativeSceneDepth.h"
#include <d3d11_1.h>
#include <sstream>

// Development-only original-player material route. Not a Ready native layer.
// Ownership and a current retained depth epoch are established by SKSE. OC
// independently validates the live target, frame, bounded lease and state.
namespace afw_native_material {
inline constexpr char DrawExport[]="OCUAFWNativeMaterialDrawV1";
using RequestV1=afw_scene_depth::RequestV1;
using DrawFn=afw_scene_depth::DrawFn;
enum class Reject { None, Context, Target, Layout, Depth, Blend, Shader, SideEffects, Domain, Count };
inline constexpr DXGI_FORMAT Formats[]{DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R16G16_FLOAT,
    DXGI_FORMAT_R10G10B10A2_UNORM,DXGI_FORMAT_R10G10B10A2_UNORM,DXGI_FORMAT_R11G11B10_FLOAT,
    DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R16_UNORM};
struct Targets {
    std::array<Microsoft::WRL::ComPtr<ID3D11RenderTargetView>,8> views;
    std::array<Microsoft::WRL::ComPtr<ID3D11Resource>,8> resources;
    UINT width=0,height=0;
};
inline Reject Classify(ID3D11DeviceContext* c,uint64_t identity,Targets& t) {
    using Microsoft::WRL::ComPtr;
    if(!c || !identity || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE) return Reject::Context;
    ComPtr<ID3D11DepthStencilView> ds; ID3D11RenderTargetView* raw[8]{};
    c->OMGetRenderTargets(8,raw,&ds);
    for(unsigned i=0;i<8;++i)t.views[i].Attach(raw[i]);
    ComPtr<ID3D11Resource> r; if(ds)ds->GetResource(&r);
    if(reinterpret_cast<uint64_t>(r.Get())!=identity)return Reject::Target;
    ComPtr<ID3D11Texture2D> z; if(FAILED(r.As(&z)))return Reject::Layout;
    D3D11_TEXTURE2D_DESC d{};z->GetDesc(&d);
    D3D11_DEPTH_STENCIL_VIEW_DESC v{};ds->GetDesc(&v);
    if(!d.Width || d.Width%2 || !d.Height || d.ArraySize!=1 || d.MipLevels!=1 || d.SampleDesc.Count!=1 ||
       d.Format!=DXGI_FORMAT_R24G8_TYPELESS || v.Format!=DXGI_FORMAT_D24_UNORM_S8_UINT ||
       v.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D || v.Texture2D.MipSlice || v.Flags)return Reject::Layout;
    t.width=d.Width;t.height=d.Height;
    for(unsigned i=0;i<8;++i) {
        if(!t.views[i])return Reject::Layout;
        D3D11_RENDER_TARGET_VIEW_DESC vd{};t.views[i]->GetDesc(&vd);
        t.views[i]->GetResource(&t.resources[i]);ComPtr<ID3D11Texture2D> tex;
        if(FAILED(t.resources[i].As(&tex)))return Reject::Layout;
        tex->GetDesc(&d);
        if(d.Width!=t.width || d.Height!=t.height || d.ArraySize!=1 || d.MipLevels!=1 || d.SampleDesc.Count!=1 ||
           d.Format!=Formats[i] || vd.Format!=Formats[i] || vd.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || vd.Texture2D.MipSlice)
            return Reject::Layout;
        for(unsigned j=0;j<i;++j)if(t.resources[i]==t.resources[j])return Reject::Layout;
    }
    ComPtr<ID3D11DepthStencilState> state;UINT ref{};c->OMGetDepthStencilState(&state,&ref);
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;dd.DepthFunc=D3D11_COMPARISON_LESS;
    if(state)state->GetDesc(&dd);
    const bool prepassed=dd.DepthWriteMask==D3D11_DEPTH_WRITE_MASK_ZERO && dd.DepthFunc==D3D11_COMPARISON_EQUAL;
    const bool writable=dd.DepthWriteMask==D3D11_DEPTH_WRITE_MASK_ALL &&
        (dd.DepthFunc==D3D11_COMPARISON_LESS || dd.DepthFunc==D3D11_COMPARISON_LESS_EQUAL);
    if(!dd.DepthEnable || dd.StencilEnable || (!prepassed && !writable))return Reject::Depth;
    ComPtr<ID3D11BlendState> blend;FLOAT factors[4]{};UINT sampleMask{};
    c->OMGetBlendState(&blend,factors,&sampleMask);D3D11_BLEND_DESC bd{};
    for(auto& rt:bd.RenderTarget)rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    if(blend)blend->GetDesc(&bd);
    if(bd.AlphaToCoverageEnable)return Reject::Blend;
    // Captured original player passes leave albedo/reflectance alpha at the
    // game's clear value. SKSE requires their actual full current-frame clears;
    // never fabricate zero alpha or require the game to write unused channels.
    constexpr UINT needed[]{7,3,15,7,7,7,7,1};
    for(unsigned i=0;i<8;++i){const auto& rt=bd.RenderTarget[bd.IndependentBlendEnable?i:0];
        if(rt.BlendEnable || (rt.RenderTargetWriteMask&needed[i])!=needed[i])return Reject::Blend;}
    ComPtr<ID3D11PixelShader> ps;c->PSGetShader(&ps,nullptr,nullptr);if(!ps)return Reject::Shader;
    ID3D11Buffer* so[4]{};c->SOGetTargets(4,so);bool side=false;
    for(auto* p:so)if(p){side=true;p->Release();}
    ComPtr<ID3D11Device> dev;c->GetDevice(&dev);
    const UINT slots=dev->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?D3D11_1_UAV_SLOT_COUNT:8;
    ID3D11UnorderedAccessView* uavs[D3D11_1_UAV_SLOT_COUNT]{};
    c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,slots,uavs);
    for(auto* p:uavs)if(p){side=true;p->Release();}
    return side?Reject::SideEffects:Reject::None;
}

// Lock the target identities within a frame. Actual game ClearRenderTargetView
// calls initialize BOTH halves regardless of AFW scissor. SKSE's bounded
// shading trial requires all seven shading clears; RG motion is overwritten
// only on player coverage, with untouched background motion left uncertified.
// Do not issue extra clears or guess preserved alpha.
class Epoch {
    uint32_t sequence_=0,eye_=0;uint64_t identity_=0;
    ID3D11DeviceContext* context_=nullptr;
    std::array<Microsoft::WRL::ComPtr<ID3D11Resource>,8> resources_;
public:
    uint64_t epochs=0;
    HRESULT Prepare(ID3D11DeviceContext* c,const RequestV1& r,unsigned worldEye,const Targets& t) {
        if(!c || !afw_scene_depth::Valid(r) || worldEye>1 || !t.width || t.width%2 || !t.height)return E_INVALIDARG;
        for(unsigned i=0;i<8;++i)if(!t.views[i] || !t.resources[i])return E_INVALIDARG;
        if(context_==c && identity_==r.mainDepthIdentity && sequence_==r.sequence) {
            if(eye_!=worldEye)return S_FALSE;
            for(unsigned i=0;i<8;++i)if(resources_[i]!=t.resources[i])return S_FALSE;
            return S_OK;
        }
        sequence_=r.sequence;identity_=r.mainDepthIdentity;context_=c;eye_=worldEye;resources_=t.resources;++epochs;
        return S_OK;
    }
};

// Render-thread evidence, not a complete material/visibility certificate.
// Only FULL, unpredicated, original single-subresource RTV clears count. No
// ClearView partial rectangles, inferred clears, previous-frame defaults or
// readback. Strong refs prevent recycled addresses impersonating a clear.
class ClearTracker {
    // Keep the identity even when a clear cannot certify initialization. Losing
    // it here made repeated unsupported clears consume another slot each time.
    struct Entry {Microsoft::WRL::ComPtr<ID3D11Resource> resource;std::array<float,4> value{};unsigned reason=0;};
    std::array<Entry,64> entries_{};unsigned size_=0;uint32_t sequence_=0;
    ID3D11DeviceContext* context_=nullptr;bool overflow_=false;
public:
    uint64_t observed=0,accepted=0,predicated=0,unsupported=0,overflows=0;
    void Observe(ID3D11DeviceContext* c,uint32_t seq,ID3D11RenderTargetView* rt,const float* value) {
        if(!c || !rt || !value || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return;
        ++observed;
        if(sequence_!=seq || context_!=c){entries_={};size_=0;overflow_=false;sequence_=seq;context_=c;}
        Microsoft::WRL::ComPtr<ID3D11Resource> r;rt->GetResource(&r);
        // Reject a predicated clear conservatively, and invalidate earlier
        // evidence for this same resource if a later unsupported clear occurs.
        unsigned slot=0;while(slot<size_ && entries_[slot].resource!=r)++slot;
        if(slot==size_){if(size_==entries_.size()){overflow_=true;++overflows;return;}++size_;}
        entries_[slot].resource=r;entries_[slot].reason=2;
        Microsoft::WRL::ComPtr<ID3D11Predicate> pred;BOOL p{};c->GetPredication(&pred,&p);
        D3D11_RENDER_TARGET_VIEW_DESC v{};rt->GetDesc(&v);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;if(FAILED(r.As(&tex))){++unsupported;return;}
        D3D11_TEXTURE2D_DESC d{};tex->GetDesc(&d);
        if(pred){entries_[slot].reason=1;++predicated;return;}
        if(v.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || v.Texture2D.MipSlice ||
           d.MipLevels!=1 || d.ArraySize!=1 || d.SampleDesc.Count!=1){++unsupported;return;}
        entries_[slot].reason=0;++accepted;for(unsigned i=0;i<4;++i)entries_[slot].value[i]=value[i];
    }
    unsigned ValidMask(ID3D11DeviceContext* c,uint32_t seq,const Targets& t)const {
        if(c!=context_ || seq!=sequence_ || overflow_)return 0;
        unsigned mask=0;
        for(unsigned j=0;j<8;++j){const auto& r=t.resources[j];if(!r)continue;
            for(unsigned i=0;i<size_;++i)if(entries_[i].resource==r && !entries_[i].reason){mask|=1u<<j;break;}}
        return mask;
    }
    bool Matches(ID3D11DeviceContext* c,uint32_t seq,const Targets& t)const {return ValidMask(c,seq,t)==255;}
    std::array<float,4> Value(ID3D11Resource* r)const {
        for(unsigned i=0;i<size_;++i)if(entries_[i].resource.Get()==r && !entries_[i].reason)return entries_[i].value;
        return {};
    }
    std::string Report(ID3D11DeviceContext* c,uint32_t seq,const Targets& t)const {
        std::ostringstream s;s<<"draw_sequence="<<seq<<" clear_sequence="<<sequence_<<" context_matches="<<(c==context_)
            <<" clear_entries="<<size_<<" overflow="<<overflow_<<" valid_mask="<<ValidMask(c,seq,t)
            <<" observed="<<observed<<" accepted="<<accepted<<" predicated="<<predicated<<" unsupported="<<unsupported<<'\n';
        for(unsigned j=0;j<8;++j){s<<"mrt="<<j<<" identity="<<reinterpret_cast<uint64_t>(t.resources[j].Get())<<" clear_status=";
            const Entry* found=nullptr;for(unsigned i=0;i<size_;++i)if(entries_[i].resource==t.resources[j]){found=&entries_[i];break;}
            s<<(!found?"unobserved":found->reason==1?"predicated":found->reason==2?"unsupported_view":"valid")<<'\n';}
        return s.str();
    }
};
} // namespace afw_native_material
