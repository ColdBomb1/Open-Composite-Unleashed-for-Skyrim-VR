#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdint>

// Bounded sparse copies only. Poll never flushes, waits or maps synchronously.
// SDK motion/depth refer to the DX11 aliases of the exact shared DX12 inputs.
namespace fsr_motion_audit {
struct Metadata {
    unsigned eye=0,width=0,height=0;
    uint64_t frame=0;
    float transform[16]{},jitterDelta[2]{};
    bool cameraValid=false,normalized=false,nativeUsed=true;
};
struct Inputs {
    ID3D11Texture2D* raw=nullptr;
    ID3D11Texture2D* prepared=nullptr;
    ID3D11Texture2D* sdkMotion=nullptr;
    ID3D11Texture2D* sdkDepth=nullptr;
    unsigned rawX=0,rawY=0,preparedX=0,preparedY=0;
};
struct Result {
    Metadata meta;
    unsigned pixels=0,copyMismatch=0,depthValid=0;
    std::array<unsigned,3> zero{},nonfinite{};
    std::array<double,3> meanLength{};
    double cameraMeanLength=0,cameraErrorMedian=0,cameraErrorP90=0,normalizationErrorMax=0;
    double sdkMeanX=0,sdkMeanY=0;
    std::array<uint64_t,3> hash{};
};
inline float Half(uint16_t h) {
    const unsigned exponent=(h>>10)&31,mantissa=h&1023;
    const float sign=(h&0x8000)?-1.f:1.f;
    if(exponent==31)return mantissa?NAN:sign*INFINITY;
    return sign*std::ldexp(exponent?float(1024+mantissa):float(mantissa),exponent?int(exponent)-25:-24);
}
class Probe {
    static constexpr unsigned patch=8,sites=9,packedWidth=patch*sites;
    struct Slot {
        std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>,4> staging;
        Metadata meta;
        std::array<unsigned,sites> x{},y{};
        bool pending=false;
    };
    std::array<Slot,6> slots_{}; // three pending slots per eye, ~54 KiB total
    bool failed_=false;
public:
    bool Failed()const{return failed_;}
    unsigned Pending()const{unsigned n=0;for(const auto& s:slots_)n+=s.pending;return n;}
    bool Enqueue(ID3D11DeviceContext* ctx,const Inputs& input,const Metadata& meta) {
        if(failed_||meta.eye>1||meta.width<32||meta.height<32)return false;
        Slot* slot=nullptr;
        for(unsigned i=meta.eye*3;i<meta.eye*3+3;++i)if(!slots_[i].pending){slot=&slots_[i];break;}
        if(!slot)return false; // saturated: skip, never wait for a slot
        const std::array<ID3D11Texture2D*,4> sources{input.raw,input.prepared,input.sdkMotion,input.sdkDepth};
        const unsigned ox[]{input.rawX,input.preparedX,0,0},oy[]{input.rawY,input.preparedY,0,0};
        for(unsigned k=0;k<4;++k){
            if(!sources[k])return false;
            D3D11_TEXTURE2D_DESC d{};sources[k]->GetDesc(&d);
            if(d.Format!=(k==3?DXGI_FORMAT_R32_FLOAT:DXGI_FORMAT_R16G16_FLOAT)||d.SampleDesc.Count!=1||
                ox[k]>d.Width||oy[k]>d.Height||meta.width>d.Width-ox[k]||meta.height>d.Height-oy[k])return false;
        }
        if(!slot->staging[0]){
            Microsoft::WRL::ComPtr<ID3D11Device> device;ctx->GetDevice(&device);
            D3D11_TEXTURE2D_DESC d{};d.Width=packedWidth;d.Height=patch;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            for(unsigned k=0;k<4;++k){d.Format=k==3?DXGI_FORMAT_R32_FLOAT:DXGI_FORMAT_R16G16_FLOAT;
                if(FAILED(device->CreateTexture2D(&d,nullptr,&slot->staging[k]))){failed_=true;return false;}}
        }
        slot->meta=meta;
        for(unsigned n=0;n<sites;++n){
            slot->x[n]=meta.width*(1+n%3)/4-patch/2;
            slot->y[n]=meta.height*(1+n/3)/4-patch/2;
            for(unsigned k=0;k<4;++k){
                const D3D11_BOX box{slot->x[n]+ox[k],slot->y[n]+oy[k],0,
                    slot->x[n]+ox[k]+patch,slot->y[n]+oy[k]+patch,1};
                ctx->CopySubresourceRegion(slot->staging[k].Get(),0,n*patch,0,0,sources[k],0,&box);
            }
        }
        slot->pending=true;return true;
    }
    template<class Callback> void Poll(ID3D11DeviceContext* ctx,Callback&& callback) {
        if(failed_)return;
        for(auto& s:slots_)if(s.pending){
            std::array<D3D11_MAPPED_SUBRESOURCE,4> mapped{};unsigned count=0;
            for(;count<4;++count){
                const auto hr=ctx->Map(s.staging[count].Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped[count]);
                if(hr==DXGI_ERROR_WAS_STILL_DRAWING)break;
                if(FAILED(hr)){failed_=true;break;}
            }
            if(count<4){for(unsigned k=0;k<count;++k)ctx->Unmap(s.staging[k].Get(),0);continue;}
            Result r{};r.meta=s.meta;r.hash.fill(14695981039346656037ull);
            std::vector<double> errors;errors.reserve(patch*patch*sites);
            std::array<unsigned,3> finite{};
            for(unsigned n=0;n<sites;++n)for(unsigned y=0;y<patch;++y)for(unsigned x=0;x<patch;++x){
                std::array<uint32_t,4> bits{};
                for(unsigned k=0;k<4;++k)memcpy(&bits[k],static_cast<const uint8_t*>(mapped[k].pData)+
                    y*mapped[k].RowPitch+(n*patch+x)*4,4);
                ++r.pixels;r.copyMismatch+=bits[1]!=bits[2];
                float vx[3],vy[3];
                for(unsigned k=0;k<3;++k){vx[k]=Half(uint16_t(bits[k]));vy[k]=Half(uint16_t(bits[k]>>16));
                    r.hash[k]=(r.hash[k]^bits[k])*1099511628211ull;
                    r.zero[k]+=vx[k]==0&&vy[k]==0;
                    if(!std::isfinite(vx[k])||!std::isfinite(vy[k])){++r.nonfinite[k];continue;}
                    ++finite[k];r.meanLength[k]+=std::hypot(vx[k]*s.meta.width,vy[k]*s.meta.height);
                }
                if(std::isfinite(vx[2])&&std::isfinite(vy[2])){r.sdkMeanX+=vx[2]*s.meta.width;r.sdkMeanY+=vy[2]*s.meta.height;}
                if(s.meta.nativeUsed&&std::isfinite(vx[0])&&std::isfinite(vy[0])&&std::isfinite(vx[1])&&std::isfinite(vy[1])){
                    const double jx=s.meta.normalized?s.meta.jitterDelta[0]:0,jy=s.meta.normalized?s.meta.jitterDelta[1]:0;
                    r.normalizationErrorMax=std::max(r.normalizationErrorMax,std::hypot(
                        (vx[1]-vx[0]+jx)*s.meta.width,(vy[1]-vy[0]+jy)*s.meta.height));
                }
                float depth;memcpy(&depth,&bits[3],4);
                if(!s.meta.cameraValid||!std::isfinite(depth)||depth<=0||depth>=1)continue;
                const double u=(s.x[n]+x+.5)/s.meta.width,v=(s.y[n]+y+.5)/s.meta.height;
                const double p[]{2*u-1,1-2*v,depth,1};double old[4]{};
                for(unsigned a=0;a<4;++a)for(unsigned b=0;b<4;++b)old[a]+=s.meta.transform[b*4+a]*p[b];
                if(!std::isfinite(old[3])||old[3]<=1e-6)continue;
                const double cameraX=(old[0]/old[3]*.5+.5-u-s.meta.jitterDelta[0])*s.meta.width;
                const double cameraY=(.5-old[1]/old[3]*.5-v-s.meta.jitterDelta[1])*s.meta.height;
                if(!std::isfinite(cameraX)||!std::isfinite(cameraY))continue;
                ++r.depthValid;r.cameraMeanLength+=std::hypot(cameraX,cameraY);
                if(std::isfinite(vx[2])&&std::isfinite(vy[2])){
                    const double jx=s.meta.normalized?0:s.meta.jitterDelta[0],jy=s.meta.normalized?0:s.meta.jitterDelta[1];
                    errors.push_back(std::hypot((vx[2]-jx)*s.meta.width-cameraX,(vy[2]-jy)*s.meta.height-cameraY));
                }
            }
            for(unsigned k=0;k<4;++k)ctx->Unmap(s.staging[k].Get(),0);
            s.pending=false;
            for(unsigned k=0;k<3;++k)if(finite[k])r.meanLength[k]/=finite[k];
            if(finite[2]){r.sdkMeanX/=finite[2];r.sdkMeanY/=finite[2];}
            if(r.depthValid)r.cameraMeanLength/=r.depthValid;
            if(!errors.empty()){std::sort(errors.begin(),errors.end());r.cameraErrorMedian=errors[errors.size()/2];r.cameraErrorP90=errors[(errors.size()-1)*9/10];}
            callback(r);
        }
    }
};
}
