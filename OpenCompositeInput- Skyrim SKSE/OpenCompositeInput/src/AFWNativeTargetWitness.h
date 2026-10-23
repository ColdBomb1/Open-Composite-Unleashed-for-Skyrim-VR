#pragma once
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <vector>
#include <cstdint>
#include <cstring>
#include <algorithm>

// Read-only target ownership at the verified VR renderer slots, on the issuing
// thread. It joins native target IDs to public D3D resources in the SAME run.
// Same-sized textures are not classified as scene/UI/history by this witness.
// Native target IDs remain metadata, not compact-domain authorization.
namespace afw_native_targets {
template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
enum class Kind:uint32_t { Color,Depth };
struct Slot {Kind kind{};UINT id=0;Ptr<ID3D11Texture2D> texture;D3D11_TEXTURE2D_DESC descriptor{};};
inline bool Readable(const void* pointer,size_t bytes)noexcept{
    auto p=reinterpret_cast<uintptr_t>(pointer);if(!p||!bytes||p+bytes<p)return false;const auto end=p+bytes;
    while(p<end){MEMORY_BASIC_INFORMATION m{};if(!VirtualQuery(reinterpret_cast<void*>(p),&m,sizeof(m)))return false;
        const DWORD a=m.Protect&0xff;
        if(m.State!=MEM_COMMIT||(m.Protect&PAGE_GUARD)||!(a==PAGE_READONLY||a==PAGE_READWRITE||a==PAGE_WRITECOPY||
            a==PAGE_EXECUTE_READ||a==PAGE_EXECUTE_READWRITE||a==PAGE_EXECUTE_WRITECOPY))return false;
        auto next=reinterpret_cast<uintptr_t>(m.BaseAddress)+m.RegionSize;if(next<=p)return false;p=next;
    }return true;
}
// Keep SEH out of functions with COM RAII. These offsets were verified against
// original allocation workers and V125 receipts, not SE-prefix runtime structs.
inline bool Borrow(void* renderer,Kind kind,UINT id,ID3D11Texture2D*& texture,D3D11_TEXTURE2D_DESC& desc)noexcept{
    texture=nullptr;desc={};if(!renderer||id>=(kind==Kind::Color?125u:21u))return false;
    const size_t offset=kind==Kind::Color?0xa60+id*0x30:0x21d0+id*0x98;
    auto address=reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(renderer)+offset);
    if(!Readable(address,sizeof(texture)))return false;
    __try{memcpy(&texture,address,sizeof(texture));if(!texture)return true;texture->GetDesc(&desc);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){texture=nullptr;return false;}
}
class Snapshot {
    std::vector<Slot> slots_;
    Ptr<ID3D11Texture2D> root_;
    uint64_t generation_=0;
    bool valid_=false;
public:
    Snapshot(){slots_.reserve(146);}
    bool Refresh(ID3D11DeviceContext* context,void* renderer){
        valid_=false;slots_.clear();if(!context||!renderer||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        Ptr<ID3D11Device> device;context->GetDevice(&device);
        for(auto kind:{Kind::Color,Kind::Depth})for(UINT id=0;id<(kind==Kind::Color?125u:21u);++id){
            ID3D11Texture2D* texture=nullptr;D3D11_TEXTURE2D_DESC desc{};if(!Borrow(renderer,kind,id,texture,desc))return false;
            if(!texture)continue;
            Ptr<ID3D11Device> owner;texture->GetDevice(&owner);if(owner!=device||!desc.Width||!desc.Height)return false;
            slots_.push_back({kind,id,texture,desc});
        }
        auto main=std::find_if(slots_.begin(),slots_.end(),[](const auto& s){return s.kind==Kind::Color&&s.id==1;});
        if(main==slots_.end())return false;
        if(main->texture!=root_){root_=main->texture;++generation_;}
        valid_=true;return true;
    }
    bool Valid()const{return valid_;}
    uint64_t Generation()const{return generation_;}
    const auto& Slots()const{return slots_;}
    std::vector<const Slot*> Find(ID3D11Resource* resource)const{
        std::vector<const Slot*> found;if(!valid_||!resource)return found;
        Ptr<ID3D11Texture2D> texture;if(FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture))))return found;
        for(const auto& slot:slots_)if(slot.texture==texture)found.push_back(&slot);return found;
    }
};
}
