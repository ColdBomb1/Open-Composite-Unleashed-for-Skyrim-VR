Texture2D<float> sceneDepth : register(t0);
cbuffer RasterOrigin : register(b0) { uint sourceX; uint3 padding; };
float4 Vertex(uint id:SV_VertexID):SV_Position {
    float2 p=float2((id<<1)&2,id&2);return float4(p*float2(2,-2)+float2(-1,1),0,1);
}
float Pixel(float4 p:SV_Position):SV_Depth {
    return sceneDepth.Load(int3(uint2(p.xy)-uint2(sourceX,0),0));
}
