#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// Water color is a partial R11G11B10 image. Only a complete replacement of
// its stored RGB channels may write into the initially poisoned destination.
// Alpha factors and the alpha write bit do not affect this RGB-only format.
struct WaterOutputContract {
    static bool Overwrites(DXGI_FORMAT format,const D3D11_BLEND_DESC& d){
        const auto& b=d.RenderTarget[0];
        return format==DXGI_FORMAT_R11G11B10_FLOAT&&!d.AlphaToCoverageEnable&&
            (b.RenderTargetWriteMask&7)==7&&(!b.BlendEnable||
                (b.SrcBlend==D3D11_BLEND_ONE&&b.DestBlend==D3D11_BLEND_ZERO&&
                    (b.BlendOp==D3D11_BLEND_OP_ADD||b.BlendOp==D3D11_BLEND_OP_SUBTRACT)));
    }
    static JSON Inspect(ID3D11DeviceContext* c,ID3D11RenderTargetView* target){
        Ptr<ID3D11BlendState> blend;UINT samples=0;c->OMGetBlendState(&blend,nullptr,&samples);
        D3D11_BLEND_DESC d{};
        if(blend)blend->GetDesc(&d);
        else for(auto& b:d.RenderTarget){
            b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_ZERO;
            b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        }
        D3D11_RENDER_TARGET_VIEW_DESC view{};if(target)target->GetDesc(&view);
        const auto& b=d.RenderTarget[0];
        return {{"format",unsigned(view.Format)},{"defaultBlend",!blend},{"alphaToCoverage",bool(d.AlphaToCoverageEnable)},
            {"independentBlend",bool(d.IndependentBlendEnable)},{"sampleMask",samples},{"blendEnabled",bool(b.BlendEnable)},
            {"source",unsigned(b.SrcBlend)},{"destination",unsigned(b.DestBlend)},{"operation",unsigned(b.BlendOp)},
            {"sourceAlpha",unsigned(b.SrcBlendAlpha)},{"destinationAlpha",unsigned(b.DestBlendAlpha)},
            {"operationAlpha",unsigned(b.BlendOpAlpha)},{"writeMask",unsigned(b.RenderTargetWriteMask)},
            {"overwritesRGB",Overwrites(view.Format,d)}};
    }
};
}
