#include "AFWCompactFeatureFixture.h"
#include <nlohmann/json.hpp>

// Compare the actual source helpers on corresponding pixel centers. No
// geometry, depth, texture filtering or image readback rounding is involved.
static const char* source=R"(
#include "Common/VR.hlsli"
#include "Common/Random.hlsli"
cbuffer Probe:register(b0) {float4 ProbeDim;uint ProbeFrame;};
RWTexture2D<float4> Result:register(u0);
[numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){
 if(any(p.xy>=uint2(ProbeDim.xy)))return;
 float2 pixel=float2(p.xy)+.5;
 float2 coord=Stereo::EyeStableNoiseCoord(pixel,ProbeDim.xy);
#ifdef PROBE_PACKED_NOISE
 float2 packedPixel=pixel+float2(AFW_COMPACT_EYE*ProbeDim.x,0);
 float2 packedUV=packedPixel/float2(2*ProbeDim.x,ProbeDim.y);
 uint packedEye=packedUV.x>=.5?1:0;
 packedUV.x=2*packedUV.x-packedEye;
 coord=packedUV*ProbeDim.xy;
#endif
 float noise=Random::InterleavedGradientNoise(coord,ProbeFrame);
 Result[p.xy]=float4(noise,noise<.25,noise<.5,noise<.75);
})";
int main(int argc,char** argv)try{
 Check(argc==5,"nativeSource overlaySource hardware|warp report");bool warp=std::string(argv[3])=="warp";
 Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
 HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
 Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");
 nlohmann::json reports=nlohmann::json::array();
 for(UINT width:{2578u,3647u,3560u})for(UINT frame:{0u,6u,15u}){
  constexpr UINT height=127;
  auto run=[&](int eye,bool packed){
   Includes inc;inc.native=argv[1];if(eye>=0)inc.overlay=argv[2];
   std::vector<D3D_SHADER_MACRO> defs{{"VR","1"},{"COMPUTESHADER","1"},{"FRAMEBUFFER","1"}};
   if(packed)defs.push_back({"PROBE_PACKED_NOISE","1"});
   auto code=Compile(inc,source,eye,defs);UINT w=eye<0?width*2:width;
   auto output=Tex(d.Get(),w,height,1);auto cb=Defaults(code.Get(),w,height);
   cb.Set("ProbeDim",F4{float(w),float(height)});cb.Set("ProbeFrame",&frame,sizeof(frame));
   auto u=output.uavs[0].Get();afw_compact_work::Dispatch plan{};plan.valid=true;plan.x=(w+7)/8;plan.y=(height+7)/8;plan.z=1;
   Run(d.Get(),c.Get(),code.Get(),cb,plan,{},std::span(&u,1));return Readback(d.Get(),c.Get(),output);
  };
  auto native=run(-1,false);
  for(unsigned eye=0;eye<2;++eye)for(bool packed:{false,true}){
   auto compact=run(int(eye),packed);uint64_t values=0,decisions=0;double maxError=0,sum=0;
   for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){
    const auto& a=native[y*width*2+eye*width+x];const auto& b=compact[y*width+x];
    double error=std::abs(double(a.x)-b.x);values+=error!=0;maxError=std::max(maxError,error);sum+=error;
    decisions+=a.y!=b.y||a.z!=b.z||a.w!=b.w;
   }
   reports.push_back({{"width",width},{"frame",frame},{"eye",eye},{"packedNoiseArithmetic",packed},
    {"pixels",width*height},{"noiseDifferences",values},{"decisionDifferences",decisions},{"maxError",maxError},{"meanError",sum/(width*height)}});
  }
 }
 unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<uint8_t> m(n);auto msg=reinterpret_cast<D3D11_MESSAGE*>(m.data());info->GetMessage(i,msg,&n);if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<msg->pDescription<<'\n';}}
 Check(!warnings,"D3D warnings");std::ofstream out(argv[4]);out<<nlohmann::json({{"passed",true},{"device",warp?"warp":"hardware"},{"debugWarnings",warnings},{"reports",reports}}).dump(2);
 std::cout<<"noise coordinate probe complete\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
