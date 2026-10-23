#pragma once
#include <algorithm>
#include <cstdint>

namespace afw_capture {
// Capture is diagnostic, not a reason to exhaust system memory. Keep each
// source at full resolution/precision and shorten the time interval instead.
struct BufferPlan {
    uint64_t memoryBudget = 0;
    uint64_t diskBudget = 0;
    uint32_t capacity = 0;
    uint32_t preFrames = 0;
};

constexpr BufferPlan PlanBuffers(uint64_t bytesPerFrame, uint64_t availableMemory,
    uint64_t availableDisk, uint32_t maximumFrames = 48)
{
    BufferPlan plan;
    plan.memoryBudget = (std::min<uint64_t>)(12ull << 30, availableMemory / 2);
    plan.diskBudget = availableDisk > (2ull << 30) ? availableDisk - (2ull << 30) : 0;
    if (!bytesPerFrame) return plan;
    const uint64_t budget = (std::min)(plan.memoryBudget, plan.diskBudget);
    plan.capacity = static_cast<uint32_t>((std::min)(uint64_t(maximumFrames), budget / bytesPerFrame)) & ~1u;
    // At least two complete eye pairs before and after onset. Longer bursts
    // retain the original eight-frame pre-roll. Opaque DLSS history is not reset.
    if (plan.capacity < 8) { plan.capacity = 0; return plan; }
    plan.preFrames = plan.capacity >= 16 ? 8 : 4;
    return plan;
}
} // namespace afw_capture
