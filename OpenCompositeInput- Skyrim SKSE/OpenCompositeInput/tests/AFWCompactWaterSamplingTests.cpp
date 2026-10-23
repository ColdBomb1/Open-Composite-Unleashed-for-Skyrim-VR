#include "AFWCompactFeatureFixture.h"
#include <nlohmann/json.hpp>
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp shader-directory report");Includes includes;includes.overlay=argv[2];
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");
    const std::string source=R"(
#define AFW_COMPACT_DOMAIN 1
cbuffer Test:register(b0){float4 VPOSOffset;float4 DR1;float4 DR2;};
namespace FrameBuffer {static const float4 DynamicResolutionParams1=DR1;static const float4 DynamicResolutionParams2=DR2;}
#include "AFWCompactWaterSampling.hlsli"
Texture2D<float4> Color:register(t0);Texture2D<float4> SSR:register(t1);
SamplerState Linear:register(s0);RWTexture2D<float4> Output:register(u0);
[numthreads(12,1,1)]void main(uint3 id:SV_DispatchThreadID){
    float w=round(0.5/VPOSOffset.x);
    float p[12]={-0.2,0.0,0.5,1.5,7.75,w*0.25,w*0.5,w-1.5,w-0.5,w,w+0.2,w+1.5};
    float2 local=float2(p[id.x],3.75);float2 packed=AFWWaterPosition(local);
    Output[uint2(id.x,0)]=float4(packed,AFWWaterDepthPixel(packed));
    float2 raw=float2((p[id.x]+0.25)/w,0.375);
    float2 uv=AFWWaterPack(raw,AFW_COMPACT_EYE);
    Output[uint2(id.x,1)]=float4(uv,AFWWaterUnpack(uv,AFW_COMPACT_EYE,1));
    float2 dr=AFWWaterDR(uv);float2 color=AFWWaterColorUV(dr);float2 ssr=AFWWaterSSRUV(dr);
    Output[uint2(id.x,2)]=float4(dr,color);
    Output[uint2(id.x,3)]=float4(ssr,Color.SampleLevel(Linear,color,0).x,SSR.SampleLevel(Linear,ssr,0).x);
})";
    auto clamp=[](double x,double lo,double hi){return std::clamp(x,lo,hi);};
    unsigned cases=0;
    for(UINT w:{257u,258u,3647u})for(unsigned eye=0;eye<2;++eye)for(float r:{1.f,.8f,.5f,.93f}){
        const UINT h=9,rw=(w+1)/2;auto code=Compile(includes,source,eye,{});
        Ptr<ID3D11ComputeShader> cs;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&cs),"shader");
        std::vector<F4> color(w*h),ssr(rw*h);
        for(UINT y=0;y<h;++y){for(UINT x=0;x<w;++x)color[y*w+x]={float(x)*.125f+float(y)*.75f+eye*100.f};
            for(UINT x=0;x<rw;++x)ssr[y*rw+x]={float(x)*.0625f+float(y)*.5f+eye*50.f};}
        auto a=Tex(d.Get(),w,h,1,&color),b=Tex(d.Get(),rw,h,1,&ssr),out=Tex(d.Get(),12,4,1);
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=FLT_MAX;
        Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"sampler");
        Constants constants(code.Get());constants.Set("VPOSOffset",F4{1.f/(2*w),1.f/h,0,0});
        constants.Set("DR1",F4{r,.85f,1,1});constants.Set("DR2",F4{1/r,1/.85f,r-.001f,1});constants.Bind(d.Get(),c.Get());
        c->CSSetShader(cs.Get(),nullptr,0);ID3D11ShaderResourceView* views[]{a.srv.Get(),b.srv.Get()};c->CSSetShaderResources(0,2,views);
        c->CSSetSamplers(0,1,sampler.GetAddressOf());c->CSSetUnorderedAccessViews(0,1,out.uavs[0].GetAddressOf(),nullptr);c->Dispatch(1,1,1);
        auto values=Readback(d.Get(),c.Get(),out);
        const double pixels[]{-.2,0,.5,1.5,7.75,w*.25,w*.5,w-1.5,w-.5,double(w),w+.2,w+1.5};
        auto checkValue=[&](float actual,double expected,const char* what,double tolerance=0.001){
            if(!std::isfinite(actual)||std::abs(actual-expected)>tolerance){std::cerr<<"w="<<w<<" eye="<<eye<<" r="<<r<<" "<<what<<" "<<actual<<" != "<<expected<<'\n';throw std::runtime_error("water coordinate oracle");}};
        for(unsigned x=0;x<12;++x){
            double packed=pixels[x]+eye*w;
            checkValue(values[x].x,packed,"native pixel");checkValue(values[x].z,int(packed)-int(eye*w),"native Load truncation");
            double u=(clamp((pixels[x]+.25)/w,0,1)+eye)*.5;
            checkValue(values[12+x].x,u,"pack");checkValue(values[12+x].z,2*u-eye,"unpack");checkValue(values[12+x].w,.625,"invert Y");
            double selected=u>=.5?1:0,du=clamp(r*u,.5*(r-.001f)*selected,.5*(r-.001f)*(selected+1)),dv=.85f*.375;
            double cu=du*2-eye,su=(du*w-eye*(w/2))/rw;
            checkValue(values[24+x].x,du,"native DR");checkValue(values[24+x].z,cu,"local color");checkValue(values[36+x].x,su,"odd SSR");
            // Independent affine image oracle exercises actual GPU bilinear
            // filtering and clamps, including UVs outside this eye's image.
            double colorValue=clamp(cu*w-.5,0,w-1)*.125+clamp(dv*h-.5,0,h-1)*.75+eye*100;
            double ssrValue=clamp(su*rw-.5,0,rw-1)*.0625+clamp(dv*h-.5,0,h-1)*.5+eye*50;
            checkValue(values[36+x].z,colorValue,"color sample",.005);checkValue(values[36+x].w,ssrValue,"SSR sample",.005);++cases;
        }
    }
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<uint8_t> bytes(size);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&size);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    nlohmann::json report={{"passed",warnings==0},{"debugWarnings",warnings},{"cases",cases},{"independentOracle",true},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<report.dump(2);Check(!warnings,"no D3D warnings");return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
