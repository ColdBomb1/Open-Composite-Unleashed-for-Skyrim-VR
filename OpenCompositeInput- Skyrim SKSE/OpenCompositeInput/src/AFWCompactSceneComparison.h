#pragma once
#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include "AFWImageComparison.h"
#include <cmath>
#include <cstring>
#include <limits>

namespace afw_compact_trial {
// Diagnostic attribution, not an acceptance tolerance. Compare both results
// against the same pre-draw image, and decode depth/HDR instead of interpreting
// packed bytes as brightness. The native oracle can contain stereo prepass
// depth: an EQUAL draw on a different raster grid must not be certified from it.
struct SceneComparison {
    using JSON=nlohmann::json;
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    static uint32_t Word(const uint8_t* p){uint32_t n;std::memcpy(&n,p,4);return n;}
    static double UnsignedFloat(uint32_t n,unsigned mantissa){
        const unsigned e=n>>mantissa,m=n&((1u<<mantissa)-1);
        if(e==31)return m?std::numeric_limits<double>::quiet_NaN():std::numeric_limits<double>::infinity();
        return std::ldexp(e?1.0+double(m)/(1u<<mantissa):double(m)/(1u<<mantissa),e?int(e)-15:-14);
    }
    static double HalfFloat(const uint8_t* p){
        uint16_t n;std::memcpy(&n,p,2);return UnsignedFloat(n&0x7fff,10)*(n&0x8000?-1:1);
    }
    static JSON Compare(ID3D11DeviceContext* c,ID3D11Texture2D* native,ID3D11Texture2D* compact,ID3D11Texture2D* before=nullptr){
        D3D11_TEXTURE2D_DESC d{};native->GetDesc(&d);const auto bpp=afw_native_mirror::ImageComparison::Bytes(d.Format);
        Ptr<ID3D11Texture2D> staging;D3D11_MAPPED_SUBRESOURCE bm{};
        if(before){
            D3D11_TEXTURE2D_DESC bd{};before->GetDesc(&bd);
            if(bd.Width!=d.Width||bd.Height!=d.Height||bd.Format!=d.Format)return {{"available",false},{"reason","before_descriptor"}};
            auto desc=d;desc.MipLevels=1;desc.BindFlags=desc.MiscFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            Ptr<ID3D11Device> device;c->GetDevice(&device);
            if(FAILED(device->CreateTexture2D(&desc,nullptr,&staging)))return {{"available",false},{"reason","before_allocation"}};
            c->CopySubresourceRegion(staging.Get(),0,0,0,0,before,0,nullptr);
            if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&bm)))return {{"available",false},{"reason","before_map"}};
        }
        struct Unmap {ID3D11DeviceContext* c;ID3D11Texture2D* t;~Unmap(){if(t)c->Unmap(t,0);}} unmap{c,staging.Get()};
        uint64_t nativeWork=0,compactWork=0,nativeOnly=0,compactOnly=0,bothChanged=0,bothDifferent=0;
        uint64_t depthOne=0,depthLarger=0,stencilChanged=0,invalid=0,hdrOverOnePercent=0;
        uint32_t maxDepth=0;double maxAbs=0,sumAbs=0;uint64_t numericPixels=0;
        std::array<uint64_t,4> borderBands{};
        std::array<uint64_t,4> borderSides{};
        JSON interiorExamples=JSON::array();double interiorMaxAbs=0;
        uint64_t nativeNonfinite=0,compactNonfinite=0;JSON motionInvalidExamples=JSON::array();
        const unsigned unormChannels=d.Format==DXGI_FORMAT_R10G10B10A2_UNORM||d.Format==DXGI_FORMAT_R8G8B8A8_UNORM?4u:
            d.Format==DXGI_FORMAT_R16_UNORM?1u:0u;
        std::array<uint64_t,4> unormChanged{},unormOverOne{},unormOverTwo{},unormSum{};
        std::array<unsigned,4> unormMax{},unormBits{};
        for(unsigned k=0;k<unormChannels;++k)unormBits[k]=d.Format==DXGI_FORMAT_R16_UNORM?16u:
            d.Format==DXGI_FORMAT_R8G8B8A8_UNORM?8u:k==3?2u:10u;
        auto result=afw_native_mirror::ImageComparison::Compare(c,native,compact,[&](const auto& am,const auto& cm){
            for(UINT y=0;y<d.Height;++y)for(UINT x=0;x<d.Width;++x){
                auto a=static_cast<const uint8_t*>(am.pData)+size_t(y)*am.RowPitch+size_t(x)*bpp;
                auto b=static_cast<const uint8_t*>(cm.pData)+size_t(y)*cm.RowPitch+size_t(x)*bpp;
                const bool diff=std::memcmp(a,b,bpp)!=0;
                const UINT borderDistance=std::min({x,y,d.Width-1-x,d.Height-1-y});
                if(diff){
                    ++borderBands[borderDistance==0?0:borderDistance<4?1:borderDistance<16?2:3];
                    borderSides[0]+=x==0;borderSides[1]+=x+1==d.Width;
                    borderSides[2]+=y==0;borderSides[3]+=y+1==d.Height;
                    if(borderDistance&&interiorExamples.size()<8)interiorExamples.push_back({{"x",x},{"y",y},
                        {"nativeBytes",std::vector<uint8_t>(a,a+bpp)},{"companionBytes",std::vector<uint8_t>(b,b+bpp)}});
                }
                if(before){auto old=static_cast<const uint8_t*>(bm.pData)+size_t(y)*bm.RowPitch+size_t(x)*bpp;
                    const bool na=std::memcmp(a,old,bpp)!=0,co=std::memcmp(b,old,bpp)!=0;
                    nativeWork+=na;compactWork+=co;nativeOnly+=na&&!co;compactOnly+=co&&!na;
                    bothChanged+=na&&co;bothDifferent+=na&&co&&diff;}
                // Motion coverage is checked even when both images contain
                // identical NaNs. Byte equality cannot certify valid vectors.
                if(d.Format==DXGI_FORMAT_R16G16_FLOAT){
                    bool na=false,co=false;double pixelMax=0;
                    for(unsigned k=0;k<2;++k){auto av=HalfFloat(a+2*k),bv=HalfFloat(b+2*k);
                        na|=!std::isfinite(av);co|=!std::isfinite(bv);
                        if(std::isfinite(av)&&std::isfinite(bv))pixelMax=std::max(pixelMax,std::abs(av-bv));
                    }
                    nativeNonfinite+=na;compactNonfinite+=co;
                    if(co&&motionInvalidExamples.size()<8)motionInvalidExamples.push_back({{"x",x},{"y",y}});
                    if(diff&&!na&&!co){++numericPixels;sumAbs+=pixelMax;maxAbs=std::max(maxAbs,pixelMax);}
                    if(diff&&borderDistance&&!na&&!co)interiorMaxAbs=std::max(interiorMaxAbs,pixelMax);
                }
                if(d.Format==DXGI_FORMAT_R16G16B16A16_FLOAT){
                    double pixelMax=0,scale=0;
                    for(unsigned k=0;k<4;++k){const auto av=HalfFloat(a+2*k),bv=HalfFloat(b+2*k);
                        if(!std::isfinite(av)||!std::isfinite(bv)){++invalid;continue;}
                        pixelMax=std::max(pixelMax,std::abs(av-bv));scale=std::max({scale,std::abs(av),std::abs(bv)});
                    }
                    if(diff){++numericPixels;maxAbs=std::max(maxAbs,pixelMax);sumAbs+=pixelMax;
                        hdrOverOnePercent+=pixelMax>std::max(1e-6,scale*.01);}
                    if(diff&&borderDistance)interiorMaxAbs=std::max(interiorMaxAbs,pixelMax);
                }
                if(!diff)continue;
                if(unormChannels){
                    uint32_t aw=0,bw=0;std::memcpy(&aw,a,bpp);std::memcpy(&bw,b,bpp);unsigned shift=0;
                    for(unsigned k=0;k<unormChannels;++k){
                        const auto mask=(1u<<unormBits[k])-1u,av=(aw>>shift)&mask,bv=(bw>>shift)&mask;
                        const unsigned delta=av>bv?av-bv:bv-av;shift+=unormBits[k];
                        unormChanged[k]+=delta!=0;unormOverOne[k]+=delta>1;unormOverTwo[k]+=delta>2;
                        unormSum[k]+=delta;unormMax[k]=std::max(unormMax[k],delta);
                    }
                }
                if(d.Format==DXGI_FORMAT_R24G8_TYPELESS){
                    auto aw=Word(a),bw=Word(b),az=aw&0xffffff,bz=bw&0xffffff;
                    auto delta=az>bz?az-bz:bz-az;depthOne+=delta==1;depthLarger+=delta>1;
                    maxDepth=std::max(maxDepth,delta);stencilChanged+=(aw>>24)!=(bw>>24);
                }else if(d.Format==DXGI_FORMAT_R11G11B10_FLOAT){
                    auto aw=Word(a),bw=Word(b);double pixelMax=0,scale=0;
                    for(unsigned k=0;k<3;++k){const auto bits=k==2?5u:6u,shift=k*11,mask=k==2?1023u:2047u;
                        auto av=UnsignedFloat((aw>>shift)&mask,bits),bv=UnsignedFloat((bw>>shift)&mask,bits);
                        if(!std::isfinite(av)||!std::isfinite(bv)){++invalid;continue;}
                        pixelMax=std::max(pixelMax,std::abs(av-bv));scale=std::max({scale,std::abs(av),std::abs(bv)});}
                    ++numericPixels;maxAbs=std::max(maxAbs,pixelMax);sumAbs+=pixelMax;
                    if(borderDistance)interiorMaxAbs=std::max(interiorMaxAbs,pixelMax);
                    hdrOverOnePercent+=pixelMax>std::max(1e-6,scale*.01);
                }else if(d.Format==DXGI_FORMAT_R16_FLOAT){
                    uint16_t aw,bw;std::memcpy(&aw,a,2);std::memcpy(&bw,b,2);
                    const auto av=UnsignedFloat(aw&0x7fff,10)*(aw&0x8000?-1:1);
                    const auto bv=UnsignedFloat(bw&0x7fff,10)*(bw&0x8000?-1:1);
                    if(!std::isfinite(av)||!std::isfinite(bv)){++invalid;continue;}
                    const auto error=std::abs(av-bv);++numericPixels;maxAbs=std::max(maxAbs,error);sumAbs+=error;
                    if(borderDistance)interiorMaxAbs=std::max(interiorMaxAbs,error);
                    hdrOverOnePercent+=error>std::max(1e-6,std::max(std::abs(av),std::abs(bv))*.01);
                }
            }
        });
        result["boundaryDifference"]={{"distanceBands",{{"outermost",borderBands[0]},{"pixels1Through3",borderBands[1]},
            {"pixels4Through15",borderBands[2]},{"pixels16OrMore",borderBands[3]}}},
            {"interiorChangedPixels",borderBands[1]+borderBands[2]+borderBands[3]},
            {"sides",{{"left",borderSides[0]},{"right",borderSides[1]},{"top",borderSides[2]},{"bottom",borderSides[3]}}},
            {"interiorExamples",interiorExamples},{"acceptanceTolerance",false}};
        if(before){result["nativeDrawWork"]={{"available",result.value("available",false)},{"changedPixels",nativeWork}};
            result["drawAttribution"]={{"compactChangedPixels",compactWork},{"nativeOnlyChangedPixels",nativeOnly},
                {"compactOnlyChangedPixels",compactOnly},{"bothChangedPixels",bothChanged},{"bothChangedButDifferentPixels",bothDifferent},
                {"scope","image changes, not a geometric coverage mask or correctness tolerance"}};}
        if(d.Format==DXGI_FORMAT_R24G8_TYPELESS)result["depthDifference"]={{"oneUnitPixels",depthOne},{"largerPixels",depthLarger},
            {"maxUnits",maxDepth},{"stencilChangedPixels",stencilChanged},{"unit",1.0/16777215.0}};
        if(d.Format==DXGI_FORMAT_R11G11B10_FLOAT||d.Format==DXGI_FORMAT_R16_FLOAT||d.Format==DXGI_FORMAT_R16G16B16A16_FLOAT)result["linearHDRDifference"]={{"maxChannelAbsoluteError",maxAbs},
            {"maxInteriorChannelAbsoluteError",interiorMaxAbs},
            {"meanMaxChannelErrorOnChangedPixels",numericPixels?sumAbs/numericPixels:0},
            {"overOnePercentPixels",hdrOverOnePercent},{"nonfiniteChannels",invalid},{"acceptanceTolerance",false}};
        if(d.Format==DXGI_FORMAT_R16G16_FLOAT)result["motionVectorDifference"]={{"maxComponentAbsoluteError",maxAbs},
            {"meanMaxComponentErrorOnChangedFinitePixels",numericPixels?sumAbs/numericPixels:0},
            {"nativeNonfinitePixels",nativeNonfinite},{"compactNonfinitePixels",compactNonfinite},
            {"compactNonfiniteExamples",motionInvalidExamples},{"examinedPixels",uint64_t(d.Width)*d.Height},
            {"units","per-eye UV"},{"acceptanceTolerance",false}};
        if(unormChannels){
            JSON channels=JSON::array();
            for(unsigned k=0;k<unormChannels;++k)channels.push_back({{"channel",k},{"bits",unormBits[k]},
                {"changedPixels",unormChanged[k]},{"overOneUnitPixels",unormOverOne[k]},
                {"overTwoUnitPixels",unormOverTwo[k]},{"maxUnits",unormMax[k]},
                {"meanAbsoluteError",double(unormSum[k])/(double(d.Width)*d.Height*((1u<<unormBits[k])-1u))}});
            result["unormDifference"]={{"channels",channels},{"acceptanceTolerance",false}};
        }
        return result;
    }
};
}
#pragma pop_macro("max")
#pragma pop_macro("min")
