#pragma once
#include <d3d11_1.h>
#include <MinHook.h>
#include <array>
#include <tuple>
#include <utility>

namespace afw_finished_post {
// The existing draw/dispatch/transfer/clear observers cover the other GPU
// operations. These CURRENT public entries cover resource mutation, readback,
// command lists and DrawAuto; native operations are always forwarded once.
template<class Tag=void> class PostOperationGuard {
    static constexpr size_t Capacity=8,Kinds=21;
    static constexpr std::array<size_t,Kinds> Slots{14,15,38,48,49,54,55,57,58,115,116,117,118,131,132,133,27,28,29,113,114};
    struct Record{uintptr_t target{},original{};};
    static inline std::array<std::array<Record,Capacity>,Kinds> records_{};
    static inline std::array<size_t,Kinds> counts_{};
    static inline ID3D11DeviceContext* context_=nullptr;
    static inline bool failed_=false;
    static inline thread_local unsigned depth_=0;
public:
    using Callback=void(*)(ID3D11DeviceContext*,ID3D11Resource*,bool);
private:
    static inline Callback callback_=nullptr;
    template<class F>struct Shape;
    template<class Owner,class R,class... A>struct Shape<R(STDMETHODCALLTYPE Owner::*)(A...)>{
        template<size_t K,size_t I>static R STDMETHODCALLTYPE Entry(Owner* c,A... a){
            const bool outer=depth_++==0;
            if(outer&&context_==c&&callback_){
                ID3D11Resource* r=nullptr;
                constexpr bool write=K==0||K==1||K==3||K==10;
                if constexpr(write)r=std::get<0>(std::tuple<A...>(a...));
                callback_(c,r,write);
            }
            struct Leave{~Leave(){--depth_;}}leave;
            using Fn=R(STDMETHODCALLTYPE*)(Owner*,A...);
            return reinterpret_cast<Fn>(records_[K][I].original)(c,a...);
        }
    };
    template<size_t I>static auto Row(){return std::array<uintptr_t,Kinds>{
#define AFW_POST_OP(K,O,N) reinterpret_cast<uintptr_t>(&Shape<decltype(&O::N)>::template Entry<K,I>)
        AFW_POST_OP(0,ID3D11DeviceContext,Map),AFW_POST_OP(1,ID3D11DeviceContext,Unmap),
        AFW_POST_OP(2,ID3D11DeviceContext,DrawAuto),AFW_POST_OP(3,ID3D11DeviceContext,UpdateSubresource),
        AFW_POST_OP(4,ID3D11DeviceContext,CopyStructureCount),AFW_POST_OP(5,ID3D11DeviceContext,GenerateMips),
        AFW_POST_OP(6,ID3D11DeviceContext,SetResourceMinLOD),AFW_POST_OP(7,ID3D11DeviceContext,ResolveSubresource),
        AFW_POST_OP(8,ID3D11DeviceContext,ExecuteCommandList),AFW_POST_OP(9,ID3D11DeviceContext1,CopySubresourceRegion1),
        AFW_POST_OP(10,ID3D11DeviceContext1,UpdateSubresource1),AFW_POST_OP(11,ID3D11DeviceContext1,DiscardResource),
        AFW_POST_OP(12,ID3D11DeviceContext1,DiscardView),AFW_POST_OP(13,ID3D11DeviceContext1,SwapDeviceContextState),
        AFW_POST_OP(14,ID3D11DeviceContext1,ClearView),AFW_POST_OP(15,ID3D11DeviceContext1,DiscardView1),
        AFW_POST_OP(16,ID3D11DeviceContext,Begin),AFW_POST_OP(17,ID3D11DeviceContext,End),
        AFW_POST_OP(18,ID3D11DeviceContext,GetData),AFW_POST_OP(19,ID3D11DeviceContext,Flush),
        AFW_POST_OP(20,ID3D11DeviceContext,FinishCommandList)
#undef AFW_POST_OP
    };}
    template<size_t...I>static auto Make(std::index_sequence<I...>){return std::array{Row<I>()...};}
    static const auto& Hooks(){static const auto hooks=Make(std::make_index_sequence<Capacity>{});return hooks;}
public:
    static bool Attach(ID3D11DeviceContext* c,Callback callback){
        if(failed_||!callback||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||(context_&&context_!=c))return false;
        ID3D11DeviceContext1* c1=nullptr;if(FAILED(c->QueryInterface(IID_PPV_ARGS(&c1))))return false;
        // This audited runtime exposes the same base identity and vtable.
        if(static_cast<ID3D11DeviceContext*>(c1)!=c){c1->Release();return false;}
        const auto status=MH_Initialize();if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED){c1->Release();return false;}
        auto* table=*reinterpret_cast<uintptr_t**>(c1);context_=c;bool added=false;
        for(size_t k=0;k<Kinds;++k){const auto target=table[Slots[k]];bool known=false;
            for(size_t i=0;i<counts_[k];++i)known|=records_[k][i].target==target;
            if(known)continue;if(!target||counts_[k]==Capacity){failed_=true;break;}
            auto& r=records_[k][counts_[k]];r.target=target;
            if(MH_CreateHook(reinterpret_cast<void*>(target),reinterpret_cast<void*>(Hooks()[counts_[k]][k]),reinterpret_cast<void**>(&r.original))!=MH_OK){failed_=true;break;}
            ++counts_[k];added=true;if(MH_QueueEnableHook(reinterpret_cast<void*>(target))!=MH_OK){failed_=true;break;}}
        if(added&&MH_ApplyQueued()!=MH_OK)failed_=true;
        c1->Release();callback_=failed_?nullptr:callback;return !failed_;
    }
};
}
