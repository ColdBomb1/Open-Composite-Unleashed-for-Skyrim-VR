#pragma once
#include <cstdint>

namespace afw_native_reference {
// This observation-only experiment has no eye-selection or rendering control.
// Two blocks of complete original stereo submissions allow a drift check.
class Schedule {
    uint32_t frames_=0,last_=0,pending_=0,sources_=0,uploads_=0;
public:
    static constexpr uint32_t Block=512,Phases=2;
    uint32_t Frames()const{return frames_;}
    uint32_t Phase()const{return frames_/Block;}
    bool Complete()const{return frames_>=Block*Phases;}
    void Source(uint32_t sequence,uint32_t eye,bool eligible){
        if(eye==0){pending_=sources_=uploads_=0;
            if(eligible&&sequence&&sequence!=last_&&!Complete()){pending_=sequence;sources_=1;}}
        else if(eye==1&&eligible&&sequence==pending_&&sources_==1)sources_=3;
        else pending_=sources_=uploads_=0;
    }
    bool Upload(uint32_t sequence,uint32_t eye,bool eligible){
        if(!eligible||!sequence||sequence!=pending_||eye>1||Complete()||
            !(sources_&(1u<<eye))||(uploads_&(1u<<eye)))return false;
        if(eye==1&&uploads_!=1)return false;
        uploads_|=1u<<eye;
        if(uploads_!=3||sources_!=3)return false;
        last_=sequence;++frames_;pending_=sources_=uploads_=0;return true;
    }
};
}
