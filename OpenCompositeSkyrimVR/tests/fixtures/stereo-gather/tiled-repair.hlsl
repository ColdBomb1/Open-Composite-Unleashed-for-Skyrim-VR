// Offline demand-driven exact repair. CSDepth is renamed to OriginalDepth in
// the fixture; its projection, ownership and atomic winner rules are unchanged.
Texture2D<uint> repairDemand : register(t10);
RWTexture2D<uint> repairDemandOut : register(u3);
groupshared uint needsRepair;
#ifndef DEMAND_WIDTH
#define DEMAND_WIDTH 16
#endif

[numthreads(16,16,1)]
void CSRepairDemand(uint3 tid:SV_DispatchThreadID,uint3 gid:SV_GroupID,uint lane:SV_GroupIndex){
    if(lane==0)needsRepair=0;
    GroupMemoryBarrierWithGroupSync();
    if(all(tid.xy<uint2(resolution)) && !(output[tid.xy].a>.5))InterlockedOr(needsRepair,1);
    GroupMemoryBarrierWithGroupSync();
    if(lane==0)repairDemandOut[gid.xy]=needsRepair;
}

bool SourceGroupNeedsRepair(uint2 group){
    float2 first=float2(group*uint2(8,16))+.5;
    float2 last=min(first+float2(7,15),resolution-.5);
    float2 lower=resolution,upper=-1;
    float minimumZ=max(LinearizeDepth(.87)*depthScale,.001);
    float maximumZ=max(LinearizeDepth(1)*depthScale,.001);
    // A perspective projection of this positive-Z truncated source frustum
    // attains its screen-coordinate extrema at the eight corners. If it crosses
    // the target near plane, keep the original work instead of making a bound.
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        float2 textureUV=float2(x?last.x:first.x,y?last.y:first.y)/resolution;
        float2 uv=lerp(textureUV,1-textureUV,sourceFlip);
        [unroll]for(int farEnd=0;farEnd<2;++farEnd){
            float z=farEnd?maximumZ:minimumZ;
            float3 p=mul(poseDeltaMatrix,float4(
                lerp(sourceFovTanLeft,sourceFovTanRight,uv.x)*z,
                lerp(sourceFovTanUp,sourceFovTanDown,uv.y)*z,-z,1)).xyz;
            if(!all(isfinite(p))||p.z>=-.001)return true;
            float2 targetUV=float2(
                (p.x/-p.z-targetFovTanLeft)/(targetFovTanRight-targetFovTanLeft),
                (p.y/-p.z-targetFovTanUp)/(targetFovTanDown-targetFovTanUp));
            if(!all(isfinite(targetUV)))return true;
            lower=min(lower,targetUV*resolution);upper=max(upper,targetUV*resolution);
        }
    }
    // One target-pixel numerical guard plus the containing demand tile.
    lower=max(floor(lower)-1,0);upper=min(floor(upper)+1,resolution-1);
    if(any(lower>upper))return false;
    uint2 begin=uint2(lower)/uint2(DEMAND_WIDTH,16),end=uint2(upper)/uint2(DEMAND_WIDTH,16);
    [loop]for(uint y=begin.y;y<=end.y;++y)[loop]for(uint x=begin.x;x<=end.x;++x)
        if(repairDemand[uint2(x,y)]!=0)return true;
    return false;
}

[numthreads(8,16,1)]
void CSTiledDepth(uint3 tid:SV_DispatchThreadID,uint3 group:SV_GroupID,uint lane:SV_GroupIndex){
    if(lane==0)needsRepair=SourceGroupNeedsRepair(group.xy)?1:0;
    GroupMemoryBarrierWithGroupSync();
    if(needsRepair!=0)OriginalDepth(tid);
}
