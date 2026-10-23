#pragma once
#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include <d3d11.h>
#include <wrl/client.h>
#include <nlohmann/json.hpp>
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

namespace afw_native_mirror {
// Diagnostic only: copy to CPU-readable resources without rebinding any
// pipeline state. Raw storage comparisons work for packed HDR and typeless
// targets too; their byte differences are NOT perceptual/color error values.
struct ImageComparison {
    using JSON=nlohmann::json;
    using Visitor=std::function<void(const D3D11_MAPPED_SUBRESOURCE&,const D3D11_MAPPED_SUBRESOURCE&)>;
    // Five small tiles from the finalized image, not a time-based load guess.
    // This is only a capture-admission check; the full comparison below still
    // rejects a blank result if the scene changes after these probes.
    static JSON VisibleProbe(ID3D11DeviceContext* c,ID3D11Texture2D* native){
        using Microsoft::WRL::ComPtr;
        if(!c||!native)return {{"available",false}};
        D3D11_TEXTURE2D_DESC d{};native->GetDesc(&d);
        if(d.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||d.Width<8||d.Height<8||d.ArraySize!=1||d.SampleDesc.Count!=1)
            return {{"available",false}};
        auto sd=d;sd.Width=40;sd.Height=8;sd.MipLevels=1;sd.BindFlags=sd.MiscFlags=0;
        sd.Usage=D3D11_USAGE_STAGING;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Device> device;c->GetDevice(&device);ComPtr<ID3D11Texture2D> staging;
        if(FAILED(device->CreateTexture2D(&sd,nullptr,&staging)))return {{"available",false}};
        const std::array<std::array<UINT,2>,5> centers{{{1,1},{3,1},{2,2},{1,3},{3,3}}};
        for(UINT i=0;i<5;++i){UINT x=std::min(d.Width-8,d.Width*centers[i][0]/4),y=std::min(d.Height-8,d.Height*centers[i][1]/4);
            D3D11_BOX box{x,y,0,x+8,y+8,1};c->CopySubresourceRegion(staging.Get(),0,i*8,0,0,native,0,&box);}
        D3D11_MAPPED_SUBRESOURCE m{};if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)))return {{"available",false}};
        UINT lit=0,low=255,high=0;
        for(UINT y=0;y<8;++y)for(UINT x=0;x<40;++x){auto p=static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch+x*4;
            UINT value=std::max({UINT(p[0]),UINT(p[1]),UINT(p[2])});lit+=value>3;low=std::min(low,value);high=std::max(high,value);}
        c->Unmap(staging.Get(),0);
        return {{"available",true},{"visible",lit>=32&&high-low>=4},{"litSamples",lit},{"samples",320},{"range",{low,high}}};
    }
    static UINT Bytes(DXGI_FORMAT f){
        switch(f){
        case DXGI_FORMAT_R32G32B32A32_FLOAT:return 16;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_UNORM:case DXGI_FORMAT_R32G32_FLOAT:return 8;
        case DXGI_FORMAT_R10G10B10A2_UNORM:case DXGI_FORMAT_R11G11B10_FLOAT:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R32_TYPELESS:case DXGI_FORMAT_R32_FLOAT:
        case DXGI_FORMAT_R24G8_TYPELESS:case DXGI_FORMAT_R10G10B10A2_TYPELESS:return 4;
        case DXGI_FORMAT_R16_TYPELESS:case DXGI_FORMAT_R16_FLOAT:case DXGI_FORMAT_R16_UNORM:
        case DXGI_FORMAT_R8G8_UNORM:return 2;
        case DXGI_FORMAT_R8_TYPELESS:case DXGI_FORMAT_R8_UNORM:case DXGI_FORMAT_R8_UINT:return 1;
        default:return 0;
        }
    }
    // The motion validity gate needs neither a native comparison nor float
    // conversion: half exponent 31 is exactly Inf/NaN. Keep this gate in
    // reduced-readback captures even when optional image comparisons are off.
    static JSON FiniteMotion(ID3D11DeviceContext* c,ID3D11Texture2D* motion){
        JSON result={{"available",false}};if(!c||!motion)return result;
        D3D11_TEXTURE2D_DESC d{};motion->GetDesc(&d);
        if(d.Format!=DXGI_FORMAT_R16G16_FLOAT||d.ArraySize!=1||d.MipLevels!=1||d.SampleDesc.Count!=1)return result;
        auto sd=d;sd.BindFlags=sd.MiscFlags=0;sd.Usage=D3D11_USAGE_STAGING;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Microsoft::WRL::ComPtr<ID3D11Device> device;c->GetDevice(&device);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
        if(FAILED(device->CreateTexture2D(&sd,nullptr,&staging)))return result;
        c->CopyResource(staging.Get(),motion);D3D11_MAPPED_SUBRESOURCE m{};
        if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)))return result;
        uint64_t invalid=0;for(UINT y=0;y<d.Height;++y){auto row=static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch;
            for(UINT x=0;x<d.Width;++x){uint16_t a,b;memcpy(&a,row+x*4,2);memcpy(&b,row+x*4+2,2);
                invalid+=(a&0x7c00)==0x7c00||(b&0x7c00)==0x7c00;}}
        c->Unmap(staging.Get(),0);
        return {{"available",true},{"nonfinitePixels",invalid},{"examinedPixels",uint64_t(d.Width)*d.Height},
            {"readbackBytes",uint64_t(d.Width)*d.Height*4},{"nativeComparison",false}};
    }
    static JSON Compare(ID3D11DeviceContext* c,ID3D11Texture2D* native,ID3D11Texture2D* companion,const Visitor& visitor={}){
        using Microsoft::WRL::ComPtr;
        JSON result={{"available",false}};
        if(!c||!native||!companion)return result;
        D3D11_TEXTURE2D_DESC d{},other{};native->GetDesc(&d);companion->GetDesc(&other);
        const UINT bytes=Bytes(d.Format);
        if(!bytes||d.Width!=other.Width||d.Height!=other.Height||d.Format!=other.Format||d.ArraySize!=1||other.ArraySize!=1||
           d.SampleDesc.Count!=1||other.SampleDesc.Count!=1||uint64_t(d.Width)*d.Height*bytes*2>512ull*1024*1024)return result;
        auto desc=d;desc.MipLevels=1;desc.BindFlags=desc.MiscFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Device> device;c->GetDevice(&device);ComPtr<ID3D11Texture2D> a,b;
        if(FAILED(device->CreateTexture2D(&desc,nullptr,&a))||FAILED(device->CreateTexture2D(&desc,nullptr,&b)))return result;
        c->CopySubresourceRegion(a.Get(),0,0,0,0,native,0,nullptr);c->CopySubresourceRegion(b.Get(),0,0,0,0,companion,0,nullptr);
        D3D11_MAPPED_SUBRESOURCE am{},bm{};
        if(FAILED(c->Map(a.Get(),0,D3D11_MAP_READ,0,&am)))return result;
        if(FAILED(c->Map(b.Get(),0,D3D11_MAP_READ,0,&bm))){c->Unmap(a.Get(),0);return result;}
        uint64_t changed=0,pixels=0,total=0,lit=0;UINT maximum=0,left=d.Width,top=d.Height,right=0,bottom=0,low=255,high=0;
        std::array<uint32_t,256> tiles{};JSON examples=JSON::array();
        for(UINT y=0;y<d.Height;++y){auto ap=static_cast<const uint8_t*>(am.pData)+size_t(y)*am.RowPitch;
            auto bp=static_cast<const uint8_t*>(bm.pData)+size_t(y)*bm.RowPitch;
            for(UINT x=0;x<d.Width;++x){bool different=false;
                if(d.Format==DXGI_FORMAT_R8G8B8A8_UNORM){const auto p=ap+size_t(x)*4;
                    const UINT value=std::max({UINT(p[0]),UINT(p[1]),UINT(p[2])});lit+=value>3;low=std::min(low,value);high=std::max(high,value);}
                for(UINT k=0;k<bytes;++k){const auto offset=size_t(x)*bytes+k;const UINT av=ap[offset],bv=bp[offset],delta=av>bv?av-bv:bv-av;
                    different|=delta!=0;changed+=delta!=0;total+=delta;maximum=std::max(maximum,delta);}
                if(different){++pixels;++tiles[(uint64_t(y)*16/d.Height)*16+uint64_t(x)*16/d.Width];
                    left=std::min(left,x);top=std::min(top,y);right=std::max(right,x);bottom=std::max(bottom,y);
                    if(examples.size()<8)examples.push_back({{"x",x},{"y",y},
                        {"nativeBytes",std::vector<uint8_t>(ap+size_t(x)*bytes,ap+size_t(x+1)*bytes)},
                        {"companionBytes",std::vector<uint8_t>(bp+size_t(x)*bytes,bp+size_t(x+1)*bytes)}});
                }
            }
        }
        if(visitor)visitor(am,bm);
        c->Unmap(a.Get(),0);c->Unmap(b.Get(),0);
        return {{"available",true},{"width",d.Width},{"height",d.Height},{"format",unsigned(d.Format)},
            {"bytesPerPixel",bytes},{"changedBytes",changed},{"changedPixels",pixels},{"maxByteDifference",maximum},
            {"meanByteDifference",double(total)/(uint64_t(d.Width)*d.Height*bytes)},
            {"differenceBounds",pixels?JSON::array({left,top,right,bottom}):JSON(nullptr)},
            {"changedPixelsPerTile16x16",tiles},{"examples",examples},{"rawStorageComparison",true},
            {"nativeContent",d.Format==DXGI_FORMAT_R8G8B8A8_UNORM?JSON({{"litPixels",lit},{"range",{low,high}},
                {"visible",lit>=uint64_t(d.Width)*d.Height/100&&high-low>=4}}):JSON(nullptr)}};
    }
};
}
#pragma pop_macro("max")
#pragma pop_macro("min")
