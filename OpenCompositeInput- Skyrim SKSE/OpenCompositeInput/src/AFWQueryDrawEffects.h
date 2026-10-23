#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>

namespace afw_native_mirror {
// A visibility/statistics query can count a draw without writing an image.
// Such a draw must execute only once, in the original command stream. Prove
// absence of every D3D11 graphics write channel from the actual bound state;
// shader names, target sizes and an active query alone are not sufficient.
struct QueryDrawEffects {
    bool color=false,depth=false,stencil=false,uav=false,streamOutput=false;
    bool Writes()const{return color||depth||stencil||uav||streamOutput;}
    static QueryDrawEffects Inspect(ID3D11DeviceContext* c){
        using Microsoft::WRL::ComPtr;
        QueryDrawEffects result;
        if(!c){result.color=true;return result;}
        std::array<ID3D11RenderTargetView*,8> targets{};
        ComPtr<ID3D11DepthStencilView> depth;c->OMGetRenderTargets(8,targets.data(),&depth);
        ComPtr<ID3D11BlendState> blend;c->OMGetBlendState(&blend,nullptr,nullptr);
        D3D11_BLEND_DESC bd{};
        if(blend)blend->GetDesc(&bd);else for(auto& t:bd.RenderTarget)t.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        ComPtr<ID3D11PixelShader> ps;c->PSGetShader(&ps,nullptr,nullptr);
        for(unsigned i=0;i<targets.size();++i)if(targets[i]){
            result.color|=bool(ps)&&bd.RenderTarget[bd.IndependentBlendEnable?i:0].RenderTargetWriteMask!=0;
            targets[i]->Release();
        }
        if(depth){
            D3D11_DEPTH_STENCIL_VIEW_DESC view{};depth->GetDesc(&view);
            ComPtr<ID3D11DepthStencilState> state;c->OMGetDepthStencilState(&state,nullptr);
            D3D11_DEPTH_STENCIL_DESC ds{};
            if(state)state->GetDesc(&ds);else {ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;}
            result.depth=ds.DepthEnable&&ds.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ZERO&&!(view.Flags&D3D11_DSV_READ_ONLY_DEPTH);
            auto modifies=[](const D3D11_DEPTH_STENCILOP_DESC& f){return f.StencilFailOp!=D3D11_STENCIL_OP_KEEP||
                f.StencilDepthFailOp!=D3D11_STENCIL_OP_KEEP||f.StencilPassOp!=D3D11_STENCIL_OP_KEEP;};
            result.stencil=ds.StencilEnable&&ds.StencilWriteMask&&!(view.Flags&D3D11_DSV_READ_ONLY_STENCIL)&&
                (modifies(ds.FrontFace)||modifies(ds.BackFace));
        }
        ComPtr<ID3D11Device> device;c->GetDevice(&device);
        const UINT count=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        std::array<ID3D11UnorderedAccessView*,64> unordered{};
        c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,count,unordered.data());
        for(auto u:unordered)if(u){result.uav=true;u->Release();}
        std::array<ID3D11Buffer*,4> streams{};c->SOGetTargets(4,streams.data());
        for(auto s:streams)if(s){result.streamOutput=true;s->Release();}
        return result;
    }
};
}
