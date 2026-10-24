#pragma once
// Existing legacy camera shader, unchanged; shared for the diagnostic GPU test.
inline constexpr char kLegacyCameraMotionHLSL[] = R"HLSL(
Texture2D<float>       DepthIn   : register(t0);
RWTexture2D<float2>    MVOut     : register(u0);
RWTexture2D<float2>    ResidualOut : register(u1);
RWTexture2D<float>     FallbackMaskOut : register(u2);
RWStructuredBuffer<uint> StatsOut : register(u3);
Texture2D<float2>      GameMVIn  : register(t1);

cbuffer CameraMVCB : register(b0) {
    column_major float4x4 clipToClip;        // prevVP * inv(curVP) WITH loco
    float2 renderSize;
    int2   depthOffset;
    float2 jitterDeltaUV;
    float2 currJitterUV;
    int2   gameMVOffset;
    uint   useGameMV;
    float  _pad;
    uint   enableStats;
    float3 _pad2;
};

[numthreads(8, 8, 1)]
void CS_CameraMV(uint3 id : SV_DispatchThreadID)
{
    uint w, h;
    MVOut.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    if (enableStats != 0) InterlockedAdd(StatsOut[7], 1);

    float depth = DepthIn.Load(int3(int2(id.xy) + depthOffset, 0));

    if (depth < 0.0001) {
        MVOut[id.xy] = float2(0, 0);
        ResidualOut[id.xy] = float2(0, 0);
        FallbackMaskOut[id.xy] = 0.0;
        if (enableStats != 0) InterlockedAdd(StatsOut[0], 1);
        return;
    }
    if (enableStats != 0) InterlockedAdd(StatsOut[1], 1);

    float2 uv = (float2(id.xy) + 0.5) / renderSize;
    float2 uvUnjittered = uv - currJitterUV;
    float2 ndc = float2(uvUnjittered.x * 2.0 - 1.0, 1.0 - uvUnjittered.y * 2.0);
    float4 clipPos = float4(ndc, depth, 1.0);

    // Full camera MV (rotation + head tracking + locomotion) — always correct for static world
    float4 prevClipFull = mul(clipToClip, clipPos);
    float2 prevUVFull = float2(prevClipFull.x / prevClipFull.w * 0.5 + 0.5,
                               0.5 - prevClipFull.y / prevClipFull.w * 0.5);
    float2 fullCameraMV = prevUVFull - uvUnjittered;

    float2 mv = fullCameraMV;
    float2 residualMV = float2(0, 0);
    float fallbackMask = 0.0;
    float cameraMag2 = dot(fullCameraMV, fullCameraMV);
    if (enableStats != 0 && cameraMag2 > 1.0e-10) InterlockedAdd(StatsOut[2], 1);

    if (useGameMV) {
        // Camera-first composition: reconstructed camera MVs are the authoritative
        // static-world motion for head tracking, stick turns, and locomotion. Use
        // Skyrim's bridge MV only when it contains a meaningful residual beyond
        // that camera motion (NPCs, first-person objects, close animated foliage).
        // This avoids replacing accurate depth-derived head motion with a noisy or
        // non-local bridge vector on mid-distance alpha foliage.
        float2 gameMV = GameMVIn.Load(int3(int2(id.xy) + gameMVOffset, 0));
        float gameMag2 = dot(gameMV, gameMV);
        float2 gameResidual = gameMV - fullCameraMV;
        float residualMag2 = dot(gameResidual, gameResidual);
        float residualThreshold = max(1.0e-10, cameraMag2 * 0.0025);
        bool bridgeHasMV = (gameMag2 > 1.0e-10);
        bool gameMVUsable = bridgeHasMV && (residualMag2 > residualThreshold);
        if (enableStats != 0 && gameMag2 <= 1.0e-10) InterlockedAdd(StatsOut[3], 1);
        if (gameMVUsable) {
            mv = gameMV;
            residualMV = gameResidual;
            if (enableStats != 0) InterlockedAdd(StatsOut[5], 1);
        } else if (cameraMag2 > 1.0e-10) {
            fallbackMask = 1.0;
            if (enableStats != 0) {
                if (bridgeHasMV) InterlockedAdd(StatsOut[4], 1);
                InterlockedAdd(StatsOut[6], 1);
            }
        }
    }

    mv.x += jitterDeltaUV.x;
    mv.y -= jitterDeltaUV.y;

    MVOut[id.xy] = mv;
    ResidualOut[id.xy] = residualMV;
    FallbackMaskOut[id.xy] = fallbackMask;
}
)HLSL";
