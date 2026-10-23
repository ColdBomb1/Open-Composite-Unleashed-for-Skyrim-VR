#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// Retarget previous-frame eye data; the previous real eye stays one frame old.
// A separately qualified fixed-eye water PS aliases its camera slots to the
// actual current/previous eyes without changing the underlying camera values.
class PreviousEyeConstants {
    struct Buffer {Ptr<ID3D11Buffer> object;Bytes bytes;};
    std::map<Digest,Buffer> buffers_;
    uint64_t bytes_=0,fields_=0,bindings_=0,waterAliases_=0,waterBindings_=0;
    std::string failure_;
    static std::string FieldName(std::string name){
        auto separator=name.rfind("::");if(separator!=std::string::npos)name=name.substr(separator+2);
        return name;
    }
    static bool PriorField(std::string name){
        name=FieldName(std::move(name));
        return name=="PreviousWorld"||name=="PreviousBonesPivot"||
            name=="CameraPreviousViewProjUnjittered"||name=="CameraPreviousPosAdjust";
    }
public:
    void Reset(){buffers_.clear();bytes_=fields_=bindings_=waterAliases_=waterBindings_=0;failure_.clear();}
    const Bytes* Read(ID3D11Buffer* buffer)const{
        for(const auto& [key,item]:buffers_)if(item.object.Get()==buffer)return &item.bytes;
        return nullptr;
    }
    JSON Report()const{return {{"fields",fields_},{"bindings",bindings_},{"buffers",buffers_.size()},
        {"bytes",bytes_},{"failure",failure_},{"gpuReadback",false},
        {"waterCameraAliases",waterAliases_},{"waterCameraBindings",waterBindings_}};}
    class Scope {
        struct Binding {UINT stage,slot,first,count;Ptr<ID3D11Buffer> original;};
        PreviousEyeConstants* owner_=nullptr;
        Ptr<ID3D11DeviceContext> context_;Ptr<ID3D11DeviceContext1> context1_;
        std::vector<Binding> bindings_;
        std::unique_ptr<afw_native_mirror::Guard> guard_;
        void Bind(const Binding& b,ID3D11Buffer* value){
            if(context1_){
                if(b.stage==0)context1_->VSSetConstantBuffers1(b.slot,1,&value,&b.first,&b.count);
                else if(b.stage==1)context1_->PSSetConstantBuffers1(b.slot,1,&value,&b.first,&b.count);
                else context1_->CSSetConstantBuffers1(b.slot,1,&value,&b.first,&b.count);
            }else{
                if(b.stage==0)context_->VSSetConstantBuffers(b.slot,1,&value);
                else if(b.stage==1)context_->PSSetConstantBuffers(b.slot,1,&value);
                else context_->CSSetConstantBuffers(b.slot,1,&value);
            }
        }
        bool Fail(const char* reason){owner_->failure_=reason;End();return false;}
    public:
        ~Scope(){End();}
        Scope()=default;Scope(const Scope&)=delete;Scope& operator=(const Scope&)=delete;
        void End(){if(context_){for(auto i=bindings_.rbegin();i!=bindings_.rend();++i)Bind(*i,i->original.Get());}
            bindings_.clear();context1_.Reset();context_.Reset();guard_.reset();owner_=nullptr;}
        bool Begin(PreviousEyeConstants& owner,ID3D11DeviceContext* c,
            const std::array<const Bytes*,3>& programs,const UploadReader& read,unsigned targetEye,unsigned sourceEye,
            bool waterPixelEyeZero=false){
            if(context_||!c||targetEye>1||sourceEye>1||targetEye==sourceEye)return false;
            owner_=&owner;context_=c;c->QueryInterface(IID_PPV_ARGS(&context1_));
            guard_=std::make_unique<afw_native_mirror::Guard>();
            unsigned waterFields=0;
            for(UINT stage=0;stage<3;++stage){
                if(!programs[stage])continue;
                Ptr<ID3D11ShaderReflection> reflection;
                if(!afw_compact_shader::Reflection(*programs[stage],afw_compact_shader::Stage(stage),reflection))return Fail("previous_eye_reflection");
                D3D11_SHADER_DESC desc{};reflection->GetDesc(&desc);
                for(UINT i=0;i<desc.BoundResources;++i){
                    D3D11_SHADER_INPUT_BIND_DESC resource{};reflection->GetResourceBindingDesc(i,&resource);
                    if(resource.Type!=D3D_SIT_CBUFFER)continue;
                    if(resource.BindPoint>=14||resource.BindCount!=1)return Fail("previous_eye_binding");
                    auto cb=reflection->GetConstantBufferByName(resource.Name);D3D11_SHADER_BUFFER_DESC cd{};
                    if(FAILED(cb->GetDesc(&cd)))return Fail("previous_eye_buffer_reflection");
                    struct Field {UINT offset,stride,bytes,destination,source;};std::vector<Field> fields;unsigned waterCount=0;
                    for(UINT j=0;j<cd.Variables;++j){
                        auto variable=cb->GetVariableByIndex(j);D3D11_SHADER_VARIABLE_DESC vd{};
                        if(FAILED(variable->GetDesc(&vd)))return Fail("previous_eye_variable");
                        if(!(vd.uFlags&D3D_SVF_USED))continue;
                        D3D11_SHADER_TYPE_DESC td{};if(FAILED(variable->GetType()->GetDesc(&td)))return Fail("previous_eye_variable_type");
                        const auto name=FieldName(vd.Name);
                        // The qualified water-mask PS calls its motion helper
                        // with the default eye zero, including on right-eye draws.
                        // Alias only its two camera arrays in this private scope.
                        const bool waterCurrent=waterPixelEyeZero&&stage==1&&name=="CameraViewProjUnjittered";
                        const bool waterPrevious=waterPixelEyeZero&&stage==1&&name=="CameraPreviousViewProjUnjittered";
                        if(!PriorField(vd.Name)&&!waterCurrent){
                            if(td.Elements==2&&std::string(vd.Name).find("Prev")!=std::string::npos)return Fail("previous_eye_unreviewed_field");
                            continue;
                        }
                        if(td.Elements!=2||td.Type!=D3D_SVT_FLOAT)
                            return Fail("previous_eye_field_type");
                        UINT stride=0,size=0;
                        if(td.Class==D3D_SVC_MATRIX_ROWS){stride=size=td.Rows*16;}
                        else if(td.Class==D3D_SVC_MATRIX_COLUMNS){stride=size=td.Columns*16;}
                        else if(td.Class==D3D_SVC_VECTOR){stride=16;size=td.Columns*4;}
                        else return Fail("previous_eye_field_layout");
                        if(!size||vd.Size<stride+size||vd.StartOffset+stride+size>cd.Size)return Fail("previous_eye_field_bounds");
                        if(waterCurrent||waterPrevious){
                            if(td.Class!=D3D_SVC_MATRIX_ROWS||td.Rows!=4||td.Columns!=4)return Fail("water_camera_field_layout");
                            fields.push_back({vd.StartOffset,stride,size,0,waterCurrent?targetEye:sourceEye});
                            waterFields|=waterCurrent?1:2;++waterCount;
                        }else fields.push_back({vd.StartOffset,stride,size,targetEye,sourceEye});
                    }
                    if(fields.empty())continue;
                    Binding binding{stage,resource.BindPoint,0,4096,{}};
                    if(context1_){
                        if(stage==0)context1_->VSGetConstantBuffers1(binding.slot,1,&binding.original,&binding.first,&binding.count);
                        else if(stage==1)context1_->PSGetConstantBuffers1(binding.slot,1,&binding.original,&binding.first,&binding.count);
                        else context1_->CSGetConstantBuffers1(binding.slot,1,&binding.original,&binding.first,&binding.count);
                    }else{
                        if(stage==0)c->VSGetConstantBuffers(binding.slot,1,&binding.original);
                        else if(stage==1)c->PSGetConstantBuffers(binding.slot,1,&binding.original);
                        else c->CSGetConstantBuffers(binding.slot,1,&binding.original);
                    }
                    const auto* bytes=binding.original?read(binding.original.Get()):nullptr;D3D11_BUFFER_DESC bd{};
                    if(binding.original)binding.original->GetDesc(&bd);
                    if(!bytes||bytes->size()!=bd.ByteWidth||uint64_t(binding.first)*16+cd.Size>bytes->size()||cd.Size>uint64_t(binding.count)*16)
                        return Fail("previous_eye_upload_missing");
                    Bytes patched=*bytes;
                    for(const auto& f:fields){const size_t begin=size_t(binding.first)*16+f.offset;
                        memcpy(patched.data()+begin+f.destination*f.stride,bytes->data()+begin+f.source*f.stride,f.bytes);}
                    Digest digest{};if(!afw_compact_shader::Hash(patched,digest))return Fail("previous_eye_hash");
                    auto found=owner.buffers_.find(digest);
                    if(found==owner.buffers_.end()){
                        if(owner.bytes_+patched.size()>32ull*1024*1024)return Fail("previous_eye_buffer_budget");
                        Ptr<ID3D11Device> device;c->GetDevice(&device);Buffer buffer;buffer.bytes=std::move(patched);
                        D3D11_BUFFER_DESC output{};output.ByteWidth=bd.ByteWidth;output.BindFlags=D3D11_BIND_CONSTANT_BUFFER;output.Usage=D3D11_USAGE_IMMUTABLE;
                        D3D11_SUBRESOURCE_DATA data{buffer.bytes.data()};
                        if(FAILED(device->CreateBuffer(&output,&data,&buffer.object)))return Fail("previous_eye_buffer_creation");
                        owner.bytes_+=buffer.bytes.size();found=owner.buffers_.emplace(digest,std::move(buffer)).first;
                    }
                    bindings_.push_back(binding);Bind(binding,found->second.object.Get());owner.fields_+=fields.size();++owner.bindings_;
                    if(waterCount){owner.waterAliases_+=waterCount;++owner.waterBindings_;}
                }
            }
            if(waterPixelEyeZero&&waterFields!=3)return Fail("water_camera_fields_missing");
            return true;
        }
    };
};
}
