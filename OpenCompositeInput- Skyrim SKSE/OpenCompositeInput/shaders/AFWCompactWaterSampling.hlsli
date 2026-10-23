// Water keeps its native packed-pixel arithmetic until the final texture
// access. VPOSOffset and SSRParams remain the original engine constants.
// The raster phase has already been removed from SV_Position by Water.hlsl.
#if AFW_COMPACT_DOMAIN
float2 AFWWaterPosition(float2 localPixel)
{
    localPixel.x += AFW_COMPACT_EYE * round(0.5 / VPOSOffset.x);
    return localPixel;
}
float2 AFWWaterDepthPixel(float2 packedPixel)
{
    // Preserve native truncation, including a sample just below the eye edge.
    int2 pixel = int2(packedPixel);
    pixel.x -= AFW_COMPACT_EYE * int(round(0.5 / VPOSOffset.x));
    return pixel;
}
float2 AFWWaterPack(float2 uv, uint eye)
{
    uv.x = (saturate(uv.x) + eye) * 0.5;
    return uv;
}
float2 AFWWaterUnpack(float2 uv, uint eye, uint invertY)
{
    uv.x = uv.x * 2 - eye;
    if (invertY) uv.y = 1 - uv.y;
    return uv;
}
float2 AFWWaterDR(float2 packedUV)
{
    // Preserve native eye selection and DR clamp before changing domains.
    float eye = packedUV.x >= 0.5 ? 1.0 : 0.0;
    return clamp(FrameBuffer::DynamicResolutionParams1.xy * packedUV,
        float2(0.5 * FrameBuffer::DynamicResolutionParams2.z * eye, 0),
        float2(0.5 * FrameBuffer::DynamicResolutionParams2.z * (eye + 1),
               FrameBuffer::DynamicResolutionParams1.y));
}
float2 AFWWaterColorUV(float2 packedUV)
{
    packedUV.x = packedUV.x * 2 - AFW_COMPACT_EYE;
    return packedUV;
}
float2 AFWWaterSSRUV(float2 packedUV)
{
    // Native SSR is half resolution. An odd width has one shared center
    // column in the two compact inputs, so simply doubling UV is incorrect.
    float nativeWidth = round(0.5 / VPOSOffset.x);
    packedUV.x = (packedUV.x * nativeWidth - AFW_COMPACT_EYE * floor(nativeWidth * 0.5))
        / ceil(nativeWidth * 0.5);
    return packedUV;
}
#else
#define AFWWaterPosition(p) (p)
#define AFWWaterDepthPixel(p) (p)
#define AFWWaterPack(uv, eye) Stereo::ConvertToStereoUV(uv, eye)
#define AFWWaterUnpack(uv, eye, invertY) Stereo::ConvertFromStereoUV(uv, eye, invertY)
#define AFWWaterDR(uv) FrameBuffer::GetDynamicResolutionAdjustedScreenPosition(uv)
#define AFWWaterColorUV(uv) (uv)
#define AFWWaterSSRUV(uv) (uv)
#endif
