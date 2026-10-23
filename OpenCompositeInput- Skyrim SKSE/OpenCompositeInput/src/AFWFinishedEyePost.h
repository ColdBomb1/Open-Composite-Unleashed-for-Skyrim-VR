#pragma once
#include <d3d11_1.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>
#include "AFWDrawObserver.h"
#include "AFWLateColorIdentity.h"

namespace afw_finished_post {
// Final color is already complete before reconstruction. Only the selected
// physical eye and one filtering texel at the packed seam are consumed by the
// subsequent copy. This class never restricts tone mapping: its full input is
// needed when the final shader's CURRENT sampling map crosses the stereo seam.
class FinalColor {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11RasterizerState> cachedOriginal_,cachedSelected_;
public:
    uint64_t draws=0,nativePixels=0,issuedPixels=0,rejected=0;
    std::array<uint64_t,2> eyeDraws{};
    static D3D11_RECT Region(UINT width,UINT height,UINT eye){
        const LONG half=LONG(width/2);
        return {eye?(std::max)(0L,half-1):0,0,
            eye?LONG(width):(std::min)(LONG(width),half+1),LONG(height)};
    }
    bool Issue(ID3D11DeviceContext* c,const afw_probe::ObservedDraw& draw,UINT eye,
        bool(*prepare)(ID3D11DeviceContext*,void*)=nullptr,void* user=nullptr){
        if(!c||eye>1||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!draw.original||
            draw.kind!=afw_probe::ObservedDraw::Kind::Indexed||draw.count!=6||draw.start||draw.base)return false;
        Ptr<ID3D11PixelShader> ps;Ptr<ID3D11VertexShader> vs;UINT classes=0;
        c->PSGetShader(&ps,nullptr,&classes);if(classes||afw_late_color::Identity(ps.Get())!=2)return false;
        c->VSGetShader(&vs,nullptr,&classes);UINT byteSize=0;
        if(classes||!vs||FAILED(vs->GetPrivateData(afw_late_color::BytecodeId,&byteSize,nullptr))||byteSize!=624)return false;
        Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
        if(gs||hs||ds)return false;
        std::array<ID3D11RenderTargetView*,8> raw{};Ptr<ID3D11DepthStencilView> depth;
        c->OMGetRenderTargets(UINT(raw.size()),raw.data(),&depth);
        std::array<Ptr<ID3D11RenderTargetView>,8> colors;for(UINT i=0;i<8;++i)colors[i].Attach(raw[i]);
        if(!colors[0])return false;for(UINT i=1;i<8;++i)if(colors[i])return false;
        Ptr<ID3D11Resource> output,input;colors[0]->GetResource(&output);
        Ptr<ID3D11ShaderResourceView> srv;c->PSGetShaderResources(0,1,&srv);if(!srv)return false;srv->GetResource(&input);
        Ptr<ID3D11Texture2D> out,in;if(output==input||FAILED(output.As(&out))||FAILED(input.As(&in)))return false;
        D3D11_TEXTURE2D_DESC od{},id{};out->GetDesc(&od);in->GetDesc(&id);
        D3D11_RENDER_TARGET_VIEW_DESC ov{};colors[0]->GetDesc(&ov);
        D3D11_SHADER_RESOURCE_VIEW_DESC iv{};srv->GetDesc(&iv);
        const auto layout=[](const D3D11_TEXTURE2D_DESC& d){return d.Width&&!(d.Width&1)&&d.Height&&
            d.MipLevels==1&&d.ArraySize==1&&d.SampleDesc.Count==1&&d.Format==DXGI_FORMAT_R8G8B8A8_UNORM;};
        if(!layout(od)||!layout(id)||od.Width!=id.Width||od.Height!=id.Height||
            ov.Format!=od.Format||ov.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||ov.Texture2D.MipSlice||
            iv.Format!=id.Format||iv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
            iv.Texture2D.MostDetailedMip||iv.Texture2D.MipLevels!=1)return false;
        UINT count=16;std::array<D3D11_VIEWPORT,16> viewports{};c->RSGetViewports(&count,viewports.data());
        const auto& v=viewports[0];
        if(count!=1||v.TopLeftX||v.TopLeftY||v.Width!=od.Width||v.Height!=od.Height||v.MinDepth||v.MaxDepth!=1)return false;
        D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);
        Ptr<ID3D11Buffer> vb,ib;UINT stride=0,offset=0,indexOffset=0;DXGI_FORMAT format{};
        c->IAGetVertexBuffers(0,1,&vb,&stride,&offset);c->IAGetIndexBuffer(&ib,&format,&indexOffset);
        D3D11_BUFFER_DESC vd{},bd{};if(vb)vb->GetDesc(&vd);if(ib)ib->GetDesc(&bd);
        if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST||!vb||!ib||stride!=20||offset||
            format!=DXGI_FORMAT_R16_UINT||indexOffset||vd.ByteWidth!=80||bd.ByteWidth!=12)return false;
        Ptr<ID3D11DepthStencilState> z;UINT stencilRef=0;c->OMGetDepthStencilState(&z,&stencilRef);
        D3D11_DEPTH_STENCIL_DESC zd{};if(z)z->GetDesc(&zd);else zd.DepthEnable=TRUE;
        const auto readonly=[](const D3D11_DEPTH_STENCILOP_DESC& d){return d.StencilFailOp==D3D11_STENCIL_OP_KEEP&&
            d.StencilDepthFailOp==D3D11_STENCIL_OP_KEEP&&d.StencilPassOp==D3D11_STENCIL_OP_KEEP;};
        if(zd.DepthEnable||(zd.StencilEnable&&(!readonly(zd.FrontFace)||!readonly(zd.BackFace))))return false;
        Ptr<ID3D11BlendState> blend;FLOAT factor[4]{};UINT mask=0;c->OMGetBlendState(&blend,factor,&mask);
        D3D11_BLEND_DESC bs{};bs.RenderTarget[0].RenderTargetWriteMask=15;if(blend)blend->GetDesc(&bs);
        if(bs.AlphaToCoverageEnable||bs.RenderTarget[0].BlendEnable||bs.RenderTarget[0].RenderTargetWriteMask!=15||mask!=UINT_MAX)return false;
        Ptr<ID3D11Predicate> predicate;BOOL predicateValue=FALSE;c->GetPredication(&predicate,&predicateValue);if(predicate)return false;
        std::array<ID3D11Buffer*,4> so{};c->SOGetTargets(UINT(so.size()),so.data());bool effects=false;
        for(auto* b:so)if(b){effects=true;b->Release();}
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        const UINT uavCount=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?D3D11_1_UAV_SLOT_COUNT:8;
        std::array<ID3D11UnorderedAccessView*,D3D11_1_UAV_SLOT_COUNT> uavs{};
        c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,uavCount,uavs.data());
        for(auto* u:uavs)if(u){effects=true;u->Release();}if(effects)return false;
        Ptr<ID3D11RasterizerState> raster;c->RSGetState(&raster);if(!raster)return false;
        D3D11_RASTERIZER_DESC rd{};raster->GetDesc(&rd);
        if(rd.ScissorEnable||rd.FillMode!=D3D11_FILL_SOLID)return false;
        if(cachedOriginal_!=raster){cachedOriginal_=raster;cachedSelected_.Reset();rd.ScissorEnable=TRUE;
            if(FAILED(device->CreateRasterizerState(&rd,&cachedSelected_))){++rejected;return false;}}
        count=16;std::array<D3D11_RECT,16> originalScissors{};c->RSGetScissorRects(&count,originalScissors.data());
        struct Restore {ID3D11DeviceContext* context;ID3D11RasterizerState* raster;UINT count;const D3D11_RECT* rectangles;
            ~Restore(){context->RSSetState(raster);context->RSSetScissorRects(count,rectangles);}} restore{c,raster.Get(),count,originalScissors.data()};
        if(prepare&&!prepare(c,user))return false;
        const auto region=Region(od.Width,od.Height,eye);c->RSSetState(cachedSelected_.Get());c->RSSetScissorRects(1,&region);
        draw.Replay(c);++draws;++eyeDraws[eye];nativePixels+=uint64_t(od.Width)*od.Height;
        issuedPixels+=uint64_t(region.right-region.left)*od.Height;return true;
    }
};
}
