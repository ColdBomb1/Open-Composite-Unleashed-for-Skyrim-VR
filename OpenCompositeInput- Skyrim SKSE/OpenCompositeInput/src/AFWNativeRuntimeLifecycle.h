#pragma once
#include <array>
#include <cstdint>

namespace afw_probe {
// Continuous-mode policy only: no rendering, captures, files, clocks, or
// benchmark samples. The caller supplies monotonic milliseconds. Qualification
// retains timed compatibility only for old V1 compositors. V2 qualification
// consumes completed-frame evidence instead of elapsed time. A V2 menu
// resume can reuse INITIALIZATION, never frame contents, after OC certifies
// fresh native pairs and the same complete renderer-domain epoch.
class NativeRuntimeLifecycle {
public:
    enum class State { Disabled, Waiting, Warmup, Priming, Active, Faulted };
    static constexpr uint64_t WarmupMs=10000, PrimingMs=8000;
    enum Evidence : uint32_t { Renderer=1, Pipeline=2, Depth=4, FinalCopy=8, Complete=15 };
private:
    State state_=State::Disabled;
    bool configured_=false,qualifying_=false,haveSequence_=false,faulted_=false;
    uint32_t sequence_=0;
    uint64_t identity_=0,start_=0,last_=0,generation_=0;
    uint64_t initializedIdentity_=0,initializedEpoch_=0,epoch_=0;
    uint32_t readyFrames_=0;
    void ForgetInitialization() noexcept {initializedIdentity_=initializedEpoch_=0;}
    std::array<char,96> fault_{};
    void Unqualify() noexcept {
        if(qualifying_ || identity_)++generation_;
        qualifying_=false;identity_=0;haveSequence_=false;readyFrames_=0;
    }
public:
    State Phase() const noexcept {return state_;}
    bool Configured() const noexcept {return configured_;}
    bool Live() const noexcept {return state_==State::Warmup||state_==State::Priming||state_==State::Active;}
    bool Active() const noexcept {return state_==State::Active;}
    bool HooksReady() const noexcept {return state_==State::Priming||Active();}
    bool Faulted() const noexcept {return faulted_;}
    uint64_t Generation() const noexcept {return generation_;}
    const char* FaultReason() const noexcept {return fault_.data();}
    const char* StateName() const noexcept {
        switch(state_){
        case State::Disabled:return "disabled";
        case State::Waiting:return "waiting";
        case State::Warmup:return epoch_?"waiting_renderer":"warmup";
        case State::Priming:return epoch_?"waiting_pipeline":"priming";
        case State::Active:return "active";
        default:return "faulted";
        }
    }
    // Renderer domain changes can be observed after frame control. Revoke now,
    // then start a new qualification at the next eligible control timestamp.
    void Suspend() noexcept {
        ForgetInitialization();
        Unqualify();
        state_=faulted_?State::Faulted:configured_?State::Waiting:State::Disabled;
    }
    // Faults cannot be cleared by toggling the option, loading a save, or
    // changing the depth resource. A new process/new object is required.
    void Fault(const char* why) noexcept {
        ForgetInitialization();
        if(!faulted_){
            unsigned i=0;
            if(why)for(;i+1<fault_.size()&&why[i];++i)fault_[i]=why[i];
            fault_[i]='\0';faulted_=true;
        }
        Unqualify();state_=State::Faulted;
    }
    void Tick(uint32_t sequence,bool enabled,bool eligible,uint64_t identity,uint64_t nowMs,
        uint64_t domainEpoch=0,uint32_t menuRecovery=0,uint32_t evidence=0) noexcept {
        configured_=enabled;
        if(faulted_){state_=State::Faulted;return;}
        const bool gap=domainEpoch&&haveSequence_&&sequence!=sequence_&&sequence!=sequence_+uint32_t(1);
        if(!enabled||!identity||!domainEpoch||nowMs<last_||
            initializedIdentity_!=identity||initializedEpoch_!=domainEpoch||gap)
            ForgetInitialization();
        // Suspension is honored even on a duplicate frame/control call.
        if(!enabled||!eligible||!identity){
            if(menuRecovery!=1&&menuRecovery!=2)ForgetInitialization();
            last_=nowMs;
            Unqualify();state_=enabled?State::Waiting:State::Disabled;return;
        }
        const bool resume=menuRecovery==2&&initializedIdentity_==identity&&
            initializedEpoch_==domainEpoch&&domainEpoch;
        if(!qualifying_||identity_!=identity||epoch_!=domainEpoch||nowMs<last_||
            gap){
            Unqualify();++generation_;identity_=identity;start_=last_=nowMs;
            epoch_=domainEpoch;
            qualifying_=true;haveSequence_=false;state_=State::Warmup;
            // A sequence gap must not reuse either a frame witness or a menu
            // certificate from before that discontinuity.
            evidence=0;
        }
        if(haveSequence_&&sequence_==sequence)return;
        haveSequence_=true;sequence_=sequence;last_=nowMs;
        if(resume||Active()) {state_=State::Active;return;}
        if(domainEpoch){
            if(state_==State::Warmup){
                if(evidence&Renderer)state_=State::Priming;
                readyFrames_=0;
            }else{
                readyFrames_=evidence==Complete?readyFrames_+1:0;
                if(readyFrames_>=2){
                    state_=State::Active;initializedIdentity_=identity;initializedEpoch_=domainEpoch;
                }
            }
            return;
        }
        const auto elapsed=nowMs-start_;
        state_=elapsed<WarmupMs?State::Warmup:
            elapsed<WarmupMs+PrimingMs?State::Priming:State::Active;
        if(Active()&&domainEpoch){initializedIdentity_=identity;initializedEpoch_=domainEpoch;}
    }
};
}
