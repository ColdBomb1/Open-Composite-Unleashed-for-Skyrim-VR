#pragma once
#include "AFWCompactShaderBank.h"
#include "AFWCompactWorkDomain.h"
#include <array>
#include <vector>

namespace afw_compact_trial {
// Bounded, offscreen A/B probe only. Shift private OUTPUTS by one column while
// retaining the logical viewport size and every input image. The paired PS
// subtracts that column from SV_Position before executing its normal code.
// This isolates raster-quad phase without changing screen-space sampling.
// Copies here are diagnostic, not a proposed per-draw production path.
class RasterPhaseProbe {
    template<class T>using Ptr=afw_compact_shader::Ptr<T>;
    struct Image {
        Ptr<ID3D11Texture2D> logical,padded,logicalBridge,paddedBridge;
        bool depth=false;
    };
    std::vector<Image> images_;
    std::array<Ptr<ID3D11RenderTargetView>,8> previous_,padded_;
    Ptr<ID3D11DepthStencilView> previousDepth_,paddedDepth_;
    Ptr<ID3D11DeviceContext> context_;
    D3D11_VIEWPORT viewport_{};D3D11_RECT scissor_{};
    UINT width_=0,height_=0,origin_=0;
    bool active_=false;
    bool Make(ID3D11Device* d,ID3D11Resource* r,Image*& out){
        out=nullptr;Image image;if(FAILED(r->QueryInterface(IID_PPV_ARGS(&image.logical))))return false;
        D3D11_TEXTURE2D_DESC td{};image.logical->GetDesc(&td);
        if(td.Width!=width_||td.Height!=height_||td.MipLevels!=1||td.ArraySize!=1||td.SampleDesc.Count!=1||
           td.SampleDesc.Quality||td.Usage!=D3D11_USAGE_DEFAULT||td.CPUAccessFlags||td.MiscFlags)return false;
        image.depth=(td.BindFlags&D3D11_BIND_DEPTH_STENCIL)!=0;
        td.Width+=origin_;if(FAILED(d->CreateTexture2D(&td,nullptr,&image.padded)))return false;
        if(image.depth){
            td.BindFlags=0;
            if(FAILED(d->CreateTexture2D(&td,nullptr,&image.paddedBridge)))return false;
            td.Width=width_;if(FAILED(d->CreateTexture2D(&td,nullptr,&image.logicalBridge)))return false;
        }
        images_.push_back(std::move(image));out=&images_.back();return true;
    }
    void Seed(Image& i){
        // Partial copies cannot involve a DEPTH_STENCIL allocation. Bridges
        // keep all depth/stencil bits and use full copies at those boundaries.
        const D3D11_BOX box{0,0,0,width_,height_,1};
        if(i.depth){
            context_->CopyResource(i.logicalBridge.Get(),i.logical.Get());
            context_->CopySubresourceRegion(i.paddedBridge.Get(),0,origin_,0,0,i.logicalBridge.Get(),0,&box);
            context_->CopyResource(i.padded.Get(),i.paddedBridge.Get());
        }else context_->CopySubresourceRegion(i.padded.Get(),0,origin_,0,0,i.logical.Get(),0,&box);
    }
    void Restore(){
        if(!active_)return;
        std::array<ID3D11RenderTargetView*,8> rt{};for(size_t k=0;k<rt.size();++k)rt[k]=previous_[k].Get();
        context_->OMSetRenderTargets(UINT(rt.size()),rt.data(),previousDepth_.Get());
        context_->RSSetViewports(1,&viewport_);context_->RSSetScissorRects(1,&scissor_);active_=false;
    }
public:
    RasterPhaseProbe()=default;RasterPhaseProbe(const RasterPhaseProbe&)=delete;
    RasterPhaseProbe& operator=(const RasterPhaseProbe&)=delete;
    bool Begin(ID3D11DeviceContext* c,UINT width,UINT height,UINT origin){
        if(context_||!c||!width||!height||origin>1||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        width_=width;height_=height;origin_=origin;
        if(!origin)return true;
        if(width>=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)return false;
        UINT count=1;c->RSGetViewports(&count,&viewport_);
        if(count!=1||viewport_.TopLeftX||viewport_.TopLeftY||viewport_.Width!=float(width)||viewport_.Height!=float(height))return false;
        count=1;c->RSGetScissorRects(&count,&scissor_);
        if(count!=1||!afw_compact_work::BoundedScissor(scissor_,width,height))return false;
        std::array<ID3D11RenderTargetView*,8> rt{};c->OMGetRenderTargets(UINT(rt.size()),rt.data(),&previousDepth_);
        for(size_t k=0;k<rt.size();++k)previous_[k].Attach(rt[k]);
        Ptr<ID3D11Device> d;c->GetDevice(&d);images_.reserve(9);
        for(size_t k=0;k<rt.size();++k)if(rt[k]){
            D3D11_RENDER_TARGET_VIEW_DESC vd{};rt[k]->GetDesc(&vd);
            if(vd.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||vd.Texture2D.MipSlice)return false;
            Ptr<ID3D11Resource> r;rt[k]->GetResource(&r);Image* i=nullptr;
            if(!Make(d.Get(),r.Get(),i)||FAILED(d->CreateRenderTargetView(i->padded.Get(),&vd,&padded_[k])))return false;
        }
        if(previousDepth_){
            D3D11_DEPTH_STENCIL_VIEW_DESC vd{};previousDepth_->GetDesc(&vd);
            if(vd.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||vd.Texture2D.MipSlice)return false;
            Ptr<ID3D11Resource> r;previousDepth_->GetResource(&r);Image* i=nullptr;
            if(!Make(d.Get(),r.Get(),i)||FAILED(d->CreateDepthStencilView(i->padded.Get(),&vd,&paddedDepth_)))return false;
        }
        if(images_.empty())return false;
        context_=c;for(auto& i:images_)Seed(i);
        for(size_t k=0;k<rt.size();++k)rt[k]=padded_[k].Get();
        c->OMSetRenderTargets(UINT(rt.size()),rt.data(),paddedDepth_.Get());
        auto vp=viewport_;vp.TopLeftX=float(origin);auto sc=scissor_;sc.left+=origin;sc.right+=origin;
        c->RSSetViewports(1,&vp);c->RSSetScissorRects(1,&sc);active_=true;return true;
    }
    void Commit(){
        if(!active_)return;context_->OMSetRenderTargets(0,nullptr,nullptr);
        const D3D11_BOX box{origin_,0,0,origin_+width_,height_,1};
        for(auto& i:images_)if(i.depth){
            context_->CopyResource(i.paddedBridge.Get(),i.padded.Get());
            context_->CopySubresourceRegion(i.logicalBridge.Get(),0,0,0,0,i.paddedBridge.Get(),0,&box);
            context_->CopyResource(i.logical.Get(),i.logicalBridge.Get());
        }else context_->CopySubresourceRegion(i.logical.Get(),0,0,0,0,i.padded.Get(),0,&box);
        Restore();
    }
    ~RasterPhaseProbe(){Restore();}
};
}
