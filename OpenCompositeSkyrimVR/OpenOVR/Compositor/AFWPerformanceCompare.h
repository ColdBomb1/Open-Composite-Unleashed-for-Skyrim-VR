#pragma once
#include <cstdint>
#include <array>
#include <atomic>

namespace afw_runtime {
inline std::atomic<bool> nativeBenchmarkOverride{false};
inline std::atomic<bool> denseRepairBenchmarkOverride{false};
inline std::atomic<bool> copiedWorldBenchmarkOverride{false};
inline std::atomic<uint32_t> repairBenchmarkPhase{UINT32_MAX};
// One opt-in ABBA comparison, followed by normal AFW. Counts only successful
// gameplay output. Settling is a measurement exclusion, never readiness.
class Comparison {
    bool started_=false,aborted_=false,threeWay_=false;
    uint32_t phase_=0,frames_=0,attempts_=0,modeFrames_=0;
    std::array<uint32_t,2> accepted_{};
public:
    static constexpr uint32_t Settle=64,MinimumFrames=480,MaximumFrames=2400,Quota=64;
    bool Started()const{return started_;}
    uint32_t PhaseCount()const{return threeWay_?6:4;}
    bool ThreeWay()const{return threeWay_;}
    bool Active()const{return started_&&!aborted_&&phase_<PhaseCount();}
    bool Complete()const{return started_&&!aborted_&&phase_==PhaseCount();}
    bool Aborted()const{return aborted_;}
    uint32_t Phase()const{return phase_;}
    uint32_t Frames()const{return frames_;}
    uint32_t ModeFrames()const{return modeFrames_;}
    bool Native()const{return Active()&&(phase_==0||phase_==PhaseCount()-1);}
    bool DenseRepair()const{return Active()&&threeWay_&&(phase_==1||phase_==4);}
    void Start(bool threeWay=false){if(!started_){threeWay_=threeWay;started_=true;}}
    void Abort(){if(Active())aborted_=true;}
    bool Due()const{return Active()&&frames_>=Settle&&(frames_%5)==0;}
    void Accepted(uint32_t phase,bool native,uint32_t eye){
        if(!Active()||phase!=phase_||native!=Native()||eye>1)return;
        ++accepted_[eye];
    }
    // Call only after ending/polling the old frame. No policy changes between
    // the world's draw calls or between the two eye submissions.
    bool Advance(bool pending){
        if(!Active())return false;
        const bool quota=Native()?(accepted_[0]+accepted_[1]>=2*Quota):
            (accepted_[0]>=Quota&&accepted_[1]>=Quota);
        if(frames_>=MinimumFrames&&quota&&!pending){
            const bool wasNative=Native(),wasDense=DenseRepair();++phase_;frames_=attempts_=0;accepted_={};
            if(wasNative!=Native()||wasDense!=DenseRepair())modeFrames_=0;return true;
        }
        return false;
    }
    void Frame(bool qualified){
        if(!Active())return;
        if(++attempts_>MaximumFrames){Abort();return;}
        if(qualified){++frames_;++modeFrames_;}
        // Allow AFW's native-pair requalification after a phase transition;
        // never accept these frames as candidate measurements.
        else if(frames_>=Settle)Abort();
    }
};
}
