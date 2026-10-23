#pragma once
#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include "AFWCompactBindingScope.h"
#include "AFWCompactTransfers.h"
#include "AFWReplayQueryGuard.h"
#include "AFWQueryDrawEffects.h"
#include "AFWImageComparison.h"
#include "AFWShadowRepeatProbe.h"
#include "AFWGpuWorkObserver.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>

// Bounded native-size control experiment for the companion routing layer.
// It is deliberately separate from compact readiness and from performance
// measurements: the original command is still issued once by its caller.
namespace afw_native_mirror {
using JSON=nlohmann::json;
using afw_compact_shader::Ptr;
inline thread_local bool issuing=false;
struct Guard {bool previous=issuing,previousGpu=afw_gpu_replay::producer;Guard(){issuing=true;afw_gpu_replay::producer=true;}~Guard(){issuing=previous;afw_gpu_replay::producer=previousGpu;}};
class Replay {
    enum class Mode { Idle,Collect,Prepared,Replay } mode_=Mode::Idle;
    afw_compact_resources::Map map_;
    std::map<ID3D11Resource*,Ptr<ID3D11Resource>> outputs_,inputs_;
    std::ofstream stream_;
    std::filesystem::path directory_;
    uint64_t generation_=0,commands_=0,mirrored_=0,transfers_=0,shared_=0,cpu_=0;
    uint32_t frame_=0,phase_=0;
    std::map<std::string,uint64_t> failures_;
    JSON firstQueryBlock_=nullptr;
    uint64_t queryOnly_=0,checkpointBytes_=0;
    unsigned checkpointCount_=0;
    std::vector<Ptr<ID3D11Texture2D>> pendingImages_;
    JSON pendingLabel_,queryOnlyDetails_=JSON::array();
    ShadowRepeatProbe shadowProbe_;
    JSON shadowLabel_;
    Ptr<ID3D11Texture2D> final_;
    bool requested_=false;
    bool reachedExport_=false;
    uint64_t allocatedBytes_=0,lateAllocations_=0;
    static constexpr uint64_t AllocationLimit=6ull*1024*1024*1024;
    static uint64_t StorageBytes(const D3D11_TEXTURE2D_DESC& d){
        UINT bytes=0,block=1;
        switch(d.Format){
        case DXGI_FORMAT_R32G32B32A32_TYPELESS:case DXGI_FORMAT_R32G32B32A32_FLOAT:case DXGI_FORMAT_R32G32B32A32_UINT:case DXGI_FORMAT_R32G32B32A32_SINT:bytes=16;break;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R16G16B16A16_UNORM:
        case DXGI_FORMAT_R32G32_TYPELESS:case DXGI_FORMAT_R32G32_FLOAT:case DXGI_FORMAT_R32G8X24_TYPELESS:bytes=8;break;
        case DXGI_FORMAT_R8_TYPELESS:case DXGI_FORMAT_R8_UNORM:case DXGI_FORMAT_R8_UINT:case DXGI_FORMAT_A8_UNORM:bytes=1;break;
        case DXGI_FORMAT_R16_TYPELESS:case DXGI_FORMAT_R16_FLOAT:case DXGI_FORMAT_R16_UNORM:case DXGI_FORMAT_D16_UNORM:
        case DXGI_FORMAT_R8G8_TYPELESS:case DXGI_FORMAT_R8G8_UNORM:bytes=2;break;
        case DXGI_FORMAT_BC1_TYPELESS:case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC1_UNORM_SRGB:
        case DXGI_FORMAT_BC4_TYPELESS:case DXGI_FORMAT_BC4_UNORM:case DXGI_FORMAT_BC4_SNORM:bytes=8;block=4;break;
        case DXGI_FORMAT_BC6H_TYPELESS:case DXGI_FORMAT_BC6H_UF16:case DXGI_FORMAT_BC6H_SF16:
        case DXGI_FORMAT_BC7_TYPELESS:case DXGI_FORMAT_BC7_UNORM:case DXGI_FORMAT_BC7_UNORM_SRGB:bytes=16;block=4;break;
        default:
            // Overestimating an uncommon format is safe for the allocation cap.
            bytes=(d.Format>=DXGI_FORMAT_R10G10B10A2_TYPELESS&&d.Format<=DXGI_FORMAT_X24_TYPELESS_G8_UINT)?4:16;
        }
        uint64_t result=0;for(UINT m=0;m<d.MipLevels;++m)result+=uint64_t((std::max(1u,d.Width>>m)+block-1)/block)*
            ((std::max(1u,d.Height>>m)+block-1)/block)*d.ArraySize*bytes;
        return result;
    }
    void Failure(const std::string& why){++failures_[why];}
    static JSON QueryState(const QueryGuard::Status& s){
        return QueryGuard::Describe(s);
    }
    static JSON CommandLabel(const JSON& state,const JSON& command){
        JSON label={{"kind",command.at("kind")}};
        for(auto stage:{"vs","ps","cs"}){
            const auto found=state.find(stage);
            if(found!=state.end()&&found->is_object())label[stage]=found->value("sha256",std::string());
        }
        for(auto field:{"count","instances","groups","firstInstance","start","base"})
            if(command.contains(field))label[field]=command[field];
        return label;
    }
    static JSON Effects(const QueryDrawEffects& e){
        return {{"color",e.color},{"depth",e.depth},{"stencil",e.stencil},{"uav",e.uav},{"streamOutput",e.streamOutput}};
    }
    void FlushCheckpoints(ID3D11DeviceContext* c){
        // The original command has now executed. Synthetic copies/maps recurse
        // through the observers with issuing=true and never become game work.
        auto shadow=shadowProbe_.Finish(c);
        if(!shadow.is_null())stream_<<JSON({{"event","shadow_repeat"},{"frame",frame_},{"phase",phase_},
            {"commandIndex",commands_},{"command",shadowLabel_},{"comparison",shadow}}).dump()<<'\n';
        for(const auto& t:pendingImages_){
            auto comparison=ImageComparison::Compare(c,t.Get(),map_.Texture(t.Get()));
            stream_<<JSON({{"event","checkpoint"},{"frame",frame_},{"phase",phase_},
                {"commandIndex",commands_},{"command",pendingLabel_},{"image",comparison}}).dump()<<'\n';
        }
        pendingImages_.clear();pendingLabel_=nullptr;
    }
    void QueueCheckpoints(const JSON& state,const JSON& command,const std::vector<Ptr<ID3D11Resource>>& output){
        if(!final_||checkpointCount_>=24)return;
        const bool compute=state.at("kind")=="compute";
        const auto vs=state.value("vs",JSON());
        const std::string code=vs.is_object()?vs.value("sha256",std::string()):std::string();
        // Diagnostic boundaries: full-size compute outputs and the two public
        // fullscreen shader families observed in the native chain. This list
        // selects comparisons only; it never authorizes compact execution.
        const bool knownScreen=code=="390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30"||
            code=="6a98eaf84e45d6caff2dea483e2d4f588b3dcdc4ed71afe674f90d6130437a47";
        const auto ia=state.value("inputAssembler",JSON());
        const bool vertexID=ia.is_object()&&!ia.value("layoutBound",true)&&command.value("count",0u)==3;
        if(!compute&&!knownScreen&&!vertexID)return;
        D3D11_TEXTURE2D_DESC finalDesc{};final_->GetDesc(&finalDesc);
        for(const auto& r:output){Ptr<ID3D11Texture2D> t;if(FAILED(r.As(&t))||!map_.Texture(t.Get()))continue;
            D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);const UINT b=ImageComparison::Bytes(d.Format);
            if(!b||d.Width!=finalDesc.Width||d.Height!=finalDesc.Height||d.ArraySize!=1||d.SampleDesc.Count!=1)continue;
            const uint64_t bytes=uint64_t(d.Width)*d.Height*b*2;
            if(bytes>512ull*1024*1024||checkpointBytes_+bytes>4ull*1024*1024*1024||checkpointCount_>=24)continue;
            // A resource can occupy more than one output view.
            if(std::find(pendingImages_.begin(),pendingImages_.end(),t)!=pendingImages_.end())continue;
            pendingImages_.push_back(t);checkpointBytes_+=bytes;++checkpointCount_;
        }
        if(!pendingImages_.empty())pendingLabel_=CommandLabel(state,command);
    }
    static void GetSRV(ID3D11DeviceContext* c,unsigned stage,UINT slot,ID3D11ShaderResourceView** view){
        switch(stage){case 0:c->VSGetShaderResources(slot,1,view);break;case 1:c->PSGetShaderResources(slot,1,view);break;
        case 2:c->CSGetShaderResources(slot,1,view);break;case 3:c->GSGetShaderResources(slot,1,view);break;
        case 4:c->HSGetShaderResources(slot,1,view);break;case 5:c->DSGetShaderResources(slot,1,view);break;}
    }
    static Ptr<ID3D11Resource> Resource(ID3D11View* view){Ptr<ID3D11Resource> r;if(view)view->GetResource(&r);return r;}
    void RememberOutput(ID3D11Resource* resource){
        if(!resource)return;Ptr<ID3D11Texture2D> t;Ptr<ID3D11Buffer> b;
        if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&t)))){
            D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
            if(d.Usage!=D3D11_USAGE_DEFAULT||d.CPUAccessFlags||d.SampleDesc.Count!=1||
               (d.MiscFlags&(D3D11_RESOURCE_MISC_SHARED|D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX|D3D11_RESOURCE_MISC_SHARED_NTHANDLE)))return;
        }else if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&b)))){
            D3D11_BUFFER_DESC d{};b->GetDesc(&d);
            if(!(d.BindFlags&D3D11_BIND_UNORDERED_ACCESS)&&d.Usage!=D3D11_USAGE_STAGING)return;
        }else return; // 1D/3D producers remain shared in this control experiment.
        outputs_.try_emplace(resource,resource);
    }
    std::vector<Ptr<ID3D11Resource>> Outputs(ID3D11DeviceContext* c,bool compute){
        std::vector<Ptr<ID3D11Resource>> result;
        auto append=[&](ID3D11View* view){if(view)result.push_back(Resource(view));};
        Ptr<ID3D11Device> device;c->GetDevice(&device);UINT n=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        std::array<ID3D11UnorderedAccessView*,64> uav{};
        if(compute)c->CSGetUnorderedAccessViews(0,n,uav.data());
        else{
            std::array<ID3D11RenderTargetView*,8> rt{};Ptr<ID3D11DepthStencilView> depth;c->OMGetRenderTargets(8,rt.data(),&depth);
            append(depth.Get());for(auto r:rt)if(r){append(r);r->Release();}
            c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,n,uav.data());
        }
        for(auto u:uav)if(u){append(u);u->Release();}return result;
    }
    afw_compact_resources::Inputs ReadInputs(ID3D11DeviceContext* c,const JSON& state){
        afw_compact_resources::Inputs mask;const char* stages[]{"vs","ps","cs","gs","hs","ds"};
        for(unsigned s=0;s<6;++s){auto found=state.find(stages[s]);if(found==state.end()||!found->is_object())continue;
            if(!found->contains("bindings")){Failure("missing_shader_declarations");continue;}
            for(const auto& binding:(*found)["bindings"]){
                const auto type=binding.value("type",JSON());const auto kind=binding.value("bindingClass",std::string());
                if(!(type==1||type==2||type==5||type==7||kind=="shader_resource"))continue;
                const UINT slot=binding.at("slot");if(slot>=128){Failure("read_slot");continue;}
                mask.stage[s].set(slot);Ptr<ID3D11ShaderResourceView> view;GetSRV(c,s,slot,&view);
                auto r=Resource(view.Get());if(!r)continue;
                if(mode_==Mode::Collect)inputs_.try_emplace(r.Get(),r);
                else if(!map_.Contains(r.Get()))map_.ReadOnly(r.Get());
            }
        }return mask;
    }
    bool Prepare(ID3D11DeviceContext* c){
        if(!QueryGuard::Known(c)){Failure("query_guard_not_ready");return false;}
        std::vector<afw_compact_resources::Allocation> textures;
        std::vector<afw_compact_resources::BufferAllocation> buffers;uint64_t bytes=0;
        for(const auto& [key,r]:outputs_){Ptr<ID3D11Texture2D> t;Ptr<ID3D11Buffer> b;
            if(SUCCEEDED(r.As(&t))){D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
                bytes+=StorageBytes(d);
                afw_compact_targets::Rule rule;rule.key={afw_compact_targets::Kind::Provider,UINT(textures.size())};
                rule.native=rule.compact=d;rule.storage=afw_compact_work::Storage::IndependentNative;
                textures.push_back({t.Get(),rule});
            }else if(SUCCEEDED(r.As(&b))){D3D11_BUFFER_DESC d{};b->GetDesc(&d);bytes+=d.ByteWidth;buffers.push_back({b.Get(),d});}
        }
        // Estimate is intentionally conservative; refuse the experiment rather
        // than driving the game into eviction on an unexpected resource set.
        if(bytes>AllocationLimit){Failure("allocation_budget");return false;}
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        if(!map_.Prepare(device.Get(),++generation_,textures,buffers)){Failure("allocation_map");return false;}
        allocatedBytes_=bytes;lateAllocations_=0;
        for(const auto& [key,r]:inputs_)if(!map_.Contains(key))map_.ReadOnly(key);
        return true;
    }
    bool EnsureOutput(ID3D11DeviceContext* c,ID3D11Resource* r){
        if(!r||map_.Contains(r))return true;
        RememberOutput(r);if(!outputs_.contains(r))return false;
        // Temporal ping-pong and cubemap updates can first write a resource on
        // the second frame. Clone it before that write, at native size only.
        Ptr<ID3D11Texture2D> t;Ptr<ID3D11Buffer> b;bool ok=false;uint64_t bytes=0;
        if(SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&t)))){
            afw_compact_resources::Allocation a;a.native=t.Get();t->GetDesc(&a.rule.native);a.rule.compact=a.rule.native;
            a.rule.key={afw_compact_targets::Kind::Provider,UINT(outputs_.size())};a.rule.storage=afw_compact_work::Storage::IndependentNative;
            bytes=StorageBytes(a.rule.native);if(allocatedBytes_+bytes>AllocationLimit){Failure("allocation_budget");return false;}
            ok=map_.Extend(std::span(&a,1));
        }else if(SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&b)))){
            afw_compact_resources::BufferAllocation a;a.native=b.Get();b->GetDesc(&a.descriptor);bytes=a.descriptor.ByteWidth;
            if(allocatedBytes_+bytes>AllocationLimit){Failure("allocation_budget");return false;}
            ok=map_.Extend({},std::span(&a,1));
        }
        if(!ok){Failure("late_allocation");return false;}
        allocatedBytes_+=bytes;++lateAllocations_;c->CopyResource(map_.Resource(r),r);return true;
    }
    std::string Preview(const D3D11_MAPPED_SUBRESOURCE& pixels,UINT width,UINT height,const char* role){
        const UINT step=std::max(1u,(width+1023)/1024),w=(width+step-1)/step,h=(height+step-1)/step;
        const UINT stride=(w*3+3)&~3u;std::vector<uint8_t> bytes(size_t(stride)*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){
            auto src=static_cast<const uint8_t*>(pixels.pData)+size_t(y*step)*pixels.RowPitch+x*step*4;
            auto dst=bytes.data()+size_t(y)*stride+x*3;dst[0]=src[2];dst[1]=src[1];dst[2]=src[0];
        }
        BITMAPFILEHEADER file{};BITMAPINFOHEADER info{};file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(info);
        file.bfSize=file.bfOffBits+UINT(bytes.size());info.biSize=sizeof(info);info.biWidth=LONG(w);info.biHeight=-LONG(h);
        info.biPlanes=1;info.biBitCount=24;info.biSizeImage=UINT(bytes.size());
        auto name=std::to_string(frame_)+"-"+role+".bmp";std::ofstream out(directory_/name,std::ios::binary);
        out.write(reinterpret_cast<const char*>(&file),sizeof(file));out.write(reinterpret_cast<const char*>(&info),sizeof(info));
        out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());return out?name:std::string();
    }
    JSON Compare(ID3D11DeviceContext* c){
        if(!final_)return {{"available",false}};
        D3D11_TEXTURE2D_DESC d{};final_->GetDesc(&d);
        if(d.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||d.MipLevels!=1||d.ArraySize!=1)return {{"available",false}};
        std::string nativePreview,mirrorPreview;
        auto result=ImageComparison::Compare(c,final_.Get(),map_.Texture(final_.Get()),
            [&](const D3D11_MAPPED_SUBRESOURCE& a,const D3D11_MAPPED_SUBRESOURCE& b){
                nativePreview=Preview(a,d.Width,d.Height,"native");mirrorPreview=Preview(b,d.Width,d.Height,"mirror");
            });
        if(result["available"]==true){
            result["changedChannels"]=result["changedBytes"];
            result["nativePreview"]=nativePreview;result["mirrorPreview"]=mirrorPreview;
        }
        return result;
    }

public:
    bool Requested()const{return requested_;}
    bool Initialize(const std::filesystem::path& marker,const std::filesystem::path& report){
        if(requested_||!std::filesystem::exists(marker))return false;
        directory_=report.parent_path();stream_.open(report,std::ios::trunc);requested_=bool(stream_);return requested_;
    }
    void Abort()noexcept{
        // May run while a capture callback owns its mutex. No D3D work here.
        pendingImages_.clear();pendingLabel_=nullptr;
        shadowProbe_.Reset();shadowLabel_=nullptr;
        map_.Reset();outputs_.clear();inputs_.clear();final_.Reset();mode_=Mode::Idle;
    }
    void Begin(ID3D11DeviceContext* c,uint32_t frame,uint32_t phase,ID3D11Texture2D* final){
        if(!requested_||issuing)return;Guard guard;
        pendingImages_.clear();pendingLabel_=nullptr;
        shadowProbe_.Reset();shadowLabel_=nullptr;
        queryOnly_=checkpointBytes_=0;checkpointCount_=0;queryOnlyDetails_=JSON::array();
        if(mode_==Mode::Prepared&&phase==phase_&&frame==frame_+1){
            mode_=Mode::Replay;commands_=mirrored_=transfers_=shared_=cpu_=0;failures_.clear();final_=final;
            for(const auto& [key,r]:outputs_)c->CopyResource(map_.Resource(key),r.Get());
        }else{
            map_.Reset();outputs_.clear();inputs_.clear();failures_.clear();final_=final;mode_=Mode::Collect;
        }
        frame_=frame;phase_=phase;
        reachedExport_=false;firstQueryBlock_=nullptr;
    }
    void End(ID3D11DeviceContext* c){
        if(!requested_||issuing||mode_==Mode::Idle)return;Guard guard;
        FlushCheckpoints(c);
        if(mode_==Mode::Collect){if(Prepare(c))mode_=Mode::Prepared;else mode_=Mode::Idle;
            stream_<<JSON({{"event","prepared"},{"frame",frame_},{"phase",phase_},{"allocations",outputs_.size()},
                {"queryState",QueryState(QueryGuard::Inspect(c))},{"failures",failures_}}).dump()<<'\n';
        }else if(mode_==Mode::Replay){
            auto compare=Compare(c);stream_<<JSON({{"event","comparison"},{"frame",frame_},{"phase",phase_},
                {"commands",commands_},{"mirroredCommands",mirrored_},{"mirroredTransfers",transfers_},{"sharedCommands",shared_},
                {"nativeCPUReadbacks",cpu_},{"failures",failures_},{"image",compare},
                {"finalExportObserved",reachedExport_},
                {"allocatedBytes",allocatedBytes_},{"lateAllocations",lateAllocations_},
                {"queryState",QueryState(QueryGuard::Inspect(c))},{"firstQueryBlock",firstQueryBlock_},
                {"nativeQueryOnlyCommands",queryOnly_},{"nativeQueryOnlyDetails",queryOnlyDetails_},
                {"checkpoints",checkpointCount_},{"checkpointReadbackBytes",checkpointBytes_},
                {"replayComplete",failures_.empty()&&mirrored_>0&&reachedExport_&&commands_==mirrored_+shared_+queryOnly_},
                {"nativeSizeControl",true},{"compactPipelineReady",false},{"performanceMeasured",false}}).dump()<<'\n';
            map_.Reset();outputs_.clear();inputs_.clear();mode_=Mode::Idle;
        }
        stream_.flush();
    }
    void Command(ID3D11DeviceContext* c,const JSON& state,const JSON& command){
        if(!requested_||issuing||reachedExport_||(mode_!=Mode::Collect&&mode_!=Mode::Replay))return;Guard guard;
        FlushCheckpoints(c);
        const bool compute=state.at("kind")=="compute";auto output=Outputs(c,compute);
        if(mode_==Mode::Replay)for(auto& r:output)EnsureOutput(c,r.Get());
        auto reads=ReadInputs(c,state);
        if(mode_==Mode::Collect){for(auto& r:output)RememberOutput(r.Get());return;}
        ++commands_;bool any=false,all=true;
        for(auto& r:output){any|=map_.Contains(r.Get());all&=map_.Contains(r.Get());}
        if(!any){++shared_;return;}if(!all){Failure("mixed_or_new_output");return;}
        const auto query=QueryGuard::Inspect(c);
        if(query.Blocked()){
            const auto effects=QueryDrawEffects::Inspect(c);
            if(!compute&&query.tracked&&query.entriesKnown&&!query.failed&&!query.uncertain&&query.active&&!effects.Writes()){
                ++queryOnly_;
                if(queryOnlyDetails_.size()<8)queryOnlyDetails_.push_back({{"commandIndex",commands_},
                    {"command",CommandLabel(state,command)},{"effects",Effects(effects)},{"queryState",QueryState(query)}});
                return;
            }
            Failure("native_query_active_or_unobserved");
            if(firstQueryBlock_.is_null()){
                firstQueryBlock_=QueryState(query);firstQueryBlock_["command"]=CommandLabel(state,command);
                firstQueryBlock_["commandIndex"]=commands_;firstQueryBlock_["effects"]=Effects(effects);
            }
            return;
        }
        Ptr<ID3D11Predicate> predicate;BOOL value=FALSE;c->GetPredication(&predicate,&value);
        if(predicate){Failure("predicated_command");return;}
        std::array<ID3D11Buffer*,4> so{};c->SOGetTargets(4,so.data());bool stream=false;
        for(auto b:so)if(b){stream=true;b->Release();}if(stream){Failure("stream_output");return;}
        if(ShadowRepeatProbe::Matches(state)){
            shadowLabel_=CommandLabel(state,command);
            if(!shadowProbe_.Begin(c,map_,state,command))Failure("shadow_repeat_probe_unavailable");
        }
        afw_compact_resources::BindingScope scope;if(!scope.Begin(c,map_,map_.Generation(),reads,compute)){Failure("binding_scope");return;}
        if(compute){
            if(command.at("kind")=="Dispatch"){const auto& g=command.at("groups");c->Dispatch(g[0],g[1],g[2]);}
            else{Failure("indirect_compute");return;}
        }else{
            const unsigned kind=command.at("kind");const UINT count=command.at("count"),start=command.at("start");
            if(kind==0)c->DrawIndexed(count,start,command.at("base"));
            else if(kind==1)c->Draw(count,start);
            else if(kind==2)c->DrawIndexedInstanced(count,command.at("instances"),start,command.at("base"),command.at("firstInstance"));
            else if(kind==3)c->DrawInstanced(count,command.at("instances"),start,command.at("firstInstance"));
            else{Failure("indirect_draw");return;}
        }++mirrored_;
        QueueCheckpoints(state,command,output);
    }
    void Operation(ID3D11DeviceContext* c,const afw_native_resource::Operation& op){
        if(!requested_||issuing||reachedExport_)return;Guard guard;
        FlushCheckpoints(c);
        using K=afw_native_resource::Kind;
        // The finalized stereo color's first export starts backend/XR work.
        // It is outside the engine world/post/UI chain being compared here.
        if(final_&&op.source==final_.Get()&&(op.kind==K::Copy||op.kind==K::CopyRegion||op.kind==K::CopyRegion1)){
            reachedExport_=true;return;
        }
        if(mode_==Mode::Collect){
            RememberOutput(op.destination);if(op.view){auto r=Resource(op.view);RememberOutput(r.Get());}
            if(op.source)inputs_.try_emplace(op.source,op.source);return;
        }
        if(mode_!=Mode::Replay)return;
        if(op.kind!=K::Map&&op.kind!=K::Unmap){
            EnsureOutput(c,op.destination);if(op.view){auto r=Resource(op.view);EnsureOutput(c,r.Get());}
        }
        // This control uses EXACT native descriptors throughout. It can copy
        // native subrectangles verbatim; the compact path must still remap or
        // reject them. Never allow the native resource to be a destination.
        if(op.kind==K::Copy||op.kind==K::CopyRegion||op.kind==K::CopyRegion1){
            auto destination=map_.Resource(op.destination);
            if(!destination)return; // native CPU/export consumers stay native
            auto source=map_.Resource(op.source);
            if(!source){
                // Exact-size control may borrow a new read-only source. It
                // becomes owned if/when a later native command writes it.
                if(!op.source){Failure("missing_copy_source");return;}
                inputs_.try_emplace(op.source,op.source);
                source=op.source;
            }
            if(op.flags){Failure("copy_flags");return;}
            if(op.kind==K::Copy)c->CopyResource(destination,source);
            else c->CopySubresourceRegion(destination,op.subresource,op.x,op.y,op.z,source,op.sourceSubresource,op.box);
            ++transfers_;return;
        }
        if(op.kind==K::ClearView&&op.rectangleCount){
            auto resource=Resource(op.view);if(!map_.Contains(resource.Get()))return;
            Ptr<ID3D11DeviceContext1> c1;Ptr<ID3D11RenderTargetView> rt,mapped;
            if(!op.data||!op.rectangles||FAILED(c->QueryInterface(IID_PPV_ARGS(&c1)))||
               FAILED(op.view->QueryInterface(IID_PPV_ARGS(&rt)))||!map_.Resolve(rt.Get(),mapped)){
                Failure("clear_rectangle_view");return;
            }
            c1->ClearView(mapped.Get(),static_cast<const FLOAT*>(op.data),op.rectangles,op.rectangleCount);++transfers_;return;
        }
        switch(afw_compact_resources::MirrorTransfer(c,map_,op)){
        case afw_compact_resources::Transfer::Issued:++transfers_;break;
        case afw_compact_resources::Transfer::Rejected:Failure("transfer_"+std::to_string(unsigned(op.kind)));break;
        case afw_compact_resources::Transfer::CPUReadback:++cpu_;break;
        default:break;}
    }
};
inline Replay replay;
}
#pragma pop_macro("max")
#pragma pop_macro("min")
