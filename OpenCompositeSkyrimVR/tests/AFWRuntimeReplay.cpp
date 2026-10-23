// Replay the runtime AFW shaders without the legacy experiment-injection path.
// cl /nologo /EHsc /O2 /std:c++17 AFWRuntimeReplay.cpp /link d3d11.lib d3dcompiler.lib dxgi.lib
// AFWRuntimeReplay <capture> <output-directory> [ASWProvider.cpp] [flags]
// Flags: --point-world (old color scatter), --no-gather, --no-diagnostics.
// --no-world-scatter / --no-body-resolve: isolate existing layers (not fixes).
// --coherent-depth: offline-only test of depth written by the final color owner.
// --camera-metadata <matrix.bin>: camera-only world MV audit, NOT dynamic-object MVs.
// --camera-metadata-projective: equivalent precomposed UV/depth projection.
// --world-plane-depth: offline perspective-correct depth; body depth is preserved.
// --repair-world-test: provisional depth-only visibility repair, NOT a runtime fix.
// --validate-history-player-test: offline current-eye validation of base player ownership.
// --history-player-unknown-only: ablation leaving visible player samples to the current body pass.
// AFWRuntimeReplay --synthetic-composite-test <ASWProvider.cpp>
// AFWRuntimeReplay --synthetic-world-test <ASWProvider.cpp>
// Native target data is used only for scoring, never bound to any shader.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
struct Header { char magic[8]; uint32_t version, headerBytes, width, height, format, bpp, rowBytes; };
static_assert(sizeof(Header) == 36);
struct Dump { Header h{}; std::vector<char> bytes; };
void Check(HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("D3D failure: " + std::to_string(hr)); }
std::string Read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("Cannot read " + p.string());
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}
Dump Load(const fs::path& p) {
    auto data = Read(p); Dump d;
    if (data.size() < sizeof(Header)) throw std::runtime_error("Short header");
    memcpy(&d.h, data.data(), sizeof(Header));
    if (memcmp(d.h.magic, "AFWTEX1", 7) || d.h.version != 1 || d.h.headerBytes < sizeof(Header)
        || d.h.rowBytes != d.h.width * d.h.bpp
        || data.size() != d.h.headerBytes + size_t(d.h.rowBytes) * d.h.height)
        throw std::runtime_error("Invalid texture: " + p.string());
    d.bytes.assign(data.begin() + d.h.headerBytes, data.end()); return d;
}
std::array<float,128> Constants(const fs::path& p) {
    auto bytes = Read(p); std::array<float,128> c{};
    if (bytes.size() != 496 && bytes.size() != sizeof(c))
        throw std::runtime_error("Expected legacy 496 or player-routing 512-byte constants: " + p.string());
    memcpy(c.data(), bytes.data(), bytes.size()); return c;
}
fs::path CaptureFile(const fs::path& dir, const char* name) {
    if (fs::exists(dir / name)) return dir / name;
    return dir.parent_path() / name; // Transition snapshots share the parent shaders.
}
std::string Embedded(const std::string& cpp, const char* symbol) {
    size_t p = cpp.find(std::string("static const char* ") + symbol + " =");
    if (p == std::string::npos) throw std::runtime_error("Missing shader symbol");
    std::string result;
    for (;;) {
        p = cpp.find("R\"(", p);
        if (p == std::string::npos) throw std::runtime_error("Missing raw string");
        size_t end = cpp.find(")\"", p + 3);
        if (end == std::string::npos) throw std::runtime_error("Unterminated shader");
        result += cpp.substr(p + 3, end - p - 3);
        p = cpp.find_first_not_of(" \t\r\n", end + 2);
        if (cpp[p] == ';') return result;
    }
}
void ReplaceOne(std::string& text,const std::string& from,const std::string& to) {
    auto p=text.find(from);
    if(p==std::string::npos || text.find(from,p+from.size())!=std::string::npos)
        throw std::runtime_error("Experiment anchor absent or ambiguous: " + from);
    text.replace(p,from.size(),to);
}
std::string WorldPlaneDepth(std::string shader,bool supportedOnly=false) {
    shader="RWTexture2D<float> finalDepthTest : register(u4);\n"+shader;
    // Restore the untouched base metadata wherever the unchanged body overlay
    // later wins; the experiment is restricted to the world layer.
    ReplaceOne(shader,"sourceTextureUV, 0);", "sourceTextureUV, 0);\n    finalDepthTest[tid.xy] = stableTargetDepth[tid.xy];");
    ReplaceOne(shader,"float4 colorSum = 0;", "float4 colorSum = 0; float inverseDepthTest[4] = {0,0,0,0}; uint planeSupportTest = 0;");
    ReplaceOne(shader,"colorSum += sampleColor * weight;", "colorSum += sampleColor * weight; inverseDepthTest[y*2+x] = rcp(sampleDepth); planeSupportTest |= 1u << (y*2+x);");
    std::string resolve=R"(
    float resolvedDepthTest=targetDepth;
    bool supportedDepthTest=false;
    // Inverse depth is affine across a projected planar surface. Fit its local
    // tangent only when all four taps belong to the existing accepted layer.
    // No threshold is tuned against native target data.
    if(planeSupportTest==15u && all(basePixel>=0) && all(basePixel+1<int2(resolution))) {
        float w00=inverseDepthTest[0],w10=inverseDepthTest[1];
        float w01=inverseDepthTest[2],w11=inverseDepthTest[3];
        float inverseZ=lerp(lerp(w00,w10,fraction.x),lerp(w01,w11,fraction.x),fraction.y);
        float2 gradient=float2(lerp(w10-w00,w11-w01,fraction.y),
                              lerp(w01-w00,w11-w10,fraction.x));
        gradient*=resolution*(1.0-2.0*sourceFlip);
        float2 fovSpan=float2(sourceFovTanRight-sourceFovTanLeft,sourceFovTanDown-sourceFovTanUp);
        float2 slope=gradient/fovSpan;
        float3 plane=float3(slope,-inverseZ+dot(gradient,sourceUV)+
                            dot(slope,float2(sourceFovTanLeft,sourceFovTanUp)));
        float3 origin=-mul(transpose((float3x3)poseDeltaMatrix),translation);
        float3 direction=mul(transpose((float3x3)poseDeltaMatrix),targetPosition/targetDepth);
        float denominator=dot(plane,direction);
        if(abs(denominator)>0.000001) {
            float intersection=(1.0-dot(plane,origin))/denominator;
            float solvedSourceDepth=-(origin+direction*intersection).z;
            if(isfinite(intersection) && intersection>0.001 && solvedSourceDepth>0.001 &&
                abs(solvedSourceDepth-sourceLinearDepth)<=0.01*sourceLinearDepth) {
                resolvedDepthTest=intersection;
                supportedDepthTest=true;
            }
        }
    }
    finalDepthTest[tid.xy]=saturate((farZ-nearZ*farZ/max(resolvedDepthTest/max(depthScale,0.000001),0.000001))/(farZ-nearZ));
)";
    if(supportedOnly)ReplaceOne(resolve,"    finalDepthTest[tid.xy]=", "    if(supportedDepthTest) finalDepthTest[tid.xy]=");
    const std::string color="output[tid.xy] = weightSum > 0.00001 ? colorSum / weightSum : bestColor;";
    ReplaceOne(shader,color,color+resolve);
    return shader;
}
struct Texture {
    ComPtr<ID3D11Texture2D> tex; ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
};
Texture Make(ID3D11Device* dev, uint32_t w, uint32_t h, DXGI_FORMAT fmt, const Dump* data=nullptr) {
    Texture t; D3D11_TEXTURE2D_DESC d{}; d.Width=w; d.Height=h; d.MipLevels=1;
    d.ArraySize=1; d.Format=fmt; d.SampleDesc.Count=1;
    d.BindFlags=D3D11_BIND_SHADER_RESOURCE | (data ? 0 : D3D11_BIND_UNORDERED_ACCESS);
    D3D11_SUBRESOURCE_DATA init{};
    if (data) { init.pSysMem=data->bytes.data(); init.SysMemPitch=data->h.rowBytes; }
    Check(dev->CreateTexture2D(&d, data ? &init : nullptr, &t.tex));
    Check(dev->CreateShaderResourceView(t.tex.Get(), nullptr, &t.srv));
    if (!data) Check(dev->CreateUnorderedAccessView(t.tex.Get(), nullptr, &t.uav));
    return t;
}
Texture Input(ID3D11Device* dev, const fs::path& dir, const char* stem) {
    const auto p=dir/(std::string(stem)+".afwtex");
    if (!fs::exists(p)) return {};
    auto d=Load(p); return Make(dev,d.h.width,d.h.height,DXGI_FORMAT(d.h.format),&d);
}
ComPtr<ID3D11ComputeShader> Compile(ID3D11Device* dev,const std::string& text,const char* entry) {
    ComPtr<ID3DBlob> blob,error; ComPtr<ID3D11ComputeShader> shader;
    auto hr=D3DCompile(text.data(),text.size(),entry,nullptr,nullptr,entry,"cs_5_0",
        D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&error);
    if (FAILED(hr) && error) std::cerr << static_cast<char*>(error->GetBufferPointer());
    Check(hr); Check(dev->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
    return shader;
}
Dump Readback(ID3D11Device* dev,ID3D11DeviceContext* ctx,Texture& t,uint32_t bpp) {
    D3D11_TEXTURE2D_DESC d{};t.tex->GetDesc(&d);d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;
    d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;Check(dev->CreateTexture2D(&d,nullptr,&staging));
    ctx->CopyResource(staging.Get(),t.tex.Get());D3D11_MAPPED_SUBRESOURCE map{};
    Check(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
    Dump result{{"AFWTEX1",1,36,d.Width,d.Height,uint32_t(d.Format),bpp,d.Width*bpp},{}};
    result.bytes.resize(size_t(result.h.rowBytes)*d.Height);
    for(uint32_t y=0;y<d.Height;y++) memcpy(result.bytes.data()+size_t(y)*result.h.rowBytes,
        static_cast<char*>(map.pData)+size_t(y)*map.RowPitch,result.h.rowBytes);
    ctx->Unmap(staging.Get(),0);return result;
}
void Save(const fs::path& p,const Dump& d) {
    std::ofstream f(p,std::ios::binary);f.write(reinterpret_cast<const char*>(&d.h),sizeof(d.h));
    f.write(d.bytes.data(),d.bytes.size());if(!f)throw std::runtime_error("Save failed");
}
double RGBMAE(const Dump& a,const Dump& b) {
    if(a.h.width!=b.h.width||a.h.height!=b.h.height||a.h.bpp!=4||b.h.bpp!=4)
        throw std::runtime_error("Score dimension mismatch");
    double sum=0;size_t count=0;
    for(size_t p=0;p<a.bytes.size();p+=4)for(int c=0;c<3;c++){
        sum+=std::abs(int(uint8_t(a.bytes[p+c]))-int(uint8_t(b.bytes[p+c])));count++;
    }return sum/count;
}
void Preview(const fs::path& p,const Dump& d) {
    BITMAPFILEHEADER file{}; BITMAPINFOHEADER info{};
    file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(info);
    file.bfSize=file.bfOffBits+uint32_t(d.bytes.size());
    info.biSize=sizeof(info);info.biWidth=d.h.width;info.biHeight=-int(d.h.height);
    info.biPlanes=1;info.biBitCount=32;info.biCompression=BI_RGB;
    auto bgra=d.bytes;for(size_t i=0;i<bgra.size();i+=4)std::swap(bgra[i],bgra[i+2]);
    std::ofstream f(p,std::ios::binary);f.write((char*)&file,sizeof(file));f.write((char*)&info,sizeof(info));
    f.write(bgra.data(),bgra.size());if(!f)throw std::runtime_error("Preview save failed");
}
int SyntheticWorldTest(const fs::path& provider,bool planeTest=false) {
    // A plane translated by 1/16 pixel per frame has a closed-form reference.
    // This checks subpixel tracking, not game motion, DLSS or real hand masks.
    auto shader=Embedded(Read(provider),"s_stereoScatterShaderHLSL");
    if(planeTest)shader=WorldPlaneDepth(shader);
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    auto depthCS=Compile(dev.Get(),shader,"CSDepth"),colorCS=Compile(dev.Get(),shader,"CSColor");
    constexpr uint32_t w=64,h=32;
    Dump colors{{"AFWTEX1",1,36,w,h,28,4,w*4},std::vector<char>(w*h*4)};
    Dump depths{{"AFWTEX1",1,36,w,h,41,4,w*4},std::vector<char>(w*h*4)};
    const float planeDepth=10,nearZ=.1f,farZ=100;
    const float raw=(farZ-nearZ*farZ/planeDepth)/(farZ-nearZ);
    for(uint32_t y=0;y<h;y++)for(uint32_t x=0;x<w;x++){
        const auto p=(y*w+x)*4;
        colors.bytes[p]=colors.bytes[p+1]=colors.bytes[p+2]=char(x*4);colors.bytes[p+3]=char(255);
        float sampleRaw=raw;
        if(planeTest){
            // Plane: .003*x + .012*y - .1*z = 1 in negative-Z source view.
            const double rayX=-1+2*(x+.5)/w,rayY=1-2*(y+.5)/h;
            const double sampleZ=1/(.1+.003*rayX+.012*rayY);
            sampleRaw=float((farZ-nearZ*farZ/sampleZ)/(farZ-nearZ));
        }
        memcpy(depths.bytes.data()+p,&sampleRaw,4);
    }
    auto source=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,&colors);
    auto depth=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT,&depths);
    auto color=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM);
    auto z=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT);
    auto ownership=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT);
    auto finalDepth=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT);
    std::array<float,128> c{};c[0]=c[5]=c[10]=c[15]=1;c[16]=w;c[17]=h;
    c[18]=nearZ;c[19]=farZ;c[20]=c[24]=-1;c[21]=c[25]=1;
    c[22]=c[26]=1;c[23]=c[27]=-1;c[28]=1;c[32]=w;c[33]=h;
    ComPtr<ID3D11Buffer> cb;D3D11_BUFFER_DESC desc{};desc.ByteWidth=sizeof(c);desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    Check(dev->CreateBuffer(&desc,nullptr,&cb));ID3D11Buffer* cp=cb.Get();ctx->CSSetConstantBuffers(0,1,&cp);
    ID3D11ShaderResourceView* srvs[]={source.srv.Get(),depth.srv.Get(),depth.srv.Get()};
    ID3D11UnorderedAccessView* uavs[]={color.uav.Get(),z.uav.Get(),ownership.uav.Get(),nullptr,finalDepth.uav.Get()};
    ctx->CSSetShaderResources(0,3,srvs);ctx->CSSetUnorderedAccessViews(0,5,uavs,nullptr);
    double maxError=0,maxStep=0,maxDepthError=0,maxRoundedDepthError=0;int previous=-1;
    for(int step=0;step<=16;step++){
        const float shift=float(step)/16;
        c[3]=shift*(2*planeDepth/w);
        ctx->UpdateSubresource(cb.Get(),0,nullptr,c.data(),0,0);
        const UINT empty[4]={~0u,~0u,~0u,~0u};ctx->ClearUnorderedAccessViewUint(z.uav.Get(),empty);
        ctx->CSSetShader(depthCS.Get(),nullptr,0);ctx->Dispatch(w/8,h/8,1);
        ctx->CSSetShader(colorCS.Get(),nullptr,0);ctx->Dispatch(w/8,h/8,1);
        if(planeTest){
            auto corrected=Readback(dev.Get(),ctx.Get(),finalDepth,4),rounded=Readback(dev.Get(),ctx.Get(),z,4);
            for(uint32_t y=3;y<h-3;y++)for(uint32_t x=3;x<w-3;x++){
                const double rx=-1+2*(x+.5)/w,ry=1-2*(y+.5)/h;
                const double expectedZ=(1+.003*c[3])/(.1+.003*rx+.012*ry);
                const double expectedRaw=(farZ-nearZ*farZ/expectedZ)/(farZ-nearZ);
                float actual=0,roundedZ=0;memcpy(&actual,corrected.bytes.data()+4*(y*w+x),4);memcpy(&roundedZ,rounded.bytes.data()+4*(y*w+x),4);
                const double roundedRaw=(farZ-nearZ*farZ/roundedZ)/(farZ-nearZ);
                maxDepthError=std::max(maxDepthError,std::abs(actual-expectedRaw));
                maxRoundedDepthError=std::max(maxRoundedDepthError,std::abs(roundedRaw-expectedRaw));
            }
            continue;
        }
        auto result=Readback(dev.Get(),ctx.Get(),color,4);
        const int value=uint8_t(result.bytes[((h/2)*w+w/2)*4]);
        const double expected=4*(w/2-shift);
        maxError=std::max(maxError,std::abs(value-expected));
        if(previous>=0)maxStep=std::max(maxStep,double(std::abs(value-previous)));
        previous=value;
    }
    if(planeTest){
        std::cout<<"Slanted plane max raw-depth error: rounded "<<maxRoundedDepthError<<", reconstructed "<<maxDepthError<<"\n";
        if(maxDepthError>0.000002||maxDepthError>=maxRoundedDepthError)throw std::runtime_error("Slanted-plane depth regression");
        return 0;
    }
    std::cout<<"Synthetic plane: max reference error "<<maxError<<"/255, largest 1/16-pixel step "<<maxStep<<"/255\n";
    if(maxError>1.0 || maxStep>1.0)throw std::runtime_error("Subpixel plane regression");
    return 0;
}
#include "AFWPlayerRoutingTests.h"
#include "AFWCompositeRepairTests.h"
#include "AFWHistoryPlayerExperiment.h"
int main(int argc,char** argv) try {
    if(argc==3&&std::string(argv[1])=="--synthetic-history-player-test")return SyntheticHistoryPlayerTest(argv[2]);
    if(argc==3&&std::string(argv[1])=="--synthetic-composite-test")return SyntheticCompositeRepairTest(argv[2]);
    if(argc==3&&std::string(argv[1])=="--synthetic-player-test")return SyntheticPlayerRoutingTest(argv[2]);
    if(argc==3&&std::string(argv[1])=="--synthetic-world-test")return SyntheticWorldTest(argv[2]);
    if(argc==3&&std::string(argv[1])=="--synthetic-world-plane-test")return SyntheticWorldTest(argv[2],true);
    if(argc<3)throw std::runtime_error("Usage: AFWRuntimeReplay capture output-dir [ASWProvider.cpp] [--point-world] [--no-gather] [--no-world-scatter] [--no-body-resolve] [--no-diagnostics]");
    SetPriorityClass(GetCurrentProcess(),BELOW_NORMAL_PRIORITY_CLASS);
    fs::path dir=argv[1],out=argv[2];fs::create_directories(out);
    auto wc=Constants(dir/"warp_constants.bin");auto sc=wc,bc=wc;
    const bool capturedStereo=fs::exists(dir/"stereo_world_constants.bin");
    if(capturedStereo){sc=Constants(dir/"stereo_world_constants.bin");bc=Constants(dir/"stereo_body_constants.bin");}
    else{
        sc.fill(0);std::copy(wc.begin()+100,wc.begin()+116,sc.begin());
        std::copy(wc.begin()+16,wc.begin()+24,sc.begin()+16);
        std::copy(wc.begin()+116,wc.begin()+120,sc.begin()+24);
        sc[28]=wc[28];sc[30]=1;sc[32]=wc[32];sc[33]=wc[33];sc[35]=wc[121];sc[37]=wc[35];
        sc[38]=sc[39]=1;bc=sc;std::copy(wc.begin()+84,wc.begin()+100,bc.begin());
        std::cout<<"Stereo constants reconstructed from captured transforms (body motion assumed active).\n";
    }
    sc[29]=bc[29]=1; // Ownership is always recorded for offline scoring.
    const auto recordedStereoFile=CaptureFile(dir,"stereo_shader.hlsl");
    const auto recordedStereo=fs::exists(recordedStereoFile)?Read(recordedStereoFile):std::string();
    const bool legacyBodyFlags=recordedStereo.find("sourceFirstPersonMask") == std::string::npos;
    bool bodyActive=capturedStereo && legacyBodyFlags ? sc[39]>1.5f : sc[30]>.5f;
    std::string warp,stereo;
    if(argc>3 && std::string(argv[3]).rfind("--",0)!=0){
        auto cpp=Read(argv[3]);warp=Embedded(cpp,"s_warpShaderHLSL");stereo=Embedded(cpp,"s_stereoScatterShaderHLSL");
    }else{warp=Read(CaptureFile(dir,"warp_shader.hlsl"));stereo=recordedStereo;}
    warp.erase(std::remove(warp.begin(),warp.end(),'\r'),warp.end());
    stereo.erase(std::remove(stereo.begin(),stereo.end(),'\r'),stereo.end());
    if(stereo.empty())throw std::runtime_error("Capture has no stereo shader: supply ASWProvider.cpp for an explicitly reconstructed replay");
    const bool maskShader=stereo.find("sourceFirstPersonMask") != std::string::npos;
    if (capturedStereo && legacyBodyFlags && maskShader) {
        sc[30]=bc[30]=bodyActive?1.0f:0.0f;
        sc[39]=bc[39]=std::min(sc[39],1.0f);
        std::cout<<"Legacy flags migrated; using recorded MV fallback, NOT exact hand masks.\n";
    }
    wc[31]=0; // Never permit an oracle/debug-color mode.
    fs::path cameraMatrixFile;
    bool directCameraProjection=false;
    for(int i=3;i<argc;i++)if(std::string(argv[i])=="--camera-metadata-projective")directCameraProjection=true;
    for(int i=3;i<argc;i++)if(std::string(argv[i])=="--camera-metadata") {
        if(i+1>=argc)throw std::runtime_error("--camera-metadata requires an exported 4x4 matrix");
        cameraMatrixFile=argv[++i];
    }
    if(!cameraMatrixFile.empty())for(int i=3;i<argc;i++)if(std::string(argv[i])=="--no-diagnostics")
        throw std::runtime_error("Camera metadata audit requires ownership diagnostics to preserve body pixels");
    if(directCameraProjection&&cameraMatrixFile.empty())throw std::runtime_error("Projective camera mode requires --camera-metadata matrix.bin");
    for(int i=3;i<argc;i++)if(std::string(argv[i])=="--no-gather")wc[122]=0;
    for(int i=3;i<argc;i++)if(std::string(argv[i])=="--no-diagnostics")sc[29]=bc[29]=0;
    bool worldPlaneDepth=false,worldPlaneSupportedOnly=false,coherentDepth=false;
    bool skipWorld=false,skipBody=false;
    for(int i=3;i<argc;i++){
        skipWorld|=std::string(argv[i])=="--no-world-scatter";
        skipBody|=std::string(argv[i])=="--no-body-resolve";
        worldPlaneSupportedOnly|=std::string(argv[i])=="--world-plane-depth-supported";
        worldPlaneDepth|=std::string(argv[i])=="--world-plane-depth"||std::string(argv[i])=="--world-plane-depth-supported";
        coherentDepth|=std::string(argv[i])=="--coherent-depth"||std::string(argv[i])=="--coherent-depth-refine";
    }
    if(worldPlaneDepth&&coherentDepth)throw std::runtime_error("Choose one depth experiment at a time");
    if(worldPlaneDepth)stereo=WorldPlaneDepth(stereo,worldPlaneSupportedOnly);
    bool worldRepairTest=false;
    for(int i=3;i<argc;i++)worldRepairTest|=std::string(argv[i])=="--repair-world-test";
    if(worldRepairTest)for(int i=3;i<argc;i++)if(std::string(argv[i])=="--point-world")
        throw std::runtime_error("Do not combine --repair-world-test with the world-color rewrite --point-world");
    if(worldRepairTest)stereo=WorldRepairExperiment(stereo);
    bool historyPlayerTest=false, historyUnknownOnly=false;
    for(int i=3;i<argc;i++) {
        historyUnknownOnly|=std::string(argv[i])=="--history-player-unknown-only";
        historyPlayerTest|=std::string(argv[i])=="--validate-history-player-test"
            || std::string(argv[i])=="--history-player-unknown-only";
    }
    if(historyPlayerTest)HistoryPlayerExperiment(warp,stereo,historyUnknownOnly);
    for(int i=3;i<argc;i++)if(std::string(argv[i])=="--coherent-depth" || std::string(argv[i])=="--coherent-depth-refine") {
        // Tests only: stableTargetDepth reads an independent snapshot, while
        // this UAV receives final target-view depth at the exact color writes.
        // Never use the target oracle as reconstruction input.
        stereo="RWTexture2D<float> finalDepthTest : register(u4);\n"+stereo;
        const std::string rawDepth="saturate((farZ - nearZ * farZ / max(targetDepth / max(depthScale,0.000001),0.000001)) / (farZ-nearZ))";
        // Write after BOTH semantic-mask and legacy body color paths, not
        // only inside the legacy SampleLevel branch. Do not write on a rejected
        // semantic gather (its color remains owned by the earlier stage).
        ReplaceOne(stereo,"    if (edgeFadeWidth > 0.5)\n        InterlockedOr(ownershipMask[tid.xy], 8u);",
            "    finalDepthTest[tid.xy] = "+rawDepth+";\n    if (edgeFadeWidth > 0.5)\n        InterlockedOr(ownershipMask[tid.xy], 8u);");
        const std::string worldColor="output[tid.xy] = weightSum > 0.00001 ? colorSum / weightSum : bestColor;";
        const bool pointWorldColor=stereo.find("output[targetPixel] = sourceColor[tid.xy];")!=std::string::npos;
        if(pointWorldColor && std::string(argv[i])=="--coherent-depth-refine")
            throw std::runtime_error("Depth refinement needs a filtered world gather, not the recorded point scatter");
        if(std::string(argv[i])=="--coherent-depth-refine") {
            ReplaceOne(stereo,"float4 colorSum = 0;", "float4 colorSum = 0; float depthSumTest = 0; float bestDepthTest = 0;");
            ReplaceOne(stereo,"bestColor = sampleColor;", "bestColor = sampleColor; bestDepthTest = sampleDepth;");
            ReplaceOne(stereo,"colorSum += sampleColor * weight;", "colorSum += sampleColor * weight; depthSumTest += sampleDepth * weight;");
            const std::string refine=R"(
    float refinedSourceDepth = weightSum > 0.00001 ? depthSumTest / weightSum : bestDepthTest;
    float3 refinedSourcePosition = float3(
        lerp(sourceFovTanLeft, sourceFovTanRight, sourceUV.x) * refinedSourceDepth,
        lerp(sourceFovTanUp, sourceFovTanDown, sourceUV.y) * refinedSourceDepth,
        -refinedSourceDepth);
    targetDepth = -mul(poseDeltaMatrix, float4(refinedSourcePosition,1)).z;
)";
            ReplaceOne(stereo,worldColor,refine+worldColor);
        }
        if(pointWorldColor)ReplaceOne(stereo,"output[targetPixel] = sourceColor[tid.xy];",
            "output[targetPixel] = sourceColor[tid.xy];\n        finalDepthTest[targetPixel] = "+rawDepth+";");
        else ReplaceOne(stereo,worldColor,worldColor+"\n    finalDepthTest[tid.xy] = "+rawDepth+";");
    }
    // Controlled ablation: original source-centered world color pass. All
    // depth/body code and inputs remain identical to the selected shader.
    for(int i=3;i<argc;i++)if(std::string(argv[i])=="--point-world") {
        auto start=stereo.find("void CSColor(");
        if(start==std::string::npos)throw std::runtime_error("No world color entry");
        auto end=stereo.find('{',start);int braces=1;
        while(braces&&++end<stereo.size()){if(stereo[end]=='{')braces++;if(stereo[end]=='}')braces--;}
        stereo.replace(start,end+1-start,R"(void CSColor(uint3 tid : SV_DispatchThreadID) {
    if(tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y) return;
    int2 targetPixel; float targetDepth, rawDepth;
    if(!ProjectSource(tid.xy,targetPixel,targetDepth,rawDepth)) return;
    if(atomicTargetDepth[targetPixel] == asuint(max(targetDepth,0.001))) {
        output[targetPixel]=sourceColor[tid.xy];
        if(edgeFadeWidth>.5) InterlockedOr(ownershipMask[targetPixel],2u);
    }
})");
    }
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    auto warpCS=Compile(dev.Get(),warp,"CSMain");auto depthCS=Compile(dev.Get(),stereo,"CSDepth");
    auto colorCS=Compile(dev.Get(),stereo,"CSColor");auto bodyDepthCS=Compile(dev.Get(),stereo,"CSBodyDepth");
    auto bodyCS=Compile(dev.Get(),stereo,"CSBodyResolve");
    ComPtr<ID3D11ComputeShader> cameraMetadataCS;
    ComPtr<ID3D11Buffer> cameraMetadataCB;
    if(!cameraMatrixFile.empty()) {
        if(wc[35]>.5f||wc[37]>.5f)throw std::runtime_error("Camera audit does not support flipped target textures");
        auto bytes=Read(cameraMatrixFile);std::array<float,28> constants{};
        if(bytes.size()!=16*sizeof(float))throw std::runtime_error("Expected 64-byte camera matrix");
        memcpy(constants.data(),bytes.data(),bytes.size());
        std::copy(wc.begin()+16,wc.begin()+24,constants.begin()+16);
        std::copy(wc.begin()+24,wc.begin()+28,constants.begin()+24);
        for(float value:constants)if(!std::isfinite(value))throw std::runtime_error("Nonfinite camera metadata constants");
        if(constants[12]!=0||constants[13]!=0||constants[14]!=0||constants[15]!=1)
            throw std::runtime_error("Expected positive-Z affine-view camera mapping");
        if(directCameraProjection) {
            // Compose ray reconstruction, inverse depth and previous projection
            // on the CPU. This is algebraically identical, with no per-pixel
            // world position or linear-depth division and no new scene inputs.
            double rows[3][4]{};
            for(int i=0;i<3;i++){
                const double tx=constants[i*4+3];
                rows[i][0]=constants[i*4]*(double(wc[21])-wc[20]);
                rows[i][1]=constants[i*4+1]*(double(wc[23])-wc[22]);
                rows[i][2]=tx*(1.0/wc[19]-1.0/wc[18]);
                rows[i][3]=constants[i*4]*double(wc[20])+constants[i*4+1]*double(wc[22])+constants[i*4+2]+tx/wc[18];
            }
            for(int j=0;j<4;j++){
                constants[j]=float((rows[0][j]-wc[24]*rows[2][j])/(double(wc[25])-wc[24]));
                constants[4+j]=float((rows[1][j]-wc[26]*rows[2][j])/(double(wc[27])-wc[26]));
                constants[8+j]=float(rows[2][j]);
            }
        }
        std::string shader=R"(
Texture2D<float> finalDepth : register(t0);
Texture2D<uint> finalOwner : register(t1);
RWTexture2D<float2> finalMotion : register(u0);
cbuffer CameraMetadata : register(b0) {
    row_major float4x4 cameraMap;
    float2 resolution; float nearZ; float farZ;
    float4 currentFov; float4 previousFov;
};
[numthreads(8,8,1)]
void CSMain(uint3 tid : SV_DispatchThreadID) {
    if(any(tid.xy >= (uint2)resolution)) return;
    uint owner=finalOwner[tid.xy];
    // Preserve the body layer AND history-only/unfilled regions. This test
    // validates camera metadata, not animated-object correspondence.
    if((owner & 2u)==0 || (owner & 8u)!=0) return;
    float raw=finalDepth[tid.xy];
    if(!isfinite(raw) || raw<0 || raw>=0.9999) return;
    float2 uv=(tid.xy+.5)/resolution;
#ifdef DIRECT_CAMERA_MAP
    float3 previous=mul(cameraMap,float4(uv,raw,1)).xyz;
    if(previous.z<=0.000001 || !all(isfinite(previous))) return;
    float2 previousUV=previous.xy/previous.z;
#else
    float z=nearZ*farZ/(farZ-raw*(farZ-nearZ));
    float3 p=float3(lerp(currentFov.x,currentFov.y,uv.x)*z,
                    lerp(currentFov.z,currentFov.w,uv.y)*z,z);
    float3 previous=mul(cameraMap,float4(p,1)).xyz;
    if(previous.z<=0.000001 || !all(isfinite(previous))) return;
    float2 previousUV=(previous.xy/previous.z-previousFov.xz)/
                      (previousFov.yw-previousFov.xz);
#endif
    finalMotion[tid.xy]=previousUV-uv;
})";
        if(directCameraProjection)shader="#define DIRECT_CAMERA_MAP 1\n"+shader;
        cameraMetadataCS=Compile(dev.Get(),shader,"CSMain");
        D3D11_BUFFER_DESC desc{};desc.ByteWidth=sizeof(constants);desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init{};init.pSysMem=constants.data();
        Check(dev->CreateBuffer(&desc,&init,&cameraMetadataCB));
        std::cout<<"Offline camera-only metadata audit active; animated-object motion is NOT reconstructed.\n";
    }
    auto source=Input(dev.Get(),dir,"source_color"),depth=Input(dev.Get(),dir,"source_depth");
    auto gameMV=Input(dev.Get(),dir,"source_motion_vectors"),cameraMV=Input(dev.Get(),dir,"source_camera_motion_vectors");
    auto other=Input(dev.Get(),dir,"current_other_eye_color"),otherDepth=Input(dev.Get(),dir,"current_other_eye_depth");
    auto otherMV=Input(dev.Get(),dir,"current_other_eye_motion_vectors"),otherCameraMV=Input(dev.Get(),dir,"current_other_eye_camera_motion_vectors");
    auto fp=Input(dev.Get(),dir,"source_first_person_mask"),otherFP=Input(dev.Get(),dir,"current_other_eye_first_person_mask");
    if(!source.tex||!depth.tex||!gameMV.tex||!other.tex||!otherDepth.tex||!otherMV.tex)
        throw std::runtime_error("Missing required replay input");
    if(maskShader&&sc[38]>1.5f&&!otherFP.tex)throw std::runtime_error("Captured explicit source mask is absent");
    if(maskShader&&sc[39]>1.5f&&!fp.tex)throw std::runtime_error("Captured explicit history mask is absent");
    if(wc[124]>.5f&&!fp.tex)throw std::runtime_error("Base warp history-player mask is absent");
    if(wc[125]>.5f&&!otherFP.tex)throw std::runtime_error("Base warp other-player mask is absent");
    if(historyPlayerTest && (!capturedStereo || wc[124]<=.5f || wc[125]<=.5f
        || sc[38]<=1.5f || sc[39]<=1.5f || !fp.tex || !otherFP.tex))
        throw std::runtime_error("History-player experiment requires verified semantic masks in both source views");
    if(warp.find("historyPlayerMaskAvailable")!=std::string::npos
        && Read(dir/"warp_constants.bin").size()==496 && (sc[38]>1.5f||sc[39]>1.5f))
        throw std::runtime_error("Legacy explicit masks are not verified semantic ownership. Do not use them to validate the new player route.");
    const auto w=uint32_t(wc[16]),h=uint32_t(wc[17]);
    auto color=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM);
    auto mv=Make(dev.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT),wd=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT);
    auto stableDepth=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT);
    Texture baseSurface;
    if(historyPlayerTest)baseSurface=Make(dev.Get(),w,h,DXGI_FORMAT_R32G32B32A32_FLOAT);
    auto z=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT),ownership=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT);
    ComPtr<ID3D11Buffer> cb;D3D11_BUFFER_DESC cbd{};cbd.ByteWidth=sizeof(wc);cbd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    Check(dev->CreateBuffer(&cbd,nullptr,&cb));ID3D11Buffer* cbp=cb.Get();ctx->CSSetConstantBuffers(0,1,&cbp);
    ComPtr<ID3D11SamplerState> sampler;D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    Check(dev->CreateSamplerState(&sd,&sampler));ID3D11SamplerState* sp=sampler.Get();ctx->CSSetSamplers(0,1,&sp);
    auto clearBindings=[&](){ID3D11ShaderResourceView* s[11]{};ID3D11UnorderedAccessView* u[6]{};
        ctx->CSSetShaderResources(0,11,s);ctx->CSSetUnorderedAccessViews(0,6,u,nullptr);};
    auto dispatch=[&](ID3D11ComputeShader* cs,const std::array<float,128>& c){
        ctx->UpdateSubresource(cb.Get(),0,nullptr,c.data(),0,0);ctx->CSSetShader(cs,nullptr,0);ctx->Dispatch((w+7)/8,(h+7)/8,1);};
    std::vector<double> times,metadataTimes;Dump first;
    for(int repeat=0;repeat<9;repeat++){
        ComPtr<ID3D11Query> begin,end,disjoint;D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP,0};
        Check(dev->CreateQuery(&q,&begin));Check(dev->CreateQuery(&q,&end));q.Query=D3D11_QUERY_TIMESTAMP_DISJOINT;Check(dev->CreateQuery(&q,&disjoint));
        ComPtr<ID3D11Query> metadataBegin,metadataEnd;
        if(cameraMetadataCS){q.Query=D3D11_QUERY_TIMESTAMP;Check(dev->CreateQuery(&q,&metadataBegin));Check(dev->CreateQuery(&q,&metadataEnd));}
        ctx->Begin(disjoint.Get());ctx->End(begin.Get());
        ID3D11ShaderResourceView* ws[]={source.srv.Get(),wc[47]>.5f?otherMV.srv.Get():gameMV.srv.Get(),depth.srv.Get(),nullptr,gameMV.srv.Get(),cameraMV.srv.Get(),other.srv.Get(),otherDepth.srv.Get(),wc[124]>.5f?fp.srv.Get():nullptr,wc[125]>.5f?otherFP.srv.Get():nullptr};
        ID3D11UnorderedAccessView* wu[]={color.uav.Get(),nullptr,mv.uav.Get(),wd.uav.Get(),nullptr,historyPlayerTest?baseSurface.uav.Get():nullptr};
        ctx->CSSetShaderResources(0,10,ws);ctx->CSSetUnorderedAccessViews(0,6,wu,nullptr);dispatch(warpCS.Get(),wc);clearBindings();
        ctx->CopyResource(stableDepth.tex.Get(),wd.tex.Get());
        const UINT empty[4]={0xffffffffu,0xffffffffu,0xffffffffu,0xffffffffu},zero[4]{};
        ctx->ClearUnorderedAccessViewUint(z.uav.Get(),empty);ctx->ClearUnorderedAccessViewUint(ownership.uav.Get(),zero);
        ID3D11ShaderResourceView* ss[]={other.srv.Get(),otherDepth.srv.Get(),stableDepth.srv.Get(),otherMV.srv.Get(),otherCameraMV.srv.Get(),gameMV.srv.Get(),cameraMV.srv.Get(),depth.srv.Get(),otherFP.srv.Get(),fp.srv.Get(),historyPlayerTest?baseSurface.srv.Get():nullptr};
        ID3D11UnorderedAccessView* su[]={color.uav.Get(),z.uav.Get(),ownership.uav.Get(),mv.uav.Get(),wd.uav.Get()};
        ctx->CSSetShaderResources(0,11,ss);ctx->CSSetUnorderedAccessViews(0,5,su,nullptr);
        if(!skipWorld){dispatch(depthCS.Get(),sc);dispatch(colorCS.Get(),sc);}
        if(bodyActive&&!skipBody){ctx->ClearUnorderedAccessViewUint(z.uav.Get(),empty);dispatch(bodyDepthCS.Get(),sc);dispatch(bodyCS.Get(),bc);}
        clearBindings();
        if(cameraMetadataCS){
            ctx->End(metadataBegin.Get());
            ID3D11ShaderResourceView* metaSRVs[]={wd.srv.Get(),ownership.srv.Get()};
            ID3D11UnorderedAccessView* metaUAV=mv.uav.Get();ID3D11Buffer* metaCB=cameraMetadataCB.Get();
            ctx->CSSetShaderResources(0,2,metaSRVs);ctx->CSSetUnorderedAccessViews(0,1,&metaUAV,nullptr);
            ctx->CSSetConstantBuffers(0,1,&metaCB);ctx->CSSetShader(cameraMetadataCS.Get(),nullptr,0);
            ctx->Dispatch((w+7)/8,(h+7)/8,1);clearBindings();ctx->CSSetConstantBuffers(0,1,&cbp);
            ctx->End(metadataEnd.Get());
        }
        ctx->End(end.Get());ctx->End(disjoint.Get());ctx->Flush();
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};UINT64 a=0,b=0;
        const auto deadline=GetTickCount64()+10000;
        HRESULT queryResult;
        while((queryResult=ctx->GetData(disjoint.Get(),&dj,sizeof(dj),0))==S_FALSE) {
            if(GetTickCount64()>deadline)throw std::runtime_error("GPU query timeout");
            Sleep(1);
        }
        Check(queryResult);
        Check(ctx->GetData(begin.Get(),&a,sizeof(a),0));Check(ctx->GetData(end.Get(),&b,sizeof(b),0));
        if(repeat&&!dj.Disjoint)times.push_back(double(b-a)*1000.0/dj.Frequency);
        if(repeat&&!dj.Disjoint&&cameraMetadataCS){
            UINT64 ma=0,mb=0;Check(ctx->GetData(metadataBegin.Get(),&ma,sizeof(ma),0));Check(ctx->GetData(metadataEnd.Get(),&mb,sizeof(mb),0));
            metadataTimes.push_back(double(mb-ma)*1000.0/dj.Frequency);
        }
        auto result=Readback(dev.Get(),ctx.Get(),color,4);
        if(!repeat)first=result;
        else std::cout<<"Repeat "<<repeat<<" RGB variation "<<RGBMAE(result,first)<<"\n";
    }
    std::sort(times.begin(),times.end());double median=times.empty()?0:times[times.size()/2];
    std::sort(metadataTimes.begin(),metadataTimes.end());double metadataMedian=metadataTimes.empty()?0:metadataTimes[metadataTimes.size()/2];
    double capturedMAE=RGBMAE(first,Load(dir/"warped_output.afwtex"));
    double nativeMAE=RGBMAE(first,Load(dir/"native_target_color.afwtex"));
    std::cout<<"GPU median ms "<<median<<"\nRGB MAE captured "<<capturedMAE<<" native "<<nativeMAE<<"\n";
    if(cameraMetadataCS)std::cout<<"Camera-only metadata GPU median ms "<<metadataMedian<<"\n";
    std::ofstream report(out/"metrics.json");report<<"{\"gpuMedianMs\":"<<median
        <<",\"capturedRGBMAE\":"<<capturedMAE<<",\"nativeRGBMAE\":"<<nativeMAE
        <<",\"worldScatterDisabled\":"<<(skipWorld?"true":"false")
        <<",\"bodyResolveDisabled\":"<<(skipBody?"true":"false")
        <<",\"worldRepairExperiment\":"<<(worldRepairTest?"true":"false")
        <<",\"historyPlayerExperiment\":"<<(historyPlayerTest?"true":"false")
        <<",\"historyPlayerUnknownOnly\":"<<(historyUnknownOnly?"true":"false")
        <<",\"cameraOnlyMetadataGpuMedianMs\":"<<metadataMedian<<"}\n";
    Save(out/"color.afwtex",first);Save(out/"motion.afwtex",Readback(dev.Get(),ctx.Get(),mv,4));
    Save(out/"depth.afwtex",Readback(dev.Get(),ctx.Get(),wd,4));Save(out/"ownership.afwtex",Readback(dev.Get(),ctx.Get(),ownership,4));
    if(historyPlayerTest)Save(out/"base_surface.afwtex",Readback(dev.Get(),ctx.Get(),baseSurface,16));
    Preview(out/"color.bmp",first);
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
