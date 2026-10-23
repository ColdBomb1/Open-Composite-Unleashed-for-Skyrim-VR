// Offline architectural experiment. Appended to the production warp source.
// Keep the full native depth, native hands and accepted history validation.
// Current stereo color owns visible surfaces; history only repairs occlusion.
// This intentionally changes world color and is NOT an equivalence optimization.
RWTexture2D<uint> gatherOwnership : register(u4);

bool SampleGuardedCurrentWorld(uint2 pixel, out float4 color) {
    color=0;
    if(stereoMode<.5 || otherPlayerMaskAvailable<.5 || nativeHandsMask[pixel]!=0)return false;
    float d=nativeHandsDepth[pixel];
    if(!isfinite(d)||d<0||d>1)return false;
    bool sky=d==1;
    float z=sky?1:LinearizeDepth(d,nearZ,farZ)*depthScale;
    float2 uv=(float2(pixel)+.5)/resolution;
    float3 p=mul(targetToOtherMatrix,float4(
        lerp(targetFovTanLeft,targetFovTanRight,uv.x)*z,
        lerp(targetFovTanUp,targetFovTanDown,uv.y)*z,-z,sky?0:1)).xyz;
    float expectedZ=-p.z;
    if(!all(isfinite(p))||expectedZ<=.001)return false;
    float2 otherUV=float2(
        (p.x/expectedZ-otherFovTanLeft)/(otherFovTanRight-otherFovTanLeft),
        (p.y/expectedZ-otherFovTanUp)/(otherFovTanDown-otherFovTanUp));
    if(!all(isfinite(otherUV))||any(otherUV<0)||any(otherUV>=1))return false;
    float2 samplePixel=lerp(otherUV,1-otherUV,otherFlip)*resolution-.5;
    int2 base=int2(floor(samplePixel));float2 f=frac(samplePixel);float weight=0;
    // Current source edges can carry the same post-processing contamination as
    // historical edges. A primary stereo source must exclude this band too.
    int inset=NativeHistoryBorder();
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=base+int2(x,y);
        if(any(q<inset)||any(q>=int2(resolution)-inset)||otherPlayerMask[q]!=0)continue;
        float raw=currentOtherEyeDepth[q];float4 c=currentOtherEyeColor[q];
        if(!isfinite(raw)||raw<0||raw>1||!all(isfinite(c)))continue;
        if(sky){if(raw!=1)continue;}
        else if(raw==1||abs(LinearizeDepth(raw,nearZ,farZ)*depthScale-expectedZ)>.01*expectedZ)continue;
        float w=(x?f.x:1-f.x)*(y?f.y:1-f.y);
        color+=float4(c.rgb,1)*w;weight+=w;
    }
    if(weight<.5){color=0;return false;}
    color/=weight;color.a=1;return true;
}

[numthreads(8,16,1)]
void CSCurrentFirst(uint3 tid:SV_DispatchThreadID) {
    if(any(tid.xy>=uint2(resolution)))return;
    uint2 p=tid.xy;float2 uv=(float2(p)+.5)/resolution;
    float4 world=0;float2 historyUV=uv;float expected;
    // The temporal motion output / spatial repair still needs the same-eye
    // camera correspondence. Do not claim that all history inputs are removed.
    ProjectNativeHistory(uv,nativeHandsDepth[p],historyUV,expected);
    bool valid=SampleGuardedCurrentWorld(p,world);
    uint owner=valid?1:0;
    if(!valid) {
        valid=SampleValidatedNativeWorld(p,world,historyUV);
        if(valid)owner=2;
    }
    output[p]=valid?world:float4(0,0,0,0);
    warpMotionOutput[p]=historyUV-uv;
    warpedDepthOutput[p]=nativeHandsDepth[p];
#ifdef GATHER_AUDIT
    gatherOwnership[p]=nativeHandsMask[p]!=0?3:owner;
#endif
}
