#pragma once
#include <d3d11.h>
#include <MinHook.h>
#include <array>
#include <atomic>
#include <utility>
#include "AFWRenderDetail.h"
#include "AFWCopyLedger.h"
#include <intrin.h>

namespace afw_probe {
// Passive function-entry hooks. RTV/DSV clears use the existing clear observers
// so this does not compete for their MinHook entries or callback ownership.
template<class Tag=void> class BasicTransferObserver {
    static constexpr size_t Capacity=8,Kinds=4;
    inline static constexpr size_t Slots[]={47,46,51,52};
    struct Record {uintptr_t target=0,original=0;};
    static inline std::array<std::array<Record,Capacity>,Kinds> records_{};
    static inline std::array<size_t,Kinds> counts_{};
    static inline std::atomic<ID3D11DeviceContext*> context_{};
    static inline bool failed_=false;
    static inline thread_local unsigned depth_=0;
    struct Guard {bool outer=depth_++==0;~Guard(){--depth_;}};
    template<size_t I> static void STDMETHODCALLTYPE Copy(ID3D11DeviceContext* c,ID3D11Resource* dst,ID3D11Resource* src){
        Guard guard;const bool own=guard.outer&&c==context_;
        const uint32_t id=own&&afw_copy_ledger::Enabled(c)?afw_copy_ledger::catalog.CopyId(1,dst,src,reinterpret_cast<uintptr_t>(_ReturnAddress())):1;
        afw_render_detail::Scope scope(c,afw_runtime::GameTransfers,id,own);
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,ID3D11Resource*)>(records_[0][I].original)(c,dst,src);
    }
    template<size_t I> static void STDMETHODCALLTYPE Region(ID3D11DeviceContext* c,ID3D11Resource* dst,UINT sub,UINT x,UINT y,UINT z,ID3D11Resource* src,UINT ss,const D3D11_BOX* box){
        Guard guard;const bool own=guard.outer&&c==context_;
        const uint32_t id=own&&afw_copy_ledger::Enabled(c)?afw_copy_ledger::catalog.CopyId(2,dst,src,reinterpret_cast<uintptr_t>(_ReturnAddress()),sub,x,y,z,ss,box):2;
        afw_render_detail::Scope scope(c,afw_runtime::GameTransfers,id,own);
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT,UINT,UINT,UINT,ID3D11Resource*,UINT,const D3D11_BOX*)>(records_[1][I].original)(c,dst,sub,x,y,z,src,ss,box);
    }
    template<size_t I> static void STDMETHODCALLTYPE Uint(ID3D11DeviceContext* c,ID3D11UnorderedAccessView* u,const UINT* v){
        Guard guard;afw_render_detail::Scope scope(c,afw_runtime::GameTransfers,3,guard.outer&&c==context_);
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11UnorderedAccessView*,const UINT*)>(records_[2][I].original)(c,u,v);
    }
    template<size_t I> static void STDMETHODCALLTYPE Float(ID3D11DeviceContext* c,ID3D11UnorderedAccessView* u,const FLOAT* v){
        Guard guard;afw_render_detail::Scope scope(c,afw_runtime::GameTransfers,4,guard.outer&&c==context_);
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11UnorderedAccessView*,const FLOAT*)>(records_[3][I].original)(c,u,v);
    }
    template<size_t I> static auto Row(){return std::array<uintptr_t,Kinds>{reinterpret_cast<uintptr_t>(&Copy<I>),reinterpret_cast<uintptr_t>(&Region<I>),reinterpret_cast<uintptr_t>(&Uint<I>),reinterpret_cast<uintptr_t>(&Float<I>)};}
    template<size_t...I> static auto Make(std::index_sequence<I...>){return std::array{Row<I>()...};}
    static const auto& Hooks(){static const auto hooks=Make(std::make_index_sequence<Capacity>{});return hooks;}
public:
    // Called on the rendering owner before opening a timestamp interval.
    static bool Attach(ID3D11DeviceContext* c){
        if(failed_||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||(context_&&context_!=c))return false;
        const auto status=MH_Initialize();if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)return false;
        context_=c;auto* table=*reinterpret_cast<uintptr_t**>(c);bool added=false;
        for(size_t k=0;k<Kinds;++k){
            const auto target=table[Slots[k]];bool known=false;
            for(size_t i=0;i<counts_[k];++i)known|=records_[k][i].target==target;
            if(known)continue;
            if(!target||counts_[k]==Capacity){failed_=true;break;}
            auto& r=records_[k][counts_[k]];r.target=target;
            if(MH_CreateHook(reinterpret_cast<void*>(target),reinterpret_cast<void*>(Hooks()[counts_[k]][k]),reinterpret_cast<void**>(&r.original))!=MH_OK){failed_=true;break;}
            ++counts_[k];added=true;
            if(MH_QueueEnableHook(reinterpret_cast<void*>(target))!=MH_OK){failed_=true;break;}
        }
        if(added&&MH_ApplyQueued()!=MH_OK)failed_=true;
        return !failed_;
    }
};
using TransferObserver=BasicTransferObserver<>;
}
