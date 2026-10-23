#pragma once
#include "AFWNativeSceneDepth.h"
#include <d3d11_1.h>

// Request-gated original HDR/fog transfer for the native-hands candidate. The
// engine's named image-space Render scope is supplied by SKSE; a six-index
// draw or the presence of kMAIN depth alone is NEVER enough to opt in.
// This is not a general post-processing/world-color exemption or a replay.
namespace afw_native_image_space {
inline constexpr char DrawExport[]="OCUAFWNativeImageSpaceDrawV1";
enum class Pass : uint32_t { None=0, HDRTonemapBlendCinematic=1, HDRTonemapBlendCinematicFade=2, SAOCompositeFog=3 };
struct RequestV1 {
    uint32_t byteSize=sizeof(RequestV1),version=1,sequence=0,reserved=0;
    uint64_t mainDepthIdentity=0;
    afw_scene_depth::DrawCallback draw=nullptr;
    void* user=nullptr;
    Pass pass=Pass::None;
    uint32_t indexCount=0,startIndex=0;
    int32_t baseVertex=0;
    afw_scene_depth::RequestV1 Original()const {
        afw_scene_depth::RequestV1 r;r.sequence=sequence;r.mainDepthIdentity=mainDepthIdentity;r.draw=draw;r.user=user;return r;
    }
};
static_assert(sizeof(RequestV1)==56);
using DrawFn=HRESULT(__cdecl*)(ID3D11DeviceContext*,const RequestV1*);
inline bool Valid(const RequestV1& r) {
    return r.byteSize==sizeof(r)&&r.version==1&&!r.reserved&&r.mainDepthIdentity&&r.draw&&
        (r.pass==Pass::HDRTonemapBlendCinematic||r.pass==Pass::HDRTonemapBlendCinematicFade||r.pass==Pass::SAOCompositeFog)&&
        r.indexCount==6&&!r.startIndex&&!r.baseVertex;
}
enum class Reject { None,Domain,Context,Target,Layout,Viewport,Geometry,Depth,Blend,Shader,SideEffects,Predicate,Count };

// No GPU allocation/readback, guessed resource IDs, shader substitution, or
// binding changes. Conservative captured native-HDR/fog layouts only; unknown
// formats/layouts simply keep the ordinary AFW draw.
inline Reject Classify(ID3D11DeviceContext* c,const RequestV1& r) {
    using Microsoft::WRL::ComPtr;
    if(!Valid(r))return Reject::Domain;
    if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return Reject::Context;
    ComPtr<ID3D11DepthStencilView> dsv;ID3D11RenderTargetView* raw[8]{};
    c->OMGetRenderTargets(8,raw,&dsv);
    std::array<ComPtr<ID3D11RenderTargetView>,8> targets;
    for(unsigned i=0;i<8;++i)targets[i].Attach(raw[i]);
    if(!dsv||!targets[0])return Reject::Target;
    for(unsigned i=1;i<8;++i)if(targets[i])return Reject::Target;
    ComPtr<ID3D11Resource> depthResource;dsv->GetResource(&depthResource);
    if(reinterpret_cast<uint64_t>(depthResource.Get())!=r.mainDepthIdentity)return Reject::Target;
    ComPtr<ID3D11Texture2D> depth;if(FAILED(depthResource.As(&depth)))return Reject::Layout;
    D3D11_TEXTURE2D_DESC zd{};depth->GetDesc(&zd);D3D11_DEPTH_STENCIL_VIEW_DESC zv{};dsv->GetDesc(&zv);
    const auto single=[](const D3D11_TEXTURE2D_DESC& d){return d.Width&&!(d.Width&1)&&d.Height&&
        d.MipLevels==1&&d.ArraySize==1&&d.SampleDesc.Count==1;};
    if(!single(zd)||zd.Format!=DXGI_FORMAT_R24G8_TYPELESS||zv.Format!=DXGI_FORMAT_D24_UNORM_S8_UINT||
        zv.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||zv.Texture2D.MipSlice||zv.Flags)return Reject::Layout;
    ComPtr<ID3D11Resource> destination;targets[0]->GetResource(&destination);
    ComPtr<ID3D11Texture2D> color;if(FAILED(destination.As(&color)))return Reject::Layout;
    D3D11_TEXTURE2D_DESC cd{};color->GetDesc(&cd);D3D11_RENDER_TARGET_VIEW_DESC cv{};targets[0]->GetDesc(&cv);
    const bool fog=r.pass==Pass::SAOCompositeFog;
    const auto colorFormat=fog?DXGI_FORMAT_R11G11B10_FLOAT:DXGI_FORMAT_R8G8B8A8_UNORM;
    if(!single(cd)||cd.Width!=zd.Width||cd.Height!=zd.Height||cd.Format!=colorFormat||
        cv.Format!=cd.Format||cv.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||cv.Texture2D.MipSlice)return Reject::Layout;
    const auto fullSource=[&](UINT slot,DXGI_FORMAT resourceFormat,DXGI_FORMAT viewFormat){
        ComPtr<ID3D11ShaderResourceView> view;c->PSGetShaderResources(slot,1,&view);if(!view)return Reject::Target;
        ComPtr<ID3D11Resource> source;view->GetResource(&source);
        if(source==destination||source==depthResource)return Reject::Target;
        ComPtr<ID3D11Texture2D> input;if(FAILED(source.As(&input)))return Reject::Layout;
        D3D11_TEXTURE2D_DESC sd{};input->GetDesc(&sd);D3D11_SHADER_RESOURCE_VIEW_DESC sv{};view->GetDesc(&sv);
        if(!single(sd)||sd.Width!=zd.Width||sd.Height!=zd.Height||sd.Format!=resourceFormat||
            sv.Format!=viewFormat||sv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
            sv.Texture2D.MostDetailedMip||sv.Texture2D.MipLevels!=1)return Reject::Layout;
        return Reject::None;
    };
    // HDR: smaller bloom t0, full-grid scene t1. Fog: full-grid HDR scene t0,
    // RGBA8 SAO t1, and a separate typeless D24 texture through its R24 SRV t2.
    // SAOFog/SAO are not this named pass and cannot opt in through layout alone.
    auto sourceReason=fullSource(fog?0:1,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT);
    if(sourceReason!=Reject::None)return sourceReason;
    if(fog){
        sourceReason=fullSource(1,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM);
        if(sourceReason!=Reject::None)return sourceReason;
        sourceReason=fullSource(2,DXGI_FORMAT_R24G8_TYPELESS,DXGI_FORMAT_R24_UNORM_X8_TYPELESS);
        if(sourceReason!=Reject::None)return sourceReason;
    }
    UINT viewCount=16;std::array<D3D11_VIEWPORT,16> views{};c->RSGetViewports(&viewCount,views.data());
    const auto& v=views[0];
    if(viewCount!=1||v.TopLeftX!=0||v.TopLeftY!=0||v.Width!=float(zd.Width)||v.Height!=float(zd.Height)||
        v.MinDepth!=0||v.MaxDepth!=1)return Reject::Viewport;
    D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);
    ComPtr<ID3D11Buffer> ib,vb;DXGI_FORMAT indexFormat{};UINT indexOffset{},stride{},vertexOffset{};
    c->IAGetIndexBuffer(&ib,&indexFormat,&indexOffset);c->IAGetVertexBuffers(0,1,&vb,&stride,&vertexOffset);
    if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST||!ib||!vb||indexFormat!=DXGI_FORMAT_R16_UINT||
        indexOffset||stride!=20||vertexOffset)return Reject::Geometry;
    D3D11_BUFFER_DESC indexDesc{},vertexDesc{};ib->GetDesc(&indexDesc);vb->GetDesc(&vertexDesc);
    if(indexDesc.ByteWidth!=12||vertexDesc.ByteWidth!=80)return Reject::Geometry;
    ComPtr<ID3D11DepthStencilState> depthState;UINT ref{};c->OMGetDepthStencilState(&depthState,&ref);
    if(!depthState)return Reject::Depth;
    D3D11_DEPTH_STENCIL_DESC dd{};depthState->GetDesc(&dd);
    if(dd.DepthEnable)return Reject::Depth;
    // The captured HDR pass keeps Skyrim's hidden-area stencil test. It does
    // not write depth/stencil; removing this test would change native output.
    const auto hiddenArea=[](const D3D11_DEPTH_STENCILOP_DESC& f){return f.StencilFunc==D3D11_COMPARISON_NOT_EQUAL&&
        f.StencilFailOp==D3D11_STENCIL_OP_KEEP&&f.StencilDepthFailOp==D3D11_STENCIL_OP_KEEP&&f.StencilPassOp==D3D11_STENCIL_OP_KEEP;};
    if(dd.StencilEnable&&(ref!=255||dd.StencilReadMask!=255||!hiddenArea(dd.FrontFace)||!hiddenArea(dd.BackFace)))return Reject::Depth;
    ComPtr<ID3D11BlendState> blend;FLOAT factors[4]{};UINT sampleMask{};c->OMGetBlendState(&blend,factors,&sampleMask);
    D3D11_BLEND_DESC bd{};bd.RenderTarget[0].RenderTargetWriteMask=15;if(blend)blend->GetDesc(&bd);
    if(bd.AlphaToCoverageEnable||bd.RenderTarget[0].BlendEnable||bd.RenderTarget[0].RenderTargetWriteMask!=15||
        sampleMask!=0xffffffffu)return Reject::Blend;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;ComPtr<ID3D11GeometryShader> gs;
    ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> ds;
    c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);c->GSGetShader(&gs,nullptr,nullptr);
    c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
    if(!vs||!ps||gs||hs||ds)return Reject::Shader;
    ComPtr<ID3D11Predicate> predicate;BOOL predicateValue{};c->GetPredication(&predicate,&predicateValue);
    if(predicate)return Reject::Predicate;
    bool sideEffects=false;ID3D11Buffer* so[4]{};c->SOGetTargets(4,so);
    for(auto* p:so)if(p){sideEffects=true;p->Release();}
    ComPtr<ID3D11Device> device;c->GetDevice(&device);
    const UINT slots=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?D3D11_1_UAV_SLOT_COUNT:8;
    ID3D11UnorderedAccessView* uavs[D3D11_1_UAV_SLOT_COUNT]{};
    c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,slots,uavs);
    for(auto* p:uavs)if(p){sideEffects=true;p->Release();}
    return sideEffects?Reject::SideEffects:Reject::None;
}

// S_OK means the original callback ran exactly once, synchronously, under the
// ORIGINAL game raster. Every other result means no callback: caller issues
// its ordinary AFW draw. All effective AFW raster/scissors are restored, even
// when the callback throws (callbacks are contractually non-throwing).
inline HRESULT Issue(ID3D11DeviceContext* c,const RequestV1& r,ID3D11RasterizerState* gameRaster,
    UINT count,const D3D11_RECT* scissors,afw_scene_depth::SetRaster rs,afw_scene_depth::SetScissors sc,
    Reject* rejection=nullptr) {
    if(!c||!Valid(r)||!rs||!sc||count>16||(count&&!scissors))return E_INVALIDARG;
    const auto reason=Classify(c,r);if(rejection)*rejection=reason;
    if(reason!=Reject::None)return S_FALSE;
    return afw_scene_depth::Issue(c,r.Original(),gameRaster,count,scissors,rs,sc);
}
} // namespace afw_native_image_space
