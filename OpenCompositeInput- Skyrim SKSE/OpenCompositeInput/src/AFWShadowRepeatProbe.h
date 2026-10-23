#pragma once
#include "AFWImageComparison.h"
#include "AFWCompactResourceMap.h"

namespace afw_native_mirror {
// Diagnostic only, qualified by exact executed DXBC and public bindings. It
// never substitutes these repeat results into native or companion rendering.
class ShadowRepeatProbe {
    using JSON=nlohmann::json;
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11Texture2D> native_,a_,b_;
    JSON inputs_;
    unsigned count_=0;
public:
    static bool Matches(const JSON& state){
        const auto cs=state.find("cs");if(cs==state.end()||!cs->is_object())return false;
        const auto h=cs->value("sha256",std::string());
        return h=="6658c36c82084d4f71fceb511c83718a5f7e561bd39d00782b32d0e555156c37"||
            h=="8d527df994bb4ad217ab44a5ed54c9a8219f7c6056853ca6e6b4773502df6d1e";
    }
    void Reset(){native_.Reset();a_.Reset();b_.Reset();inputs_=nullptr;count_=0;}
    bool Begin(ID3D11DeviceContext* c,afw_compact_resources::Map& map,const JSON& state,const JSON& command){
        if(!Matches(state)||count_>=6||native_||command.at("kind")!="Dispatch")return false;
        Ptr<ID3D11ShaderResourceView> depth;c->CSGetShaderResources(0,1,&depth);
        Ptr<ID3D11UnorderedAccessView> output;c->CSGetUnorderedAccessViews(0,1,&output);
        if(!depth||!output)return false;
        Ptr<ID3D11Resource> dr,orr;depth->GetResource(&dr);output->GetResource(&orr);
        Ptr<ID3D11Texture2D> dt,ot;if(FAILED(dr.As(&dt))||FAILED(orr.As(&ot)))return false;
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};output->GetDesc(&ud);D3D11_TEXTURE2D_DESC td{};ot->GetDesc(&td);
        if(ud.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||ud.Texture2D.MipSlice||td.Format!=DXGI_FORMAT_R8_UNORM||
            td.ArraySize!=1||td.MipLevels!=1||td.SampleDesc.Count!=1||uint64_t(td.Width)*td.Height>64ull*1024*1024)return false;
        Ptr<ID3D11Device> d;c->GetDevice(&d);Ptr<ID3D11UnorderedAccessView> av,bv;
        Ptr<ID3D11Texture2D> a,b;
        if(FAILED(d->CreateTexture2D(&td,nullptr,&a))||FAILED(d->CreateTexture2D(&td,nullptr,&b))||
            FAILED(d->CreateUnorderedAccessView(a.Get(),&ud,&av))||FAILED(d->CreateUnorderedAccessView(b.Get(),&ud,&bv)))return false;
        // Actual companion/native depth, and destination before either dispatch.
        inputs_={{"depth",ImageComparison::Compare(c,dt.Get(),map.Texture(dt.Get()))},
            {"outputBefore",ImageComparison::Compare(c,ot.Get(),map.Texture(ot.Get()))}};
        c->CopyResource(a.Get(),ot.Get());c->CopyResource(b.Get(),ot.Get());
        const auto& g=command.at("groups");
        auto u=av.Get();c->CSSetUnorderedAccessViews(0,1,&u,nullptr);c->Dispatch(g[0],g[1],g[2]);
        u=bv.Get();c->CSSetUnorderedAccessViews(0,1,&u,nullptr);c->Dispatch(g[0],g[1],g[2]);
        u=output.Get();c->CSSetUnorderedAccessViews(0,1,&u,nullptr);
        native_=ot;a_=a;b_=b;++count_;return true;
    }
    JSON Finish(ID3D11DeviceContext* c){
        if(!native_)return nullptr;
        JSON result={{"inputComparisons",inputs_},{"sameNativeInputs",true},{"originalShader",true},
            {"repeatA_vs_repeatB",ImageComparison::Compare(c,a_.Get(),b_.Get())},
            {"native_vs_repeatA",ImageComparison::Compare(c,native_.Get(),a_.Get())},
            {"resultsUsedForRendering",false}};
        native_.Reset();a_.Reset();b_.Reset();inputs_=nullptr;return result;
    }
};
}
