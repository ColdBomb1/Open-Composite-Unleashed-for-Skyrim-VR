#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// Sampling aid only. Queries surround private draws, never the native draw,
// and are admitted only after the caller excludes every active app query.
// A one-texel staging copy orders completion without reading whole images or
// busy-waiting. An unavailable result is NOT interpreted as zero coverage.
class DrawVisibility {
    std::array<Ptr<ID3D11Query>,2> queries_;
    std::array<bool,2> ended_{};
public:
    bool Prepare(ID3D11Device* device){
        D3D11_QUERY_DESC desc{D3D11_QUERY_OCCLUSION,0};
        for(auto& q:queries_)if(FAILED(device->CreateQuery(&desc,&q)))return false;
        return true;
    }
    void Begin(ID3D11DeviceContext* c,unsigned eye){c->Begin(queries_.at(eye).Get());}
    void End(ID3D11DeviceContext* c,unsigned eye){c->End(queries_.at(eye).Get());ended_.at(eye)=true;}
    JSON Read(ID3D11DeviceContext* c,ID3D11Texture2D* after){
        JSON out={{"available",false},{"scope","private raster samples, not image equality"}};
        if(!ended_[0]||!ended_[1]||!after)return out;
        D3D11_TEXTURE2D_DESC desc{};after->GetDesc(&desc);
        if(desc.ArraySize!=1||desc.SampleDesc.Count!=1||(desc.BindFlags&D3D11_BIND_DEPTH_STENCIL))return out;
        desc.Width=desc.Height=desc.MipLevels=1;desc.BindFlags=desc.MiscFlags=0;
        desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Ptr<ID3D11Device> device;c->GetDevice(&device);Ptr<ID3D11Texture2D> fence;
        if(FAILED(device->CreateTexture2D(&desc,nullptr,&fence)))return out;
        const D3D11_BOX pixel{0,0,0,1,1,1};c->CopySubresourceRegion(fence.Get(),0,0,0,0,after,0,&pixel);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(c->Map(fence.Get(),0,D3D11_MAP_READ,0,&mapped)))return out;c->Unmap(fence.Get(),0);
        std::array<UINT64,2> samples{};
        for(unsigned eye=0;eye<2;++eye)
            if(c->GetData(queries_[eye].Get(),&samples[eye],sizeof(UINT64),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)return out;
        out["available"]=true;out["samples"]=samples;return out;
    }
};
}
