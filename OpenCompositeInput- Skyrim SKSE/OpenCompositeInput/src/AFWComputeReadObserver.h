#pragma once
#include <d3d11.h>
#include <MinHook.h>
#include <intrin.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <utility>
#include "AFWGpuWorkObserver.h"

namespace afw_probe {
struct ObservedDispatch {
    bool indirect=false;
    UINT x=0,y=0,z=0,offset=0;
    uintptr_t arguments=0,caller=0;
};

// Observe PUBLIC immediate-context entries; never patch the
// mutable vtable, change threading modes, or intercept private driver APIs.
// Binding can select another Dispatch entry within one frame, so discover after
// original CS bindings as well as at frame boundaries. Discovery is bounded.
// This improves observability; it is NOT proof that every command was seen.
// Transformation is possible only through the explicit independent policy.
template<class Tag=void> class BasicComputeReadObserver {
public:
    using Callback=void(*)(ID3D11DeviceContext*,const ObservedDispatch&);
    enum class Ownership { Native, Owned, Abort };
    using Owner=Ownership(*)(ID3D11DeviceContext*,const ObservedDispatch&);
    // Replacement precedes the old size-transform policy and covers indirect
    // dispatches too. Owned/Abort never issue the saved native trampoline.
    // The owner must restore bindings and retain frame-level failure state.
    static bool AttachOwner(ID3D11DeviceContext* c,Owner owner) {
        if(!owner||!Installed()||context_!=c||ownerFault_)return false;
        owner_=owner;return true;
    }
    static bool OwnerActiveFor(ID3D11DeviceContext* c,Owner owner) {
        return Installed()&&context_==c&&owner_==owner&&!ownerFault_;
    }
    // Only detach after the caller has restored native resources at a frame
    // boundary. Ordinary observer/menu pauses never release ownership.
    static void DetachOwner(){owner_=nullptr;ownerFault_=false;}
    // State restoration guard runs for direct AND indirect dispatches, before
    // observers/policy. It never edits a dispatch or owns another subscriber.
    static bool AttachStateGuard(ID3D11DeviceContext* c,Callback guard) {
        if(!guard||!Installed()||context_!=c)return false;
        stateGuard_=guard;return true;
    }
    static bool StateGuardActiveFor(ID3D11DeviceContext* c,Callback guard){return Installed()&&context_==c&&stateGuard_==guard;}
    // Separate, opt-in owner for a scoped direct-dispatch transformation.
    // Observers still see the original request. The saved trampoline is called
    // exactly once; nested hook-chain entries cannot transform it again.
    using Policy=bool(*)(ID3D11DeviceContext*,const ObservedDispatch&,UINT& x,UINT& y,UINT& z);
    static bool AttachPolicy(ID3D11DeviceContext* c,Policy before,Callback after) {
        if(failed_||!c||!before||!after||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||
            (context_.load()&&context_.load()!=c))return false;
        const auto status=MH_Initialize();
        if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED){Fail();return false;}
        context_=c;policy_=before;policyAfter_=after;return Learn(c);
    }
    static void PausePolicy(){policy_=nullptr;policyAfter_=nullptr;}
    static bool PolicyActiveFor(ID3D11DeviceContext* c,Policy before,Callback after){
        return !failed_&&context_==c&&policy_==before&&policyAfter_==after;
    }
    static constexpr size_t Capacity=8, Kinds=7;
    static constexpr std::array<size_t,Kinds> Slots{41,42,67,68,69,70,71};
    struct Stats { uint64_t direct{},indirect{},zero{},foreign{},bindings{},callbacks{}; size_t entries{}; bool failed{}; };
    struct Failure { const char* reason="none"; size_t slot=0; uintptr_t target=0; MH_STATUS status=MH_OK; };
    static Failure LastFailure() { return failed_.load(std::memory_order_acquire) ? failure_ : Failure{}; }
    static bool Attach(ID3D11DeviceContext* c,Callback cb,Callback after=nullptr) {
        if(failed_ || !c || !cb || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE ||
            (context_.load() && context_.load()!=c)) return false;
        const auto status=MH_Initialize();
        if(status!=MH_OK && status!=MH_ERROR_ALREADY_INITIALIZED) { Fail(); return false; }
        context_=c; callback_=cb; after_=after; enabled_=true;
        return Learn(c);
    }
    static void Pause() { enabled_=false; }
    static bool AttachObserver(ID3D11DeviceContext* c,Callback before,Callback after) {
        if(failed_ || !c || !before || !after || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE ||
            (context_.load() && context_.load()!=c))return false;
        const auto status=MH_Initialize();
        if(status!=MH_OK && status!=MH_ERROR_ALREADY_INITIALIZED){Fail();return false;}
        context_=c;observer_=before;observerAfter_=after;return Learn(c);
    }
    static void PauseObserver() {observer_=nullptr;observerAfter_=nullptr;}
    // Dedicated diagnostic subscriber: production and menu suspension cannot
    // revoke a rendering-attribution observer owned by another lifecycle.
    static bool AttachProfiler(ID3D11DeviceContext* c,Callback before,Callback after) {
        if(failed_||!c||!before||!after||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||
            (context_.load()&&context_.load()!=c))return false;
        const auto status=MH_Initialize();
        if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED){Fail();return false;}
        context_=c;profiler_=before;profilerAfter_=after;return Learn(c);
    }
    static void PauseProfiler(){profiler_=nullptr;profilerAfter_=nullptr;}
    static bool ProfilerActiveFor(ID3D11DeviceContext* c,Callback before,Callback after){
        return !failed_&&context_==c&&profiler_==before&&profilerAfter_==after;
    }
    static Stats Counters() {
        size_t entries=0; for(auto n:counts_) entries+=n;
        return {direct_,indirect_,zero_,foreign_,bindings_,callbacks_,entries,failed_};
    }
    static bool Installed() { return context_ && !failed_; }
    // Semantic users must not rely on a callback that failed, was paused, or
    // was replaced by another diagnostic. Atomics only; no pipeline queries.
    static bool ActiveFor(ID3D11DeviceContext* c,Callback cb,Callback after=nullptr) {
        return enabled_.load(std::memory_order_acquire) && !failed_.load(std::memory_order_acquire) &&
            context_.load(std::memory_order_acquire)==c && callback_.load(std::memory_order_acquire)==cb &&
            after_.load(std::memory_order_acquire)==after;
    }
private:
    struct Record { uintptr_t target{},original{}; };
    struct Guard { unsigned& n; explicit Guard(unsigned& v):n(v){++n;} ~Guard(){--n;} };
    static void Fail(const char* reason="subscriber_exception",size_t slot=0,uintptr_t target=0,MH_STATUS status=MH_OK) {
        if(!failed_)failure_={reason,slot,target,status};
        if(owner_)ownerFault_=true;
        failed_=true; enabled_=false; callback_=nullptr; after_=nullptr; PauseObserver(); PauseProfiler(); PausePolicy();
    }
    static bool Learn(ID3D11DeviceContext* c) {
        auto* table=*reinterpret_cast<uintptr_t**>(c);
        bool added=false;
        for(size_t kind=0;kind<Kinds;++kind) {
            const auto target=table[Slots[kind]];
            bool known=false;
            for(size_t i=0;i<counts_[kind];++i) known|=records_[kind][i].target==target;
            if(known) continue;
            if(!target || counts_[kind]==Capacity) { Fail(!target?"null_entry":"entry_capacity",Slots[kind],target); break; }
            auto& record=records_[kind][counts_[kind]];
            record.target=target;
            const auto created=MH_CreateHook(reinterpret_cast<void*>(target),reinterpret_cast<void*>(Hooks()[counts_[kind]][kind]),
                reinterpret_cast<void**>(&record.original));
            if(created!=MH_OK) { Fail("create_hook",Slots[kind],target,created); break; }
            ++counts_[kind]; // Publish original before any hook is reachable.
            added=true;
            const auto queued=MH_QueueEnableHook(reinterpret_cast<void*>(target));
            if(queued!=MH_OK) { Fail("queue_enable",Slots[kind],target,queued); break; }
        }
        // Even partial failure must leave owned trampolines safely forwardable.
        if(added) { const auto applied=MH_ApplyQueued(); if(applied!=MH_OK)Fail("apply_queue",0,0,applied); }
        return !failed_;
    }
    static void Observe(ID3D11DeviceContext* c,const ObservedDispatch& d) {
        if(!enabled_ && !observer_ && !profiler_) return;
        if(c!=context_) { ++foreign_; return; } // no state queries on foreign/deferred contexts
        if(d.indirect) ++indirect_;
        else { ++direct_; if(!d.x || !d.y || !d.z) { ++zero_; return; } }
        if(enabled_)if(auto cb=callback_.load()) { ++callbacks_; cb(c,d); }
        if(auto cb=observer_.load())cb(c,d);
        if(auto cb=profiler_.load())cb(c,d);
    }
    static void AfterBind(ID3D11DeviceContext* c) noexcept {
        if((!enabled_ && !observer_ && !profiler_ && !policy_ && !owner_) || c!=context_) return;
        ++bindings_;
        try { Learn(c); } catch(...) { Fail(); }
    }
    static void ObserveAfter(ID3D11DeviceContext* c,const ObservedDispatch& d) {
        if(c!=context_ || (!d.indirect && (!d.x || !d.y || !d.z)))return;
        if(auto cb=profilerAfter_.load())cb(c,d);
        if(auto cb=observerAfter_.load())cb(c,d);
        if(enabled_)if(auto cb=after_.load())cb(c,d);
    }
    static Ownership Own(ID3D11DeviceContext* c,const ObservedDispatch& d,bool outer) {
        if(!outer||c!=context_)return Ownership::Native;
        if(ownerFault_)return Ownership::Abort;
        auto owner=owner_.load();if(!owner)return Ownership::Native;
        try{
            const auto result=owner(c,d);
            if(result==Ownership::Abort)ownerFault_=true;
            return result;
        }catch(...){ownerFault_=true;return Ownership::Abort;}
    }
    template<size_t I> static void STDMETHODCALLTYPE Dispatch(ID3D11DeviceContext* c,UINT x,UINT y,UINT z) {
        const bool outer=dispatchDepth_==0; Guard guard(dispatchDepth_);
        const ObservedDispatch observed{false,x,y,z,0,0,reinterpret_cast<uintptr_t>(_ReturnAddress())};
        if(outer&&c==context_)if(auto guard=stateGuard_.load())guard(c,observed);
        if(outer) Observe(c,observed);
        const auto ownership=Own(c,observed,outer);
        // Capture restoration before Begin: binding the scoped constants may
        // discover another entry and revoke subscribers on failure.
        auto end=policyAfter_.load();
        auto begin=policy_.load();
        const bool scoped=ownership==Ownership::Native&&outer&&c==context_&&!failed_&&x&&y&&z&&begin&&end&&begin(c,observed,x,y,z);
        if(ownership==Ownership::Native){afw_gpu_replay::DispatchScope gpu(c,x,y,z);
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,UINT)>(records_[0][I].original)(c,x,y,z);}
        if(scoped)end(c,observed);
        if(outer) ObserveAfter(c,observed);
    }
    template<size_t I> static void STDMETHODCALLTYPE Indirect(ID3D11DeviceContext* c,ID3D11Buffer* a,UINT offset) {
        const bool outer=dispatchDepth_==0; Guard guard(dispatchDepth_);
        const ObservedDispatch observed{true,0,0,0,offset,reinterpret_cast<uintptr_t>(a),reinterpret_cast<uintptr_t>(_ReturnAddress())};
        if(outer&&c==context_)if(auto guard=stateGuard_.load())guard(c,observed);
        if(outer) Observe(c,observed);
        const auto ownership=Own(c,observed,outer);
        if(ownership==Ownership::Native){afw_gpu_replay::DispatchScope gpu(c,0,0,0,a,offset);
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Buffer*,UINT)>(records_[1][I].original)(c,a,offset);}
        if(outer) ObserveAfter(c,observed);
    }
    template<size_t I> static void STDMETHODCALLTYPE Resources(ID3D11DeviceContext* c,UINT start,UINT n,ID3D11ShaderResourceView* const* v) {
        const bool outer=bindDepth_==0; Guard guard(bindDepth_);
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,ID3D11ShaderResourceView* const*)>(records_[2][I].original)(c,start,n,v);
        if(outer) AfterBind(c);
    }
    template<size_t I> static void STDMETHODCALLTYPE UAVs(ID3D11DeviceContext* c,UINT start,UINT n,ID3D11UnorderedAccessView* const* v,const UINT* initial) {
        const bool outer=bindDepth_==0; Guard guard(bindDepth_);
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,ID3D11UnorderedAccessView* const*,const UINT*)>(records_[3][I].original)(c,start,n,v,initial);
        if(outer) AfterBind(c);
    }
    template<size_t I> static void STDMETHODCALLTYPE Shader(ID3D11DeviceContext* c,ID3D11ComputeShader* s,ID3D11ClassInstance* const* ci,UINT n) {
        const bool outer=bindDepth_==0; Guard guard(bindDepth_);
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11ComputeShader*,ID3D11ClassInstance* const*,UINT)>(records_[4][I].original)(c,s,ci,n);
        if(outer) AfterBind(c);
    }
    template<size_t I> static void STDMETHODCALLTYPE Samplers(ID3D11DeviceContext* c,UINT start,UINT n,ID3D11SamplerState* const* v) {
        const bool outer=bindDepth_==0; Guard guard(bindDepth_);
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,ID3D11SamplerState* const*)>(records_[5][I].original)(c,start,n,v);
        if(outer) AfterBind(c);
    }
    template<size_t I> static void STDMETHODCALLTYPE Buffers(ID3D11DeviceContext* c,UINT start,UINT n,ID3D11Buffer* const* v) {
        const bool outer=bindDepth_==0; Guard guard(bindDepth_);
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,ID3D11Buffer* const*)>(records_[6][I].original)(c,start,n,v);
        if(outer) AfterBind(c);
    }
    template<size_t I> static auto Row() {
        return std::array<uintptr_t,Kinds>{reinterpret_cast<uintptr_t>(&Dispatch<I>),reinterpret_cast<uintptr_t>(&Indirect<I>),
            reinterpret_cast<uintptr_t>(&Resources<I>),reinterpret_cast<uintptr_t>(&UAVs<I>),reinterpret_cast<uintptr_t>(&Shader<I>),
            reinterpret_cast<uintptr_t>(&Samplers<I>),reinterpret_cast<uintptr_t>(&Buffers<I>)};
    }
    template<size_t... I> static auto MakeHooks(std::index_sequence<I...>) { return std::array{Row<I>()...}; }
    static const auto& Hooks() { static const auto h=MakeHooks(std::make_index_sequence<Capacity>{}); return h; }
    static inline std::array<std::array<Record,Capacity>,Kinds> records_{};
    static inline std::array<size_t,Kinds> counts_{};
    static inline std::atomic<ID3D11DeviceContext*> context_{};
    static inline std::atomic<Callback> profiler_{nullptr},profilerAfter_{nullptr};
    static inline std::atomic<Callback> stateGuard_{nullptr};
    static inline std::atomic<Owner> owner_{nullptr};
    static inline std::atomic<bool> ownerFault_{false};
    static inline std::atomic<Policy> policy_{nullptr};
    static inline std::atomic<Callback> policyAfter_{nullptr};
    static inline std::atomic<Callback> callback_{};
    static inline std::atomic<Callback> after_{};
    static inline std::atomic<Callback> observer_{},observerAfter_{};
    static inline std::atomic<bool> enabled_{false},failed_{false};
    static inline Failure failure_{};
    static inline std::atomic<uint64_t> direct_{0},indirect_{0},zero_{0},foreign_{0},bindings_{0},callbacks_{0};
    static inline thread_local unsigned dispatchDepth_=0,bindDepth_=0;
};
using ComputeReadObserver=BasicComputeReadObserver<>;
} // namespace afw_probe
