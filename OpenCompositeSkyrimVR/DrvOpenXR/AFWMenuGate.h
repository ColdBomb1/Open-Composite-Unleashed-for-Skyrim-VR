#pragma once
#include <cstdint>

// Render-thread-only AFW output gate. Ordinary menus already disable world
// suppression; they must also bypass reconstruction of the final UI composite.
// This does not change ASW's pause or frame-injection behavior.
namespace afw_menu {
class Gate {
    bool open_ = false, frameBegun_ = false, frameCompleted_ = false;
    bool nativeAtBegin_ = false, sawMenuThisFrame_ = false;
    uint32_t nativePairsRemaining_ = 0;
    uint64_t generationAtBegin_ = 0;
    bool menuRecoveryTracked_ = false;
public:
    void Reset() { *this = Gate{}; }
    void Suspend() {
        menuRecoveryTracked_ = false;
        nativePairsRemaining_ = 2;
        frameBegun_ = false;
    }
    void Observe(bool open) {
        if (open) menuRecoveryTracked_ = true;
        if (open || open_ != open) nativePairsRemaining_ = 2;
        open_ = open;
        if (open) sawMenuThisFrame_ = true;
    }
    void BeginFrame(bool open, uint64_t publishedGeneration) {
        frameBegun_ = true; frameCompleted_ = false; sawMenuThisFrame_ = false;
        Observe(open);
        nativeAtBegin_ = NativeOutputRequired();
        generationAtBegin_ = publishedGeneration;
    }
    bool NativeOutputRequired() const {
        return open_ || nativePairsRemaining_ != 0 || sawMenuThisFrame_;
    }
    // Only a frame that STARTED without world suppression may refill history.
    // A menu appearing after render-control cannot certify that partially
    // skipped world frame as a fresh native stereo pair.
    bool CompleteNativeFrame(uint64_t publishedGeneration, bool pairReady) {
        if (!frameBegun_ || frameCompleted_) return false;
        frameCompleted_ = true;
        if (!nativeAtBegin_ || open_ || sawMenuThisFrame_ || !pairReady ||
            !publishedGeneration || publishedGeneration == generationAtBegin_)
            return false;
        if (nativePairsRemaining_) --nativePairsRemaining_;
        return true;
    }
    uint32_t NativePairsRemaining() const { return nativePairsRemaining_; }
    // 0=not a menu recovery, 1=waiting, 2=two complete fresh native pairs.
    // Retained after recovery so the additional reconstruction recovery frames
    // can finish before the first skipped frame resumes initialized producers.
    uint32_t RuntimeRecoveryState() const {
        return !menuRecoveryTracked_?0u:NativeOutputRequired()?1u:2u;
    }
};
}
