#pragma once
#include <cmath>

namespace asw_pose {
// Actor yaw predicts motion only for legacy ASW's synthetic frame. AFW's
// authoritative eye already contains this rotation, and its missing partner
// uses the game camera transform/MVs. Applying it to either AFW eye rotates
// that eye twice. temporalAFW alone cannot identify the authoritative AFW eye.
inline void ApplySyntheticYaw(float* matrix, bool afwEnabled, bool temporalAFW,
    float rotationScale, float actorYaw) {
    if (afwEnabled || temporalAFW || rotationScale == 0.0f || actorYaw == 0.0f)
        return;
    const float theta = actorYaw * rotationScale;
    const float c = std::cos(theta), s = std::sin(theta);
    matrix[0] = c;
    matrix[2] = s;
    matrix[8] = -s;
    matrix[10] = c;
}
}
