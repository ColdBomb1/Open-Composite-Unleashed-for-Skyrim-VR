// Exact five-tap filter used by the installed CS volumetric-lighting blur.
// Coalesced 2D dispatch replaces the native one-column vertical threadgroup.
// All output pixels are preserved, including the other eye and seam halo.
Texture2D<float> InVLTexture : register(t0);
Texture2D<float> DepthTexture : register(t1);
RWTexture2D<float> OutVLTexture : register(u0);
cbuffer VLData : register(b1) { int2 screenSize; int2 screenSizeMin1; }
#ifndef BLUR_HORIZONTAL
#define BLUR_HORIZONTAL 0
#endif
groupshared float values[640];
groupshared float depths[640];
[numthreads(16,16,1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID) {
    uint width,height; OutVLTexture.GetDimensions(width,height);
    const uint tileWidth=BLUR_HORIZONTAL?40:16;
    const int2 halo=BLUR_HORIZONTAL?int2(12,0):int2(0,12);
    // Match native min-only clamping: negative Texture2D loads yield zero.
    for(uint i=thread.x+16*thread.y;i<640;i+=256){
        int2 p=min(int2(group.xy*16)+int2(i%tileWidth,i/tileWidth)-halo,screenSizeMin1);
        values[i]=InVLTexture[p];depths[i]=DepthTexture[p];
    }
    GroupMemoryBarrierWithGroupSync();
    if(id.x>=width || id.y>=height)return;
    uint k=(thread.y+halo.y)*tileWidth+thread.x+halo.x;
    uint step=BLUR_HORIZONTAL?6:6*16;
    float v=values[k],d=depths[k];
    float diff=d*4-depths[k-step*2]-depths[k-step]-depths[k+step]-depths[k+step*2];
    float result=abs(diff)<=0.002f ? values[k-step*2]*0.178400f+values[k-step]*0.210431f+v*0.222338f+values[k+step]*0.210431f+values[k+step*2]*0.178400f : v;
    OutVLTexture[id.xy]=result;
}
