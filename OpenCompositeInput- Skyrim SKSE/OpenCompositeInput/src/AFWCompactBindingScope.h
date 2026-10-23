#pragma once
#include "AFWCompactResourceMap.h"
#include <bitset>

namespace afw_compact_resources {
// Slots must be supplied from the prepared shader's declarations. Unused
// native bindings are not evidence that the compact command reads a resource.
struct Inputs {std::array<std::bitset<D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT>,6> stage;};
class BindingScope {
    static constexpr UINT SRVs=D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT,UAVs=64;
    using Sources=std::array<Ptr<ID3D11ShaderResourceView>,SRVs>;
    using Targets=std::array<Ptr<ID3D11RenderTargetView>,8>;
    using Unordered=std::array<Ptr<ID3D11UnorderedAccessView>,UAVs>;
    std::array<Sources,6> source_,mappedSource_;
    Targets target_,mappedTarget_;
    Unordered compute_,pixel_,mappedCompute_,mappedPixel_;
    Ptr<ID3D11DepthStencilView> depth_,mappedDepth_;
    Ptr<ID3D11DeviceContext> context_;
    Map* map_=nullptr;
    Map* sampled_=nullptr;
    unsigned sampledSources_=0;
    UINT uavCount_=0;
    template<class T,size_t N>static std::array<T*,N> Raw(const std::array<Ptr<T>,N>& owned){
        std::array<T*,N> raw{};for(size_t i=0;i<N;++i)raw[i]=owned[i].Get();return raw;
    }
    static void GetSources(ID3D11DeviceContext* c,unsigned stage,ID3D11ShaderResourceView** out){
        switch(stage){case 0:c->VSGetShaderResources(0,SRVs,out);break;case 1:c->PSGetShaderResources(0,SRVs,out);break;
        case 2:c->CSGetShaderResources(0,SRVs,out);break;case 3:c->GSGetShaderResources(0,SRVs,out);break;
        case 4:c->HSGetShaderResources(0,SRVs,out);break;case 5:c->DSGetShaderResources(0,SRVs,out);break;}
    }
    static void SetSources(ID3D11DeviceContext* c,unsigned stage,ID3D11ShaderResourceView* const* in){
        switch(stage){case 0:c->VSSetShaderResources(0,SRVs,in);break;case 1:c->PSSetShaderResources(0,SRVs,in);break;
        case 2:c->CSSetShaderResources(0,SRVs,in);break;case 3:c->GSSetShaderResources(0,SRVs,in);break;
        case 4:c->HSSetShaderResources(0,SRVs,in);break;case 5:c->DSSetShaderResources(0,SRVs,in);break;}
    }
    void Set(bool mapped){
        std::array<ID3D11ShaderResourceView*,SRVs> emptySource{};
        std::array<ID3D11UnorderedAccessView*,UAVs> emptyUav{};
        std::array<UINT,UAVs> keep;keep.fill(UINT(-1));
        for(unsigned s=0;s<6;++s)SetSources(context_.Get(),s,emptySource.data());
        context_->CSSetUnorderedAccessViews(0,uavCount_,emptyUav.data(),keep.data());
        context_->OMSetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,uavCount_,emptyUav.data(),keep.data());
        const auto t=Raw(mapped?mappedTarget_:target_);
        const auto p=Raw(mapped?mappedPixel_:pixel_);
        const auto c=Raw(mapped?mappedCompute_:compute_);
        UINT n=0;for(UINT i=0;i<8;++i)if(t[i])n=i+1;
        // FL11_0 has no UAV slot after eight render targets. Even with zero
        // UAVs, UAVStartSlot=8 is invalid. All UAVs were cleared above.
        if(n==uavCount_)context_->OMSetRenderTargets(n,t.data(),mapped?mappedDepth_.Get():depth_.Get());
        else context_->OMSetRenderTargetsAndUnorderedAccessViews(n,t.data(),mapped?mappedDepth_.Get():depth_.Get(),
            n,uavCount_-n,p.data()+n,keep.data()+n);
        context_->CSSetUnorderedAccessViews(0,uavCount_,c.data(),keep.data());
        for(unsigned s=0;s<6;++s){auto r=Raw(mapped?mappedSource_[s]:source_[s]);SetSources(context_.Get(),s,r.data());}
    }
    void Clear(){
        source_={};mappedSource_={};target_={};mappedTarget_={};compute_={};pixel_={};mappedCompute_={};mappedPixel_={};
        depth_.Reset();mappedDepth_.Reset();context_.Reset();uavCount_=0;
        if(map_){map_->Release();map_=nullptr;}
        if(sampled_){sampled_->Release();sampled_=nullptr;}
    }
public:
    BindingScope()=default;BindingScope(const BindingScope&)=delete;BindingScope& operator=(const BindingScope&)=delete;
    // Prepare every view before changing any context binding. A failed lease
    // leaves even stale/unused bindings untouched, so native rendering can run.
    bool Begin(ID3D11DeviceContext* c,Map& map,uint64_t generation,const Inputs& reads,bool compute,Map* sampled=nullptr){
        if(context_||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!map.Acquire(generation))return false;
        map_=&map;Ptr<ID3D11Device> device;c->GetDevice(&device);
        if(device.Get()!=map.Device()){Clear();return false;}
        sampledSources_=0;
        if(sampled){
            if(sampled==&map||sampled->Device()!=device.Get()||!sampled->Acquire(generation)){Clear();return false;}
            sampled_=sampled;
        }
        uavCount_=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        for(unsigned s=0;s<6;++s){
            std::array<ID3D11ShaderResourceView*,SRVs> raw{};GetSources(c,s,raw.data());
            for(UINT i=0;i<SRVs;++i)source_[s][i].Attach(raw[i]);
        }
        std::array<ID3D11RenderTargetView*,8> rt{};c->OMGetRenderTargets(8,rt.data(),&depth_);
        for(UINT i=0;i<8;++i)target_[i].Attach(rt[i]);
        std::array<ID3D11UnorderedAccessView*,UAVs> cs{},ps{};
        c->CSGetUnorderedAccessViews(0,uavCount_,cs.data());
        c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,uavCount_,ps.data());
        for(UINT i=0;i<uavCount_;++i){compute_[i].Attach(cs[i]);pixel_[i].Attach(ps[i]);}
        bool ok=true,output=false;
        for(unsigned s=0;s<6;++s)for(UINT i=0;i<SRVs;++i)if(reads.stage[s][i]){
            if((compute&&s!=2)||(!compute&&s==2)){ok=false;continue;}
            // Shader depth reads and raster depth tests can require different
            // coordinate precision. Override SRVs only; DSVs/RTVs/UAVs always
            // remain with their geometry/output owner.
            Ptr<ID3D11Resource> resource;if(source_[s][i])source_[s][i]->GetResource(&resource);
            auto owner=sampled_&&sampled_->Contains(resource.Get())?sampled_:&map;
            if(owner==sampled_)++sampledSources_;
            ok=owner->Resolve(source_[s][i].Get(),mappedSource_[s][i])&&ok;
        }
        if(compute){for(UINT i=0;i<uavCount_;++i)if(compute_[i]){
            output=true;ok=map.Resolve(compute_[i].Get(),mappedCompute_[i])&&ok;
        }}else{
            for(UINT i=0;i<8;++i)if(target_[i]){output=true;ok=map.Resolve(target_[i].Get(),mappedTarget_[i])&&ok;}
            if(depth_){output=true;ok=map.Resolve(depth_.Get(),mappedDepth_)&&ok;}
            for(UINT i=0;i<uavCount_;++i)if(pixel_[i]){output=true;ok=map.Resolve(pixel_[i].Get(),mappedPixel_[i])&&ok;}
        }
        if(!ok||!output){Clear();return false;}
        context_=c;Set(true);return true;
    }
    void End(){if(context_){Set(false);Clear();}}
    unsigned SampledSources()const{return sampledSources_;}
    ~BindingScope(){End();}
};
}
