#pragma once
#include <d3d11.h>
#include "AFWRenderDetail.h"
#include <MinHook.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <utility>

namespace afw_probe {
// Observe completed original clears, never fabricate or widen one. D3D11 may
// replace its public vtable entries; retain bounded function-body trampolines
// discovered at frame/setup/restore boundaries, not a mutable-slot patch.
// Unknown/conflicting hooks fail closed. Records live for the process lifetime.
template<class Tag=void> class DepthClearObserver {
public:
    using Callback=void(*)(ID3D11DeviceContext*,ID3D11DepthStencilView*,UINT,FLOAT,UINT8);
    static constexpr size_t Capacity=8;
    static bool Attach(ID3D11DeviceContext* c,Callback callback) {
        if(!callback||!AttachProfiler(c))return false;
        callback_=callback;return true;
    }
    static bool AttachProfiler(ID3D11DeviceContext* c) {
        if(failed_ || !c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE ||
            (context_.load() && context_.load()!=c)) return false;
        const auto target=(*reinterpret_cast<uintptr_t**>(c))[53];
        for(size_t i=0;i<count_;++i) if(records_[i].target==target) return true;
        if(count_==Capacity) { failed_=true; return false; }
        auto status=MH_Initialize();
        if(status!=MH_OK && status!=MH_ERROR_ALREADY_INITIALIZED) { failed_=true; return false; }
        auto& r=records_[count_];
        r.target=target;
        if(MH_CreateHook(reinterpret_cast<void*>(target),reinterpret_cast<void*>(Hooks()[count_]),
            reinterpret_cast<void**>(&r.original))!=MH_OK) { failed_=true; return false; }
        context_=c; ++count_;
        if(MH_EnableHook(reinterpret_cast<void*>(target))!=MH_OK) { failed_=true; callback_=nullptr; return false; }
        return true;
    }
    static size_t Count() { return count_; }
private:
    struct Record { uintptr_t target=0,original=0; };
    template<size_t I> static void STDMETHODCALLTYPE Clear(ID3D11DeviceContext* c,
        ID3D11DepthStencilView* d,UINT flags,FLOAT depth,UINT8 stencil) {
        const bool outer=recursion_++==0;
        {afw_render_detail::Scope profile(c,afw_runtime::GameTransfers,6,outer&&c==context_.load());
            reinterpret_cast<Callback>(records_[I].original)(c,d,flags,depth,stencil);}
        // Some public entry variants forward through another observed body.
        // Notify once, after the original call, on the selected context only.
        const auto callback=callback_.load();
        if(outer && c==context_.load() && callback) callback(c,d,flags,depth,stencil);
        --recursion_;
    }
    template<size_t... I> static auto MakeHooks(std::index_sequence<I...>) {
        return std::array<uintptr_t,Capacity>{reinterpret_cast<uintptr_t>(&Clear<I>)...};
    }
    static const auto& Hooks() { static const auto hooks=MakeHooks(std::make_index_sequence<Capacity>{}); return hooks; }
    static inline std::array<Record,Capacity> records_{};
    static inline size_t count_=0;
    static inline bool failed_=false;
    static inline std::atomic<ID3D11DeviceContext*> context_{};
    static inline std::atomic<Callback> callback_{};
    static inline thread_local unsigned recursion_=0;
};
} // namespace afw_probe
