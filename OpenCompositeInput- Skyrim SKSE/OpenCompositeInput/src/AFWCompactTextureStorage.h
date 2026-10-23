#pragma once
#include "AFWCompactTargetRegistry.h"
#include <memory>

namespace afw_compact_resources {
using afw_compact_shader::Ptr;
using afw_compact_work::Storage;
using ImageLeases=std::array<std::shared_ptr<const void>,2>;
inline unsigned LeaseCount(const ImageLeases& leases){return unsigned(bool(leases[0]))+unsigned(bool(leases[1]));}
// Serialized by the owning immediate-context renderer. A lease protects storage,
// independently of the native key and frame generation. Reuse never imports its
// old pixels as valid producer content; that remains the Map/DepthStream contract.
class TextureStorage {
public:
    struct Image {Ptr<ID3D11Device> device;Ptr<ID3D11Texture2D> texture;D3D11_TEXTURE2D_DESC descriptor{};uint64_t bytes=0,lastUse=0;};
    using Lease=std::shared_ptr<Image>;
private:
    std::vector<Lease> images_;
    uint64_t limit_,clock_=0,allocations_=0,reuses_=0,rejections_=0;
    size_t imageLimit_;
public:
    explicit TextureStorage(uint64_t bytes=3ull*1024*1024*1024,size_t images=192):limit_(bytes),imageLimit_(images){}
    static uint64_t Cost(const D3D11_TEXTURE2D_DESC& d){
        if(!d.Width||!d.Height||d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||d.SampleDesc.Quality||
            d.Usage!=D3D11_USAGE_DEFAULT||d.CPUAccessFlags||d.MiscFlags)return 0;
        UINT bytes=0;
        switch(d.Format){
        case DXGI_FORMAT_R8_UNORM:case DXGI_FORMAT_R8_UINT:bytes=1;break;
        case DXGI_FORMAT_R8G8_UNORM:case DXGI_FORMAT_R16_FLOAT:case DXGI_FORMAT_R16_UNORM:bytes=2;break;
        case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_TYPELESS:case DXGI_FORMAT_R16G16_FLOAT:
        case DXGI_FORMAT_R11G11B10_FLOAT:case DXGI_FORMAT_R32_FLOAT:case DXGI_FORMAT_R32_UINT:
        case DXGI_FORMAT_R32_TYPELESS:case DXGI_FORMAT_R24G8_TYPELESS:bytes=4;break;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R32G32_FLOAT:bytes=8;break;
        case DXGI_FORMAT_R32G32B32A32_FLOAT:case DXGI_FORMAT_R32G32B32A32_UINT:bytes=16;break;
        default:return 0;
        }
        return uint64_t(d.Width)*d.Height*bytes;
    }
    static bool Eligible(const afw_compact_targets::Rule& r){return r.storage==Storage::CompactScene&&Cost(r.compact)!=0;}
    uint64_t Bytes()const{uint64_t bytes=0;for(const auto& i:images_)bytes+=i->bytes;return bytes;}
    size_t Images()const{return images_.size();}
    size_t Pinned()const{size_t n=0;for(const auto& i:images_)n+=i.use_count()>1;return n;}
    uint64_t Allocations()const{return allocations_;}uint64_t Reuses()const{return reuses_;}uint64_t Rejections()const{return rejections_;}
    Lease Acquire(ID3D11Device* device,const afw_compact_targets::Rule& rule){
        const auto bytes=Cost(rule.compact);
        if(!device||!afw_compact_targets::Valid(rule)||!Eligible(rule)||bytes>limit_){++rejections_;return {};}
        for(auto& i:images_)if(i.use_count()==1&&i->device.Get()==device&&afw_compact_work::Same(i->descriptor,rule.compact)){
            i->lastUse=++clock_;++reuses_;return i;
        }
        // Retire free storage only. Old-size/device readers can finish without
        // being overwritten; pressure rejects rather than stealing their image.
        std::erase_if(images_,[&](const auto& i){return i.use_count()==1&&i->device.Get()!=device;});
        while(images_.size()>=imageLimit_||Bytes()+bytes>limit_){
            auto victim=images_.end();
            for(auto i=images_.begin();i!=images_.end();++i)if(i->use_count()==1&&
                (victim==images_.end()||(*i)->lastUse<(*victim)->lastUse))victim=i;
            if(victim==images_.end()){++rejections_;return {};}
            images_.erase(victim);
        }
        auto next=std::make_shared<Image>();next->device=device;next->descriptor=rule.compact;next->bytes=bytes;
        if(FAILED(device->CreateTexture2D(&rule.compact,nullptr,&next->texture))){++rejections_;return {};}
        next->lastUse=++clock_;++allocations_;images_.push_back(next);return next;
    }
};
}
