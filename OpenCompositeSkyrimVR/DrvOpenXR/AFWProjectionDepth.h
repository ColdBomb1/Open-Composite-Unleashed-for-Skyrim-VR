#pragma once
#include <cmath>
#include <initializer_list>

namespace afw_projection {
// Column-major perspective VP. For a standard-Z perspective projection, the
// spatial part of clip Z is A times clip W, regardless of camera orientation,
// relative origin or translation. A is the raw depth of a direction at infinity.
// Derive it from the actual game VP, not the XR submission near/far defaults.
inline bool InfiniteDepth(const float* vp, float& result) noexcept {
    if(!vp)return false;
    for(int i=0;i<16;++i)if(!std::isfinite(vp[i]))return false;
    double denominator=0,numerator=0;
    for(int i:{3,7,11}){denominator+=double(vp[i])*vp[i];numerator+=double(vp[i-1])*vp[i];}
    if(denominator<1e-12)return false; // orthographic/degenerate camera
    const double a=numerator/denominator;
    if(a<1||a>1.01)return false; // standard Z, a meaningful far plane
    double error=0;
    for(int i:{3,7,11}){const double d=vp[i-1]-a*vp[i];error+=d*d;}
    if(error>denominator*1e-12)return false; // oblique/non-perspective Z
    result=float(a);return true;
}
}
