#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstddef>
#include <type_traits>

// Persistent, render-thread AFW-only control. This is deliberately separate
// from capture/native-reference replies and their bounded diagnostic budgets.
namespace afw_native_runtime {
inline constexpr char ControlExport[] = "OCUAFWNativeRuntimeControlV1";
inline constexpr HRESULT NativeHandsActive = 5;
struct ControlV1 {
    uint32_t byteSize = sizeof(ControlV1), version = 1, sequence = 0, sourceEye = 0;
    uint32_t enabled = 0, eligible = 0;
};
using ControlFn = HRESULT(__cdecl*)(const ControlV1*);
// V1 remains cold-recovery compatible with older DLLs. V2 distinguishes an
// ordinary menu suspension from renderer invalidation. Ready is granted only
// by the compositor's completed-native-pair gate, never by elapsed time.
inline constexpr char ControlExportV2[] = "OCUAFWNativeRuntimeControlV2";
enum class MenuRecovery : uint32_t { None=0, Waiting=1, Ready=2 };
struct ControlV2 {
    uint32_t byteSize=sizeof(ControlV2),version=2,sequence=0,sourceEye=0;
    uint32_t enabled=0,eligible=0,menuRecovery=0,reserved=0;
    uint64_t domainEpoch=0;
    ControlV1 Legacy() const {
        ControlV1 c;c.sequence=sequence;c.sourceEye=sourceEye;
        c.enabled=enabled;c.eligible=eligible;return c;
    }
};
using ControlFnV2=HRESULT(__cdecl*)(const ControlV2*);
inline bool Valid(const ControlV1& c) {
    return c.byteSize == sizeof(c) && c.version == 1 && c.sourceEye < 2
        && c.enabled <= 1 && c.eligible <= 1;
}
inline bool CanActivate(const ControlV1& c, HRESULT reply, uint32_t expectedSequence,
    bool independentlyEligible) {
    return Valid(c) && c.enabled == 1 && c.eligible == 1
        && c.sequence == expectedSequence && independentlyEligible
        && reply == NativeHandsActive;
}
inline bool Valid(const ControlV2& c) {
    return c.byteSize==sizeof(c)&&c.version==2&&Valid(c.Legacy())&&c.reserved==0
        && c.menuRecovery<=uint32_t(MenuRecovery::Ready)
        && (!c.eligible||c.domainEpoch)
        && (!c.menuRecovery||(c.enabled&&c.domainEpoch))
        && (c.menuRecovery!=uint32_t(MenuRecovery::Waiting)||!c.eligible);
}
static_assert(sizeof(ControlV2)==40&&offsetof(ControlV2,domainEpoch)==32);
static_assert(std::is_standard_layout_v<ControlV2>&&std::is_trivially_copyable_v<ControlV2>);
static_assert(sizeof(ControlV1) == 24);
static_assert(offsetof(ControlV1, enabled) == 16 && offsetof(ControlV1, eligible) == 20);
static_assert(std::is_standard_layout_v<ControlV1> && std::is_trivially_copyable_v<ControlV1>);
static_assert(NativeHandsActive != S_OK && NativeHandsActive != S_FALSE
    && NativeHandsActive != 2 && NativeHandsActive != 3 && NativeHandsActive != 4);
// Local OC provenance keys, not fields of the exported ABI. The bridge resource
// generation plus identities/grid prevents a resumed mode using another domain.
struct ResourceDomain {
    uint64_t generation = 0, context = 0, device = 0, depth = 0, motion = 0;
    uint32_t depthWidth = 0, depthHeight = 0, motionWidth = 0, motionHeight = 0;
};
inline bool ValidDomain(const ResourceDomain& d) {
    return d.generation && d.context && d.device && d.depth && d.motion
        && d.depthWidth && !(d.depthWidth & 1u) && d.depthHeight
        && d.motionWidth && !(d.motionWidth & 1u) && d.motionHeight;
}
inline bool SameDomain(const ResourceDomain& a, const ResourceDomain& b) {
    return ValidDomain(a) && ValidDomain(b) && a.generation == b.generation
        && a.context == b.context && a.device == b.device && a.depth == b.depth
        && a.motion == b.motion && a.depthWidth == b.depthWidth
        && a.depthHeight == b.depthHeight && a.motionWidth == b.motionWidth
        && a.motionHeight == b.motionHeight;
}
struct HistoryKey {
    uint32_t mode = 0, sequence = 0; // 0=inactive, 1=timed visible, 2=persistent
    ResourceDomain domain;
};
inline bool HistoryContinuous(const HistoryKey& previous, const HistoryKey& current) {
    return previous.mode != 0 && current.mode == previous.mode
        && current.sequence == previous.sequence + uint32_t(1)
        && SameDomain(previous.domain, current.domain);
}
}
