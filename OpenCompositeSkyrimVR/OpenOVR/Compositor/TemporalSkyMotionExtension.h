#pragma once
// Opt-in ordinary-DLSS experiment. Keep the original 5x5 shader untouched for
// AFW/FSR and the control profile. Only unsupported far-plane pixels can change.
inline constexpr char kTemporalSkyMotionExtensionHLSL[] = R"HLSL(
Texture2D<float2> MVIn : register(t0);
Texture2D<float> DepthIn : register(t1);
RWTexture2D<float2> MVOut : register(u0);
cbuffer DilateCB : register(b0) { int2 depthOffset; uint2 resolution; };
[numthreads(8,8,1)]
void CS_MVDilateSky(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= resolution.x || id.y >= resolution.y) return;
    float bestDepth = 1.0;
    int2 bestCoord = int2(id.xy);
    // Exact original scan/tie order for all already-supported pixels.
    [unroll] for (int dy=-2; dy<=2; ++dy) {
        [unroll] for (int dx=-2; dx<=2; ++dx) {
            int2 c=clamp(int2(id.xy)+int2(dx,dy),int2(0,0),int2(resolution)-1);
            float d=DepthIn.Load(int3(c+depthOffset,0));
            if(d<bestDepth) { bestDepth=d;bestCoord=c; }
        }
    }
    [branch] if(bestDepth==1.0 && DepthIn.Load(int3(int2(id.xy)+depthOffset,0))==1.0) {
        // Extend only where 5x5 found no foreground. Do not override an existing
        // foreground winner with a closer but more distant-in-screen-space one.
        [unroll] for(int dy=-4;dy<=4;++dy) {
            [unroll] for(int dx=-4;dx<=4;++dx) {
                if(abs(dx)<=2 && abs(dy)<=2) continue;
                int2 c=clamp(int2(id.xy)+int2(dx,dy),int2(0,0),int2(resolution)-1);
                float d=DepthIn.Load(int3(c+depthOffset,0));
                if(d>=0 && d<bestDepth && all(isfinite(MVIn.Load(int3(c,0))))) {
                    bestDepth=d;bestCoord=c;
                }
            }
        }
    }
    MVOut[id.xy]=MVIn.Load(int3(bestCoord,0));
}
)HLSL";
