#pragma once
#include "AFWCompactSceneInputs.h"
#include "AFWCompactLightingInputContracts.h"

namespace afw_compact_trial {
// A declaration is not necessarily a live dependency. These reviewed exact
// executables leave a screen image in a material slot while the material
// feature is inactive. Never infer inactivity from the resource dimensions.
// This bounded trial contract must be reviewed again for changed bytecode.
class InactiveMaterialInput {
    struct Field { UINT slot=0,offset=0; } a_,b_;
    enum class Kind { None, FlowWater, Lighting, CharacterLight } kind_=Kind::None;
    static bool FieldLayout(ID3D11ShaderReflection* r,const char* buffer,const char* name,
        const char* member,D3D_SHADER_VARIABLE_TYPE type,Field& out){
        D3D11_SHADER_INPUT_BIND_DESC bd{};D3D11_SHADER_VARIABLE_DESC vd{};D3D11_SHADER_TYPE_DESC td{};
        if(FAILED(r->GetResourceBindingDescByName(buffer,&bd))||bd.Type!=D3D_SIT_CBUFFER||bd.BindCount!=1||bd.BindPoint>=14)return false;
        auto v=r->GetConstantBufferByName(buffer)->GetVariableByName(name);
        if(FAILED(v->GetDesc(&vd))||!(vd.uFlags&D3D_SVF_USED))return false;
        auto t=v->GetType();UINT offset=vd.StartOffset;
        if(member){
            if(FAILED(t->GetDesc(&td))||td.Class!=D3D_SVC_STRUCT||td.Elements)return false;
            t=t->GetMemberTypeByName(member);
            if(FAILED(t->GetDesc(&td))||td.Offset+4>vd.Size)return false;
            offset+=td.Offset;
        }else if(vd.Size!=4)return false;
        if(FAILED(t->GetDesc(&td))||td.Class!=D3D_SVC_SCALAR||td.Type!=type||td.Elements||td.Rows!=1||td.Columns!=1)return false;
        out={bd.BindPoint,offset};return true;
    }
    static bool Read(ID3D11DeviceContext* c,const UploadReader& reader,const Field& field,uint32_t& value){
        Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
        Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;
        if(c1)c1->PSGetConstantBuffers1(field.slot,1,&cb,&first,&count);else c->PSGetConstantBuffers(field.slot,1,&cb);
        const auto bytes=cb?reader(cb.Get()):nullptr;const uint64_t begin=uint64_t(first)*16+field.offset;
        if(!bytes||uint64_t(field.offset)+4>uint64_t(count)*16||begin+4>bytes->size())return false;
        memcpy(&value,bytes->data()+begin,4);return true;
    }
public:
    // Native-address material draws keep the ORIGINAL pixel executable. These
    // exact recipes have no PROJECTED_UV, so t11 is used only by CharacterLight;
    // the two t6 recipes have no TRUE_PBR and use only the Glowmap branch.
    bool PrepareNative(const Bytes& code,UINT slot){
        kind_=Kind::None;Digest hash{};if(!afw_compact_shader::Hash(code,hash))return false;
        const auto id=afw_compact_shader::Hex(hash);
        const bool glow=slot==6&&(id==Lighting||id==LightingSkinned);
        const bool character=slot==11&&(id==LightingSkinned||
            id=="224441eabc2fc0566fb297266926268cee6ea50b6e52431e294b3d01db6c85d7"||
            id=="0a9f91a2ba5456614f4815a9934705a16ecf922fb9ddac2482d178de7ade046a"||
            id=="ce1a9a6032ca7350629a6d692d24d9b826147b84b8897c60dc7d8c2117a16f4e"||
            id=="7d6c80fcb2fddf487584af0379fb0af585b23fdd8df5a7e1b85dc917e8483fd9");
        Ptr<ID3D11ShaderReflection> r;
        if((!glow&&!character)||!afw_compact_shader::Reflection(code,afw_compact_shader::Stage::Pixel,r)||
            !FieldLayout(r.Get(),"Permutation::PerShader","Permutation::PixelShaderDescriptor",nullptr,D3D_SVT_UINT,a_))return false;
        kind_=character?Kind::CharacterLight:Kind::Lighting;return true;
    }
    static constexpr const char* Water="040d2824e9509026f0b897614ebdb39da8d4aa32886409c619da7a24c9a54681";
    static constexpr const char* Lighting="dfac560f6fbfa02d4e07f9af58809f68a61f96204b43c86d6521fca7322e891d";
    static constexpr const char* LightingSkinned="a5ad563ddfc94441d16a3f097c8133fd6e52fe7236e6d1643e09652155236a2a";
    static constexpr const char* LightingHair="9baf6d177b3598da8ac05d77c117411b4064054292ae731ceb813377ea6256ce";
    static constexpr const char* LightingFace="b15c0c53aae9c51eaf4b3d991ffa1696122a5df31f697cee70d95ab867cefd67";
    bool Prepare(const Program& p){
        kind_=Kind::None;Digest hash{};if(!afw_compact_shader::Hash(p.original,hash))return false;
        const auto id=afw_compact_shader::Hex(hash);const bool water=id==Water;
        static constexpr InactiveInputContract waterContract{Water,
            {"a61c278169a79d569de95c6f5c009d950b890c5d73ea13f87d1215ec18f23931","f3d4eb0742e2f026fe5ff1d39e8fbf4f515506c25ad7abc40e8729af63b37e50"}};
        const InactiveInputContract* contract=water?&waterContract:nullptr;
        for(const auto& candidate:LightingInputContracts)if(id==candidate.native)contract=&candidate;
        if(!contract)return false;
        for(unsigned e=0;e<2;++e)if(!afw_compact_shader::Hash(p.cameras[e].bytes,hash)||afw_compact_shader::Hex(hash)!=contract->cameras[e])return false;
        Ptr<ID3D11ShaderReflection> r;if(!afw_compact_shader::Reflection(p.original,afw_compact_shader::Stage::Pixel,r))return false;
        if(water){
            if(!FieldLayout(r.Get(),"SharedData::FeatureData","SharedData::wetternessSettings","Raining",D3D_SVT_FLOAT,a_)||
                !FieldLayout(r.Get(),"SharedData::FeatureData","SharedData::wetternessSettings","EnableRaindropFx",D3D_SVT_UINT,b_))return false;
            kind_=Kind::FlowWater;
        }else{
            if(!FieldLayout(r.Get(),"Permutation::PerShader","Permutation::PixelShaderDescriptor",nullptr,D3D_SVT_UINT,a_))return false;
            kind_=Kind::Lighting;
        }return true;
    }
    bool Evaluate(ID3D11DeviceContext* c,const UploadReader& reader,JSON& proof)const{
        proof={{"available",false},{"inactive",false},{"gpuReadback",false}};
        uint32_t a=0,b=0;if(kind_==Kind::None||!Read(c,reader,a_,a))return false;
        if(kind_==Kind::FlowWater){
            if(!Read(c,reader,b_,b))return false;float rain=0;memcpy(&rain,&a,4);
            // In FLOWMAP without BLEND_NORMALS the t6 result reaches only
            // the rain-ripple branch. Zero normal amplitude is NOT a proof:
            // it would still allow nonfinite inputs to affect arithmetic.
            proof["rule"]="flow_water_rain_branch";proof["rainBits"]=a;proof["enableRaindropFx"]=b;
            if(!std::isfinite(rain))return false;
            proof["raining"]=rain;proof["inactive"]=rain<=0.f||b==0;
        }else if(kind_==Kind::CharacterLight){
            proof["rule"]="lighting_character_light_branch";proof["pixelDescriptor"]=a;proof["inactive"]=(a&(1u<<22))==0;
        }else{
            proof["rule"]="lighting_emissive_branch";proof["pixelDescriptor"]=a;
            proof["technique"]=(a>>24)&63;proof["inactive"]=((a>>24)&63)!=2;
        }
        proof["available"]=true;return proof["inactive"].get<bool>();
    }
};

// Excluded slots must be unbound, not left pointing at native stereo images.
// A local lease restores them on every exit, independently of map ownership.
class InactiveMaterialLease {
    Ptr<ID3D11DeviceContext> context_;Ptr<ID3D11ShaderResourceView> before_;
    UINT slot_=6;
public:
    ~InactiveMaterialLease(){End();}
    // Pruning is an optimization, not a prerequisite for executing a material.
    // Active or unreadable branches must keep their input and remain visible
    // to the dependency audit. They do not authorize native-work suppression.
    bool TryBegin(ID3D11DeviceContext* c,UINT slot,const InactiveMaterialInput& rule,
                  const UploadReader& reader,JSON& proof){
        End();if(!rule.Evaluate(c,reader,proof))return false;
        Begin(c,slot);return true;
    }
    void Begin(ID3D11DeviceContext* c,UINT slot=6){End();slot_=slot;context_=c;c->PSGetShaderResources(slot_,1,&before_);
        ID3D11ShaderResourceView* empty=nullptr;c->PSSetShaderResources(slot_,1,&empty);}
    void End(){if(context_){context_->PSSetShaderResources(slot_,1,before_.GetAddressOf());context_.Reset();before_.Reset();}}
};
}
