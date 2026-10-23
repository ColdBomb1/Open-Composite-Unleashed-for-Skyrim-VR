#pragma once
#include <array>
#include <cmath>
#include <algorithm>
#include <limits>

namespace afw_direct {
// Compare render domains, not bit-identical jittered projection centers.
// GetProjectionRaw adds temporal jitter equally to each side of an axis;
// its span remains unchanged. Never modify the projection sent to Skyrim.
class ProjectionWitness {
    std::array<float,8> reference_{},current_{};
    std::array<double,4> maxCenterPixels_{};
    unsigned width_=0,height_=0;
    bool observed_=false,ready_=false,stable_=true;
    const char* failure_="";
    unsigned rebases_=0;
    static bool Valid(const std::array<float,8>& f){
        for(auto v:f)if(!std::isfinite(v))return false;
        for(unsigned i=0;i<8;i+=2)if(!(f[i]<0&&f[i+1]>0))return false;
        return true;
    }
    const char* Difference(unsigned width,unsigned height) {
        if(width!=width_||height!=height_)return "render_allocation_changed";
        for(unsigned axis=0;axis<4;++axis){
            const unsigned i=2*axis;
            const double span=double(reference_[i+1])-reference_[i];
            const double nowSpan=double(current_[i+1])-current_[i];
            const double roundoff=8*std::numeric_limits<float>::epsilon()*span;
            if(std::abs(nowSpan-span)>roundoff)return "projection_extent_changed";
            const double shift=((double(current_[i])-reference_[i])+(double(current_[i+1])-reference_[i+1]))*.5;
            const double pixels=std::abs(shift/span)*(axis%2?height:width/2);
            maxCenterPixels_[axis]=(std::max)(maxCenterPixels_[axis],pixels);
            // Two samples anywhere within the usual +/-0.5 pixel jitter
            // envelope differ by at most one pixel. This fixed reference
            // prevents accumulating larger shifts through successive frames.
            if(pixels>1.001)return "projection_center_shift_exceeds_one_pixel";
        }
        return "";
    }
public:
    void Observe(const std::array<float,8>& f){current_=f;observed_=true;}
    // A startup/loading domain may change before the comparison starts. A
    // measured comparison never rebases: reject it if its domain changes.
    bool Check(unsigned width,unsigned height,bool comparisonStarted){
        if(!observed_)return false;
        if(!stable_)return false;
        const char* reason="";
        if(!Valid(current_)||!width||(width&1)||!height)reason="invalid_projection_or_extent";
        else if(ready_)reason=Difference(width,height);
        if(*reason&&comparisonStarted){stable_=false;failure_=reason;return false;}
        if(!Valid(current_)||!width||(width&1)||!height){ready_=false;return false;}
        if(!ready_||*reason){reference_=current_;width_=width;height_=height;ready_=true;++rebases_;maxCenterPixels_={};}
        return true;
    }
    bool Ready()const{return observed_&&ready_&&stable_;}
    bool Stable()const{return stable_;}
    const char* Failure()const{return failure_;}
    unsigned Rebases()const{return rebases_;}
    const auto& Reference()const{return reference_;}
    const auto& Current()const{return current_;}
    const auto& MaxCenterPixels()const{return maxCenterPixels_;}
};
}
