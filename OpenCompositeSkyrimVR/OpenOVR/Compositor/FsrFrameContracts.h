#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fsr_frame {
// One measured interval per rendered stereo sequence, independent of eye order.
// No prediction from a second eye's arrival time and no cross-generation state.
class StereoClock {
    uint64_t generation_=0;
    uint32_t sequence_=0;
    double previousMs_=0;
    float deltaMs_=1000.f/90;
    bool valid_=false;
public:
    float Observe(uint64_t generation,uint32_t sequence,double nowMs) {
        if(!std::isfinite(nowMs))return deltaMs_;
        if(valid_&&generation==generation_&&sequence==sequence_)return deltaMs_;
        if(!valid_||generation!=generation_||nowMs<=previousMs_)
            deltaMs_=1000.f/90;
        else deltaMs_=float(std::clamp(nowMs-previousMs_,1.,100.));
        generation_=generation;sequence_=sequence;previousMs_=nowMs;valid_=true;
        return deltaMs_;
    }
};
inline bool HasReactiveContributions(float base,float edges,float color) {
    return base!=0 || edges!=0 || color!=0;
}
}
