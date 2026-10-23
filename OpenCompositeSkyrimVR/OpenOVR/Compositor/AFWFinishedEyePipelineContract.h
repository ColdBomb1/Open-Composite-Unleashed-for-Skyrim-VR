#pragma once
#include "AFWFinishedEyeGeometryContract.h"

namespace afw_finished_pipeline {
inline constexpr char ExportName[]="OCUAFWFinishedEyePipelineV1";
// Audited depth/world stages are finished and restored at source submission.
// Submit can occur before the parent native player-view invocation returns.
// Counts describe actual selected work, not every retained native pass.
struct ReceiptV1 {
    uint32_t byteSize=sizeof(ReceiptV1),version=1,sequence=0,eye=2;
    uint32_t complete=0,restored=0,depthCalls=0,worldCalls=0;
    uint64_t worldConfirmed=0,depthConfirmed=0,deferredReduced=0;
    uint64_t nativeGroups=0,issuedGroups=0,failures=0;
};
using ReadFn=HRESULT(__cdecl*)(const afw_finished_geometry::RequestV1*,ReceiptV1*);
static_assert(sizeof(ReceiptV1)==80);
// V1 remains unchanged for historical capture consumers. V2 certifies a closed
// observed prepass, including frames with no eligible Utility/tree draw.
inline constexpr char DepthExportName[]="OCUAFWFinishedEyePipelineV2";
struct ReceiptV2 {
    uint32_t byteSize=sizeof(ReceiptV2),version=2;
    ReceiptV1 frame;
    uint32_t depthClosed=0,depthObserverReady=0;
    uint64_t depthScopes=0,depthQualified=0,depthMono=0,depthRetained=0,depthRejected=0,depthFailures=0;
};
inline bool DepthCertified(const ReceiptV2& r){
    const auto& f=r.frame;
    return r.byteSize==sizeof(r)&&r.version==2&&f.byteSize==sizeof(f)&&f.version==1&&
        f.complete&&f.restored&&!f.failures&&f.depthCalls==1&&f.worldCalls==1&&
        r.depthClosed==1&&r.depthObserverReady==1&&!r.depthRejected&&!r.depthFailures&&
        r.depthQualified==r.depthMono&&r.depthMono==f.depthConfirmed&&
        (!r.depthQualified||r.depthScopes);
}
using ReadDepthFn=HRESULT(__cdecl*)(const afw_finished_geometry::RequestV1*,ReceiptV2*);
static_assert(sizeof(ReceiptV2)==144);

}
