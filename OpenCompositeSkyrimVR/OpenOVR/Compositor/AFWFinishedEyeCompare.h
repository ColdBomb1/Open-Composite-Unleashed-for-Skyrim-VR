#pragma once
#include <cstdint>
namespace afw_finished_compare {
// Count complete eligible stereo submissions, not time since loading. Reserve
// the policy for the NEXT pair before its depth prepass. Menus pause the count.
class Schedule {
    uint32_t frames_=0,lastSequence_=0;
public:
    static constexpr uint32_t Block=512,Phases=4;
    uint32_t Frames()const{return frames_;}
    uint32_t Phase()const{return frames_/Block;}
    bool Complete()const{return frames_>=Block*Phases;}
    static bool AFWPhase(uint32_t phase){return phase==1||phase==2;}
    bool CurrentAFW()const{return !Complete()&&AFWPhase(Phase());}
    bool UpcomingAFW()const{return !Complete()&&AFWPhase((frames_+1)/Block);}
    bool Advance(uint32_t sequence,bool eligible){
        if(!eligible||!sequence||sequence==lastSequence_||Complete())return false;
        lastSequence_=sequence;++frames_;return true;
    }
};
}
