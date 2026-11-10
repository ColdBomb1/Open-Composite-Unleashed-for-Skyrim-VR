#pragma once
#include "AFWFinishedEyeWorld.h"
#include "AFWFinishedEyeBackground.h"

namespace afw_finished_player {
using afw_finished_world::Bytecode;
using afw_finished_world::Images;
using afw_finished_world::Plane;
template<class T> using Ptr=afw_finished_world::Ptr<T>;
struct Programs {Bytecode vertex,color,compose,background,edgeCompose,edgeBackground,packedCompose;bool depthRanges=false;};
using DepthRanges=std::array<std::array<float,4>,48>;
struct Projection {std::array<float,24> values{};};
struct ColorParameters {std::array<float,40> values{};uint32_t width=0,height=0,history=0,padding=0;std::array<float,4> depthRange{};};
struct Crop {uint32_t x=0,y=0,width=0,height=0,sourceWidth=0,eye=0,ui=0,player=1;};
// Sealed single-eye UI and a caller-owned stereo output. Only x..x+width is
// written. This final-output path intentionally has no intermediate depth.
struct PackedTarget {ID3D11UnorderedAccessView* color=nullptr;ID3D11ShaderResourceView* ui=nullptr;uint32_t x=0;};
struct PackedCrop {Crop crop;uint32_t uiSourceX=0,outputX=0,padding[2]{};};
struct Draw {ID3D11Buffer* vertices=nullptr;ID3D11RasterizerState* raster=nullptr;uint32_t offset=0,count=0;float minDepth=0,maxDepth=1;uint32_t rangeIndex=1;};
static_assert(sizeof(Projection)==96&&sizeof(ColorParameters)==192&&sizeof(Crop)==32&&sizeof(PackedCrop)==48);

// Reproject retained animated positions and sample finished source colors.
// No original mesh/material/bone data, native partner image, disk access,
// compilation, allocation, readback or GPU wait occurs in Execute.
class Player {
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11DeviceContext1> context_;
    Ptr<ID3DDeviceContextState> state_;
    Ptr<ID3D11VertexShader> vertex_;
    Ptr<ID3D11PixelShader> color_;
    Ptr<ID3D11ComputeShader> compose_;
    Ptr<ID3D11InputLayout> layout_;
    Ptr<ID3D11Buffer> projection_,parameters_,crop_,ranges_;
    Ptr<ID3D11DepthStencilState> depthState_;
    Plane playerColor_,playerDepth_,resultColor_,resultDepth_;
    Background background_;
    Ptr<ID3D11RenderTargetView> rtv_;
    Ptr<ID3D11DepthStencilView> dsv_;
    uint32_t w_=0,h_=0,ow_=0,oh_=0;
    bool prepared_=false,valid_=false,edgeEnabled_=false,packedEnabled_=false,depthRanges_=false;
    const char* failure_="not_prepared";
    bool Fail(const char* why){valid_=false;failure_=why;return false;}
    bool Buffer(Ptr<ID3D11Buffer>& b,UINT size){b.Reset();D3D11_BUFFER_DESC d{};d.ByteWidth=size;d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        return SUCCEEDED(device_->CreateBuffer(&d,nullptr,&b));}
    bool Make(Plane& p,UINT w,UINT h,DXGI_FORMAT format,UINT bind){p={};D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=format;d.BindFlags=bind|D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(device_->CreateTexture2D(&d,nullptr,&p.texture)))return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=format==DXGI_FORMAT_R32_TYPELESS?DXGI_FORMAT_R32_FLOAT:format;sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;
        if(FAILED(device_->CreateShaderResourceView(p.texture.Get(),&sv,&p.srv)))return false;
        return !(bind&D3D11_BIND_UNORDERED_ACCESS)||SUCCEEDED(device_->CreateUnorderedAccessView(p.texture.Get(),nullptr,&p.uav));}
    bool View(ID3D11ShaderResourceView* view,UINT w,UINT h,DXGI_FORMAT format,DXGI_FORMAT alternate=DXGI_FORMAT_UNKNOWN)const{
        if(!view)return false;Ptr<ID3D11Device> d;view->GetDevice(&d);if(d!=device_)return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};view->GetDesc(&sv);
        if((sv.Format!=format&&sv.Format!=alternate)||sv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||sv.Texture2D.MostDetailedMip||sv.Texture2D.MipLevels!=1)return false;
        Ptr<ID3D11Resource> r;view->GetResource(&r);for(auto* p:{&playerColor_,&playerDepth_,&resultColor_,&resultDepth_})if(r.Get()==p->texture.Get())return false;
        Ptr<ID3D11Texture2D> t;if(FAILED(r.As(&t)))return false;D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);
        return td.Width==w&&td.Height==h&&td.ArraySize==1&&td.MipLevels==1&&td.SampleDesc.Count==1;
    }
    bool Source(const Images& v)const{return View(v.color,w_,h_,DXGI_FORMAT_R8G8B8A8_UNORM)&&View(v.depth,w_,h_,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R24_UNORM_X8_TYPELESS)&&View(v.mask,w_,h_,DXGI_FORMAT_R8_UINT);}
    bool Target(const PackedTarget& output)const{
        if(!output.color||(output.x!=0&&output.x!=ow_)||!View(output.ui,w_,h_,DXGI_FORMAT_R8G8B8A8_UNORM))return false;
        Ptr<ID3D11Device> d;output.color->GetDevice(&d);if(d!=device_)return false;
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};output.color->GetDesc(&uv);
        if(uv.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||uv.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||uv.Texture2D.MipSlice)return false;
        Ptr<ID3D11Resource> r;output.color->GetResource(&r);Ptr<ID3D11Texture2D> t;if(FAILED(r.As(&t)))return false;
        D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);
        return td.Width==ow_*2&&td.Height==oh_&&td.MipLevels==1&&td.ArraySize==1&&td.SampleDesc.Count==1;
    }
public:
    bool Prepare(ID3D11Device* device,const Programs& code,UINT w,UINT h,UINT ow,UINT oh){
        prepared_=valid_=false;
        if(!device||w<2||h<2||w>8192||h>16384||ow<2||oh<2||ow>w||oh>h||!code.vertex.data||!code.vertex.size||!code.color.data||!code.color.size||!code.compose.data||!code.compose.size)return Fail("setup");
        device_=device;w_=w;h_=h;ow_=ow;oh_=oh;depthRanges_=code.depthRanges;
        edgeEnabled_=code.edgeCompose.data&&code.edgeCompose.size&&code.edgeBackground.data&&code.edgeBackground.size;
        if((code.edgeCompose.data||code.edgeCompose.size||code.edgeBackground.data||code.edgeBackground.size)&&!edgeEnabled_)return Fail("edge_shader_pair");
        if(edgeEnabled_&&(!code.background.data||!code.background.size||w!=ow||h!=oh))return Fail("edge_background_setup");
        packedEnabled_=code.packedCompose.data&&code.packedCompose.size;
        if((code.packedCompose.data||code.packedCompose.size)&&!packedEnabled_)return Fail("packed_shader");
        if(packedEnabled_&&(!edgeEnabled_||w!=ow||h!=oh))return Fail("packed_setup");
        const auto composition=packedEnabled_?code.packedCompose:edgeEnabled_?code.edgeCompose:code.compose;
        context_.Reset();state_.Reset();vertex_.Reset();color_.Reset();compose_.Reset();layout_.Reset();rtv_.Reset();dsv_.Reset();depthState_.Reset();
        Ptr<ID3D11Device1> d;Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);const auto level=device->GetFeatureLevel();
        if(FAILED(device->QueryInterface(IID_PPV_ARGS(&d)))||FAILED(c.As(&context_))||
            FAILED(d->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&state_)))return Fail("context_state");
        const D3D11_INPUT_ELEMENT_DESC elements[]{{"POSITION",1,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},{"POSITION",2,DXGI_FORMAT_R32G32B32A32_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
        if(FAILED(device->CreateVertexShader(code.vertex.data,code.vertex.size,nullptr,&vertex_))||FAILED(device->CreatePixelShader(code.color.data,code.color.size,nullptr,&color_))||
            FAILED(device->CreateComputeShader(composition.data,composition.size,nullptr,&compose_))||FAILED(device->CreateInputLayout(elements,2,code.vertex.data,code.vertex.size,&layout_)))return Fail("shaders");
        resultColor_={};resultDepth_={};
        if(!Buffer(projection_,sizeof(Projection))||!Buffer(parameters_,sizeof(ColorParameters))||!Buffer(crop_,sizeof(PackedCrop))||(depthRanges_&&!Buffer(ranges_,sizeof(DepthRanges)))||
            !Make(playerColor_,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_RENDER_TARGET)||!Make(playerDepth_,w,h,DXGI_FORMAT_R32_TYPELESS,D3D11_BIND_DEPTH_STENCIL)||
            (!packedEnabled_&&(!Make(resultColor_,ow,oh,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_UNORDERED_ACCESS)||!Make(resultDepth_,ow,oh,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_UNORDERED_ACCESS))))return Fail("allocation");
        D3D11_DEPTH_STENCIL_VIEW_DESC zv{};zv.Format=DXGI_FORMAT_D32_FLOAT;zv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        D3D11_DEPTH_STENCIL_DESC zs{};zs.DepthEnable=TRUE;zs.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;zs.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        if(FAILED(device->CreateRenderTargetView(playerColor_.texture.Get(),nullptr,&rtv_))||FAILED(device->CreateDepthStencilView(playerDepth_.texture.Get(),&zv,&dsv_))||FAILED(device->CreateDepthStencilState(&zs,&depthState_)))return Fail("raster_targets");
        if(!background_.Prepare(device,code.background,w,h,code.edgeBackground))return Fail("background_setup");
        prepared_=true;failure_="not_executed";return true;
    }
    bool Execute(const Projection& projection,const ColorParameters& params,const Crop& crop,const Draw* draws,UINT count,const Images& current,const Images* history,
        ID3D11ShaderResourceView* worldColor,ID3D11ShaderResourceView* worldDepth,ID3D11ShaderResourceView* ui=nullptr,const afw_finished_world::EdgeEvidence* edge=nullptr,const PackedTarget* packed=nullptr,const DepthRanges* historyRanges=nullptr){
        valid_=false;
        if(!prepared_)return Fail("not_prepared");
        if(depthRanges_!=bool(historyRanges))return Fail("history_depth_range_contract");
        if(historyRanges)for(const auto& range:*historyRanges)for(float v:range)if(!std::isfinite(v))return Fail("history_depth_range_value");
        if(packedEnabled_!=bool(packed)||(packed&&(!Target(*packed)||crop.ui||crop.x||crop.y)))return Fail("packed_target");
        if(crop.width!=ow_||crop.height!=oh_||crop.sourceWidth!=w_||uint64_t(crop.x)+ow_>w_||uint64_t(crop.y)+oh_>h_||crop.eye>1||crop.ui>1||crop.player>1||count>48||(count&&!draws)||(!crop.player&&count))return Fail("crop_or_draws");
        if(params.width!=w_||params.height!=h_||params.history>1||params.padding||params.values[38]<0||params.values[38]>.01f||params.values[39]<0||params.values[39]*2+2>=(std::min)(w_,h_))return Fail("parameters");
        if(edgeEnabled_!=bool(edge)||(edge&&!View(edge->confidence,ow_,oh_,DXGI_FORMAT_R8_UNORM)))return Fail("edge_views");
        for(float f:projection.values)if(!std::isfinite(f))return Fail("projection");
        for(float f:params.values)if(!std::isfinite(f))return Fail("color_parameters");
        for(unsigned i=0;i<4;i+=2)if(!std::isfinite(params.depthRange[i])||!std::isfinite(params.depthRange[i+1])||params.depthRange[i]<0||params.depthRange[i+1]>1||params.depthRange[i]>=params.depthRange[i+1])return Fail("depth_range");
        if(!Source(current)||(params.history&&(!history||!Source(*history)))||!View(worldColor,ow_,oh_,DXGI_FORMAT_R8G8B8A8_UNORM)||!View(worldDepth,ow_,oh_,DXGI_FORMAT_R32_FLOAT)||
            (crop.ui&&!View(ui,w_*2,h_,DXGI_FORMAT_R8G8B8A8_UNORM)))return Fail("source_views");
        for(UINT i=0;i<count;++i){const auto& item=draws[i];if(!item.vertices||!item.raster||!item.count||item.count%3||item.offset%32||!std::isfinite(item.minDepth)||!std::isfinite(item.maxDepth)||item.minDepth<0||item.maxDepth>1||item.minDepth>=item.maxDepth)return Fail("draw_layout");
            Ptr<ID3D11Device> owner;item.vertices->GetDevice(&owner);if(owner!=device_)return Fail("draw_device");item.raster->GetDevice(&owner);if(owner!=device_)return Fail("raster_device");
            D3D11_BUFFER_DESC b{};item.vertices->GetDesc(&b);if(!(b.BindFlags&D3D11_BIND_VERTEX_BUFFER)||uint64_t(item.offset)+uint64_t(item.count)*32>b.ByteWidth)return Fail("draw_bounds");
            D3D11_RASTERIZER_DESC r{};item.raster->GetDesc(&r);if(r.ScissorEnable||r.FillMode!=D3D11_FILL_SOLID)return Fail("raster_state");}
        Ptr<ID3DDeviceContextState> original;context_->SwapDeviceContextState(state_.Get(),&original);context_->ClearState();
        const float empty[4]{};context_->ClearRenderTargetView(rtv_.Get(),empty);context_->ClearDepthStencilView(dsv_.Get(),D3D11_CLEAR_DEPTH,1,0);
        context_->UpdateSubresource(projection_.Get(),0,nullptr,&projection,0,0);context_->UpdateSubresource(parameters_.Get(),0,nullptr,&params,0,0);
        const PackedCrop composition{crop,0,packed?packed->x:0,{0,0}};
        context_->UpdateSubresource(crop_.Get(),0,nullptr,&composition,0,0);context_->OMSetRenderTargets(1,rtv_.GetAddressOf(),dsv_.Get());context_->OMSetDepthStencilState(depthState_.Get(),0);
        context_->IASetInputLayout(layout_.Get());context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);context_->VSSetShader(vertex_.Get(),nullptr,0);context_->PSSetShader(color_.Get(),nullptr,0);
        context_->VSSetConstantBuffers(0,1,projection_.GetAddressOf());context_->PSSetConstantBuffers(0,1,parameters_.GetAddressOf());
        if(depthRanges_){context_->UpdateSubresource(ranges_.Get(),0,nullptr,historyRanges,0,0);context_->PSSetConstantBuffers(1,1,ranges_.GetAddressOf());}
        ID3D11ShaderResourceView* source[]{current.color,current.depth,current.mask,params.history?history->color:nullptr,params.history?history->depth:nullptr,params.history?history->mask:nullptr};context_->PSSetShaderResources(0,6,source);
        auto perDraw=params;
        for(UINT i=0;i<count;++i){const auto& item=draws[i];const UINT stride=32;auto* vertices=item.vertices;
            if(depthRanges_&&(perDraw.depthRange[0]!=item.minDepth||perDraw.depthRange[1]!=item.maxDepth)){
                perDraw.depthRange[0]=item.minDepth;perDraw.depthRange[1]=item.maxDepth;
                context_->UpdateSubresource(parameters_.Get(),0,nullptr,&perDraw,0,0);
            }
            context_->IASetVertexBuffers(0,1,&vertices,&stride,&item.offset);context_->RSSetState(item.raster);
            const D3D11_VIEWPORT vp{0,0,float(w_),float(h_),item.minDepth,item.maxDepth};context_->RSSetViewports(1,&vp);context_->Draw(item.count,0);}
        context_->ClearState();background_.Execute(context_.Get(),worldColor,worldDepth,edge);context_->ClearState();
        ID3D11ShaderResourceView* planes[]{worldColor,worldDepth,playerColor_.srv.Get(),playerDepth_.srv.Get(),packed?packed->ui:crop.ui?ui:nullptr};
        context_->CSSetShaderResources(0,5,planes);ID3D11UnorderedAccessView* outputs[]{packed?packed->color:resultColor_.uav.Get(),packed?nullptr:resultDepth_.uav.Get()};context_->CSSetUnorderedAccessViews(0,2,outputs,nullptr);
        background_.Bind(context_.Get());
        if(edge){auto* evidence=edge->confidence;context_->CSSetShaderResources(12,1,&evidence);}
        context_->CSSetConstantBuffers(0,1,crop_.GetAddressOf());context_->CSSetShader(compose_.Get(),nullptr,0);context_->Dispatch((ow_+7)/8,(oh_+7)/8,1);
        context_->ClearState();context_->SwapDeviceContextState(original.Get(),nullptr);valid_=true;failure_="none";return true;
    }
    void Invalidate(){valid_=false;}
    bool Matches(ID3D11Device* device,UINT w,UINT h,UINT ow,UINT oh)const{return prepared_&&device_.Get()==device&&w_==w&&h_==h&&ow_==ow&&oh_==oh;}
    const char* Failure()const{return failure_;}
    const Plane* Color()const{return valid_&&!packedEnabled_?&resultColor_:nullptr;}
    const Plane* Depth()const{return valid_&&!packedEnabled_?&resultDepth_:nullptr;}
    const Plane* PlayerColor()const{return valid_?&playerColor_:nullptr;}
    const Plane* PlayerDepth()const{return valid_?&playerDepth_:nullptr;}
    uint64_t TextureBytes()const{return uint64_t(w_)*h_*8+(packedEnabled_?0:uint64_t(ow_)*oh_*8);}
};
}
