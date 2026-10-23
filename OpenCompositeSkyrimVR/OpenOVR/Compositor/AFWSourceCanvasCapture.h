#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <vector>
#include <chrono>
#include <cstring>

namespace afw_source_canvas {
using Microsoft::WRL::ComPtr;
// Captures native producer inputs, without running either AFW reconstruction.
// Up to three four-frame bursts; one burst occupies RAM/staging at a time.
// GPU readback never waits or flushes. Disk work receives CPU bytes only.
class Capture {
    struct Plane {
        std::string name;UINT w=0,h=0,format=0,bpp=4;
        ComPtr<ID3D11Texture2D> staging;
        std::vector<char> bytes;
    };
    struct Frame {std::string metadata;std::vector<Plane> planes;};
    std::filesystem::path root_;
    std::vector<Frame> frames_;
    ComPtr<ID3D11Query> fence_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11Texture2D> depthCopy_;
    std::future<bool> writer_;
    uint64_t epoch_=0,serial_=0,generation_=0,budgetBytes_=0;
    unsigned burst_=0,eyeMask_=0,pairs_=0,nextPlane_=0,nextFrame_=0;
    bool started_=false,recording_=false,pending_=false,stopped_=false;
    const std::array<uint64_t,3> delays_;
    const unsigned burstLimit_;
    std::string error_;
    void Fail(const char* message){
        if(stopped_)return;
        error_=message;stopped_=true;recording_=pending_=false;frames_.clear();fence_.Reset();depthCopy_.Reset();
        std::ofstream out(root_/"failure.txt");out<<message<<'\n';
    }
    static bool Write(std::filesystem::path dir,std::vector<Frame> frames){
        try {
            std::filesystem::create_directories(dir);
            for(size_t i=0;i<frames.size();++i){
                const auto f=dir/("frame-"+std::to_string(i));std::filesystem::create_directories(f);
                std::ofstream meta(f/"metadata.json");meta<<frames[i].metadata;if(!meta.good())return false;
                for(const auto& p:frames[i].planes){
                    std::ofstream out(f/(p.name+".afw"),std::ios::binary);
                    const char magic[8]={'A','F','W','T','E','X','1',0};
                    const uint32_t header[]={1,36,p.w,p.h,p.format,p.bpp,p.w*p.bpp};
                    out.write(magic,8);out.write(reinterpret_cast<const char*>(header),sizeof(header));
                    out.write(p.bytes.data(),p.bytes.size());if(!out.good())return false;
                }
            }
            std::ofstream done(dir/"complete.json");
            done<<"{\"schema\":"<<(!frames.empty()&&frames.front().planes.size()>3?98:96)<<",\"eyeFrames\":"<<frames.size()<<",\"complete\":true,\"performanceRepresentative\":false,\"nativeReferenceOnly\":true}\n";
            return done.good();
        }catch(...){return false;}
    }
public:
    explicit Capture(std::filesystem::path root,std::array<uint64_t,3> delays={8000,22000,36000},unsigned bursts=3):root_(std::move(root)),delays_(delays),burstLimit_(bursts){
        if(!burstLimit_||burstLimit_>delays_.size())throw std::invalid_argument("capture burst count");
        std::filesystem::create_directories(root_);
        std::ofstream out(root_/"recorder-started.json");
        out<<"{\"recorderCreated\":true,\"complete\":false,\"performanceRepresentative\":false}\n";
        if(!out.good())throw std::runtime_error("capture startup receipt write failed");
    }
    bool Stopped()const{return stopped_;}
    bool Complete()const{return burst_==burstLimit_&&!writer_.valid()&&!pending_&&!recording_&&error_.empty();}
    unsigned Bursts()const{return burst_;}
    unsigned BurstLimit()const{return burstLimit_;}
    const std::string& Error()const{return error_;}
    uint64_t Serial()const{return serial_;}
    bool NeedsBoundary(uint64_t now)const {
        return !stopped_&&burst_<burstLimit_&&started_&&(recording_||
            (!pending_&&!writer_.valid()&&now-epoch_>=delays_[burst_]));
    }
    bool Wants(unsigned eye,bool eligible,uint64_t generation,uint64_t now,bool boundaryReady=true){
        if(stopped_||burst_==burstLimit_)return false;
        if(started_&&now-epoch_>120000){Fail("120 second capture deadline");return false;}
        if(eye==0){
            ++serial_;
            if(!eligible){if(recording_)Fail("producer lost during burst");return false;}
            if(!started_){started_=true;epoch_=now;}
            if(boundaryReady&&!recording_&&!pending_&&!writer_.valid()&&now-epoch_>=delays_[burst_]){
                generation_=generation;recording_=true;pairs_=eyeMask_=0;budgetBytes_=0;
            }
        }
        if(!recording_)return false;
        if(!eligible||!boundaryReady||generation!=generation_){Fail("resource generation or source boundary changed during burst");return false;}
        if(eye>1||eyeMask_!=(eye?1u:0u)){Fail("nonconsecutive eye pair");return false;}
        return true;
    }
    void Abort(const char* message){Fail(message);}
    // A private default-depth copy avoids disturbing the game's bound DSV.
    ID3D11Texture2D* CopyDepth(ID3D11Device* dev,ID3D11DeviceContext* ctx,ID3D11Texture2D* source){
        if(!recording_||!dev||!ctx||!source)return nullptr;
        D3D11_TEXTURE2D_DESC d{},old{};source->GetDesc(&d);
        if(d.ArraySize!=1||d.MipLevels!=1||d.SampleDesc.Count!=1){Fail("unsupported depth layout");return nullptr;}
        if(depthCopy_)depthCopy_->GetDesc(&old);
        if(!depthCopy_||d.Width!=old.Width||d.Height!=old.Height||d.Format!=old.Format){
            depthCopy_.Reset();d.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
            d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=d.MiscFlags=0;
            if(FAILED(dev->CreateTexture2D(&d,nullptr,&depthCopy_))){Fail("private depth allocation");return nullptr;}
        }
        ctx->CopyResource(depthCopy_.Get(),source);return depthCopy_.Get();
    }
    bool Add(ID3D11Device* dev,ID3D11DeviceContext* ctx,unsigned eye,
        ID3D11Texture2D* color,const D3D11_BOX& colorBox,ID3D11Texture2D* depth,
        ID3D11Texture2D* motion,const D3D11_BOX& dataBox,const std::string& metadata,
        ID3D11Texture2D* world=nullptr,ID3D11Texture2D* ui=nullptr,ID3D11Texture2D* mask=nullptr){
        if(!recording_||!dev||!ctx||!color||!depth||!motion)return false;
        if(device_&&(dev!=device_.Get()||ctx!=context_.Get())){Fail("device/context changed");return false;}
        device_=dev;context_=ctx;
        const UINT w=colorBox.right-colorBox.left,h=colorBox.bottom-colorBox.top;
        if(!w||!h||w!=dataBox.right-dataBox.left||h!=dataBox.bottom-dataBox.top){Fail("source grids disagree");return false;}
        if(bool(world)!=bool(ui)||(!world&&mask)){Fail("incomplete source layers");return false;}
        // Conservative budget includes all 8 eye frames plus the private depth
        // texture and readback padding. No unbounded ring or full-resolution movie.
        if(!budgetBytes_){
            budgetBytes_=uint64_t(w)*h*(world?21:12)*8*3/2;
            MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);std::error_code ec;
            auto disk=std::filesystem::space(root_.parent_path(),ec);
            if(!GlobalMemoryStatusEx(&memory)||ec||budgetBytes_>std::min<uint64_t>(4ull<<30,memory.ullAvailPhys/2)||
                disk.available<budgetBytes_*3+(2ull<<30)){Fail("capture memory/disk budget");return false;}
        }
        Frame frame;frame.metadata=metadata;
        ID3D11Texture2D* inputs[]={color,depth,motion,world,ui,mask};const char* names[]={"color","depth","motion","world","ui","player-mask"};
        for(unsigned i=0;i<6;++i){
            if(!inputs[i])continue;
            D3D11_TEXTURE2D_DESC d{};inputs[i]->GetDesc(&d);const auto& b=i?dataBox:colorBox;
            ComPtr<ID3D11Device> owner;inputs[i]->GetDevice(&owner);
            const bool format=(i==0||i==3||i==4)?(d.Format==DXGI_FORMAT_R8G8B8A8_UNORM||d.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB):
                i==1?d.Format==DXGI_FORMAT_R32_FLOAT:i==2?d.Format==DXGI_FORMAT_R16G16_FLOAT:d.Format==DXGI_FORMAT_R8_UINT;
            if(!format||owner.Get()!=dev||d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||
                b.front||b.back!=1||b.left>=b.right||b.top>=b.bottom||b.right>d.Width||b.bottom>d.Height){Fail("unsupported capture texture");return false;}
            Plane p;p.name=names[i];p.w=w;p.h=h;p.format=d.Format;p.bpp=i==5?1:4;
            d.Width=w;d.Height=h;d.Usage=D3D11_USAGE_STAGING;d.BindFlags=d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(dev->CreateTexture2D(&d,nullptr,&p.staging))){Fail("readback allocation");return false;}
            ctx->CopySubresourceRegion(p.staging.Get(),0,0,0,0,inputs[i],0,&b);frame.planes.push_back(std::move(p));
        }
        frames_.push_back(std::move(frame));eyeMask_|=1u<<eye;
        if(eye==1){eyeMask_=0;if(++pairs_==4){
            D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
            if(FAILED(dev->CreateQuery(&q,&fence_))){Fail("capture fence");return false;}
            ctx->End(fence_.Get());recording_=false;pending_=true;nextPlane_=nextFrame_=0;
        }}
        return true;
    }
    void Poll(ID3D11DeviceContext* ctx){
        try{
            if(writer_.valid()&&writer_.wait_for(std::chrono::seconds(0))==std::future_status::ready){
                if(!writer_.get())Fail("capture write failed");
            }
            if(!pending_||ctx!=context_.Get())return;
            const auto ready=ctx->GetData(fence_.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(ready==S_FALSE)return;if(FAILED(ready)){Fail("capture fence failed");return;}
            auto& p=frames_[nextFrame_].planes[nextPlane_];
            D3D11_MAPPED_SUBRESOURCE m{};const auto hr=ctx->Map(p.staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return;if(FAILED(hr)){Fail("capture map failed");return;}
            // Allocate before Map in future callers that retain the mapping;
            // here the catch always unmaps even if allocation fails.
            try{
                if(!m.pData||m.RowPitch<p.w*p.bpp){ctx->Unmap(p.staging.Get(),0);Fail("capture pitch");return;}
                p.bytes.resize(size_t(p.w)*p.h*p.bpp);
                for(UINT y=0;y<p.h;++y)memcpy(p.bytes.data()+size_t(y)*p.w*p.bpp,static_cast<char*>(m.pData)+size_t(y)*m.RowPitch,p.w*p.bpp);
            }catch(...){ctx->Unmap(p.staging.Get(),0);throw;}
            ctx->Unmap(p.staging.Get(),0);p.staging.Reset();
            if(++nextPlane_==frames_[nextFrame_].planes.size()){nextPlane_=0;++nextFrame_;}
            if(nextFrame_==frames_.size()){
                pending_=false;fence_.Reset();depthCopy_.Reset();
                auto dir=root_/("burst-"+std::to_string(burst_++));
                writer_=std::async(std::launch::async,[dir,frames=std::move(frames_)]()mutable{return Write(dir,std::move(frames));});
                frames_.clear();
            }
        }catch(...){Fail("exception during capture readback");}
    }
};
}
