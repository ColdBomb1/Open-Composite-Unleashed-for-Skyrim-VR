// Appended to mesh.hlsl. A second source-only implementation: project depth,
// then recover continuous color through inverse surface lookup. No native
// partner data or game post-processing is involved in any of these stages.
cbuffer Inverse : register(b1) {row_major float4x4 targetToSource;};
RWTexture2D<uint> seedOutput : register(u4);
Texture2D<uint> seedDepth : register(t10);
RWTexture2D<float4> gatheredColor : register(u5);
RWTexture2D<float> gatheredDepth : register(u6);
RWTexture2D<uint> gatherAudit : register(u0); // optional offline rejection evidence
// Generated once for each finished source image, using its actual renderer
// origins and VP matrices. The previous *camera* does not need an eye render.
cbuffer SourceCamera : register(b2) {
    row_major float4x4 sourceCameraToPrevious;
    float sourceCameraInfinity;
    float3 sourceCameraPadding;
};
RWTexture2D<float2> sourceCameraOutput : register(u7);
[numthreads(8,8,1)]
void BuildSourceCameraMotion(uint3 tid:SV_DispatchThreadID) {
    uint w,h;sourceDepth.GetDimensions(w,h);if(tid.x>=w||tid.y>=h)return;
    float2 uv=(float2(tid.xy)+.5)/float2(w,h);float z=sourceDepth[tid.xy];
    float4 clip=mul(sourceCameraToPrevious,float4(uv.x*2-1,1-uv.y*2,z==1?sourceCameraInfinity:z,1));
    float2 mv=float2(clip.x*.5,-clip.y*.5)/clip.w+.5-uv;
    sourceCameraOutput[tid.xy]=ValidDepth(z)&&all(isfinite(clip))&&clip.w>0&&all(isfinite(mv))?mv:asfloat(0x7fc00000u).xx;
}
float2 ClipUV(float4 clip) {return clip.xy/clip.w*float2(.5,-.5)+.5;}
// Validate old surfaces against the CURRENT REAL source, never a native
// partner image. A nearer real surface can occlude useful background history;
// a farther real surface is evidence that an old foreground has moved away.
Texture2D<float> realSourceDepth : register(t11);
Texture2D<float2> realSourceMotion : register(t12);
Texture2D<uint> realSourcePlayer : register(t13);
Texture2D<float4> realSourceWater : register(t14);
#ifdef AFW_MATERIAL_MOTION
Texture2D<float4> historicalWater : register(t15);
Texture2D<float4> materialMotion : register(t16);
#endif
cbuffer HistoryVisibility : register(b3) {
    row_major float4x4 targetViewToRealView;
    float4 realSourceFov;
    float4 realTargetFov;
    uint2 realSourceDimensions;
    float realNear, realFar;
    float2 realSourceFlip;
    uint validateHistory, visibilityPadding;
    row_major float4x4 currentCameraToPrevious;
};
bool RealVisibilityTap(int2 p) {
#ifdef AFW_CURRENT_BORDER_VISIBILITY
    uint guard=visibilityPadding>>8;
    return all(p>=int(guard))&&all(p<int2(realSourceDimensions)-int(guard));
#else
    return all(p>=0)&&all(p<int2(realSourceDimensions));
#endif
}
bool CurrentAllowsHistory(float2 uv,float z) {
    if(!historical||!validateHistory)return true;
    float distance=z==1?1:realNear*realFar/(realFar-z*(realFar-realNear));
    float2 tangent=lerp(realTargetFov.xz,realTargetFov.yw,uv);
    float4 p=mul(targetViewToRealView,float4(tangent*distance,-distance,z==1?0:1));
    if(!all(isfinite(p))||p.z>=0)return false;
    float2 lookup=(p.xy/-p.z-realSourceFov.xz)/(realSourceFov.yw-realSourceFov.xz);
    lookup=lerp(lookup,1-lookup,realSourceFlip);
    float expected=z==1?1:(realFar-realNear*realFar/-p.z)/(realFar-realNear);
    if(!all(isfinite(lookup))||!ValidDepth(expected))return false;
    // The eyes have different outer fields of view. A valid old surface can
    // be visible to the target while lying outside the current real eye.
    // That is missing evidence, not evidence that the surface moved away.
    // It has already passed source bounds, motion and projection validation;
    // keep it here instead of cutting history off at the real-eye frustum.
    if(any(lookup<0)||any(lookup>=1))return true;
#ifdef AFW_HISTORY_PRIMARY
    // The full static-history base must not overwrite a newly moving object.
    // Such pixels use the current-motion correspondence in the color pass (or
    // the current stereo fallback), never the static projection of old color.
    // Established current water reconstruction stays authoritative when present.
    {
        if(!(visibilityPadding&1))return false;
        int2 base=int2(floor(lookup*realSourceDimensions-.5));
        [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
            // As with a wholly out-of-view lookup, a tap outside the real eye
            // is missing evidence, not evidence against valid target history.
            int2 q=base+int2(x,y);if(!RealVisibilityTap(q))continue;
            float observed=realSourceDepth[q];float2 game=realSourceMotion[q];
            // A nearer occluder hides this old background from the real eye;
            // it does not prove the background disappeared from the target.
            // The secondary scatter still submits nearer current foreground.
            if(ValidDepth(observed)&&observed<expected-(2.3841858e-7+.01*max(1-expected,0)))continue;
            if(realSourcePlayer[q]!=0)return false;
            float2 at=(float2(q)+.5)/realSourceDimensions;
            float4 prior=mul(currentCameraToPrevious,float4(at*float2(2,-2)+float2(-1,1),observed==1?sourceInfinity:observed,1));
            if(!ValidDepth(observed)||!all(isfinite(prior))||prior.w<=0||!all(isfinite(game)))return false;
            float2 camera=ClipUV(prior)-at,residual=(game-camera)*realSourceDimensions;
            if(dot(residual,residual)>max(.25,.0025*dot(camera*realSourceDimensions,camera*realSourceDimensions)))return false;
        }
    }
#endif
    float2 pixel=lookup*realSourceDimensions-.5,f=frac(pixel);int2 base=int2(floor(pixel));
    float support=0,available=0,tolerance=2.3841858e-7+.01*max(1-expected,0);
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=base+int2(x,y);if(!RealVisibilityTap(q))continue;
        float weight=(x?f.x:1-f.x)*(y?f.y:1-f.y);available+=weight;
        float observed=realSourceDepth[q];
        if(ValidDepth(observed)&&observed<=expected+tolerance)
            support+=weight;
    }
#ifdef AFW_CURRENT_BORDER_VISIBILITY
    // Missing/guarded current samples cannot disprove already validated old
    // target-eye history. Normalize only over current evidence that is usable.
    if(available<=1e-6||support>=.5*available)return true;
#else
    if(support>=.5)return true;
#endif
    // A coherent sloping plane can place more than half of a bilinear
    // footprint behind this exact ray. Compare the interpolated plane, rather
    // than interpreting its farther neighboring row as disappearing geometry.
    if(z<1&&RealVisibilityTap(base-1)&&RealVisibilityTap(base+2)){
        float anchor=realSourceDepth[base];
        float2 slope=float2(realSourceDepth[base+int2(1,0)]-anchor,realSourceDepth[base+int2(0,1)]-anchor);
        bool planar=true;
        [loop]for(int y=-1;y<=2&&planar;++y)[loop]for(int x=-1;x<=2;++x){
            int2 q=base+int2(x,y);float d=realSourceDepth[q];
            if(!ValidDepth(d)||d>=1||abs(d-(anchor+dot(float2(x,y),slope)))>4.7683716e-7)planar=false;

        }
        if(planar&&anchor+dot(f,slope)<=expected+tolerance)return true;
    }
    return false;
}
[numthreads(8,8,1)]
void ScatterSeeds(uint3 tid:SV_DispatchThreadID) {
    if(any(tid.xy>=sourceDimensions))return;
    bool usable=Usable(tid.xy);
#ifdef AFW_CACHE_USABILITY
    // Every in-bounds source pixel is initialized before projection rejection.
    // Gather reuses the exact same immutable depth/motion/player decision.
    usableOutput[tid.xy]=usable;
#endif
    if(!usable)return;
    float z=sourceDepth[tid.xy];float4 clip=Project((float2(tid.xy)+.5)/sourceDimensions,z);
    if(!all(isfinite(clip))||clip.w<=0)return;
    float2 uv=ClipUV(clip);float raw=z==1?1:clip.z/clip.w;
    if(any(uv<0)||any(uv>=1)||!ValidDepth(raw))return;
    // Keep all current depth seeds: a covered center may supply a neighboring
    // history hole. Only skip the expensive secondary color gather below.
#ifndef AFW_HISTORY_PRIMARY
    if(historical && currentColor[uint2(uv*dimensions)].a>=.999)return;
#endif
    InterlockedMin(seedOutput[uint2(uv*dimensions)],asuint(raw));
}
float3 InverseProject(float2 uv,float z) {
    if(historical) {
        float4 clip=mul(targetToSource,float4(uv.x*2-1,1-uv.y*2,z==1?targetInfinity:z,1));
        return float3(ClipUV(clip),z==1?1:clip.z/clip.w);
    }
    float depth=z==1?1:LinearDepth(z);
    float2 tangent=lerp(targetFov.xz,targetFov.yw,uv);
    float3 p=mul(targetToSource,float4(tangent*depth,-depth,z==1?0:1)).xyz;
    float2 sourceUV=(p.xy/-p.z-sourceFov.xz)/(sourceFov.yw-sourceFov.xz);
    return float3(lerp(sourceUV,1-sourceUV,sourceFlip),z==1?1:(farZ-nearZ*farZ/-p.z)/(farZ-nearZ));
}
#ifdef AFW_MATERIAL_MOTION
#ifdef AFW_HISTORY_CUBIC
float3 FilterHistoryColor(float4 lookupInfo,float3 original,float detail,bool waterFootprint);
#endif
float3 MaterialHistoryColor(float4 lookupInfo,float3 original) {
    if(!historical||(visibilityPadding&2)==0||lookupInfo.w<.5||lookupInfo.z>=1)return original;
    float2 pixel=lookupInfo.xy*sourceDimensions-.5;
    int2 base=int2(floor(pixel));
    if(any(base<int(border))||any(base+1>=int2(sourceDimensions)-int(border)))return original;
    float2 gradient=float2(sourceDepth[base+int2(1,0)]-sourceDepth[base],sourceDepth[base+int2(0,1)]-sourceDepth[base]);
    float3 originalMin=1e30,originalMax=-1e30,planeColor=0;float2 fraction=frac(pixel);
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        if(historicalWater[base+int2(x,y)].b<=.0001)return original;
        float3 c=sourceColor[base+int2(x,y)].rgb;originalMin=min(originalMin,c);originalMax=max(originalMax,c);
        planeColor+=c*(x?fraction.x:1-fraction.x)*(y?fraction.y:1-fraction.y);
    }
    if(lookupInfo.w<.9999){
        // The general geometry gather intentionally rejects depth differences.
        // On grazing water this can drop valid bilinear taps and leave a
        // changing partial color footprint. Recover COLOR only after proving a
        // continuous wet plane across a wider 4x4 neighborhood. The selected
        // surface's depth, alpha, visibility and coverage stay untouched.
        if(any(base-1<int(border))||any(base+2>=int2(sourceDimensions)-int(border)))return original;
        float planeDepth=sourceDepth[base]+dot(fraction,gradient);
        if(!ValidDepth(planeDepth)||abs(planeDepth-lookupInfo.z)>2.3841858e-7+
            .01*max(1-lookupInfo.z,0)+dot(abs(gradient),float2(1,1)))return original;
        [unroll]for(int y=-1;y<=2;++y)[unroll]for(int x=-1;x<=2;++x){
            int2 q=base+int2(x,y);float z=sourceDepth[q];
            if(!Usable(q)||sourceMask[q]!=0||historicalWater[q].b<=.0001||!ValidDepth(z)||
                abs(z-(planeDepth+dot(float2(q)-pixel,gradient)))>2.3841858e-7+.005*max(1-planeDepth,0))return original;
        }
        original=planeColor;lookupInfo.z=planeDepth;lookupInfo.w=1;
    }
#ifdef AFW_HISTORY_CUBIC
    float3 span=originalMax-originalMin;
    original=FilterHistoryColor(lookupInfo,original,max(span.r,max(span.g,span.b)),true);
#endif
    // Field nodes are at 8,24,... in pixel-boundary coordinates. Keep this
    // mapping independent of ceil(size/16) and its partially filled last cell.
    float2 grid=lookupInfo.xy*sourceDimensions/16-.5,f=frac(grid);int2 at=int2(floor(grid));
    uint w,h;materialMotion.GetDimensions(w,h);float2 shift=0;float confidence=0;
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=at+int2(x,y);if(any(q<0)||any(q>=int2(w,h)))continue;
        float4 motion=materialMotion[q];float weight=(x?f.x:1-f.x)*(y?f.y:1-f.y);
        shift+=motion.xy*motion.z*weight;confidence+=motion.z*weight;
    }
    if(confidence<=.001)return original;shift/=confidence;
    if(!all(isfinite(shift))||any(abs(shift)>8.001))return original;
    float2 p=pixel+shift;f=frac(p);base=int2(floor(p));
    if(any(base<int(border))||any(base+1>=int2(sourceDimensions)-int(border)))return original;
    float3 color=0,colorMin=1e30,colorMax=-1e30;
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=base+int2(x,y);float z=sourceDepth[q];
        if(sourceMask[q]!=0||historicalWater[q].b<=.0001||!ValidDepth(z)||
            abs(z-(lookupInfo.z+dot(float2(q)-pixel,gradient)))>2.3841858e-7+.005*max(1-lookupInfo.z,0))return original;
        float3 c=sourceColor[q].rgb;color+=c*(x?f.x:1-f.x)*(y?f.y:1-f.y);colorMin=min(colorMin,c);colorMax=max(colorMax,c);
    }
#ifdef AFW_HISTORY_CUBIC
    span=colorMax-colorMin;
    float4 shiftedLookup=float4((p+.5)/sourceDimensions,lookupInfo.z+dot(shift,gradient),1);
    color=FilterHistoryColor(shiftedLookup,color,max(span.r,max(span.g,span.b)),true);
#endif
    return lerp(original,color,saturate(confidence));
}
#endif
#ifdef AFW_HISTORY_CUBIC
// Interpolating cubic reconstruction. Only color uses the wider footprint;
// geometric depth, coverage, and correspondence retain their original weights.
// AFW_HISTORY_CUBIC is the positive magnitude of the cubic's negative lobes.
float HistoryCubicWeight(float t) {
    t=abs(t);const float a=-AFW_HISTORY_CUBIC;
    return t<=1?((a+2)*t-(a+3))*t*t+1:t<2?((a*t-5*a)*t+8*a)*t-4*a:0;
}
float3 FilterHistoryColor(float4 lookupInfo,float3 original,float detail,bool waterFootprint) {
#ifdef AFW_HISTORY_DETAIL_GATE
    // Color is stored in UNORM8. Below one code value there is no useful
    // recoverable detail. Fade in above that floor, avoiding a hard filter seam.
    if(detail<=1.0/255.0)return original;
#else
    if(lookupInfo.w<.99999)return original;
#endif
    float3 lookup=lookupInfo.xyz;bool sky=lookup.z==1;
    float2 pixel=lookup.xy*sourceDimensions-.5,f=frac(pixel);int2 base=int2(floor(pixel));
    if(any(base-1<int(border))||any(base+2>=int2(sourceDimensions)-int(border)))return original;
#ifdef AFW_MATERIAL_MOTION
    // The ordinary post-gather call is dry-only. Water calls from the material
    // matcher use the corrected color position, and require an entirely wet
    // footprint so shoreline/rock/player colors cannot become wave detail.
    if(!waterFootprint)[unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x)
        if(historicalWater[base+int2(x,y)].b>.0001)return original;
#endif
    float2 gradient=waterFootprint?float2(sourceDepth[base+int2(1,0)]-sourceDepth[base],
        sourceDepth[base+int2(0,1)]-sourceDepth[base]):float2(0,0);
    bool safe=true;
    [unroll]for(int y=-1;y<=2;++y)[unroll]for(int x=-1;x<=2;++x){
        int2 p=base+int2(x,y);float d=sourceDepth[p];
        // The core footprint already passed motion/correspondence checks.
        // Outer taps only shape a bounded color interpolant; they cannot grant
        // coverage or select a surface. Reject depth/player/border crossings.
        safe=safe && sourceMask[p]==0 && ValidDepth(d) &&
            (sky?d==1:abs(d-(lookup.z+dot(float2(p)-pixel,gradient)))<=2.3841858e-7+.01*max(1-lookup.z,0));
#ifdef AFW_MATERIAL_MOTION
        if(waterFootprint)safe=safe&&historicalWater[p].b>.0001;
#endif
    }
    if(!safe)return original;
    float3 localMin=1e30,localMax=-1e30,sharp=0;
    [unroll]for(int y=-1;y<=2;++y)[unroll]for(int x=-1;x<=2;++x){
        float3 c=sourceColor[base+int2(x,y)].rgb;
        if((x==0||x==1)&&(y==0||y==1)){localMin=min(localMin,c.rgb);localMax=max(localMax,c.rgb);}
        sharp+=c.rgb*HistoryCubicWeight(f.x-x)*HistoryCubicWeight(f.y-y);
    }
    float3 bounded=clamp(sharp,localMin,localMax);
#ifdef AFW_HISTORY_DETAIL_GATE
    return lerp(original,bounded,smoothstep(1.0/255.0,4.0/255.0,detail));
#else
    return bounded;
#endif
}
#endif
// Recover an exact bilinear footprint on a proven local depth plane. A
// per-tap distance cutoff otherwise turns grazing surfaces into biased depth
// steps, even when their color is continuous. Four-by-four depth support
// rejects discontinuities; every color tap retains motion/player validation.
bool GatherPlane(float2 pixel,out float3 rgb,out float depth,out float detail) {
    rgb=0;depth=0;detail=0;int2 base=int2(floor(pixel));float2 f=frac(pixel);
    if(any(base-1<int(border))||any(base+2>=int2(sourceDimensions)-int(border)))return false;
    float z=sourceDepth[base];
    float2 gradient=float2(sourceDepth[base+int2(1,0)]-z,sourceDepth[base+int2(0,1)]-z);
    [loop]for(int y=-1;y<=2;++y)[loop]for(int x=-1;x<=2;++x){
        int2 q=base+int2(x,y);float d=sourceDepth[q];
        if(!ValidDepth(d)||d>=1||abs(d-(z+dot(float2(x,y),gradient)))>4.7683716e-7)return false;
    }
    float3 lo=1e30,hi=-1e30;
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=base+int2(x,y);float3 c=sourceColor[q].rgb;if(!Usable(q)||!all(isfinite(c)))return false;
        float weight=(x?f.x:1-f.x)*(y?f.y:1-f.y);rgb+=c*weight;depth+=sourceDepth[q]*weight;
        lo=min(lo,c);hi=max(hi,c);
    }
    float3 span=hi-lo;detail=max(span.r,max(span.g,span.b));return ValidDepth(depth);
}
bool GatherSurface(float2 targetUV,float seed,out float4 color,out float raw,out uint reason,out float4 lookupInfo,out float detail) {
    reason=1;
    lookupInfo=0;detail=0;
    color=0;raw=1;float3 lookup=InverseProject(targetUV,seed);
    if(!all(isfinite(lookup))||any(lookup.xy<0)||any(lookup.xy>=1))return false;
    // Fixed-point refinement starts on a FORWARD-visible surface, rather than
    // guessing the target's depth from an unrelated source ray.
    // The large historical gather benefits from keeping the refinement body
    // once in the shader. Iterations, arithmetic and rejection order stay fixed.
#ifdef AFW_LOOP_GATHER_REFINEMENT
    [loop]
#else
    [unroll]
#endif
    for(int step=0;step<2;++step) {
        uint2 nearest=min(uint2(lookup.xy*sourceDimensions),sourceDimensions-1);
        reason=2;
        if(!Usable(nearest))return false;
        float actual=sourceDepth[nearest];
        reason=3;
        if((seed==1)!=(actual==1)||abs(actual-lookup.z)>2.3841858e-7+.03*max(1-lookup.z,0))return false;
        float4 mapped=Project(lookup.xy,actual);
        reason=4;
        if(!all(isfinite(mapped))||mapped.w<=0)return false;
        raw=seed==1?1:mapped.z/mapped.w;lookup=InverseProject(targetUV,raw);
        if(!all(isfinite(lookup))||any(lookup.xy<0)||any(lookup.xy>=1))return false;
    }
    float2 pixel=lookup.xy*sourceDimensions-.5,f=frac(pixel);int2 base=int2(floor(pixel));
    float sum=0,zsum=0;float3 rgb=0;
#ifdef AFW_HISTORY_DETAIL_GATE
    float3 detailMin=1e30,detailMax=-1e30;
#endif
#ifdef AFW_LOOP_GATHER_ROWS
    [loop]
#else
    [unroll]
#endif
    for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 p=base+int2(x,y);if(any(p<0)||any(p>=int2(sourceDimensions))||!Usable(p))continue;
        float d=sourceDepth[p];float4 c=sourceColor[p];
        if(!all(isfinite(c))||(seed==1?d!=1:abs(d-lookup.z)>2.3841858e-7+.01*max(1-lookup.z,0)))continue;
        float weight=(x?f.x:1-f.x)*(y?f.y:1-f.y);sum+=weight;rgb+=c.rgb*weight;zsum+=d*weight;
#ifdef AFW_HISTORY_DETAIL_GATE
        detailMin=min(detailMin,c.rgb);detailMax=max(detailMax,c.rgb);
#endif
    }
    float planeDetail=0;
    [branch]if(seed!=1&&sum<.99999){float3 planarColor;float planarDepth;
        if(GatherPlane(pixel,planarColor,planarDepth,planeDetail)){
            rgb=planarColor;zsum=planarDepth;sum=1;lookup.z=planarDepth;
#ifdef AFW_HISTORY_DETAIL_GATE
            detailMin=0;detailMax=planeDetail.xxx;
#endif
        }
    }
    reason=5;if(sum<.5)return false;
    // A rounded reciprocal must not turn clear-depth sky into finite geometry.
    // Keep its semantic identity across normalization and homogeneous divides.
    float4 projected=Project(lookup.xy,seed==1?1:zsum/sum);
    reason=4;
    if(!all(isfinite(projected))||projected.w<=0)return false;
    float2 error=(ClipUV(projected)-targetUV)*dimensions;
    reason=6;
    if(dot(error,error)>.5625)return false;
    raw=seed==1?1:projected.z/projected.w;if(!ValidDepth(raw))return false;
    float2 edge=min(lookup.xy,1-lookup.xy)*sourceDimensions;
    float confidence=smoothstep(0,max(1,min(sourceDimensions.x,sourceDimensions.y)*.01),min(edge.x,edge.y)-border-.5);
    float3 filtered=rgb/sum;
    lookupInfo=float4(lookup.xy,seed==1?1:lookup.z,sum);
#ifdef AFW_HISTORY_DETAIL_GATE
    float3 span=detailMax-detailMin;detail=sum>=.99999?max(span.r,max(span.g,span.b)):0;
#endif
    color=float4(filtered,.01+.99*confidence);reason=0;return true;
}
[numthreads(8,8,1)]
void GatherSeeds(uint3 tid:SV_DispatchThreadID) {
    if(any(tid.xy>=dimensions))return;
#ifdef AFW_CURRENT_SECONDARY
    if(historyColor[tid.xy].a>=.999){
        float hz=historyDepth[tid.xy];float tolerance=2.3841858e-7+.01*max(1-hz,0);bool foreground=false;
        // Retain the same neighbor reach as the normal gather, so a sparse
        // foreground seed cannot disappear against valid background history.
        [unroll]for(int y=-1;y<=1;++y)[unroll]for(int x=-1;x<=1;++x){
            int2 q=int2(tid.xy)+int2(x,y);if(any(q<0)||any(q>=int2(dimensions)))continue;
            uint seed=seedDepth[q];foreground=foreground||(seed!=0xffffffffu&&asfloat(seed)<hz-tolerance);
        }
        if(!foreground){gatheredColor[tid.xy]=0;gatheredDepth[tid.xy]=1;return;}
    }
#endif
#ifndef AFW_HISTORY_PRIMARY
    if(historical && currentColor[tid.xy].a>=.999){gatheredColor[tid.xy]=0;gatheredDepth[tid.xy]=1;if(gridPadding.x)gatherAudit[tid.xy]=1u<<9;return;}
#endif
    float2 uv=(float2(tid.xy)+.5)/dimensions;float4 best=0,bestLookup=0;float nearest=2,bestDetail=0;
    uint seed=seedDepth[tid.xy];
    uint failures=0;
    if(seed!=0xffffffffu){uint reason;float4 color,lookup;float z,detail;
        if(GatherSurface(uv,asfloat(seed),color,z,reason,lookup,detail)){best=color;nearest=z;bestLookup=lookup;bestDetail=detail;}failures|=1u<<reason;}
    // Adjacent seed search is limited to missing coverage. Every candidate is
    // checked against the source surface and projected back to this ray.
    if(best.a==0)[loop]for(int y=-1;y<=1;++y)[loop]for(int x=-1;x<=1;++x) {
        // The center seed has already failed; retry only adjacent seeds.
        if(x==0&&y==0)continue;
        int2 p=int2(tid.xy)+int2(x,y);if(any(p<0)||any(p>=int2(dimensions)))continue;
        uint d=seedDepth[p];if(d==0xffffffffu)continue;
        float4 color,lookup;float z,detail;uint reason;if(GatherSurface(uv,asfloat(d),color,z,reason,lookup,detail)&&z<nearest){nearest=z;best=color;bestLookup=lookup;bestDetail=detail;}failures|=1u<<reason;
    }
    // Validate once, after choosing the nearest reconstructed surface. Removing
    // old foreground seeds early can expose an unrelated background candidate
    // and create new wrong-depth pixels. Keep that rejection an explicit hole.
    if(best.a>0&&!CurrentAllowsHistory(uv,nearest)){best=0;failures|=1u<<7;}
#ifdef AFW_MATERIAL_MOTION
    if(historical && best.a>0)best.rgb=MaterialHistoryColor(bestLookup,best.rgb);
#endif
#ifdef AFW_HISTORY_CUBIC
    // Filter only the surviving surface, after all visibility decisions. A wider
    // footprint falls back to bilinear at depth, player or guard edges. Motion
    // and current visibility of the reconstructed core were validated above.
    if(historical && best.a>0)best.rgb=FilterHistoryColor(bestLookup,best.rgb,bestDetail,false);
#endif
    if(gridPadding.x)gatherAudit[tid.xy]=best.a>0?0x80000000u:failures?failures:1u<<8;
    gatheredColor[tid.xy]=best;gatheredDepth[tid.xy]=best.a>0?nearest:1;
}
