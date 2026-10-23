#pragma once
#include "AFWCompactTargetRegistry.h"
#include <memory>

// Native copyable color targets are created with their source in the same
// allocation epoch. They differ only in BindFlags=SHADER_RESOURCE. Register
// them by the renderer's explicit parent/copy relationship, never by size.
// This component neither replaces allocations nor switches a live epoch.
namespace afw_compact_copy {
using afw_compact_targets::Ptr;
using afw_compact_targets::Key;
using afw_compact_work::Storage;
struct Rule {uint32_t target=0;D3D11_TEXTURE2D_DESC nativeParent{},compactParent{};Storage storage=Storage::CompactScene;};
struct Binding {uint32_t target=0;ID3D11Texture2D* parent=nullptr;ID3D11Texture2D* copy=nullptr;};
inline D3D11_TEXTURE2D_DESC CopyDescriptor(D3D11_TEXTURE2D_DESC parent){parent.BindFlags=D3D11_BIND_SHADER_RESOURCE;return parent;}
class Set {
    struct Entry {Rule rule;Ptr<ID3D11Texture2D> parent,copy;};
    std::map<uint32_t,Entry> entries_;
    std::unique_ptr<afw_compact_targets::Registry> copies_;
    Ptr<ID3D11Device> device_;uint64_t generation_=0;
    bool Matches(ID3D11Texture2D* object,const D3D11_TEXTURE2D_DESC& desc,Storage storage)const{
        if(!object)return false;afw_compact_work::Identity tag{};UINT size=sizeof(tag);
        D3D11_TEXTURE2D_DESC actual{};object->GetDesc(&actual);Ptr<ID3D11Device> device;object->GetDevice(&device);
        return device==device_&&afw_compact_work::Same(desc,actual)&&
            SUCCEEDED(object->GetPrivateData(afw_compact_work::ResourceTag,&size,&tag))&&size==sizeof(tag)&&
            tag.version==1&&tag.generation==generation_&&tag.storage==storage&&afw_compact_work::Same(actual,tag.desc);
    }
public:
    Set()=default;Set(const Set&)=delete;Set& operator=(const Set&)=delete;
    bool Prepare(ID3D11Device* device,uint64_t generation,const afw_compact_targets::Registry& parents,std::span<const Rule> rules){
        if(device_||!device||!generation||rules.empty()||!parents.Committed())return false;
        std::map<uint32_t,Entry> next;
        std::vector<afw_compact_targets::Rule> children;
        for(const auto& r:rules){
            afw_compact_targets::Rule source{{afw_compact_targets::Kind::Color,r.target},r.storage,false,r.nativeParent,r.compactParent};
            auto parent=parents.Find(source.key);
            if(!afw_compact_targets::Valid(source)||!parent||!next.emplace(r.target,Entry{r,parent,{}}).second)return false;
            source.key.kind=afw_compact_targets::Kind::Provider;
            source.native=CopyDescriptor(source.native);source.compact=CopyDescriptor(source.compact);children.push_back(source);
        }
        device_=device;generation_=generation;
        for(const auto& [id,e]:next)if(!Matches(e.parent.Get(),e.rule.compactParent,e.rule.storage)){Reset();return false;}
        auto registry=std::make_unique<afw_compact_targets::Registry>();
        if(!registry->Prepare(device,generation,children)){Reset();return false;}
        entries_=std::move(next);copies_=std::move(registry);return true;
    }
    // One atomic publication per creation epoch. On failure no child tags are
    // published; the caller may correct the binding list and retry.
    bool Publish(std::span<const Binding> bindings){
        if(!device_||!copies_||copies_->Committed()||bindings.size()!=entries_.size())return false;
        std::set<uint32_t> seen;std::set<ID3D11Texture2D*> objects;
        for(const auto& b:bindings){
            auto found=entries_.find(b.target);
            if(found==entries_.end()||!seen.insert(b.target).second||!b.copy||!objects.insert(b.copy).second||
                b.parent!=found->second.parent.Get()||b.copy==b.parent||
                !Matches(b.parent,found->second.rule.compactParent,found->second.rule.storage))return false;
            D3D11_TEXTURE2D_DESC desc{};b.copy->GetDesc(&desc);Ptr<ID3D11Device> device;b.copy->GetDevice(&device);
            UINT bytes=0;
            if(device!=device_||!afw_compact_work::Same(desc,CopyDescriptor(found->second.rule.compactParent))||
                b.copy->GetPrivateData(afw_compact_work::ResourceTag,&bytes,nullptr)!=DXGI_ERROR_NOT_FOUND)return false;
        }
        for(const auto& [id,e]:entries_)if(objects.contains(e.parent.Get()))return false;
        for(const auto& b:bindings)if(!copies_->Collect({afw_compact_targets::Kind::Provider,b.target},b.copy)){
            Reset();return false;
        }
        if(!copies_->Commit()){Reset();return false;}
        for(const auto& b:bindings)entries_.at(b.target).copy=b.copy;
        return true;
    }
    ID3D11Texture2D* Find(uint32_t target)const{
        auto it=entries_.find(target);if(it==entries_.end())return nullptr;const auto& e=it->second;
        return Matches(e.parent.Get(),e.rule.compactParent,e.rule.storage)&&
            Matches(e.copy.Get(),CopyDescriptor(e.rule.compactParent),e.rule.storage)?e.copy.Get():nullptr;
    }
    bool Copy(ID3D11DeviceContext* context,uint32_t target,ID3D11Resource* destination,ID3D11Resource* source)const{
        auto child=Find(target);if(!child||destination!=child||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        const auto& e=entries_.at(target);Ptr<ID3D11Device> device;context->GetDevice(&device);
        if(source!=e.parent.Get()||device!=device_)return false;
        context->CopyResource(destination,source);return true;
    }
    void Reset(){copies_.reset();entries_.clear();device_.Reset();generation_=0;}
};
}
