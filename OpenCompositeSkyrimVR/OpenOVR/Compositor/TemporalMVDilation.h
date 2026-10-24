#pragma once
// Former 5x5 standard-depth selection, shared with the GPU regression test.
inline constexpr char kTemporalMVDilationHLSL[] = R"HLSL(
Texture2D<float2>      MVIn     : register(t0);
Texture2D<float>       DepthIn  : register(t1);
RWTexture2D<float2>    MVOut    : register(u0);

cbuffer DilateCB : register(b0) {
    int2   depthOffset;
    uint2  resolution;
};

[numthreads(8, 8, 1)]
void CS_MVDilate(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= resolution.x || id.y >= resolution.y) return;

    // Find the closest (nearest-to-camera) depth in a 5x5 neighborhood.
    // Preserve the former shader exactly for the opt-in DLSS comparison.
    float bestDepth = 1.0;
    int2 bestCoord = int2(id.xy);

    [unroll] for (int dy = -2; dy <= 2; dy++) {
        [unroll] for (int dx = -2; dx <= 2; dx++) {
            int2 coord = clamp(int2(id.xy) + int2(dx, dy), int2(0,0), int2(resolution) - 1);
            float d = DepthIn.Load(int3(coord + depthOffset, 0));
            if (d < bestDepth) {
                bestDepth = d;
                bestCoord = coord;
            }
        }
    }

    // Use the MV from the closest-depth neighbor
    MVOut[id.xy] = MVIn.Load(int3(bestCoord, 0));
}
)HLSL";

