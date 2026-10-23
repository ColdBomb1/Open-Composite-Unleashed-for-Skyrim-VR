#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <map>
namespace afw_compact_trial {
// Borrow a producer atlas only while its exported compact images still have
// the identical revision. No native pixels enter this cache.
class ScreenAtlasCache {
public:
    using Images=std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>,2>;
private:
    struct Entry{Microsoft::WRL::ComPtr<ID3D11Texture2D> native;Images compact,atlas;uint64_t revision=0;unsigned mask=0;bool pending=false;};
    std::map<ID3D11Resource*,Entry> entries_;
public:
    void Reset(){entries_.clear();}
    size_t Size()const{return entries_.size();}
    void Stage(ID3D11Texture2D* native,const Images& compact,const Images& atlas,unsigned mask){
        // Diagnostic inputs remain independently constructed.
        if(!native||(mask!=1&&mask!=2))return;
        if(entries_.size()>=128&&!entries_.contains(native))entries_.erase(entries_.begin());
        entries_[native]={native,compact,atlas,0,mask,true};
    }
    void Commit(ID3D11Resource* native,uint64_t revision){
        auto i=entries_.find(native);if(i==entries_.end())return;
        if(!revision||!i->second.pending){entries_.erase(i);return;}
        i->second.revision=revision;i->second.pending=false;
    }
    Images Find(ID3D11Resource* native,const Images& compact,uint64_t revision,unsigned mask)const{
        auto i=entries_.find(native);if(i==entries_.end())return {};
        const auto& e=i->second;
        if(e.pending||!revision||e.revision!=revision||e.mask!=mask||e.compact!=compact)return {};
        return e.atlas;
    }
    void Writing(ID3D11Texture2D* atlas){
        if(!atlas)return;
        for(auto i=entries_.begin();i!=entries_.end();)if(i->second.atlas[0].Get()==atlas||i->second.atlas[1].Get()==atlas)i=entries_.erase(i);else ++i;
    }
};
}
