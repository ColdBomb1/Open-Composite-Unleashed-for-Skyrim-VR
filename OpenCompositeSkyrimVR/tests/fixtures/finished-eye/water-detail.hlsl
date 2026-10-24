// Source-only stereo color lookup; no second water material or game post pass.
// Model 0 retains the rejected V287 fine-detail control. Model 1 moves the
// visible riverbed coherently, rather than leaving its broad features at surface
// disparity. This is a composite-color approximation, not separated optics.
// Model 2 adjusts the current layer BEFORE history resolve. Its alpha is source
// confidence, not resolved current/history ownership; retain it verbatim.
Texture2D<float> sourceDepth : register(t0);
Texture2D<float4> sourceColor : register(t1);
Texture2D<float4> waterMask : register(t2);
Texture2D<float> opaqueDepth : register(t3);
Texture2D<float4> warpedColor : register(t4);
Texture2D<float> warpedDepth : register(t5);
Texture2D<float4> previousColor : register(t6);
Texture2D<float> previousDepth : register(t7);
Texture2D<float4> previousWater : register(t8);
Texture2D<float2> previousMotion : register(t9);
Texture2D<float2> previousCameraMotion : register(t10);
Texture2D<uint> previousPlayer : register(t11);
Texture2D<float2> currentMotion : register(t12);
Texture2D<uint> currentPlayer : register(t13);
RWTexture2D<float4> result : register(u0);
SamplerState linearClamp : register(s0);
cbuffer Water : register(b0) {
    row_major float4x4 targetToSource;
    row_major float4x4 sourceToTarget;
    float4 sourceFov, targetFov;
    uint2 dimensions; float nearZ, farZ;
    float fogEnd, fogRange, fogPower, refractionScale;
    float radius; uint enabled, model; float padding;
};
cbuffer WaterHistory : register(b1) {
    row_major float4x4 targetToPreviousClip;
    row_major float4x4 previousToTargetClip;
    uint historyEnabled;float historyConfidence;float2 historyPadding;
};
cbuffer CurrentAppearance : register(b2) {
    row_major float4x4 currentCameraToPrevious;
    uint appearanceEnabled;uint3 appearancePadding;
    row_major float4x4 previousSourceToHistory;
    row_major float4x4 historyToPreviousSource;
    float sourceInfinity,historyInfinity;float2 appearanceReserved;
};
float Linear(float raw) {return nearZ*farZ/(farZ-raw*(farZ-nearZ));}
bool FiniteDepth(float z) {return isfinite(z)&&z>=0&&z<1;}
float2 UV(float3 p) {return (p.xy/-p.z-sourceFov.xz)/(sourceFov.yw-sourceFov.xz);}
bool Interior(float2 uv) {
    // A full filter footprint must stay away from borders and partial water.
    float2 p=uv*dimensions;
    float margin=radius+2;
    if(model>=1)margin=max(margin,ceil(min(dimensions.x,dimensions.y)*.02));
    return all(isfinite(p))&&all(p>=margin)&&all(p<dimensions-margin);
}
float EdgeConfidence(float2 uv) {
    if(model<2)return 1;
    float extent=min(dimensions.x,dimensions.y);
    float2 edge=min(uv,1-uv)*dimensions;
    float margin=max(radius+2,ceil(extent*.02));
    return smoothstep(0,max(1,extent*.01),min(edge.x,edge.y)-margin);
}
bool Covered(float2 uv) {
    if(!Interior(uv))return false;
    return all(waterMask.GatherBlue(linearClamp,uv)>=.0001);
}
bool Fine(float2 uv,float2 direction,out float3 detail) {
    detail=0;if(!Covered(uv))return false;
    float3 low=0;
    // Only displacement-axis detail changes under stereo parallax.
    [unroll]for(int x=-1;x<=1;++x){
        float2 q=uv+direction*(x*radius)/dimensions;
        if(!Covered(q))return false;
        float3 c=sourceColor.SampleLevel(linearClamp,q,0).rgb;
        if(!all(isfinite(c)))return false;
        low+=c*(x==0?.5:.25);
    }
    detail=sourceColor.SampleLevel(linearClamp,uv,0).rgb-low;
    return all(isfinite(detail));
}
// The previous source is the SAME physical eye as today's generated target.
// Use native water appearance only on a stationary, depth-consistent water
// surface. This preserves reflected scenery and transmission together without
// forcing both to the opposite eye's surface/riverbed disparity.
float4 TemporalSurface(float2 targetUV,float targetDepth,bool water) {
    if(model!=3||!historyEnabled||historyConfidence<=0)return 0;
    float4 clip=mul(targetToPreviousClip,float4(targetUV*float2(2,-2)+float2(-1,1),targetDepth,1));
    if(!all(isfinite(clip))||clip.w<=0)return 0;
    float2 uv=clip.xy/clip.w*float2(.5,-.5)+.5;
    float expected=clip.z/clip.w;
    if(!Interior(uv)||!FiniteDepth(expected))return 0;
    float2 pixel=uv*dimensions-.5,f=frac(pixel);int2 base=int2(floor(pixel));
    float3 rgb=0;float depth=0;
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=base+int2(x,y);if(any(q<0)||any(q>=int2(dimensions)))return 0;
        float oldDepth=previousDepth[q];float4 color=previousColor[q];
        float2 motion=previousMotion[q],camera=previousCameraMotion[q];
        float2 residual=(motion-camera)*dimensions,movement=camera*dimensions;
        if((water?previousWater[q].b<.0001:previousWater[q].b>=.0001)||previousPlayer[q]!=0||!FiniteDepth(oldDepth)||
            abs(oldDepth-expected)>2.3841858e-7+.005*max(1-expected,0)||!all(isfinite(color))||
            !all(isfinite(motion))||!all(isfinite(camera))||
            dot(residual,residual)>max(.25,.0025*dot(movement,movement)))return 0;
        float weight=(x?f.x:1-f.x)*(y?f.y:1-f.y);rgb+=color.rgb*weight;depth+=oldDepth*weight;
    }
    float4 check=mul(previousToTargetClip,float4(uv*float2(2,-2)+float2(-1,1),depth,1));
    if(!all(isfinite(check))||check.w<=0)return 0;
    float2 error=(check.xy/check.w*float2(.5,-.5)+.5-targetUV)*dimensions;
    if(dot(error,error)>.5625)return 0;
    return float4(rgb,EdgeConfidence(uv)*historyConfidence);
}
bool StaticCurrentSurface(float2 uv,float expected) {
    if(!Interior(uv)||!FiniteDepth(expected))return false;
    int2 base=int2(floor(uv*dimensions-.5));
    // Every tap must agree; current animated silhouettes and newly exposed
    // geometry cannot inherit stale foreground appearance.
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=base+int2(x,y);if(any(q<0)||any(q>=int2(dimensions)))return false;
        float z=sourceDepth[q];float2 game=currentMotion[q];
        if(currentPlayer[q]!=0||waterMask[q].b>=.0001||!FiniteDepth(z)||
            abs(z-expected)>2.3841858e-7+.005*max(1-expected,0)||!all(isfinite(game)))return false;
        float2 at=(float2(q)+.5)/dimensions;
        float4 clip=mul(currentCameraToPrevious,float4(at*float2(2,-2)+float2(-1,1),z,1));
        if(!all(isfinite(clip))||clip.w<=0)return false;
        float2 camera=clip.xy/clip.w*float2(.5,-.5)+.5-at;
        // Match the R16G16 camera-motion plane used by the historical test.
        camera=f16tof32(f32tof16(camera));
        float2 residual=(game-camera)*dimensions,movement=camera*dimensions;
        if(!all(isfinite(camera))||dot(residual,residual)>max(.25,.0025*dot(movement,movement)))return false;
    }
    return true;
}
float2 HistoryUV(float4 clip) {return clip.xy/clip.w*float2(.5,-.5)+.5;}
float4 HistoryClip(float2 uv,float z) {return float4(uv*float2(2,-2)+float2(-1,1),z,1);}
// Primary color comes from the immediately preceding native image of this
// physical eye. Current geometry supplies today's visibility; CURRENT backward
// motion locates the old object, including animated surfaces. Old motion cannot
// predict new movement and is deliberately not extrapolated here.
float4 PrimaryHistory(float2 sourceUV,float expected,bool sky) {
    if(!historyEnabled||historyConfidence<=0||!Interior(sourceUV))return 0;
    float2 pixel=sourceUV*dimensions-.5,f=frac(pixel);int2 base=int2(floor(pixel));
    float2 motion=0;float depth=0;
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=base+int2(x,y);float z=sourceDepth[q];float2 mv=currentMotion[q];
        if(currentPlayer[q]!=0||waterMask[q].b>=.0001||!all(isfinite(mv))||
            (sky?z!=1:!FiniteDepth(z)||abs(z-expected)>2.3841858e-7+.005*max(1-expected,0)))return 0;
        float weight=(x?f.x:1-f.x)*(y?f.y:1-f.y);motion+=mv*weight;depth+=z*weight;
    }
    // A bilinear motion footprint must belong to one moving surface. It must
    // not average a moving foreground vector with stationary background.
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        float2 delta=(currentMotion[base+int2(x,y)]-motion)*dimensions;
        if(dot(delta,delta)>1)return 0;
    }
    float4 previous=mul(currentCameraToPrevious,HistoryClip(sourceUV,sky?sourceInfinity:depth));
    if(!all(isfinite(previous))||previous.w<=0)return 0;
    float2 wanted=sourceUV+motion;
    // Sky motion textures are not guaranteed to describe cloud animation;
    // reproject its direction with the actual cameras, preserving clear depth.
    if(sky)wanted=HistoryUV(previous);
    float4 old=mul(previousSourceToHistory,HistoryClip(wanted,previous.z/previous.w));
    if(!all(isfinite(old))||old.w<=0)return 0;
    float2 uv=HistoryUV(old);float initialDepth=old.z/old.w;
    float2 residual=(wanted-HistoryUV(previous))*dimensions;
    float tolerance=dot(residual,residual)>.25?.02:.005;
    // Refinement uses only historical depth. The native current target is never
    // an input. The initial depth bound prevents convergence to an unrelated
    // occluder when correspondence has become disoccluded.
    [unroll]for(uint iteration=0;iteration<2;++iteration){
        if(!Interior(uv))return 0;
        float z=previousDepth.SampleLevel(linearClamp,uv,0);
        if(sky?z!=1:!FiniteDepth(z)||abs(z-initialDepth)>2.3841858e-7+tolerance*max(1-initialDepth,0))return 0;
        float4 prior=mul(historyToPreviousSource,HistoryClip(uv,sky?historyInfinity:z));
        if(!all(isfinite(prior))||prior.w<=0)return 0;
        old=mul(previousSourceToHistory,HistoryClip(wanted,prior.z/prior.w));
        if(!all(isfinite(old))||old.w<=0)return 0;uv=HistoryUV(old);
    }
    if(!Interior(uv))return 0;
    expected=old.z/old.w;pixel=uv*dimensions-.5;f=frac(pixel);base=int2(floor(pixel));
    float3 rgb=0;depth=0;
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=base+int2(x,y);float z=previousDepth[q];float4 color=previousColor[q];
        if(previousPlayer[q]!=0||previousWater[q].b>=.0001||!all(isfinite(color))||
            (sky?z!=1:!FiniteDepth(z)||abs(z-expected)>2.3841858e-7+.005*max(1-expected,0)))return 0;
        float weight=(x?f.x:1-f.x)*(y?f.y:1-f.y);rgb+=color.rgb*weight;depth+=z*weight;
    }
    float4 check=mul(historyToPreviousSource,HistoryClip(uv,sky?historyInfinity:depth));
    if(!all(isfinite(check))||check.w<=0)return 0;
    float2 error=(HistoryUV(check)-wanted)*dimensions;if(dot(error,error)>.5625)return 0;
    return float4(rgb,min(EdgeConfidence(sourceUV),EdgeConfidence(uv))*historyConfidence);
}
float3 CurrentWater(float4 original,float2 targetRay,float2 surfaceUV) {
    if(!enabled)return original.rgb;
    float edgeConfidence=EdgeConfidence(surfaceUV);
    uint2 at=min(uint2(surfaceUV*dimensions),dimensions-1);
    float surfaceRaw=sourceDepth[at],raw=opaqueDepth[at];
    if(!FiniteDepth(surfaceRaw)||!FiniteDepth(raw)||raw<=surfaceRaw)return original.rgb;
    float surfaceZ=Linear(surfaceRaw),groundZ=Linear(raw);
    float2 sourceRay=lerp(sourceFov.xz,sourceFov.yw,surfaceUV);
    float path=(groundZ-surfaceZ)*length(float3(sourceRay,-1));
    float transmission=pow(saturate((fogEnd-path)/fogRange),fogPower);
    if(!isfinite(transmission)||transmission<=0)return original.rgb;
    float2 groundUV=surfaceUV;
    [unroll]for(uint i=0;i<3;++i){
        if(!Covered(groundUV))return original.rgb;
        edgeConfidence=min(edgeConfidence,EdgeConfidence(groundUV));
        uint2 q=min(uint2(groundUV*dimensions),dimensions-1);raw=opaqueDepth[q];
        if(!FiniteDepth(raw)||raw<=sourceDepth[q])return original.rgb;
        float2 ray=lerp(sourceFov.xz,sourceFov.yw,groundUV);
        float3 t=mul(sourceToTarget,float4(ray*Linear(raw),-Linear(raw),1)).xyz;
        if(!all(isfinite(t))||t.z>=0)return original.rgb;
        float3 s=mul(targetToSource,float4(targetRay*-t.z,t.z,1)).xyz;
        if(!all(isfinite(s))||s.z>=0)return original.rgb;
        groundUV=UV(s);
    }
    float strength=model>=1?smoothstep(.02,.20,transmission):1;
    if(strength<=0)return original.rgb;
    groundUV=lerp(surfaceUV,groundUV,refractionScale*strength);
    if(model>=1){
        if(!Covered(groundUV))return original.rgb;
        edgeConfidence=min(edgeConfidence,EdgeConfidence(groundUV));
        float3 before=sourceColor.SampleLevel(linearClamp,surfaceUV,0).rgb;
        float3 after=sourceColor.SampleLevel(linearClamp,groundUV,0).rgb;
        if(!all(isfinite(before))||!all(isfinite(after)))return original.rgb;
        // Attenuation already exists in finished color. Applying it a second
        // time would blend the riverbed back toward the wrong surface disparity.
        float3 corrected=saturate(original.rgb+after-before);
        if(edgeConfidence<1)corrected=lerp(original.rgb,corrected,edgeConfidence);
        return corrected;
    }
    float2 shift=(groundUV-surfaceUV)*dimensions;
    if(dot(shift,shift)<1e-6)return original.rgb;
    float2 direction=normalize(shift);
    float3 a,b;if(!Fine(surfaceUV,direction,a)||!Fine(groundUV,direction,b))return original.rgb;
    return saturate(original.rgb+(b-a)*transmission);
}
float4 WaterColor(uint2 p) {
    float4 original=warpedColor[p];
    float raw=warpedDepth[p];bool sky=raw==1;
    if((!enabled&&model!=3)||(model>=2?original.a<=0:original.a<.999)||(!FiniteDepth(raw)&&!(sky&&appearanceEnabled==2)))return original;
    float2 targetUV=(float2(p)+.5)/dimensions;
    float2 targetRay=lerp(targetFov.xz,targetFov.yw,targetUV);
    float z=sky?1:Linear(raw);
    float3 s=mul(targetToSource,float4(targetRay*z,-z,sky?0:1)).xyz;
    if(!all(isfinite(s))||s.z>=0)return original;
    float2 surfaceUV=UV(s);
    if(appearanceEnabled==2&&historyEnabled&&historyConfidence>0&&original.a>=.999){
        float expected=sky?1:(farZ-nearZ*farZ/-s.z)/(farZ-nearZ);
        float4 primary=PrimaryHistory(surfaceUV,expected,sky);
        if(primary.a>0){return float4(lerp(original.rgb,primary.rgb,primary.a),original.a);}
    }
    if(sky)return original;
    if(appearanceEnabled==1&&historyEnabled&&historyConfidence>0&&original.a>=.999){
        float expected=(farZ-nearZ*farZ/-s.z)/(farZ-nearZ);
        if(StaticCurrentSurface(surfaceUV,expected)){
            float4 stable=TemporalSurface(targetUV,warpedDepth[p],false);
            return float4(lerp(original.rgb,stable.rgb,stable.a),original.a);
            return original;
        }
    }
    if(!Covered(surfaceUV))return original;
    float4 old=TemporalSurface(targetUV,warpedDepth[p],true);
    // The common stable-water case avoids the three riverbed lookup iterations.
    if(old.a>=.999){return float4(old.rgb,original.a);}
    float3 corrected=CurrentWater(original,targetRay,surfaceUV);
    return float4(lerp(corrected,old.rgb,old.a),original.a);
}

#ifndef AFW_FUSED_RESOLVE
[numthreads(8,8,1)]
void main(uint3 tid:SV_DispatchThreadID) {
    if(any(tid.xy>=dimensions))return;
    result[tid.xy]=WaterColor(tid.xy);
}
#else
// Same history-primary resolve as mesh.hlsl, fused after current water color.
// Preserve the intermediate RGBA8 quantization that the separate pass applied.
Texture2D<float4> resolvedHistoryColor : register(t14);
Texture2D<float> resolvedHistoryDepth : register(t15);
RWTexture2D<float> resolvedDepth : register(u1);
RWTexture2D<float> resolvedConfidence : register(u2);
[numthreads(8,8,1)]
void main(uint3 tid:SV_DispatchThreadID) {
    uint2 p=tid.xy;if(any(p>=dimensions))return;
    float4 now=round(saturate(WaterColor(p))*255.0)/255.0,old=resolvedHistoryColor[p];
    float z=warpedDepth[p],previous=resolvedHistoryDepth[p];
    float coverage=now.a>0?saturate((now.a-.01)/.99):old.a>0?saturate((old.a-.01)/.99):0;
    if(now.a>0){
        if(old.a>0&&abs(z-previous)<1.1920929e-7+.005*max(1-z,0)){
            float currentConfidence=saturate((now.a-.01)/.99);
            float historyConfidence=saturate((old.a-.01)/.99);
            float currentWeight=(1-historyConfidence)*currentConfidence;
            float total=historyConfidence+currentWeight;coverage=total;
            if(total>.0001)now.rgb=lerp(now.rgb,old.rgb,historyConfidence/total);
        }
        result[p]=float4(now.rgb,1);resolvedDepth[p]=z;
    }else if(old.a>0){result[p]=float4(old.rgb,128.0/255.0);resolvedDepth[p]=previous;}
    else{result[p]=0;resolvedDepth[p]=1;}
    resolvedConfidence[p]=coverage;
}
#endif
