#ifndef AFW_GI_HISTORY_HLSLI
#define AFW_GI_HISTORY_HLSLI
// Pass-local b7. Existing b1/b12 camera arrays and material registers are not
// repurposed. AFWCompactTemporal.h owns this exact ABI and resource lifetime.
cbuffer AFWGIHistoryV1 : register(b7)
{
    row_major float4x4 AFWHistoryViewProjection;
    row_major float4x4 AFWHistoryInverseView;
    float4 AFWHistoryPositionAdjust;
    float4 AFWHistoryNdcToView;
    uint4 AFWHistoryControl;
    uint4 AFWHistoryFrame;
    float4 AFWHistoryTolerances;
    uint4 AFWHistoryIdentity;
};
bool AFWHistoryReady()
{
    return AFWHistoryControl.x == 0x41465431u && AFWHistoryControl.y == 1u &&
        AFWHistoryControl.z == AFW_COMPACT_EYE && AFWHistoryControl.w == 1u &&
        AFWHistoryFrame.x - AFWHistoryFrame.y == 2u &&
        all(AFWHistoryFrame.zw == uint2(OUT_FRAME_DIM)) &&
        any(AFWHistoryIdentity.xy != 0u) && any(AFWHistoryIdentity.zw != 0u);
}
bool AFWProjectPosition(float3 relativePosition, row_major float4x4 viewProjection, out float2 screenPos)
{
    float4 clip = mul(viewProjection, float4(relativePosition, 1));
    screenPos = -1;
    if (!all(isfinite(clip)) || clip.w <= 1e-6)
        return false;
    screenPos = clip.xy / clip.w * float2(0.5, -0.5) + 0.5;
    return all(isfinite(screenPos));
}
// Same-camera two-frame static-world reprojection. Native motion vectors are
// one-frame velocities; using them directly with sequence-2 images ghosts
// moving characters. Compare them with one-frame camera motion instead and
// reject history where object motion is unresolved. Fresh AO/GI is computed
// by the following GI pass for these pixels; AFW stays enabled.
bool AFWHistoryCoordinates(float3 currentWorldPos, float2 nativeMotion, uint eyeIndex, out float2 historyPos)
{
    historyPos = -1;
    if (!AFWHistoryReady() || !all(isfinite(nativeMotion)))
        return false;
    float2 currentProjected, previousProjected;
    if (!AFWProjectPosition(currentWorldPos - FrameBuffer::CameraPosAdjust[eyeIndex].xyz,
                            FrameBuffer::CameraViewProjUnjittered[eyeIndex], currentProjected) ||
        !AFWProjectPosition(currentWorldPos - FrameBuffer::CameraPreviousPosAdjust[eyeIndex].xyz,
                            FrameBuffer::CameraPreviousViewProjUnjittered[eyeIndex], previousProjected))
        return false;
    const float2 objectMotionPixels = (nativeMotion - (previousProjected - currentProjected)) * FrameDim;
    if (any(abs(objectMotionPixels) > AFWHistoryTolerances.x))
        return false;
    return AFWProjectPosition(currentWorldPos - AFWHistoryPositionAdjust.xyz,
                             AFWHistoryViewProjection, historyPos) && all(historyPos >= 0) && all(historyPos <= 1);
}
float3 AFWHistoryWorldPosition(float2 historyScreenPos, float historyDepth)
{
    float3 viewPosition = float3((AFWHistoryNdcToView.xy * historyScreenPos + AFWHistoryNdcToView.zw) * historyDepth, historyDepth);
    float4 world = mul(AFWHistoryInverseView, float4(viewPosition, 1));
    return world.xyz / world.w + AFWHistoryPositionAdjust.xyz;
}
#endif
