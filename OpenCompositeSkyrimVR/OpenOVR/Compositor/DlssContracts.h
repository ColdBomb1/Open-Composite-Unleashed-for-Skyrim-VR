#pragma once

#include <cstdint>

// GPU-independent parts of the NGX contract, shared by runtime and unit tests.
// Bit values are checked against the installed NGX SDK in DlssUpscaler.cpp.
namespace dlss_contract {
constexpr uint32_t kHDR = 1u;
constexpr uint32_t kMVLowRes = 1u << 1;
constexpr uint32_t kMVJittered = 1u << 2;
constexpr uint32_t kDepthInverted = 1u << 3;
constexpr uint32_t kAutoExposure = 1u << 6;

constexpr uint32_t FeatureFlags(bool invertedDepth, bool jitteredMotion, bool hdr = false, bool outputMotion = false)
{
    return (outputMotion ? 0u : kMVLowRes) | kAutoExposure | (hdr ? kHDR : 0u)
        | (invertedDepth ? kDepthInverted : 0u)
        | (jitteredMotion ? kMVJittered : 0u);
}

struct FeatureKey {
    uint32_t renderW = 0, renderH = 0, outputW = 0, outputH = 0;
    int quality = 0, model = 0, mode = -1;
    uint32_t flags = 0;
    uint32_t colorFormat = 0;

    constexpr bool operator==(const FeatureKey& b) const
    {
        return renderW == b.renderW && renderH == b.renderH
            && outputW == b.outputW && outputH == b.outputH
            && quality == b.quality && model == b.model
            && mode == b.mode && flags == b.flags && colorFormat == b.colorFormat;
    }
};

struct History {
    bool valid = false;
    constexpr bool NeedsReset(bool requested) const { return requested || !valid; }
    constexpr void Invalidate() { valid = false; }
    constexpr void Accept() { valid = true; }
};

// All early failures (including staging/validation) break correspondence to the
// previous evaluated image. Reset only that handle on the next successful input.
struct EvaluationAttempt {
    History& history;
    bool accepted = false;
    ~EvaluationAttempt() { if (!accepted) history.Invalidate(); }
    void Accept() { history.Accept(); accepted = true; }
};

constexpr float UVToPixelScale(uint32_t dimension, float multiplier)
{
    return static_cast<float>(dimension) * multiplier;
}

struct Region { uint32_t left, top, front, right, bottom, back; };
constexpr bool ValidInputRegion(uint32_t width, uint32_t height,
    uint32_t renderW, uint32_t renderH, const Region* region)
{
    if (!renderW || !renderH || width < renderW || height < renderH) return false;
    if (!region) return true; // NGX uses the declared top-left render subrect.
    return region->front == 0 && region->back == 1
        && region->left < region->right && region->top < region->bottom
        && region->right <= width && region->bottom <= height
        && region->right - region->left == renderW
        && region->bottom - region->top == renderH;
}
} // namespace dlss_contract
