// Offline feasibility experiment, never compiled into the game.
// Native target world depth is deliberately unavailable to these producers.
Texture2D<float> inputDepth : register(t0);
Texture2D<uint> inputMask : register(t1);
Texture2D<uint> currentDepth : register(t2);
RWTexture2D<uint> projectedDepth : register(u0);
cbuffer Params : register(b0) {
    row_major float4x4 otherToTarget;
    row_major float4x4 historyToTargetClip;
    float4 sourceFov; // left, right, up, down
    float4 targetFov;
    uint2 dimensions;
    float nearZ, farZ;
    float2 sourceFlip;
    float currentInfinity, historyInfinity;
};

void Store(float2 uv, float depth, bool history) {
    if (!all(isfinite(uv)) || any(uv < 0) || any(uv >= 1)
        || !isfinite(depth) || depth < 0 || depth > 1) return;
    uint2 q = uint2(uv * dimensions);
    // History is only a gap filler. It cannot validate itself against current
    // target depth, because producing that depth is the proposed replacement.
    if (history && currentDepth[q] != 0xffffffffu) return;
    InterlockedMin(projectedDepth[q], asuint(depth));
}

[numthreads(8,16,1)]
void ProjectOther(uint3 tid : SV_DispatchThreadID) {
    if (any(tid.xy >= dimensions) || inputMask[tid.xy] != 0) return;
    float d = inputDepth[tid.xy];
    if (!isfinite(d) || d < 0 || d > 1) return;
    float2 uv = (float2(tid.xy) + .5) / dimensions;
    uv = lerp(uv, 1 - uv, sourceFlip);
    float2 tangent = float2(lerp(sourceFov.x,sourceFov.y,uv.x),
                           lerp(sourceFov.z,sourceFov.w,uv.y));
    float linearDepth = nearZ * farZ / (farZ - d * (farZ - nearZ));
    float4 position = d == 1 ? float4(tangent,-1,0) : float4(tangent*linearDepth,-linearDepth,1);
    float3 target = mul(otherToTarget,position).xyz;
    if (!all(isfinite(target)) || -target.z <= .000001) return;
    float2 targetUV = (target.xy / -target.z - targetFov.xz) / (targetFov.yw - targetFov.xz);
    float targetZ = d == 1 ? 1 : (farZ - nearZ * farZ / -target.z) / (farZ - nearZ);
    Store(targetUV,targetZ,false);
}

[numthreads(8,16,1)]
void ProjectHistory(uint3 tid : SV_DispatchThreadID) {
    if (any(tid.xy >= dimensions) || inputMask[tid.xy] != 0) return;
    float d = inputDepth[tid.xy];
    if (!isfinite(d) || d < 0 || d > 1) return;
    float2 uv = (float2(tid.xy) + .5) / dimensions;
    float4 clip = mul(historyToTargetClip,float4(uv.x*2-1,1-uv.y*2,d==1?historyInfinity:d,1));
    if (!all(isfinite(clip)) || clip.w <= .000001) return;
    if (d == 1 && abs(clip.z/clip.w-currentInfinity) > 4*1.1920928955078125e-7*max(1,abs(currentInfinity))) return;
    Store(float2(clip.x/clip.w*.5+.5,.5-clip.y/clip.w*.5),d==1?1:clip.z/clip.w,true);
}
