#include "../OpenOVR/Compositor/AFWNativeRuntimeContract.h"
#include <cstdio>
#include <limits>
#include <initializer_list>

namespace {
unsigned checks = 0, failures = 0;
void Check(bool value, const char* label) {
    ++checks;
    if (!value) { ++failures; std::fprintf(stderr, "FAIL: %s\n", label); }
}
afw_native_runtime::ResourceDomain Domain() {
    afw_native_runtime::ResourceDomain d;
    d.generation = 7; d.context = 11; d.device = 13; d.depth = 17; d.motion = 19;
    d.depthWidth = 5156; d.depthHeight = 2578;
    d.motionWidth = 5156; d.motionHeight = 2578;
    return d;
}
}

int main() {
    using namespace afw_native_runtime;
    ControlV1 c;
    Check(sizeof(c) == 24 && c.byteSize == 24 && c.version == 1, "wire ABI/default version");
    Check(Valid(c) && !c.enabled && !c.eligible, "default is inactive");
    c.sequence = 100; c.enabled = c.eligible = 1;
    for (uint32_t eye = 0; eye < 2; ++eye) {
        c.sourceEye = eye;
        Check(CanActivate(c, NativeHandsActive, 100, true), "both source-eye parities accepted");
        for (HRESULT reply : { S_OK, S_FALSE, HRESULT(2), HRESULT(3), HRESULT(4), HRESULT(6), E_FAIL, E_NOINTERFACE })
            Check(!CanActivate(c, reply, 100, true), "only persistent reply grants permission");
    }
    Check(!CanActivate(c, NativeHandsActive, 99, true), "stale sequence rejected");
    Check(!CanActivate(c, NativeHandsActive, 100, false), "independent OC rejection wins");
    auto bad = c; bad.byteSize = 20; Check(!Valid(bad), "old diagnostic wire size rejected");
    bad = c; bad.byteSize = 28; Check(!Valid(bad), "unknown larger wire size rejected");
    bad = c; bad.version = 0; Check(!Valid(bad), "zero version rejected");
    bad = c; bad.version = 2; Check(!Valid(bad), "unknown version rejected");
    bad = c; bad.sourceEye = 2; Check(!Valid(bad), "invalid eye rejected");
    bad = c; bad.enabled = 2; Check(!Valid(bad), "nonboolean enabled rejected");
    bad = c; bad.eligible = 2; Check(!Valid(bad), "nonboolean eligible rejected");
    bad = c; bad.enabled = 0; Check(!CanActivate(bad, NativeHandsActive, 100, true), "config off rejects grant");
    bad = c; bad.eligible = 0; Check(!CanActivate(bad, NativeHandsActive, 100, true), "ineligible rejects grant");
    // Persistent grants do not inherit the timed visible candidate's 18,000-frame cap.
    for (uint32_t sequence = 0; sequence < 100000; ++sequence) {
        c.sequence = sequence; c.sourceEye = sequence & 1;
        Check(CanActivate(c, NativeHandsActive, sequence, true), "persistent sequence beyond diagnostic budget");
    }
    c.sequence = (std::numeric_limits<uint32_t>::max)();
    Check(CanActivate(c, NativeHandsActive, c.sequence, true), "last sequence accepted");
    c.sequence = 0;
    Check(CanActivate(c, NativeHandsActive, 0, true), "wrapped sequence is not an invalid sentinel");

    auto domain = Domain();
    ControlV2 v2;
    Check(sizeof(v2)==40&&Valid(v2),"V2 default bounded inactive packet");
    v2.enabled=v2.eligible=1;
    Check(!Valid(v2),"V2 eligibility requires renderer epoch");
    v2.domainEpoch=7;Check(Valid(v2),"V2 current renderer packet");
    v2.menuRecovery=1;Check(!Valid(v2),"waiting recovery cannot activate");
    v2.eligible=0;Check(Valid(v2),"waiting preserves only initialization");
    v2.menuRecovery=2;v2.eligible=1;Check(Valid(v2),"fresh pair certificate accepts eligibility");
    auto badV2=v2;badV2.byteSize=24;Check(!Valid(badV2),"V1 size cannot masquerade as V2");
    badV2=v2;badV2.version=1;Check(!Valid(badV2),"V1 version rejected on V2 export");
    badV2=v2;badV2.reserved=1;Check(!Valid(badV2),"unknown V2 flags rejected");
    badV2=v2;badV2.menuRecovery=3;Check(!Valid(badV2),"unknown recovery state rejected");
    badV2=v2;badV2.enabled=0;Check(!Valid(badV2),"disabled mode cannot carry resume certificate");
    badV2=v2;badV2.domainEpoch=0;Check(!Valid(badV2),"certificate requires nonzero domain epoch");
    Check(ValidDomain(domain) && SameDomain(domain, domain), "complete domain accepted");
    Check(!ValidDomain(ResourceDomain{}), "empty domain rejected");
    const auto u64Fields = { &ResourceDomain::generation, &ResourceDomain::context,
        &ResourceDomain::device, &ResourceDomain::depth, &ResourceDomain::motion };
    for (auto field : u64Fields) {
        auto changed = domain; changed.*field = 0;
        Check(!ValidDomain(changed) && !SameDomain(domain, changed), "missing resource identity rejected");
        changed = domain; ++(changed.*field);
        Check(!SameDomain(domain, changed), "resource replacement/generation change rejects history");
    }
    const auto u32Fields = { &ResourceDomain::depthWidth, &ResourceDomain::depthHeight,
        &ResourceDomain::motionWidth, &ResourceDomain::motionHeight };
    for (auto field : u32Fields) {
        auto changed = domain; changed.*field = 0;
        Check(!ValidDomain(changed) && !SameDomain(domain, changed), "zero resource grid rejected");
        changed = domain; changed.*field += 2;
        Check(!SameDomain(domain, changed), "resource grid change rejects history");
    }
    auto changed = domain; ++changed.depthWidth;
    Check(!ValidDomain(changed), "odd depth SBS grid rejected");
    changed = domain; ++changed.motionWidth;
    Check(!ValidDomain(changed), "odd motion SBS grid rejected");
    // Different depth/MV grids are allowed in the contract: consumers validate and map them.
    changed = domain; changed.motionWidth = 2578; changed.motionHeight = 1289;
    Check(ValidDomain(changed), "individually valid mixed-resolution grids accepted");

    HistoryKey previous{2, 100, domain}, current{2, 101, domain};
    Check(HistoryContinuous(previous, current), "adjacent persistent history retained");
    current.sequence = 100; Check(!HistoryContinuous(previous, current), "duplicate sequence invalidates history");
    current.sequence = 102; Check(!HistoryContinuous(previous, current), "gap invalidates history");
    current.sequence = 101; current.mode = 0;
    Check(!HistoryContinuous(previous, current), "pause invalidates history");
    current.mode = 1; Check(!HistoryContinuous(previous, current), "persistent to timed invalidates history");
    previous.mode = 1; Check(HistoryContinuous(previous, current), "adjacent timed history retained");
    current.mode = 2; Check(!HistoryContinuous(previous, current), "timed to persistent invalidates history");
    previous.mode = 0; Check(!HistoryContinuous(previous, current), "resume needs fresh native history");
    current.mode = 0; Check(!HistoryContinuous(previous, current), "inactive does not certify history");
    previous = {2, (std::numeric_limits<uint32_t>::max)(), domain}; current = {2, 0, domain};
    Check(HistoryContinuous(previous, current), "adjacent sequence wrap preserves history");
    ++current.domain.generation;
    Check(!HistoryContinuous(previous, current), "resource generation invalidates contiguous history");
    std::printf("AFWNativeRuntimeContractTests: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
