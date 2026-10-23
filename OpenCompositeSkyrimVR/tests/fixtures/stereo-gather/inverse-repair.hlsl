// Offline inverse search for the EXACT forward-scatter winner, not approximate
// target-depth color sampling. Each uncovered destination searches its source
// footprint over the complete depth interval accepted by ProjectSource.
// This removes global depth atomics and avoids projecting every source pixel.
cbuffer InverseRepair : register(b1) { row_major float4x4 targetToSource; };

[numthreads(8,16,1)]
void CSInverseDepth(uint3 tid:SV_DispatchThreadID) {
    if(any(tid.xy>=uint2(resolution)))return;
    uint winner=0xffffffffu;
    if(output[tid.xy].a>.5) {atomicTargetDepth[tid.xy]=winner;return;}
    float2 lower=resolution,upper=-1;
    float3 origin=mul(targetToSource,float4(0,0,0,1)).xyz;
    float minimumZ=max(LinearizeDepth(.87)*depthScale,.001);
    float maximumZ=max(LinearizeDepth(1)*depthScale,.001);
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        float2 uv=(float2(tid.xy)+float2(x,y))/resolution;
        float3 direction=mul(targetToSource,float4(
            lerp(targetFovTanLeft,targetFovTanRight,uv.x),
            lerp(targetFovTanUp,targetFovTanDown,uv.y),-1,0)).xyz;
        [unroll]for(int farEnd=0;farEnd<2;++farEnd){
            float z=farEnd?maximumZ:minimumZ;
            float distance=(-z-origin.z)/direction.z;
            float3 p=origin+direction*distance;
            float2 sourceUV=float2(
                (p.x/z-sourceFovTanLeft)/(sourceFovTanRight-sourceFovTanLeft),
                (p.y/z-sourceFovTanUp)/(sourceFovTanDown-sourceFovTanUp));
            float2 sourcePixel=lerp(sourceUV,1-sourceUV,sourceFlip)*resolution-.5;
            lower=min(lower,sourcePixel);upper=max(upper,sourcePixel);
        }
    }
    // Conservative raster/numerical guard. The final forward test below remains
    // authoritative; extra candidates cannot alter ownership or acceptance.
    int2 first=max(int2(floor(lower))-2,int2(0,0));
    int2 last=min(int2(ceil(upper))+2,int2(resolution)-1);
    [loop]for(int sy=first.y;sy<=last.y;++sy)[loop]for(int sx=first.x;sx<=last.x;++sx){
        int2 targetPixel;float targetZ,raw;
        if(!ProjectSource(uint2(sx,sy),targetPixel,targetZ,raw)||any(targetPixel!=int2(tid.xy)))continue;
        if(IsSourceBody(int2(sx,sy)))continue;
        winner=min(winner,asuint(max(targetZ,.001)));
    }
    atomicTargetDepth[tid.xy]=winner;
}
