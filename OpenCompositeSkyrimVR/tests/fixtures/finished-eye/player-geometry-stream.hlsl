cbuffer Target : register(b0) {
    row_major float4x4 TargetVP;
    float4 CurrentShift;
    float4 PreviousShift;
};
struct Input {float4 current : POSITION1;float4 previous : POSITION2;};
// Match the color reconstruction PS signature; unused registers stay present.
struct Output {
    float4 screen : SV_POSITION;
    float2 uv : TEXCOORD0;
    float3 basis0 : TEXCOORD1;
    float3 basis1 : TEXCOORD2;
    float3 basis2 : TEXCOORD3;
    float4 current : POSITION1;
    float4 previous : POSITION2;
};
Output Main(Input v) {
    Output o=(Output)0;
    o.current=float4(v.current.xyz+CurrentShift.xyz,1);
    o.previous=float4(v.previous.xyz+PreviousShift.xyz,1);
    o.screen=mul(TargetVP,o.current);
    return o;
}
