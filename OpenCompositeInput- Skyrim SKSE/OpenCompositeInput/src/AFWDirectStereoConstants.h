#pragma once
#include "AFWNativeResourceObserver.h"
#include <map>
#include <vector>
#include <cstring>
namespace afw_direct {
// CPU upload witness only. No staging buffers, GPU copies, or Map-for-read.
// GPU writes and unobserved command lists revoke the witness. Object retention
// prevents pointer reuse from accepting data from a destroyed buffer.
class Constants {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Entry{Ptr<ID3D11Buffer> object;std::vector<uint8_t> bytes;const void* mapped=nullptr;bool valid=false,write=false;};
    std::map<ID3D11Resource*,Entry> entries_;
public:
    const std::vector<uint8_t>* Bytes(ID3D11Buffer* b)const{
        auto i=entries_.find(b);return i!=entries_.end()&&i->second.valid?&i->second.bytes:nullptr;
    }
    size_t Tracked()const{return entries_.size();}
    void Observe(const afw_native_resource::Operation& op){
        using K=afw_native_resource::Kind;
        if(op.kind==K::CommandList){for(auto& [_,v]:entries_)v.valid=false;return;}
        if(!op.destination)return;
        auto it=entries_.find(op.destination);
        if(it==entries_.end()){
            if(entries_.size()>=512||(op.kind!=K::Map&&op.kind!=K::Update&&op.kind!=K::Update1))return;
            Ptr<ID3D11Buffer> b;if(FAILED(op.destination->QueryInterface(IID_PPV_ARGS(&b))))return;
            D3D11_BUFFER_DESC d{};b->GetDesc(&d);
            if(!(d.BindFlags&D3D11_BIND_CONSTANT_BUFFER)||!d.ByteWidth||d.ByteWidth>65536)return;
            Entry e;e.object=b;e.bytes.resize(d.ByteWidth);it=entries_.emplace(op.destination,std::move(e)).first;
        }
        auto& e=it->second;
        if(op.kind==K::Map){
            if(FAILED(op.result))return;
            e.write=op.map!=D3D11_MAP_READ;e.mapped=op.data;
            if(e.write)e.valid=false;
        }else if(op.kind==K::Unmap){
            if(e.write&&e.mapped){memcpy(e.bytes.data(),e.mapped,e.bytes.size());e.valid=true;}
            e.mapped=nullptr;e.write=false;
        }else if(op.kind==K::Update||op.kind==K::Update1){
            // Partial/default-buffer uploads cannot prove the whole CB.
            e.valid=op.data&&!op.box&&!op.subresource;
            if(e.valid)memcpy(e.bytes.data(),op.data,e.bytes.size());
        }else e.valid=false;
    }
    bool Read(ID3D11DeviceContext* c,bool compute,UINT slot,void* out,size_t bytes)const{
        Ptr<ID3D11Buffer> b;UINT first=0,count=4096;Ptr<ID3D11DeviceContext1> c1;
        c->QueryInterface(IID_PPV_ARGS(&c1));
        if(c1){if(compute)c1->CSGetConstantBuffers1(slot,1,&b,&first,&count);else c1->VSGetConstantBuffers1(slot,1,&b,&first,&count);}
        else {if(compute)c->CSGetConstantBuffers(slot,1,&b);else c->VSGetConstantBuffers(slot,1,&b);}
        if(!b){memset(out,0,bytes);return true;} // D3D unbound CB reads zero.
        auto it=entries_.find(b.Get());if(it==entries_.end()||!it->second.valid)return false;
        const size_t offset=size_t(first)*16;
        if(bytes>size_t(count)*16||offset>it->second.bytes.size()||bytes>it->second.bytes.size()-offset)return false;
        memcpy(out,it->second.bytes.data()+offset,bytes);return true;
    }
    bool Stereo(ID3D11DeviceContext* c)const{
        float v[4]{};return Read(c,false,13,v,sizeof(v))&&v[1]==1.0f&&v[2]==-0.5f&&v[3]==0.5f;
    }
    bool LegacyInactive(ID3D11DeviceContext* c,bool compute,UINT slot,uint32_t magic=0x41465736u)const{
        if(slot==UINT_MAX)return true;
        uint32_t v[4]{};return Read(c,compute,slot,v,sizeof(v))&&
            !(v[0]==magic&&v[1]==1&&v[2]<2&&v[3]==1);
    }
};
}
