// Finished-eye reconstruction experiment. No current target-eye resource exists
// in this interface. Color has already passed through the game's post chain.
Texture2D<float> sourceDepth : register(t0);
Texture2D<float4> sourceColor : register(t1);
Texture2D<uint> sourceMask : register(t2);
Texture2D<float2> sourceMotion : register(t3);
Texture2D<float2> sourceCameraMotion : register(t4);
#ifdef AFW_PLAYER_MESH
// Offline V100 adapter supplies source-only fitted positions. The fit is a CPU
// feasibility step, not a runtime implementation or a native partner input.
Texture2D<float4> fittedPlayerClip : register(t12);
#endif
StructuredBuffer<uint> quads : register(t5);
RWStructuredBuffer<uint> quadQueue : register(u0);
RWByteAddressBuffer drawArgs : register(u1);
// Keep the host constant-buffer layout; eliminate phase branches at compile time.
#ifdef AFW_WORLD_PHASE
#define historical nativeHistorical
#endif
cbuffer Parameters : register(b0) {
    row_major float4x4 sourceToTarget;
    float4 sourceFov;
    float4 targetFov;
    uint2 dimensions;
    float nearZ, farZ;
    float2 sourceFlip;
    float sourceInfinity, targetInfinity;
    uint historical, adaptive, border, excludeCurrentPlayer;
    uint2 sourceDimensions;
    uint2 gridPadding;
};
#ifdef AFW_WORLD_PHASE
#undef historical
static const uint historical = AFW_WORLD_PHASE;
#endif
bool ValidDepth(float z) { return isfinite(z) && z >= 0 && z <= 1; }
float LinearDepth(float z) { return nearZ * farZ / (farZ - z * (farZ - nearZ)); }
bool StaticHistory(uint2 p) {
#ifdef AFW_PLAYER_MESH
    float4 fitted=fittedPlayerClip[p];
    return sourceMask[p]!=0 && all(isfinite(fitted)) && fitted.w>0;
#else
    float2 game = sourceMotion[p], camera = sourceCameraMotion[p];
    float2 residual = (game-camera)*sourceDimensions, movement=camera*sourceDimensions;
    return sourceMask[p]==0 && all(isfinite(game)) && all(isfinite(camera)) &&
        dot(residual,residual)<=max(.25,.0025*dot(movement,movement));
#endif
}
#ifdef AFW_CACHE_USABILITY
RWTexture2D<uint> usableOutput : register(u5);
Texture2D<uint> usableSource : register(t17);
#endif
bool Usable(uint2 p) {
#ifdef AFW_GATHER_CACHED_USABILITY
    return usableSource[p]!=0;
#else
    return all(p>=border) && all(p<sourceDimensions-border) && ValidDepth(sourceDepth[p]) &&
        (historical || !excludeCurrentPlayer || sourceMask[p]==0) &&
        (!historical || StaticHistory(p));
#endif
}
groupshared uint broken, count, start, active[64];
// Coarse quads only on locally planar, single-owner surfaces. Edge groups fall
// back to pixel quads; no depth discontinuity is bridged by a large triangle.
[numthreads(8,8,1)]
void BuildMesh(uint3 gid:SV_GroupID,uint3 lane:SV_GroupThreadID,uint index:SV_GroupIndex) {
    uint2 origin=gid.xy*8, extent=min(uint2(8,8),sourceDimensions-1-origin);
    if(index==0){broken=any(origin==0)||any(origin+extent==sourceDimensions-1);count=0;} GroupMemoryBarrierWithGroupSync();
    float z00=sourceDepth[origin], z10=sourceDepth[origin+uint2(extent.x,0)],
          z01=sourceDepth[origin+uint2(0,extent.y)];
    uint owner=sourceMask[origin];
    for(uint k=index;k<(extent.x+1)*(extent.y+1);k+=64) {
        uint2 p=origin+uint2(k%(extent.x+1),k/(extent.x+1));
        float2 f=float2(p-origin)/extent;
        float expected=z00+(z10-z00)*f.x+(z01-z00)*f.y, z=sourceDepth[p];
        if(!Usable(p)||sourceMask[p]!=owner||abs(z-expected)>2.3841858e-7+.001*max(1-z,0)) InterlockedOr(broken,1);
    }
    GroupMemoryBarrierWithGroupSync();
    if(adaptive && broken==0) {
        if(index==0){drawArgs.InterlockedAdd(0,6,start);quadQueue[start/6]=(origin.y*sourceDimensions.x+origin.x)|0x80000000;}
        return;
    }
    uint2 p=origin+lane.xy;
    bool emit=all(lane.xy<extent);
#ifdef AFW_PLAYER_MESH
    // Do not enqueue the entire world grid for a player-only surface.
    emit=emit && Usable(p) && Usable(p+uint2(1,0)) && Usable(p+uint2(0,1)) && Usable(p+uint2(1,1));
#endif
    active[index]=0;
    if(emit) { uint slot;InterlockedAdd(count,1,slot);active[index]=slot+1; }
    GroupMemoryBarrierWithGroupSync();
    if(index==0)drawArgs.InterlockedAdd(0,count*6,start);
    GroupMemoryBarrierWithGroupSync();
    if(active[index])quadQueue[start/6+active[index]-1]=p.y*sourceDimensions.x+p.x;
}
float2 VertexUV(uint2 p) {
    // Extend outside pixel centers to cover the outer half pixel at identity.
    // Production color guard bands normally exclude these samples entirely.
    float2 position=float2(p)+.5;
    position=lerp(position,0,p==0);
    position=lerp(position,float2(sourceDimensions),p==sourceDimensions-1);
    return position/sourceDimensions;
}
float4 Project(float2 uv,float z) {
#ifdef AFW_PLAYER_MESH
    return fittedPlayerClip[min(uint2(uv*sourceDimensions),sourceDimensions-1)];
#else
    if(historical) {
        float4 clip=mul(sourceToTarget,float4(uv.x*2-1,1-uv.y*2,z==1?sourceInfinity:z,1));
        if(z==1)clip.z=clip.w; // clear-depth sky is a direction, not the far plane
        return clip;
    }
    float2 canonical=lerp(uv,1-uv,sourceFlip);
    float2 tangent=lerp(sourceFov.xz,sourceFov.yw,canonical);
    float depth=z==1?1:LinearDepth(z);
    float3 target=mul(sourceToTarget,float4(tangent*depth,-depth,z==1?0:1)).xyz;
    float targetZ=-target.z;
    float2 targetUV=(target.xy/targetZ-targetFov.xz)/(targetFov.yw-targetFov.xz);
    // Perspective interpolation maps source UV using target-W / source-W.
    float w=targetZ/depth;
    float raw=z==1?1:(farZ-nearZ*farZ/targetZ)/(farZ-nearZ);
    return float4((targetUV*float2(2,-2)+float2(-1,1))*w,raw*w,w);
#endif
}
struct Vertex {float4 position:SV_Position;float2 uv:TEXCOORD0;float raw:TEXCOORD1;float valid:SV_ClipDistance;};
Vertex VS(uint vertex:SV_VertexID) {
    uint id=quads[vertex/6];uint2 p=uint2((id&0x7fffffff)%sourceDimensions.x,(id&0x7fffffff)/sourceDimensions.x);
    uint2 size=(id&0x80000000)?min(uint2(8,8),sourceDimensions-1-p):1;
    const uint2 corners[6]={uint2(0,0),uint2(1,0),uint2(0,1),uint2(0,1),uint2(1,0),uint2(1,1)};
    uint first=(vertex%6)/3*3;
    float depths[3];uint masks[3];bool valid=true;
    [unroll]for(uint k=0;k<3;++k){uint2 q=p+corners[first+k]*size;depths[k]=sourceDepth[q];masks[k]=sourceMask[q];valid=valid&&Usable(q);}
    float lo=min(depths[0],min(depths[1],depths[2])),hi=max(depths[0],max(depths[1],depths[2]));
    // Do not stretch foreground over disocclusion. Keep the hole explicit.
    valid=valid&&masks[0]==masks[1]&&masks[0]==masks[2]&&
        ((lo==1&&hi==1)||(hi<1 && hi-lo<=2.3841858e-7+.08*max(1-lo,0)));
    uint2 q=p+corners[vertex%6]*size;float raw=sourceDepth[q];
    Vertex v;v.uv=VertexUV(q);v.raw=raw;v.position=Project(v.uv,raw);
    valid=valid&&all(isfinite(v.position))&&v.position.w>0;
    v.valid=valid?1:-1;if(!valid)v.position=float4(0,0,0,1);return v;
}
float4 PS(Vertex v):SV_Target {
    float2 pixel=v.uv*sourceDimensions-.5,f=frac(pixel);int2 base=int2(floor(pixel));
    float3 rgb=0;float weight=0;
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 p=base+int2(x,y);
        if(any(p<int(border))||any(p>=int2(sourceDimensions)-int(border))||!Usable(p))continue;
        float z=sourceDepth[p];float4 color=sourceColor[p];
        if(!all(isfinite(color))||(v.raw==1?z!=1:abs(z-v.raw)>2.3841858e-7+.01*max(1-v.raw,0)))continue;
        float w=(x?f.x:1-f.x)*(y?f.y:1-f.y);rgb+=color.rgb*w;weight+=w;
    }
    if(weight<.5)discard;
    float2 edge=min(v.uv,1-v.uv)*sourceDimensions;
    float confidence=smoothstep(0,max(1,min(sourceDimensions.x,sourceDimensions.y)*.01),min(edge.x,edge.y)-border-.5);
    return float4(rgb/weight,.01+.99*confidence);
}
Texture2D<float4> currentColor : register(t6);
Texture2D<float> currentDepth : register(t7);
Texture2D<float4> historyColor : register(t8);
Texture2D<float> historyDepth : register(t9);
RWTexture2D<float4> finishedColor : register(u2);
RWTexture2D<float> finishedDepth : register(u3);
#ifdef AFW_EDGE_OUTPUT
RWTexture2D<float> finishedConfidence : register(u4);
#endif
[numthreads(8,8,1)]
void Resolve(uint3 tid:SV_DispatchThreadID) {
    if(any(tid.xy>=dimensions))return;
    float4 now=currentColor[tid.xy],old=historyColor[tid.xy];
    float z=currentDepth[tid.xy],previous=historyDepth[tid.xy];
#ifdef AFW_EDGE_OUTPUT
    float coverage=now.a>0?saturate((now.a-.01)/.99):old.a>0?saturate((old.a-.01)/.99):0;
#endif
    if(now.a>0) {
        // Current animated surfaces always own their visible samples. Blend
        // only a consistent historical surface at the guarded source edge.
        if(old.a>0 && abs(z-previous)<1.1920929e-7+.005*max(1-z,0)) {
            // Both sources have a guard band. Ignoring the historical edge
            // makes its last valid pixel carry full weight, then vanish in
            // one step during locomotion. Normalize the two confidences while
            // preserving current-only ownership everywhere in the interior.
            float currentConfidence=saturate((now.a-.01)/.99);
            float historyConfidence=saturate((old.a-.01)/.99);
#ifdef AFW_HISTORY_PRIMARY
            // Historical native appearance is primary; current other-eye color
            // fills only absent/untrusted history. Fade both guarded borders.
            float currentWeight=(1-historyConfidence)*currentConfidence;
            float total=historyConfidence+currentWeight;
#ifdef AFW_EDGE_OUTPUT
            coverage=total;
#endif
            if(total>.0001)now.rgb=lerp(now.rgb,old.rgb,historyConfidence/total);
#else
            float historyWeight=(1-currentConfidence)*historyConfidence;
            float total=currentConfidence+historyWeight;
#ifdef AFW_EDGE_OUTPUT
            coverage=total;
#endif
            if(total>.0001)now.rgb=lerp(now.rgb,old.rgb,historyWeight/total);
#endif
        }
        finishedColor[tid.xy]=float4(now.rgb,1);finishedDepth[tid.xy]=z;
    } else if(old.a>0) {finishedColor[tid.xy]=float4(old.rgb,128.0/255.0);finishedDepth[tid.xy]=previous;}
    else {finishedColor[tid.xy]=0;finishedDepth[tid.xy]=1;}
#ifdef AFW_EDGE_OUTPUT
    finishedConfidence[tid.xy]=coverage;
#endif
}
