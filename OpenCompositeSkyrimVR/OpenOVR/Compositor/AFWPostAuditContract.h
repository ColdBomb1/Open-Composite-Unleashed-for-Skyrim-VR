#pragma once
#include <d3d11.h>
#include <cstdint>

namespace afw_post_audit {
inline constexpr char Request[]="FinishedEyePostAudit.request";
inline constexpr char Export[]="OCUAFWPostAuditQueryV1";
inline constexpr char EndExport[]="OCUAFWPostAuditEndV1";
// Ordinals refer to completed eligible pairs in each 512-pair block. Both
// alternating source parities are sampled after settling, twelve per block.
inline bool Wants(uint32_t ordinal){
    return ordinal>=129&&ordinal<=480&&
        ((ordinal%64==32)||(ordinal%64==1));
}
struct State {
    uint32_t size=sizeof(State),version=1,sequence=0,eye=2;
    uint32_t phase=6,mode=0,ordinal=0,complete=0;
};
static_assert(sizeof(State)==32);
using QueryFn=bool(__cdecl*)(ID3D11DeviceContext*,State*,bool);
using EndFn=void(__cdecl*)();
}
