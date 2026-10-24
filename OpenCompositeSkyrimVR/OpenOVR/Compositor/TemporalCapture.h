#pragma once
// Passive copies of ordinary stereo SDK inputs/output. No render suppression,
// reprojection, history reset, shader state changes or resource contents changed.
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>

namespace temporal_capture {
using Microsoft::WRL::ComPtr;
inline constexpr const char* names[]{"color","depth","motion","raw_motion","mask","output"};
struct Source {
    ID3D11Texture2D* texture=nullptr;
    const D3D11_BOX* region=nullptr;
};
using Sources=std::array<Source,6>;
inline uint32_t Bytes(DXGI_FORMAT f) {
    switch(f) {
    case DXGI_FORMAT_R16G16B16A16_FLOAT:return 8;
    case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R32_TYPELESS:case DXGI_FORMAT_D32_FLOAT:return 4;
    case DXGI_FORMAT_R8_UNORM:return 1;
    default:return 0;
    }
}
struct Shape { uint32_t w=0,h=0,bpp=0; DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN; };
struct Region { uint32_t x=0,y=0,w=0,h=0; };
struct Crop { bool enabled=false;std::array<Region,2> eye{}; };
inline bool ParseRequest(std::istream& in,uint32_t& count,double& warmup,Crop& crop) {
    crop={};
    if(!(in>>count>>warmup) || count<8 || count>64 || !std::isfinite(warmup) || warmup<0 || warmup>60)return false;
    std::string mode;
    if(!(in>>mode))return in.eof();
    if(mode!="roi")return false;
    crop.enabled=true;
    for(auto& r:crop.eye) {
        if(!(in>>r.x>>r.y>>r.w>>r.h) || !r.w || !r.h
            || uint64_t(r.x)+r.w>16384 || uint64_t(r.y)+r.h>16384)return false;
    }
    std::string extra;return !(in>>extra) && in.eof();
}
inline bool Describe(const Source& s,Shape& shape) {
    if(!s.texture)return false;
    D3D11_TEXTURE2D_DESC d{};s.texture->GetDesc(&d);
    if(d.SampleDesc.Count!=1 || d.MipLevels!=1 || d.ArraySize!=1 || !Bytes(d.Format))return false;
    const D3D11_BOX full{0,0,0,d.Width,d.Height,1};const auto& r=s.region?*s.region:full;
    if(r.left>=r.right || r.top>=r.bottom || r.right>d.Width || r.bottom>d.Height || r.front || r.back!=1)return false;
    shape={r.right-r.left,r.bottom-r.top,Bytes(d.Format),d.Format};
    if(shape.format==DXGI_FORMAT_D32_FLOAT || shape.format==DXGI_FORMAT_R32_TYPELESS)shape.format=DXGI_FORMAT_R32_FLOAT;
    return true;
}
// Copy only selected pixels; keep full-eye coordinate systems in dispatch metadata.
// Boxes are caller-owned so pointers remain valid through Recorder::Record.
inline bool CropSources(const Sources& source,const Region& r,uint32_t rw,uint32_t rh,
    uint32_t ow,uint32_t oh,std::array<D3D11_BOX,6>& boxes,Sources& result,Region& output,bool outputMotion=false) {
    if(!rw || !rh || !ow || !oh || !r.w || !r.h
        || uint64_t(r.x)+r.w>rw || uint64_t(r.y)+r.h>rh)return false;
    const uint32_t left=uint32_t(uint64_t(r.x)*ow/rw),top=uint32_t(uint64_t(r.y)*oh/rh);
    const uint32_t right=uint32_t(((uint64_t(r.x)+r.w)*ow+rw-1)/rw);
    const uint32_t bottom=uint32_t(((uint64_t(r.y)+r.h)*oh+rh-1)/rh);
    output={left,top,right-left,bottom-top};result=source;
    for(unsigned i=0;i<source.size();++i) {
        if(!source[i].texture) {if(i!=4)return false;continue;}
        Shape shape{};
        const bool displayGrid=i==5 || (i==2 && outputMotion);
        if(!Describe(source[i],shape) || shape.w!=(displayGrid?ow:rw) || shape.h!=(displayGrid?oh:rh))return false;
        const auto& c=displayGrid?output:r;
        const uint32_t bx=source[i].region?source[i].region->left:0;
        const uint32_t by=source[i].region?source[i].region->top:0;
        boxes[i]={bx+c.x,by+c.y,0,bx+c.x+c.w,by+c.y+c.h,1};
        result[i].region=&boxes[i];
    }
    return true;
}
struct Plane { Shape shape{}; ComPtr<ID3D11Texture2D> texture; };
struct Eye { std::array<Plane,6> planes;std::string metadata; };
struct Frame { uint64_t generation=0;uint32_t eyes=0;std::array<Eye,2> eye; };

class Recorder {
public:
    enum class State { Idle, Armed, Recording, Waiting, Complete, Failed };
    State state=State::Idle;
    std::string error;
    // Also used by focused GPU tests; production request parsing imposes 8..64.
    void Arm(const std::filesystem::path& folder,uint32_t count,double warmup,uint64_t budget,bool cropped=false) {
        frames.clear();event.Reset();root=folder;requested=count;planned=0;warmupSeconds=warmup;
        byteBudget=budget;usedBytes=0;warmupStarted=false;startGenerationSeen=false;error.clear();provider.clear();signature={};
        regionCapture=cropped;state=State::Armed;
    }
    void Record(ID3D11DeviceContext* ctx,uint64_t generation,int eye,const char* sdk,bool eligible,
        const Sources& sources,const std::string& metadata) {
        if(state==State::Waiting) { Poll(ctx);return; }
        if(state!=State::Armed && state!=State::Recording)return;
        if(!ctx || ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || eye<0 || eye>1)return;
        if(!eligible) {
            if(state==State::Recording)Fail("Gameplay eligibility changed during burst");
            warmupStarted=false;startGenerationSeen=false;return;
        }
        const auto now=std::chrono::steady_clock::now();
        if(!warmupStarted){warmupStart=now;warmupStarted=true;}
        if(std::chrono::duration<double>(now-warmupStart).count()<warmupSeconds)return;
        // Warmup may expire between eyes. Start at the next generation boundary,
        // supporting either submit order without retaining a partial first pair.
        if(state==State::Armed) {
            if(!startGenerationSeen){startGeneration=generation;startGenerationSeen=true;return;}
            if(generation==startGeneration)return;
        }
        std::array<Shape,6> shapes{};uint64_t bytes=0;std::ostringstream key;
        for(unsigned t=0;t<6;++t) {
            if(!sources[t].texture) {
                if(t!=4){Fail("Required input is missing");return;}
                key<<"none;";continue;
            }
            if(!Describe(sources[t],shapes[t])){Fail("Unsupported capture texture or region");return;}
            const auto& s=shapes[t];bytes+=uint64_t(s.w)*s.h*s.bpp;
            key<<s.w<<','<<s.h<<','<<unsigned(s.format)<<';';
        }
        if(state==State::Armed) {
            // Allow for driver row alignment, allocation metadata and two eyes.
            const uint64_t pairBytes=(bytes+bytes/8)*2;
            planned=uint32_t((std::min)(uint64_t(requested),pairBytes?byteBudget/pairBytes:0));
            if(planned<requested && planned<8){Fail("Insufficient memory/disk budget for eight full stereo frames");return;}
            if(!planned){Fail("Empty capture budget");return;}
            std::error_code ec;std::filesystem::create_directories(root,ec);
            if(ec){Fail("Cannot create capture directory");return;}
            provider=sdk;state=State::Recording;
            Manifest(false);
        }
        // Output crops can round to different widths in the two eyes. Require
        // stable dimensions within each eye; full-frame mode still requires parity.
        auto& eyeSignature=signature[regionCapture?eye:0];
        if(eyeSignature.empty())eyeSignature=key.str();
        if(provider!=sdk || eyeSignature!=key.str()){Fail("Provider or input dimensions changed");return;}
        if(bytes>byteBudget || usedBytes>byteBudget-bytes){Fail("Capture payload exceeds memory budget");return;}
        if(frames.empty() || frames.back().generation!=generation) {
            if(!frames.empty() && (frames.back().eyes!=3 || generation!=frames.back().generation+1)) {
                Fail("Missing eye or nonconsecutive generation");return;
            }
            frames.emplace_back();frames.back().generation=generation;
        }
        auto& frame=frames.back();const uint32_t bit=1u<<eye;
        if(frame.eyes&bit){Fail("Duplicate eye evaluation");return;}
        auto& dest=frame.eye[eye];dest.metadata=metadata;
        for(unsigned t=0;t<6;++t)if(sources[t].texture) {
            if(!Copy(ctx,sources[t],shapes[t],dest.planes[t])){Fail("Readback allocation/copy failed");return;}
        }
        usedBytes+=bytes;frame.eyes|=bit;
        if(frame.eyes==3 && frames.size()==planned) {
            ComPtr<ID3D11Device> dev;ctx->GetDevice(&dev);
            D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
            if(FAILED(dev->CreateQuery(&q,&event))){Fail("Cannot create completion query");return;}
            ctx->End(event.Get());ctx->Flush();state=State::Waiting;waitStart=now;
        }
    }
    void Poll(ID3D11DeviceContext* ctx) {
        if(state!=State::Waiting || !ctx)return;
        BOOL ready=FALSE;HRESULT hr=ctx->GetData(event.Get(),&ready,sizeof(ready),D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if(FAILED(hr)){Fail("GPU completion query failed");return;}
        if(hr==S_FALSE || !ready) {
            if(std::chrono::duration<double>(std::chrono::steady_clock::now()-waitStart).count()>30)
                Fail("GPU completion timed out");
            return;
        }
        for(size_t i=0;i<frames.size();++i) {
            std::ostringstream n;n<<"frame-"<<std::setw(3)<<std::setfill('0')<<i;
            auto folder=root/n.str();std::error_code ec;std::filesystem::create_directories(folder,ec);
            if(ec){Fail("Cannot create frame directory");return;}
            for(unsigned e=0;e<2;++e) {
                const auto& source=frames[i].eye[e];const auto prefix="eye-"+std::to_string(e);
                std::ofstream m(folder/(prefix+".json"));
                m<<"{\"generation\":"<<frames[i].generation<<",\"eye\":"<<e
                 <<",\"dispatch\":"<<source.metadata<<"}\n";m.close();
                if(!m){Fail("Metadata write failed");return;}
                for(unsigned t=0;t<6;++t)if(source.planes[t].texture) {
                    if(!Save(ctx,source.planes[t],folder/(prefix+"-"+names[t]+".afwtex"))) {
                        Fail("Texture readback/write failed");return;
                    }
                }
            }
        }
        if(!Manifest(true)){Fail("Sequence manifest write failed");return;}
        frames.clear();event.Reset();state=State::Complete;
    }
    uint32_t Planned() const{return planned;}
    const std::filesystem::path& Folder() const{return root;}
    void Abort(const char* message){Fail(message);}
private:
    std::filesystem::path root;
    std::vector<Frame> frames;
    ComPtr<ID3D11Query> event;
    std::chrono::steady_clock::time_point warmupStart{},waitStart{};
    bool warmupStarted=false;
    bool regionCapture=false;
    bool startGenerationSeen=false;
    uint64_t startGeneration=0;
    double warmupSeconds=15;
    uint32_t requested=32,planned=0;
    uint64_t byteBudget=0,usedBytes=0;
    std::string provider;
    std::array<std::string,2> signature{};
    void Fail(const char* message) {
        error=message;state=State::Failed;Manifest(false);frames.clear();event.Reset();
    }
    bool Manifest(bool complete) {
        if(root.empty() || !std::filesystem::exists(root))return false;
        std::ofstream f(root/"sequence_manifest.json");
        f<<"{\"formatVersion\":1,\"type\":\""<<(regionCapture?"ocu-native-temporal-roi":"ocu-native-temporal")<<"\",\"provider\":\""<<provider
         <<"\",\"complete\":"<<(complete?"true":"false")<<",\"plannedFrames\":"<<planned
         <<",\"fullFrameReplaySupported\":"<<(regionCapture?"false":"true")
         <<",\"initialOpaqueHistoryCaptured\":false,\"afwEnabled\":false,\"performanceRepresentative\":false,"
         <<"\"error\":\""<<error<<"\",\"payloadBytes\":"<<usedBytes<<",\"frames\":[";
        for(size_t i=0;i<frames.size();++i) {
            if(i)f<<',';f<<"{\"folder\":\"frame-"<<std::setw(3)<<std::setfill('0')<<i
                <<"\",\"generation\":"<<frames[i].generation<<",\"eyeBits\":"<<frames[i].eyes<<'}';
        }
        f<<"]}\n";f.close();return bool(f);
    }
    static bool Copy(ID3D11DeviceContext* ctx,const Source& s,const Shape& shape,Plane& out) {
        ComPtr<ID3D11Device> dev;ctx->GetDevice(&dev);
        D3D11_TEXTURE2D_DESC d{};s.texture->GetDesc(&d);
        auto* source=s.texture;ComPtr<ID3D11Texture2D> wholeDepth;
        if(d.BindFlags&D3D11_BIND_DEPTH_STENCIL || d.Format==DXGI_FORMAT_D32_FLOAT) {
            auto full=d;full.Format=DXGI_FORMAT_R32_FLOAT;full.Usage=D3D11_USAGE_DEFAULT;
            full.BindFlags=D3D11_BIND_SHADER_RESOURCE;full.CPUAccessFlags=0;full.MiscFlags=0;
            if(FAILED(dev->CreateTexture2D(&full,nullptr,&wholeDepth)))return false;
            ctx->CopyResource(wholeDepth.Get(),source);source=wholeDepth.Get();
        }
        d.Width=shape.w;d.Height=shape.h;d.Format=shape.format;d.Usage=D3D11_USAGE_STAGING;
        d.BindFlags=0;d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(dev->CreateTexture2D(&d,nullptr,&out.texture)))return false;
        out.shape=shape;
        ctx->CopySubresourceRegion(out.texture.Get(),0,0,0,0,source,0,s.region);
        return true;
    }
    static bool Save(ID3D11DeviceContext* ctx,const Plane& p,const std::filesystem::path& path) {
        D3D11_MAPPED_SUBRESOURCE map{};
        if(FAILED(ctx->Map(p.texture.Get(),0,D3D11_MAP_READ,0,&map)))return false;
        std::ofstream f(path,std::ios::binary);
        const auto& s=p.shape;const uint32_t head[]{1,36,s.w,s.h,unsigned(s.format),s.bpp,s.w*s.bpp};
        f.write("AFWTEX1\0",8);f.write(reinterpret_cast<const char*>(head),sizeof(head));
        for(unsigned y=0;y<s.h;++y)f.write(static_cast<const char*>(map.pData)+size_t(y)*map.RowPitch,size_t(s.w)*s.bpp);
        ctx->Unmap(p.texture.Get(),0);f.close();return bool(f);
    }
};
}
