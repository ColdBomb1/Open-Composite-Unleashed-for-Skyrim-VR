#pragma once

namespace afw_compact_trial {
// Fixed scratch storage and two dispatches per comparison. Every pixel is read
// once; group reductions avoid one global atomic operation per changed pixel.
inline constexpr char DenseColorTraceSource[]=R"(
Texture2D<float4> Native:register(t0);Texture2D<float4> Compact:register(t1);
RWStructuredBuffer<uint> Result:register(u0);
struct Stats {uint4 a;uint4 b;uint4 c;};
RWStructuredBuffer<Stats> Groups:register(u1);
cbuffer Probe:register(b0){uint2 Extent;uint NativeOrigin;uint CompactOrigin;uint Record;uint3 Padding;};
groupshared Stats Shared[256];
Stats Empty(){Stats s;s.a=0;s.b=0;s.c=uint4(0xffffffff,0,0xffffffff,0);return s;}
Stats Merge(Stats a,Stats b){
 a.a+=b.a;a.b.x+=b.b.x;a.b.zw+=b.b.zw;a.c.w+=b.c.w;
 if(b.b.y>a.b.y||(b.b.y==a.b.y&&b.c.x<a.c.x)){a.b.y=b.b.y;a.c.x=b.c.x;}
 if(b.c.y>a.c.y||(b.c.y==a.c.y&&b.c.z<a.c.z)){a.c.y=b.c.y;a.c.z=b.c.z;}
 return a;
}
void ReduceGroup(uint tid){
 GroupMemoryBarrierWithGroupSync();
 for(uint stride=128;stride>0;stride>>=1){
  if(tid<stride)Shared[tid]=Merge(Shared[tid],Shared[tid+stride]);
  GroupMemoryBarrierWithGroupSync();
 }
}
[numthreads(256,1,1)]void Scan(uint3 group:SV_GroupID,uint tid:SV_GroupIndex){
 Stats s=Empty();
 for(uint index=group.x*256+tid;index<Extent.x*Extent.y;index+=64*256){
  uint2 q=uint2(index%Extent.x,index/Extent.x);
  float4 a=Native.Load(int3(q+uint2(NativeOrigin,0),0));
  float4 b=Compact.Load(int3(q+uint2(CompactOrigin,0),0));
  ++s.a.x;
  if(any(!isfinite(a))||any(!isfinite(b))){++s.b.w;continue;}
  float4 delta=abs(a-b);float e=max(delta.x,max(delta.y,delta.z));
  s.a.y+=(e>0);s.a.z+=(e>.001);s.a.w+=(e>.01);s.b.x+=(e>.05);s.b.z+=(delta.w>0);
  s.c.w+=(e>0||delta.w>0);
  uint rgb=asuint(e),alpha=asuint(delta.w);
  if(rgb>s.b.y||(rgb==s.b.y&&index<s.c.x)){s.b.y=rgb;s.c.x=index;}
  if(alpha>s.c.y||(alpha==s.c.y&&index<s.c.z)){s.c.y=alpha;s.c.z=index;}
 }
 Shared[tid]=s;ReduceGroup(tid);if(tid==0)Groups[group.x]=Shared[0];
}
void WritePixel(uint dest,uint index){
 index=min(index,Extent.x*Extent.y-1);uint2 q=uint2(index%Extent.x,index/Extent.x);
 uint4 a=asuint(Native.Load(int3(q+uint2(NativeOrigin,0),0)));
 uint4 b=asuint(Compact.Load(int3(q+uint2(CompactOrigin,0),0)));
 for(uint i=0;i<4;++i){Result[dest+i]=a[i];Result[dest+4+i]=b[i];}
}
[numthreads(256,1,1)]void Reduce(uint tid:SV_GroupIndex){
 Stats s=Empty();if(tid<64)s=Groups[tid];Shared[tid]=s;ReduceGroup(tid);
 if(tid==0){
  s=Shared[0];uint dest=Record*32;
  for(uint i=0;i<4;++i){Result[dest+i]=s.a[i];Result[dest+4+i]=s.b[i];Result[dest+8+i]=s.c[i];}
  WritePixel(dest+12,s.c.x);WritePixel(dest+20,s.c.z);
 }
}
)";
}
