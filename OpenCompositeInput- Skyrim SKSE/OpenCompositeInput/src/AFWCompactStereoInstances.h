#pragma once
#include "AFWCompactShaderBank.h"
#include "AFWCompactWorkDomain.h"
#include "AFWInputLayoutMetadata.h"

// Preparation and one-draw IA lease for an explicitly qualified stereo-pair
// vertex program. The caller must prove SV_InstanceID selects only the camera,
// and supply the two bank-owned compact camera objects. This does NOT classify
// arbitrary even instance counts as stereo or activate a compact epoch.
// Public CreateInputLayout descriptors preserve real object instancing without
// a private engine/provider ABI. No shader compile, vertex copying or allocation
// occurs in Begin/End. Independent/shadow work keeps its original layout/count.
namespace afw_compact_instances {
using afw_compact_shader::Ptr;
struct Draw {UINT instances=0,firstInstance=0;};
struct Plan {bool valid=false;Draw compact{};};
class Layouts {
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11InputLayout> native_;
    std::array<Ptr<ID3D11InputLayout>,2> compact_{};
    std::array<Ptr<ID3D11VertexShader>,2> cameras_{};
    Ptr<ID3D11DeviceContext> context_;
    uint64_t generation_=0;
    bool valid_=false,active_=false;
    std::string failure_;
    bool Reject(const char* reason){failure_=reason;return false;}
public:
    Layouts()=default;Layouts(const Layouts&)=delete;Layouts& operator=(const Layouts&)=delete;
    const std::string& Failure()const{return failure_;}
    // The observed IA descriptors and camera objects are immutable. A new
    // producer generation still needs explicit admission before it can use
    // these layouts; stale attachment tags remain rejected by Begin.
    bool AdvanceGeneration(uint64_t generation){
        if(!valid_||active_||generation<=generation_)return false;
        generation_=generation;return true;
    }
    bool Prepare(ID3D11Device* device,ID3D11InputLayout* native,std::span<const D3D11_INPUT_ELEMENT_DESC> elements,
                 std::span<const uint8_t> original,const afw_compact_shader::Code& left,const afw_compact_shader::Code& right,
                 const std::array<ID3D11VertexShader*,2>& cameras,uint64_t generation){
        if(valid_||active_||!device||!native||!generation||elements.empty()||elements.size()>32||
            !left.key.Valid()||left.key.stage!=afw_compact_shader::Stage::Vertex||left.key!=right.key||left.eye!=0||right.eye!=1)return Reject("preparation_identity");
        afw_compact_shader::Digest hash{};
        if(!afw_compact_shader::Hash(original,hash)||hash!=left.key.nativeCode)return Reject("native_code");
        Ptr<ID3D11Device> owner;native->GetDevice(&owner);if(owner.Get()!=device)return Reject("layout_device");
        if(!afw_input_layout::Matches(native,elements))return Reject("unobserved_or_different_creation_descriptors");
        for(auto camera:cameras){if(!camera)return Reject("missing_camera");camera->GetDevice(&owner);if(owner.Get()!=device)return Reject("camera_device");}
        Ptr<ID3D11ShaderReflection> n,a,b;
        if(!afw_compact_shader::Reflection(original,afw_compact_shader::Stage::Vertex,n)||
           !afw_compact_shader::Reflection(left.bytes,afw_compact_shader::Stage::Vertex,a)||
           !afw_compact_shader::Reflection(right.bytes,afw_compact_shader::Stage::Vertex,b)||
           !afw_compact_shader::Compatible(n.Get(),a.Get())||!afw_compact_shader::Compatible(n.Get(),b.Get()))return Reject("camera_abi");
        auto converted=std::vector<D3D11_INPUT_ELEMENT_DESC>(elements.begin(),elements.end());
        std::array<int,32> classes{},steps{};classes.fill(-1);steps.fill(-1);
        for(auto& e:converted){
            if(!e.SemanticName||!e.SemanticName[0]||e.InputSlot>=32||e.InstanceDataStepRate>INT_MAX)return false;
            if(e.InputSlotClass!=D3D11_INPUT_PER_VERTEX_DATA&&e.InputSlotClass!=D3D11_INPUT_PER_INSTANCE_DATA)return false;
            if(classes[e.InputSlot]!=-1&&(classes[e.InputSlot]!=int(e.InputSlotClass)||steps[e.InputSlot]!=int(e.InstanceDataStepRate)))return false;
            classes[e.InputSlot]=int(e.InputSlotClass);steps[e.InputSlot]=int(e.InstanceDataStepRate);
            if(e.InputSlotClass==D3D11_INPUT_PER_VERTEX_DATA){if(e.InstanceDataStepRate)return false;}
            else{if(e.InstanceDataStepRate&1u)return false;e.InstanceDataStepRate/=2;}
        }
        // Validate the input signature, using the observed creation descriptors.
        // Object interning is not a required behavior for public D3D11 layouts.
        Ptr<ID3D11InputLayout> check,first,second;
        if(FAILED(device->CreateInputLayout(elements.data(),UINT(elements.size()),original.data(),original.size(),&check)))return Reject("native_layout_create");
        if(FAILED(device->CreateInputLayout(converted.data(),UINT(converted.size()),left.bytes.data(),left.bytes.size(),&first))||
           FAILED(device->CreateInputLayout(converted.data(),UINT(converted.size()),right.bytes.data(),right.bytes.size(),&second)))return Reject("compact_layout_create");
        device_=device;native_=native;compact_[0]=first;compact_[1]=second;cameras_[0]=cameras[0];cameras_[1]=cameras[1];generation_=generation;valid_=true;return true;
    }
    Plan Begin(ID3D11DeviceContext* context,const afw_compact_work::Extent& source,unsigned eye,Draw draw,bool stereoPairWitness){
        if(!valid_||active_||!context||eye>1||!stereoPairWitness||draw.instances<2||(draw.instances&1u)||
           !source.width||!source.height||source.storage!=afw_compact_work::Storage::CompactScene||source.generation!=generation_||
           context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return {};
        Ptr<ID3D11Device> owner;context->GetDevice(&owner);if(owner!=device_)return {};
        Ptr<ID3D11InputLayout> layout;context->IAGetInputLayout(&layout);if(layout!=native_)return {};
        Ptr<ID3D11VertexShader> vertex;UINT classes=0;context->VSGetShader(&vertex,nullptr,&classes);
        if(classes||vertex!=cameras_[eye])return {};
        Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
        context->GSGetShader(&gs,nullptr,nullptr);context->HSGetShader(&hs,nullptr,nullptr);context->DSGetShader(&ds,nullptr,nullptr);
        if(gs||hs||ds)return {};
        std::array<ID3D11Buffer*,4> stream{};context->SOGetTargets(UINT(stream.size()),stream.data());bool output=false;
        for(auto buffer:stream)if(buffer){output=true;buffer->Release();}if(output)return {};
        // StartInstanceLocation is a starting DATA-record address, not an
        // absolute SV_InstanceID and not a stereo-pair number. Preserve it.
        // Only the instance count and each nonzero even step rate are halved.
        context_=context;context->IASetInputLayout(compact_[eye].Get());active_=true;
        return {true,{draw.instances/2,draw.firstInstance}};
    }
    void End(){if(active_){context_->IASetInputLayout(native_.Get());context_.Reset();active_=false;}}
    ~Layouts(){End();}
};
}
