#pragma once
// Shared verbatim by the compositor and the GPU regression tests.
inline constexpr char kTemporalMotionHLSL[]=R"HLSL(
Texture2D<float> DepthIn : register(t0);
Texture2D<float2> GameMVIn : register(t1);
RWTexture2D<float2> MVOut : register(u0);
RWTexture2D<float2> ResidualOut : register(u1);
RWTexture2D<float> FallbackMaskOut : register(u2);
RWStructuredBuffer<uint> StatsOut : register(u3);
cbuffer CameraMVCB : register(b0) {
    column_major float4x4 clipToClip;
    float2 renderSize;
    int2 depthOffset;
    float2 jitterDeltaUV; // previous raster jitter - current raster jitter
    float2 unusedJitter;
    int2 gameMVOffset;
    uint useGameMV;
    float pad;
    uint enableStats;
    float3 pad2;
};
[numthreads(8,8,1)]
void CS_TemporalMV(uint3 id : SV_DispatchThreadID) {
    if(any(id.xy>=uint2(renderSize)))return;
    float2 uv=(float2(id.xy)+0.5)/renderSize;
    float z=DepthIn.Load(int3(int2(id.xy)+depthOffset,0));
    float4 oldClip=mul(clipToClip,float4(uv.x*2-1,1-uv.y*2,z,1));
    bool cameraValid=isfinite(z)&&z>=0&&z<=1&&all(isfinite(oldClip))&&oldClip.w>1e-6;
    float2 camera=0;
    if(cameraValid)
        camera=float2(oldClip.x/oldClip.w*.5+.5,.5-oldClip.y/oldClip.w*.5)-uv-jitterDeltaUV;
    float2 motion=camera;
    float2 residual=0;
    float fallback=useGameMV ? 1 : 0;
    if(useGameMV) {
        float2 native=GameMVIn.Load(int3(int2(id.xy)+gameMVOffset,0));
        // Native motion is TOTAL current->previous per-eye UV displacement.
        // Zero is valid (including a tracked moving actor), not "missing".
        // No magnitude/residual threshold can identify material coverage.
        if(all(isfinite(native))) {
            motion=native-jitterDeltaUV;
            residual=motion-camera;
            fallback=0;
        }
    }
    MVOut[id.xy]=motion;
    ResidualOut[id.xy]=residual;
    FallbackMaskOut[id.xy]=fallback;
    if(enableStats) {
        InterlockedAdd(StatsOut[7],1);
        if(cameraValid)InterlockedAdd(StatsOut[1],1);
        if(fallback>0)InterlockedAdd(StatsOut[6],1);
        else if(useGameMV)InterlockedAdd(StatsOut[5],1);
    }
}
)HLSL";
