#pragma once
#include "AFWCompactSceneInputs.h"
#include <memory>

namespace afw_compact_trial {
// A lease covers the complete immutable finished-eye snapshot. Texture COM
// references alone preserve allocation, but cannot prevent its next overwrite.
// Readers therefore keep a lease until their last queued use/submission.
class FinishedFrameStorage {
public:
    static constexpr UINT PlaneCount=5,MaxBanks=4;
    inline static constexpr DXGI_FORMAT Formats[PlaneCount]{DXGI_FORMAT_R8G8B8A8_UNORM,
        DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R24G8_TYPELESS,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R8G8B8A8_UNORM};
    using Lease=std::shared_ptr<const void>;
    struct Bank {
        Ptr<ID3D11Device> device;
        UINT width=0,height=0,ownedMask=31;uint64_t serial=0;
        std::array<Ptr<ID3D11Texture2D>,PlaneCount> images;
        std::array<Ptr<ID3D11ShaderResourceView>,PlaneCount> views;
        std::array<Lease,PlaneCount> producerLeases;
    };
private:
    std::vector<std::shared_ptr<Bank>> banks_;
    uint64_t serial_=0,allocations_=0;
public:
    static UINT Count(UINT mask){UINT count=0;for(;mask;mask>>=1)count+=mask&1;return count;}
    std::shared_ptr<Bank> Acquire(ID3D11Device* device,UINT width,UINT height,bool& reused,UINT ownedMask=31){
        reused=false;
        if(!device||!width||!height||!ownedMask||(ownedMask&~31u)||width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||
            height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||uint64_t(width)*height*4*PlaneCount>1024ull*1024*1024)return {};
        // Retire only unused incompatible banks. An old-size/device reader can
        // finish safely while a new configuration acquires different storage.
        std::erase_if(banks_,[&](const auto& b){return b.use_count()==1&&
            (b->device.Get()!=device||b->width!=width||b->height!=height||b->ownedMask!=ownedMask);});
        for(auto& b:banks_)if(b.use_count()==1&&b->device.Get()==device&&b->width==width&&b->height==height&&b->ownedMask==ownedMask){
            for(UINT i=0;i<PlaneCount;++i)if(!(ownedMask&(1u<<i))){b->views[i].Reset();b->images[i].Reset();b->producerLeases[i].reset();}
            reused=true;return b;
        }
        // Bounded pressure must reject acquisition, never overwrite a reader.
        if(banks_.size()>=MaxBanks)return {};
        auto next=std::make_shared<Bank>();next->device=device;next->width=width;next->height=height;next->ownedMask=ownedMask;
        D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        for(UINT i=0;i<PlaneCount;++i){
            if(!(ownedMask&(1u<<i)))continue;
            d.Format=Formats[i];D3D11_SHADER_RESOURCE_VIEW_DESC v{};
            v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;v.Texture2D.MipLevels=1;
            v.Format=d.Format==DXGI_FORMAT_R24G8_TYPELESS?DXGI_FORMAT_R24_UNORM_X8_TYPELESS:d.Format;
            if(FAILED(device->CreateTexture2D(&d,nullptr,&next->images[i]))||
                FAILED(device->CreateShaderResourceView(next->images[i].Get(),&v,&next->views[i])))return {};
        }
        next->serial=++serial_;allocations_+=Count(ownedMask);banks_.push_back(next);return next;
    }
    uint64_t Allocations()const{return allocations_;}
    size_t Banks()const{return banks_.size();}
    uint64_t OwnedBytes()const{uint64_t bytes=0;for(const auto& b:banks_)bytes+=uint64_t(b->width)*b->height*4*Count(b->ownedMask);return bytes;}
    uint64_t Bytes()const{uint64_t bytes=0;for(const auto& b:banks_)for(const auto& image:b->images)
        if(image)bytes+=uint64_t(b->width)*b->height*4;return bytes;}
};
}
