#pragma once
#include <d3d11.h>
#include <array>
#include <cmath>

namespace afw_current_eye {
// Only the current authoritative eye can bypass reprojection. Test the actual
// shader transform (including configured rotation), not a nominal pose match.
inline bool Identity(const float* matrix, const std::array<float,4>& sourceFov,
    const std::array<float,4>& targetFov, bool flip, bool upscale, float debug,
    unsigned width, unsigned height, unsigned depthWidth, unsigned depthHeight) {
    if (flip || upscale || debug != 0 || !width || !height
        || width != depthWidth || height != depthHeight) return false;
    for (unsigned i=0;i<16;++i)
        if (matrix[i] != (i%5==0 ? 1.0f : 0.0f)) return false;
    for (unsigned i=0;i<4;++i)
        if (!std::isfinite(sourceFov[i]) || sourceFov[i]!=targetFov[i]) return false;
    return sourceFov[0]<sourceFov[1] && sourceFov[2]>sourceFov[3];
}

// Separate output ownership is intentional: current UI writes the output after
// world reconstruction while the untouched cache becomes next frame's history.
// These are owned, matching-size RGBA8 / R32 resources and an RG16F motion UAV.
inline void Copy(ID3D11DeviceContext* ctx, ID3D11Texture2D* color,
    ID3D11Texture2D* depth, ID3D11Texture2D* output,
    ID3D11Texture2D* outputDepth, ID3D11UnorderedAccessView* outputMotion,bool copyColor=true) {
    if(copyColor)ctx->CopyResource(output,color);
    ctx->CopyResource(outputDepth,depth);
    const float zero[4]={};
    ctx->ClearUnorderedAccessViewFloat(outputMotion,zero);
}
}
