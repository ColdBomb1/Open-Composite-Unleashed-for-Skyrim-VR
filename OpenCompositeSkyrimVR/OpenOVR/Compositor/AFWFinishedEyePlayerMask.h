#pragma once
#include "AFWFinishedEyePlayer.h"

namespace afw_finished_player {
// Re-rasterizes retained positions only, with the original cull/depth ranges.
// This is a small geometry pass, not a second skinning or material evaluation.
// Prepare owns allocation; Execute does not allocate, compile, wait or read back.
class Mask {
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11DeviceContext1> context_;
    Ptr<ID3DDeviceContextState> state_;
    Ptr<ID3D11VertexShader> vertex_;
    Ptr<ID3D11PixelShader> pixel_;
    Ptr<ID3D11InputLayout> layout_;
    Ptr<ID3D11Buffer> projection_,limits_;
    Ptr<ID3D11DepthStencilState> depthState_;
    Ptr<ID3D11RenderTargetView> rtv_;
    Ptr<ID3D11DepthStencilView> dsv_;
    Plane mask_,depth_;
    UINT width_=0,height_=0;
    bool prepared_=false,valid_=false;
    const char* failure_="not_prepared";
    bool Fail(const char* why){valid_=false;failure_=why;return false;}
public:
    bool Prepare(ID3D11Device* d,const Bytecode& vertex,const Bytecode& pixel,UINT w,UINT h){
        *this=Mask{};
        if(!d||w<2||h<2||w>8192||h>16384||!vertex.data||!vertex.size||!pixel.data||!pixel.size)return Fail("setup");
        device_=d;width_=w;height_=h;
        Ptr<ID3D11Device1> d1;Ptr<ID3D11DeviceContext> c;d->GetImmediateContext(&c);auto level=d->GetFeatureLevel();
        if(FAILED(device_.As(&d1))||FAILED(c.As(&context_))||FAILED(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&state_)))return Fail("context_state");
        const D3D11_INPUT_ELEMENT_DESC elements[]{{"POSITION",1,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},{"POSITION",2,DXGI_FORMAT_R32G32B32A32_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
        if(FAILED(d->CreateVertexShader(vertex.data,vertex.size,nullptr,&vertex_))||FAILED(d->CreatePixelShader(pixel.data,pixel.size,nullptr,&pixel_))||
            FAILED(d->CreateInputLayout(elements,2,vertex.data,vertex.size,&layout_)))return Fail("shaders");
        D3D11_BUFFER_DESC cb{};cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;cb.ByteWidth=sizeof(Projection);
        if(FAILED(d->CreateBuffer(&cb,nullptr,&projection_)))return Fail("constants");cb.ByteWidth=32;
        if(FAILED(d->CreateBuffer(&cb,nullptr,&limits_)))return Fail("constants");
        D3D11_TEXTURE2D_DESC t{};t.Width=w;t.Height=h;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
        t.Format=DXGI_FORMAT_R8_UINT;t.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        if(FAILED(d->CreateTexture2D(&t,nullptr,&mask_.texture))||FAILED(d->CreateShaderResourceView(mask_.texture.Get(),nullptr,&mask_.srv))||
            FAILED(d->CreateRenderTargetView(mask_.texture.Get(),nullptr,&rtv_)))return Fail("mask");
        t.Format=DXGI_FORMAT_R32_TYPELESS;t.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL;
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=DXGI_FORMAT_R32_FLOAT;sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;
        D3D11_DEPTH_STENCIL_VIEW_DESC zv{};zv.Format=DXGI_FORMAT_D32_FLOAT;zv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        D3D11_DEPTH_STENCIL_DESC zs{};zs.DepthEnable=TRUE;zs.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;zs.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        if(FAILED(d->CreateTexture2D(&t,nullptr,&depth_.texture))||FAILED(d->CreateShaderResourceView(depth_.texture.Get(),&sv,&depth_.srv))||
            FAILED(d->CreateDepthStencilView(depth_.texture.Get(),&zv,&dsv_))||FAILED(d->CreateDepthStencilState(&zs,&depthState_)))return Fail("depth");
        prepared_=true;failure_="not_executed";return true;
    }
    bool Execute(const Projection& projection,const Draw* draws,UINT count,ID3D11ShaderResourceView* sourceDepth){
        valid_=false;if(!prepared_)return Fail("not_prepared");
        if(count>48||(count&&!draws)||!sourceDepth)return Fail("inputs");
        for(float v:projection.values)if(!std::isfinite(v))return Fail("projection");
        Ptr<ID3D11Device> owner;sourceDepth->GetDevice(&owner);if(owner!=device_)return Fail("source_device");
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sourceDepth->GetDesc(&sv);
        if((sv.Format!=DXGI_FORMAT_R32_FLOAT&&sv.Format!=DXGI_FORMAT_R24_UNORM_X8_TYPELESS)||sv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||sv.Texture2D.MostDetailedMip||sv.Texture2D.MipLevels!=1)return Fail("source_view");
        Ptr<ID3D11Resource> resource;sourceDepth->GetResource(&resource);Ptr<ID3D11Texture2D> texture;
        if(resource.Get()==depth_.texture.Get()||resource.Get()==mask_.texture.Get()||FAILED(resource.As(&texture)))return Fail("source_alias");
        D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
        if(desc.Width!=width_||desc.Height!=height_||desc.MipLevels!=1||desc.ArraySize!=1||desc.SampleDesc.Count!=1)return Fail("source_extent");
        for(UINT i=0;i<count;++i){const auto& draw=draws[i];
            if(!draw.rangeIndex||draw.rangeIndex>48)return Fail("range_index");
            if(!draw.vertices||!draw.raster||!draw.count||draw.count%3||draw.offset%32||!std::isfinite(draw.minDepth)||!std::isfinite(draw.maxDepth)||draw.minDepth<0||draw.maxDepth>1||draw.minDepth>=draw.maxDepth)return Fail("draw_layout");
            draw.vertices->GetDevice(&owner);if(owner!=device_)return Fail("draw_device");draw.raster->GetDevice(&owner);if(owner!=device_)return Fail("raster_device");
            D3D11_BUFFER_DESC b{};draw.vertices->GetDesc(&b);if(!(b.BindFlags&D3D11_BIND_VERTEX_BUFFER)||uint64_t(draw.offset)+uint64_t(draw.count)*32>b.ByteWidth)return Fail("draw_bounds");
            D3D11_RASTERIZER_DESC r{};draw.raster->GetDesc(&r);if(r.ScissorEnable||r.FillMode!=D3D11_FILL_SOLID)return Fail("raster_state");
        }
        Ptr<ID3DDeviceContextState> original;context_->SwapDeviceContextState(state_.Get(),&original);context_->ClearState();
        const float clear[4]{};context_->ClearRenderTargetView(rtv_.Get(),clear);context_->ClearDepthStencilView(dsv_.Get(),D3D11_CLEAR_DEPTH,1,0);
        context_->OMSetRenderTargets(1,rtv_.GetAddressOf(),dsv_.Get());context_->OMSetDepthStencilState(depthState_.Get(),0);
        context_->IASetInputLayout(layout_.Get());context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(vertex_.Get(),nullptr,0);context_->PSSetShader(pixel_.Get(),nullptr,0);
        context_->UpdateSubresource(projection_.Get(),0,nullptr,&projection,0,0);context_->VSSetConstantBuffers(0,1,projection_.GetAddressOf());
        context_->PSSetShaderResources(0,1,&sourceDepth);context_->PSSetConstantBuffers(0,1,limits_.GetAddressOf());
        struct Limits{UINT width,height;float minimum,maximum;UINT rangeIndex,padding[3]{};};
        for(UINT i=0;i<count;++i){const auto& draw=draws[i];UINT stride=32;auto* vb=draw.vertices;
            const Limits limits{width_,height_,draw.minDepth,draw.maxDepth,draw.rangeIndex};context_->UpdateSubresource(limits_.Get(),0,nullptr,&limits,0,0);
            const D3D11_VIEWPORT vp{0,0,float(width_),float(height_),draw.minDepth,draw.maxDepth};context_->RSSetViewports(1,&vp);context_->RSSetState(draw.raster);
            context_->IASetVertexBuffers(0,1,&vb,&stride,&draw.offset);context_->Draw(draw.count,0);
        }
        context_->ClearState();context_->SwapDeviceContextState(original.Get(),nullptr);valid_=true;failure_="none";return true;
    }
    const Plane* Image()const{return valid_?&mask_:nullptr;}
    const Plane* Depth()const{return valid_?&depth_:nullptr;}
    const char* Failure()const{return failure_;}
};
}
