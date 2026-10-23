#pragma once
#include "AFWCompactTargetRegistry.h"

// Lazy provider images cannot join the startup all-targets transaction: some
// are first allocated by a post pass. Adopt only a caller-identified semantic
// output of a prepared pass, derived from a registered parent. No caller RVA,
// texture size heuristic, or provider-private object layout is used here.
// This only owns image identity. It does not authorize a shader/dispatch or
// grant whole-pipeline readiness.
namespace afw_compact_derived {
using afw_compact_targets::Ptr;
using afw_compact_targets::Storage;
struct Rule {
    uint32_t role=0;
    D3D11_TEXTURE2D_DESC nativeParent{},nativeOutput{},compactParent{};
};
inline bool Valid(const Rule& r){
    if(!r.role)return false;
    afw_compact_targets::Rule parent{};
    parent.key={afw_compact_targets::Kind::Provider,r.role};parent.storage=Storage::CompactScene;
    parent.native=r.nativeParent;parent.compact=r.compactParent;
    if(!afw_compact_targets::Valid(parent))return false;
    // Qualified providers copy the complete parent descriptor and override
    // only format/bind flags. Subrects, downsampled images, mip changes and
    // temporal ownership need their own contracts, never silent acceptance.
    auto output=r.nativeOutput;output.Format=r.nativeParent.Format;output.BindFlags=r.nativeParent.BindFlags;
    return afw_compact_work::Same(output,r.nativeParent)&&r.nativeOutput.Format!=DXGI_FORMAT_UNKNOWN&&
        (r.nativeOutput.BindFlags&(D3D11_BIND_RENDER_TARGET|D3D11_BIND_UNORDERED_ACCESS))&&
        (r.nativeOutput.BindFlags&D3D11_BIND_SHADER_RESOURCE);
}
inline D3D11_TEXTURE2D_DESC Output(const Rule& r){
    auto output=r.compactParent;output.Format=r.nativeOutput.Format;output.BindFlags=r.nativeOutput.BindFlags;return output;
}
struct Binding {uint32_t role=0;ID3D11Texture2D* parent=nullptr;ID3D11Texture2D* output=nullptr;};
class Set {
    struct Entry {Rule rule;Ptr<ID3D11Texture2D> parent,output;};
    Ptr<ID3D11Device> device_;uint64_t generation_=0;
    std::map<uint32_t,Entry> entries_;
    bool Owns(ID3D11Texture2D* texture)const{
        for(const auto& [key,entry]:entries_)if(entry.output.Get()==texture)return true;return false;
    }
    bool TagMatches(ID3D11Texture2D* texture,const D3D11_TEXTURE2D_DESC& expected)const{
        afw_compact_work::Identity identity{};UINT size=sizeof(identity);
        return SUCCEEDED(texture->GetPrivateData(afw_compact_work::ResourceTag,&size,&identity))&&size==sizeof(identity)&&
            identity.version==1&&identity.storage==Storage::CompactScene&&identity.generation==generation_&&
            afw_compact_work::Same(identity.desc,expected);
    }
    bool Description(ID3D11Texture2D* texture,const D3D11_TEXTURE2D_DESC& expected)const{
        if(!texture)return false;D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
        Ptr<ID3D11Device> device;texture->GetDevice(&device);
        return device==device_&&afw_compact_work::Same(desc,expected);
    }
    void Revoke(ID3D11Texture2D* texture)const{
        if(!texture)return;D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
        if(TagMatches(texture,desc))texture->SetPrivateData(afw_compact_work::ResourceTag,0,nullptr);
    }
public:
    Set()=default;Set(const Set&)=delete;Set& operator=(const Set&)=delete;
    ~Set(){Reset();}
    bool Prepare(ID3D11Device* device,uint64_t generation,std::span<const Rule> rules){
        if(device_||!device||!generation||rules.empty())return false;
        std::map<uint32_t,Entry> entries;
        for(const auto& r:rules)if(!Valid(r)||!entries.emplace(r.role,Entry{r,{},{}}).second)return false;
        entries_=std::move(entries);device_=device;generation_=generation;return true;
    }
    // The full semantic group publishes atomically. A changed output retires
    // only our old output tag. Parent tags belong to the root registry.
    bool Refresh(std::span<const Binding> bindings){
        if(!device_||bindings.size()!=entries_.size())return false;
        std::set<uint32_t> roles;std::set<ID3D11Texture2D*> objects;
        for(const auto& b:bindings){
            const auto found=entries_.find(b.role);
            if(found==entries_.end()||!roles.insert(b.role).second||!objects.insert(b.output).second||b.output==b.parent)return false;
            const auto& r=found->second.rule;
            if(!Description(b.parent,r.compactParent)||!TagMatches(b.parent,r.compactParent)||!Description(b.output,Output(r)))return false;
            UINT size=0;const auto tag=b.output->GetPrivateData(afw_compact_work::ResourceTag,&size,nullptr);
            if(tag!=DXGI_ERROR_NOT_FOUND&&(!Owns(b.output)||!TagMatches(b.output,Output(r))))return false;
        }
        // Do not let one group's new output alias a parent of another role.
        for(const auto& b:bindings)if(objects.contains(b.parent))return false;
        auto next=entries_;
        for(const auto& b:bindings){auto& entry=next.at(b.role);entry.parent=b.parent;entry.output=b.output;}
        std::vector<ID3D11Texture2D*> published;published.reserve(bindings.size());
        for(const auto& b:bindings)if(!Owns(b.output)){
            if(!afw_compact_work::Tag(b.output,Storage::CompactScene,generation_)){
                for(auto p:published)Revoke(p);return false;
            }
            published.push_back(b.output);
        }
        // Retain all new references before dropping any old references.
        for(const auto& [role,entry]:entries_)if(entry.output&&!objects.contains(entry.output.Get()))Revoke(entry.output.Get());
        entries_=std::move(next);return true;
    }
    ID3D11Texture2D* Find(uint32_t role)const{
        const auto i=entries_.find(role);if(i==entries_.end()||!i->second.output)return nullptr;
        const auto& e=i->second;
        // Root reset invalidates lazy children immediately, even before the
        // controller has destroyed this set's retained references.
        return TagMatches(e.parent.Get(),e.rule.compactParent)&&TagMatches(e.output.Get(),Output(e.rule))?e.output.Get():nullptr;
    }
    void Reset(){for(const auto& [role,entry]:entries_)Revoke(entry.output.Get());entries_.clear();device_.Reset();generation_=0;}
};
}
