// Compile-only portable tests exercise the exact runtime sizing policy.
#include "../DrvOpenXR/AFWCaptureBudget.h"

using afw_capture::PlanBuffers;
constexpr uint64_t GiB = 1ull << 30;
constexpr uint64_t MiB = 1ull << 20;
constexpr auto largeOutput = PlanBuffers(900 * MiB, 32 * GiB, 200 * GiB);
static_assert(largeOutput.capacity == 12 && largeOutput.preFrames == 4);
static_assert(largeOutput.capacity * 900 * MiB <= largeOutput.memoryBudget);
constexpr auto memoryLimited = PlanBuffers(GiB, 16 * GiB, 200 * GiB);
static_assert(memoryLimited.capacity == 8 && memoryLimited.preFrames == 4);
static_assert(PlanBuffers(GiB, 15 * GiB, 200 * GiB).capacity == 0);
constexpr auto diskLimited = PlanBuffers(GiB, 32 * GiB, 10 * GiB);
static_assert(diskLimited.capacity == 8 && diskLimited.preFrames == 4);
static_assert(PlanBuffers(GiB, 32 * GiB, 9 * GiB).capacity == 0);
static_assert(PlanBuffers(GiB, 32 * GiB, GiB).capacity == 0);
static_assert(PlanBuffers(GiB, 0, 200 * GiB).capacity == 0);
static_assert(PlanBuffers(0, 32 * GiB, 200 * GiB).capacity == 0);
constexpr auto longBurst = PlanBuffers(500 * MiB, 32 * GiB, 200 * GiB);
static_assert(longBurst.capacity == 24 && longBurst.preFrames == 8);
static_assert(PlanBuffers(MiB, 32 * GiB, 200 * GiB).capacity == 48);
static_assert(PlanBuffers(MiB, 32 * GiB, 200 * GiB, 11).capacity == 10);
static_assert(PlanBuffers(MiB, 32 * GiB, 200 * GiB, 7).capacity == 0);
// Property sweep: accepted plans fit both budgets and contain full eye pairs.
constexpr bool CheckBudgets()
{
    for (uint64_t memoryGiB = 0; memoryGiB <= 64; ++memoryGiB)
        for (uint64_t diskGiB = 0; diskGiB <= 40; ++diskGiB) {
            auto p = PlanBuffers(800 * MiB, memoryGiB * GiB, diskGiB * GiB);
            if (!p.capacity) continue;
            if (p.capacity % 2 || p.preFrames % 2 || p.capacity < p.preFrames + 4
                || p.capacity > 48 || p.capacity * 800 * MiB > p.memoryBudget
                || p.capacity * 800 * MiB > p.diskBudget) return false;
        }
    return true;
}
static_assert(CheckBudgets());
