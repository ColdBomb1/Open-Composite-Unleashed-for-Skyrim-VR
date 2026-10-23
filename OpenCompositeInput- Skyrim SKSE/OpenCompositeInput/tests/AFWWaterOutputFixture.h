#pragma once
#include "../src/AFWCompactWaterOutput.h"

// Exercise the actual output merger, with NaNs in every unwritten texel.
// A finite cleared reference prevents matching NaNs from passing the oracle.
inline nlohmann::json WaterOutputFixture(ID3D11Device* d,ID3D11DeviceContext* c){
    using afw_compact_trial::WaterOutputContract;
    using afw_compact_trial::SceneComparison;
    Includes inc;
    auto vsCode=Compile(inc,"float4 main(uint id:SV_VertexID):SV_Position {float2 p=float2((id<<1)&2,id&2);return float4(p*float2(2,-2)+float2(-1,1),0,1);}",-1,{},"vs_5_0");
    auto psCode=Compile(inc,"float4 main(float4 p:SV_Position):SV_Target {return float4(1+((uint)p.x%11)*.125,2+((uint)p.y%7)*.25,4,.25);}",-1,{},"ps_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"water output VS");
    HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"water output PS");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.ScissorEnable=TRUE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"water output raster");
    D3D11_BLEND_DESC disabled{};auto& rgb=disabled.RenderTarget[0];
    rgb.RenderTargetWriteMask=7;rgb.SrcBlend=rgb.SrcBlendAlpha=D3D11_BLEND_ONE;
    rgb.DestBlend=rgb.DestBlendAlpha=D3D11_BLEND_ZERO;rgb.BlendOp=rgb.BlendOpAlpha=D3D11_BLEND_OP_ADD;
    auto enabled=disabled;enabled.RenderTarget[0].BlendEnable=TRUE;
    auto ignoredAlpha=enabled;ignoredAlpha.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ZERO;
    ignoredAlpha.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_ONE;ignoredAlpha.RenderTarget[0].RenderTargetWriteMask=15;
    auto subtract=enabled;subtract.RenderTarget[0].BlendOp=D3D11_BLEND_OP_SUBTRACT;
    auto independent=ignoredAlpha;independent.IndependentBlendEnable=TRUE;
    for(unsigned i=1;i<8;++i)independent.RenderTarget[i]=disabled.RenderTarget[0];
    std::vector<std::pair<std::string,D3D11_BLEND_DESC>> positive{{"rgb-disabled",disabled},{"rgb-replace",enabled},
        {"ignored-alpha",ignoredAlpha},{"source-minus-zero",subtract},{"independent-rt0",independent}};
    unsigned negatives=0;
    auto reject=[&](D3D11_BLEND_DESC b){Check(!WaterOutputContract::Overwrites(DXGI_FORMAT_R11G11B10_FLOAT,b),"destination-dependent water rejected");++negatives;};
    auto bad=enabled;bad.RenderTarget[0].DestBlend=D3D11_BLEND_ONE;reject(bad);
    bad=enabled;bad.RenderTarget[0].SrcBlend=D3D11_BLEND_SRC_ALPHA;reject(bad);
    bad=enabled;bad.RenderTarget[0].SrcBlend=D3D11_BLEND_DEST_COLOR;reject(bad);
    for(auto op:{D3D11_BLEND_OP_REV_SUBTRACT,D3D11_BLEND_OP_MIN,D3D11_BLEND_OP_MAX}){bad=enabled;bad.RenderTarget[0].BlendOp=op;reject(bad);}
    for(UINT8 mask:{UINT8(0),UINT8(3),UINT8(5),UINT8(6),UINT8(8)}){bad=disabled;bad.RenderTarget[0].RenderTargetWriteMask=mask;reject(bad);}
    bad=disabled;bad.AlphaToCoverageEnable=TRUE;reject(bad);
    Check(!WaterOutputContract::Overwrites(DXGI_FORMAT_R16G16B16A16_FLOAT,ignoredAlpha),"RGBA needs its own alpha contract");++negatives;
    nlohmann::json cases=nlohmann::json::array();
    for(UINT width:{257u,3647u}){
        const UINT height=13;
        D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_R11G11B10_FLOAT;td.BindFlags=D3D11_BIND_RENDER_TARGET;
        Ptr<ID3D11Texture2D> reference,candidate,partialReference;
        HR(d->CreateTexture2D(&td,nullptr,&reference),"water output reference");
        HR(d->CreateTexture2D(&td,nullptr,&candidate),"water output candidate");
        HR(d->CreateTexture2D(&td,nullptr,&partialReference),"water output partial reference");
        Ptr<ID3D11RenderTargetView> refRT,candidateRT;
        HR(d->CreateRenderTargetView(reference.Get(),nullptr,&refRT),"water reference RTV");
        HR(d->CreateRenderTargetView(candidate.Get(),nullptr,&candidateRT),"water candidate RTV");
        auto render=[&](ID3D11RenderTargetView* target,ID3D11BlendState* blend,bool partial){
            c->ClearState();c->RSSetState(raster.Get());D3D11_VIEWPORT viewport{0,0,float(width),float(height),0,1};c->RSSetViewports(1,&viewport);
            D3D11_RECT rect=partial?D3D11_RECT{3,2,LONG(width-3),LONG(height-2)}:D3D11_RECT{0,0,LONG(width),LONG(height)};
            c->RSSetScissorRects(1,&rect);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->OMSetRenderTargets(1,&target,nullptr);
            c->OMSetBlendState(blend,nullptr,UINT_MAX);
            auto state=WaterOutputContract::Inspect(c,target);Check(state["overwritesRGB"],"bound output contract");
            Ptr<ID3D11BlendState> after;UINT mask=0;c->OMGetBlendState(&after,nullptr,&mask);
            Check(after.Get()==blend&&mask==UINT_MAX,"inspection preserves blend state");
            c->Draw(3,0);c->ClearState();return state;
        };
        const float zero[4]{};c->ClearRenderTargetView(refRT.Get(),zero);render(refRT.Get(),nullptr,false);
        std::vector<uint32_t> poison(width*height,0xffffffff);
        c->UpdateSubresource(partialReference.Get(),0,nullptr,poison.data(),width*4,0);
        D3D11_BOX box{3,2,0,width-3,height-2,1};c->CopySubresourceRegion(partialReference.Get(),0,3,2,0,reference.Get(),0,&box);
        auto run=[&](const std::string& name,ID3D11BlendState* blend){
            for(bool partial:{false,true}){
                c->UpdateSubresource(candidate.Get(),0,nullptr,poison.data(),width*4,0);
                auto state=render(candidateRT.Get(),blend,partial);
                auto result=SceneComparison::Compare(c,partial?partialReference.Get():reference.Get(),candidate.Get());
                Check(result["available"]&&result["changedBytes"]==0,"water RGB overwrite equals finite native oracle, preserves uncovered poison");
                cases.push_back({{"width",width},{"case",name},{"partial",partial},{"state",state},{"comparison",result}});
            }
        };
        run("default",nullptr);
        for(const auto& [name,desc]:positive){Ptr<ID3D11BlendState> blend;HR(d->CreateBlendState(&desc,&blend),"water blend variant");run(name,blend.Get());}
    }
    return {{"passed",true},{"negativeCases",negatives},{"cases",cases},{"nanDestinationPoisoned",true},{"uncoveredPoisonPreserved",true}};
}
