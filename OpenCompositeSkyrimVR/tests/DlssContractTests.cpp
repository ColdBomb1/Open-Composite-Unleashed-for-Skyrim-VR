// Standalone tests for the policy used by the real DLSS wrapper; no GPU needed.
#include "../OpenOVR/Compositor/DlssContracts.h"
#include <cstdlib>
#include <iostream>

using namespace dlss_contract;
static_assert(FeatureFlags(false, false) == 66);
static_assert(FeatureFlags(true, false) == 74);
static_assert(FeatureFlags(false, true) == 70);
static_assert(FeatureFlags(false, false, true) == 67);
static_assert(FeatureFlags(false, false, false, true) == 64);
static_assert(UVToPixelScale(2114, 1.f) == 2114.f);
static_assert(UVToPixelScale(1000, .5f) == 500.f);
static_assert(UVToPixelScale(2114, 1.f) * .5f == 1057.f);

constexpr FeatureKey baseline {2114, 2114, 3644, 3644, 1, 11, 3, 66};
constexpr bool CheckFeatureKeys()
{
    if (!(baseline == baseline)) return false;
    auto key = baseline; ++key.renderW; if (key == baseline) return false;
    key = baseline; ++key.renderH; if (key == baseline) return false;
    key = baseline; ++key.outputW; if (key == baseline) return false;
    key = baseline; ++key.outputH; if (key == baseline) return false;
    key = baseline; ++key.quality; if (key == baseline) return false;
    key = baseline; key.model = 0; if (key == baseline) return false;
    key = baseline; key.mode = -1; if (key == baseline) return false;
    key = baseline; key.flags |= kDepthInverted; if (key == baseline) return false;
    key = baseline; key.flags |= kMVJittered; if (key == baseline) return false;
    key = baseline; key.flags &= ~kMVLowRes; if (key == baseline) return false;
    key = baseline; ++key.colorFormat; if (key == baseline) return false;
    return true;
}
static_assert(CheckFeatureKeys());
constexpr Region rightEye {2114, 0, 0, 4228, 2114, 1};
constexpr Region tooWide {2114, 0, 0, 4229, 2114, 1};
constexpr Region shortCopy {2114, 0, 0, 4200, 2114, 1};
constexpr Region inverted {4228, 0, 0, 2114, 2114, 1};
constexpr Region wrongSlice {2114, 0, 1, 4228, 2114, 2};
static_assert(ValidInputRegion(4228,2114,2114,2114,&rightEye));
static_assert(ValidInputRegion(2114,2114,2114,2114,nullptr));
static_assert(!ValidInputRegion(4228,2114,2114,2114,&tooWide));
static_assert(!ValidInputRegion(4228,2114,2114,2114,&shortCopy));
static_assert(!ValidInputRegion(4228,2114,2114,2114,&inverted));
static_assert(!ValidInputRegion(4228,2114,2114,2114,&wrongSlice));
static_assert(!ValidInputRegion(2114,2000,2114,2114,nullptr));
static_assert(!ValidInputRegion(2114,2114,0,2114,nullptr));

void Check(bool ok) { if (!ok) std::abort(); }
int main()
{
    History eyes[4];
    for (auto& eye : eyes) Check(eye.NeedsReset(false));
    { EvaluationAttempt first {eyes[0]}; first.Accept(); }
    Check(!eyes[0].NeedsReset(false));
    Check(eyes[0].NeedsReset(true));
    Check(eyes[1].NeedsReset(false));
    // Alternating native/generated AFW input must not reset a healthy handle.
    for (int frame = 0; frame < 100; ++frame) {
        EvaluationAttempt next {eyes[0]};
        Check(!eyes[0].NeedsReset(false));
        next.Accept();
    }
    { EvaluationAttempt failed {eyes[0]}; }
    Check(eyes[0].NeedsReset(false));
    { EvaluationAttempt retryFailed {eyes[0]}; }
    Check(eyes[0].NeedsReset(false));
    { EvaluationAttempt recovered {eyes[0]}; recovered.Accept(); }
    Check(!eyes[0].NeedsReset(false));
    eyes[0].Invalidate(); // compositor skipped evaluation entirely
    Check(eyes[0].NeedsReset(false));
    { EvaluationAttempt other {eyes[1]}; other.Accept(); }
    eyes[0].Invalidate();
    Check(!eyes[1].NeedsReset(false)); // no cross-eye reset
    Check(eyes[2].NeedsReset(false));  // ASW history independent of AFW
    std::cout << "DLSS contract tests passed\n";
}
