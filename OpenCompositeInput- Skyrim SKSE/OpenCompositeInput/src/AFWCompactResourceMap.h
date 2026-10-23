#pragma once
#include "AFWCompactTargetRegistry.h"
#include "AFWCompactTextureStorage.h"
#include <unordered_map>

// Companion allocations for the native/compact comparison run. Native objects
// are keys, never destinations. Rules come from producer ownership, not size or
// the currently bound shader. The same map can subsequently serve compact-only
// commands while the engine retains its public D3D object handles.
namespace afw_compact_resources {
using afw_compact_shader::Ptr;
using afw_compact_work::Storage;
struct Allocation {
    ID3D11Texture2D* native=nullptr;
    afw_compact_targets::Rule rule{};
};
struct BufferAllocation {ID3D11Buffer* native=nullptr;D3D11_BUFFER_DESC descriptor{};};
class Map;
// Only a map can mint this move-only ownership token. Detaching removes the
// writable mapping before a finished frame can retain the texture without a copy.
class DetachedImage {
    friend class Map;
    Ptr<ID3D11Texture2D> image_;TextureStorage::Lease lease_;uint64_t generation_=0;
    DetachedImage(Ptr<ID3D11Texture2D> image,TextureStorage::Lease lease,uint64_t generation):image_(std::move(image)),lease_(std::move(lease)),generation_(generation){}
public:
    struct Ownership {Ptr<ID3D11Texture2D> image;std::shared_ptr<const void> lease;};
    DetachedImage()=default;
    DetachedImage(const DetachedImage&)=delete;DetachedImage& operator=(const DetachedImage&)=delete;
    DetachedImage(DetachedImage&&)=default;DetachedImage& operator=(DetachedImage&&)=default;
    ID3D11Texture2D* Texture()const{return image_.Get();}
    uint64_t Generation()const{return generation_;}
    Ownership Take(){generation_=0;return {std::move(image_),std::move(lease_)};}
};
class Map {
    struct Image {Ptr<ID3D11Texture2D> native,compact;afw_compact_targets::Rule rule;TextureStorage::Lease lease;};
    struct View {Ptr<ID3D11View> native,compact;};
    struct Buffer {Ptr<ID3D11Buffer> native,compact;D3D11_BUFFER_DESC descriptor;};
    Ptr<ID3D11Device> device_;
    std::shared_ptr<TextureStorage> storage_;
    std::unordered_map<ID3D11Resource*,Image> images_;
    std::unordered_map<ID3D11Resource*,Buffer> buffers_;
    std::unordered_map<ID3D11Resource*,Ptr<ID3D11Resource>> reads_;
    std::unordered_map<ID3D11View*,View> views_;
    uint64_t generation_=0;
    unsigned leases_=0;
    bool Owner(ID3D11DeviceChild* object)const{
        Ptr<ID3D11Device> owner;if(object)object->GetDevice(&owner);return owner&&owner==device_;
    }
    template<class T>bool FindView(T* native,Ptr<T>& compact){
        compact.Reset();if(!native)return true;
        auto found=views_.find(native);
        return found!=views_.end()&&SUCCEEDED(found->second.compact.As(&compact));
    }
    template<class T>bool Remember(T* native,Ptr<T>& compact){
        if(!compact)return false;views_.emplace(native,View{native,compact});return true;
    }
public:
    Map()=default;Map(const Map&)=delete;Map& operator=(const Map&)=delete;
    ~Map(){Reset();}
    // Atomic publication: invalid aliases or a failed allocation leave this map
    // empty. Independent-size *owned* post outputs also get separate storage;
    // shared shadows, assets and UI are admitted only through ReadOnly().
    bool Prepare(ID3D11Device* device,uint64_t generation,std::span<const Allocation> allocations,
                 std::span<const BufferAllocation> buffers={},std::shared_ptr<TextureStorage> storage={}){
        if(device_||!device||!generation||(allocations.empty()&&buffers.empty()))return false;
        std::unordered_map<ID3D11Resource*,Image> pending;
        std::unordered_map<ID3D11Resource*,Buffer> pendingBuffers;
        for(const auto& a:allocations){
            if(!a.native||!afw_compact_targets::Valid(a.rule))return false;
            Ptr<ID3D11Device> owner;a.native->GetDevice(&owner);
            D3D11_TEXTURE2D_DESC actual{};a.native->GetDesc(&actual);
            if(owner.Get()!=device||!afw_compact_work::Same(actual,a.rule.native)||
               actual.Usage!=D3D11_USAGE_DEFAULT||actual.CPUAccessFlags||
               (actual.MiscFlags&(D3D11_RESOURCE_MISC_SHARED|D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX|
                                 D3D11_RESOURCE_MISC_SHARED_NTHANDLE)))return false;
            auto found=pending.find(a.native);
            if(found!=pending.end()){
                if(found->second.rule.storage!=a.rule.storage||
                   !afw_compact_work::Same(found->second.rule.compact,a.rule.compact))return false;
                continue;
            }
            Ptr<ID3D11Texture2D> compact;TextureStorage::Lease lease;
            if(storage&&TextureStorage::Eligible(a.rule)){
                lease=storage->Acquire(device,a.rule);if(!lease)return false;compact=lease->texture;
            }else if(FAILED(device->CreateTexture2D(&a.rule.compact,nullptr,&compact)))return false;
            if(!afw_compact_work::Tag(compact.Get(),a.rule.storage,generation))return false;
            pending.emplace(a.native,Image{a.native,compact,a.rule,std::move(lease)});
        }
        for(const auto& a:buffers){
            if(!a.native||pendingBuffers.contains(a.native))return false;
            D3D11_BUFFER_DESC actual{};a.native->GetDesc(&actual);Ptr<ID3D11Device> owner;a.native->GetDevice(&owner);
            if(owner.Get()!=device||memcmp(&actual,&a.descriptor,sizeof(actual))||
               (actual.Usage!=D3D11_USAGE_DEFAULT&&actual.Usage!=D3D11_USAGE_STAGING)||
               (actual.MiscFlags&~(D3D11_RESOURCE_MISC_BUFFER_STRUCTURED|D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS)))return false;
            Ptr<ID3D11Buffer> compact;
            if(FAILED(device->CreateBuffer(&a.descriptor,nullptr,&compact)))return false;
            pendingBuffers.emplace(a.native,Buffer{a.native,compact,a.descriptor});
        }
        images_=std::move(pending);buffers_=std::move(pendingBuffers);device_=device;storage_=std::move(storage);generation_=generation;return true;
    }
    bool ReadOnly(ID3D11Resource* resource){
        if(!device_||leases_||!Owner(resource)||Contains(resource))return false;
        reads_.try_emplace(resource,resource);return true;
    }
    // Add newly observed producers between commands. Existing companions and
    // cached views retain their identities; a live binding lease forbids it.
    bool Extend(std::span<const Allocation> allocations,std::span<const BufferAllocation> buffers={}){
        if(!device_||leases_)return false;
        for(const auto& a:allocations)if(Contains(a.native))return false;
        for(const auto& a:buffers)if(Contains(a.native))return false;
        Map pending;if(!pending.Prepare(device_.Get(),generation_,allocations,buffers,storage_))return false;
        for(const auto& a:allocations)reads_.erase(a.native);
        for(const auto& a:buffers)reads_.erase(a.native);
        images_.merge(pending.images_);buffers_.merge(pending.buffers_);return true;
    }
    uint64_t Generation()const{return generation_;}
    bool Busy()const{return leases_!=0;}
    ID3D11Device* Device()const{return device_.Get();}
    size_t Images()const{return images_.size();}
    size_t Views()const{return views_.size();}
    // Retire an expendable companion between commands. Also drop cached views
    // so a later allocation under the same native identity cannot find old storage.
    bool Retire(ID3D11Resource* native){
        if(leases_)return false;
        auto found=images_.find(native);if(found==images_.end())return false;
        for(auto i=views_.begin();i!=views_.end();){
            Ptr<ID3D11Resource> resource;i->second.native->GetResource(&resource);
            if(resource.Get()==native)i=views_.erase(i);else ++i;
        }
        found->second.compact->SetPrivateData(afw_compact_work::ResourceTag,0,nullptr);
        images_.erase(found);return true;
    }
    bool Contains(ID3D11Resource* resource)const{return images_.contains(resource)||buffers_.contains(resource);}
    ID3D11Resource* Resource(ID3D11Resource* native)const{
        if(auto t=Texture(native))return t;
        auto b=buffers_.find(native);return b==buffers_.end()?nullptr:b->second.compact.Get();
    }
    ID3D11Texture2D* Texture(ID3D11Resource* native)const{
        auto found=images_.find(native);return found==images_.end()?nullptr:found->second.compact.Get();
    }
    std::shared_ptr<const void> Pin(ID3D11Resource* native)const{
        auto found=images_.find(native);return found==images_.end()?nullptr:found->second.lease;
    }
    bool CanDetach(ID3D11Resource* native,ID3D11Texture2D* expected)const{
        return !leases_&&expected&&Texture(native)==expected;
    }
    DetachedImage Detach(ID3D11Resource* native,ID3D11Texture2D* expected){
        if(!CanDetach(native,expected))return {};
        Ptr<ID3D11Texture2D> image=expected;auto lease=images_.at(native).lease;const auto generation=generation_;
        if(!Retire(native))return {};
        return DetachedImage(std::move(image),std::move(lease),generation);
    }
    bool Acquire(uint64_t generation){if(!device_||generation!=generation_||leases_)return false;++leases_;return true;}
    void Release(){if(leases_)--leases_;}
    bool Reset(){
        if(leases_)return false;
        for(auto& [key,i]:images_)i.compact->SetPrivateData(afw_compact_work::ResourceTag,0,nullptr);
        views_.clear();reads_.clear();images_.clear();buffers_.clear();device_.Reset();storage_.reset();generation_=0;return true;
    }
    bool Resolve(ID3D11ShaderResourceView* native,Ptr<ID3D11ShaderResourceView>& compact){
        if(FindView(native,compact))return true;if(!Owner(native))return false;
        Ptr<ID3D11Resource> r;native->GetResource(&r);auto found=images_.find(r.Get());
        if(auto b=buffers_.find(r.Get());b!=buffers_.end()){
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};native->GetDesc(&desc);
            if(FAILED(device_->CreateShaderResourceView(b->second.compact.Get(),&desc,&compact)))return false;
            return Remember(native,compact);
        }
        if(found==images_.end()){
            if(!reads_.contains(r.Get()))return false;compact=native;return true;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC d{};native->GetDesc(&d);
        auto& i=found->second;UINT* first=nullptr;UINT* count=nullptr;
        if(d.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2D){first=&d.Texture2D.MostDetailedMip;count=&d.Texture2D.MipLevels;}
        else if(d.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2DARRAY&&i.rule.storage==Storage::IndependentNative){
            first=&d.Texture2DArray.MostDetailedMip;count=&d.Texture2DArray.MipLevels;
        }else if(d.ViewDimension==D3D11_SRV_DIMENSION_TEXTURECUBE&&i.rule.storage==Storage::IndependentNative){
            first=&d.TextureCube.MostDetailedMip;count=&d.TextureCube.MipLevels;
        }else return false;
        if(*first>=i.rule.compact.MipLevels)return false;
        // A view reaching the native chain end reaches the compact chain end.
        // Explicit subranges must exist unchanged; never clamp their base mip.
        if(*count==UINT(-1)||uint64_t(*first)+*count==i.rule.native.MipLevels)
            *count=i.rule.compact.MipLevels-*first;
        else if(!*count||uint64_t(*first)+*count>i.rule.compact.MipLevels)return false;
        if(FAILED(device_->CreateShaderResourceView(i.compact.Get(),&d,&compact)))return false;
        return Remember(native,compact);
    }
    bool Resolve(ID3D11RenderTargetView* native,Ptr<ID3D11RenderTargetView>& compact){
        if(FindView(native,compact))return true;if(!Owner(native))return false;
        Ptr<ID3D11Resource> r;native->GetResource(&r);auto found=images_.find(r.Get());if(found==images_.end())return false;
        D3D11_RENDER_TARGET_VIEW_DESC d{};native->GetDesc(&d);const auto& i=found->second;
        if(d.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D){if(d.Texture2D.MipSlice>=i.rule.compact.MipLevels)return false;}
        else if(d.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2DARRAY||i.rule.storage!=Storage::IndependentNative||
                d.Texture2DArray.MipSlice>=i.rule.compact.MipLevels)return false;
        if(FAILED(device_->CreateRenderTargetView(i.compact.Get(),&d,&compact)))return false;
        return Remember(native,compact);
    }
    bool Resolve(ID3D11DepthStencilView* native,Ptr<ID3D11DepthStencilView>& compact){
        if(FindView(native,compact))return true;if(!Owner(native))return false;
        Ptr<ID3D11Resource> r;native->GetResource(&r);auto found=images_.find(r.Get());if(found==images_.end())return false;
        D3D11_DEPTH_STENCIL_VIEW_DESC d{};native->GetDesc(&d);const auto& i=found->second;
        if(i.rule.sampledDepthOnly)return false;
        if(d.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D){if(d.Texture2D.MipSlice>=i.rule.compact.MipLevels)return false;}
        else if(d.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2DARRAY||i.rule.storage!=Storage::IndependentNative||
                d.Texture2DArray.MipSlice>=i.rule.compact.MipLevels)return false;
        if(FAILED(device_->CreateDepthStencilView(i.compact.Get(),&d,&compact)))return false;
        return Remember(native,compact);
    }
    bool Resolve(ID3D11UnorderedAccessView* native,Ptr<ID3D11UnorderedAccessView>& compact){
        if(FindView(native,compact))return true;if(!Owner(native))return false;
        Ptr<ID3D11Resource> r;native->GetResource(&r);auto found=images_.find(r.Get());
        if(auto b=buffers_.find(r.Get());b!=buffers_.end()){
            D3D11_UNORDERED_ACCESS_VIEW_DESC desc{};native->GetDesc(&desc);
            // Append/counter owners require explicit initial-count tracking.
            if(desc.ViewDimension!=D3D11_UAV_DIMENSION_BUFFER||
               (desc.Buffer.Flags&(D3D11_BUFFER_UAV_FLAG_APPEND|D3D11_BUFFER_UAV_FLAG_COUNTER))||
               FAILED(device_->CreateUnorderedAccessView(b->second.compact.Get(),&desc,&compact)))return false;
            return Remember(native,compact);
        }
        if(found==images_.end())return false;
        D3D11_UNORDERED_ACCESS_VIEW_DESC d{};native->GetDesc(&d);const auto& i=found->second;
        if(d.ViewDimension==D3D11_UAV_DIMENSION_TEXTURE2D){if(d.Texture2D.MipSlice>=i.rule.compact.MipLevels)return false;}
        else if(d.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2DARRAY||i.rule.storage!=Storage::IndependentNative||
                d.Texture2DArray.MipSlice>=i.rule.compact.MipLevels)return false;
        if(FAILED(device_->CreateUnorderedAccessView(i.compact.Get(),&d,&compact)))return false;
        return Remember(native,compact);
    }
    // Whole-resource copies only. A width change must never be implemented as
    // an accidental native-eye crop or a copy into the visible native image.
    bool Copy(ID3D11DeviceContext* c,ID3D11Resource* destination,ID3D11Resource* source){
        if(leases_||!Owner(c)||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        auto db=buffers_.find(destination),sb=buffers_.find(source);
        if(db!=buffers_.end()||sb!=buffers_.end()){
            if(db==buffers_.end()||sb==buffers_.end()||db==sb||
               db->second.descriptor.ByteWidth!=sb->second.descriptor.ByteWidth)return false;
            c->CopyResource(db->second.compact.Get(),sb->second.compact.Get());return true;
        }
        auto d=images_.find(destination),s=images_.find(source);
        if(d==images_.end()||s==images_.end()||d==s)return false;
        auto compatible=[](D3D11_TEXTURE2D_DESC a,D3D11_TEXTURE2D_DESC b){
            a.BindFlags=b.BindFlags=0;a.MiscFlags=b.MiscFlags=0;
            return afw_compact_work::Same(a,b);
        };
        if(!compatible(d->second.rule.native,s->second.rule.native)||
           !compatible(d->second.rule.compact,s->second.rule.compact))return false;
        c->CopyResource(d->second.compact.Get(),s->second.compact.Get());return true;
    }
    // Qualified provider compression path: one uint4 is one 4x4 BC6H block.
    // Keep all faces/mips and the original bit pattern, with no color conversion.
    bool CopyBC6HBlocks(ID3D11DeviceContext* c,ID3D11Resource* destination,ID3D11Resource* source){
        if(leases_||!Owner(c)||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        auto d=images_.find(destination),s=images_.find(source);
        if(d==images_.end()||s==images_.end()||d==s||
           d->second.rule.storage!=Storage::IndependentNative||s->second.rule.storage!=Storage::IndependentNative)return false;
        const auto& a=d->second.rule.compact;const auto& b=s->second.rule.compact;
        if((a.Format!=DXGI_FORMAT_BC6H_UF16&&a.Format!=DXGI_FORMAT_BC6H_SF16)||b.Format!=DXGI_FORMAT_R32G32B32A32_UINT||
           a.MipLevels!=b.MipLevels||a.ArraySize!=b.ArraySize||a.SampleDesc.Count!=1||b.SampleDesc.Count!=1)return false;
        for(UINT m=0;m<a.MipLevels;++m)if((std::max(1u,a.Width>>m)+3)/4!=std::max(1u,b.Width>>m)||
            (std::max(1u,a.Height>>m)+3)/4!=std::max(1u,b.Height>>m))return false;
        c->CopyResource(d->second.compact.Get(),s->second.compact.Get());return true;
    }
    // Only complete mip/face transfers have been qualified. Subresource IDs
    // contain the native mip count, so remap the face when the chain shrinks.
    bool CopySubresource(ID3D11DeviceContext* c,ID3D11Resource* destination,UINT dstSub,ID3D11Resource* source,UINT srcSub){
        if(leases_||!Owner(c)||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        auto d=images_.find(destination),s=images_.find(source);
        if(d==images_.end()||s==images_.end())return false;
        auto sub=[](const Image& i,UINT original,UINT& compact,UINT& width,UINT& height){
            const auto& n=i.rule.native;const auto& c=i.rule.compact;const UINT mip=original%n.MipLevels,face=original/n.MipLevels;
            if(face>=n.ArraySize||mip>=c.MipLevels)return false;
            compact=face*c.MipLevels+mip;width=std::max(1u,c.Width>>mip);height=std::max(1u,c.Height>>mip);return true;
        };
        UINT ds=0,ss=0,dw=0,dh=0,sw=0,sh=0;
        if(!sub(d->second,dstSub,ds,dw,dh)||!sub(s->second,srcSub,ss,sw,sh)||
           (d==s&&ds==ss)||dw!=sw||dh!=sh||d->second.rule.compact.Format!=s->second.rule.compact.Format||
           d->second.rule.compact.SampleDesc.Count!=1||s->second.rule.compact.SampleDesc.Count!=1)return false;
        c->CopySubresourceRegion(d->second.compact.Get(),ds,0,0,0,s->second.compact.Get(),ss,nullptr);return true;
    }
};
}
