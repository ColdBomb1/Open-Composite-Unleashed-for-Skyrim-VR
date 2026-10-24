#pragma once
#include <d3d11_1.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstdint>

namespace afw_finished_water {
template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
struct Parameters {
    std::array<float,16> inverse{},transform{};
    float source[4]{},target[4]{};
    uint32_t width=0,height=0;float nearZ=0,farZ=0;
    float fogEnd=0,fogRange=0,fogPower=0,refractionScale=.75f;
    float radius=3;uint32_t enabled=1,model=0;float padding=0;
};
static_assert(sizeof(Parameters)==208);
struct Images {ID3D11ShaderResourceView *depth=nullptr,*color=nullptr,*mask=nullptr,*opaque=nullptr,*warped=nullptr,*warpedDepth=nullptr;};
struct HistoryParameters {
    std::array<float,16> inverse{},transform{};
    uint32_t enabled=0;float confidence=1;float padding[2]{};
};
static_assert(sizeof(HistoryParameters)==144);
struct History {
    HistoryParameters parameters;
    ID3D11ShaderResourceView *color=nullptr,*depth=nullptr,*water=nullptr,*motion=nullptr,*cameraMotion=nullptr,*player=nullptr;
};
// Optional opaque-surface appearance reuse, fused into the existing current
// layer pass. Only the preceding native target eye supplies history. The real
// source motion/mask prove that a currently visible surface is still static.
struct AppearanceParameters {
    std::array<float,16> cameraMotion{};
    uint32_t enabled=0,padding[3]{};
    // Mode 2: current real-eye backward motion -> previous real camera ->
    // preceding native target-eye camera. No velocity extrapolation.
    std::array<float,16> previousSourceToHistory{},historyToPreviousSource{};
    float sourceInfinity=1,historyInfinity=1,reserved[2]{};
};
static_assert(sizeof(AppearanceParameters)==224);
struct Appearance {
    AppearanceParameters parameters;
    ID3D11ShaderResourceView *motion=nullptr,*player=nullptr;
};
struct Resolved {
    ID3D11ShaderResourceView *historyColor=nullptr,*historyDepth=nullptr;
    ID3D11UnorderedAccessView *color=nullptr,*depth=nullptr,*confidence=nullptr;
};
class Detail {
    Ptr<ID3D11Device> device_;Ptr<ID3D11DeviceContext1> context_;Ptr<ID3DDeviceContextState> state_;
    Ptr<ID3D11ComputeShader> shader_,resolveShader_;Ptr<ID3D11Buffer> constants_,historyConstants_,appearanceConstants_;Ptr<ID3D11SamplerState> sampler_;
    Ptr<ID3D11Texture2D> output_;Ptr<ID3D11ShaderResourceView> view_;Ptr<ID3D11UnorderedAccessView> write_;
    UINT width_=0,height_=0;bool valid_=false;
    bool View(ID3D11ShaderResourceView* view,DXGI_FORMAT a,DXGI_FORMAT b=DXGI_FORMAT_UNKNOWN)const{
        if(!view)return false;Ptr<ID3D11Device> device;view->GetDevice(&device);if(device!=device_)return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};view->GetDesc(&v);Ptr<ID3D11Resource> resource;view->GetResource(&resource);
        Ptr<ID3D11Texture2D> t;if(FAILED(resource.As(&t))||t==output_)return false;D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        return (v.Format==a||v.Format==b)&&v.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2D&&
            !v.Texture2D.MostDetailedMip&&v.Texture2D.MipLevels==1&&d.Width==width_&&d.Height==height_&&
            d.MipLevels==1&&d.ArraySize==1&&d.SampleDesc.Count==1&&!d.SampleDesc.Quality;
    }
public:
    bool Prepare(ID3D11Device* d,const void* code,size_t bytes,UINT width,UINT height,bool allocateOutput=true){
        valid_=false;
        if(!d||!code||!bytes||!width||!height||uint64_t(width)*height>64ull*1024*1024)return false;
        *this=Detail{};device_=d;width_=width;height_=height;Ptr<ID3D11DeviceContext> c;d->GetImmediateContext(&c);
        Ptr<ID3D11Device1> d1;if(FAILED(d->QueryInterface(IID_PPV_ARGS(&d1)))||FAILED(c.As(&context_)))return false;
        auto level=d->GetFeatureLevel();if(FAILED(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&state_))||
            FAILED(d->CreateComputeShader(code,bytes,nullptr,&shader_)))return false;
        D3D11_BUFFER_DESC cb{};cb.ByteWidth=sizeof(Parameters);cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(d->CreateBuffer(&cb,nullptr,&constants_)))return false;
        cb.ByteWidth=sizeof(HistoryParameters);if(FAILED(d->CreateBuffer(&cb,nullptr,&historyConstants_)))return false;
        cb.ByteWidth=sizeof(AppearanceParameters);if(FAILED(d->CreateBuffer(&cb,nullptr,&appearanceConstants_)))return false;
        D3D11_SAMPLER_DESC s{};s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;s.MaxLOD=D3D11_FLOAT32_MAX;
        if(FAILED(d->CreateSamplerState(&s,&sampler_)))return false;
        if(!allocateOutput)return true;
        D3D11_TEXTURE2D_DESC t{};t.Width=width;t.Height=height;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
        t.Format=DXGI_FORMAT_R8G8B8A8_UNORM;t.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        return SUCCEEDED(d->CreateTexture2D(&t,nullptr,&output_))&&SUCCEEDED(d->CreateShaderResourceView(output_.Get(),nullptr,&view_))&&
            SUCCEEDED(d->CreateUnorderedAccessView(output_.Get(),nullptr,&write_));
    }
    bool PrepareResolve(const void* code,size_t bytes){
        return device_&&code&&bytes&&SUCCEEDED(device_->CreateComputeShader(code,bytes,nullptr,&resolveShader_));
    }
    bool Execute(const Parameters& p,const Images& images,const History* history=nullptr,const Appearance* appearance=nullptr,const Resolved* resolved=nullptr){
        valid_=false;if((!resolved&&!write_)||!shader_||p.width!=width_||p.height!=height_||p.enabled>1||p.model>3||p.padding!=0||
            !std::isfinite(p.nearZ)||!std::isfinite(p.farZ)||p.nearZ<=0||p.farZ<=p.nearZ||
            !std::isfinite(p.fogEnd)||!std::isfinite(p.fogRange)||!std::isfinite(p.fogPower)||
            p.fogEnd<=0||p.fogRange<=0||p.fogPower<=0||!std::isfinite(p.refractionScale)||p.refractionScale<0||p.refractionScale>1||
            !std::isfinite(p.radius)||p.radius<1||p.radius>4)return false;
        for(auto& m:{p.inverse,p.transform})for(float v:m)if(!std::isfinite(v))return false;
        for(auto* f:{p.source,p.target}){for(UINT i=0;i<4;++i)if(!std::isfinite(f[i]))return false;if(f[1]<=f[0]||f[2]<=f[3])return false;}
        if(!View(images.depth,DXGI_FORMAT_R24_UNORM_X8_TYPELESS,DXGI_FORMAT_R32_FLOAT)||
            !View(images.color,DXGI_FORMAT_R8G8B8A8_UNORM)||!View(images.mask,DXGI_FORMAT_R8G8B8A8_UNORM)||
            !View(images.opaque,DXGI_FORMAT_R24_UNORM_X8_TYPELESS,DXGI_FORMAT_R32_FLOAT)||
            !View(images.warped,DXGI_FORMAT_R8G8B8A8_UNORM)||!View(images.warpedDepth,DXGI_FORMAT_R32_FLOAT))return false;
        HistoryParameters hp;
        if(history){hp=history->parameters;
            if(p.model!=3||hp.enabled!=1||!std::isfinite(hp.confidence)||hp.confidence<0||hp.confidence>1||hp.padding[0]||hp.padding[1]||
                !View(history->color,DXGI_FORMAT_R8G8B8A8_UNORM)||!View(history->depth,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R24_UNORM_X8_TYPELESS)||
                !View(history->water,DXGI_FORMAT_R8G8B8A8_UNORM)||!View(history->motion,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R32G32_FLOAT)||
                !View(history->cameraMotion,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R32G32_FLOAT)||!View(history->player,DXGI_FORMAT_R8_UINT))return false;
            for(const auto& m:{hp.inverse,hp.transform})for(float v:m)if(!std::isfinite(v))return false;}
        AppearanceParameters ap;
        if(appearance){ap=appearance->parameters;
            if(!history||p.model!=3||ap.enabled<1||ap.enabled>2||ap.padding[0]||ap.padding[1]||ap.padding[2]||
                !View(appearance->motion,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R32G32_FLOAT)||
                !View(appearance->player,DXGI_FORMAT_R8_UINT))return false;
            for(float v:ap.cameraMotion)if(!std::isfinite(v))return false;
            if(ap.enabled==2){
                for(const auto& m:{ap.previousSourceToHistory,ap.historyToPreviousSource})for(float v:m)if(!std::isfinite(v))return false;
                if(!std::isfinite(ap.sourceInfinity)||!std::isfinite(ap.historyInfinity)||ap.sourceInfinity<1||ap.historyInfinity<1||ap.reserved[0]||ap.reserved[1])return false;
            }}
        if(resolved){
            if(!resolveShader_||!View(resolved->historyColor,DXGI_FORMAT_R8G8B8A8_UNORM)||
                !View(resolved->historyDepth,DXGI_FORMAT_R32_FLOAT))return false;
            ID3D11UnorderedAccessView* targets[]{resolved->color,resolved->depth,resolved->confidence};
            const DXGI_FORMAT formats[]{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R8_UNORM};
            std::array<Ptr<ID3D11Resource>,3> resources;
            for(UINT i=0;i<3;++i){
                if(!targets[i])return false;D3D11_UNORDERED_ACCESS_VIEW_DESC v{};targets[i]->GetDesc(&v);
                Ptr<ID3D11Device> owner;targets[i]->GetDevice(&owner);targets[i]->GetResource(&resources[i]);
                Ptr<ID3D11Texture2D> t;if(owner!=device_||FAILED(resources[i].As(&t)))return false;
                D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);
                if(v.Format!=formats[i]||v.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||v.Texture2D.MipSlice||
                    desc.Width!=width_||desc.Height!=height_||desc.MipLevels!=1||desc.ArraySize!=1||desc.SampleDesc.Count!=1)return false;
                for(UINT j=0;j<i;++j)if(resources[i]==resources[j])return false;
                for(auto* input:{images.depth,images.color,images.mask,images.opaque,images.warped,images.warpedDepth,
                    resolved->historyColor,resolved->historyDepth,history?history->color:nullptr,history?history->depth:nullptr,
                    history?history->water:nullptr,history?history->motion:nullptr,history?history->cameraMotion:nullptr,
                    history?history->player:nullptr,appearance?appearance->motion:nullptr,appearance?appearance->player:nullptr}){
                    if(input){Ptr<ID3D11Resource> r;input->GetResource(&r);if(r==resources[i])return false;}
                }
            }
        }
        Ptr<ID3DDeviceContextState> original;context_->SwapDeviceContextState(state_.Get(),&original);
        context_->UpdateSubresource(constants_.Get(),0,nullptr,&p,0,0);auto cb=constants_.Get();context_->CSSetConstantBuffers(0,1,&cb);
        context_->UpdateSubresource(historyConstants_.Get(),0,nullptr,&hp,0,0);cb=historyConstants_.Get();context_->CSSetConstantBuffers(1,1,&cb);
        context_->UpdateSubresource(appearanceConstants_.Get(),0,nullptr,&ap,0,0);cb=appearanceConstants_.Get();context_->CSSetConstantBuffers(2,1,&cb);
        ID3D11ShaderResourceView* views[]{images.depth,images.color,images.mask,images.opaque,images.warped,images.warpedDepth};
        context_->CSSetShaderResources(0,6,views);auto sampler=sampler_.Get();context_->CSSetSamplers(0,1,&sampler);
        ID3D11ShaderResourceView* old[6]{};if(history){old[0]=history->color;old[1]=history->depth;old[2]=history->water;old[3]=history->motion;old[4]=history->cameraMotion;old[5]=history->player;}
        context_->CSSetShaderResources(6,6,old);
        ID3D11ShaderResourceView* current[2]{appearance?appearance->motion:nullptr,appearance?appearance->player:nullptr};
        context_->CSSetShaderResources(12,2,current);
        if(resolved){
            ID3D11ShaderResourceView* oldResolved[]{resolved->historyColor,resolved->historyDepth};context_->CSSetShaderResources(14,2,oldResolved);
            ID3D11UnorderedAccessView* targets[]{resolved->color,resolved->depth,resolved->confidence};context_->CSSetUnorderedAccessViews(0,3,targets,nullptr);
            context_->CSSetShader(resolveShader_.Get(),nullptr,0);
        }else{auto u=write_.Get();context_->CSSetUnorderedAccessViews(0,1,&u,nullptr);context_->CSSetShader(shader_.Get(),nullptr,0);}
        context_->Dispatch((width_+7)/8,(height_+7)/8,1);context_->ClearState();context_->SwapDeviceContextState(original.Get(),nullptr);
        valid_=!resolved;return true;
    }
    ID3D11ShaderResourceView* Color()const{return valid_?view_.Get():nullptr;}
    ID3D11Texture2D* Texture()const{return valid_?output_.Get():nullptr;}
};
}
