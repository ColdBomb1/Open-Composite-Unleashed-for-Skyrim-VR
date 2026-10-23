#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// Partial water color has no native clear. Poison in the offscreen trial makes
// missing writes observable. This audit NEVER turns a partial image into a
// generally valid color input. Filtered blend coverage is a separate contract.
struct WaterCoverage {
    static JSON Compare(ID3D11DeviceContext* c,ID3D11Texture2D* native,ID3D11Texture2D* compact,
                        ID3D11Texture2D* mask){
        if(!c||!native||!compact||!mask)return {{"available",false}};
        D3D11_TEXTURE2D_DESC n{},d{},m{};native->GetDesc(&n);compact->GetDesc(&d);mask->GetDesc(&m);
        if(n.Width!=d.Width||n.Height!=d.Height||n.Format!=DXGI_FORMAT_R11G11B10_FLOAT||d.Format!=n.Format||
            m.Width!=d.Width||m.Height!=d.Height||m.Format!=DXGI_FORMAT_R8G8B8A8_UNORM)return {{"available",false}};
        Ptr<ID3D11Device> device;c->GetDevice(&device);m.BindFlags=m.MiscFlags=0;m.Usage=D3D11_USAGE_STAGING;m.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Ptr<ID3D11Texture2D> staging;if(FAILED(device->CreateTexture2D(&m,nullptr,&staging)))return {{"available",false}};
        c->CopyResource(staging.Get(),mask);D3D11_MAPPED_SUBRESOURCE mm{};
        if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mm)))return {{"available",false}};
        uint64_t written=0,active=0,missing=0,different=0,boundary=0;double maximum=0,sum=0;
        auto result=afw_native_mirror::ImageComparison::Compare(c,native,compact,[&](const auto& nm,const auto& cm){
            auto marked=[&](UINT x,UINT y){return static_cast<const uint8_t*>(mm.pData)[size_t(y)*mm.RowPitch+x*4+2]!=0;};
            for(UINT y=0;y<d.Height;++y)for(UINT x=0;x<d.Width;++x){
                const auto a=SceneComparison::Word(static_cast<const uint8_t*>(nm.pData)+size_t(y)*nm.RowPitch+x*4);
                const auto b=SceneComparison::Word(static_cast<const uint8_t*>(cm.pData)+size_t(y)*cm.RowPitch+x*4);
                bool finite=true;double delta=0;
                for(unsigned k=0;k<3;++k){const unsigned bits=k==2?5:6,shift=k*11,maskBits=k==2?1023:2047;
                    const auto av=SceneComparison::UnsignedFloat((a>>shift)&maskBits,bits),bv=SceneComparison::UnsignedFloat((b>>shift)&maskBits,bits);
                    finite&=std::isfinite(bv);if(std::isfinite(av)&&std::isfinite(bv))delta=(std::max)(delta,std::abs(av-bv));}
                written+=finite;if(!marked(x,y))continue;++active;missing+=!finite;
                boundary+=!x||x+1==d.Width||!y||y+1==d.Height||!marked(x-1,y)||!marked(x+1,y)||!marked(x,y-1)||!marked(x,y+1);
                if(finite){different+=a!=b;maximum=(std::max)(maximum,delta);sum+=delta;}
            }
        });
        c->Unmap(staging.Get(),0);
        return {{"available",result.value("available",false)},{"writtenPixels",written},{"maskPixels",active},{"maskBoundaryPixels",boundary},
            {"missingMaskedPixels",missing},{"differentMaskedPixels",different},{"maximumMaskedError",maximum},
            {"meanMaskedError",active>missing?sum/(active-missing):0},{"filteredCoverageCertified",false}};
    }
};
}
