// Native Skyrim fifteen-tap blur/bloom contract. The owning adapter must bind
// the original b2 material bytes with only the texel offsets resized, and the
// original b12 camera bytes. COMPACT changes image layout, never camera data.
// Native branch exists to compare this expression against captured game DXBC.
cbuffer PerGeometry : register(b2)
{
    float4 BrightPass;
    float4 BlurScale;
    float4 Radius;
    float4 Offsets[16];
};
cbuffer PerFrame : register(b12)
{
    float4 NativeFrame[87];
};
Texture2D<float4> Image : register(t0);
SamplerState ImageSampler : register(s0);
#if BRIGHTPASS
Texture2D<float4> AverageLuminance : register(t1);
SamplerState LuminanceSampler : register(s1);
#endif
struct Input { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
float2 SampleUV(float2 uv)
{
    float2 minimum = 0;
    float2 maximum = float2(NativeFrame[86].z, NativeFrame[85].y);
#if !COMPACT
    bool right = uv.x >= .5;
    minimum.x = .5 * NativeFrame[86].z * (right ? 1 : 0);
    maximum.x = .5 * NativeFrame[86].z * (right ? 2 : 1);
#endif
    return clamp(uv * NativeFrame[85].xy, minimum, maximum);
}
float4 main(Input input) : SV_Target0
{
    float4 result = 0;
    [loop] for (int tap = 0; tap < 15; ++tap) {
        float2 uv = input.uv + Offsets[tap].xy;
        [branch] if (BlurScale.x < .5) uv = SampleUV(uv);
        float4 color = Image.Sample(ImageSampler, uv) * float4(BlurScale.www, 1);
#if BRIGHTPASS
        color.rgb = max(color.rgb - BrightPass.x, 0) * BrightPass.y;
#endif
        result += color * Offsets[tap].z;
    }
    result *= float4(BlurScale.zzz, 1);
#if BRIGHTPASS
    result.a = dot(AverageLuminance.Sample(LuminanceSampler, input.uv).rgb * BlurScale.w,
                   float3(.2125, .7154, .0721));
#endif
    return result;
}
