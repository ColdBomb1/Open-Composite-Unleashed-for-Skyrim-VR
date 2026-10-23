#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <memory>
#include <new>

// Immutable, UI-free per-eye color. Consumers retain the lease, not just a COM
// reference: a COM reference preserves allocation, but cannot prevent reuse.
// All capture/read commands use the same immediate context. Releasing the last
// consumer allows later ordered GPU commands to overwrite that pool entry.
namespace afw_world {
template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
class Pool;
class Snapshot {
    friend class Pool;
    Ptr<ID3D11DeviceContext> context_;
    std::array<Ptr<ID3D11Texture2D>,2> colors_;
    std::array<Ptr<ID3D11ShaderResourceView>,2> views_;
    unsigned width_=0,height_=0;
    uint32_t sequence_=0;
public:
    // Read-only consumers only. UI composition must use independent outputs.
    ID3D11Texture2D* Color(unsigned eye) const {return eye<2?colors_[eye].Get():nullptr;}
    ID3D11ShaderResourceView* View(unsigned eye) const {return eye<2?views_[eye].Get():nullptr;}
    bool Matches(ID3D11DeviceContext* c,uint32_t sequence,unsigned eye,
        unsigned width,unsigned height,bool flip) const {
        return c && context_.Get()==c && sequence_==sequence && eye<2 &&
            width_==width && height_==height && !flip && Color(eye) && View(eye);
    }
};
using Lease = std::shared_ptr<const Snapshot>;

class Pool {
    // Current + previous cache generations can both be retained when the UI
    // producer starts the next frame. A third entry avoids overwriting either.
    std::array<std::shared_ptr<Snapshot>,3> entries_;
public:
    Lease Capture(ID3D11DeviceContext* c,uint32_t sequence,ID3D11Texture2D* source) try {
        if(!c || !source || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return {};
        D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);
        if(!desc.Width || desc.Width%2 || !desc.Height || desc.MipLevels!=1 ||
            desc.ArraySize!=1 || desc.SampleDesc.Count!=1 ||
            desc.Format!=DXGI_FORMAT_R8G8B8A8_UNORM)return {};
        Ptr<ID3D11Device> device,owner;c->GetDevice(&device);source->GetDevice(&owner);
        if(device!=owner)return {};
        std::shared_ptr<Snapshot>* available=nullptr;
        for(auto& entry:entries_)if(!entry || entry.use_count()==1){
            if(!available)available=&entry;
            if(entry && entry->context_.Get()==c && entry->width_==desc.Width/2 && entry->height_==desc.Height){available=&entry;break;}
        }
        // Bounded pool exhaustion is a cache failure, never permission to write
        // through a retained history lease or to allocate indefinitely.
        if(!available)return {};
        auto& entry=*available;
        if(!entry || entry->context_.Get()!=c || entry->width_!=desc.Width/2 || entry->height_!=desc.Height){
            auto next=std::make_shared<Snapshot>();next->context_=c;
            next->width_=desc.Width/2;next->height_=desc.Height;
            desc.Width/=2;desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            desc.CPUAccessFlags=desc.MiscFlags=0;
            for(unsigned eye=0;eye<2;++eye)
                if(FAILED(device->CreateTexture2D(&desc,nullptr,&next->colors_[eye])) ||
                    FAILED(device->CreateShaderResourceView(next->colors_[eye].Get(),nullptr,&next->views_[eye])))return {};
            entry=std::move(next);
        }
        for(unsigned eye=0;eye<2;++eye){
            D3D11_BOX rect{eye*entry->width_,0,0,(eye+1)*entry->width_,entry->height_,1};
            c->CopySubresourceRegion(entry->colors_[eye].Get(),0,0,0,0,source,0,&rect);
        }
        entry->sequence_=sequence;return entry;
    }catch(const std::bad_alloc&){return {};}
    void Reset(){for(auto& entry:entries_)entry.reset();}
};
}
