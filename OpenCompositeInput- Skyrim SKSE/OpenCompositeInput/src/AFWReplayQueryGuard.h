#pragma once
#include <d3d11_4.h>
#include <wrl/client.h>
#include <MinHook.h>
#include <array>
#include <map>
#include <mutex>
#include <cstdint>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>
#include "AFWQueryCoverage.h"
#include "AFWContextMapObserver.h"
#include "AFWContextCommandListObserver.h"

namespace afw_native_mirror {
// Startup can create helper devices before the renderer's device. Track every
// immediate context at creation, while detouring each shared function only once.
// Query state belongs to a context, not to a process or a function address.
class QueryGuard {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Asynchronous*);
    using ProtectionFn=BOOL(STDMETHODCALLTYPE*)(ID3D11Multithread*,BOOL);
    using SwapFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3DDeviceContextState*,ID3DDeviceContextState**);
    static constexpr size_t Capacity=16,MaximumActive=4096;
    struct Entry {uintptr_t address=0;Fn original=nullptr;uint64_t installed=0;};
    struct ProtectionEntry {uintptr_t address=0;ProtectionFn original=nullptr;};
    struct SwapEntry {uintptr_t address=0;SwapFn original=nullptr;};
    struct Context : QueryCoverage {
        Ptr<ID3D11DeviceContext> owner;
        Ptr<ID3D11Multithread> protection;
        Ptr<ID3D11DeviceContext1> version1;
        std::map<ID3D11Asynchronous*,Ptr<ID3D11Asynchronous>> active;
        uint64_t protectionChanges=0,queryEntryChanges=0,mapCalls=0,mapEntryChanges=0,stateSwaps=0,commandLists=0,entryPreparations=0;
    };
    static inline std::array<std::array<Entry,Capacity>,2> entries_{};
    static inline std::array<size_t,2> counts_{};
    static inline std::array<ProtectionEntry,Capacity> protectionEntries_{};
    static inline size_t protectionCount_=0;
    static inline std::array<SwapEntry,Capacity> swapEntries_{};
    static inline size_t swapCount_=0;
    static inline std::map<ID3D11DeviceContext*,Context> contexts_;
    static inline std::mutex mutex_;
    static inline bool failed_=false;
    static inline uint64_t installSerial_=0;
    static inline const char* failureReason_=nullptr;
    static inline int failureStatus_=0;
    static inline uintptr_t failureAddress_=0;
    static inline thread_local unsigned depth_=0;
    static inline thread_local unsigned protectionDepth_=0;
    static inline thread_local unsigned swapDepth_=0;
    static void Uncertain(Context& state,const char* reason,std::array<uintptr_t,2> observed){
        state.MarkUncertain(reason,observed);
    }
    static bool Fail(const char* reason,int status=0,uintptr_t address=0){
        if(!failed_){failureReason_=reason;failureStatus_=status;failureAddress_=address;}
        failed_=true;return false;
    }
    static void CheckEntries(Context& state,std::array<uintptr_t,2> observed,const char* where){
        state.Observe(observed,installSerial_,[](unsigned kind,uintptr_t address)->uint64_t{
            for(size_t i=0;i<counts_[kind];++i)if(entries_[kind][i].address==address)return entries_[kind][i].installed;
            return 0;
        },where);
    }
    static void SettleEntries(ID3D11DeviceContext* c,Context& state){
        // The runtime can install a lazy dispatch table after a protection or
        // context-state transition. Even a getter then replaces Begin/End.
        // Materialize that table while the complete transition is observed,
        // before trusting its final entries. This accessor does not alter
        // bindings or query lifetimes. Never use it to erase a coverage gap.
        Ptr<ID3D11Predicate> predicate;BOOL value=FALSE;c->GetPredication(&predicate,&value);
        ++state.entryPreparations;
    }
    static bool CountsCommands(ID3D11Asynchronous* object){
        if(!object)return true;Ptr<ID3D11Query> q;
        if(FAILED(object->QueryInterface(IID_PPV_ARGS(&q))))return true;
        D3D11_QUERY_DESC d{};q->GetDesc(&d);
        return d.Query!=D3D11_QUERY_TIMESTAMP&&d.Query!=D3D11_QUERY_TIMESTAMP_DISJOINT&&d.Query!=D3D11_QUERY_EVENT;
    }
    static void BeforeMap(ID3D11DeviceContext* c){
        std::lock_guard lock(mutex_);auto found=contexts_.find(c);if(found==contexts_.end())return;
        auto table=*reinterpret_cast<uintptr_t**>(c);
        CheckEntries(found->second,{table[27],table[28]},"map_entry_changed_without_coverage");
    }
    static void AfterMap(ID3D11DeviceContext* c){
        std::lock_guard lock(mutex_);auto found=contexts_.find(c);if(found==contexts_.end())return;
        auto& state=found->second;++state.mapCalls;auto table=*reinterpret_cast<uintptr_t**>(c);
        if(state.entries!=std::array<uintptr_t,2>{table[27],table[28]}){
            ++state.mapEntryChanges;
            if(!AttachEntry(0,table[27])||!AttachEntry(1,table[28]))Uncertain(state,"map_boundary_hook_failed",{table[27],table[28]});
            else {state.entries={table[27],table[28]};state.coverageSerial=installSerial_;}
        }
        if(!WatchSwap(state.version1.Get())||!afw_context_commands::Observer::Attach(c)||!afw_context_map::Observer::Attach(c))Fail("map_hook_after_map");
    }
    template<size_t Kind,size_t Index>static void STDMETHODCALLTYPE Invoke(ID3D11DeviceContext* c,ID3D11Asynchronous* q){
        const bool outer=depth_++==0;
        if(outer){std::lock_guard lock(mutex_);auto found=contexts_.find(c);
            if(found!=contexts_.end()){
                auto& state=found->second;auto table=*reinterpret_cast<uintptr_t**>(c);
                CheckEntries(state,{table[27],table[28]},"query_entry_changed_without_coverage");
                if constexpr(Kind==0){
                    ++state.begins;
                    if(CountsCommands(q)){
                        if(state.active.size()>=MaximumActive)Uncertain(state,"active_query_capacity",state.entries);
                        else state.active.try_emplace(q,q);
                    }
                }
            }
        }
        entries_[Kind][Index].original(c,q);
        if(outer){std::lock_guard lock(mutex_);auto found=contexts_.find(c);
            if(found!=contexts_.end()){
                auto& state=found->second;
                if constexpr(Kind==1){++state.ends;state.active.erase(q);}
                // End can switch the non-debug runtime's buffering entry set.
                // This whole transition was observed; retain the query set and
                // install the new pair before another application call begins.
                auto table=*reinterpret_cast<uintptr_t**>(c);
                if(state.entries!=std::array<uintptr_t,2>{table[27],table[28]}){
                    ++state.queryEntryChanges;
                    if(!AttachEntry(0,table[27])||!AttachEntry(1,table[28]))Uncertain(state,"query_boundary_hook_failed",{table[27],table[28]});
                    else {state.entries={table[27],table[28]};state.coverageSerial=installSerial_;}
                }
                if(!WatchSwap(state.version1.Get())||!afw_context_commands::Observer::Attach(c)||!afw_context_map::Observer::Attach(c))Fail("map_hook_after_query");
            }
        }
        --depth_;
    }
    template<size_t Kind,size_t... I>static auto Hooks(std::index_sequence<I...>){
        return std::array<Fn,Capacity>{Invoke<Kind,I>...};
    }
    static bool AttachEntry(unsigned kind,uintptr_t address){
        for(size_t i=0;i<counts_[kind];++i)if(entries_[kind][i].address==address)return true;
        if(!address||counts_[kind]==Capacity)return Fail("query_hook_capacity",0,address);
        auto& record=entries_[kind][counts_[kind]];
        static const auto begin=Hooks<0>(std::make_index_sequence<Capacity>{});
        static const auto end=Hooks<1>(std::make_index_sequence<Capacity>{});
        const auto hook=kind?end[counts_[kind]]:begin[counts_[kind]];
        const auto create=MH_CreateHook(reinterpret_cast<void*>(address),reinterpret_cast<void*>(hook),reinterpret_cast<void**>(&record.original));
        if(create!=MH_OK)return Fail("query_hook_create",int(create),address);
        record.address=address;++counts_[kind];
        const auto enable=MH_EnableHook(reinterpret_cast<void*>(address));
        if(enable!=MH_OK)return Fail("query_hook_enable",int(enable),address);
        record.installed=++installSerial_;return true;
    }
    template<size_t Index>static BOOL STDMETHODCALLTYPE SetProtection(ID3D11Multithread* object,BOOL enabled){
        const bool outer=protectionDepth_++==0;
        if(outer){std::lock_guard lock(mutex_);
            for(auto& [c,state]:contexts_)if(state.protection.Get()==object){
                auto table=*reinterpret_cast<uintptr_t**>(c);
                CheckEntries(state,{table[27],table[28]},"protection_entry_changed_without_coverage");
            }
        }
        const BOOL previous=protectionEntries_[Index].original(object,enabled);
        if(outer){std::lock_guard lock(mutex_);
            for(auto& [c,state]:contexts_)if(state.protection.Get()==object){
                // Observe the caller's own public transition. Do not toggle it
                // ourselves or infer that all old queries have ended. Preserve
                // the active set, hooking new entries before returning control.
                ++state.protectionChanges;SettleEntries(c,state);auto table=*reinterpret_cast<uintptr_t**>(c);
                if(!AttachEntry(0,table[27])||!AttachEntry(1,table[28]))Uncertain(state,"protection_boundary_hook_failed",{table[27],table[28]});
                else {state.entries={table[27],table[28]};state.coverageSerial=installSerial_;}
                if(!WatchSwap(state.version1.Get())||!afw_context_commands::Observer::Attach(c)||!afw_context_map::Observer::Attach(c))Fail("map_hook_after_protection");
            }
        }
        --protectionDepth_;return previous;
    }
    template<size_t... I>static auto ProtectionHooks(std::index_sequence<I...>){
        return std::array<ProtectionFn,Capacity>{SetProtection<I>...};
    }
    static bool WatchProtection(ID3D11Multithread* object){
        // IUnknown(0..2), Enter(3), Leave(4), SetMultithreadProtected(5).
        auto table=*reinterpret_cast<uintptr_t**>(object);const auto address=table[5];
        for(size_t i=0;i<protectionCount_;++i)if(protectionEntries_[i].address==address)return true;
        if(!address||protectionCount_==Capacity)return Fail("protection_hook_capacity",0,address);
        static const auto hooks=ProtectionHooks(std::make_index_sequence<Capacity>{});
        auto& entry=protectionEntries_[protectionCount_];
        const auto create=MH_CreateHook(reinterpret_cast<void*>(address),reinterpret_cast<void*>(hooks[protectionCount_]),reinterpret_cast<void**>(&entry.original));
        if(create!=MH_OK)return Fail("protection_hook_create",int(create),address);
        entry.address=address;++protectionCount_;
        const auto enable=MH_EnableHook(reinterpret_cast<void*>(address));
        if(enable!=MH_OK)return Fail("protection_hook_enable",int(enable),address);
        return true;
    }
    template<size_t Index>static void STDMETHODCALLTYPE SwapState(ID3D11DeviceContext1* c1,
        ID3DDeviceContextState* state,ID3DDeviceContextState** previous){
        auto* c=static_cast<ID3D11DeviceContext*>(c1);
        const bool outer=swapDepth_++==0;
        if(outer){std::lock_guard lock(mutex_);auto found=contexts_.find(c);
            if(found!=contexts_.end()){auto table=*reinterpret_cast<uintptr_t**>(c);
                CheckEntries(found->second,{table[27],table[28]},"state_swap_entry_changed_without_coverage");}}
        swapEntries_[Index].original(c1,state,previous);
        if(outer){std::lock_guard lock(mutex_);auto found=contexts_.find(c);
            if(found!=contexts_.end()){
                // SwapDeviceContextState preserves asynchronous objects. The
                // complete public call is observed, so carry the active query
                // set across it and hook its new entries before returning.
                auto& tracked=found->second;++tracked.stateSwaps;SettleEntries(c,tracked);
                auto table=*reinterpret_cast<uintptr_t**>(c);
                if(!AttachEntry(0,table[27])||!AttachEntry(1,table[28]))
                    Uncertain(tracked,"state_swap_boundary_hook_failed",{table[27],table[28]});
                else {tracked.entries={table[27],table[28]};tracked.coverageSerial=installSerial_;}
                if(!WatchSwap(c1)||!afw_context_commands::Observer::Attach(c)||!afw_context_map::Observer::Attach(c))Fail("state_swap_observer_hooks");
            }}
        --swapDepth_;
    }
    template<size_t... I>static auto SwapHooks(std::index_sequence<I...>){
        return std::array<SwapFn,Capacity>{SwapState<I>...};
    }
    static bool WatchSwap(ID3D11DeviceContext1* c){
        // ID3D11DeviceContext1's public SwapDeviceContextState slot.
        const auto address=(*reinterpret_cast<uintptr_t**>(c))[131];
        for(size_t i=0;i<swapCount_;++i)if(swapEntries_[i].address==address)return true;
        if(!address||swapCount_==Capacity)return Fail("state_swap_hook_capacity",0,address);
        static const auto hooks=SwapHooks(std::make_index_sequence<Capacity>{});
        auto& entry=swapEntries_[swapCount_];
        const auto create=MH_CreateHook(reinterpret_cast<void*>(address),reinterpret_cast<void*>(hooks[swapCount_]),reinterpret_cast<void**>(&entry.original));
        if(create!=MH_OK)return Fail("state_swap_hook_create",int(create),address);
        entry.address=address;++swapCount_;
        const auto enable=MH_EnableHook(reinterpret_cast<void*>(address));
        if(enable!=MH_OK)return Fail("state_swap_hook_enable",int(enable),address);
        return true;
    }
    static void BeforeExecute(ID3D11DeviceContext* c){
        std::lock_guard lock(mutex_);auto found=contexts_.find(c);if(found==contexts_.end())return;
        auto table=*reinterpret_cast<uintptr_t**>(c);
        CheckEntries(found->second,{table[27],table[28]},"command_list_entry_changed_without_coverage");
    }
    static void AfterExecute(ID3D11DeviceContext* c){
        std::lock_guard lock(mutex_);auto found=contexts_.find(c);if(found==contexts_.end())return;
        // ExecuteCommandList can replace runtime entry points even when it
        // restores rendering state. The runtime prohibits a list from changing
        // queries already begun on this context. Preserve the active set and
        // any earlier uncertainty while installing the resulting entries.
        auto& state=found->second;++state.commandLists;
        auto table=*reinterpret_cast<uintptr_t**>(c);
        if(!AttachEntry(0,table[27])||!AttachEntry(1,table[28]))
            Uncertain(state,"command_list_boundary_hook_failed",{table[27],table[28]});
        else {state.entries={table[27],table[28]};state.coverageSerial=installSerial_;}
        if(!WatchSwap(state.version1.Get())||!afw_context_commands::Observer::Attach(c)||!afw_context_map::Observer::Attach(c))Fail("command_list_observer_hooks");
    }

public:
    struct Status {
        bool tracked=false,entriesKnown=false,failed=false,uncertain=false;
        size_t contexts=0,active=0,beginEntries=0,endEntries=0,protectionEntries=0,swapEntries=0,executeEntries=0;
        uint64_t begins=0,ends=0,protectionChanges=0,queryEntryChanges=0,coveredEntryChanges=0,coverageSerial=0,mapCalls=0,mapEntryChanges=0,stateSwaps=0,commandLists=0,entryPreparations=0;
        const char* uncertaintyReason=nullptr;const char* failureReason=nullptr;
        int failureStatus=0;uintptr_t failureAddress=0;
        std::array<uintptr_t,2> expected{},observed{},firstExpected{},firstObserved{};
        uint64_t firstBegins=0,firstEnds=0;
        std::array<unsigned,8> activeQueryTypes{};size_t activeQuerySamples=0;
        bool Blocked()const{return !tracked||!entriesKnown||failed||uncertain||active!=0;}
    };
    static bool AttachEarly(ID3D11DeviceContext* c){
        if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        std::lock_guard lock(mutex_);
        if(failed_)return false;
        auto table=*reinterpret_cast<uintptr_t**>(c);
        if(auto found=contexts_.find(c);found!=contexts_.end()){
            // Calling again later cannot repair an unobserved query interval.
            CheckEntries(found->second,{table[27],table[28]},"repeat_attach_changed_without_coverage");
            return !found->second.uncertain;
        }
        if(contexts_.size()==Capacity)return Fail("context_capacity");
        auto initialized=MH_Initialize();
        if(initialized!=MH_OK&&initialized!=MH_ERROR_ALREADY_INITIALIZED)return Fail("hook_initialize",int(initialized));
        Context state;state.owner=c;
        if(FAILED(c->QueryInterface(IID_PPV_ARGS(&state.protection))))return Fail("protection_interface");
        auto& c1=state.version1;
        if(FAILED(c->QueryInterface(IID_PPV_ARGS(&c1)))||static_cast<ID3D11DeviceContext*>(c1.Get())!=c)return Fail("state_swap_context_identity");
        SettleEntries(c,state);table=*reinterpret_cast<uintptr_t**>(c);
        if(!WatchProtection(state.protection.Get())||!AttachEntry(0,table[27])||!AttachEntry(1,table[28])||!WatchSwap(c1.Get())||!afw_context_commands::Observer::Attach(c))return false;
        if(!afw_context_commands::Observer::Boundaries(BeforeExecute,AfterExecute))return Fail("command_list_observer_initialization");
        if(!afw_context_map::Observer::Boundaries(BeforeMap,AfterMap)||!afw_context_map::Observer::Attach(c))return Fail("map_hook_initialization");
        state.entries={table[27],table[28]};state.coverageSerial=installSerial_;contexts_.emplace(c,std::move(state));return true;
    }
    static Status Inspect(ID3D11DeviceContext* c){
        std::lock_guard lock(mutex_);Status result;result.failed=failed_;result.contexts=contexts_.size();
        result.beginEntries=counts_[0];result.endEntries=counts_[1];
        result.protectionEntries=protectionCount_;result.swapEntries=swapCount_;result.executeEntries=afw_context_commands::Observer::Entries();
        result.failureReason=failureReason_;result.failureStatus=failureStatus_;result.failureAddress=failureAddress_;
        auto found=contexts_.find(c);if(!c||found==contexts_.end())return result;
        auto& state=found->second;result.tracked=true;auto table=*reinterpret_cast<uintptr_t**>(c);
        result.observed={table[27],table[28]};CheckEntries(state,result.observed,"inspect_changed_without_coverage");
        result.entriesKnown=state.entries==result.observed;result.expected=state.entries;result.uncertain=state.uncertain;
        result.uncertaintyReason=state.uncertaintyReason;result.firstExpected=state.firstExpected;result.firstObserved=state.firstObserved;
        result.firstBegins=state.firstBegins;result.firstEnds=state.firstEnds;
        result.coveredEntryChanges=state.coveredEntryChanges;result.coverageSerial=state.coverageSerial;
        for(const auto& [object,owner]:state.active){
            if(result.activeQuerySamples==result.activeQueryTypes.size())break;
            Ptr<ID3D11Query> q;D3D11_QUERY_DESC desc{};
            if(SUCCEEDED(owner.As(&q)))q->GetDesc(&desc);else desc.Query=D3D11_QUERY(-1);
            result.activeQueryTypes[result.activeQuerySamples++]=unsigned(desc.Query);
        }
        result.active=state.active.size();result.begins=state.begins;result.ends=state.ends;
        result.protectionChanges=state.protectionChanges;result.queryEntryChanges=state.queryEntryChanges;
        result.mapCalls=state.mapCalls;result.mapEntryChanges=state.mapEntryChanges;result.stateSwaps=state.stateSwaps;result.commandLists=state.commandLists;result.entryPreparations=state.entryPreparations;return result;
    }
    static bool Known(ID3D11DeviceContext* c){auto s=Inspect(c);return s.tracked&&s.entriesKnown&&!s.failed&&!s.uncertain;}
    static bool Blocked(ID3D11DeviceContext* c){return Inspect(c).Blocked();}
    static nlohmann::json AddressEvidence(uintptr_t address){
        nlohmann::json result={{"address",address}};HMODULE module=nullptr;
        if(address&&GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(address),&module)){
            wchar_t path[32768]{};const auto length=GetModuleFileNameW(module,path,32768);
            if(length&&length<32768){
                std::string utf8(WideCharToMultiByte(CP_UTF8,0,path,int(length),nullptr,0,nullptr,nullptr),'\0');
                WideCharToMultiByte(CP_UTF8,0,path,int(length),utf8.data(),int(utf8.size()),nullptr,nullptr);
                result["module"]=utf8;result["rva"]=address-reinterpret_cast<uintptr_t>(module);
            }
        }
        return result;
    }
    static nlohmann::json Describe(const Status& s){
        using J=nlohmann::json;
        return {{"tracked",s.tracked},{"entriesKnown",s.entriesKnown},{"failed",s.failed},{"uncertain",s.uncertain},
            {"contexts",s.contexts},{"activeQueries",s.active},{"beginEntries",s.beginEntries},{"endEntries",s.endEntries},
            {"begins",s.begins},{"ends",s.ends},{"protectionChanges",s.protectionChanges},{"protectionEntries",s.protectionEntries},
            {"queryEntryChanges",s.queryEntryChanges},{"coveredEntryChanges",s.coveredEntryChanges},{"coverageSerial",s.coverageSerial},
            {"mapCalls",s.mapCalls},{"mapEntryChanges",s.mapEntryChanges},{"stateSwaps",s.stateSwaps},{"swapEntries",s.swapEntries},
            {"commandLists",s.commandLists},{"executeEntries",s.executeEntries},{"entryPreparations",s.entryPreparations},
            {"expectedEntries",s.expected},{"observedEntries",s.observed},
            {"observedEntryOrigins",J::array({AddressEvidence(s.observed[0]),AddressEvidence(s.observed[1])})},
            {"uncertainty",s.uncertaintyReason?J{{"reason",s.uncertaintyReason},{"expected",s.firstExpected},{"observed",s.firstObserved},
                {"expectedOrigins",J::array({AddressEvidence(s.firstExpected[0]),AddressEvidence(s.firstExpected[1])})},
                {"observedOrigins",J::array({AddressEvidence(s.firstObserved[0]),AddressEvidence(s.firstObserved[1])})},
                {"begins",s.firstBegins},{"ends",s.firstEnds}}:J()},
            {"hookFailure",s.failureReason?J{{"reason",s.failureReason},{"status",s.failureStatus},{"address",s.failureAddress}}:J()},
            {"activeQueryTypes",std::vector<unsigned>(s.activeQueryTypes.begin(),s.activeQueryTypes.begin()+s.activeQuerySamples)}};
    }
};
}
