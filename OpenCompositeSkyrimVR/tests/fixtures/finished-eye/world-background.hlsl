// Background estimates for missing world pixels only. The source contains no
// player surfaces. Coarser levels aggregate observed samples, never filled output.
cbuffer Size : register(b0) {uint2 inputSize;uint2 outputSize;};
Texture2D<float4> inputColor : register(t0);
Texture2D<float> inputDepth : register(t1);
RWTexture2D<float4> outputColor : register(u0);
RWTexture2D<float> outputDepth : register(u1);
#ifdef AFW_EDGE_CONFIDENCE
#include "world-edge-confidence.hlsl"
#endif
#ifndef AFW_COHERENT_REDUCTION
[numthreads(8,8,1)]
void Main(uint3 tid : SV_DispatchThreadID) {
    if(any(tid.xy>=outputSize))return;
    uint2 first=tid.xy*4;
    float farthest=-1,coverage=0,count=0;
    [unroll]
    for(uint y=0;y<4;++y)[unroll]for(uint x=0;x<4;++x){
        uint2 p=first+uint2(x,y);if(any(p>=inputSize))continue;
        ++count;float4 c=inputColor[p];float z=inputDepth[p];
#ifdef AFW_EDGE_CONFIDENCE
        // Only the first level reads original observations. Do not propagate
        // a source-border glow into the estimate used to replace that border.
        c.a*=EdgeConfidence(p)>=.999;
#endif
        if(c.a<=0 || !all(isfinite(c)) || !isfinite(z) || z<0 || z>1)continue;
        coverage+=c.a;farthest=max(farthest,z);
    }
    float3 rgb=0;float weight=0;
    float tolerance=2.3841858e-7+.02*max(1-farthest,0);
    [unroll]
    for(uint y=0;y<4;++y)[unroll]for(uint x=0;x<4;++x){
        uint2 p=first+uint2(x,y);if(any(p>=inputSize))continue;
        float4 c=inputColor[p];float z=inputDepth[p];
#ifdef AFW_EDGE_CONFIDENCE
        c.a*=EdgeConfidence(p)>=.999;
#endif
        if(c.a<=0 || !all(isfinite(c)) || !isfinite(z) || z<0 || z>1 || z<farthest-tolerance)continue;
        rgb+=c.rgb*c.a;weight+=c.a;
    }
    // A coarse texel represents a usable donor when any observed sample is
    // present. Repeatedly multiplying fractional coverage would leak a distant
    // sky average into a local ground/water hole instead of using that donor.
    outputColor[tid.xy]=weight>0?float4(rgb/weight,1):0;
    outputDepth[tid.xy]=weight>0?farthest:1;
}
#else
// Four adjacent lanes load each 4x4 donor footprint once. Keep the original
// row-major accumulation order; this changes memory access, not donor choice.
groupshared float4 donorColor[1024];
groupshared float donorDepth[1024];
[numthreads(32,8,1)]
void Main(uint3 group:SV_GroupID,uint3 lane:SV_GroupThreadID) {
    uint2 tile=uint2(lane.x/4,lane.y),target=group.xy*8+tile;
    uint base=(tile.y*8+tile.x)*16;
    [unroll]for(uint y=0;y<4;++y){
        uint i=y*4+lane.x%4;uint2 p=target*4+uint2(lane.x%4,y);
        float4 c=0;float z=-1;
        if(all(p<inputSize)){
            c=inputColor[p];z=inputDepth[p];
#ifdef AFW_EDGE_CONFIDENCE
            c.a*=EdgeConfidence(p)>=.999;
#endif
            if(c.a<=0||!all(isfinite(c))||!isfinite(z)||z<0||z>1){c=0;z=-1;}
        }
        donorColor[base+i]=c;donorDepth[base+i]=z;
    }
    GroupMemoryBarrierWithGroupSync();
    if(lane.x%4||any(target>=outputSize))return;
    float farthest=-1;
    [unroll]for(uint i=0;i<16;++i)farthest=max(farthest,donorDepth[base+i]);
    float tolerance=2.3841858e-7+.02*max(1-farthest,0);
    float3 rgb=0;float weight=0;
    [unroll]for(uint i=0;i<16;++i){
        float4 c=donorColor[base+i];float z=donorDepth[base+i];
        if(c.a<=0||z<farthest-tolerance)continue;
        rgb+=c.rgb*c.a;weight+=c.a;
    }
    outputColor[target]=weight>0?float4(rgb/weight,1):0;
    outputDepth[target]=weight>0?farthest:1;
}
#endif
