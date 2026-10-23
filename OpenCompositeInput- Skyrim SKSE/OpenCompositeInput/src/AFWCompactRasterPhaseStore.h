#pragma once
#include "AFWCompactShaderBank.h"
#include <map>
#include <array>

namespace afw_compact_trial {
// Connected counterpart of the isolated RasterPhaseProbe. A padded output is
// retained across draws; a logical image is materialized only for an SRV, copy,
// comparison or partial-clear boundary. No second camera or extra pixels are
// rendered. This is currently an offscreen verification path.
class RasterPhaseStore {
    template<class T>using Ptr=afw_compact_shader::Ptr<T>;
    template<class T>struct View {Ptr<T> logical,padded;};
    struct Image {
        Ptr<ID3D11Texture2D> logical,padded,logicalBridge,paddedBridge;
        UINT width=0,height=0;bool depth=false,dirty=false;
        // Retain original view identities too; an address must not be reused
        // with a different format/flags while the cached view is alive.
        std::map<ID3D11RenderTargetView*,View<ID3D11RenderTargetView>> rtvs;
        std::map<ID3D11DepthStencilView*,View<ID3D11DepthStencilView>> dsvs;
    };
    std::map<ID3D11Texture2D*,Image> images_;
    Ptr<ID3D11DeviceContext> context_;
    UINT allocations_=0,seeds_=0,flushes_=0,draws_=0;
    Image* Get(ID3D11DeviceContext* c,ID3D11Resource* resource,UINT width,UINT height){
        Ptr<ID3D11Texture2D> logical;if(FAILED(resource->QueryInterface(IID_PPV_ARGS(&logical))))return nullptr;
        if(context_&&context_.Get()!=c)return nullptr;
        auto found=images_.find(logical.Get());
        if(found!=images_.end())return found->second.width==width&&found->second.height==height?&found->second:nullptr;
        if(images_.size()>=32||width>=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)return nullptr;
        Image image;image.logical=logical;image.width=width;image.height=height;
        D3D11_TEXTURE2D_DESC td{};logical->GetDesc(&td);
        if(td.Width!=width||td.Height!=height||td.MipLevels!=1||td.ArraySize!=1||td.SampleDesc.Count!=1||
            td.SampleDesc.Quality||td.Usage!=D3D11_USAGE_DEFAULT||td.CPUAccessFlags||td.MiscFlags)return nullptr;
        image.depth=(td.BindFlags&D3D11_BIND_DEPTH_STENCIL)!=0;
        Ptr<ID3D11Device> d;c->GetDevice(&d);++td.Width;
        if(FAILED(d->CreateTexture2D(&td,nullptr,&image.padded)))return nullptr;
        const D3D11_BOX box{0,0,0,width,height,1};
        if(image.depth){
            td.BindFlags=0;if(FAILED(d->CreateTexture2D(&td,nullptr,&image.paddedBridge)))return nullptr;
            --td.Width;if(FAILED(d->CreateTexture2D(&td,nullptr,&image.logicalBridge)))return nullptr;
            c->CopyResource(image.logicalBridge.Get(),logical.Get());
            c->CopySubresourceRegion(image.paddedBridge.Get(),0,1,0,0,image.logicalBridge.Get(),0,&box);
            c->CopyResource(image.padded.Get(),image.paddedBridge.Get());
        }else c->CopySubresourceRegion(image.padded.Get(),0,1,0,0,logical.Get(),0,&box);
        context_=c;++allocations_;++seeds_;
        return &images_.emplace(logical.Get(),std::move(image)).first->second;
    }
public:
    // Diagnostic reads must not materialize a full logical image per draw.
    ID3D11Texture2D* SampleSource(ID3D11Texture2D* logical,UINT& origin)const{
        origin=0;auto i=images_.find(logical);
        if(i!=images_.end()&&i->second.dirty){origin=1;return i->second.padded.Get();}
        return logical;
    }
    void Reset(){images_.clear();context_.Reset();allocations_=seeds_=flushes_=draws_=0;}
    void Flush(ID3D11Texture2D* logical){
        auto found=images_.find(logical);if(found==images_.end()||!found->second.dirty)return;
        auto& i=found->second;const D3D11_BOX box{1,0,0,1+i.width,i.height,1};
        if(i.depth){
            context_->CopyResource(i.paddedBridge.Get(),i.padded.Get());
            context_->CopySubresourceRegion(i.logicalBridge.Get(),0,0,0,0,i.paddedBridge.Get(),0,&box);
            context_->CopyResource(i.logical.Get(),i.logicalBridge.Get());
        }else context_->CopySubresourceRegion(i.logical.Get(),0,0,0,0,i.padded.Get(),0,&box);
        i.dirty=false;++flushes_;
    }
    // Caller has replaced the logical image (clear/copy/native input seed).
    // Discarding without Flush is deliberate: the old generation is obsolete.
    void Invalidate(ID3D11Texture2D* logical){images_.erase(logical);}
    UINT Allocations()const{return allocations_;}UINT Seeds()const{return seeds_;}
    UINT Flushes()const{return flushes_;}UINT Draws()const{return draws_;}
    class Pass {
        RasterPhaseStore* store_=nullptr;Ptr<ID3D11DeviceContext> context_;
        std::array<Ptr<ID3D11RenderTargetView>,8> previous_;
        Ptr<ID3D11DepthStencilView> previousDepth_;
        D3D11_VIEWPORT viewport_{};D3D11_RECT scissor_{};
        std::array<Image*,9> written_{};
        bool active_=false;
        void Restore(){if(!active_)return;
            std::array<ID3D11RenderTargetView*,8> rt{};for(size_t k=0;k<rt.size();++k)rt[k]=previous_[k].Get();
            context_->OMSetRenderTargets(UINT(rt.size()),rt.data(),previousDepth_.Get());
            context_->RSSetViewports(1,&viewport_);context_->RSSetScissorRects(1,&scissor_);active_=false;
        }
    public:
        Pass()=default;Pass(const Pass&)=delete;Pass& operator=(const Pass&)=delete;
        bool Begin(RasterPhaseStore& store,ID3D11DeviceContext* c,UINT width,UINT height,UINT origin){
            if(context_||!c||!width||!height||origin>1||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
            if(!origin)return true;
            UINT count=1;c->RSGetViewports(&count,&viewport_);
            if(count!=1||viewport_.TopLeftX||viewport_.TopLeftY||viewport_.Width!=float(width)||viewport_.Height!=float(height))return false;
            count=1;c->RSGetScissorRects(&count,&scissor_);
            if(count!=1||!afw_compact_work::BoundedScissor(scissor_,width,height))return false;
            std::array<ID3D11RenderTargetView*,8> rt{};c->OMGetRenderTargets(UINT(rt.size()),rt.data(),&previousDepth_);
            for(size_t k=0;k<rt.size();++k)previous_[k].Attach(rt[k]);
            Ptr<ID3D11Device> d;c->GetDevice(&d);
            for(size_t k=0;k<rt.size();++k)if(rt[k]){
                D3D11_RENDER_TARGET_VIEW_DESC vd{};rt[k]->GetDesc(&vd);
                if(vd.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||vd.Texture2D.MipSlice)return false;
                Ptr<ID3D11Resource> r;rt[k]->GetResource(&r);auto i=store.Get(c,r.Get(),width,height);if(!i)return false;
                auto& view=i->rtvs[rt[k]];
                if(!view.padded&&FAILED(d->CreateRenderTargetView(i->padded.Get(),&vd,&view.padded)))return false;
                view.logical=rt[k];rt[k]=view.padded.Get();written_[k]=i;
            }
            Ptr<ID3D11DepthStencilView> depth;
            if(previousDepth_){
                D3D11_DEPTH_STENCIL_VIEW_DESC vd{};previousDepth_->GetDesc(&vd);
                if(vd.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||vd.Texture2D.MipSlice)return false;
                Ptr<ID3D11Resource> r;previousDepth_->GetResource(&r);auto i=store.Get(c,r.Get(),width,height);if(!i)return false;
                auto& view=i->dsvs[previousDepth_.Get()];
                if(!view.padded&&FAILED(d->CreateDepthStencilView(i->padded.Get(),&vd,&view.padded)))return false;
                view.logical=previousDepth_;depth=view.padded;written_[8]=i;
            }
            context_=c;store_=&store;c->OMSetRenderTargets(UINT(rt.size()),rt.data(),depth.Get());
            auto vp=viewport_;vp.TopLeftX=1;auto sc=scissor_;++sc.left;++sc.right;
            c->RSSetViewports(1,&vp);c->RSSetScissorRects(1,&sc);active_=true;return true;
        }
        void Commit(){if(!active_)return;
            for(auto i:written_)if(i)i->dirty=true;
            ++store_->draws_;Restore();
        }
        void Cancel(){Restore();}
        ~Pass(){Restore();}
    };
};
}
