// WriteNativeWorld returns its original validation result in this offline
// variant. Its image/motion/depth calculations are unchanged.
RWTexture2D<uint> repairDemandOut : register(u4);
groupshared uint demandBits;
[numthreads(8,16,1)]
void CSNativeWorldDemand(uint3 tid:SV_DispatchThreadID,uint3 group:SV_GroupID,uint lane:SV_GroupIndex){
    if(lane==0)demandBits=0;
    GroupMemoryBarrierWithGroupSync();
    if(all(tid.xy<uint2(resolution))) {
        bool valid=WriteNativeWorld(tid,(float2(tid.xy)+.5)/resolution);
        if(!valid)InterlockedOr(demandBits,1);
    }
    GroupMemoryBarrierWithGroupSync();
    if(lane==0)repairDemandOut[group.xy]=demandBits;
}
