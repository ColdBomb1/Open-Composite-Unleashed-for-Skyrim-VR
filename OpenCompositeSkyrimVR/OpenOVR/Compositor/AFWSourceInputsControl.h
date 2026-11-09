#pragma once
#include <d3d11.h>
#include <cstdint>

namespace afw_source_inputs {
// Passive renderer witness for source-input diagnostics or native peripheral
// UI protection. No eye-suppression, material-retention, or capture grant.
// Sent from original Submit using the producer's immediate context.
inline constexpr char ExportName[]="OCUAFWSourceInputsSubmitV1";
struct SubmitV1 {
    uint32_t byteSize=sizeof(SubmitV1),version=1,sequence=0,worldReady=0;
    ID3D11DeviceContext* context=nullptr;
    ID3D11Texture2D* mainDepth=nullptr;
};
static_assert(sizeof(SubmitV1)==32);
inline bool Valid(const SubmitV1& v){return v.byteSize==sizeof(v)&&v.version==1&&v.worldReady<=1&&v.context;}
using SubmitFn=HRESULT(__cdecl*)(const SubmitV1*);
}
