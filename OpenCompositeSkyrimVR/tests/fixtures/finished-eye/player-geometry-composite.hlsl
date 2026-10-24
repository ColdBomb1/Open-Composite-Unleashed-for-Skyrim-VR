// Both inputs are reconstructed. No native target color/depth/mask is bound.
cbuffer Crop : register(b0) { uint2 offset; uint2 dimensions;
#ifdef AFW_COMPOSE_UI
    uint sourceWidth; uint eye; uint uiEnabled; uint playerEnabled;
#endif
#ifdef AFW_COMPOSE_PACKED
    uint uiSourceX; uint outputX; uint2 packedPadding;
#endif
};
Texture2D<float4> worldColor : register(t0);
Texture2D<float> worldDepth : register(t1);
Texture2D<float4> playerColor : register(t2);
Texture2D<float> playerDepth : register(t3);
#ifdef AFW_COMPOSE_UI
Texture2D<float4> currentUI : register(t4);
#endif
RWTexture2D<float4> resultColor : register(u0);
#ifndef AFW_COMPOSE_PACKED
RWTexture2D<float> resultDepth : register(u1);
#endif
#ifdef AFW_WORLD_BACKGROUND
#include "world-background-sample.hlsl"
#endif
#ifdef AFW_EDGE_CONFIDENCE
#include "world-edge-confidence.hlsl"
#endif
#ifdef AFW_REPAIR_GAPS
#include "geometry-gap-repair.hlsl"
#endif
[numthreads(8,8,1)]
void Main(uint3 tid : SV_DispatchThreadID) {
    if (any(tid.xy >= dimensions)) return;
    uint2 p = tid.xy, q = p + offset;
    float4 world = worldColor[p];
    float wd = worldDepth[p], pd = playerDepth[q];
    bool player = pd < 1 && (world.a == 0 || pd <= wd + 1e-5);
#ifdef AFW_COMPOSE_UI
    player = player && playerEnabled;
#endif
#ifdef AFW_WORLD_BACKGROUND
    // Do not perform background lookups for pixels covered by the player.
    if(!player) {
#ifdef AFW_EDGE_CONFIDENCE
        float confidence=EdgeConfidence(p);
        [branch] if(confidence<1) {
            float4 estimate=EstimateBackground(p);
            if(world.a==0)world=estimate;
            else if(estimate.a>0)world.rgb=lerp(estimate.rgb,world.rgb,confidence);
        }
#else
        if(world.a==0)world=EstimateBackground(p);
#endif
    }
#endif
    // Unknown color on a visible hand remains unknown, never background-through-hand.
    float4 color = player ? playerColor[q] : world;
    float depth = player ? pd : wd;
#ifdef AFW_REPAIR_GAPS
    if(color.a==0) {
        if(player)RepairPlayer(int2(q),pd,color);
    }
#endif
#if defined(AFW_COMPOSE_UI) && !defined(AFW_COMPOSE_PACKED)
    if (uiEnabled) {
        // This is the game's proven ONE / SRC_ALPHA UI composition rule.
        // The UI uses the current target physical eye, with the same integer
        // display crop as the world, regardless of which eye supplied color.
        float4 ui = currentUI.Load(int3(q + uint2(eye * sourceWidth, 0), 0));
        color = ui + color * ui.a;
    }
#endif
#ifdef AFW_COMPOSE_PACKED
    // Preserve the old RGBA8 intermediate's clamp/round before adding UI.
    // UI remains a sealed target-eye layer, outside world history.
    float4 quantized = round(saturate(color) * 255.0) / 255.0;
    float4 overlay = currentUI.Load(int3(p + uint2(uiSourceX, 0), 0));
    resultColor[p + uint2(outputX, 0)] = overlay + quantized * overlay.a;
#else
    resultColor[p] = color;
    resultDepth[p] = depth;
#endif
}
