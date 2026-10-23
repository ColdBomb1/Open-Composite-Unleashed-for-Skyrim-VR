#pragma once
#include "AFWCompactShaderBank.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <string>
#include <map>

namespace afw_compact_trial {
// A shared cube is not an eye image. Update it once, using the selected physical
// camera and its independently produced compact depth/color. Output storage and
// temporal accumulation remain the game's. All checks precede the only dispatch.
class SelectedCubemap {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Variant {std::array<afw_compact_shader::Bytes,2> code;std::array<Ptr<ID3D11ComputeShader>,2> shaders;};
    std::map<std::string,Variant> variants_;
    uint64_t calls_=0;
    const char* failure_=nullptr;
    static Ptr<ID3D11Texture2D> Texture(ID3D11View* view){
        Ptr<ID3D11Resource> resource;Ptr<ID3D11Texture2D> image;
        if(view){view->GetResource(&resource);if(resource)resource.As(&image);}return image;
    }
public:
    void Configure(std::string hash,std::array<afw_compact_shader::Bytes,2> code){
        if(hash.size()!=64||code[0].empty()||code[1].empty())throw std::runtime_error("selected_cube_programs");
        variants_.clear();Add(std::move(hash),std::move(code));calls_=0;failure_=nullptr;
    }
    void Add(std::string hash,std::array<afw_compact_shader::Bytes,2> code){
        if(hash.size()!=64||code[0].empty()||code[1].empty()||variants_.contains(hash)||variants_.size()>=8)throw std::runtime_error("selected_cube_variant");
        variants_.emplace(std::move(hash),Variant{std::move(code),{}});
    }
    bool Matches(const std::string& hash)const{return variants_.contains(hash);}
    uint64_t Calls()const{return calls_;}
    const char* Failure()const{return failure_?failure_:"none";}
    // The caller separately establishes exact shader identity, current resource
    // versions and absence of active/unknown queries. A false result has issued
    // no work and has not changed any binding or shared image.
    bool Execute(ID3D11DeviceContext* c,UINT eye,UINT x,UINT y,UINT z,
                 const std::array<ID3D11Texture2D*,2>& expected,
                 const std::array<ID3D11Texture2D*,2>& compact,const std::string& hash={}){
        failure_=nullptr;auto fail=[&](const char* reason){failure_=reason;return false;};
        auto found=hash.empty()&&variants_.size()==1?variants_.begin():variants_.find(hash);
        if(!c||eye>1||found==variants_.end())return fail("selected_cube_configuration");
        auto& code_=found->second.code;auto& shaders_=found->second.shaders;
        Ptr<ID3D11Predicate> predicate;c->GetPredication(&predicate,nullptr);
        if(predicate)return fail("selected_cube_predication");
        Ptr<ID3D11ComputeShader> original;UINT classes=0;c->CSGetShader(&original,nullptr,&classes);
        if(!original||classes)return fail("selected_cube_shader_classes");
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        std::array<Ptr<ID3D11ShaderResourceView>,2> inputs,mapped;
        for(UINT i=0;i<2;++i){
            c->CSGetShaderResources(i,1,&inputs[i]);
            if(!expected[i]||!compact[i]||expected[i]==compact[i]||Texture(inputs[i].Get()).Get()!=expected[i])return fail("selected_cube_input_identity");
            D3D11_TEXTURE2D_DESC n{},d{};expected[i]->GetDesc(&n);compact[i]->GetDesc(&d);
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};inputs[i]->GetDesc(&view);
            if(n.Width!=2*d.Width||n.Height!=d.Height||!d.Width||!d.Height||
               n.ArraySize!=1||d.ArraySize!=1||n.SampleDesc.Count!=1||d.SampleDesc.Count!=1||
               d.MipLevels!=1||view.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
               view.Texture2D.MostDetailedMip||view.Texture2D.MipLevels!=1)return fail("selected_cube_input_extent");
            if(FAILED(device->CreateShaderResourceView(compact[i],&view,&mapped[i])))return fail("selected_cube_input_view");
        }
        const UINT slots=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        std::array<ID3D11UnorderedAccessView*,64> raw{};c->CSGetUnorderedAccessViews(0,slots,raw.data());
        std::array<Ptr<ID3D11UnorderedAccessView>,64> outputs;
        for(UINT i=0;i<slots;++i)outputs[i].Attach(raw[i]);
        std::array<Ptr<ID3D11Texture2D>,3> images;
        for(UINT i=0;i<slots;++i){
            if(i>=3){if(outputs[i])return fail("selected_cube_extra_output");continue;}
            images[i]=Texture(outputs[i].Get());if(!images[i])return fail("selected_cube_output_missing");
            D3D11_TEXTURE2D_DESC d{};images[i]->GetDesc(&d);
            D3D11_UNORDERED_ACCESS_VIEW_DESC view{};outputs[i]->GetDesc(&view);
            if(view.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2DARRAY||view.Texture2DArray.MipSlice||
               view.Texture2DArray.FirstArraySlice||view.Texture2DArray.ArraySize!=6||d.ArraySize!=6||
               d.SampleDesc.Count!=1||!x||!y||x>65535||y>65535||x*8!=d.Width||y*8!=d.Height||z!=6||
               (view.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT&&view.Format!=DXGI_FORMAT_R32G32B32A32_FLOAT))
                return fail("selected_cube_output_extent");
            for(UINT j=0;j<i;++j)if(images[i]==images[j])return fail("selected_cube_output_alias");
        }
        if(!shaders_[eye]&&FAILED(device->CreateComputeShader(code_[eye].data(),code_[eye].size(),nullptr,&shaders_[eye])))return fail("selected_cube_shader_create");
        struct Restore {
            ID3D11DeviceContext* c;ID3D11ComputeShader* shader;std::array<ID3D11ShaderResourceView*,2> inputs;
            ~Restore(){c->CSSetShader(shader,nullptr,0);c->CSSetShaderResources(0,2,inputs.data());}
        } restore{c,original.Get(),{inputs[0].Get(),inputs[1].Get()}};
        const std::array<ID3D11ShaderResourceView*,2> views{mapped[0].Get(),mapped[1].Get()};
        c->CSSetShaderResources(0,2,views.data());c->CSSetShader(shaders_[eye].Get(),nullptr,0);
        c->Dispatch(x,y,z);++calls_;return true;
    }
};
}
