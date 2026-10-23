#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <future>
#include <chrono>

namespace afw_direct {
// Four bounded raw bundles. GPU copies preserve one frame; subsequent Polls
// read one ready plane at a time. File IO/hash work runs off the render thread.
class PairedEvidence {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    using JSON=nlohmann::json;
    struct Plane {std::string name;Ptr<ID3D11Texture2D> staging;UINT width,height,bpp,format;std::vector<uint8_t> bytes;};
    struct Bundle {JSON metadata;std::vector<Plane> planes;std::filesystem::path folder;uint64_t bytes=0;};
    Bundle data_;Ptr<ID3D11Query> ready_;std::future<bool> writer_;
    std::filesystem::path root_;std::string failure_;UINT queued_=0,completed_=0,mask_=0,index_=0,key_=0;
    uint64_t total_=0;bool active_=false,pending_=false;
    static constexpr uint64_t BundleLimit=1024ull*1024*1024,TotalLimit=4*BundleLimit;
public:
    void Enable(const std::filesystem::path& root){root_=root;std::filesystem::create_directories(root_);}
    bool Enabled()const{return !root_.empty();}
    bool Active()const{return active_;}
    bool Busy()const{return active_||pending_||writer_.valid();}
    void Poll(ID3D11DeviceContext* c){
        if(writer_.valid()){
            if(writer_.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
            try{if(writer_.get())++completed_;else failure_="paired_writer_failed";}catch(...){failure_="paired_writer_exception";}return;
        }
        if(!pending_)return;
        auto hr=c->GetData(ready_.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);if(hr==S_FALSE)return;
        if(FAILED(hr)){failure_="paired_gpu_query";pending_=false;data_={};return;}
        auto& p=data_.planes[index_];D3D11_MAPPED_SUBRESOURCE m{};
        // Allocate before Map so an exception cannot leave a mapped resource.
        if(p.bytes.empty())p.bytes.resize(size_t(p.width)*p.height*p.bpp);
        hr=c->Map(p.staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
        if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return;
        if(FAILED(hr)){failure_="paired_gpu_map";pending_=false;data_={};return;}
        const size_t row=size_t(p.width)*p.bpp;
        for(UINT y=0;y<p.height;++y)memcpy(p.bytes.data()+y*row,static_cast<const uint8_t*>(m.pData)+y*m.RowPitch,row);
        c->Unmap(p.staging.Get(),0);p.staging.Reset();
        if(++index_<data_.planes.size())return;
        pending_=false;ready_.Reset();
        writer_=std::async(std::launch::async,[data=std::move(data_)]()mutable{
            std::filesystem::create_directories(data.folder);JSON files=JSON::array();
            for(auto& p:data.planes){afw_compact_shader::Digest digest{};if(!afw_compact_shader::Hash(p.bytes,digest))return false;
                const auto name=p.name+".bin";std::ofstream f(data.folder/name,std::ios::binary);
                f.write(reinterpret_cast<const char*>(p.bytes.data()),p.bytes.size());f.close();if(!f)return false;
                files.push_back({{"name",p.name},{"file",name},{"width",p.width},{"height",p.height},{"format",p.format},
                    {"bytesPerPixel",p.bpp},{"bytes",p.bytes.size()},{"sha256",afw_compact_shader::Hex(digest)}});p.bytes.clear();}
            data.metadata["files"]=files;data.metadata["complete"]=true;data.metadata["bytes"]=data.bytes;
            std::ofstream f(data.folder/"capture.json");f<<data.metadata.dump(2);f.close();return bool(f);
        });
    }
    void Begin(ID3D11DeviceContext* c,UINT frame,UINT eye,int mode,bool eligible){
        if(active_)throw std::runtime_error("paired_incomplete_frame");
        Poll(c);if(!Enabled()||!eligible||Busy()||!failure_.empty()||mode<0||mode>1||eye>1)return;
        key_=UINT(mode)*2+eye;if(mask_&(1u<<key_))return;
        data_={};data_.folder=root_/(std::string(mode?"reduced-":"native-fed-")+std::to_string(frame)+"-eye"+std::to_string(eye));
        if(std::filesystem::exists(data_.folder))throw std::runtime_error("paired_output_exists");
        data_.metadata={{"schema",1},{"frame",frame},{"realEye",eye},{"targetEye",1-eye},{"nativeReferenceValid",mode==0},
            {"mode",mode?"reduced_afw":"native_render_with_afw_reconstruction"},{"nativePartnerIsScoreOnly",true},
            {"performanceBenchmark",false},{"gpuWaits",false},{"rawValuesPreserved",true}};active_=true;
    }
    void Add(ID3D11DeviceContext* c,const char* name,ID3D11Texture2D* t,const D3D11_BOX* box=nullptr){
        if(!active_)return;if(!t)throw std::runtime_error("paired_missing_texture");
        for(const auto& p:data_.planes)if(p.name==name)throw std::runtime_error("paired_duplicate_plane");
        Ptr<ID3D11Device> d,owner;c->GetDevice(&d);t->GetDevice(&owner);D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);
        if(d!=owner||desc.MipLevels!=1||desc.ArraySize!=1||desc.SampleDesc.Count!=1||(desc.BindFlags&D3D11_BIND_DEPTH_STENCIL))throw std::runtime_error("paired_texture_contract");
        UINT bpp=4;switch(desc.Format){case DXGI_FORMAT_R8_UINT:case DXGI_FORMAT_R8_UNORM:bpp=1;break;
            case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R24G8_TYPELESS:case DXGI_FORMAT_R32_FLOAT:case DXGI_FORMAT_R16G16_FLOAT:break;
            default:throw std::runtime_error("paired_texture_format");}
        const D3D11_BOX rect=box?*box:D3D11_BOX{0,0,0,desc.Width,desc.Height,1};
        if(rect.front||rect.back!=1||rect.right<=rect.left||rect.bottom<=rect.top||rect.right>desc.Width||rect.bottom>desc.Height)throw std::runtime_error("paired_texture_rect");
        desc.Width=rect.right-rect.left;desc.Height=rect.bottom-rect.top;
        const auto bytes=uint64_t(desc.Width)*desc.Height*bpp;
        if(data_.bytes+bytes>BundleLimit||total_+data_.bytes+bytes>TotalLimit)throw std::runtime_error("paired_capture_budget");
        Plane p;p.name=name;p.width=desc.Width;p.height=desc.Height;p.bpp=bpp;p.format=desc.Format;
        desc.BindFlags=desc.MiscFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(d->CreateTexture2D(&desc,nullptr,&p.staging)))throw std::runtime_error("paired_staging_allocation");
        c->CopySubresourceRegion(p.staging.Get(),0,0,0,0,t,0,&rect);data_.bytes+=bytes;data_.planes.push_back(std::move(p));
    }
    void Add(ID3D11DeviceContext* c,const char* name,ID3D11ShaderResourceView* v){
        if(!active_)return;Ptr<ID3D11Resource> r;Ptr<ID3D11Texture2D> t;if(v)v->GetResource(&r);
        if(!r||FAILED(r.As(&t)))throw std::runtime_error("paired_missing_view");Add(c,name,t.Get());
    }
    void Metadata(const char* name,const JSON& value){if(active_)data_.metadata[name]=value;}
    void Finish(ID3D11DeviceContext* c){
        if(!active_)return;if(data_.planes.empty())throw std::runtime_error("paired_empty_bundle");
        Ptr<ID3D11Device> d;c->GetDevice(&d);D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
        if(FAILED(d->CreateQuery(&q,&ready_)))throw std::runtime_error("paired_query_creation");
        c->End(ready_.Get());total_+=data_.bytes;mask_|=1u<<key_;++queued_;active_=false;pending_=true;index_=0;
    }
    JSON Report()const{return {{"enabled",Enabled()},{"queued",queued_},{"completed",completed_},{"keyMask",mask_},
        {"busy",Busy()},{"failure",failure_},{"bytes",total_},{"budgetBytes",TotalLimit},{"folder",root_.string()}};}
};
}
