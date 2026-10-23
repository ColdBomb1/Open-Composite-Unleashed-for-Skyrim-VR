Texture2D<float4> background[7] : register(t5);
void AccumulateBackground(Texture2D<float4> image,float scale,uint2 p,inout float3 estimate,inout bool found) {
    uint w,h;image.GetDimensions(w,h);if(!w || !h)return;
    float2 position=(float2(p)+.5)/scale-.5;
    int2 base=int2(floor(position));float2 f=frac(position);
    float3 rgb=0;float weight=0;
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x){
        int2 q=clamp(base+int2(x,y),int2(0,0),int2(w,h)-1);
        float4 c=image.Load(int3(q,0));
        float a=(x?f.x:1-f.x)*(y?f.y:1-f.y)*c.a;
        rgb+=c.rgb*a;weight+=a;
    }
    if(weight>0){estimate=found?lerp(estimate,rgb/weight,saturate(weight)):rgb/weight;found=true;}
}
float4 EstimateBackground(uint2 p) {
    float3 estimate=0;bool found=false;
    // Explicit resource indices keep this legal on Shader Model 5.
    // Coarse-to-fine blending keeps transitions continuous at hole boundaries.
    AccumulateBackground(background[6],16384,p,estimate,found);
    AccumulateBackground(background[5],4096,p,estimate,found);
    AccumulateBackground(background[4],1024,p,estimate,found);
    AccumulateBackground(background[3],256,p,estimate,found);
    AccumulateBackground(background[2],64,p,estimate,found);
    AccumulateBackground(background[1],16,p,estimate,found);
    AccumulateBackground(background[0],4,p,estimate,found);
    // 64 marks an estimate, distinct from current (255) or historical (128)
    // evidence. It is never fed back as an observed world source.
    return found?float4(estimate,64.0/255):0;
}
