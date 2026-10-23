// Replay complete full-eye captures through the actual three world stages.
// No native target-world oracle: target color is used only for exact native hands.
#define main AFWUnusedRuntimeReplayMain
#include "AFWRuntimeReplay.cpp"
#undef main
#include <d3d11sdklayers.h>
#include "../DrvOpenXR/AFWProjectionDepth.h"

ComPtr<ID3D11ComputeShader> EdgeCompile(ID3D11Device* dev,const std::string& text,const char* entry){
    ComPtr<ID3DBlob> code,error;ComPtr<ID3D11ComputeShader> shader;
    auto hr=D3DCompile(text.data(),text.size(),entry,nullptr,nullptr,entry,"cs_5_0",
        D3DCOMPILE_PACK_MATRIX_ROW_MAJOR|D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<char*>(error->GetBufferPointer());
    Check(hr);Check(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));return shader;
}
const char* diagnosis=R"(
RWTexture2D<float4> auditA:register(u4);
RWTexture2D<float4> auditB:register(u5);
RWTexture2D<float4> auditC:register(u6);
[numthreads(8,8,1)]void CSEdgeAudit(uint3 tid:SV_DispatchThreadID){
 if(any(tid.xy>=uint2(resolution)))return;
 uint2 p=tid.xy;float2 uv=(float2(p)+.5)/resolution,h;float4 c,other;
 bool valid=SampleValidatedNativeWorld(p,c,h), current=SampleCurrentWorldGap(p,other);
 float d=nativeHandsDepth[p],expected;float2 projected;
 bool projection=ProjectNativeHistory(uv,d,projected,expected);
 auditA[p]=float4(valid,current,NativeHistorySurfaceMoved(h),projection);
 auditB[p]=float4(projected,expected,d);
 int2 q=clamp(int2(h*resolution),int2(0,0),int2(resolution)-1);
 float a=farZ/(farZ-nearZ);float4 ray=mul(currentClipToClip,float4(uv.x*2-1,1-uv.y*2,a,1));
 auditC[p]=float4((historyMotionVectors[q]-cameraMotionVectors[q])*resolution,ray.z/ray.w-a,0);
}
)";
int main(int argc,char** argv)try{
    if(argc<3)throw std::runtime_error("capture-root output-dir [--provider provider.cpp] [--warp] [--diagnose]");
    fs::path root=argv[1],out=argv[2],provider;bool warpDevice=false,diagnose=false,projectionDepth=false;float historyBorder=-1;
    for(int i=3;i<argc;++i){std::string a=argv[i];if(a=="--warp")warpDevice=true;
        else if(a=="--diagnose")diagnose=true;else if(a=="--projection-depth")projectionDepth=true;else if(a=="--provider"&&i+1<argc)provider=argv[++i];
        else if(a=="--history-border"&&i+1<argc){historyBorder=std::stof(argv[++i]);if(!std::isfinite(historyBorder)||historyBorder<0)throw std::runtime_error("Invalid history border");}
        else throw std::runtime_error("Unknown option");}
    fs::create_directories(out);ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,warpDevice?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;Check(dev.As(&messages));
    const auto first=root/"sample-0-eye-0";
    const auto shader=provider.empty()?Read(first/"warp-shader.bin"):Embedded(Read(provider),"s_warpShaderHLSL");
    const auto stereo=provider.empty()?Read(first/"stereo-shader.bin"):Embedded(Read(provider),"s_stereoScatterShaderHLSL");
    auto historyCS=EdgeCompile(dev.Get(),shader,"CSMain"),handsCS=EdgeCompile(dev.Get(),shader,"CSNativeHands");
    auto depthCS=EdgeCompile(dev.Get(),stereo,"CSDepth"),colorCS=EdgeCompile(dev.Get(),stereo,"CSColor");
    ComPtr<ID3D11ComputeShader> auditCS;if(diagnose)auditCS=EdgeCompile(dev.Get(),shader+diagnosis,"CSEdgeAudit");
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD=D3D11_FLOAT32_MAX;ComPtr<ID3D11SamplerState> sampler;Check(dev->CreateSamplerState(&sd,&sampler));
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=512;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> cb;Check(dev->CreateBuffer(&bd,nullptr,&cb));
    std::ofstream report(out/"metrics.json");report<<"{\"baseline\":"<<(provider.empty()?"true":"false")<<",\"stages\":[";
    bool firstMetric=true,exact=true;
    for(unsigned n=0;n<4;++n){
        auto name="sample-"+std::to_string(n)+"-eye-"+std::to_string(n%2);auto dir=root/name,dest=out/name;fs::create_directories(dest);
        auto wc=Constants(dir/"warp-constants.bin"),sc=Constants(dir/"stereo-constants.bin");
        if(projectionDepth){
            if(provider.empty())throw std::runtime_error("Cannot modify baseline constants");
            auto current=Read(dir/"target-camera.bin"),history=Read(dir/"history-camera.bin");
            std::array<float,16> cv{},hv{};memcpy(cv.data(),current.data(),64);memcpy(hv.data(),history.data(),64);
            if(!afw_projection::InfiniteDepth(cv.data(),wc[40])||!afw_projection::InfiniteDepth(hv.data(),wc[41]))throw std::runtime_error("Invalid captured perspective camera");
            wc[47]=-1;
        }
        if(historyBorder>=0){
            if(provider.empty()||wc[47]>=-.5f)throw std::runtime_error("History border requires provider and game projection");
            wc[42]=historyBorder;wc[47]=-2;
        }
        if(wc[126]!=1||wc[127]!=1||sc[31]!=1)throw std::runtime_error("Unsupported pipeline flags");
        if(Read(dir/"warp-shader.bin")!=Read(first/"warp-shader.bin")||Read(dir/"stereo-shader.bin")!=Read(first/"stereo-shader.bin"))throw std::runtime_error("Shaders changed across samples");
        unsigned w=unsigned(wc[16]),h=unsigned(wc[17]);
        auto input=[&](const char* label){auto d=Load(dir/(std::string(label)+".afw"));if(d.h.width!=w||d.h.height!=h)throw std::runtime_error("not full grid");return Make(dev.Get(),w,h,DXGI_FORMAT(d.h.format),&d);};
        auto hc=input("history-color"),hd=input("history-depth"),hm=input("history-mask"),mv=input("history-motion"),cm=input("history-camera-motion");
        auto tc=input("target-color"),td=input("target-depth"),tm=input("target-mask"),tv=input("target-motion");
        auto oc=input("other-color"),od=input("other-depth"),om=input("other-mask");
        auto color=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM),motion=Make(dev.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT),depth=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT);
        auto atomic=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT);
        ID3D11ShaderResourceView* ws[13]{hc.srv.Get(),mv.srv.Get(),hd.srv.Get(),tc.srv.Get(),mv.srv.Get(),cm.srv.Get(),oc.srv.Get(),od.srv.Get(),hm.srv.Get(),om.srv.Get(),tm.srv.Get(),td.srv.Get(),tv.srv.Get()};
        ID3D11UnorderedAccessView* wu[4]{color.uav.Get(),nullptr,motion.uav.Get(),depth.uav.Get()};
        auto dispatch=[&](ID3D11ComputeShader* shader,const std::array<float,128>& c,ID3D11ShaderResourceView** s,unsigned ns,ID3D11UnorderedAccessView** u,unsigned nu){
            ctx->UpdateSubresource(cb.Get(),0,nullptr,c.data(),0,0);auto* b=cb.Get();auto* sam=sampler.Get();
            ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetSamplers(0,1,&sam);ctx->CSSetShaderResources(0,ns,s);ctx->CSSetUnorderedAccessViews(0,nu,u,nullptr);
            ctx->CSSetShader(shader,nullptr,0);ctx->Dispatch((w+7)/8,(h+7)/8,1);ctx->ClearState();};
        auto record=[&](const char* label,Texture& texture){
            auto d=Readback(dev.Get(),ctx.Get(),texture,4),captured=Load(dir/(std::string(label)+".afw"));
            uint64_t changed=0;for(size_t i=0;i<d.bytes.size();i+=4)changed+=memcmp(d.bytes.data()+i,captured.bytes.data()+i,4)!=0;
            exact=exact&&!changed;Save(dest/(std::string(label)+".afw"),d);
            if(!firstMetric)report<<",";firstMetric=false;report<<"{\"sample\":\""<<name<<"\",\"stage\":\""<<label<<"\",\"differentPixels\":"<<changed<<"}";
            std::cout<<name<<" "<<label<<" changed="<<changed<<'\n';};
        dispatch(historyCS.Get(),wc,ws,13,wu,4);record("after-history",color);
        const UINT empty[]{~0u,~0u,~0u,~0u};ctx->ClearUnorderedAccessViewUint(atomic.uav.Get(),empty);
        // Semantic-mask mode does not read opposite-eye motion, which wasn't captured.
        if(sc[38]!=2||sc[39]!=2||sc[29]!=0)throw std::runtime_error("uncaptured stereo input required");
        ID3D11ShaderResourceView* ss[10]{oc.srv.Get(),od.srv.Get(),depth.srv.Get(),nullptr,nullptr,mv.srv.Get(),cm.srv.Get(),hd.srv.Get(),om.srv.Get(),hm.srv.Get()};
        ID3D11UnorderedAccessView* su[3]{color.uav.Get(),atomic.uav.Get(),nullptr};
        dispatch(depthCS.Get(),sc,ss,10,su,3);dispatch(colorCS.Get(),sc,ss,10,su,3);record("after-stereo",color);
        dispatch(handsCS.Get(),wc,ws,13,wu,4);record("after-native-hands",color);record("output-motion",motion);record("output-depth",depth);
        if(diagnose){
            auto a=Make(dev.Get(),w,h,DXGI_FORMAT_R32G32B32A32_FLOAT),b=Make(dev.Get(),w,h,DXGI_FORMAT_R32G32B32A32_FLOAT),c=Make(dev.Get(),w,h,DXGI_FORMAT_R32G32B32A32_FLOAT);
            ID3D11UnorderedAccessView* du[7]{nullptr,nullptr,nullptr,nullptr,a.uav.Get(),b.uav.Get(),c.uav.Get()};
            dispatch(auditCS.Get(),wc,ws,13,du,7);
            Save(dest/"audit-a.afw",Readback(dev.Get(),ctx.Get(),a,16));Save(dest/"audit-b.afw",Readback(dev.Get(),ctx.Get(),b,16));Save(dest/"audit-c.afw",Readback(dev.Get(),ctx.Get(),c,16));
        }
    }
    unsigned existingFormatWarnings=0;
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());Check(messages->GetMessage(i,m,&size));
        const std::string description=m->pDescription;
        // Production's float4 UAV declaration on RGBA8_UNORM emits this known
        // validation warning. Retain its count; never suppress other warnings.
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING&&description.find("(FLOAT)")!=std::string::npos&&
            description.find("(UNORM)")!=std::string::npos&&description.find("slot 0")!=std::string::npos){++existingFormatWarnings;continue;}
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);}
    report<<"],\"exact\":"<<(exact?"true":"false")<<",\"existingFloatUnormWarnings\":"<<existingFormatWarnings<<"}\n";
    std::cout<<"Existing production FLOAT/UNORM warnings: "<<existingFormatWarnings<<'\n';
    if(provider.empty()&&!exact)throw std::runtime_error("Baseline replay differs from live capture");
    std::cout<<"PASS full-eye GPU replay\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
