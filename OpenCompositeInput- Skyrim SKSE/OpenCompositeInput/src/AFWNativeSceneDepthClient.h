#pragma once
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativeSceneDepth.h"
#include "AFWDrawObserver.h"

namespace afw_probe {
inline thread_local unsigned nativeSceneDepthIssuing = 0;
// Per-render-thread state. No shared bridge layout change or persistent target
// IDs. A current-frame, current-resource game depth clear is a prerequisite;
// it still does not prove that Utility covers every visible world primitive.
class NativeSceneDepthClient {
public:
    afw_scene_depth::EnabledFn enabledFn = nullptr;
    afw_scene_depth::DrawFn drawFn = nullptr;
    bool enabled = false;
    bool utility = false;
    bool observerFailed = false;
    uint32_t clearSequence = 0;
    uint64_t clearIdentity = 0;
    ID3D11DeviceContext* clearContext = nullptr; // used as identity, never dereferenced
    uint64_t requests=0, issued=0, rejected=0, missingClear=0;
    uint64_t observedDepthClears=0, matchedDepthClears=0;
    std::array<uint64_t,6> kinds{};

    void Refresh() {
        if (!enabledFn || !drawFn) {
            const auto module=GetModuleHandleW(L"openvr_api.dll");
            enabledFn=module ? reinterpret_cast<afw_scene_depth::EnabledFn>(GetProcAddress(module,afw_scene_depth::EnabledExport)) : nullptr;
            drawFn=module ? reinterpret_cast<afw_scene_depth::DrawFn>(GetProcAddress(module,afw_scene_depth::DrawExport)) : nullptr;
        }
        const bool next=enabledFn && drawFn && enabledFn();
        if (next != enabled) { utility=false; clearIdentity=0; clearContext=nullptr; }
        enabled=next;
    }
    void ObserveClear(ID3D11DeviceContext* c, ID3D11DepthStencilView* view,
        uint32_t sequence, uint64_t mainIdentity, UINT flags, float depth) {
        if (!enabled || !view || !(flags & D3D11_CLEAR_DEPTH)) return;
        ++observedDepthClears;
        Microsoft::WRL::ComPtr<ID3D11Resource> r; view->GetResource(&r);
        if (reinterpret_cast<uint64_t>(r.Get()) != mainIdentity) return;
        clearIdentity=0; clearContext=nullptr;
        D3D11_DEPTH_STENCIL_VIEW_DESC vd{}; view->GetDesc(&vd);
        if (depth != 1.0f || vd.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2D || vd.Texture2D.MipSlice || vd.Flags) return;
        clearSequence=sequence; clearIdentity=mainIdentity; clearContext=c;
        ++matchedDepthClears;
    }
    bool Try(ID3D11DeviceContext* c, uint32_t sequence, uint64_t mainIdentity, const ObservedDraw& d) {
        if (!enabled || !utility || nativeSceneDepthIssuing || !drawFn || !d.original) return false;
        ++requests;
        if (observerFailed) { ++rejected; return false; }
        if (!mainIdentity || mainIdentity != clearIdentity || sequence != clearSequence || c != clearContext) {
            ++missingClear; return false;
        }
        struct Call { ID3D11DeviceContext* c; const ObservedDraw* d; } call{c,&d};
        afw_scene_depth::RequestV1 r; r.sequence=sequence; r.mainDepthIdentity=mainIdentity; r.user=&call;
        r.draw=[](void* user) {
            const auto& call=*static_cast<Call*>(user);
            struct Guard { Guard(){++nativeSceneDepthIssuing;} ~Guard(){--nativeSceneDepthIssuing;} } guard;
            DrawObserverGuard observerGuard;
            call.d->Replay(call.c);
        };
        if (drawFn(c,&r) != S_OK) { ++rejected; return false; }
        ++issued; ++kinds[static_cast<size_t>(d.kind)]; return true;
    }
};
inline thread_local NativeSceneDepthClient nativeSceneDepth;
} // namespace afw_probe
