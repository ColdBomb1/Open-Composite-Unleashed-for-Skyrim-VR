#pragma once
#include "AFWGpuWorkObserver.h"
#include "AFWNativeResourceObserver.h"
#include "AFWReplacementAccess.h"
#include "AFWShaderDeclarations.h"
#include <functional>

namespace afw_compact_trial {
// Observe the bindings of the GPU work actually issued by private producers.
// Outer command declarations alone cannot prove input remapping. This bounded
// audit adds no GPU operations, readbacks, resource clones, or timing queries.
// It does not grant permission to suppress a native command.
class ProducerReadAudit : public afw_gpu_replay::Observer {
    struct Shader {Ptr<ID3D11DeviceChild> object;UINT stage;JSON declaration;};
    struct Native {Ptr<ID3D11Resource> object;};
    struct Edge {Ptr<ID3D11Resource> object;uint64_t count=0;};
    std::map<ID3D11DeviceChild*,Shader> shaders_;
    std::map<ID3D11Resource*,Native> native_;
    std::map<ID3D11Resource*,Edge> reads_,writes_,diagnosticReads_;
    std::array<Ptr<ID3D11Buffer>,4> streams_;
    std::array<UINT,4> streamOffsets_{};
    uint64_t streamDraws_=0,readOnlyUnmaps_=0;
    ID3D11DeviceContext* context_=nullptr;
    std::string failure_,permanentFailure_;
    uint64_t draws_=0,dispatches_=0,operations_=0,unknownStages_=0,diagnosticCopies_=0;
    bool enabled_=false,open_=false;
    static bool Image(ID3D11Resource* r){D3D11_RESOURCE_DIMENSION type{};if(r)r->GetType(&type);return r&&type!=D3D11_RESOURCE_DIMENSION_BUFFER;}
    static bool Readback(ID3D11Resource* r){Ptr<ID3D11Texture2D> t;if(r)r->QueryInterface(IID_PPV_ARGS(&t));D3D11_TEXTURE2D_DESC d{};
        if(t)t->GetDesc(&d);return t&&d.Usage==D3D11_USAGE_STAGING&&d.CPUAccessFlags==D3D11_CPU_ACCESS_READ;}
    void Read(ID3D11Resource* r){if(Image(r)&&native_.contains(r)){auto& e=(afw_gpu_replay::diagnostic?diagnosticReads_:reads_)[r];e.object=r;++e.count;}}
    void Write(ID3D11Resource* r){if(Image(r)&&native_.contains(r)){auto& e=writes_[r];e.object=r;++e.count;}}
    bool OwnedStream(){
        std::array<ID3D11Buffer*,4> raw{};context_->SOGetTargets(4,raw.data());bool valid=true;
        for(UINT i=0;i<4;++i){Ptr<ID3D11Buffer> b;b.Attach(raw[i]);
            valid&=b==streams_[i];if(b){D3D11_BUFFER_DESC d{};b->GetDesc(&d);
                valid&=!native_.contains(b.Get())&&streamOffsets_[i]<d.ByteWidth&&!(streamOffsets_[i]&3)&&
                    bool(d.BindFlags&D3D11_BIND_STREAM_OUTPUT)&&d.Usage==D3D11_USAGE_DEFAULT;}}
        return valid;
    }
    void Command(bool compute,bool indirect){
        if(!afw_gpu_replay::producer)return;
        JSON state={{"kind",compute?"compute":"raster"}};
        std::array<Ptr<ID3D11DeviceChild>,6> objects;
        UINT classes=0;
        if(compute){Ptr<ID3D11ComputeShader> s;context_->CSGetShader(&s,nullptr,&classes);objects[2]=s;if(classes)Reject("producer_shader_classes");}
        else {Ptr<ID3D11VertexShader> v;Ptr<ID3D11PixelShader> p;Ptr<ID3D11GeometryShader> g;Ptr<ID3D11HullShader> h;Ptr<ID3D11DomainShader> d;
            context_->VSGetShader(&v,nullptr,&classes);if(classes)Reject("producer_shader_classes");classes=0;
            context_->PSGetShader(&p,nullptr,&classes);if(classes)Reject("producer_shader_classes");classes=0;
            context_->GSGetShader(&g,nullptr,&classes);if(classes)Reject("producer_shader_classes");classes=0;
            context_->HSGetShader(&h,nullptr,&classes);if(classes)Reject("producer_shader_classes");classes=0;
            context_->DSGetShader(&d,nullptr,&classes);if(classes)Reject("producer_shader_classes");objects={v,p,{},g,h,d};}
        const char* names[]{"vs","ps","cs","gs","hs","ds"};
        for(UINT i=0;i<6;++i)if(compute==(i==2)){
            if(!objects[i])state[names[i]]=nullptr;
            else if(auto s=shaders_.find(objects[i].Get());s!=shaders_.end()&&s->second.stage==i)state[names[i]]=s->second.declaration;
            else {state[names[i]]=JSON::object();++unknownStages_;}
        }
        const auto access=ReplacementAccess::Inspect(context_,state,indirect,false);
        if(!access.complete)Reject("incomplete_producer_shader_access");
        if(access.predicate||access.queryBlocked||access.indirect||access.uavCounters)Reject("producer_side_effect");
        if(access.streamOutput){if(OwnedStream())++streamDraws_;else Reject("unqualified_producer_stream_output");}
        for(const auto& [r,e]:access.resources){if(e.read)Read(r);if(e.write)Write(r);}
    }
public:
    void Enable(bool enabled){enabled_=enabled;}
    bool Enabled()const{return enabled_;}
    void Reset(){shaders_.clear();native_.clear();reads_.clear();writes_.clear();diagnosticReads_.clear();streams_={};context_=nullptr;open_=enabled_=false;failure_.clear();permanentFailure_.clear();}
    void NativeResource(ID3D11Resource* r){
        if(!enabled_||!r)return;D3D11_RESOURCE_DIMENSION type{};r->GetType(&type);
        if(native_.size()>=8192&&!native_.contains(r)){permanentFailure_="native_resource_capacity";return;}
        native_.try_emplace(r,Native{r});
    }
    void Remember(ID3D11DeviceChild* object,UINT stage,const JSON& declaration){
        if(!enabled_||!object||stage>5||!declaration.is_object()||!declaration.contains("bindings"))return;
        if(shaders_.size()>=2048&&!shaders_.contains(object)){permanentFailure_="producer_shader_capacity";return;}
        // Keep immutable declarations only, not per-command CB contents.
        shaders_.insert_or_assign(object,Shader{object,stage,{{"bindings",declaration["bindings"]}}});
    }
    void Created(ID3D11DeviceChild* object,const void* data,size_t size,UINT stage){
        if(!enabled_||!object||!data||!size||stage>5)return;
        const auto code=std::span{static_cast<const uint8_t*>(data),size};
        const auto declared=afw_shader_declarations::Prepare(code);
        if(!declared.valid){Invalidate("producer_shader_declarations");return;}
        JSON bindings=JSON::array();using K=afw_shader_declarations::Kind;
        for(const auto& b:declared.bindings)bindings.push_back({{"slot",b.slot},{"type",nullptr},{"source","executable_declaration"},{"bindingClass",
            b.kind==K::ShaderResource?"shader_resource":b.kind==K::UnorderedAccess?"unordered_access":b.kind==K::ConstantBuffer?"constant_buffer":"sampler"}});
        Remember(object,stage,{{"bindings",bindings}});
    }
    void RegisterNativeState(ID3D11DeviceContext* c,const JSON& state,const ReplacementAccess& access){
        if(!enabled_)return;
        for(const auto& [r,e]:access.resources)NativeResource(r);
        const char* names[]{"vs","ps","cs","gs","hs","ds"};
        std::array<Ptr<ID3D11DeviceChild>,6> objects;
        Ptr<ID3D11VertexShader> v;Ptr<ID3D11PixelShader> p;Ptr<ID3D11ComputeShader> s;Ptr<ID3D11GeometryShader> g;Ptr<ID3D11HullShader> h;Ptr<ID3D11DomainShader> d;
        c->VSGetShader(&v,nullptr,nullptr);c->PSGetShader(&p,nullptr,nullptr);c->CSGetShader(&s,nullptr,nullptr);
        c->GSGetShader(&g,nullptr,nullptr);c->HSGetShader(&h,nullptr,nullptr);c->DSGetShader(&d,nullptr,nullptr);objects={v,p,s,g,h,d};
        for(UINT i=0;i<6;++i)if(state.contains(names[i]))Remember(objects[i].Get(),i,state[names[i]]);
    }
    // Install only around synchronous producer calls. Refuse to displace the
    // workload recorder or another observer. The caller saves the report after
    // this scope ends, so diagnostic serialization cannot recurse into itself.
    class Scope {
        ProducerReadAudit* owner_=nullptr;
    public:
        Scope(ProducerReadAudit& owner,ID3D11DeviceContext* c,bool selected=true){
            if(!owner.enabled_||!selected)return;
            if(owner.open_||afw_gpu_replay::active){owner.permanentFailure_="producer_audit_observer_conflict";return;}
            owner.context_=c;owner.reads_.clear();owner.writes_.clear();owner.failure_.clear();
            owner.diagnosticReads_.clear();owner.streams_={};owner.streamDraws_=owner.readOnlyUnmaps_=0;
            owner.draws_=owner.dispatches_=owner.operations_=owner.unknownStages_=owner.diagnosticCopies_=0;
            owner.open_=true;owner_=&owner;afw_gpu_replay::active=&owner;
        }
        ~Scope(){if(owner_){if(afw_gpu_replay::active==owner_)afw_gpu_replay::active=nullptr;else owner_->Reject("producer_audit_observer_changed");owner_->open_=false;}}
        Scope(const Scope&)=delete;Scope& operator=(const Scope&)=delete;
    };
    bool Matches(ID3D11DeviceContext* c)const override{return open_&&c==context_;}
    void Reject(const char* why)override{if(failure_.empty())failure_=why;}
    void Invalidate(const char* why){if(permanentFailure_.empty())permanentFailure_=why;}
    void DrawCommand(const afw_gpu_replay::Draw& d)override{if(!afw_gpu_replay::producer)return;++draws_;Command(false,d.arguments!=nullptr||d.kind>3);}
    void Dispatch(UINT,UINT,UINT,ID3D11Buffer* indirect,UINT)override{if(!afw_gpu_replay::producer)return;++dispatches_;Command(true,indirect!=nullptr);}
    void StreamTargets(ID3D11DeviceContext*,UINT count,ID3D11Buffer*const* buffers,const UINT* offsets)override{
        streams_={};if(count>4||(count&&(!buffers||!offsets))){Reject("unqualified_producer_stream_offsets");return;}
        for(UINT i=0;i<count;++i){streams_[i]=buffers[i];streamOffsets_[i]=offsets[i];}
    }
    void Operation(unsigned kind,ID3D11Resource* destination,ID3D11Resource* source,ID3D11View* view,UINT,UINT,
        UINT,UINT,UINT,const D3D11_BOX*,const void*,UINT,UINT,UINT,DXGI_FORMAT,const D3D11_RECT*,UINT)override{
        if(!afw_gpu_replay::producer)return;++operations_;using K=afw_native_resource::Kind;Ptr<ID3D11Resource> target=destination;if(view)view->GetResource(&target);
        switch(K(kind)){
        case K::Copy:case K::CopyRegion:case K::CopyRegion1:case K::Resolve:{
            // A CPU comparison readback is not an input to private rendering.
            // Report it separately; all DEFAULT-resource imports still count.
            Ptr<ID3D11Texture2D> texture;if(target)target.As(&texture);D3D11_TEXTURE2D_DESC desc{};
            if(texture)texture->GetDesc(&desc);
            if(texture&&desc.Usage==D3D11_USAGE_STAGING&&desc.CPUAccessFlags==D3D11_CPU_ACCESS_READ)++diagnosticCopies_;
            else {Read(source);Write(target.Get());}break;}
        case K::Mips:Read(target.Get());Write(target.Get());break;
        case K::Update:case K::Update1:case K::ClearColor:case K::ClearDepth:case K::ClearFloat:case K::ClearUint:case K::ClearView:Write(target.Get());break;
        case K::Unmap:{ // Buffer uploads are tracked by the existing CPU shadow.
            D3D11_RESOURCE_DIMENSION type{};if(target)target->GetType(&type);
            if(Readback(target.Get()))++readOnlyUnmaps_;
            else if(type!=D3D11_RESOURCE_DIMENSION_BUFFER)Reject("unqualified_producer_image_unmap");break;}
        default:Reject("unqualified_producer_operation");break;
        }
    }
    template<class Identity>JSON Report(Identity identity)const{
        JSON reads=JSON::array(),writes=JSON::array(),diagnostic=JSON::array();
        for(const auto& [r,e]:reads_)reads.push_back({{"resource",identity(r)},{"count",e.count}});
        for(const auto& [r,e]:writes_)writes.push_back({{"resource",identity(r)},{"count",e.count}});
        for(const auto& [r,e]:diagnosticReads_)diagnostic.push_back({{"resource",identity(r)},{"count",e.count}});
        return {{"complete",failure_.empty()&&permanentFailure_.empty()},{"failure",permanentFailure_.empty()?failure_:permanentFailure_},{"draws",draws_},{"dispatches",dispatches_},{"operations",operations_},
            {"unknownStages",unknownStages_},{"diagnosticReadbackCopies",diagnosticCopies_},{"diagnosticNativeReads",diagnostic},
            {"qualifiedPrivateStreamDraws",streamDraws_},{"readOnlyStagingUnmaps",readOnlyUnmaps_},
            {"nativeReads",reads},{"nativeWrites",writes},{"authorizedForReplacement",false}};
    }
};
}
