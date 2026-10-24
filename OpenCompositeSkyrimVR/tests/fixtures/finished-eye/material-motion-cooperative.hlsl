// Residual appearance motion for covered water. Geometric camera reprojection
// comes first. This field changes historical COLOR lookup only, never depth,
// coverage, player masks, geometry motion, or the native real eye.
Texture2D<float> oldDepth : register(t0);
Texture2D<float4> oldColor : register(t1);
Texture2D<uint> oldPlayer : register(t2);
Texture2D<float4> oldWater : register(t3);
Texture2D<float> nowDepth : register(t4);
Texture2D<float4> nowColor : register(t5);
Texture2D<uint> nowPlayer : register(t6);
Texture2D<float4> nowWater : register(t7);
RWTexture2D<float4> field : register(u0);
SamplerState linearClamp : register(s0);
cbuffer Motion : register(b0) {
    row_major float4x4 oldToNow;
    uint2 dimensions;
    uint2 fieldDimensions;
};
static const uint STRIDE=16;
static const uint TAPS=25;
static const float MAX_FLOW=8;
#ifndef AFW_MATERIAL_TAP_SPACING
#define AFW_MATERIAL_TAP_SPACING 3
#endif
bool Valid(float d) {return isfinite(d)&&d>=0&&d<1;}
groupshared float3 current[TAPS];
float Error(float2 center,float2 offset,float3 currentSum,float currentSquare) {
#ifdef AFW_MATERIAL_CORRELATION
    float3 oldSum=0;float oldSquare=0,crossTerm=0;uint i=0;
    [unroll]for(int y=-2;y<=2;++y)[unroll]for(int x=-2;x<=2;++x){
        float2 uv=(center+float2(x,y)*AFW_MATERIAL_TAP_SPACING+offset+.5)/dimensions;
        // Center before summation as well: distant water may have only a few
        // UNORM codes of contrast on a much brighter base reflection.
        float3 reference=current[TAPS/2];
        float3 a=oldColor.SampleLevel(linearClamp,uv,0).rgb-reference,b=current[i++]-reference;
        oldSum+=a;oldSquare+=dot(a,a);crossTerm+=dot(a,b);
    }
    float va=max(0,(oldSquare-dot(oldSum,oldSum)/TAPS)/TAPS);
    float vb=max(0,(currentSquare-dot(currentSum,currentSum)/TAPS)/TAPS);
    float ab=(crossTerm-dot(oldSum,currentSum)/TAPS)/TAPS;
    // Fractional resampling changes ripple contrast. Fit a bounded gain after
    // removing DC, so the search follows phase rather than attenuation.
    float gain=clamp(ab/max(va,1e-10),.5,2);
    return max(0,vb+gain*gain*va-2*gain*ab);
#else
    float3 sum=0;float sum2=0;uint i=0;
    [unroll]for(int y=-2;y<=2;++y)[unroll]for(int x=-2;x<=2;++x){
        float2 uv=(center+float2(x,y)*AFW_MATERIAL_TAP_SPACING+offset+.5)/dimensions;
        float3 delta=oldColor.SampleLevel(linearClamp,uv,0).rgb-current[i++];
        sum+=delta;sum2+=dot(delta,delta);
    }
    // A constant angular/exposure offset is not motion. Removing its mean
    // prevents the matcher from moving a patch to find a brighter reflection.
    return max(0,(sum2-dot(sum,sum)/TAPS)/TAPS);
#endif
}
// One group evaluates one field node. The patch stays in group memory;
// candidate costs use the same serial 25-tap accumulation as the reference.
// Lane zero selects strictly in the original order, preserving tie-breaking.
groupshared float2 sharedCenter,sharedGradient,sharedNowGradient,nearFlow,flow;
groupshared uint tapValid[25];
groupshared float sharedZ,sharedVariance,sharedSquare,zero,best,nearBest,ambiguity;
groupshared float3 sharedSum;
groupshared uint active,reuseNear;
groupshared float costs[32];
bool PrepareAnchor(uint2 tid) {
    if(any(tid>=fieldDimensions))return false;
    float2 center=float2(tid*STRIDE)+float(STRIDE)/2-.5;
    float guard=ceil(min(dimensions.x,dimensions.y)*.02);
    if(any(center<guard+16)||any(center>=dimensions-guard-16))return false;
    int2 anchor=int2(center);float z=oldDepth[anchor];
    if(!Valid(z)||oldWater[anchor].b<=.0001||oldPlayer[anchor]!=0)return false;
    float2 gradient=float2(oldDepth[anchor+int2(1,0)]-oldDepth[anchor-int2(1,0)],
        oldDepth[anchor+int2(0,1)]-oldDepth[anchor-int2(0,1)])*.5;
    // A grid node lies between pixels. Evaluate the old plane there, rather
    // than assigning the depth of its top-left texel to the continuous node.
    float centerDepth=z+dot(center-float2(anchor),gradient);
    // Depth is affine in screen coordinates on a plane. Transform three
    // separated points to derive that plane in the real-eye image. Every
    // real-eye footprint tap is then checked at its OWN position. Comparing
    // all four taps with a single depth rejects valid grazing/distant water.
    float3 projected[3];
    [unroll]for(uint planePoint=0;planePoint<3;++planePoint){
        float2 delta=planePoint==1?float2(16,0):planePoint==2?float2(0,16):float2(0,0);
        float4 p=mul(oldToNow,float4((center+delta+.5)/dimensions*float2(2,-2)+float2(-1,1),centerDepth+dot(delta,gradient),1));
        if(!all(isfinite(p))||p.w<=0)return false;
        projected[planePoint]=float3((p.xy/p.w*float2(.5,-.5)+.5)*dimensions-.5,p.z/p.w);
    }
    float3 normal=cross(projected[1]-projected[0],projected[2]-projected[0]);
    if(!all(isfinite(normal))||abs(normal.z)<1e-6)return false;
    float2 nowGradient=-normal.xy/normal.z;
    sharedCenter=center;sharedZ=z;sharedGradient=gradient;sharedNowGradient=nowGradient;return true;
}
bool PrepareTap(uint i) {
    int x=int(i%5)-2,y=int(i/5)-2;
    float guard=ceil(min(dimensions.x,dimensions.y)*.02);
    float2 center=sharedCenter,gradient=sharedGradient,nowGradient=sharedNowGradient;float z=sharedZ;int2 anchor=int2(center);
    float centerDepth=z+dot(center-float2(anchor),gradient);
    float2 at=center+float2(x,y)*AFW_MATERIAL_TAP_SPACING;int2 p=int2(at);float d=oldDepth[p];
    float expectedOld=z+dot(float2(p-anchor),gradient);
    if(!Valid(d)||abs(d-expectedOld)>2.3841858e-7+.005*(1-z)||oldPlayer[p]!=0||oldWater[p].b<=.0001)return false;
    float planeDepth=centerDepth+dot(at-center,gradient);
    float4 clip=mul(oldToNow,float4((at+.5)/dimensions*float2(2,-2)+float2(-1,1),planeDepth,1));
    if(!all(isfinite(clip))||clip.w<=0)return false;
    float2 uv=clip.xy/clip.w*float2(.5,-.5)+.5;float expected=clip.z/clip.w;
    if(!Valid(expected)||any(uv*dimensions<guard+2)||any(uv*dimensions>=dimensions-guard-2))return false;
    int2 base=int2(floor(uv*dimensions-.5));
    [unroll]for(int j=0;j<2;++j)[unroll]for(int k=0;k<2;++k){
        int2 q=base+int2(k,j);float n=nowDepth[q];
        float tapExpected=expected+dot(float2(q)-(uv*dimensions-.5),nowGradient);
        if(!Valid(n)||abs(n-tapExpected)>2.3841858e-7+.005*(1-expected)||nowPlayer[q]!=0||nowWater[q].b<=.0001)return false;
    }
    float3 c=nowColor.SampleLevel(linearClamp,uv,0).rgb;
    current[i]=c;return true;
}
bool PrepareStats() {
    float3 sum=0;float square=0;
    [unroll]for(uint i=0;i<TAPS;++i){float3 c=current[i];sum+=c;square+=dot(c,c);}
    float variance=max(0,(square-dot(sum,sum)/TAPS)/TAPS);
    if(variance<4.0/(255*255))return false;
    float3 currentSum=0;float currentSquare=0;
    [unroll]for(uint j=0;j<TAPS;++j){float3 b=current[j]-current[TAPS/2];currentSum+=b;currentSquare+=dot(b,b); }
    sharedVariance=variance;sharedSum=currentSum;sharedSquare=currentSquare;return true;
}
[numthreads(32,1,1)]
void main(uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    if(lane==0){
        if(all(group.xy<fieldDimensions))field[group.xy]=0;
        active=PrepareAnchor(group.xy);
    }
    GroupMemoryBarrierWithGroupSync();
    if(!active)return;
    if(lane<TAPS)tapValid[lane]=PrepareTap(lane);
    GroupMemoryBarrierWithGroupSync();
    if(lane==0){
        [unroll]for(uint i=0;i<TAPS;++i)active=active&&tapValid[i];
        if(active)active=PrepareStats();
        if(active){
            zero=Error(sharedCenter,0,sharedSum,sharedSquare);
            active=zero>=1.0/(255*255);
            best=nearBest=zero;nearFlow=flow=0;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if(!active)return;
    // The coarse basin is independent of the near-basin search. Calculate it
    // first, then refine both basins in parallel with the unchanged 3x3 search.
    if(lane<25){
        int2 at=int2(lane%5,lane/5)-2;
        costs[lane]=lane==12?zero:Error(sharedCenter,float2(at)*4,sharedSum,sharedSquare);
    }
    GroupMemoryBarrierWithGroupSync();
    if(lane==0){
        [unroll]for(uint i=0;i<25;++i){
            if(i==12)continue;
            if(costs[i]<best){best=costs[i];flow=float2(int2(i%5,i/5)-2)*4;}
        }
        reuseNear=all(flow==0);
    }
    GroupMemoryBarrierWithGroupSync();
    [loop]for(int level=0;level<3;++level){
        float step=2.0/(1<<level);
        if(lane<18){
            uint i=lane%9;int2 at=int2(i%3,i/3)-1;
            float2 initial=lane<9?nearFlow:flow;
            float2 delta=clamp(initial+float2(at)*step,-MAX_FLOW,MAX_FLOW);
            if(i!=4&&(lane<9||!reuseNear))costs[lane]=Error(sharedCenter,delta,sharedSum,sharedSquare);
        }
        GroupMemoryBarrierWithGroupSync();
        if(lane==0){
            float2 nearInitial=nearFlow,initial=flow;
            [unroll]for(uint i=0;i<9;++i){
                if(i==4)continue;
                float2 at=float2(int2(i%3,i/3)-1);
                if(costs[i]<nearBest){nearBest=costs[i];nearFlow=clamp(nearInitial+at*step,-MAX_FLOW,MAX_FLOW);}
                if(!reuseNear&&costs[i+9]<best){best=costs[i+9];flow=clamp(initial+at*step,-MAX_FLOW,MAX_FLOW);}
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if(lane==0){
        if(reuseNear){best=nearBest;flow=nearFlow;}
        float2 basinDelta=flow-nearFlow;
        ambiguity=dot(basinDelta,basinDelta)>4?1-smoothstep(.5,.8,min(best,nearBest)/max(max(best,nearBest),1e-10)):1;
        if(nearBest<best){best=nearBest;flow=nearFlow;}
        active=ambiguity>0&&!any(abs(flow)>=MAX_FLOW-.5);
    }
    GroupMemoryBarrierWithGroupSync();
    if(!active)return;
    const float2 offsets[8]={float2(-.5,0),float2(.5,0),float2(0,-.5),float2(0,.5),
        float2(.5,.5),float2(-.5,-.5),float2(-.5,.5),float2(.5,-.5)};
    if(lane<8)costs[lane]=Error(sharedCenter,flow+offsets[lane],sharedSum,sharedSquare);
    GroupMemoryBarrierWithGroupSync();
    if(lane!=0)return;
    float xm=costs[0],xp=costs[1],ym=costs[2],yp=costs[3];
    float hxx=4*(xp+xm-2*best),hyy=4*(yp+ym-2*best);
    float hxy=costs[4]+costs[5]-costs[6]-costs[7];
    float det=hxx*hyy-hxy*hxy;
    if(hxx>1e-8&&hyy>1e-8&&det>1e-12){
        float2 gradient=float2(xp-xm,yp-ym);
        float2 delta=-float2(hyy*gradient.x-hxy*gradient.y,hxx*gradient.y-hxy*gradient.x)/det;
        delta=clamp(delta,-.5,.5);float e=Error(sharedCenter,flow+delta,sharedSum,sharedSquare);
        if(e<best){best=e;flow+=delta;}
    }
    int2 anchor=int2(sharedCenter);
    [unroll]for(int y=-2;y<=2;++y)[unroll]for(int x=-2;x<=2;++x){
        int2 p=int2(sharedCenter+float2(x,y)*AFW_MATERIAL_TAP_SPACING+flow);float d=oldDepth[p];
        float expectedOld=sharedZ+dot(float2(p-anchor),sharedGradient);
        if(!Valid(d)||abs(d-expectedOld)>2.3841858e-7+.005*(1-sharedZ)||oldWater[p].b<=.0001||oldPlayer[p]!=0)return;
    }
    float confidence=smoothstep(.15,.4,1-best/zero);
    confidence*=1-smoothstep(.35,.7,best/max(sharedVariance,1e-8));
    confidence*=ambiguity*smoothstep(0,.0625,dot(flow,flow));
    confidence*=1-smoothstep(6,MAX_FLOW-.5,max(abs(flow.x),abs(flow.y)));
    field[group.xy]=float4(flow,confidence,best);
}
