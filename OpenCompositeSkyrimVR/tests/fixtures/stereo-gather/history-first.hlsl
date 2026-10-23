// Alternative architecture: retain accepted temporal/current inverse gathering,
// remove the subsequent full-image forward-scatter repair. Unresolved pixels
// still reach the original depth-filtered spatial fill and exact native hands.
// Offline only: compare repair differences before deciding whether to deploy.
RWTexture2D<uint> gatherOwnership : register(u4);
[numthreads(8,16,1)]
void CSCurrentFirst(uint3 tid:SV_DispatchThreadID) {
    if(any(tid.xy>=uint2(resolution)))return;
    float2 uv=(float2(tid.xy)+.5)/resolution;
    float4 world;float2 historyUV;
    bool valid=SampleValidatedNativeWorld(tid.xy,world,historyUV);
    uint owner=valid?2:0;
    if(valid && nativeHandsDepth[tid.xy]<1 && NativeHistorySurfaceMoved(historyUV)) {
        float4 currentWorld;
        if(SampleCurrentWorldGap(tid.xy,currentWorld)){world=currentWorld;owner=1;}
    }
    if(!valid){valid=SampleCurrentWorldGap(tid.xy,world);if(valid)owner=1;}
    output[tid.xy]=valid?world:float4(0,0,0,0);
    warpMotionOutput[tid.xy]=historyUV-uv;
    warpedDepthOutput[tid.xy]=nativeHandsDepth[tid.xy];
#ifdef GATHER_AUDIT
    gatherOwnership[tid.xy]=nativeHandsMask[tid.xy]!=0?3:owner;
#endif
}
