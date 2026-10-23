#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <set>
#include <span>
#include <vector>

namespace afw_replacement {
// A resource is an allocation identity, never an address without a lifetime.
// The caller retains the allocation while it has an outstanding private version.
using Resource = uint64_t;
enum class Route { Native, Owned, Abort };
enum class Domain { Native, Private };
struct Read { Resource resource; Domain domain; };
struct Command {
    std::span<const Read> reads;
    std::span<const Resource> writes;
    bool owned = false;
    bool complete = false; // All stages, attachments and side effects inspected.
    bool sideEffects = false; // Queries, predication, SO, counters, indirect writes.
};
struct Receipt {
    // Own the small output list: a producer may construct its receipt from a
    // local array. No per-command heap allocation or dangling returned span.
    std::array<Resource,65> storage{};
    size_t count=0;
    bool complete = false;
    bool nativeUntouched = false;
    Receipt()=default;
    Receipt(std::span<const Resource> writes,bool valid,bool untouched):complete(valid),nativeUntouched(untouched){
        if(writes.size()>storage.size()){complete=false;return;}
        count=writes.size();std::copy(writes.begin(),writes.end(),storage.begin());
    }
    std::span<const Resource> Writes()const{return {storage.data(),count};}
};

// Transaction boundary between a qualified private producer and native command
// issuance. This does not qualify shaders or infer ownership from image size.
// It prevents an unowned reader from consuming a stale native version, including
// a version from the previous frame. A poisoned frame cannot fall through to
// native midway, and a frame boundary alone cannot repair native histories.
class Frame {
    std::set<Resource> stale_;
    bool active_=false, poisoned_=false, recovery_=false;
    uint64_t epoch_=0, sequence_=0, replaced_=0, native_=0, failures_=0;
    Route Reject() { poisoned_=true;recovery_=true;++failures_;return Route::Abort; }
    static bool UniqueNonzero(std::span<const Resource> resources) {
        for(size_t i=0;i<resources.size();++i){
            if(!resources[i])return false;
            for(size_t j=0;j<i;++j)if(resources[j]==resources[i])return false;
        }
        return true;
    }
public:
    bool Begin(uint64_t epoch,uint64_t sequence) {
        if(active_||recovery_||!epoch||!sequence||(epoch_&&epoch!=epoch_)||sequence<=sequence_)return false;
        epoch_=epoch;sequence_=sequence;active_=true;poisoned_=false;return true;
    }
    template<class Producer>
    Route Execute(const Command& command,Producer&& produce) {
        if(!active_||poisoned_)return Route::Abort;
        if(!command.complete||!UniqueNonzero(command.writes))return Reject();
        for(const auto& read:command.reads){
            if(!read.resource)return Reject();
            if(read.domain==Domain::Native&&stale_.contains(read.resource))return Reject();
            if(!command.owned&&read.domain!=Domain::Native)return Reject();
        }
        if(!command.owned){
            // Native partial writes do not make the remainder of an allocation
            // current. Only an explicit complete publication can clear stale_.
            for(auto resource:command.writes)if(stale_.contains(resource))return Reject();
            ++native_;return Route::Native;
        }
        if(command.sideEffects||command.writes.empty())return Reject();
        Receipt receipt;
        try { receipt=produce(); } catch(...) { return Reject(); }
        const auto written=receipt.Writes();
        if(!receipt.complete||!receipt.nativeUntouched||!UniqueNonzero(written)||
           written.size()!=command.writes.size())return Reject();
        for(auto resource:command.writes)
            if(std::find(written.begin(),written.end(),resource)==written.end())return Reject();
        stale_.insert(command.writes.begin(),command.writes.end());++replaced_;return Route::Owned;
    }
    // Full native publication must be proved by its caller. A compact eye copy
    // does not satisfy this contract and must never be reported here.
    bool PublishNative(std::span<const Resource> fullAllocations) {
        if(!active_||poisoned_||!UniqueNonzero(fullAllocations))return false;
        for(auto resource:fullAllocations)stale_.erase(resource);
        return true;
    }
    bool End(bool pairComplete) {
        if(!active_)return false;
        active_=false;
        if(!pairComplete||poisoned_){poisoned_=true;recovery_=true;return false;}
        return true;
    }
    // Recovery is explicit: resources/histories must have been rebuilt or fully
    // restored by the caller, with submission held on the last valid pair until
    // then. Neither elapsed time nor an ordinary native frame is proof.
    bool Recover(uint64_t newEpoch,bool allNativeVersionsRestored) {
        if(active_||!allNativeVersionsRestored||!newEpoch||newEpoch<=epoch_)return false;
        stale_.clear();epoch_=newEpoch;sequence_=0;poisoned_=recovery_=false;return true;
    }
    bool RequiresRecovery()const{return recovery_;}
    bool NativeCurrent(Resource resource)const{return !stale_.contains(resource);}
    uint64_t Replaced()const{return replaced_;}
    uint64_t NativeCommands()const{return native_;}
    uint64_t Failures()const{return failures_;}
};
}
