#pragma once
#include <cstdint>

namespace afw_compact_trial {
// A bounded bridge from saved correctness frames to the same live producer.
// Native frame identity, including wrap, owns cadence; time never grants it.
class ProducerContinuation {
    unsigned limit_=0,completed_=0;
    uint32_t last_=0,current_=0;
    bool armed_=false,active_=false;
public:
    static bool ValidLimit(unsigned limit){return !limit||(limit>=2&&limit<=32&&limit%2==0);}
    bool Configure(unsigned limit){
        if(armed_||active_||!ValidLimit(limit))return false;
        limit_=limit;return true;
    }
    bool Arm(uint32_t last){
        if(!limit_||armed_)return false;
        last_=last;armed_=true;return true;
    }
    bool Begin(uint32_t frame,unsigned phase){
        if(!armed_||active_||completed_>=limit_||phase!=3||uint32_t(frame-last_)!=1)return false;
        current_=frame;active_=true;return true;
    }
    bool End(uint32_t frame){
        if(!active_||frame!=current_)return false;
        last_=frame;active_=false;++completed_;return true;
    }
    bool Pending()const{return limit_&&(!armed_||active_||completed_<limit_);}
    bool Armed()const{return armed_;}
    unsigned Completed()const{return completed_;}
    unsigned Limit()const{return limit_;}
};
}
