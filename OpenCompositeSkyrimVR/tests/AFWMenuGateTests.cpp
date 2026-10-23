#include "../DrvOpenXR/AFWMenuGate.h"
#include <cstdio>
#include <cstdint>

namespace {
unsigned checks = 0, failures = 0;
void Check(bool ok, const char* message) {
    ++checks;
    if (!ok) { ++failures; std::fprintf(stderr, "FAIL: %s\n", message); }
}
// The same output decision used in XrBackend, with distinguishable native and
// old/generated image tokens. No GPU or game timing is needed to test whether
// reconstruction is called or an old warped image is selected during recovery.
struct FrameRig {
    afw_menu::Gate gate;
    uint64_t generation = 100;
    unsigned warpCalls = 0, frame = 0;
    bool skip = false;
    struct Result { bool native, skip; uint64_t left, right; };
    void Begin(bool menu) {
        ++frame; gate.BeginFrame(menu, generation);
        skip = !gate.NativeOutputRequired();
    }
    Result End(bool menu, bool completePair = true) {
        gate.Observe(menu);
        const bool native = gate.NativeOutputRequired();
        if (completePair) ++generation;
        const uint64_t left = uint64_t(frame) * 10 + 1, right = uint64_t(frame) * 10 + 2;
        if (native) {
            gate.CompleteNativeFrame(generation, completePair);
            return {true, skip, left, right};
        }
        ++warpCalls;
        return {false, skip, left, 900000 + frame};
    }
    Result Run(bool menuStart, bool menuEnd, bool completePair = true) {
        Begin(menuStart); return End(menuEnd, completePair);
    }
};
}

int main() {
    FrameRig r;
    auto normal = r.Run(false, false);
    Check(!normal.native && normal.skip && r.warpCalls == 1, "ordinary AFW operation unchanged");
    auto opening = r.Run(true, true);
    Check(opening.native && !opening.skip && r.warpCalls == 1, "opening menu disables skip and warp");
    Check(opening.left == 21 && opening.right == 22, "menu displays both current native image tokens");
    for (int i = 0; i < 100; ++i) {
        auto menu = r.Run(true, true);
        Check(menu.native && !menu.skip && r.warpCalls == 1, "menu never reconstructs UI");
        Check(r.gate.NativePairsRemaining() == 2, "menu frames cannot age out recovery");
    }
    auto resume1 = r.Run(false, false);
    Check(resume1.native && !resume1.skip && r.warpCalls == 1, "first resumed frame is native output");
    Check(resume1.right == uint64_t(r.frame) * 10 + 2, "first resumed output never selects old menu warp");
    Check(r.gate.NativePairsRemaining() == 1, "first fresh pair counts once");
    auto resume2 = r.Run(false, false);
    Check(resume2.native && !resume2.skip && r.warpCalls == 1, "second resumed frame remains native output");
    Check(!r.gate.NativeOutputRequired(), "two fresh native pairs finish menu recovery");
    auto resume3 = r.Run(false, false);
    Check(!resume3.native && resume3.skip && r.warpCalls == 2, "warp allowed only after two native pairs");

    // Menu opening after render-control: the already-skipped world cannot count
    // as a fully native pair, even though native UI output is selected.
    FrameRig late;
    late.Begin(false); auto lateOpen = late.End(true);
    Check(lateOpen.native && lateOpen.skip && late.warpCalls == 0, "late menu opening blocks final reconstruction");
    Check(late.gate.NativePairsRemaining() == 2, "late opening cannot certify skipped world history");
    auto lateClose = late.Run(true, false);
    Check(lateClose.native && !lateClose.skip && late.gate.NativePairsRemaining() == 2,
        "mid-frame close keeps menu-contaminated frame out of recovery");
    late.Run(false, false); late.Run(false, false);
    Check(!late.Run(false, false).native, "late open/close resumes after clean native pairs");

    FrameRig flash;
    flash.Begin(false); flash.gate.Observe(true); auto flashClose = flash.End(false);
    Check(flashClose.native && flashClose.skip && flash.warpCalls == 0,
        "observed open-and-close in one frame still blocks stale output");
    Check(flash.gate.NativePairsRemaining() == 2, "same-frame menu excursion requalifies both pairs");

    FrameRig failed;
    failed.Run(true, true);
    auto noPair = failed.Run(false, false, false);
    Check(noPair.native && !noPair.skip && failed.gate.NativePairsRemaining() == 2,
        "incomplete cache does not advance native recovery");
    failed.Begin(false);
    Check(!failed.gate.CompleteNativeFrame(failed.generation, true), "stale published pair cannot advance recovery");
    ++failed.generation;
    Check(!failed.gate.CompleteNativeFrame(failed.generation, true), "duplicate completion cannot retroactively certify frame");
    failed.Run(false, false);
    Check(failed.gate.NativePairsRemaining() == 1, "new complete pair resumes counting");
    Check(!failed.gate.CompleteNativeFrame(failed.generation + 1, true), "repeated end call cannot double count");
    failed.Run(false, false);
    Check(!failed.gate.NativeOutputRequired(), "two valid pairs recover despite earlier failures");

    FrameRig reopen;
    reopen.Run(true, true); reopen.Run(false, false);
    Check(reopen.gate.NativePairsRemaining() == 1, "reopen fixture partially recovered");
    reopen.Run(true, true);
    Check(reopen.gate.NativePairsRemaining() == 2, "reopening restarts native pair requirement");
    reopen.Run(false, false); reopen.Run(false, false);
    Check(!reopen.Run(false, false).native, "reopened menu recovers normally");

    afw_menu::Gate gate;
    gate.Observe(true); gate.Reset();
    Check(!gate.NativeOutputRequired(), "AFW disabled reset leaves ASW/non-AFW output unblocked");
    gate.Suspend();
    Check(gate.NativeOutputRequired(), "session interruption requires fresh native history");
    Check(!gate.CompleteNativeFrame(500, true), "suspended frame cannot be certified");
    gate.BeginFrame(false, 500); gate.CompleteNativeFrame(501, true);
    gate.BeginFrame(false, 501); gate.CompleteNativeFrame(502, true);
    Check(!gate.NativeOutputRequired(), "session recovery requires two begun native frames");
    gate.Observe(true); gate.BeginFrame(false, 502);
    Check(!gate.CompleteNativeFrame(0, true), "invalid published generation cannot certify native pair");

    gate.Reset();
    Check(gate.RuntimeRecoveryState()==0,"startup has no menu certificate");
    gate.BeginFrame(true,10);gate.CompleteNativeFrame(11,true);
    Check(gate.RuntimeRecoveryState()==1,"menu pair is not recovery proof");
    gate.BeginFrame(false,11);gate.CompleteNativeFrame(12,true);
    Check(gate.RuntimeRecoveryState()==1,"one fresh pair insufficient");
    gate.BeginFrame(false,12);gate.CompleteNativeFrame(13,false);
    Check(gate.RuntimeRecoveryState()==1,"incomplete second pair insufficient");
    gate.BeginFrame(false,13);gate.CompleteNativeFrame(14,true);
    Check(gate.RuntimeRecoveryState()==2,"two completed native pairs authorize recovery");
    gate.BeginFrame(false,14);
    Check(gate.RuntimeRecoveryState()==2,"certificate survives additional native recovery frames");
    gate.Suspend();Check(gate.RuntimeRecoveryState()==0,"session suspension revokes menu certificate");
    std::printf("AFWMenuGateTests: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
