#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <array>

// Experimental original-draw routing, not a native-layer/visibility ABI.
// S_OK means the callback ran EXACTLY ONCE, synchronously. Any other result
// means it did not run: the caller must issue its ordinary AFW draw instead.
// The callback must issue only the original draw, without changing bindings,
// throwing, presenting, or retaining the request. Original PS/GS/instances,
// alpha discard, depth testing, sample mask and predication stay in effect.
namespace afw_scene_depth {
inline constexpr char EnabledExport[] = "OCUAFWNativeSceneDepthEnabledV1";
inline constexpr char DrawExport[] = "OCUAFWNativeSceneDepthDrawV1";
// Optional read-only view of already-completed backend GPU timestamp queries.
// No synthetic fallback and no GetData/Flush/wait in this exported reader.
inline constexpr char PerfExport[] = "OCUAFWNativeSceneDepthPerfV1";
// Explicit short-lived timing lease, refreshed once/control frame by the
// request-gated trial. Ordinary play and diagnostics do not issue timestamps.
inline constexpr char PerfControlExport[] = "OCUAFWNativeSceneDepthPerfControlV1";
using PerfControlFn=void(__cdecl*)(bool);
struct PerformanceV1 {
    uint32_t byteSize=sizeof(PerformanceV1), version=1;
    uint64_t serial=0, beginTickMs=0;
    float gpuElapsedMs=0;
    uint32_t reserved=0;
};
static_assert(sizeof(PerformanceV1)==32);
using PerfFn=bool(__cdecl*)(PerformanceV1*);
using EnabledFn = bool(__cdecl*)();
using DrawCallback = void(__cdecl*)(void*);
struct RequestV1 {
    uint32_t byteSize = sizeof(RequestV1), version = 1, sequence = 0, reserved = 0;
    uint64_t mainDepthIdentity = 0;
    DrawCallback draw = nullptr;
    void* user = nullptr;
};
using DrawFn = HRESULT(__cdecl*)(ID3D11DeviceContext*, const RequestV1*);
static_assert(sizeof(RequestV1) == 40);
inline bool Valid(const RequestV1& r) {
    return r.byteSize == sizeof(r) && r.version == 1 && !r.reserved &&
        r.mainDepthIdentity && r.draw;
}

enum class Reject : uint32_t {
    None, Context, Target, Layout, DepthState, ColorWrites, AlphaToCoverage,
    SideEffects, Count
};

// Deliberately conservative. Being in BSUtilityShader is NOT evidence of a
// depth-only pass: it can also render shadow masks, normals, maps, etc.
// Every bound RTV is checked, including a nonzero slot with slot zero null.
// No resources are allocated or copied and no state is changed by this check.
inline Reject Classify(ID3D11DeviceContext* c, uint64_t identity) {
    using Microsoft::WRL::ComPtr;
    if (!c || !identity || c->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return Reject::Context;
    ComPtr<ID3D11DepthStencilView> dsv;
    std::array<ComPtr<ID3D11RenderTargetView>, 8> rt;
    ID3D11RenderTargetView* raw[8]{};
    c->OMGetRenderTargets(8, raw, &dsv);
    for (size_t i=0; i<rt.size(); ++i) rt[i].Attach(raw[i]);
    ComPtr<ID3D11Resource> resource;
    if (dsv) dsv->GetResource(&resource);
    if (!resource || reinterpret_cast<uint64_t>(resource.Get()) != identity) return Reject::Target;
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource.As(&texture))) return Reject::Layout;
    D3D11_TEXTURE2D_DESC td{}; texture->GetDesc(&td);
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{}; dsv->GetDesc(&vd);
    // Ordinary, single-sample, full-size double-wide depth only for now.
    const bool format = (td.Format == DXGI_FORMAT_R24G8_TYPELESS && vd.Format == DXGI_FORMAT_D24_UNORM_S8_UINT) ||
        (td.Format == DXGI_FORMAT_R32_TYPELESS && vd.Format == DXGI_FORMAT_D32_FLOAT) ||
        (td.Format == DXGI_FORMAT_D24_UNORM_S8_UINT && vd.Format == td.Format) ||
        (td.Format == DXGI_FORMAT_D32_FLOAT && vd.Format == td.Format);
    if (!format || !td.Width || (td.Width & 1) || !td.Height || td.MipLevels != 1 || td.ArraySize != 1 ||
        td.SampleDesc.Count != 1 || vd.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2D || vd.Flags || vd.Texture2D.MipSlice)
        return Reject::Layout;
    ComPtr<ID3D11DepthStencilState> ds; UINT ref{};
    c->OMGetDepthStencilState(&ds, &ref);
    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable=TRUE; depth.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL; depth.DepthFunc=D3D11_COMPARISON_LESS;
    if (ds) ds->GetDesc(&depth);
    if (!depth.DepthEnable || depth.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ALL || depth.StencilEnable ||
        (depth.DepthFunc != D3D11_COMPARISON_LESS && depth.DepthFunc != D3D11_COMPARISON_LESS_EQUAL))
        return Reject::DepthState;
    ComPtr<ID3D11BlendState> blend; FLOAT factors[4]{}; UINT mask{};
    c->OMGetBlendState(&blend, factors, &mask);
    D3D11_BLEND_DESC bd{};
    for (auto& b : bd.RenderTarget) b.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    if (blend) blend->GetDesc(&bd);
    if (bd.AlphaToCoverageEnable) return Reject::AlphaToCoverage;
    for (size_t i=0; i<rt.size(); ++i)
        if (rt[i] && bd.RenderTarget[bd.IndependentBlendEnable ? i : 0].RenderTargetWriteMask)
            return Reject::ColorWrites;
    ID3D11Buffer* so[4]{}; c->SOGetTargets(4,so);
    bool sideEffects=false;
    for (auto* p : so) if (p) { sideEffects=true; p->Release(); }
    ComPtr<ID3D11Device> device; c->GetDevice(&device);
    const UINT slots=device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1 ? D3D11_1_UAV_SLOT_COUNT : 8;
    ID3D11UnorderedAccessView* uavs[D3D11_1_UAV_SLOT_COUNT]{};
    c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,slots,uavs);
    for (auto* p : uavs) if (p) { sideEffects=true; p->Release(); }
    return sideEffects ? Reject::SideEffects : Reject::None;
}

using SetRaster = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11RasterizerState*);
using SetScissors = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, const D3D11_RECT*);

// Called only AFTER owner/sequence/main-target validation and Classify(). Use
// OC's original setter trampolines; the public setters would reapply clipping
// and/or overwrite the remembered game state. Do not change OM/viewport or the
// bridge's global eye-skip flag. A null game rasterizer means D3D default.
inline HRESULT Issue(ID3D11DeviceContext* c, const RequestV1& r,
    ID3D11RasterizerState* gameRaster, UINT count, const D3D11_RECT* scissors,
    SetRaster setRaster, SetScissors setScissors) {
    if (!c || !Valid(r) || !setRaster || !setScissors || count > 16 || (count && !scissors)) return E_INVALIDARG;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> effective;
    c->RSGetState(&effective);
    std::array<D3D11_RECT,16> old{}; UINT oldCount=16;
    c->RSGetScissorRects(&oldCount,old.data());
    struct Restore {
        ID3D11DeviceContext* c; SetRaster rs; SetScissors sc;
        ID3D11RasterizerState* raster; UINT count; const D3D11_RECT* rectangles;
        ~Restore() { rs(c,raster); sc(c,count,count ? rectangles : nullptr); }
    } restore{c,setRaster,setScissors,effective.Get(),oldCount,old.data()};
    setRaster(c,gameRaster); setScissors(c,count,count ? scissors : nullptr);
    r.draw(r.user);
    return S_OK;
}
} // namespace afw_scene_depth
