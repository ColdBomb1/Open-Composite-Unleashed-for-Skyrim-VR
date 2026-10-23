// Standalone offline captured-shader replay. No production shader edits.
// cl /nologo /EHsc /O2 /std:c++17 AFWSkyHistoryReplay.cpp /link d3d11.lib d3dcompiler.lib dxgi.lib
#define main AFWUnusedRuntimeReplayMain
#include "AFWRuntimeReplay.cpp"
#undef main
#include <d3d11sdklayers.h>
#include <sstream>

struct ReplayResult { Dump color, motion, depth; };
struct Crop { unsigned x,y,w,h; };

ComPtr<ID3D11ComputeShader> ExactCompile(ID3D11Device* device,const std::string& shader) {
    ComPtr<ID3DBlob> code,error;ComPtr<ID3D11ComputeShader> result;
    HRESULT hr=D3DCompile(shader.data(),shader.size(),"ASWWarp",nullptr,nullptr,"CSMain","cs_5_0",
        D3DCOMPILE_PACK_MATRIX_ROW_MAJOR|D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());
    Check(hr);Check(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&result));return result;
}

std::string SkyCandidate(std::string shader) {
    ReplaceOne(shader,"    if(any(historyUV<0)||any(historyUV>=1)||expectedDepth<0||expectedDepth>1)return false;",
        "    const bool clearDepthSky = d == 1.0 && abs(expectedDepth - 1.0) <= 4.0 * 1.1920928955078125e-7;\n"
        "    if(d == 1.0 && !clearDepthSky)return false;\n"
        "    if(any(historyUV<0)||any(historyUV>=1)||expectedDepth<0||(expectedDepth>1&&!clearDepthSky))return false;");
    ReplaceOne(shader,"if(!isfinite(z)||z<0||z>1||abs(z-expectedDepth)>tolerance||!all(isfinite(c)))continue;",
        "if(!isfinite(z)||z<0||z>1||(clearDepthSky ? z != 1.0 : abs(z-expectedDepth)>tolerance)||!all(isfinite(c)))continue;");
    return shader;
}

Dump Blank(unsigned w,unsigned h,DXGI_FORMAT format,unsigned bpp,unsigned char fill=0) {
    return {{"AFWTEX1",1,36,w,h,unsigned(format),bpp,w*bpp},std::vector<char>(size_t(w)*h*bpp,char(fill))};
}
Dump Expand(const Dump& crop,Crop r,unsigned w,unsigned h,unsigned char fill=0) {
    if(crop.h.width!=r.w||crop.h.height!=r.h||r.x+r.w>w||r.y+r.h>h)throw std::runtime_error("Crop mismatch");
    auto full=Blank(w,h,DXGI_FORMAT(crop.h.format),crop.h.bpp,fill);
    for(unsigned y=0;y<r.h;++y)memcpy(full.bytes.data()+size_t(y+r.y)*full.h.rowBytes+r.x*full.h.bpp,
        crop.bytes.data()+size_t(y)*crop.h.rowBytes,crop.h.rowBytes);
    return full;
}
Dump Cropped(const Dump& full,Crop r) {
    auto crop=Blank(r.w,r.h,DXGI_FORMAT(full.h.format),full.h.bpp);
    for(unsigned y=0;y<r.h;++y)memcpy(crop.bytes.data()+size_t(y)*crop.h.rowBytes,
        full.bytes.data()+size_t(y+r.y)*full.h.rowBytes+r.x*full.h.bpp,crop.h.rowBytes);
    return crop;
}

ReplayResult Execute(ID3D11Device* device,ID3D11DeviceContext* ctx,ID3D11ComputeShader* shader,
    const std::array<float,128>& constants,const Dump& history,const Dump& historyDepth,
    const Dump& historyMask,const Dump& targetDepth,const Dump& targetMask) {
    const unsigned w=history.h.width,h=history.h.height;
    auto input=[&](const Dump& d){return Make(device,w,h,DXGI_FORMAT(d.h.format),&d);};
    auto colorIn=input(history),zIn=input(historyDepth),hm=input(historyMask),tz=input(targetDepth),tm=input(targetMask);
    auto zeros=Blank(w,h,DXGI_FORMAT_R32G32_FLOAT,8);auto mvIn=input(zeros);
    auto output=Make(device,w,h,DXGI_FORMAT_R8G8B8A8_UNORM),outputMV=Make(device,w,h,DXGI_FORMAT_R32G32_FLOAT),outputZ=Make(device,w,h,DXGI_FORMAT_R32_FLOAT);
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=512;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA init{constants.data(),0,0};ComPtr<ID3D11Buffer> buffer;Check(device->CreateBuffer(&bd,&init,&buffer));
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD=D3D11_FLOAT32_MAX;ComPtr<ID3D11SamplerState> sampler;Check(device->CreateSamplerState(&sd,&sampler));
    ID3D11ShaderResourceView* srv[13]{colorIn.srv.Get(),mvIn.srv.Get(),zIn.srv.Get(),colorIn.srv.Get(),mvIn.srv.Get(),mvIn.srv.Get(),
        colorIn.srv.Get(),zIn.srv.Get(),hm.srv.Get(),hm.srv.Get(),tm.srv.Get(),tz.srv.Get(),mvIn.srv.Get()};
    ID3D11UnorderedAccessView* uav[4]{output.uav.Get(),nullptr,outputMV.uav.Get(),outputZ.uav.Get()};
    auto* b=buffer.Get();auto* s=sampler.Get();ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetSamplers(0,1,&s);
    ctx->CSSetShaderResources(0,13,srv);ctx->CSSetUnorderedAccessViews(0,4,uav,nullptr);
    ctx->CSSetShader(shader,nullptr,0);ctx->Dispatch((w+7)/8,(h+7)/8,1);ctx->ClearState();
    return {Readback(device,ctx,output,4),Readback(device,ctx,outputMV,8),Readback(device,ctx,outputZ,4)};
}

float FloatAt(const Dump& d,size_t i) { float value;memcpy(&value,d.bytes.data()+i*4,4);return value; }
bool Accepted(const Dump& d,size_t i) {return static_cast<unsigned char>(d.bytes[i*4+3])==255;}

void Synthetic(ID3D11Device* device,ID3D11DeviceContext* ctx,ID3D11ComputeShader* original,ID3D11ComputeShader* candidate) {
    constexpr unsigned w=17,h=13;unsigned checks=0;
    struct Case {float dz,target,history;bool mask;bool expectedOriginal,expectedCandidate;};
    const Case cases[]{
        {0,1,1,false,true,true},{0x1p-22f,1,1,false,false,true},{-0x1p-22f,1,1,false,false,true},
        {0x1p-20f,1,1,false,false,false},{-0x1p-20f,1,1,false,false,false},
        {-.02f,1,.98f,false,true,false},
        {0x1p-22f,1,.99999988f,false,false,false},{0x1p-22f,1,1,true,false,false},
        {0,.5f,.5f,false,true,true},{0,.5f,.7f,false,false,false}};
    for(const auto& c:cases){
        std::array<float,128> cb{};cb[16]=w;cb[17]=h;cb[32]=w;cb[33]=h;cb[124]=cb[126]=cb[127]=1;
        for(unsigned i:{0u,5u,10u,15u})cb[52+i]=1;cb[52+14]=c.dz;
        auto color=Blank(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,4,255),hd=Blank(w,h,DXGI_FORMAT_R32_FLOAT,4),td=hd;
        auto hm=Blank(w,h,DXGI_FORMAT_R8_UINT,1,c.mask?255:0),tm=Blank(w,h,DXGI_FORMAT_R8_UINT,1);
        for(unsigned i=0;i<w*h;++i){memcpy(hd.bytes.data()+i*4,&c.history,4);memcpy(td.bytes.data()+i*4,&c.target,4);}
        auto a=Execute(device,ctx,original,cb,color,hd,hm,td,tm),b=Execute(device,ctx,candidate,cb,color,hd,hm,td,tm);
        for(unsigned y=1;y<h-1;++y)for(unsigned x=1;x<w-1;++x){auto i=y*w+x;++checks;
            if(Accepted(a.color,i)!=c.expectedOriginal||Accepted(b.color,i)!=c.expectedCandidate)throw std::runtime_error("Synthetic clear-depth contract failed");
            if(memcmp(a.motion.bytes.data()+i*8,b.motion.bytes.data()+i*8,8))throw std::runtime_error("Synthetic XY motion changed");}
    }
    std::cout<<"Synthetic PASS "<<checks<<" pixels: bounded sky, both rejection signs, masks, non-sky unchanged\n";
}

int main(int argc,char** argv)try {
    if(argc<3)throw std::runtime_error("AFWSkyHistoryReplay <capture-root> <output-directory> [--warp] [--provider <ASWProvider.cpp>]");
    const fs::path root=argv[1],out=argv[2];fs::create_directories(out);
    bool software=false;fs::path provider;
    for(int i=3;i<argc;++i){const std::string arg=argv[i];if(arg=="--warp")software=true;
        else if(arg=="--provider"&&i+1<argc)provider=argv[++i];else throw std::runtime_error("Unknown/missing argument");}
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,software?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> queue;Check(device.As(&queue));
    const auto text=Read(root/"sample-0-eye-0"/"warp-shader.bin");
    const auto candidateText=provider.empty()?SkyCandidate(text):Embedded(Read(provider),"s_warpShaderHLSL");
    auto original=ExactCompile(device.Get(),text),candidate=ExactCompile(device.Get(),candidateText);
    {std::ofstream shader(out/"compiled-candidate.hlsl");shader<<candidateText;}
    Synthetic(device.Get(),ctx.Get(),original.Get(),candidate.Get());
    std::ofstream report(out/"gpu-metrics.json");report<<"{\"device\":\""<<(software?"WARP":"hardware")<<"\",\"candidate_source\":\""
        <<(provider.empty()?"offline substitution":provider.generic_string())<<"\",\"native_world_goal\":false,\"samples\":[\n";
    {std::ofstream provenance(out/"preview-provenance.txt");provenance
        <<"partial-final-hypothesis = recorded after-native-hands + ONLY newly validated same-eye clear-depth history on fully recorded four-tap interior.\n"
        <<"NOT full stereo/native pipeline replay. NOT native world goal. Unchanged areas come from recorded final. Outside recorded source footprints UNKNOWN.\n"
        <<"original/candidate-after-history are GPU stage replays; only metrics interior is certified against captured source coverage.\n";}
    bool allOriginalExact=true;
    for(unsigned sample=0;sample<4;++sample){
        const auto name="sample-"+std::to_string(sample)+"-eye-"+std::to_string(sample%2);const auto dir=root/name;
        if(Read(dir/"warp-shader.bin")!=text)throw std::runtime_error("Different sample shaders");
        auto constants=Constants(dir/"warp-constants.bin");if(constants[126]!=1||constants[127]!=1)throw std::runtime_error("Not history-first");
        Crop r{};std::istringstream manifest(Read(dir/"manifest.txt"));std::string line;bool found=false;
        while(std::getline(manifest,line))if(line.rfind("plane=history-color ",0)==0){
            found=sscanf_s(line.c_str(),"plane=history-color x=%u y=%u width=%u height=%u",&r.x,&r.y,&r.w,&r.h)==4;break;}
        if(!found)throw std::runtime_error("Missing crop");
        const unsigned w=unsigned(constants[16]),h=unsigned(constants[17]);
        auto input=[&](const char* n,unsigned char fill=0){return Expand(Load(dir/(std::string(n)+".afw")),r,w,h,fill);};
        auto history=input("history-color"),hd=input("history-depth"),hm=input("history-mask",255),td=input("target-depth"),tm=input("target-mask",255);
        auto a=Execute(device.Get(),ctx.Get(),original.Get(),constants,history,hd,hm,td,tm);
        auto b=Execute(device.Get(),ctx.Get(),candidate.Get(),constants,history,hd,hm,td,tm);
        auto recorded=Load(dir/"after-history.afw"),partialFinal=Load(dir/"after-native-hands.afw");
        uint64_t interior=0,originalMismatch=0,alphaMismatch=0,sky=0,skyRejected=0,newSky=0,lost=0,geometryChanged=0,xyChanged=0,historyPreservedChanged=0;
        double maxXYDifference=0;
        for(unsigned y=0;y<r.h;++y)for(unsigned x=0;x<r.w;++x){
            const size_t i=size_t(y+r.y)*w+x+r.x,ci=size_t(y)*r.w+x;
            if(static_cast<unsigned char>(tm.bytes[i]))continue;
            float mv[2],newMV[2];memcpy(mv,a.motion.bytes.data()+i*8,8);memcpy(newMV,b.motion.bytes.data()+i*8,8);
            // Conservative extra one-texel margin ensures uncertain float rounding
            // at a tap boundary cannot make an unrecorded tap look recorded.
            const float px=((float(x+r.x)+.5f)/float(w)+mv[0])*float(w)-.5f;
            const float py=((float(y+r.y)+.5f)/float(h)+mv[1])*float(h)-.5f;
            if(!std::isfinite(px)||!std::isfinite(py)||px<r.x+1||py<r.y+1||px>=r.x+r.w-3||py>=r.y+r.h-3)continue;
            ++interior;const bool oldValid=Accepted(a.color,i),newValid=Accepted(b.color,i),isSky=FloatAt(td,i)==1;
            originalMismatch+=memcmp(a.color.bytes.data()+i*4,recorded.bytes.data()+ci*4,4)!=0;
            alphaMismatch+=oldValid!=Accepted(recorded,ci);
            sky+=isSky;skyRejected+=isSky&&!oldValid;newSky+=isSky&&!oldValid&&newValid;lost+=oldValid&&!newValid;
            if(isSky&&!oldValid&&newValid)memcpy(partialFinal.bytes.data()+ci*4,b.color.bytes.data()+i*4,4);
            geometryChanged+=!isSky&&memcmp(a.color.bytes.data()+i*4,b.color.bytes.data()+i*4,4)!=0;
            historyPreservedChanged+=oldValid&&memcmp(a.color.bytes.data()+i*4,b.color.bytes.data()+i*4,4)!=0;
            xyChanged+=memcmp(mv,newMV,8)!=0;
            maxXYDifference=std::max(maxXYDifference,double(std::max(std::abs(mv[0]-newMV[0])*w,std::abs(mv[1]-newMV[1])*h)));
        }
        const auto sampleOut=out/name;fs::create_directories(sampleOut);
        Save(sampleOut/"original-after-history.afw",Cropped(a.color,r));Save(sampleOut/"candidate-after-history.afw",Cropped(b.color,r));
        Preview(sampleOut/"original-after-history.bmp",Cropped(a.color,r));Preview(sampleOut/"candidate-after-history.bmp",Cropped(b.color,r));
        Save(sampleOut/"partial-final-hypothesis.afw",partialFinal);Preview(sampleOut/"partial-final-hypothesis.bmp",partialFinal);
        if(sample)report<<",\n";
        report<<"{\"sample\":\""<<name<<"\",\"crop_world_interior\":"<<interior<<",\"original_gpu_vs_capture_rgba_mismatches\":"<<originalMismatch
            <<",\"original_gpu_vs_capture_alpha_mismatches\":"<<alphaMismatch<<",\"sky_pixels\":"<<sky<<",\"original_rejected_sky\":"<<skyRejected
            <<",\"candidate_newly_accepted_sky\":"<<newSky<<",\"previously_accepted_lost\":"<<lost<<",\"non_sky_rgba_changed\":"<<geometryChanged
            <<",\"previously_accepted_rgba_changed\":"<<historyPreservedChanged<<",\"xy_motion_changed_pixels\":"<<xyChanged<<",\"max_xy_change_pixels\":"<<maxXYDifference<<"}";
        std::cout<<name<<" interior="<<interior<<" original/capture RGBA mismatch="<<originalMismatch<<" alpha="<<alphaMismatch<<" recovered sky="<<newSky
            <<" lost="<<lost<<" geometry changed="<<geometryChanged<<" XY changed="<<xyChanged<<'\n';
        allOriginalExact=allOriginalExact&&originalMismatch==0;
    }
    report<<"\n],\"original_replay_exact_on_compared_interiors\":"<<(allOriginalExact?"true":"false")<<"}\n";
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto* message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
        Check(queue->GetMessage(i,message,&n));if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(message->pDescription);}
    std::cout<<"D3D debug clean; outside recorded crop remains unknown.\n";return allOriginalExact?0:2;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
