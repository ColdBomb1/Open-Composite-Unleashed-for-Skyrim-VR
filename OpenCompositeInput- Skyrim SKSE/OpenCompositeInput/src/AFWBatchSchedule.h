#pragma once
#include <array>
#include <cstdint>

namespace afw_engine {
// Each arm occurs twice, mirrored in time. V44 stays enabled in every arm;
// these masks independently add effects, water, sky, and their combination.
// Frame counts bound measurement only. Readiness changes restart the window.
struct BatchSchedule {
    static constexpr std::array<uint32_t,10> Masks{0,1,2,4,7,7,4,2,1,0};
    static constexpr uint32_t BlockFrames=256;
    uint32_t frames=0,attempt=0,vs=0,ps=0,epoch=0;
    bool observed=false;
    uint32_t Phase()const{return frames/BlockFrames;}
    bool Complete()const{return Phase()>=Masks.size();}
    uint32_t Mask()const{return Complete()?0:Masks[Phase()];}
    bool Interrupt(){if(!observed||Complete())return false;frames=0;observed=false;++attempt;return true;}
    bool Observe(uint32_t v,uint32_t p,uint32_t e){
        const bool changed=observed&&!Complete()&&(vs!=v||ps!=p||epoch!=e);
        if(changed)Interrupt();
        vs=v;ps=p;epoch=e;observed=true;return changed;
    }
    void Advance(){if(!Complete())++frames;}
};
}
