Texture2D<float4> scene : register(t0);
Texture2D<float4> ui : register(t1);
RWTexture2D<float4> result : register(u0);
cbuffer RasterOrigin : register(b0) { uint sourceX; uint targetX; uint outputWidth; uint outputHeight; };
[numthreads(8,8,1)]
void Main(uint3 p : SV_DispatchThreadID) {
    uint w,h;result.GetDimensions(w,h);if(p.x>=w||p.y>=h)return;
    float4 overlay=ui[p.xy+uint2(sourceX,0)];
    // The game's UI plane stores RGB contribution and remaining transmission.
    result[p.xy]=overlay+scene[p.xy]*overlay.a;
}
// Same arithmetic and UNORM destination, directly in the submitted atlas half.
// The native real-eye half is submitted from the game's original texture.
[numthreads(8,8,1)]
void MainPacked(uint3 p : SV_DispatchThreadID) {
    if(p.x>=outputWidth||p.y>=outputHeight)return;
    float4 overlay=ui[p.xy+uint2(sourceX,0)];
    result[p.xy+uint2(targetX,0)]=overlay+scene[p.xy]*overlay.a;
}
