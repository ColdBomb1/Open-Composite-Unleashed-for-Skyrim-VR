#pragma once
#include "AFWCompactConstantDomain.h"
#include "AFWCompactWorkDomain.h"
#include <d3d11_1.h>

// The shared dimensions describe the registered scene root, not the current
// post target or mip. Reflect the exact source-backed ABI during preparation;
// lease a separate upload during work and leave the provider's shared CB intact.
namespace afw_compact_shared {
using afw_compact_shader::Ptr;
using afw_compact_shader::Stage;
enum class UploadSpace { NativeStereo,CompactScene };
struct Upload {
    ID3D11Buffer* buffer=nullptr;
    UINT firstConstant=0,constantCount=0;
    std::span<const uint8_t> bytes{};
    // Supplied by the registered producer's upload witness. A provider that
    // derives BufferDim from the compact root already needs no GPU CB rewrite.
    UploadSpace space=UploadSpace::NativeStereo;
};
class Dimensions {
    Stage stage_{};
    afw_compact_shader::Digest code_{};
    afw_compact_constants::Recipe recipe_;
    Ptr<ID3D11Buffer> owned_,previous_;
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11DeviceContext1> context1_;
    std::vector<uint8_t> rewritten_;
    UINT slot_=0,first_=0,count_=0;
    bool prepared_=false,active_=false,rebound_=false;
    void Get(ID3D11DeviceContext* c,ID3D11DeviceContext1* c1,ID3D11Buffer** b,UINT* first,UINT* count)const{
        *first=0;*count=4096;
        if(stage_==Stage::Vertex){if(c1)c1->VSGetConstantBuffers1(slot_,1,b,first,count);else c->VSGetConstantBuffers(slot_,1,b);}
        else if(stage_==Stage::Pixel){if(c1)c1->PSGetConstantBuffers1(slot_,1,b,first,count);else c->PSGetConstantBuffers(slot_,1,b);}
        else {if(c1)c1->CSGetConstantBuffers1(slot_,1,b,first,count);else c->CSGetConstantBuffers(slot_,1,b);}
    }
    void Set(ID3D11Buffer* buffer)const{
        const bool ranged=context1_&&(first_||count_!=4096);
        if(stage_==Stage::Vertex){if(ranged)context1_->VSSetConstantBuffers1(slot_,1,&buffer,&first_,&count_);else context_->VSSetConstantBuffers(slot_,1,&buffer);}
        else if(stage_==Stage::Pixel){if(ranged)context1_->PSSetConstantBuffers1(slot_,1,&buffer,&first_,&count_);else context_->PSSetConstantBuffers(slot_,1,&buffer);}
        else {if(ranged)context1_->CSSetConstantBuffers1(slot_,1,&buffer,&first_,&count_);else context_->CSSetConstantBuffers(slot_,1,&buffer);}
    }
public:
    Dimensions()=default;Dimensions(const Dimensions&)=delete;Dimensions& operator=(const Dimensions&)=delete;
    bool Prepare(ID3D11Device* device,Stage stage,std::span<const uint8_t> original,UINT uploadBytes){
        if(prepared_||active_||!device)return false;
        Ptr<ID3D11ShaderReflection> r;
        if(!afw_compact_shader::Reflection(original,stage,r)||!afw_compact_shader::Hash(original,code_))return false;
        D3D11_SHADER_INPUT_BIND_DESC binding{};
        // A compiler-eliminated field needs no binding. This is a reflection
        // result, never permission to substitute missing CPU contents.
        if(FAILED(r->GetResourceBindingDescByName("SharedData::SharedData",&binding))){stage_=stage;prepared_=true;return true;}
        auto cb=r->GetConstantBufferByName(binding.Name);
        auto field=cb->GetVariableByName("SharedData::BufferDim");
        D3D11_SHADER_VARIABLE_DESC vd{};
        if(FAILED(field->GetDesc(&vd)))return false;
        if(!(vd.uFlags&D3D_SVF_USED)){stage_=stage;prepared_=true;return true;}
        D3D11_SHADER_BUFFER_DESC bd{};D3D11_SHADER_TYPE_DESC td{};
        if(binding.Type!=D3D_SIT_CBUFFER||binding.BindCount!=1||binding.BindPoint>=D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT||
           FAILED(cb->GetDesc(&bd))||FAILED(field->GetType()->GetDesc(&td))||bd.Type!=D3D_CT_CBUFFER||
           vd.Size!=16||td.Class!=D3D_SVC_VECTOR||td.Type!=D3D_SVT_FLOAT||td.Rows!=1||td.Columns!=4||td.Elements||td.Members||
           uploadBytes<bd.Size||uploadBytes>65536||uploadBytes%16)return false;
        using namespace afw_compact_constants;
        const std::array<Field,4> fields{{{vd.StartOffset,Encoding::Float32,Quantity::InputWidth},
            {vd.StartOffset+4,Encoding::Float32,Quantity::InputHeight},
            {vd.StartOffset+8,Encoding::Float32,Quantity::InputInverseWidth},
            {vd.StartOffset+12,Encoding::Float32,Quantity::InputInverseHeight}}};
        auto recipe=Recipe::Prepare(code_,bd.Size,fields);if(!recipe.Valid())return false;
        D3D11_BUFFER_DESC desc{};desc.ByteWidth=uploadBytes;desc.Usage=D3D11_USAGE_DYNAMIC;
        desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        Ptr<ID3D11Buffer> owned;if(FAILED(device->CreateBuffer(&desc,nullptr,&owned)))return false;
        stage_=stage;slot_=binding.BindPoint;recipe_=recipe;owned_=owned;rewritten_.resize(uploadBytes);prepared_=true;return true;
    }
    bool Required()const{return prepared_&&recipe_.Valid();}
    UINT Slot()const{return slot_;}
    bool Begin(ID3D11DeviceContext* context,const afw_compact_work::Frame& frame,
               ID3D11ShaderResourceView* sceneRoot,afw_compact_constants::Image nativeRoot,const Upload& upload,bool nativeNumericDimensions=false){
        if(!prepared_||active_||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!frame.Valid())return false;
        afw_compact_work::Extent root{};
        if(!afw_compact_work::Query(sceneRoot,frame.generation,root)||root.storage!=afw_compact_work::Storage::CompactScene||root.mip||
           nativeRoot.originX||nativeRoot.originY||nativeRoot.width!=root.width*2||nativeRoot.height!=root.height)return false;
        if(!Required()){context_=context;active_=true;return true;}
        Ptr<ID3D11Device> d,owner;context->GetDevice(&d);owned_->GetDevice(&owner);
        if(d!=owner||!upload.buffer||upload.bytes.size()!=rewritten_.size())return false;
        D3D11_BUFFER_DESC bd{};upload.buffer->GetDesc(&bd);
        if(bd.ByteWidth!=upload.bytes.size()||!(bd.BindFlags&D3D11_BIND_CONSTANT_BUFFER))return false;
        Ptr<ID3D11DeviceContext1> c1;context->QueryInterface(IID_PPV_ARGS(&c1));
        Ptr<ID3D11Buffer> previous;UINT first=0,count=0;Get(context,c1.Get(),&previous,&first,&count);
        if(previous.Get()!=upload.buffer||first!=upload.firstConstant||count!=upload.constantCount)return false;
        const afw_compact_constants::Image compact{root.width,root.height};
        if(upload.space!=UploadSpace::NativeStereo&&upload.space!=UploadSpace::CompactScene)return false;
        const auto observed=upload.space==UploadSpace::CompactScene?compact:nativeRoot;
        const auto numeric=nativeNumericDimensions?nativeRoot:compact;
        if(!recipe_.RewriteUpload(code_,{observed,observed},{numeric,numeric},first,count,upload.bytes,rewritten_))return false;
        if((upload.space==UploadSpace::CompactScene)!=nativeNumericDimensions){
            // Validate the fresh bytes and exact current range but retain an
            // already-correct binding, in either numeric coordinate domain.
            context_=context;active_=true;return true;
        }
        D3D11_MAPPED_SUBRESOURCE m{};if(FAILED(context->Map(owned_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m)))return false;
        memcpy(m.pData,rewritten_.data(),rewritten_.size());context->Unmap(owned_.Get(),0);
        context_=context;context1_=c1;previous_=previous;first_=first;count_=count;active_=rebound_=true;Set(owned_.Get());return true;
    }
    void End(){if(active_){if(rebound_)Set(previous_.Get());active_=rebound_=false;context_.Reset();context1_.Reset();previous_.Reset();}}
    ~Dimensions(){End();}
};

// A single stage's camera and dimension bindings are one transaction. Shared
// shadow/cube work retains its original shader; callers never run an unknown
// packed program on a compact image after a failed transaction.
class ShaderLease {
    Stage stage_{};
    Ptr<ID3D11DeviceChild> native_;
    std::array<Ptr<ID3D11DeviceChild>,2> cameras_;
    Dimensions dimensions_;
    Ptr<ID3D11DeviceContext> context_;
    bool prepared_=false;
    Ptr<ID3D11DeviceChild> Bound(ID3D11DeviceContext* c,UINT& classes)const{
        if(stage_==Stage::Vertex){Ptr<ID3D11VertexShader> s;c->VSGetShader(&s,nullptr,&classes);return s;}
        if(stage_==Stage::Pixel){Ptr<ID3D11PixelShader> s;c->PSGetShader(&s,nullptr,&classes);return s;}
        Ptr<ID3D11ComputeShader> s;c->CSGetShader(&s,nullptr,&classes);return s;
    }
    void Set(ID3D11DeviceContext* c,ID3D11DeviceChild* object)const{
        if(stage_==Stage::Vertex){Ptr<ID3D11VertexShader> s;object->QueryInterface(IID_PPV_ARGS(&s));c->VSSetShader(s.Get(),nullptr,0);}
        else if(stage_==Stage::Pixel){Ptr<ID3D11PixelShader> s;object->QueryInterface(IID_PPV_ARGS(&s));c->PSSetShader(s.Get(),nullptr,0);}
        else {Ptr<ID3D11ComputeShader> s;object->QueryInterface(IID_PPV_ARGS(&s));c->CSSetShader(s.Get(),nullptr,0);}
    }
public:
    ShaderLease()=default;ShaderLease(const ShaderLease&)=delete;ShaderLease& operator=(const ShaderLease&)=delete;
    bool Prepare(afw_compact_shader::Bank& bank,ID3D11Device* device,ID3D11DeviceChild* native,Stage stage,
                 std::span<const uint8_t> original,const afw_compact_shader::Code& left,const afw_compact_shader::Code& right,UINT uploadBytes){
        if(prepared_||context_||!afw_compact_shader::ObjectStage(native,stage)||
           !dimensions_.Prepare(device,stage,original,uploadBytes)||!bank.Install(native,original,left,right))return false;
        for(unsigned eye=0;eye<2;++eye){cameras_[eye]=bank.Prepared(native,eye);if(!cameras_[eye])return false;}
        native_=native;stage_=stage;prepared_=true;return true;
    }
    bool DimensionsRequired()const{return dimensions_.Required();}
    UINT ConstantSlot()const{return dimensions_.Slot();}
    bool Begin(ID3D11DeviceContext* c,afw_compact_shader::Bank& bank,const afw_compact_work::Frame& frame,
               ID3D11ShaderResourceView* root,afw_compact_constants::Image nativeRoot,const Upload& upload,bool nativeNumericDimensions=false){
        if(!prepared_||context_||!c||!frame.Valid()||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        Ptr<ID3D11Device> d,owner;c->GetDevice(&d);native_->GetDevice(&owner);if(d!=owner)return false;
        UINT classes=0;auto bound=Bound(c,classes);if(classes||bound!=native_)return false;
        const auto selected=bank.Select(native_.Get(),stage_,afw_compact_shader::TargetDomain::CompactScene);
        if(selected!=cameras_[frame.physicalEye].Get()||!dimensions_.Begin(c,frame,root,nativeRoot,upload,nativeNumericDimensions))return false;
        Set(c,selected);context_=c;return true;
    }
    void End(){if(context_){Set(context_.Get(),native_.Get());dimensions_.End();context_.Reset();}}
    ~ShaderLease(){End();}
};
}
