#pragma once
#include "AFWDirectStereoPost.h"
#include "AFWDirectStereoConstants.h"

namespace afw_direct {
// Opt-in diagnostics: retain native target0 and depth testing, append seven
// owned MRTs to the SAME draw. No extra geometry/material render is issued.
class WaterMaterialEvidence {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    using JSON=nlohmann::json;
    struct Program {afw_compact_shader::Digest native{};afw_compact_shader::Bytes bytes;Ptr<ID3D11PixelShader> shader;};
    std::vector<Program> programs_;
    std::array<Ptr<ID3D11Texture2D>,7> textures_;
    std::array<Ptr<ID3D11RenderTargetView>,7> targets_;
    Ptr<ID3D11Buffer> control_;
    UINT width_=0,height_=0;
    bool cleared_=false;
    JSON draws_=JSON::array();
    Program* Find(ID3D11PixelShader* shader){
        if(!shader)return nullptr;afw_compact_shader::Digest h{};UINT bytes=sizeof(h);
        if(FAILED(shader->GetPrivateData(afw_direct_post::PixelIdentity,&bytes,h.data()))||bytes!=sizeof(h))return nullptr;
        for(auto& p:programs_)if(p.native==h)return &p;return nullptr;
    }
public:
    static constexpr const char* Names[]{"material-normal-fresnel","material-reflection-fraction","material-refraction-fraction",
        "material-diffuse-shadow","material-above-fog","material-under-fog","material-primitive-draw-depth-skylight"};
    void Add(const afw_compact_shader::Digest& native,afw_compact_shader::Bytes bytes){
        Ptr<ID3D11ShaderReflection> r;D3D11_SHADER_DESC desc{};D3D11_SHADER_INPUT_BIND_DESC cb{};
        if(!afw_compact_shader::Reflection(bytes,afw_compact_shader::Stage::Pixel,r)||FAILED(r->GetDesc(&desc))||desc.OutputParameters!=8||
            FAILED(r->GetResourceBindingDescByName("AFWMaterialEvidence",&cb))||cb.Type!=D3D_SIT_CBUFFER||cb.BindPoint!=10)
            throw std::runtime_error("water_material_evidence_shader_contract");
        for(UINT i=0;i<8;++i){D3D11_SIGNATURE_PARAMETER_DESC s{};r->GetOutputParameterDesc(i,&s);
            if(s.SystemValueType!=D3D_NAME_TARGET||s.SemanticIndex!=i||s.Mask!=15||s.ComponentType!=D3D_REGISTER_COMPONENT_FLOAT32)
                throw std::runtime_error("water_material_evidence_outputs");}
        programs_.push_back({native,std::move(bytes),{}});
    }
    bool Enabled()const{return !programs_.empty();}
    void Begin(){draws_=JSON::array();cleared_=false;}
    bool Matches(ID3D11DeviceContext* c){Ptr<ID3D11PixelShader> ps;UINT n=0;c->PSGetShader(&ps,nullptr,&n);return !n&&Find(ps.Get());}
    const JSON& Draws()const{return draws_;}
    ID3D11Texture2D* Texture(UINT i)const{return textures_.at(i).Get();}
    struct Lease {
        Ptr<ID3D11DeviceContext1> c;Ptr<ID3D11PixelShader> ps;Ptr<ID3D11Buffer> cb;UINT first=0,count=0;
        std::array<Ptr<ID3D11RenderTargetView>,8> rt;Ptr<ID3D11DepthStencilView> ds;Ptr<ID3D11BlendState> blend;
        float factor[4]{};UINT sampleMask=0;bool bound=false;
        ~Lease(){if(!bound)return;ID3D11RenderTargetView* raw[8]{};for(UINT i=0;i<8;++i)raw[i]=rt[i].Get();
            c->OMSetRenderTargets(8,raw,ds.Get());c->OMSetBlendState(blend.Get(),factor,sampleMask);
            c->PSSetShader(ps.Get(),nullptr,0);c->PSSetConstantBuffers1(10,1,cb.GetAddressOf(),&first,&count);}
    };
    std::unique_ptr<Lease> Bind(ID3D11DeviceContext* c,const Constants& constants){
        auto saved=std::make_unique<Lease>();UINT classes=0;c->PSGetShader(&saved->ps,nullptr,&classes);
        auto* program=classes?nullptr:Find(saved->ps.Get());if(!program)return {};
        if(FAILED(c->QueryInterface(IID_PPV_ARGS(&saved->c))))throw std::runtime_error("water_material_evidence_context");
        ID3D11RenderTargetView* rt[8]{};c->OMGetRenderTargets(8,rt,&saved->ds);
        for(UINT i=0;i<8;++i)saved->rt[i].Attach(rt[i]);
        if(!rt[0])throw std::runtime_error("water_material_evidence_missing_target");
        for(UINT i=1;i<8;++i)if(rt[i])throw std::runtime_error("water_material_evidence_occupied_target");
        ID3D11UnorderedAccessView* uav[7]{};c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,1,7,uav);
        bool occupied=false;for(auto* u:uav)if(u){occupied=true;u->Release();}
        if(occupied)throw std::runtime_error("water_material_evidence_occupied_uav");
        Ptr<ID3D11Resource> resource;rt[0]->GetResource(&resource);Ptr<ID3D11Texture2D> texture;
        if(FAILED(resource.As(&texture)))throw std::runtime_error("water_material_evidence_target_type");
        D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
        D3D11_RENDER_TARGET_VIEW_DESC view{};rt[0]->GetDesc(&view);
        if(desc.SampleDesc.Count!=1||desc.ArraySize!=1||desc.MipLevels!=1||!desc.Width||(desc.Width&1)||
            view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||view.Texture2D.MipSlice)
            throw std::runtime_error("water_material_evidence_dimensions");
        Ptr<ID3D11Device> d;c->GetDevice(&d);
        if(width_!=desc.Width||height_!=desc.Height){
            textures_={};targets_={};width_=desc.Width;height_=desc.Height;
            desc.BindFlags=D3D11_BIND_RENDER_TARGET;desc.CPUAccessFlags=desc.MiscFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
            for(UINT i=0;i<7;++i){desc.Format=i==6?DXGI_FORMAT_R32G32B32A32_FLOAT:DXGI_FORMAT_R16G16B16A16_FLOAT;
                if(FAILED(d->CreateTexture2D(&desc,nullptr,&textures_[i]))||FAILED(d->CreateRenderTargetView(textures_[i].Get(),nullptr,&targets_[i])))
                    throw std::runtime_error("water_material_evidence_allocation");}
        }
        if(!program->shader&&FAILED(d->CreatePixelShader(program->bytes.data(),program->bytes.size(),nullptr,&program->shader)))
            throw std::runtime_error("water_material_evidence_pixel_shader");
        if(!control_){D3D11_BUFFER_DESC b{};b.ByteWidth=16;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            if(FAILED(d->CreateBuffer(&b,nullptr,&control_)))throw std::runtime_error("water_material_evidence_control");}
        c->OMGetBlendState(&saved->blend,saved->factor,&saved->sampleMask);D3D11_BLEND_DESC bd{};
        if(saved->blend)saved->blend->GetDesc(&bd);
        else {bd.RenderTarget[0].RenderTargetWriteMask=15;bd.RenderTarget[0].SrcBlend=bd.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ONE;
            bd.RenderTarget[0].DestBlend=bd.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_ZERO;bd.RenderTarget[0].BlendOp=bd.RenderTarget[0].BlendOpAlpha=D3D11_BLEND_OP_ADD;}
        bd.IndependentBlendEnable=TRUE;
        for(UINT i=1;i<8;++i){auto& b=bd.RenderTarget[i];b={};b.RenderTargetWriteMask=15;b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;
            b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_ZERO;b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;}
        Ptr<ID3D11BlendState> blend;if(FAILED(d->CreateBlendState(&bd,&blend)))throw std::runtime_error("water_material_evidence_blend");
        if(!cleared_){const float zero[4]{};for(auto& r:targets_)c->ClearRenderTargetView(r.Get(),zero);cleared_=true;}
        const float control[]{float(draws_.size()+1),0,0,0};
        JSON entry={{"draw",draws_.size()+1},{"nativeSHA256",afw_compact_shader::Hex(program->native)},{"pixelConstants",JSON::array()}};
        for(UINT slot:{0u,1u,2u}){Ptr<ID3D11Buffer> b;UINT first=0,count=0;saved->c->PSGetConstantBuffers1(slot,1,&b,&first,&count);
            const auto* bytes=b?constants.Bytes(b.Get()):nullptr;JSON value={{"slot",slot},{"firstConstant",first},{"constantCount",count},{"observed",bytes!=nullptr}};
            if(bytes)value["bytes"]=*bytes;entry["pixelConstants"].push_back(std::move(value));}
        draws_.push_back(std::move(entry));
        saved->c->PSGetConstantBuffers1(10,1,&saved->cb,&saved->first,&saved->count);
        c->UpdateSubresource(control_.Get(),0,nullptr,control,0,0);
        saved->bound=true; // RAII restores every state touched below.
        c->PSSetConstantBuffers(10,1,control_.GetAddressOf());c->PSSetShader(program->shader.Get(),nullptr,0);
        for(UINT i=1;i<8;++i)rt[i]=targets_[i-1].Get();c->OMSetRenderTargets(8,rt,saved->ds.Get());
        c->OMSetBlendState(blend.Get(),saved->factor,saved->sampleMask);return saved;
    }
};
}
