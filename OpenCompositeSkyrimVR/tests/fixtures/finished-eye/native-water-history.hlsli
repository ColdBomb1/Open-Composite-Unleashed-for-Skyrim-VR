// The caller is the source-matched native ISWaterBlend pixel shader.
// Only history ownership/addressing changes; native color, coverage, depth
// weighting and logarithmic encoding remain in that shader.
Texture2D<float> AFWWaterSurfaceDepth : register(t15);
cbuffer AFWWaterHistory : register(b10) {
    row_major float4x4 AFWCurrentToHistory;
    row_major float4x4 AFWCurrentToNativePrevious;
    float4 AFWHistoryInfo; // physical eye width, height, eye, valid age (0 or 2)
};
float4 AFWReadWaterHistory(float2 atlasUV, float2 gameMotion)
{
    if (AFWHistoryInfo.w != 2) return 0;
    float2 uv = float2(atlasUV.x * 2 - AFWHistoryInfo.z, atlasUV.y);
    float z = AFWWaterSurfaceDepth.Load(int3(atlasUV * float2(AFWHistoryInfo.x * 2, AFWHistoryInfo.y), 0));
    float4 clip = float4(uv * float2(2,-2) + float2(-1,1), z, 1);
    float4 old = mul(AFWCurrentToHistory, clip);
    float4 prev = mul(AFWCurrentToNativePrevious, clip);
    if (!all(isfinite(old)) || !all(isfinite(prev)) || old.w <= 0 || prev.w <= 0 || z <= 0 || z >= 1) return 0;
    float2 oldUV = old.xy / old.w * float2(.5,-.5) + .5;
    float2 previousUV = prev.xy / prev.w * float2(.5,-.5) + .5;
    // Camera-only reprojection is valid for static water surfaces. Moving
    // geometry or an incompatible depth/motion source must not reuse history.
    float2 residual = (previousUV - uv - gameMotion) * AFWHistoryInfo.xy;
    float2 cameraMotion = (previousUV - uv) * AFWHistoryInfo.xy;
    if (dot(residual,residual) > max(1.0, .0025 * dot(cameraMotion,cameraMotion))) return 0;
    float2 margin = .5 / AFWHistoryInfo.xy;
    if (any(oldUV < margin) || any(oldUV > 1-margin)) return 0;
    return waterHistoryTex.SampleLevel(waterHistorySampler, float2((oldUV.x + AFWHistoryInfo.z)*.5, oldUV.y), 0);
}
