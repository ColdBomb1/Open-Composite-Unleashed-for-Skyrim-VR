#pragma once
#include "AFWCompactDepthStream.h"

namespace afw_compact_trial {
// Native-address storage for a single camera's shadow-mask production. Only
// observed clears and independent draws may populate it; native pixels are
// never seeds. The original shader and fixed-function blend state are retained.
class NativeShadowMask {
    Ptr<ID3D11Texture2D> source_;
    std::array<Ptr<ID3D11Texture2D>,2> images_;
    std::array<Ptr<ID3D11RenderTargetView>,2> targets_;
    std::map<ID3D11ShaderResourceView*,std::array<Ptr<ID3D11ShaderResourceView>,2>> inputs_;
    std::vector<Ptr<ID3D11ShaderResourceView>> identities_;
    UINT clears_=0,draws_=0,reads_=0,clearCalls_=0;
    uint64_t allocationBytes_=0;
    bool sharedAtlas_=false;
    afw_compact_work::Eyes eyes_;
    std::string failure_;
    bool ready_=false;
    bool Fail(const char* reason){if(failure_.empty())failure_=reason;return false;}
public:
    void Reset(){source_.Reset();images_={};targets_={};inputs_.clear();identities_.clear();clears_=draws_=reads_=clearCalls_=0;allocationBytes_=0;sharedAtlas_=false;failure_.clear();ready_=false;}
    bool Begin(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,bool sharedAtlas=false){
        Reset();eyes_=rules.eyes;if(!eyes_.Valid()||(eyes_.Size()!=2&&!sharedAtlas))return Fail("shadow_mask_eye_domain");sharedAtlas_=sharedAtlas;for(const auto& slot:slots)if(slot.kind==afw_native_targets::Kind::Color&&slot.id==18)source_=slot.texture;
        if(!source_)return Fail("shadow_mask_source");
        D3D11_TEXTURE2D_DESC td{};source_->GetDesc(&td);
        if(td.Width!=rules.width||td.Height!=rules.height||td.ArraySize!=1||td.MipLevels!=1||
           td.SampleDesc.Count!=1||td.SampleDesc.Quality||td.Format!=DXGI_FORMAT_R8G8B8A8_UNORM)return Fail("shadow_mask_extent");
        td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;td.Usage=D3D11_USAGE_DEFAULT;td.MiscFlags=td.CPUAccessFlags=0;
        Ptr<ID3D11Device> d;c->GetDevice(&d);
        for(UINT eye=0;eye<(sharedAtlas_?1u:2u);++eye)if(FAILED(d->CreateTexture2D(&td,nullptr,&images_[eye]))||
            FAILED(d->CreateRenderTargetView(images_[eye].Get(),nullptr,&targets_[eye])))return Fail("shadow_mask_allocation");
        if(sharedAtlas_){images_[1]=images_[0];targets_[1]=targets_[0];}
        allocationBytes_=uint64_t(td.Width)*td.Height*4*(sharedAtlas_?1:2);
        return true;
    }
    bool Operation(ID3D11DeviceContext* c,const afw_native_resource::Operation& op){
        if(!source_||Failed())return !Failed();
        Ptr<ID3D11Resource> destination=op.destination;if(op.view)op.view->GetResource(&destination);
        if(destination.Get()!=source_.Get())return true;
        using K=afw_native_resource::Kind;
        if(op.kind==K::Unmap||(op.kind==K::Map&&op.map==D3D11_MAP_READ))return true;
        if(op.kind!=K::ClearColor||!op.data)return Fail("shadow_mask_external_write");
        for(UINT eye=0;eye<(sharedAtlas_?1u:2u);++eye){c->ClearRenderTargetView(targets_[eye].Get(),static_cast<const float*>(op.data));++clearCalls_;}
        ++clears_;ready_=true;return true;
    }
    bool IsOutput(ID3D11DeviceContext* c)const{
        if(!source_)return false;std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),nullptr);
        bool match=false;for(auto target:raw){if(target){match|=Texture(target).Get()==source_.Get();target->Release();}}return match;
    }
    bool PrepareOutput(ID3D11DeviceContext* c){
        if(Failed()||!ready_)return Fail("shadow_mask_before_clear");
        std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),nullptr);
        bool valid=raw[0]&&Texture(raw[0]).Get()==source_.Get();
        for(UINT i=0;i<8;++i)if(raw[i]){if(i)valid=false;raw[i]->Release();}
        return valid||Fail("shadow_mask_output_contract");
    }
    bool PrepareInput(ID3D11DeviceContext* c,ID3D11ShaderResourceView* original){
        if(Failed()||!ready_||!original||Texture(original).Get()!=source_.Get())return Fail("shadow_mask_input_provenance");
        if(!inputs_.contains(original)){
            if(inputs_.size()>=8)return Fail("shadow_mask_view_budget");
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{};original->GetDesc(&vd);
            if(vd.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
                vd.Texture2D.MostDetailedMip||vd.Texture2D.MipLevels!=1)return Fail("shadow_mask_input_descriptor");
            Ptr<ID3D11Device> d;c->GetDevice(&d);std::array<Ptr<ID3D11ShaderResourceView>,2> views;
            for(UINT eye=0;eye<(sharedAtlas_?1u:2u);++eye)if(FAILED(d->CreateShaderResourceView(images_[eye].Get(),&vd,&views[eye])))return Fail("shadow_mask_input_allocation");
            if(sharedAtlas_)views[1]=views[0];
            inputs_.emplace(original,std::move(views));identities_.emplace_back(original);
        }++reads_;return true;
    }
    ID3D11ShaderResourceView* Resolve(ID3D11ShaderResourceView* original,UINT eye)const{
        auto it=inputs_.find(original);return !Failed()&&ready_&&eyes_.Contains(eye)&&it!=inputs_.end()?it->second[eye].Get():nullptr;
    }
    ID3D11RenderTargetView* Output(UINT eye)const{return !Failed()&&ready_&&eyes_.Contains(eye)?targets_[eye].Get():nullptr;}
    ID3D11Texture2D* Source()const{return source_.Get();}
    ID3D11Texture2D* Image(UINT eye)const{return ready_&&!Failed()&&eyes_.Contains(eye)?images_[eye].Get():nullptr;}
    bool SharedAtlas()const{return sharedAtlas_;}
    uint64_t Revision()const{return ready_&&!Failed()?(uint64_t(clears_)<<32)|draws_:0;}
    void Commit(){++draws_;}
    bool Failed()const{return !failure_.empty();}
    JSON Report()const{return {{"failure",failure_},{"ready",ready_&&!Failed()},{"clears",clears_},{"draws",draws_},
        {"activeEyeMask",eyes_.Mask()},{"sharedAtlas",sharedAtlas_},{"physicalImages",images_[0]?(sharedAtlas_?1:2):0},{"allocationBytes",allocationBytes_},{"clearCalls",clearCalls_},
        {"reads",reads_},{"views",inputs_.size()},{"nativeColorSeeds",0},{"originalPixelShader",true},{"performanceMeasured",false}};}
    JSON Compare(ID3D11DeviceContext* c)const{
        JSON result=JSON::array();if(!ready_||Failed())return result;Ptr<ID3D11Device> d;c->GetDevice(&d);
        D3D11_TEXTURE2D_DESC td{};source_->GetDesc(&td);td.Width/=2;td.BindFlags=td.MiscFlags=td.CPUAccessFlags=0;td.Usage=D3D11_USAGE_DEFAULT;
        for(auto eye:eyes_){Ptr<ID3D11Texture2D> a,b;
            if(FAILED(d->CreateTexture2D(&td,nullptr,&a))||FAILED(d->CreateTexture2D(&td,nullptr,&b))||
                !Crop(c,source_.Get(),a.Get(),eye)||!Crop(c,images_[eye].Get(),b.Get(),eye))result.push_back({{"eye",eye},{"available",false}});
            else result.push_back({{"eye",eye},{"comparison",SceneComparison::Compare(c,a.Get(),b.Get())}});
        }return result;
    }
};
}
