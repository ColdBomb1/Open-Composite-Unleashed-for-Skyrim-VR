#pragma once
#include "AFWFinishedWaterSource.h"
#include "AFWDirectStereoPost.h"
#include "AFWDirectStereoConstants.h"

namespace afw_direct {
// Observe the existing native water consumers; never rerender a material.
// Only current selected-eye snapshots and live optical uploads enter the
// previously qualified finished-color water correction.
class LiveWater {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Material {afw_compact_shader::Digest hash{};UINT slot=0,offset[2]{};};
    std::vector<Material> materials_;
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11Texture2D> scratch_;
    std::array<Ptr<ID3D11Texture2D>,2> owned_,native_;
    std::array<Ptr<ID3D11ShaderResourceView>,2> views_;
    Ptr<ID3D11Texture2D> previousMask_;Ptr<ID3D11ShaderResourceView> previousMaskView_;
    afw_compact_trial::FinishedWaterSource source_;
    UINT width_=0,height_=0,eye_=0;
    bool observed_=false,masked_=false,rejected_=false;
    uint64_t draws_=0,snapshots_=0,ready_=0,rejectedFrames_=0;
    std::array<uint64_t,2> materialFrames_{},blendFrames_{},readyByEye_{};
    uint64_t missingBlend_=0,invalidOptics_=0;
    const char* reason_="not_observed";
    void Reject(const char* reason){rejected_=true;reason_=reason;}
    bool Copy(ID3D11DeviceContext* c,UINT plane,UINT slot){
        Ptr<ID3D11ShaderResourceView> input;c->PSGetShaderResources(slot,1,&input);
        if(!input)return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};input->GetDesc(&v);
        const auto format=plane?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        if(v.Format!=format||v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||v.Texture2D.MostDetailedMip||v.Texture2D.MipLevels!=1)return false;
        Ptr<ID3D11Resource> resource;input->GetResource(&resource);Ptr<ID3D11Texture2D> texture;
        if(FAILED(resource.As(&texture)))return false;
        D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);Ptr<ID3D11Device> owner;texture->GetDevice(&owner);
        if(owner!=device_||d.Width!=2*width_||d.Height!=height_||d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||
            d.Format!=(plane?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_R24G8_TYPELESS))return false;
        if(native_[plane])return native_[plane]==texture;
        native_[plane]=texture;
        if(d.BindFlags&D3D11_BIND_DEPTH_STENCIL){c->CopyResource(scratch_.Get(),texture.Get());texture=scratch_;}
        const D3D11_BOX box{eye_*width_,0,0,(eye_+1)*width_,height_,1};
        c->CopySubresourceRegion(owned_[plane].Get(),0,0,0,0,texture.Get(),0,&box);++snapshots_;
        return source_.Observe(plane,native_[plane].Get(),owned_[plane].Get(),1,views_[plane].Get());
    }
public:
    void MaterialProgram(const afw_compact_shader::Bytes& bytes){
        Material m;Ptr<ID3D11ShaderReflection> reflection;
        if(!afw_compact_shader::Hash(bytes,m.hash)||!afw_compact_shader::Reflection(bytes,afw_compact_shader::Stage::Pixel,reflection))
            throw std::runtime_error("live_water_program");
        D3D11_SHADER_INPUT_BIND_DESC b{};
        if(FAILED(reflection->GetResourceBindingDescByName("PerMaterial",&b))||b.Type!=D3D_SIT_CBUFFER||b.BindPoint>=14)
            throw std::runtime_error("live_water_material_binding");
        m.slot=b.BindPoint;
        const char* names[]{"FogParam","FogNearColor"};
        for(UINT i=0;i<2;++i){D3D11_SHADER_VARIABLE_DESC v{};
            if(FAILED(reflection->GetConstantBufferByName("PerMaterial")->GetVariableByName(names[i])->GetDesc(&v))||v.Size!=16)
                throw std::runtime_error("live_water_optical_layout");
            m.offset[i]=v.StartOffset;
        }
        materials_.push_back(m);
    }
    bool Prepare(ID3D11Device* d,UINT w,UINT h,ID3D11Texture2D* scratch){
        device_=d;width_=w;height_=h;scratch_=scratch;
        if(materials_.empty()||!scratch_)return false;
        for(UINT i=0;i<2;++i){D3D11_TEXTURE2D_DESC t{};t.Width=w;t.Height=h;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
            t.Format=i?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_R24G8_TYPELESS;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.Format=i?t.Format:DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;v.Texture2D.MipLevels=1;
            if(FAILED(d->CreateTexture2D(&t,nullptr,&owned_[i]))||FAILED(d->CreateShaderResourceView(owned_[i].Get(),&v,&views_[i])))return false;
        }
        D3D11_TEXTURE2D_DESC desc{};owned_[1]->GetDesc(&desc);
        return SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&previousMask_))&&
            SUCCEEDED(d->CreateShaderResourceView(previousMask_.Get(),nullptr,&previousMaskView_));
    }
    void Begin(UINT frame,UINT eye,uint64_t generation){
        // Keep the immediately preceding real eye's coverage alive. The new
        // snapshot goes into the spare bank; no additional per-frame copy.
        std::swap(owned_[1],previousMask_);std::swap(views_[1],previousMaskView_);
        native_={};observed_=masked_=rejected_=false;eye_=eye;reason_="not_observed";
        source_.Begin(device_.Get(),width_,height_,eye,frame,generation);
    }
    void Resource(const afw_native_resource::Operation& op){
        // After the blend boundary both copies are immutable. Subsequent
        // native reuse is harmless; between material draws it is not.
        if(!observed_||masked_||rejected_)return;
        using K=afw_native_resource::Kind;
        if(op.kind==K::Unmap||(op.kind==K::Map&&(op.map==D3D11_MAP_READ||FAILED(op.result))))return;
        Ptr<ID3D11Resource> dest=op.destination;if(op.view)op.view->GetResource(&dest);
        if(op.kind==K::CommandList||dest.Get()==native_[0].Get())Reject("opaque_source_rewritten");
    }
    void MaterialDraw(ID3D11DeviceContext* c,const Constants& constants){
        Ptr<ID3D11PixelShader> ps;UINT classes=0;c->PSGetShader(&ps,nullptr,&classes);if(!ps||classes)return;
        afw_compact_shader::Digest hash{};UINT size=sizeof(hash);
        if(FAILED(ps->GetPrivateData(afw_direct_post::PixelIdentity,&size,hash.data()))||size!=sizeof(hash))return;
        const auto found=std::find_if(materials_.begin(),materials_.end(),[&](const Material& m){return m.hash==hash;});
        if(found==materials_.end())return;
        ++draws_;if(!observed_)++materialFrames_[eye_];observed_=true;
        if(masked_){Reject("material_after_blend");return;}
        if(rejected_)return;
        const auto& m=*found;Ptr<ID3D11Buffer> cb;Ptr<ID3D11DeviceContext1> c1;UINT first=0,count=4096;
        if(SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&c1))))c1->PSGetConstantBuffers1(m.slot,1,&cb,&first,&count);
        else c->PSGetConstantBuffers(m.slot,1,&cb);
        const auto* bytes=cb?constants.Bytes(cb.Get()):nullptr;
        std::array<std::array<float,4>,2> values{};bool valid=bytes!=nullptr;
        for(UINT i=0;i<2&&valid;++i){const uint64_t start=uint64_t(first)*16+m.offset[i];
            valid=m.offset[i]+16<=uint64_t(count)*16&&start+16<=bytes->size();
            if(valid)memcpy(values[i].data(),bytes->data()+start,16);
        }
        source_.ObserveOptics(valid?std::array<float,3>{values[0][2],values[0][3],values[1][3]}:std::array<float,3>{});
        if(!Copy(c,0,7))Reject("opaque_input_contract");
    }
    void Blend(ID3D11DeviceContext* c){
        if(!observed_||rejected_)return;
        if(masked_||!Copy(c,1,4)){Reject("mask_input_contract");return;}
        masked_=true;++blendFrames_[eye_];
    }
    const afw_compact_trial::FinishedWaterSource* Seal(){
        if(rejected_){++rejectedFrames_;return nullptr;}
        if(!observed_)return nullptr;
        if(!masked_){++missingBlend_;reason_="missing_blend_boundary";return nullptr;}
        if(!source_.Seal([&](ID3D11Texture2D* t){for(UINT i=0;i<2;++i)if(t==native_[i].Get())return std::pair{owned_[i].Get(),uint64_t(1)};
            return std::pair{static_cast<ID3D11Texture2D*>(nullptr),uint64_t(0)};})){
            ++rejectedFrames_;reason_="snapshot_seal_failed";return nullptr;}
        if(!source_.OpticsReady()){
            ++invalidOptics_;++ready_;++readyByEye_[eye_];reason_="coverage_ready_without_uniform_optics";
            // Coverage/depth are valid independently of material uniformity.
            // Temporal water can use these; optical fallback remains disabled.
            return &source_;
        }
        ++ready_;++readyByEye_[eye_];reason_="current_selected_eye_copies";return &source_;
    }
    nlohmann::json Report()const{return {{"materialDraws",draws_},{"snapshots",snapshots_},{"readyFrames",ready_},
        {"rejectedFrames",rejectedFrames_},{"materialFramesByEye",materialFrames_},{"blendFramesByEye",blendFrames_},
        {"readyFramesByEye",readyByEye_},{"missingBlendFrames",missingBlend_},{"invalidOpticsFrames",invalidOptics_},
        {"coverageBanks",2},{"coverageBankBytes",uint64_t(width_)*height_*8},
        {"reason",reason_},{"source",source_.Report()},{"nativeMaterialDrawsAdded",0}};}
};
}
