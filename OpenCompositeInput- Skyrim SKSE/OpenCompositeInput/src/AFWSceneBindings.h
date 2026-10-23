#pragma once
#include <d3d11.h>
#include <MinHook.h>
#include <array>
#include <cstring>
#include <utility>

namespace afw_engine {
// The public immediate-context table is mutable. Own each discovered function
// body separately, preserving its original trampoline. Discovery happens at the
// native state-flush boundary, before authorizing a mono lease. Never modify a
// context vtable or its threading mode. Records live for the process lifetime.
template<class Tag=void> class BasicSceneBindings {
public:
    using Before=void(*)(ID3D11DeviceContext*);
    static constexpr size_t Kinds=5,Capacity=8;
    static constexpr std::array<size_t,Kinds> Slots{11,9,23,33,34};
    struct Failure {const char* reason="none";size_t slot=0;MH_STATUS status=MH_OK;};
    static bool Attach(ID3D11DeviceContext* c,Before before,bool deferred=false){
        if(!c||!before||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||(context_&&context_!=c))return Fail("context",0);
        const auto status=MH_Initialize();
        if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)return Fail("initialize",0,status);
        context_=c;before_=before;return deferred||Ensure(c);
    }
    static bool Ensure(ID3D11DeviceContext* c){
        if(failed_)return false;
        if(!c||c!=context_)return Fail("context",0);
        auto* table=*reinterpret_cast<void***>(c);
        bool added=false;
        for(size_t k=0;k<Kinds;++k){
            void* target=table[Slots[k]];Record* known=nullptr;
            for(size_t i=0;i<counts_[k];++i)if(records_[k][i].target==target){known=&records_[k][i];break;}
            if(known){
                if(!known->enabled||std::memcmp(known->patch.data(),target,known->patch.size())){Fail("patch_changed",Slots[k]);break;}
                continue;
            }
            if(!target||counts_[k]==Capacity){Fail("capacity_or_null_entry",Slots[k]);break;}
            auto& r=records_[k][counts_[k]];r.target=target;
            const auto created=MH_CreateHook(target,Hooks()[counts_[k]][k],&r.original);
            // An already-owned entry without our trampoline is not safe to use.
            if(created!=MH_OK){Fail("create_hook",Slots[k],created);break;}
            ++counts_[k];added=true;
            const auto queued=MH_QueueEnableHook(target);
            if(queued!=MH_OK){Fail("queue_hook",Slots[k],queued);break;}
        }
        if(added){
            const auto applied=MH_ApplyQueued();
            if(applied!=MH_OK)Fail("apply_hooks",0,applied);
            else for(size_t k=0;k<Kinds;++k)for(size_t i=0;i<counts_[k];++i){
                auto& r=records_[k][i];if(r.enabled)continue;
                std::memcpy(r.patch.data(),r.target,r.patch.size());r.enabled=true;
            }
        }
        return !failed_;
    }
    static size_t Entries(){size_t result=0;for(auto n:counts_)result+=n;return result;}
    static Failure LastFailure(){return failure_;}
private:
    struct Record {void* target=nullptr;void* original=nullptr;std::array<unsigned char,5> patch{};bool enabled=false;};
    struct Guard {
        explicit Guard(ID3D11DeviceContext* c){const bool outer=depth_++==0;if(outer&&c==context_&&before_)before_(c);}
        ~Guard(){--depth_;}
    };
    static bool Fail(const char* reason,size_t slot,MH_STATUS status=MH_OK){if(!failed_)failure_={reason,slot,status};failed_=true;return false;}
    template<size_t I> static void STDMETHODCALLTYPE VS(ID3D11DeviceContext* c,ID3D11VertexShader* s,ID3D11ClassInstance* const* ci,UINT n){
        Guard guard(c);reinterpret_cast<decltype(&VS<I>)>(records_[0][I].original)(c,s,ci,n);
    }
    template<size_t I> static void STDMETHODCALLTYPE PS(ID3D11DeviceContext* c,ID3D11PixelShader* s,ID3D11ClassInstance* const* ci,UINT n){
        Guard guard(c);reinterpret_cast<decltype(&PS<I>)>(records_[1][I].original)(c,s,ci,n);
    }
    template<size_t I> static void STDMETHODCALLTYPE GS(ID3D11DeviceContext* c,ID3D11GeometryShader* s,ID3D11ClassInstance* const* ci,UINT n){
        Guard guard(c);reinterpret_cast<decltype(&GS<I>)>(records_[2][I].original)(c,s,ci,n);
    }
    template<size_t I> static void STDMETHODCALLTYPE RT(ID3D11DeviceContext* c,UINT n,ID3D11RenderTargetView* const* rt,ID3D11DepthStencilView* ds){
        Guard guard(c);reinterpret_cast<decltype(&RT<I>)>(records_[3][I].original)(c,n,rt,ds);
    }
    template<size_t I> static void STDMETHODCALLTYPE RTU(ID3D11DeviceContext* c,UINT n,ID3D11RenderTargetView* const* rt,ID3D11DepthStencilView* ds,UINT start,UINT count,ID3D11UnorderedAccessView* const* uav,const UINT* initial){
        Guard guard(c);reinterpret_cast<decltype(&RTU<I>)>(records_[4][I].original)(c,n,rt,ds,start,count,uav,initial);
    }
    template<size_t I> static auto Row(){return std::array<void*,Kinds>{reinterpret_cast<void*>(&VS<I>),reinterpret_cast<void*>(&PS<I>),reinterpret_cast<void*>(&GS<I>),reinterpret_cast<void*>(&RT<I>),reinterpret_cast<void*>(&RTU<I>)};}
    template<size_t... I> static auto MakeHooks(std::index_sequence<I...>){return std::array{Row<I>()...};}
    static const auto& Hooks(){static const auto hooks=MakeHooks(std::make_index_sequence<Capacity>{});return hooks;}
    static inline std::array<std::array<Record,Capacity>,Kinds> records_{};
    static inline std::array<size_t,Kinds> counts_{};
    static inline ID3D11DeviceContext* context_=nullptr;
    static inline Before before_=nullptr;
    static inline Failure failure_;
    static inline bool failed_=false;
    static inline thread_local unsigned depth_=0;
};
using SceneBindings=BasicSceneBindings<>;
}
