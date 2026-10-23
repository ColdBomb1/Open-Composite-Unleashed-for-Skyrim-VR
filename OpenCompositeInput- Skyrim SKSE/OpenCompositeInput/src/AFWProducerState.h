#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <nlohmann/json.hpp>
#include <array>
#include <map>
#include <algorithm>
#include "AFWInputLayoutMetadata.h"

namespace afw_native_execution {
// Only immutable program declarations and input-layout elements belong here.
// Buffers, views, constants, viewport/scissor and output bindings stay live.
// Holding COM references prevents address reuse from becoming a cache hit.
class ProducerState {
    using JSON=nlohmann::json;
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    using Key=std::array<uintptr_t,8>;
    struct Entry {std::array<Ptr<ID3D11DeviceChild>,7> objects;JSON state;uint64_t used=0;};
    std::map<Key,Entry> entries_;
    Entry incomplete_;
    size_t limit_;
    uint64_t clock_=0,hits_=0,builds_=0,evictions_=0;
    static JSON Layout(ID3D11InputLayout* layout){
        JSON result={{"layoutBound",bool(layout)},{"layoutAvailable",!layout},{"elements",JSON::array()}};
        if(!layout)return result;
        std::array<afw_input_layout::Element,32> elements{};UINT size=sizeof(elements);
        if(FAILED(layout->GetPrivateData(afw_input_layout::Layout,&size,elements.data()))||
            !size||size>sizeof(elements)||size%sizeof(elements[0]))return result;
        for(UINT i=0;i<size/sizeof(elements[0]);++i){const auto& e=elements[i];
            if(!memchr(e.semantic,0,sizeof(e.semantic)))throw std::runtime_error("layout_semantic_not_terminated");
            result["elements"].push_back({{"semantic",e.semantic},{"index",e.index},{"format",e.format},{"slot",e.slot},
                {"offset",e.offset},{"classification",e.classification},{"step",e.step}});
        }
        result["layoutAvailable"]=true;return result;
    }
public:
    explicit ProducerState(size_t limit=512):limit_(limit){}
    void Reset(){entries_.clear();incomplete_={};clock_=hits_=builds_=evictions_=0;}
    size_t Entries()const{return entries_.size();}
    uint64_t Hits()const{return hits_;}
    uint64_t Builds()const{return builds_;}
    uint64_t Evictions()const{return evictions_;}
    template<class StageBuilder>
    const JSON& Get(ID3D11DeviceContext* c,bool compute,StageBuilder build){
        if(!c||!limit_)throw std::runtime_error("producer_state_context_or_capacity");
        Entry entry;Key key{};key[0]=compute;
        if(compute){Ptr<ID3D11ComputeShader> s;c->CSGetShader(&s,nullptr,nullptr);entry.objects[2]=s;}
        else{
            Ptr<ID3D11VertexShader> v;Ptr<ID3D11PixelShader> p;Ptr<ID3D11GeometryShader> g;
            Ptr<ID3D11HullShader> h;Ptr<ID3D11DomainShader> d;Ptr<ID3D11InputLayout> l;
            c->VSGetShader(&v,nullptr,nullptr);c->PSGetShader(&p,nullptr,nullptr);c->GSGetShader(&g,nullptr,nullptr);
            c->HSGetShader(&h,nullptr,nullptr);c->DSGetShader(&d,nullptr,nullptr);c->IAGetInputLayout(&l);
            entry.objects={v,p,{},g,h,d,l};
        }
        for(size_t i=0;i<entry.objects.size();++i)key[i+1]=reinterpret_cast<uintptr_t>(entry.objects[i].Get());
        if(auto found=entries_.find(key);found!=entries_.end()){
            ++hits_;found->second.used=++clock_;return found->second.state;
        }
        entry.state={{"kind",compute?"compute":"raster"}};
        const char* names[]{"vs","ps","cs","gs","hs","ds"};
        for(UINT i=0;i<6;++i)if(compute?(i==2):(i!=2))build(entry.state,names[i],entry.objects[i].Get(),i);
        if(!compute){
            Ptr<ID3D11InputLayout> layout;if(entry.objects[6])entry.objects[6].As(&layout);
            entry.state["inputAssembler"]=Layout(layout.Get());
            entry.state["unobservedExtraStages"]={
                entry.objects[3]&&entry.state["gs"].contains("identity"),
                entry.objects[4]&&entry.state["hs"].contains("identity"),
                entry.objects[5]&&entry.state["ds"].contains("identity")};
        }
        // Creation metadata can arrive after the first observation. Retry an
        // incomplete description next time rather than caching a false miss.
        bool complete=compute||entry.state["inputAssembler"].value("layoutAvailable",false);
        for(const char* name:names)if(entry.state.contains(name)&&entry.state[name].is_object())
            complete&=entry.state[name].contains("bindings");
        ++builds_;
        if(!complete){incomplete_=std::move(entry);return incomplete_.state;}
        if(entries_.size()==limit_){auto oldest=std::min_element(entries_.begin(),entries_.end(),
            [](const auto& a,const auto& b){return a.second.used<b.second.used;});entries_.erase(oldest);++evictions_;}
        entry.used=++clock_;return entries_.emplace(key,std::move(entry)).first->second.state;
    }
};
}
