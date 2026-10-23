#pragma once
#include "AFWBodyCaptureContract.h"

// Capture-only, render-thread ABI. S_OK requests one fully native stereo frame;
// no persistent lease, synthetic texture, or production bridge mutation.
namespace afw_material {
inline constexpr char ControlExport[] = "OCUAFWMaterialOracleControlV1";
inline constexpr char SubmitExport[] = "OCUAFWMaterialOracleSubmitV1";
// Explicit experimental replies: NEVER disable world skipping. A receiver
// older than this extension ignores them (only S_OK grants a native frame).
inline constexpr HRESULT NativeMaterialActive=2, NativeMaterialCapture=3;
inline constexpr HRESULT NativeHandsVisible=4; // bounded AFW-only visible candidate
struct ControlV1 {
    uint32_t byteSize=sizeof(ControlV1), version=1, sequence=0, sourceEye=0;
    uint32_t eligible=0; // ordinary AFW skip, gameplay, no temporal upscaler/capture
};
inline bool Valid(const ControlV1& c) {
    return c.byteSize==sizeof(c) && c.version==1 && c.sourceEye<2 && c.eligible<=1;
}
using ControlFn=HRESULT(__cdecl*)(const ControlV1*);
using SubmitFn=HRESULT(__cdecl*)(ID3D11DeviceContext*,const afw_capture::NativeFrameV1*);
static_assert(sizeof(ControlV1)==20);
// Independent OC-side ceiling: a misbehaving receiver cannot disable skipping
// indefinitely. Even rejected/incomplete captures consume a native-frame token.
struct OverrideBudget {
    unsigned used=0;
    uint32_t last=0;
    bool seen=false;
    bool Accept(const ControlV1& c,HRESULT reply) {
        if(!Valid(c) || !c.eligible || reply!=S_OK || used>=2 || (seen && c.sequence==last)) return false;
        seen=true; last=c.sequence; ++used; return true;
    }
};
struct MaterialLeaseBudget {
    uint64_t start=0; unsigned used=0; bool started=false,seen=false; uint32_t last=0;
    bool Accept(const ControlV1& c,HRESULT reply,uint64_t tick) {
        const bool visible=reply==NativeHandsVisible;
        if(!Valid(c) || !c.eligible || (reply!=NativeMaterialActive && reply!=NativeMaterialCapture && !visible) ||
           used>=(visible?18000u:3600u) || (seen && last==c.sequence))return false;
        if(!started){start=tick;started=true;}
        if(tick<start || tick-start>=(visible?150000u:60000u))return false;
        seen=true;last=c.sequence;++used;return true;
    }
};
}
