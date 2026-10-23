#pragma once
#include "AFWCompactWorkDomain.h"
#include <map>
#include <set>
#include <vector>

// Ownership transaction at a creation boundary. The caller supplies reviewed
// producer rules; this registry never decides that equal-size textures belong
// to the scene. It validates every object before publishing any resource tag.
// A controller still needs complete shader/history/presentation readiness
// before using these objects in Skyrim's compact creation epoch.
namespace afw_compact_targets {
using afw_compact_work::Storage;
template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
enum class Kind:uint32_t { Color,Depth,Provider };
struct Key {
    Kind kind{};uint32_t id=0;
    auto operator<=>(const Key&)const=default;
};
struct Rule {
    Key key{};
    Storage storage=Storage::IndependentNative;
    bool fullMipChain=false; // Reviewed producer requested the complete chain.
    D3D11_TEXTURE2D_DESC native{},compact{};
    bool sampledDepthOnly=false; // Private shader input, never a raster DSV.
};
inline uint32_t MipCount(uint32_t width,uint32_t height){
    uint32_t count=0;for(auto size=std::max(width,height);size;size>>=1)++count;return count;
}
inline bool Valid(const Rule& rule){
    const auto& n=rule.native;const auto& c=rule.compact;
    if(unsigned(rule.key.kind)>unsigned(Kind::Provider)||
       (rule.key.kind==Kind::Color&&rule.key.id>=125)||
       (rule.key.kind==Kind::Depth&&rule.key.id>=21)||
       !n.Width||!n.Height||!n.MipLevels||!n.ArraySize||!n.SampleDesc.Count||
       !c.Width||!c.Height||!c.MipLevels||!c.ArraySize||!c.SampleDesc.Count)return false;
    if(rule.storage==Storage::IndependentNative)return !rule.sampledDepthOnly&&afw_compact_work::Same(n,c);
    if(rule.storage!=Storage::CompactScene||c.Width>n.Width||c.Height!=n.Height||
       c.ArraySize!=1||c.SampleDesc.Count!=1||c.Usage!=D3D11_USAGE_DEFAULT||
       (c.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE))return false;
    auto rest=c;rest.Width=n.Width;
    if(rule.sampledDepthOnly){
        if(rule.key.kind!=Kind::Depth||!(n.BindFlags&D3D11_BIND_DEPTH_STENCIL)||
           !(n.BindFlags&D3D11_BIND_SHADER_RESOURCE)||c.BindFlags!=(n.BindFlags&~D3D11_BIND_DEPTH_STENCIL)||
           (n.Format!=DXGI_FORMAT_R24G8_TYPELESS&&n.Format!=DXGI_FORMAT_R32_TYPELESS))return false;
        rest.BindFlags=n.BindFlags;
    }
    if(rule.fullMipChain){
        if(n.MipLevels!=MipCount(n.Width,n.Height)||c.MipLevels!=MipCount(c.Width,c.Height))return false;
        rest.MipLevels=n.MipLevels;
    }
    // Format, access, mip allocation and all other properties stay with the
    // actual producer. A shader-only depth companion may additionally omit
    // the raster binding capability; its original identity still owns depth.
    if(!afw_compact_work::Same(n,rest))return false;
    return c.MipLevels<=MipCount(c.Width,c.Height);
}
class Registry {
    struct Entry {Rule rule;Ptr<ID3D11Texture2D> object;};
    std::map<Key,Entry> entries_;
    std::vector<Ptr<ID3D11Texture2D>> published_;
    Ptr<ID3D11Device> device_;
    uint64_t generation_=0;
    bool committed_=false;
    void Revoke(){
        for(const auto& object:published_){
            afw_compact_work::Identity id{};UINT size=sizeof(id);
            if(SUCCEEDED(object->GetPrivateData(afw_compact_work::ResourceTag,&size,&id))&&
               size==sizeof(id)&&id.version==1&&id.generation==generation_)
                object->SetPrivateData(afw_compact_work::ResourceTag,0,nullptr);
        }
        published_.clear();committed_=false;
    }
public:
    Registry()=default;Registry(const Registry&)=delete;Registry& operator=(const Registry&)=delete;
    ~Registry(){Reset();}
    bool Prepare(ID3D11Device* device,uint64_t generation,std::span<const Rule> rules){
        if(device_||!device||!generation||rules.empty())return false;
        std::map<Key,Entry> checked;
        for(const auto& rule:rules)if(!Valid(rule)||!checked.emplace(rule.key,Entry{rule,{}}).second)return false;
        entries_=std::move(checked);device_=device;generation_=generation;return true;
    }
    bool Collect(Key key,ID3D11Texture2D* object){
        if(!device_||committed_||!object)return false;
        auto found=entries_.find(key);if(found==entries_.end()||found->second.object)return false;
        D3D11_TEXTURE2D_DESC desc{};object->GetDesc(&desc);Ptr<ID3D11Device> owner;object->GetDevice(&owner);
        if(owner!=device_||!afw_compact_work::Same(desc,found->second.rule.compact))return false;
        for(const auto& [otherKey,other]:entries_)if(other.object.Get()==object&&other.rule.storage!=found->second.rule.storage)return false;
        // The object may not already belong to a different creation owner.
        afw_compact_work::Identity id{};UINT size=sizeof(id);
        if(SUCCEEDED(object->GetPrivateData(afw_compact_work::ResourceTag,&size,&id)))return false;
        found->second.object=object;return true;
    }
    bool Commit(){
        if(!device_||committed_)return false;
        std::set<ID3D11Texture2D*> unique;
        for(const auto& [key,entry]:entries_){
            if(!entry.object)return false;
            D3D11_TEXTURE2D_DESC desc{};entry.object->GetDesc(&desc);
            if(!afw_compact_work::Same(desc,entry.rule.compact))return false;
            if(unique.insert(entry.object.Get()).second){
                afw_compact_work::Identity id{};UINT size=sizeof(id);
                if(SUCCEEDED(entry.object->GetPrivateData(afw_compact_work::ResourceTag,&size,&id)))return false;
            }
        }
        // All allocation objects are known before publishing. Aliased target
        // IDs share one tag on the underlying texture, including mip aliases.
        published_.reserve(unique.size());unique.clear();
        for(const auto& [key,entry]:entries_)if(unique.insert(entry.object.Get()).second){
            if(!afw_compact_work::Tag(entry.object.Get(),entry.rule.storage,generation_)){Revoke();return false;}
            published_.push_back(entry.object);
        }
        committed_=true;return true;
    }
    ID3D11Texture2D* Find(Key key)const{
        if(!committed_)return nullptr;auto found=entries_.find(key);
        return found==entries_.end()?nullptr:found->second.object.Get();
    }
    bool Committed()const{return committed_;}
    size_t Targets()const{return entries_.size();}
    size_t Allocations()const{return published_.size();}
    void Reset(){Revoke();entries_.clear();device_.Reset();generation_=0;}
};
}
