#include "AFWCompactFeatureFixture.h"
#include <nlohmann/json.hpp>

// Execute the source's actual legacy shadow expression and contact extent
// helper. The oracle is the same pixel in a packed image with distinct eye
// patterns. This catches a compact consumer sampling only half its own mask.
static std::string Statement(const std::string& s,const char* start){
    auto a=s.find(start);Check(a!=std::string::npos,"shadow statement");
    auto b=s.find(';',a);Check(b!=std::string::npos,"shadow statement end");return s.substr(a,b-a+1);
}
static std::string Function(const std::string& s,const char* start){
    auto a=s.find(start);Check(a!=std::string::npos,"contact extent function");
    auto b=s.find('{',a);Check(b!=std::string::npos,"contact extent body");unsigned depth=1;
    while(depth&&++b<s.size()){depth+=s[b]=='{';depth-=s[b]=='}';}
    Check(!depth,"contact extent end");return s.substr(a,b-a+1);
}
int main(int argc,char** argv)try{
    Check(argc==6,"nativeSource oldOverlay candidateOverlay hardware|warp report");
    const bool warp=std::string(argv[4])=="warp";
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug queue");
    nlohmann::json reports=nlohmann::json::array();
    for(UINT width:{96u,97u,3560u,3647u})for(float offset:{0.f,.125f}){
        constexpr UINT height=53;
        std::vector<F4> pixels(width*2*height);
        for(UINT y=0;y<height;++y)for(UINT x=0;x<width*2;++x)
            pixels[y*width*2+x]={float(x%31)/31.f,float(y%13)/13.f,float(x/width),1};
        auto run=[&](int eye,bool corrected){
            Includes inc;inc.native=argv[1];if(eye>=0)inc.overlay=corrected?argv[3]:argv[2];
            auto lighting=Read(inc.Path("Lighting.hlsl"));auto contact=Read(inc.Path("LightLimitFix/LightLimitFix.hlsli"));
            std::string source=R"(
#include "Common/VR.hlsli"
cbuffer Probe:register(b0){float4 VPOSOffset;float4 ProbeDim;};
namespace SharedData {static float4 BufferDim;}
Texture2D<float4> Mask:register(t0);SamplerState MaskSampler:register(s0);
RWTexture2D<float4> Result:register(u0);
)"+Function(contact,"float2 GetContactShadowScreenDim()")+R"(
[numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){
 if(any(p.xy>=uint2(ProbeDim.xy)))return;
 SharedData::BufferDim=ProbeDim;
 float2 baseShadowUV=(float2(p.xy)+.5)*FrameBuffer::DynamicResolutionParams2.xy;
)"+Statement(lighting,"float2 adjustedShadowUV =")+R"(
 float2 uv=FrameBuffer::GetDynamicResolutionAdjustedScreenPosition(adjustedShadowUV);
 Result[p.xy]=float4(Mask.SampleLevel(MaskSampler,uv,0).xy,GetContactShadowScreenDim());
})";
            auto code=Compile(inc,source,eye,{{"VR","1"},{"COMPUTESHADER","1"},{"FRAMEBUFFER","1"}});
            const UINT w=eye<0?width*2:width;std::vector<F4> input(w*height);
            for(UINT y=0;y<height;++y)for(UINT x=0;x<w;++x)input[y*w+x]=pixels[y*width*2+(eye<0?0:eye*width)+x];
            auto mask=Tex(d.Get(),w,height,1,&input),output=Tex(d.Get(),w,height,1);
            auto cb=Defaults(code.Get(),w,height);cb.Set("ProbeDim",F4{float(w),float(height)});
            // The legacy game upload is packed-width even for the compact
            // shader. SharedData dimensions have already been adapted.
            cb.Set("VPOSOffset",F4{1.f/(width*2),1.f/height,offset/(width*2),offset/height});
            auto srv=mask.srv.Get();auto uav=output.uavs[0].Get();
            afw_compact_work::Dispatch plan{};plan.valid=true;plan.x=(w+7)/8;plan.y=(height+7)/8;plan.z=1;
            Run(d.Get(),c.Get(),code.Get(),cb,plan,std::span(&srv,1),std::span(&uav,1));
            return Readback(d.Get(),c.Get(),output);
        };
        auto native=run(-1,false);
        for(unsigned eye=0;eye<2;++eye){auto old=run(eye,false),fixed=run(eye,true);uint64_t oldBad=0,fixedBad=0;
            for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){auto a=native[y*width*2+eye*width+x];
                auto b=old[y*width+x],v=fixed[y*width+x];
                oldBad+=std::abs(a.x-b.x)>3e-4||std::abs(a.y-b.y)>3e-4;
                fixedBad+=std::abs(a.x-v.x)>3e-4||std::abs(a.y-v.y)>3e-4;
                Near(v.z,float(width),"contact width");Near(v.w,float(height),"contact height");
            }
            Check(oldBad>0&&fixedBad==0,"mask coordinate regression");
            Near(old[0].z,float(width)*.5f,"negative control contact width");
            reports.push_back({{"width",width},{"eye",eye},{"texelOffset",offset},{"pixels",width*height},
                {"legacyMismatches",oldBad},{"correctedMismatches",fixedBad},{"legacyContactWidth",old[0].z},
                {"correctedContactWidth",fixed[0].z},{"expectedContactWidth",width}});
        }
    }
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);
        std::vector<uint8_t> bytes(size);auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&size);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"debug warnings");std::ofstream out(argv[5]);out<<nlohmann::json({{"passed",true},
        {"device",warp?"warp":"hardware"},{"debugWarnings",warnings},{"reports",reports}}).dump(2);
    std::cout<<"shadow coordinate regressions passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
