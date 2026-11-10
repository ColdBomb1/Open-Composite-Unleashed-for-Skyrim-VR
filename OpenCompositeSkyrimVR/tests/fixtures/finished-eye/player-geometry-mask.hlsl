// Classify only retained player surfaces visible in the finished real eye.
// The original depth plane stays read-only; no native partner data is used.
cbuffer Limits : register(b0) { uint2 dimensions; float minimumDepth; float maximumDepth;
#ifdef AFW_PLAYER_DEPTH_RANGES
    uint rangeIndex; uint3 rangePadding;
#endif
};
Texture2D<float> sourceDepth : register(t0);
uint Main(float4 position : SV_POSITION) : SV_Target {
    uint2 p = uint2(position.xy);
    if (any(p >= dimensions)) discard;
    float depth = sourceDepth.Load(int3(p, 0));
    float ndc = (position.z - minimumDepth) / (maximumDepth - minimumDepth);
    float tolerance = 2.4e-7 + .002 * max(1 - ndc, 0);
#ifdef AFW_PLAYER_DEPTH_RANGES
    tolerance = 2.4e-7 + .002 * max(1 - ndc, 0) * (maximumDepth-minimumDepth);
#endif
    if (!isfinite(depth) || abs(depth - position.z) > tolerance) discard;
#ifdef AFW_PLAYER_DEPTH_RANGES
    return rangeIndex;
#else
    return 1;
#endif
}
