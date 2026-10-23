#pragma once
#include <d3d11.h>
#include "AFWRenderDetail.h"
#include <MinHook.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <utility>
namespace afw_probe {
// Same bounded function-entry observation strategy as DepthClearObserver.
// Does not replace a mutable vtable slot or change an original clear.
template<class Tag=void> class ColorClearObserver {
public:
    using Callback=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11RenderTargetView*,const FLOAT*);
    static constexpr size_t Capacity=8;
    static bool Attach(ID3D11DeviceContext* c,Callback callback) {
        if(!callback||!AttachProfiler(c))return false;
        callback_=callback;return true;
    }
    // Independent passive timing may be installed during native stereo before
    // the retained-player observer becomes live. Do not claim its callback.
    static bool AttachProfiler(ID3D11DeviceContext* c) {
        if(failed_ || !c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE ||
           (context_.load() && context_.load()!=c))return false;
        const auto target=(*reinterpret_cast<uintptr_t**>(c))[50];
        for(size_t i=0;i<count_;++i)if(records_[i].target==target)return true;
        if(count_==Capacity){failed_=true;return false;}
        const auto status=MH_Initialize();if(status!=MH_OK && status!=MH_ERROR_ALREADY_INITIALIZED){failed_=true;return false;}
        auto& r=records_[count_];r.target=target;
        if(MH_CreateHook(reinterpret_cast<void*>(target),reinterpret_cast<void*>(Hooks()[count_]),
            reinterpret_cast<void**>(&r.original))!=MH_OK){failed_=true;return false;}
        context_=c;++count_;
        if(MH_EnableHook(reinterpret_cast<void*>(target))!=MH_OK){failed_=true;callback_=nullptr;return false;}
        return true;
    }
    static size_t Count(){return count_;}
private:
    struct Record{uintptr_t target=0,original=0;};
    template<size_t I> static void STDMETHODCALLTYPE Clear(ID3D11DeviceContext*c,ID3D11RenderTargetView*r,const FLOAT*v){
        const bool outer=recursion_++==0;
        {afw_render_detail::Scope profile(c,afw_runtime::GameTransfers,5,outer&&c==context_.load());
            reinterpret_cast<Callback>(records_[I].original)(c,r,v);}
        const auto callback=callback_.load();if(outer && c==context_.load() && callback)callback(c,r,v);
        --recursion_;
    }
    template<size_t...I>static auto Make(std::index_sequence<I...>){return std::array<uintptr_t,Capacity>{reinterpret_cast<uintptr_t>(&Clear<I>)...};}
    static const auto& Hooks(){static const auto h=Make(std::make_index_sequence<Capacity>{});return h;}
    static inline std::array<Record,Capacity>records_{};
    static inline size_t count_=0;static inline bool failed_=false;
    static inline std::atomic<ID3D11DeviceContext*>context_{};static inline std::atomic<Callback>callback_{};
    static inline thread_local unsigned recursion_=0;
};
}
