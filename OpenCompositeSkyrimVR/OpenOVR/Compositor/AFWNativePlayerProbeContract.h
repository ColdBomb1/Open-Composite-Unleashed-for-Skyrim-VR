#pragma once
#include <cstdint>
#include <d3d11.h>

// Read-only render-thread query for the game's raster state before AFW clips
// it. Used ONLY by an isolated original-shader player replay diagnostic. This
// is not a native layer consumer ABI and conveys no valid color/depth/motion.
namespace afw_native_probe {
inline constexpr char RasterExport[] = "OCUAFWQueryGameRasterV1";
// Explicitly exclude this diagnostic resource from legacy same-size FP-depth
// discovery. Private scratch depth is never a game render target.
inline constexpr GUID PrivateDepthGuid{0x48ac84df,0xb869,0x4e17,{0xa5,0x13,0x70,0xa1,0xcd,0x2e,0x76,0x98}};
struct RasterV1 {
    uint32_t byteSize = sizeof(RasterV1), version = 1, sequence = 0, reserved = 0;
    uint64_t mainDepthIdentity = 0;
    ID3D11RasterizerState* rasterizer = nullptr; // owned reference on S_OK; null = D3D default
    uint32_t scissorCount = 0, worldEye = 0;
    D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
};
using QueryRasterV1 = HRESULT(__cdecl*)(ID3D11DeviceContext*, RasterV1*);
inline bool Valid(const RasterV1& value) {
    return value.byteSize == sizeof(value) && value.version == 1 && !value.reserved &&
        value.mainDepthIdentity && !value.rasterizer && value.scissorCount == 0;
}
static_assert(sizeof(RasterV1) == 296);
}
