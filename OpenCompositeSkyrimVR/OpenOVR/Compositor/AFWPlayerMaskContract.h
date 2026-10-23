#pragma once
#include <cstdint>
#include <d3d11.h>

// Optional same-process render-thread ABI; independent of the 720-byte bridge.
// Call at native Submit, on the producer's immediate context. The producer
// queues a resolve against the supplied final main depth. No CPU/GPU wait.
namespace afw_player {
inline constexpr char ExportName[] = "OCUAFWResolvePlayerMaskV1";
// Published before rendering, separately from the bridge's raster-skip bit.
// A native-oracle frame renders BOTH eyes but still needs player ownership.
inline constexpr char FrameControlExportName[] = "OCUAFWPlayerFrameControlV1";
struct FrameControlV1 {
    uint32_t byteSize = sizeof(FrameControlV1), version = 1, sequence = 0;
    uint32_t nativeEyeBits = 0; // 0: collector off; 1/2: one native eye; 3: both.
};
inline bool Valid(const FrameControlV1& value) {
    return value.byteSize == sizeof(value) && value.version == 1 && value.nativeEyeBits <= 3;
}
using PlayerFrameControlV1 = HRESULT(__cdecl*)(const FrameControlV1*);
static_assert(sizeof(FrameControlV1) == 16);
// Optional per-sequence extension. Native original-PS coverage replaces these
// legacy planes, but native material routing still needs live player ancestry.
// Older producers keep collecting normally when this export is unavailable.
inline constexpr char MaskPolicyExportName[] = "OCUAFWPlayerMaskPolicyV1";
struct MaskPolicyV1 {
    uint32_t byteSize = sizeof(MaskPolicyV1), version = 1, sequence = 0;
    uint32_t scopeOnly = 0;
};
inline bool Valid(const MaskPolicyV1& value) {
    return value.byteSize == sizeof(value) && value.version == 1 && value.scopeOnly <= 1;
}
using PlayerMaskPolicyV1 = HRESULT(__cdecl*)(const MaskPolicyV1*);
static_assert(sizeof(MaskPolicyV1) == 16);
enum class Status : uint32_t { Unavailable, Partial, Ready, ReadyEmpty };
// Ready means complete for the observed player LIGHTING pass contract, not an
// oracle for all material families. Original PS discard/stencil are not replayed.
inline constexpr uint32_t LightingPlayerCoverage = 1;
struct RequestV1 {
    uint32_t byteSize = sizeof(RequestV1), version = 1, sequence = 0, eye = 0;
    uint64_t mainDepthIdentity = 0;
    ID3D11Texture2D* finalDepth = nullptr; // full double-wide, unflipped R32_FLOAT
    D3D11_BOX rect{}; // exact native eye half, in render-depth pixels (not output pixels)
};
struct ResultV1 {
    uint32_t byteSize = sizeof(ResultV1), version = 1, sequence = 0, eye = 0;
    uint64_t mainDepthIdentity = 0;
    Status status = Status::Unavailable;
    uint32_t coverageScope = LightingPlayerCoverage;
    // Full double-wide R8_UINT allocation on finalDepth's grid, not a cropped
    // single-eye texture. One owned COM reference on S_OK; release on EVERY path.
    // Copy the requested rect before the next frame; other texels are undefined. Never
    // use an old texture on failure, for a skipped eye, or at another resolution.
    ID3D11Texture2D* mask = nullptr;
    uint32_t strictDraws = 0, prepassedDraws = 0, unsupportedDraws = 0, failureFlags = 0;
};
inline bool Usable(const RequestV1& req, const ResultV1& result) {
    return result.byteSize == sizeof(result) && result.version == 1 && result.mask &&
        result.sequence == req.sequence && result.eye == req.eye &&
        req.mainDepthIdentity && result.mainDepthIdentity == req.mainDepthIdentity &&
        result.coverageScope == LightingPlayerCoverage &&
        (result.status == Status::Ready || result.status == Status::ReadyEmpty);
}
using ResolvePlayerMaskV1 = HRESULT(__cdecl*)(ID3D11DeviceContext*, const RequestV1*, ResultV1*);
static_assert(sizeof(RequestV1) == 56 && sizeof(ResultV1) == 56);
} // namespace afw_player
