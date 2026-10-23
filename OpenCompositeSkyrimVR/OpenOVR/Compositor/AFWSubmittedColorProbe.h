#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <vector>

namespace afw_submitted_color {
// Diagnostic only: two consecutive matching eye pairs. Copies the requested
// color stage without changing it. Poll never flushes or waits for the GPU; the writer
// receives only CPU bytes. These frames cannot represent performance.
class Probe {
    struct Image {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
        UINT width=0,height=0,format=0,resourceFormat=0,eye=0,sourceEye=0,sequence=0;
        uint64_t whitePixels=0;
        std::vector<char> bytes;
    };
    std::filesystem::path root_;
    std::string stage_;
    std::array<Image,4> images_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Query> fence_;
    std::future<bool> writer_;
    unsigned count_=0,read_=0;
    unsigned whiteEyes_=0,whiteSources_=0,whitePartners_=0;
    bool complete_=false;
    std::string error_;
    bool Fail(const char* reason){error_=reason;return false;}
    static bool Write(const std::filesystem::path& root,const std::string& stage,std::array<Image,4> images){
        try{
            std::filesystem::create_directories(root);
            for(unsigned i=0;i<images.size();++i){const auto& p=images[i];
                std::ofstream out(root/("color-"+std::to_string(i)+".afw"),std::ios::binary);
                const char magic[8]={'A','F','W','T','E','X','1',0};
                const uint32_t header[]={1,36,p.width,p.height,p.format,4,p.width*4};
                out.write(magic,8);out.write(reinterpret_cast<const char*>(header),sizeof(header));
                out.write(p.bytes.data(),p.bytes.size());if(!out.good())return false;
                std::ofstream meta(root/("color-"+std::to_string(i)+".json"));
                meta<<"{\"sequence\":"<<p.sequence<<",\"eye\":"<<p.eye<<",\"sourceEye\":"<<p.sourceEye
                    <<",\"stage\":\""<<stage<<"\""
                    <<",\"resourceFormat\":"<<p.resourceFormat<<",\"readbackFormat\":"<<p.format
                    <<",\"realEye\":"<<(p.eye==p.sourceEye?"true":"false")
                    <<",\"whitePixels\":"<<p.whitePixels<<",\"pixels\":"<<uint64_t(p.width)*p.height
                    <<",\"originalSubmittedColor\":"<<(stage=="game-final"?"true":"false")
                    <<",\"displayedNewWarp\":false,\"performanceRepresentative\":false}\n";
                if(!meta.good())return false;
            }
            std::ofstream done(root/"complete.json");
            done<<"{\"schema\":114,\"complete\":true,\"eyeFrames\":4,\"performanceRepresentative\":false}\n";
            return done.good();
        }catch(...){return false;}
    }
public:
    explicit Probe(std::filesystem::path root,std::string stage="game-final"):root_(std::move(root)),stage_(std::move(stage)){}
    bool Complete()const{return complete_;}
    bool Stopped()const{return !error_.empty();}
    bool Full()const{return count_==images_.size();}
    unsigned WhiteEyes()const{return whiteEyes_;}
    unsigned WhiteSources()const{return whiteSources_;}
    unsigned WhitePartners()const{return whitePartners_;}
    const std::string& Error()const{return error_;}
    const std::filesystem::path& Root()const{return root_;}
    bool Add(ID3D11Device* device,ID3D11DeviceContext* context,ID3D11Texture2D* source,
        const D3D11_BOX& box,uint32_t sequence,unsigned eye,unsigned sourceEye,DXGI_FORMAT declaredFormat=DXGI_FORMAT_UNKNOWN){
        if(Full()||Stopped())return false;
        if(!device||!context||!source||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||eye>1||sourceEye>1)
            return Fail("invalid color probe inputs");
        if(!count_&&eye!=0)return false; // Start at the first eye of a pair.
        if(eye!=(count_&1u)||(count_&&sequence!=images_[count_-1].sequence+(eye==0?1u:0u))||
            (eye==1&&sourceEye!=images_[count_-1].sourceEye))return Fail("color probe frame identity changed");
        if(context_&&context!=context_.Get())return Fail("color probe context changed");
        D3D11_TEXTURE2D_DESC d{};source->GetDesc(&d);
        // OpenXR may expose typeless storage for the requested typed format.
        // Preserve encoded bytes through a compatible typed staging copy; no
        // shader sampling or sRGB conversion occurs. Typeless capture requires
        // the actual swapchain declaration, never a guessed interpretation.
        const auto captureFormat=declaredFormat==DXGI_FORMAT_UNKNOWN?d.Format:declaredFormat;
        if((captureFormat!=DXGI_FORMAT_R8G8B8A8_UNORM&&captureFormat!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)||
            (d.Format!=captureFormat&&d.Format!=DXGI_FORMAT_R8G8B8A8_TYPELESS))
            return Fail("unsupported color probe format or missing declaration");
        Microsoft::WRL::ComPtr<ID3D11Device> owner;source->GetDevice(&owner);
        if(owner.Get()!=device||d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||
            box.front||box.back!=1||box.left>=box.right||box.top>=box.bottom||box.right>d.Width||box.bottom>d.Height)
            return Fail("unsupported color probe texture");
        const UINT width=box.right-box.left,height=box.bottom-box.top;
        if(count_&&(width!=images_[0].width||height!=images_[0].height||captureFormat!=images_[0].format))
            return Fail("color probe grid changed");
        const uint64_t payload=uint64_t(width)*height*4*images_.size();
        if(payload>512ull*1024*1024)return Fail("color probe budget exceeded");
        if(!count_){
            MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);std::error_code ec;
            std::filesystem::create_directories(root_);auto disk=std::filesystem::space(root_,ec);
            if(!GlobalMemoryStatusEx(&memory)||ec||memory.ullAvailPhys<payload*2+(64ull<<20)||disk.available<payload+(512ull<<20))
                return Fail("color probe memory or disk budget");
        }
        auto& p=images_[count_];p.width=width;p.height=height;p.format=captureFormat;p.resourceFormat=d.Format;p.eye=eye;p.sourceEye=sourceEye;p.sequence=sequence;
        d.Format=captureFormat;d.Width=width;d.Height=height;d.Usage=D3D11_USAGE_STAGING;d.BindFlags=d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&p.staging)))return Fail("color probe staging allocation");
        context_=context;context->CopySubresourceRegion(p.staging.Get(),0,0,0,0,source,0,&box);++count_;
        if(Full()){
            D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};if(FAILED(device->CreateQuery(&q,&fence_)))return Fail("color probe fence allocation");
            context->End(fence_.Get());
        }
        return true;
    }
    void Poll(ID3D11DeviceContext* context)noexcept{
        try{
            if(Stopped()||Complete())return;
            if(writer_.valid()){
                if(writer_.wait_for(std::chrono::seconds(0))==std::future_status::ready){
                    if(writer_.get())complete_=true;else Fail("color probe write failed");
                }
                return;
            }
            if(!fence_||context!=context_.Get())return;
            const auto status=context->GetData(fence_.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(status==S_FALSE)return;if(FAILED(status)){Fail("color probe fence failed");return;}
            auto& p=images_[read_];p.bytes.resize(size_t(p.width)*p.height*4);
            D3D11_MAPPED_SUBRESOURCE m{};const auto hr=context->Map(p.staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return;if(FAILED(hr)){Fail("color probe map failed");return;}
            if(!m.pData||m.RowPitch<p.width*4){context->Unmap(p.staging.Get(),0);Fail("color probe pitch");return;}
            for(UINT y=0;y<p.height;++y)memcpy(p.bytes.data()+size_t(y)*p.width*4,static_cast<char*>(m.pData)+size_t(y)*m.RowPitch,p.width*4);
            context->Unmap(p.staging.Get(),0);p.staging.Reset();
            const auto* rgba=reinterpret_cast<const unsigned char*>(p.bytes.data());
            for(size_t i=0;i<p.bytes.size();i+=4)if(rgba[i]>=250&&rgba[i+1]>=250&&rgba[i+2]>=250)++p.whitePixels;
            if(p.whitePixels*1000>=uint64_t(p.width)*p.height*995){
                whiteEyes_|=1u<<p.eye;
                (p.eye==p.sourceEye?whiteSources_:whitePartners_)|=1u<<p.eye;
            }
            if(++read_==images_.size()){
                fence_.Reset();auto root=root_;auto stage=stage_;
                writer_=std::async(std::launch::async,[root,stage,images=std::move(images_)]()mutable{return Write(root,stage,std::move(images));});
            }
        }catch(...){Fail("exception during color probe");}
    }
};
}
