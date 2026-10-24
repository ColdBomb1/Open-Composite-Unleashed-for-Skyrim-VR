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
float Error(float2 center,float2 offset,float3 current[TAPS],float3 currentSum,float currentSquare) {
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
[numthreads(8,8,1)]
void main(uint3 tid:SV_DispatchThreadID) {
    if(any(tid.xy>=fieldDimensions))return;field[tid.xy]=0;
    float2 center=float2(tid.xy*STRIDE)+float(STRIDE)/2-.5;
    float guard=ceil(min(dimensions.x,dimensions.y)*.02);
    if(any(center<guard+16)||any(center>=dimensions-guard-16))return;
    int2 anchor=int2(center);float z=oldDepth[anchor];
    if(!Valid(z)||oldWater[anchor].b<=.0001||oldPlayer[anchor]!=0)return;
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
        if(!all(isfinite(p))||p.w<=0)return;
        projected[planePoint]=float3((p.xy/p.w*float2(.5,-.5)+.5)*dimensions-.5,p.z/p.w);
    }
    float3 normal=cross(projected[1]-projected[0],projected[2]-projected[0]);
    if(!all(isfinite(normal))||abs(normal.z)<1e-6)return;
    float2 nowGradient=-normal.xy/normal.z;
    float3 current[TAPS];float3 sum=0;float square=0;uint i=0;
    [unroll]for(int y=-2;y<=2;++y)[unroll]for(int x=-2;x<=2;++x){
        float2 at=center+float2(x,y)*AFW_MATERIAL_TAP_SPACING;int2 p=int2(at);float d=oldDepth[p];
        float expectedOld=z+dot(float2(p-anchor),gradient);
        if(!Valid(d)||abs(d-expectedOld)>2.3841858e-7+.005*(1-z)||oldPlayer[p]!=0||oldWater[p].b<=.0001)return;
        float planeDepth=centerDepth+dot(at-center,gradient);
        float4 clip=mul(oldToNow,float4((at+.5)/dimensions*float2(2,-2)+float2(-1,1),planeDepth,1));
        if(!all(isfinite(clip))||clip.w<=0)return;
        float2 uv=clip.xy/clip.w*float2(.5,-.5)+.5;float expected=clip.z/clip.w;
        if(!Valid(expected)||any(uv*dimensions<guard+2)||any(uv*dimensions>=dimensions-guard-2))return;
        int2 base=int2(floor(uv*dimensions-.5));
        [unroll]for(int j=0;j<2;++j)[unroll]for(int k=0;k<2;++k){
            int2 q=base+int2(k,j);float n=nowDepth[q];
            float tapExpected=expected+dot(float2(q)-(uv*dimensions-.5),nowGradient);
            if(!Valid(n)||abs(n-tapExpected)>2.3841858e-7+.005*(1-expected)||nowPlayer[q]!=0||nowWater[q].b<=.0001)return;
        }
        float3 c=nowColor.SampleLevel(linearClamp,uv,0).rgb;
        current[i++]=c;sum+=c;square+=dot(c,c);
    }
    float variance=max(0,(square-dot(sum,sum)/TAPS)/TAPS);
    if(variance<4.0/(255*255))return;
    float3 currentSum=0;float currentSquare=0;
    [unroll]for(uint j=0;j<TAPS;++j){float3 b=current[j]-current[TAPS/2];currentSum+=b;currentSquare+=dot(b,b); }
    float zero=Error(center,0,current,currentSum,currentSquare);if(zero<1.0/(255*255))return;
    // Refine the no-motion basin as well as the global coarse winner. Repeated
    // wave textures can otherwise make a distant coarse sample beat the samples
    // surrounding a small, real displacement, even when that nearby match is exact.
    float nearBest=zero;float2 nearFlow=0;
    [unroll]for(int level=0;level<3;++level){
        float step=2.0/(1<<level);float2 initial=nearFlow;
        [loop]for(int y=-1;y<=1;++y)[loop]for(int x=-1;x<=1;++x){
            if(x==0&&y==0)continue;
            float2 delta=clamp(initial+float2(x,y)*step,-MAX_FLOW,MAX_FLOW);
            float e=Error(center,delta,current,currentSum,currentSquare);if(e<nearBest){nearBest=e;nearFlow=delta;}
        }
    }
    float best=zero;float2 flow=0;
    [loop]for(int y=-2;y<=2;++y)[loop]for(int x=-2;x<=2;++x){
        if(x==0&&y==0)continue;
        float2 delta=float2(x,y)*4;float e=Error(center,delta,current,currentSum,currentSquare);
        if(e<best){best=e;flow=delta;}
    }
    [unroll]for(int level=0;level<3;++level){
        float step=2.0/(1<<level);float2 initial=flow;
        [loop]for(int y=-1;y<=1;++y)[loop]for(int x=-1;x<=1;++x){
            if(x==0&&y==0)continue;
            float2 delta=clamp(initial+float2(x,y)*step,-MAX_FLOW,MAX_FLOW);
            float e=Error(center,delta,current,currentSum,currentSquare);if(e<best){best=e;flow=delta;}
        }
    }
    float2 basinDelta=flow-nearFlow;
    // Independent well-separated matches with indistinguishable residuals
    // are ambiguous periodic texture, not reliable appearance motion.
    float ambiguity=dot(basinDelta,basinDelta)>4?
        1-smoothstep(.5,.8,min(best,nearBest)/max(max(best,nearBest),1e-10)):1;
    if(ambiguity<=0)return;
    if(nearBest<best){best=nearBest;flow=nearFlow;}
    if(any(abs(flow)>=MAX_FLOW-.5))return;
    // Refine continuously instead of snapping the estimated wave movement to
    // half-pixel steps. A positive local Hessian is required; every proposal
    // must actually improve the original patch cost.
    float xm=Error(center,flow+float2(-.5,0),current,currentSum,currentSquare),xp=Error(center,flow+float2(.5,0),current,currentSum,currentSquare);
    float ym=Error(center,flow+float2(0,-.5),current,currentSum,currentSquare),yp=Error(center,flow+float2(0,.5),current,currentSum,currentSquare);
    float hxx=4*(xp+xm-2*best),hyy=4*(yp+ym-2*best);
    float hxy=Error(center,flow+.5,current,currentSum,currentSquare)+Error(center,flow-.5,current,currentSum,currentSquare)
        -Error(center,flow+float2(-.5,.5),current,currentSum,currentSquare)-Error(center,flow+float2(.5,-.5),current,currentSum,currentSquare);
    float det=hxx*hyy-hxy*hxy;
    if(hxx>1e-8&&hyy>1e-8&&det>1e-12){
        float2 gradient=float2(xp-xm,yp-ym);
        float2 delta=-float2(hyy*gradient.x-hxy*gradient.y,hxx*gradient.y-hxy*gradient.x)/det;
        delta=clamp(delta,-.5,.5);float e=Error(center,flow+delta,current,currentSum,currentSquare);
        if(e<best){best=e;flow+=delta;}
    }
    // Check the entire translated patch remains the same water surface. The
    // final gather independently validates every color tap at each output pixel.
    [unroll]for(int y=-2;y<=2;++y)[unroll]for(int x=-2;x<=2;++x){
        int2 p=int2(center+float2(x,y)*AFW_MATERIAL_TAP_SPACING+flow);float d=oldDepth[p];
        float expectedOld=z+dot(float2(p-anchor),gradient);
        if(!Valid(d)||abs(d-expectedOld)>2.3841858e-7+.005*(1-z)||oldWater[p].b<=.0001||oldPlayer[p]!=0)return;
    }
    float confidence=smoothstep(.15,.4,1-best/zero);
    // Large unexplained residual is a lighting/reflection change, not reliable
    // material correspondence. Do not force a match on such regions.
    confidence*=1-smoothstep(.35,.7,best/max(variance,1e-8));
    confidence*=ambiguity*smoothstep(0,.0625,dot(flow,flow));
    confidence*=1-smoothstep(6,MAX_FLOW-.5,max(abs(flow.x),abs(flow.y)));
    field[tid.xy]=float4(flow,confidence,best);
}
