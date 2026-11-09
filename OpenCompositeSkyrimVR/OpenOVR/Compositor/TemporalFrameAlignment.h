#pragma once
#include "TemporalProjection.h"

// CPU metadata only. This observes frame association; it never repairs motion,
// rejects history, reads GPU pixels, or changes the SDK inputs.
namespace temporal_alignment {
struct Frame {
    std::array<float,16> view{},currentVP{},previousVP{};
    std::array<float,3> origin{},previousOrigin{};
    std::array<float,4> orientation{}; // submitted XR quaternion: x,y,z,w
    temporal_projection::Jitter jitter{};
    uint64_t generation=0;
    uint32_t width=0,height=0;
};
struct Result {
    bool valid=false,compared=false,jitterCompared=false;
    double previousVPError=0,previousOriginError=0,jitterErrorPixels=0;
    double engineRotationDegrees=0,submittedRotationDegrees=0;
};
class Monitor {
    Frame previous_{};
    temporal_projection::Matrix inverseView_{},projection_{};
    bool ready_=false;
public:
    void Invalidate(){ready_=false;}
    Result Observe(const Frame& frame,bool succeeded,bool reset) {
        using namespace temporal_projection;
        Result result;
        Matrix inverse{};
        if(!succeeded || !frame.width || !frame.height || !Invert(Column(frame.view.data()),inverse)) {
            Invalidate();return result;
        }
        for(float v:frame.currentVP)if(!std::isfinite(v)){Invalidate();return result;}
        for(float v:frame.previousVP)if(!std::isfinite(v)){Invalidate();return result;}
        for(float v:frame.origin)if(!std::isfinite(v)){Invalidate();return result;}
        for(float v:frame.previousOrigin)if(!std::isfinite(v)){Invalidate();return result;}
        for(float v:frame.orientation)if(!std::isfinite(v)){Invalidate();return result;}
        if(!std::isfinite(frame.jitter.x)||!std::isfinite(frame.jitter.y)){Invalidate();return result;}
        const auto projection=Multiply(Column(frame.currentVP.data()),inverse);
        for(double v:projection)if(!std::isfinite(v)){Invalidate();return result;}
        result.valid=true;
        if(ready_&&!reset&&frame.generation==previous_.generation&&
            frame.width==previous_.width&&frame.height==previous_.height) {
            result.compared=true;
            for(unsigned i=0;i<16;++i)result.previousVPError=std::max(result.previousVPError,
                std::abs(double(frame.previousVP[i])-previous_.currentVP[i]));
            for(unsigned i=0;i<3;++i)result.previousOriginError=std::max(result.previousOriginError,
                std::abs(double(frame.previousOrigin[i])-previous_.origin[i]));
            // A focal-length change invalidates the fixed-frustum jitter check.
            // Optical center changes will be reported, not silently corrected.
            if(std::abs(projection[0]-projection_[0])<1e-5&&std::abs(projection[5]-projection_[5])<1e-5) {
                result.jitterCompared=true;
                const double dx=(projection[2]-projection_[2])*.5-(double(frame.jitter.x)-previous_.jitter.x);
                const double dy=-(projection[6]-projection_[6])*.5-(double(frame.jitter.y)-previous_.jitter.y);
                result.jitterErrorPixels=std::max(std::abs(dx)*frame.width,std::abs(dy)*frame.height);
            }
            const auto relative=Multiply(Column(frame.view.data()),inverseView_);
            constexpr double radiansToDegrees=57.29577951308232;
            result.engineRotationDegrees=std::acos(std::clamp((relative[0]+relative[5]+relative[10]-1)*.5,-1.,1.))*radiansToDegrees;
            double dot=0,a=0,b=0;
            for(unsigned i=0;i<4;++i){dot+=double(frame.orientation[i])*previous_.orientation[i];
                a+=double(frame.orientation[i])*frame.orientation[i];b+=double(previous_.orientation[i])*previous_.orientation[i];}
            if(a>1e-8&&b>1e-8)result.submittedRotationDegrees=2*std::acos(std::clamp(std::abs(dot)/std::sqrt(a*b),0.,1.))*radiansToDegrees;
        }
        previous_=frame;inverseView_=inverse;projection_=projection;ready_=true;
        return result;
    }
};
}
