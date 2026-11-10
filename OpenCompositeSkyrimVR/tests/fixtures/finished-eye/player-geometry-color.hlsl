// Exact animated surface positions from the original vertex shader. The PS
// samples finished real-eye images; no original materials or partner pixels.
cbuffer Reconstruction : register(b0) {
    row_major float4x4 CurrentVP;
    row_major float4x4 HistoryVP;
    float4 CurrentOriginShift;
    float4 Limits; // current/history infinity depth, relative tolerance, border
    uint4 Size; // width, height, history enabled, reserved
    float4 DepthRange; // current min/max, previous min/max viewport depth
};
Texture2D<float4> CurrentColor : register(t0);
Texture2D<float> CurrentDepth : register(t1);
Texture2D<uint> CurrentMask : register(t2);
Texture2D<float4> HistoryColor : register(t3);
Texture2D<float> HistoryDepth : register(t4);
Texture2D<uint> HistoryMask : register(t5);
#ifdef AFW_PLAYER_DEPTH_RANGES
cbuffer HistoricalDepthRanges : register(b1) { float4 ranges[48]; };
#endif

float2 DepthGradient(float4 clip, float2 range) {
    float3 ndc = clip.xyz / clip.w;
    float2 pixel = (ndc.xy * float2(.5,-.5) + .5) * Size.xy - .5;
    float depth = range.x + ndc.z * (range.y-range.x);
    float2 x = ddx(pixel), y = ddy(pixel);
    float zx = ddx(depth), zy = ddy(depth);
    float determinant = x.x*y.y-x.y*y.x;
    float2 gradient = float2(zx*y.y-zy*x.y, x.x*zy-y.x*zx)/determinant;
    return abs(determinant)>1e-8 && all(isfinite(gradient)) ? gradient : 0;
}

bool SampleSurface(float4 clip, float2 gradient, bool history, out float3 color, out uint reason) {
    color = 0;
    reason = 1;
    if (clip.w <= 0 || !all(isfinite(clip))) return false;
    float3 ndc = clip.xyz / clip.w;
    float2 uv = ndc.xy * float2(.5, -.5) + .5;
    float2 pixel = uv * Size.xy - .5;
    reason = 2;
    if (ndc.z < 0 || ndc.z >= 1 || any(pixel < Limits.w) || any(pixel >= Size.xy - 1 - Limits.w)) return false;
    int2 base = (int2)floor(pixel);
    float2 f = frac(pixel);
    float infinity = history ? Limits.y : Limits.x;
    float tolerance = 2.4e-7 + Limits.z * max(infinity - ndc.z, 0);
    float2 range = history ? DepthRange.zw : DepthRange.xy;
    float raw = range.x + ndc.z * (range.y-range.x);
    float sum = 0, maskSupport = 0;
    [unroll] for (int y=0; y<2; ++y) [unroll] for (int x=0; x<2; ++x) {
        int2 p = base + int2(x,y);
        float depth = history ? HistoryDepth.Load(int3(p,0)) : CurrentDepth.Load(int3(p,0));
        uint mask = history ? HistoryMask.Load(int3(p,0)) : CurrentMask.Load(int3(p,0));
#ifdef AFW_PLAYER_DEPTH_RANGES
        if(history){
            if(mask==0||mask>48)continue;
            range=ranges[mask-1].xy;
            if(!all(isfinite(range))||range.x<0||range.y>1||range.y<=range.x)continue;
        }
        raw=range.x+ndc.z*(range.y-range.x);
        tolerance=2.4e-7+Limits.z*max(infinity-ndc.z,0)*(range.y-range.x);
        float2 rawGradient=gradient*(range.y-range.x);
#else
        float2 rawGradient=gradient;
#endif
        // Compare the sampled pixel to the same triangle's depth at that pixel,
        // not to the depth at the center of the target pixel. Steep finger and
        // blade surfaces otherwise lose valid neighboring color samples.
        float expected = raw + dot(rawGradient, float2(p)-pixel);
        float weight = (x ? f.x : 1-f.x) * (y ? f.y : 1-f.y);
        if (mask != 0) maskSupport += weight;
        if (mask == 0 || abs(depth - expected) > tolerance) continue;
        float3 rgb = history ? HistoryColor.Load(int3(p,0)).rgb : CurrentColor.Load(int3(p,0)).rgb;
        color += rgb * weight;
        sum += weight;
    }
    reason = maskSupport < .05 ? 3 : 4;
    if (sum < .05) return false;
    color /= sum;
    reason = 0;
    return true;
}

// Preserve the original VS register ordering, including unused leading values.
struct VertexOutput {
    float4 screen : SV_POSITION;
    float2 uv : TEXCOORD0;
    float3 basis0 : TEXCOORD1;
    float3 basis1 : TEXCOORD2;
    float3 basis2 : TEXCOORD3;
    float4 currentPosition : POSITION1;
    float4 previousPosition : POSITION2;
};
float4 Main(VertexOutput input) : SV_Target {
    float4 current = mul(CurrentVP, float4(input.currentPosition.xyz + CurrentOriginShift.xyz, 1));
    float4 previous = mul(HistoryVP, float4(input.previousPosition.xyz, 1));
    // Derivatives must be evaluated before divergent visibility/history tests.
#ifdef AFW_PLAYER_DEPTH_RANGES
    float2 currentGradient = DepthGradient(current, float2(0,1));
    float2 previousGradient = DepthGradient(previous, float2(0,1));
#else
    float2 currentGradient = DepthGradient(current, DepthRange.xy);
    float2 previousGradient = DepthGradient(previous, DepthRange.zw);
#endif
    float3 rgb; uint reason;
#ifdef AFW_PLAYER_DIAGNOSTICS
    uint oldReason;
    bool now = SampleSurface(current, currentGradient, false, rgb, reason);
    bool old = SampleSurface(previous, previousGradient, true, rgb, oldReason);
    return float4(reason, oldReason, now ? 1 : old ? 2 : 3, 255) / 255.0;
#else
    if (SampleSurface(current, currentGradient, false, rgb, reason))
        return float4(rgb, 1);
    if (Size.z && SampleSurface(previous, previousGradient, true, rgb, reason))
        return float4(rgb, 128.0/255);
    // Do not discard: keep nearest geometry's unknown pixels and depth.
    return 0;
#endif
}
