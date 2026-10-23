#pragma once
#include "AFWCompactSceneInputs.h"
#include "AFWQueryDrawEffects.h"

namespace afw_compact_trial {
// One camera, native hardware pixel addresses, compact shader inputs. The
// active half is copied back after the draw; the other half is never consumed.
// Keeping raster/depth coordinates identical avoids right-eye interpolation
// differences at EQUAL/near-equal depth tests. This is temporary address storage,
// not an additional render or an input from the native scene color.
class NativeWaterRaster {
    Ptr<ID3D11Texture2D> scratch_;
    Ptr<ID3D11RenderTargetView> target_;
    D3D11_TEXTURE2D_DESC extent_{};
    DXGI_FORMAT format_=DXGI_FORMAT_UNKNOWN;
    UINT draws_=0;
public:
    void Reset(){scratch_.Reset();target_.Reset();extent_={};format_=DXGI_FORMAT_UNKNOWN;draws_=0;}
    JSON Report()const{return {{"draws",draws_},{"oneCameraPerDraw",true},{"nativeColorSeeds",0},
        {"scratchWidth",extent_.Width},{"scratchHeight",extent_.Height},{"performanceMeasured",false}};}
    class Pass {
        NativeWaterRaster* owner_=nullptr;
        Ptr<ID3D11DeviceContext> context_;
        std::array<Ptr<ID3D11RenderTargetView>,8> targets_;
        Ptr<ID3D11DepthStencilView> depth_,nativeDepth_;
        Ptr<ID3D11PixelShader> shader_;
        Ptr<ID3D11RasterizerState> raster_,scissored_;
        Ptr<ID3D11Texture2D> output_;
        D3D11_VIEWPORT viewport_{};
        D3D11_RECT scissor_{};
        UINT scissorCount_=0,eye_=0,width_=0,height_=0;
        void Restore(){
            if(!context_)return;
            std::array<ID3D11RenderTargetView*,8> raw{};for(UINT i=0;i<8;++i)raw[i]=targets_[i].Get();
            context_->OMSetRenderTargets(8,raw.data(),depth_.Get());context_->PSSetShader(shader_.Get(),nullptr,0);
            context_->RSSetState(raster_.Get());context_->RSSetViewports(1,&viewport_);
            context_->RSSetScissorRects(scissorCount_,scissorCount_?&scissor_:nullptr);context_.Reset();
        }
    public:
        ~Pass(){Restore();}
        bool Begin(NativeWaterRaster& owner,ID3D11DeviceContext* c,ID3D11Texture2D* nativeDepth,
            ID3D11PixelShader* pixel,UINT eye,UINT width,UINT height){
            if(context_||!c||!nativeDepth||!pixel||eye>1||!width||!height)return false;
            const auto effects=afw_native_mirror::QueryDrawEffects::Inspect(c);
            if(effects.depth||effects.stencil||effects.uav||effects.streamOutput)return false;
            std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),&depth_);
            for(UINT i=0;i<8;++i)targets_[i].Attach(raw[i]);
            if(!targets_[0]||!depth_)return false;
            for(UINT i=1;i<8;++i)if(targets_[i])return false;
            output_=Texture(targets_[0].Get());if(!output_||output_.Get()==nativeDepth)return false;
            D3D11_TEXTURE2D_DESC td{},dd{};output_->GetDesc(&td);nativeDepth->GetDesc(&dd);
            if(td.Width!=width||td.Height!=height||dd.Width!=2*width||dd.Height!=height||
                td.MipLevels!=1||td.ArraySize!=1||td.SampleDesc.Count!=1||td.SampleDesc.Quality||
                dd.MipLevels!=1||dd.ArraySize!=1||dd.SampleDesc.Count!=1||dd.SampleDesc.Quality)return false;
            D3D11_RENDER_TARGET_VIEW_DESC vd{};targets_[0]->GetDesc(&vd);
            D3D11_DEPTH_STENCIL_VIEW_DESC zd{};depth_->GetDesc(&zd);
            if(vd.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||vd.Texture2D.MipSlice||
                zd.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||zd.Texture2D.MipSlice)return false;
            UINT count=1;c->RSGetViewports(&count,&viewport_);if(count!=1||viewport_.TopLeftX||viewport_.TopLeftY||
                viewport_.Width!=float(width)||viewport_.Height!=float(height))return false;
            scissorCount_=1;c->RSGetScissorRects(&scissorCount_,&scissor_);if(scissorCount_>1)return false;
            c->RSGetState(&raster_);D3D11_RASTERIZER_DESC rd{};
            if(raster_)raster_->GetDesc(&rd);else{rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_BACK;rd.DepthClipEnable=TRUE;}
            D3D11_RECT region{LONG(eye*width),0,LONG((eye+1)*width),LONG(height)};
            if(rd.ScissorEnable){
                if(!scissorCount_||scissor_.left<0||scissor_.top<0||scissor_.right>LONG(width)||scissor_.bottom>LONG(height))return false;
                region={scissor_.left+LONG(eye*width),scissor_.top,scissor_.right+LONG(eye*width),scissor_.bottom};
            }
            Ptr<ID3D11Device> device;c->GetDevice(&device);
            if(FAILED(device->CreateDepthStencilView(nativeDepth,&zd,&nativeDepth_)))return false;
            if(!rd.ScissorEnable){rd.ScissorEnable=TRUE;if(FAILED(device->CreateRasterizerState(&rd,&scissored_)))return false;}
            if(!owner.scratch_||owner.extent_.Width!=2*width||owner.extent_.Height!=height||
                owner.extent_.Format!=td.Format||owner.format_!=vd.Format){
                owner.scratch_.Reset();owner.target_.Reset();td.Width*=2;td.BindFlags=D3D11_BIND_RENDER_TARGET;
                td.Usage=D3D11_USAGE_DEFAULT;td.CPUAccessFlags=td.MiscFlags=0;
                if(FAILED(device->CreateTexture2D(&td,nullptr,&owner.scratch_))||
                    FAILED(device->CreateRenderTargetView(owner.scratch_.Get(),&vd,&owner.target_)))return false;
                owner.extent_=td;owner.format_=vd.Format;
            }
            UINT classes=0;c->PSGetShader(&shader_,nullptr,&classes);if(classes)return false;
            context_=c;owner_=&owner;eye_=eye;width_=width;height_=height;
            c->OMSetRenderTargets(0,nullptr,nullptr);
            c->CopySubresourceRegion(owner.scratch_.Get(),0,eye*width,0,0,output_.Get(),0,nullptr);
            auto rt=owner.target_.Get();c->OMSetRenderTargets(1,&rt,nativeDepth_.Get());
            c->PSSetShader(pixel,nullptr,0);if(scissored_)c->RSSetState(scissored_.Get());
            auto vp=viewport_;vp.Width=float(2*width);c->RSSetViewports(1,&vp);c->RSSetScissorRects(1,&region);
            return true;
        }
        void Commit(){
            if(!context_)return;
            context_->OMSetRenderTargets(0,nullptr,nullptr);
            D3D11_BOX box{eye_*width_,0,0,(eye_+1)*width_,height_,1};
            context_->CopySubresourceRegion(output_.Get(),0,0,0,0,owner_->scratch_.Get(),0,&box);
            ++owner_->draws_;Restore();
        }
    };
};
}
