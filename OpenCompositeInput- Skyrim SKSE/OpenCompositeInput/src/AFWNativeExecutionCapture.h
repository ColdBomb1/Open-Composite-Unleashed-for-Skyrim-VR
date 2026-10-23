#pragma once
#include "AFWRenderPhase.h"
#include "AFWResourceCreationWitness.h"
#include "AFWCompactShaderBank.h"
#include "AFWShaderDeclarations.h"
#include "AFWNativeResourceObserver.h"
#include "AFWUIShaderCapture.h"
#include "AFWNativeTargetWitness.h"
#include "AFWNativeMirror.h"
#include "AFWGpuWorkReplay.h"
#include "AFWCompactSceneTrial.h"
#include "AFWProducerContinuation.h"
#include "AFWProducerState.h"
#include "AFWReplacementAccess.h"
#include "AFWProducerReadAudit.h"
#include <d3d11_1.h>
#include <nlohmann/json.hpp>
#include <atomic>
#include <list>
#include <mutex>

// A bounded, opt-in census of issued native work, independent of CS's C++ ABI.
// This is NOT a performance benchmark or a compact-rendering readiness grant.
// The census itself saves metadata, bounded CPU uploads and unknown DXBC.
// A separate NativePipelineReplay.request explicitly enables the bounded
// native-size companion control experiment; it adds offscreen GPU work.
namespace afw_native_execution {
using JSON=nlohmann::json;
inline std::set<std::string> PixelSnapshotPrograms(const JSON& manifest){
    std::set<std::string> result;
    const auto list=manifest.value("pixelConstantShaders",JSON::array());
    if(!list.is_array()||list.size()>8)throw std::runtime_error("pixel_constant_program_limit");
    for(const auto& item:list){
        if(!item.is_string())throw std::runtime_error("pixel_constant_program_hash");
        const auto hash=item.get<std::string>();
        if(hash.size()!=64||!std::all_of(hash.begin(),hash.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');})||
           !manifest.at("knownPrograms").contains(hash)||!result.insert(hash).second)
            throw std::runtime_error("pixel_constant_program_hash");
    }return result;
}
template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
inline constexpr const char* Request="NativePipelineCapture.request";
inline constexpr GUID ShaderTag={0x29035531,0x29b1,0x4705,{0x95,0x11,0x15,0x35,0x89,0x42,0xa7,0x11}};
inline constexpr GUID ResourceTag={0x29035532,0x29b1,0x4705,{0x95,0x11,0x15,0x35,0x89,0x42,0xa7,0x11}};
struct Frame {uint32_t engine=0,control=0;Phase phase=Phase::Unknown;bool reduction=false;};
// Shader creation is not issued work. Keep a bounded, evictable window of new
// DXBC without spending any execution-record budget. Already archived native
// code is recovered by exact hash when bound, so startup churn cannot terminate
// the census or require retaining every engine permutation in RAM/on disk.
class BytecodeWindow {
    using Bytes=afw_compact_shader::Bytes;
    struct Entry {Bytes bytes;std::list<std::string>::iterator order;};
    std::map<std::string,Entry> entries_;
    std::list<std::string> order_;
    size_t limitBytes_,limitEntries_,bytes_=0;
    uint64_t evictions_=0;
public:
    explicit BytecodeWindow(size_t bytes=64*1024*1024,size_t entries=8192):limitBytes_(bytes),limitEntries_(entries){}
    bool Remember(const std::string& hash,std::span<const uint8_t> code) {
        if(auto found=entries_.find(hash);found!=entries_.end()){
            order_.splice(order_.end(),order_,found->second.order);return true;
        }
        if(code.size()>limitBytes_||!limitEntries_)return false;
        while(!entries_.empty()&&(bytes_+code.size()>limitBytes_||entries_.size()>=limitEntries_)){
            auto found=entries_.find(order_.front());bytes_-=found->second.bytes.size();
            entries_.erase(found);order_.pop_front();++evictions_;
        }
        order_.push_back(hash);entries_.emplace(hash,Entry{Bytes(code.begin(),code.end()),std::prev(order_.end())});
        bytes_+=code.size();return true;
    }
    const Bytes* Find(const std::string& hash) {
        auto found=entries_.find(hash);if(found==entries_.end())return nullptr;
        order_.splice(order_.end(),order_,found->second.order);return &found->second.bytes;
    }
    bool Contains(const std::string& key)const{return entries_.contains(key);}
    void Forget(const std::string& key){auto found=entries_.find(key);if(found==entries_.end())return;
        bytes_-=found->second.bytes.size();order_.erase(found->second.order);entries_.erase(found);}
    size_t ResidentBytes()const{return bytes_;}
    size_t Entries()const{return entries_.size();}
    uint64_t Evictions()const{return evictions_;}
    void Clear(){entries_.clear();order_.clear();bytes_=0;}
};
// Adjacent pairs retain stereo/cadence changes; spaced bursts cover settled
// rendering. Phase quotas are independent, so loading cannot spend the world
// or menu budget. UINT32 wrap is handled with unsigned elapsed arithmetic.
class Sampler {
    Phase phase_=Phase::Unknown;uint32_t entry_=0,last_=0;bool have_=false;
    std::array<unsigned,5> counts_{};
    bool selected_=false;
    bool pairsOnly_=false;
    unsigned worldQuota_=2;
    unsigned menuQuota_=2;
    bool visibleRequired_=false;
    std::array<bool,5> visible_{};
    bool menuCycleRequired_=false;
    // 0: awaiting world, 1: awaiting its menu, 2: menu open, 3: menu closed.
    unsigned triggerState_=0;
public:
    bool PairsOnly(unsigned worldQuota=2,unsigned menuQuota=2){
        if(have_||(worldQuota!=2&&worldQuota!=4)||(menuQuota!=2&&menuQuota!=4))return false;
        pairsOnly_=true;worldQuota_=worldQuota;menuQuota_=menuQuota;return true;
    }
    unsigned WorldQuota()const{return pairsOnly_?worldQuota_:6;}
    unsigned MenuQuota()const{return pairsOnly_?menuQuota_:4;}
    unsigned MaximumQuota()const{return (std::max)(WorldQuota(),MenuQuota());}
    bool RequireMenuCycle(){if(have_)return false;menuCycleRequired_=true;return true;}
    unsigned TriggerState()const{return triggerState_;}
    bool Admitted(Phase phase)const{return !menuCycleRequired_||
        (phase==Phase::Menu&&triggerState_>=2)||(phase==Phase::World&&triggerState_==3);}
    void RequireVisible(){visibleRequired_=true;}
    bool NeedsVisible(Phase phase)const{return visibleRequired_&&Admitted(phase)&&
        (phase==Phase::World||phase==Phase::Menu)&&counts_[unsigned(phase)]==0&&!visible_[unsigned(phase)];}
    void Visible(Phase phase){visible_[unsigned(phase)]=true;}
    bool Update(Frame frame) {
        if(have_&&last_==frame.engine&&phase_==frame.phase)return selected_;
        if(menuCycleRequired_){
            if(frame.phase==Phase::World){if(triggerState_==0)triggerState_=1;else if(triggerState_==2)triggerState_=3;}
            else if(frame.phase==Phase::Menu){if(triggerState_==1)triggerState_=2;}
            else triggerState_=0; // Loading/main menu invalidates an unfinished trigger.
        }
        if(!have_||phase_!=frame.phase){phase_=frame.phase;entry_=frame.engine;
            if(visibleRequired_&&counts_[unsigned(phase_)]==0)visible_[unsigned(phase_)]=false;}
        have_=true;last_=frame.engine;
        const auto elapsed=uint32_t(frame.engine-entry_);
        auto& count=counts_.at(unsigned(phase_));
        const bool burst=pairsOnly_ ? elapsed>=16 : phase_==Phase::World ?
            elapsed==16||elapsed==17||elapsed==256||elapsed==257||elapsed==1024||elapsed==1025 :
            elapsed>=16&&((elapsed-16)%120)<2;
        const bool requestedPhase=!pairsOnly_||phase_==Phase::World||phase_==Phase::Menu;
        const unsigned quota=pairsOnly_?(phase_==Phase::World?worldQuota_:menuQuota_):6u;
        selected_=frame.phase!=Phase::Unknown&&Admitted(frame.phase)&&requestedPhase&&count<quota&&burst&&(!visibleRequired_||visible_[unsigned(phase_)]);
        if(selected_)++count;
        return selected_;
    }
    bool Enough()const{return counts_[unsigned(Phase::World)]>=WorldQuota()&&counts_[unsigned(Phase::Menu)]>=MenuQuota();}
    const auto& Counts()const{return counts_;}
};
class Capture {
    struct Identity {uint32_t version=1,stage=0;afw_compact_shader::Digest code{};};
    struct Slots {UINT slot=0,count=0;D3D_SHADER_INPUT_TYPE type{};bool declarationOnly=false;UINT vectors=0;bool namedGlobal=false,namedGeometry=false,namedInstanceParameters=false;};
    static bool NamedGlobal(const char* name){
        // Reflection names qualify the additional observation scope, never
        // rewrite authority. A bare b12/b13 declaration can be a different ABI.
        if(!name)return false;
        return !strcmp(name,"VRValues")||!strcmp(name,"VS_PerFrame")||
               !strcmp(name,"FrameBuffer::PerFrame")||!strcmp(name,"SharedData::SharedData");
    }
    std::set<std::string> programs_;
    std::map<std::string,std::vector<Slots>> slots_;
    std::map<std::string,uint32_t> states_;
    std::set<uint64_t> resources_;
    std::set<std::string> unknownSaved_;
    std::mutex mutex_;
    std::atomic<bool> requested_=false;
    std::atomic<bool> active_=false;
    bool running_=false,failed_=false,haveFrame_=false,selected_=false;
    bool commandReplaced_=false;
    std::atomic<DWORD> owner_=0;
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11DeviceContext1> context1_;
    std::filesystem::path directory_;
    std::ofstream stream_;
    JSON known_=JSON::object();
    JSON archived_=JSON::object();
    BytecodeWindow pending_;
    // Startup VS/PS permutation churn must not evict the few native GS/HS/DS
    // programs before they are first bound. They have a separate bounded
    // window; missing code is still explicitly incomplete, never substituted.
    BytecodeWindow rareStages_{8*1024*1024,512};
    BytecodeWindow cpuShadow_{4*1024*1024,512};
    struct Mapping {const void* data=nullptr;UINT bytes=0;D3D11_MAP type{};};
    std::map<uint64_t,Mapping> mappings_;
    std::map<uint64_t,JSON> cpuProvenance_;
    std::set<std::string> cpuSaved_;
    uint64_t cpuBytes_=0,cpuMissing_=0,resourceOperations_=0,frameOperations_=0,order_=0,cpuWrites_=0;
    uint64_t namedGlobalSnapshots_=0,namedGlobalMissing_=0;
    uint64_t geometrySnapshots_=0,geometryMissing_=0,layoutSnapshots_=0,layoutMissing_=0;
    uint64_t instanceParameterSnapshots_=0,instanceParameterMissing_=0;
    bool sampleConstants_=false,sampleGeometry_=false;
    std::set<std::string> pixelSnapshotPrograms_;
    uint64_t pixelParameterSnapshots_=0,pixelParameterMissing_=0;
    UINT uavSlots_=D3D11_PS_CS_UAV_REGISTER_COUNT;
    static constexpr uint64_t MaxCPUBytes=16*1024*1024,MaxResourceOperations=240000,MaxFrameOperations=48000;
    Sampler sampler_;
    afw_compact_trial::ProducerContinuation continuation_;
    bool persistCommands_=true;
    ProducerState producerState_;
    afw_compact_trial::ProducerReadAudit producerReadAudit_;
    afw_gpu_replay::Recorder gpuReplay_;
    bool gpuReplayPending_=false,gpuReplayProducer_=false;
    Ptr<ID3D11Texture2D> gpuNativeOutput_;
    uint64_t continuationCommands_=0,continuationOperations_=0;
    uint64_t cpuSnapshotHashes_=0,stateSnapshotHashes_=0;
    uint64_t startCPUBytes_=0,startCPUHashes_=0,startStateHashes_=0,startCommandSnapshots_=0;
    size_t startStates_=0;
    uint32_t visibleProbeFrame_=0;Phase visibleProbePhase_=Phase::Unknown;
    unsigned visibleProbeStreak_=0;bool haveVisibleProbe_=false,lastProbeVisible_=false;
    bool targetOwnership_=false;
    void* (*rendererProvider_)()=nullptr;
    afw_native_targets::Snapshot nativeTargets_;
    Frame frame_{};
    static inline std::atomic<uint64_t> nextResource_=1;
    uint64_t commands_=0,frameCommands_=0,bytes_=0,codeBytes_=0,foreign_=0,unknownBound_=0;
    uint64_t creations_=0,unavailable_=0,archiveLoads_=0,archiveRejected_=0,creationNotRetained_=0;
    uint64_t threadChanges_=0,attempts_=0;
    uint64_t declarationPrograms_=0,declarationSlots_=0;
    uint32_t checkpointFrame_=0;bool checkpoint_=false;
    static constexpr uint64_t MaxBytes=128*1024*1024,MaxCode=64*1024*1024,MaxCommands=180000,MaxFrameCommands=24000;
    static constexpr size_t MaxPrograms=8192,MaxStates=12000,MaxResources=32000;
    // Four-frame history validation retains two additional world frames. Its
    // metadata and unique-state budgets grow only under that bounded opt-in.
    uint64_t MetadataLimit()const{return MaxBytes+(sampler_.MaximumQuota()==4?64ull*1024*1024:0)+
        (afw_compact_trial::trial.ReplacementAccessAuditRequested()?128ull*1024*1024:0);}
    size_t StateLimit()const{return MaxStates+(sampler_.MaximumQuota()==4?6000:0);}
    bool WriteRecord(const JSON& row) {
        const auto text=row.dump();
        if(bytes_+text.size()+1>MetadataLimit()){failed_=true;running_=false;active_=false;return false;}
        stream_<<text<<'\n';bytes_+=text.size()+1;
        if(!stream_){failed_=true;running_=false;active_=false;return false;}return true;
    }
    bool Write(const JSON& row){return !persistCommands_||WriteRecord(row);}
    void Stop(const char* reason) {
        if(afw_gpu_replay::active==&gpuReplay_)afw_gpu_replay::active=nullptr;
        gpuReplay_.Cancel();gpuReplayPending_=false;gpuNativeOutput_.Reset();
        afw_native_mirror::replay.Abort();
        afw_compact_trial::trial.Abort();
        running_=false;active_=false;failed_|=std::strcmp(reason,"complete")!=0;
        afw_resource_creation::enabled=false;
        // Summary bypasses the normal row budget by a fixed bounded amount.
        if(stream_){stream_<<JSON({{"event","summary"},{"reason",reason},{"failed",failed_},
            {"commands",commands_},{"states",states_.size()},{"resources",resources_.size()},
            {"programs",programs_.size()},{"unknownBoundStages",unknownBound_},{"foreignCommands",foreign_},
            {"shaderCreations",creations_},{"unavailableBoundMetadata",unavailable_},
            {"archivedCodeLoads",archiveLoads_},{"archivedCodeRejected",archiveRejected_},
            {"pendingCodeEvictions",pending_.Evictions()},{"creationCodeNotRetained",creationNotRetained_},
            {"allocationWitnesses",afw_resource_creation::retained.load()},
            {"allocationWitnessRejected",afw_resource_creation::rejected.load()},
            {"allocationWitnessDuplicates",afw_resource_creation::duplicates.load()},
            {"rareStageCodeEvictions",rareStages_.Evictions()},
            {"threadChanges",threadChanges_},{"commandAttempts",attempts_},
            {"declarationRecoveredPrograms",declarationPrograms_},{"declarationRecoveredSlots",declarationSlots_},
            {"resourceOperations",resourceOperations_},{"cpuConstantBytes",cpuBytes_},{"cpuConstantMissing",cpuMissing_},
            {"cpuWritesObserved",cpuWrites_},{"cpuShadowEvictions",cpuShadow_.Evictions()},
            {"namedGlobalSnapshots",namedGlobalSnapshots_},{"namedGlobalMissing",namedGlobalMissing_},
            {"geometrySnapshots",geometrySnapshots_},{"geometryMissing",geometryMissing_},
            {"instanceParameterSnapshots",instanceParameterSnapshots_},{"instanceParameterMissing",instanceParameterMissing_},
            {"pixelParameterSnapshots",pixelParameterSnapshots_},{"pixelParameterMissing",pixelParameterMissing_},
            {"layoutSnapshots",layoutSnapshots_},{"layoutMissing",layoutMissing_},
            {"phaseFrames",sampler_.Counts()},{"metadataBytes",bytes_},{"unknownDXBCBytes",codeBytes_},
            {"producerContinuationFrames",continuation_.Completed()},{"producerContinuationLimit",continuation_.Limit()},
            {"producerContinuationCommands",continuationCommands_},{"producerContinuationOperations",continuationOperations_},
            {"wholePipelineReady",false},{"performanceMeasured",false}}).dump()<<'\n';stream_.flush();}
        pending_.Clear();rareStages_.Clear();cpuShadow_.Clear();cpuProvenance_.clear();mappings_.clear();producerState_.Reset();
        producerReadAudit_.Reset();
    }
    static uint64_t ResourceIdentity(ID3D11Resource* resource) {
        if(!resource)return 0;
        uint64_t id=0;UINT size=sizeof(id);
        if(FAILED(resource->GetPrivateData(ResourceTag,&size,&id))||size!=sizeof(id)||!id) {
            id=nextResource_++;
            if(FAILED(resource->SetPrivateData(ResourceTag,sizeof(id),&id)))throw std::runtime_error("resource_identity");
        }
        return id;
    }
    uint64_t Resource(ID3D11Resource* resource) {
        if(!resource)return 0;
        const auto id=ResourceIdentity(resource);
        if(resources_.contains(id))return id;
        if(resources_.size()==MaxResources)throw std::runtime_error("resource_capacity");
        JSON row={{"event","resource"},{"id",id}};
        D3D11_RESOURCE_DIMENSION kind{};resource->GetType(&kind);row["kind"]=kind;
        Ptr<ID3D11Texture2D> t2;Ptr<ID3D11Texture3D> t3;Ptr<ID3D11Buffer> buffer;
        if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&t2)))){D3D11_TEXTURE2D_DESC d{};t2->GetDesc(&d);
            row["width"]=d.Width;row["height"]=d.Height;row["mips"]=d.MipLevels;row["arraySize"]=d.ArraySize;
            row["format"]=d.Format;row["samples"]=d.SampleDesc.Count;row["quality"]=d.SampleDesc.Quality;
            row["bind"]=d.BindFlags;row["misc"]=d.MiscFlags;row["usage"]=d.Usage;
        }else if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&t3)))){D3D11_TEXTURE3D_DESC d{};t3->GetDesc(&d);
            row["width"]=d.Width;row["height"]=d.Height;row["depth"]=d.Depth;row["mips"]=d.MipLevels;
            row["format"]=d.Format;row["bind"]=d.BindFlags;row["misc"]=d.MiscFlags;
        }else if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&buffer)))){D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);
            row["bytes"]=d.ByteWidth;row["stride"]=d.StructureByteStride;row["bind"]=d.BindFlags;row["misc"]=d.MiscFlags;row["usage"]=d.Usage;
        }
        if(afw_resource_creation::enabled)row["creation"]=afw_resource_creation::Describe(resource);
        if(!Write(row))throw std::runtime_error("metadata_budget_or_write");resources_.insert(id);return id;
    }
    static UINT ShadowableBytes(ID3D11Resource* resource){
        Ptr<ID3D11Buffer> buffer;if(!resource||FAILED(resource->QueryInterface(IID_PPV_ARGS(&buffer))))return 0;
        D3D11_BUFFER_DESC desc{};buffer->GetDesc(&desc);
        return desc.ByteWidth&&desc.ByteWidth<=65536&&(desc.BindFlags&D3D11_BIND_CONSTANT_BUFFER||
            desc.MiscFlags&D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS)?desc.ByteWidth:0;
    }
    void InvalidateCPU(ID3D11Resource* resource){if(!resource)return;uint64_t id=0;UINT bytes=sizeof(id);
        if(FAILED(resource->GetPrivateData(ResourceTag,&bytes,&id))||bytes!=sizeof(id)||!id)return;
        cpuShadow_.Forget(std::to_string(id));cpuProvenance_.erase(id);}
    void InvalidateGPUWrites(ID3D11DeviceContext* context,bool compute){
        if(!cpuShadow_.Entries())return;
        std::array<ID3D11UnorderedAccessView*,64> raw{};
        if(compute)context->CSGetUnorderedAccessViews(0,uavSlots_,raw.data());
        else context->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,uavSlots_,raw.data());
        for(UINT i=0;i<uavSlots_;++i)if(raw[i]){Ptr<ID3D11UnorderedAccessView> view;view.Attach(raw[i]);
            Ptr<ID3D11Resource> resource;view->GetResource(&resource);InvalidateCPU(resource.Get());}
    }
    void CPUWrite(ID3D11Resource* resource,const void* data,UINT bytes,const char* source,Frame frame){
        if(!resource||!data||!bytes)return;
        const auto id=ResourceIdentity(resource);cpuShadow_.Forget(std::to_string(id));
        if(!cpuShadow_.Remember(std::to_string(id),{static_cast<const uint8_t*>(data),bytes}))throw std::runtime_error("cpu_shadow_capacity");
        cpuProvenance_[id]={{"source",source},{"frame",frame.engine},{"phase",frame.phase},{"write",++cpuWrites_}};
        if(cpuProvenance_.size()>512)for(auto i=cpuProvenance_.begin();i!=cpuProvenance_.end();)
            if(!cpuShadow_.Contains(std::to_string(i->first)))i=cpuProvenance_.erase(i);else ++i;
    }
    JSON CPUContents(uint64_t id,bool namedGlobal=false,bool geometry=false,bool instanceParameters=false,bool pixelParameters=false){
        if(!persistCommands_)return {{"available",false},{"reason","command_capture_disabled"}};
        if(!id)return {{"available",false},{"reason","null_constant_binding"}};
        if(!sampleConstants_&&!namedGlobal&&!geometry&&!instanceParameters&&!pixelParameters)return {{"available",false},{"reason","not_sampled_for_this_draw"}};
        const auto* bytes=cpuShadow_.Find(std::to_string(id));
        if(!bytes){++cpuMissing_;if(namedGlobal)++namedGlobalMissing_;if(geometry)++geometryMissing_;
            if(instanceParameters)++instanceParameterMissing_;
            if(pixelParameters)++pixelParameterMissing_;
            return {{"available",false},{"reason","no_observed_cpu_write_or_evicted"}};}
        ++cpuSnapshotHashes_;
        afw_compact_shader::Digest digest{};if(!afw_compact_shader::Hash(*bytes,digest))throw std::runtime_error("cpu_data_hash");
        const auto hash=afw_compact_shader::Hex(digest);
        if(!cpuSaved_.contains(hash)){
            if(cpuBytes_+bytes->size()>MaxCPUBytes)throw std::runtime_error("cpu_constant_budget");
            std::ofstream file(directory_/"cpu-constants"/(hash+".bin"),std::ios::binary|std::ios::trunc);
            file.write(reinterpret_cast<const char*>(bytes->data()),std::streamsize(bytes->size()));
            if(!file)throw std::runtime_error("cpu_constant_write");cpuBytes_+=bytes->size();cpuSaved_.insert(hash);
        }
        if(namedGlobal)++namedGlobalSnapshots_;
        if(geometry)++geometrySnapshots_;
        if(instanceParameters)++instanceParameterSnapshots_;
        if(pixelParameters)++pixelParameterSnapshots_;
        return {{"available",true},{"sha256",hash},{"bytes",bytes->size()},{"provenance",cpuProvenance_.at(id)},
                {"gpuReadback",false},{"namedLayoutInferred",false}};
    }
    template<class V> JSON View(V* view) {
        if(!view)return nullptr;
        Ptr<ID3D11Resource> resource;view->GetResource(&resource);
        decltype([]{if constexpr(std::is_same_v<V,ID3D11ShaderResourceView>)return D3D11_SHADER_RESOURCE_VIEW_DESC{};
            else if constexpr(std::is_same_v<V,ID3D11UnorderedAccessView>)return D3D11_UNORDERED_ACCESS_VIEW_DESC{};
            else if constexpr(std::is_same_v<V,ID3D11RenderTargetView>)return D3D11_RENDER_TARGET_VIEW_DESC{};
            else return D3D11_DEPTH_STENCIL_VIEW_DESC{};}()) d{};
        view->GetDesc(&d);
        JSON result={{"resource",Resource(resource.Get())},{"format",d.Format},{"dimension",d.ViewDimension}};
        // Preserve exact union words, including slice/mip/element counts and
        // DSV flags. No inference from allocation dimensions or pointer values.
        std::vector<uint32_t> words(sizeof(d)/4);memcpy(words.data(),&d,sizeof(d));result["descriptor"]=words;return result;
    }
    JSON AnyView(ID3D11View* view){
        if(!view)return nullptr;
        Ptr<ID3D11ShaderResourceView> srv;if(SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&srv))))return View(srv.Get());
        Ptr<ID3D11UnorderedAccessView> uav;if(SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&uav))))return View(uav.Get());
        Ptr<ID3D11RenderTargetView> rtv;if(SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&rtv))))return View(rtv.Get());
        Ptr<ID3D11DepthStencilView> dsv;if(SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&dsv))))return View(dsv.Get());
        Ptr<ID3D11Resource> resource;view->GetResource(&resource);return {{"resource",Resource(resource.Get())},{"descriptorAvailable",false}};
    }
    bool Program(const Identity& id) {
        const auto hash=afw_compact_shader::Hex(id.code);
        if(programs_.contains(hash))return true;
        std::vector<uint8_t> disk;
        const auto* resident=pending_.Find(hash);
        if(!resident)resident=rareStages_.Find(hash);
        bool archived=false;
        if(!resident&&archived_.contains(hash)){
            const auto path=afw_compact_shader::LongPath(std::filesystem::path(archived_[hash].get<std::string>()));
            std::ifstream in(path,std::ios::binary|std::ios::ate);
            const auto length=in?in.tellg():std::streampos(-1);
            if(length>=4&&length<=std::streamoff(afw_compact_shader::MaximumCodeBytes)){
                disk.resize(size_t(length));in.seekg(0);
                afw_compact_shader::Digest actual{};
                if(in.read(reinterpret_cast<char*>(disk.data()),std::streamsize(disk.size()))&&
                   afw_compact_shader::Hash(disk,actual)&&actual==id.code){resident=&disk;archived=true;++archiveLoads_;}
            }
            if(!resident)++archiveRejected_;
        }
        if(!resident)return false; // explicitly incomplete stage; original work still forwards
        if(programs_.size()==MaxPrograms)throw std::runtime_error("executed_shader_capacity");
        Ptr<ID3D11ShaderReflection> reflection;
        if(FAILED(D3DReflect(resident->data(),resident->size(),IID_PPV_ARGS(&reflection))))
            throw std::runtime_error("bound_shader_reflection");
        D3D11_SHADER_DESC desc{};if(FAILED(reflection->GetDesc(&desc)))throw std::runtime_error("bound_shader_description");
        constexpr std::array<unsigned,6> types{D3D11_SHVER_VERTEX_SHADER,D3D11_SHVER_PIXEL_SHADER,D3D11_SHVER_COMPUTE_SHADER,
            D3D11_SHVER_GEOMETRY_SHADER,D3D11_SHVER_HULL_SHADER,D3D11_SHVER_DOMAIN_SHADER};
        if(id.stage>=types.size()||D3D11_SHVER_GET_TYPE(desc.Version)!=types[id.stage])throw std::runtime_error("bound_shader_stage");
        JSON metadata={{"event","shader"},{"sha256",hash},{"stage",id.stage},{"bytes",resident->size()},
            {"known",known_.contains(hash)},{"archivedCode",archived},
            {"bindings",JSON::array()},{"constantBuffers",JSON::array()}};
        if(known_.contains(hash))metadata["catalog"]=known_[hash];
        UINT x=0,y=0,z=0;if(id.stage==2)reflection->GetThreadGroupSize(&x,&y,&z);metadata["numthreads"]={x,y,z};
        std::vector<Slots> slots;
        for(UINT i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC binding{};reflection->GetResourceBindingDesc(i,&binding);
            metadata["bindings"].push_back({{"name",binding.Name},{"type",binding.Type},{"slot",binding.BindPoint},
                {"count",binding.BindCount},{"dimension",binding.Dimension},{"returnType",binding.ReturnType}});
            slots.push_back({binding.BindPoint,binding.BindCount,binding.Type,false,0,
                binding.Type==D3D_SIT_CBUFFER&&binding.BindCount==1&&NamedGlobal(binding.Name),
                id.stage==0&&binding.Type==D3D_SIT_CBUFFER&&binding.BindCount==1&&binding.Name&&!strcmp(binding.Name,"PerGeometry"),
                id.stage==0&&binding.Type==D3D_SIT_CBUFFER&&binding.BindCount==1&&binding.Name&&
                    (!strcmp(binding.Name,"PerTechnique")||!strcmp(binding.Name,"PerMaterial")||
                     !strcmp(binding.Name,"BonesBuffer")||!strcmp(binding.Name,"PreviousBonesBuffer"))});
        }
        const auto declared=afw_shader_declarations::Prepare(*resident);
        metadata["declarationsAvailable"]=declared.valid;metadata["declarationError"]=declared.error;
        metadata["declaredBindings"]=JSON::array();
        if(!declared.valid)throw std::runtime_error("executable_declarations_unavailable");
        const auto kind=[](D3D_SHADER_INPUT_TYPE type){
            using K=afw_shader_declarations::Kind;
            if(type==D3D_SIT_CBUFFER)return K::ConstantBuffer;
            if(type==D3D_SIT_SAMPLER)return K::Sampler;
            if(type==D3D_SIT_TEXTURE||type==D3D_SIT_TBUFFER||type==D3D_SIT_STRUCTURED||type==D3D_SIT_BYTEADDRESS)return K::ShaderResource;
            return K::UnorderedAccess;
        };
        bool recovered=false;
        for(const auto& b:declared.bindings){
            metadata["declaredBindings"].push_back({{"kind",unsigned(b.kind)},{"slot",b.slot},{"constantVectors",b.constantVectors}});
            const bool present=std::ranges::any_of(slots,[&](const auto& r){return kind(r.type)==b.kind&&b.slot>=r.slot&&b.slot-r.slot<r.count;});
            if(present)continue;
            using K=afw_shader_declarations::Kind;
            const auto type=b.kind==K::ConstantBuffer?D3D_SIT_CBUFFER:b.kind==K::Sampler?D3D_SIT_SAMPLER:
                            b.kind==K::ShaderResource?D3D_SIT_TEXTURE:D3D_SIT_UAV_RWTYPED;
            slots.push_back({b.slot,1,type,true,b.constantVectors});++declarationSlots_;recovered=true;
        }
        if(recovered)++declarationPrograms_;
        metadata["declarationRecovered"]=recovered;
        // Instruction declarations provide register occupancy and CB vector
        // count. They cannot reconstruct named fields or authorize a new ABI.
        metadata["constantLayoutComplete"]=!recovered;
        for(UINT i=0;i<desc.ConstantBuffers;++i){auto cb=reflection->GetConstantBufferByIndex(i);D3D11_SHADER_BUFFER_DESC bd{};cb->GetDesc(&bd);
            JSON buffer={{"name",bd.Name},{"bytes",bd.Size},{"fields",JSON::array()}};
            for(UINT j=0;j<bd.Variables;++j){D3D11_SHADER_VARIABLE_DESC vd{};cb->GetVariableByIndex(j)->GetDesc(&vd);
                buffer["fields"].push_back({{"name",vd.Name},{"offset",vd.StartOffset},{"bytes",vd.Size},{"used",bool(vd.uFlags&D3D_SVF_USED)}});}
            metadata["constantBuffers"].push_back(std::move(buffer));
        }
        if(persistCommands_&&!known_.contains(hash)&&!archived&&!unknownSaved_.contains(hash)){
            if(codeBytes_+resident->size()>MaxCode)throw std::runtime_error("executed_unknown_code_capacity");
            std::ofstream out(directory_/"unknown-dxbc"/(hash+".dxbc"),std::ios::binary|std::ios::trunc);
            out.write(reinterpret_cast<const char*>(resident->data()),std::streamsize(resident->size()));
            if(!out)throw std::runtime_error("unknown_code_write");
            codeBytes_+=resident->size();unknownSaved_.insert(hash);
        }
        if(!Write(metadata))throw std::runtime_error("metadata_budget_or_write");
        programs_.insert(hash);slots_.emplace(hash,std::move(slots));return true;
    }
    template<class S> void Stage(JSON& state,const char* name,S* shader,unsigned stage,bool declarationsOnly=false) {
        if(!shader){state[name]=nullptr;return;}
        Identity id{};UINT size=sizeof(id);
        if(FAILED(shader->GetPrivateData(ShaderTag,&size,&id))||size!=sizeof(id)||id.version!=1||id.stage!=stage) {
            state[name]={{"identity","unobserved_creation"}};++unknownBound_;return;
        }
        const auto hash=afw_compact_shader::Hex(id.code);state[name]={{"sha256",hash}};
        if(!Program(id)){state[name]["metadataUnavailable"]=true;++unavailable_;return;}
        const auto found=slots_.find(hash);if(found==slots_.end())throw std::runtime_error("shader_metadata_missing");
        JSON bindings=JSON::array();
        for(const auto& binding:found->second) for(UINT i=0;i<binding.count;++i) {
            const UINT slot=binding.slot+i;JSON row={{"slot",slot},{"type",binding.declarationOnly?JSON(nullptr):JSON(binding.type)}};
            if(binding.declarationOnly){row["source"]="executable_declaration";row["constantVectors"]=binding.vectors;
                row["bindingClass"]=binding.type==D3D_SIT_CBUFFER?"constant_buffer":binding.type==D3D_SIT_SAMPLER?"sampler":
                    binding.type==D3D_SIT_TEXTURE?"shader_resource":"unordered_access";}
            if(declarationsOnly){bindings.push_back(std::move(row));continue;}
            if(binding.type==D3D_SIT_CBUFFER){
                Ptr<ID3D11Buffer> buffer;UINT first=0,count=4096;
                if(context1_){
                    if(stage==0)context1_->VSGetConstantBuffers1(slot,1,&buffer,&first,&count);
                    if(stage==1)context1_->PSGetConstantBuffers1(slot,1,&buffer,&first,&count);
                    if(stage==2)context1_->CSGetConstantBuffers1(slot,1,&buffer,&first,&count);
                    if(stage==3)context1_->GSGetConstantBuffers1(slot,1,&buffer,&first,&count);
                    if(stage==4)context1_->HSGetConstantBuffers1(slot,1,&buffer,&first,&count);
                    if(stage==5)context1_->DSGetConstantBuffers1(slot,1,&buffer,&first,&count);
                }else{
                    if(stage==0)context_->VSGetConstantBuffers(slot,1,&buffer);
                    if(stage==1)context_->PSGetConstantBuffers(slot,1,&buffer);
                    if(stage==2)context_->CSGetConstantBuffers(slot,1,&buffer);
                    if(stage==3)context_->GSGetConstantBuffers(slot,1,&buffer);
                    if(stage==4)context_->HSGetConstantBuffers(slot,1,&buffer);
                    if(stage==5)context_->DSGetConstantBuffers(slot,1,&buffer);
                }
                row["resource"]=Resource(buffer.Get());row["firstConstant"]=first;row["constantCount"]=count;
                const bool geometry=sampleGeometry_&&binding.namedGeometry;
                const bool instanceParameters=sampleGeometry_&&binding.namedInstanceParameters;
                const bool pixelParameters=stage==1&&sampleGeometry_&&pixelSnapshotPrograms_.contains(hash);
                row["cpuContents"]=CPUContents(row["resource"].get<uint64_t>(),binding.namedGlobal,geometry,instanceParameters,pixelParameters);
                if(pixelParameters)row["cpuSnapshotScope"]="selected_pixel_parameters";
                if(instanceParameters)row["cpuSnapshotScope"]="reflected_instanced_parameters";
                if(geometry)row["cpuSnapshotScope"]="reflected_instanced_geometry";
                if(binding.namedGlobal)row["cpuSnapshotScope"]="reflected_global";
            }else if(binding.type==D3D_SIT_TEXTURE||binding.type==D3D_SIT_TBUFFER||binding.type==D3D_SIT_STRUCTURED||binding.type==D3D_SIT_BYTEADDRESS){
                Ptr<ID3D11ShaderResourceView> view;
                if(stage==0)context_->VSGetShaderResources(slot,1,&view);
                if(stage==1)context_->PSGetShaderResources(slot,1,&view);
                if(stage==2)context_->CSGetShaderResources(slot,1,&view);
                if(stage==3)context_->GSGetShaderResources(slot,1,&view);
                if(stage==4)context_->HSGetShaderResources(slot,1,&view);
                if(stage==5)context_->DSGetShaderResources(slot,1,&view);
                row["view"]=View(view.Get());
            }else if(binding.type==D3D_SIT_UAV_RWTYPED||binding.type==D3D_SIT_UAV_RWSTRUCTURED||
                     binding.type==D3D_SIT_UAV_RWBYTEADDRESS||binding.type==D3D_SIT_UAV_APPEND_STRUCTURED||
                     binding.type==D3D_SIT_UAV_CONSUME_STRUCTURED||binding.type==D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER){
                Ptr<ID3D11UnorderedAccessView> view;
                if(stage==2)context_->CSGetUnorderedAccessViews(slot,1,&view);
                else if(stage==1)context_->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,slot,1,&view);
                else row["unobservedBinding"]=true;
                row["view"]=View(view.Get());
            }
            bindings.push_back(std::move(row));
        }
        state[name]["bindings"]=std::move(bindings);
    }
    bool BeginCommand(ID3D11DeviceContext* context,Frame frame) {
        if(!running_||!Active())return false;
        ++attempts_;
        if(!context||context_.Get()!=context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE){++foreign_;return false;}
        // Loading and gameplay may issue work on different threads. Observe the
        // original caller on the SAME immediate context, serialized by this
        // capture's mutex; never query the context from a background sampler.
        // The last caller is only a hint for geometry-entry re-learning. It is
        // not permission to silently discard work from the next render phase.
        const auto thread=GetCurrentThreadId();
        if(owner_&&owner_!=thread)++threadChanges_;
        owner_=thread;
        if(frame.reduction){Stop("non_native_render_policy");return false;}
        if(!haveFrame_||frame_.engine!=frame.engine||frame_.phase!=frame.phase){
            if(!haveFrame_||frame_.phase!=frame.phase){
                haveVisibleProbe_=false;visibleProbeStreak_=0;lastProbeVisible_=false;
            }
            if(haveFrame_&&selected_){
                if(persistCommands_)afw_native_mirror::replay.End(context);
                {afw_compact_trial::ProducerReadAudit::Scope scope(producerReadAudit_,context,persistCommands_);
                    afw_compact_trial::trial.End(context);}
                if(persistCommands_&&producerReadAudit_.Enabled())Write({{"event","producer_boundary_access"},{"boundary","end"},
                    {"frame",frame_.engine},{"phase",frame_.phase},{"producerAccess",producerReadAudit_.Report([&](ID3D11Resource* r){return Resource(r);})}});
                if(gpuReplayPending_){
                    afw_gpu_replay::active=nullptr;
                    afw_native_mirror::Guard protect;
                    auto outputs=gpuReplayProducer_?afw_compact_trial::trial.GPUReplayOutputs(context):std::vector<ID3D11Texture2D*>{gpuNativeOutput_.Get()};
                    auto result=gpuReplay_.Finish(outputs,9);result["frame"]=frame_.engine;result["event"]="gpu_work_replay";
                    std::ofstream report(directory_/"gpu-work-replay.jsonl",std::ios::app);report<<result.dump()<<'\n';
                    gpuReplayPending_=false;gpuNativeOutput_.Reset();
                }
                if(!persistCommands_){
                    if(!continuation_.End(frame_.engine))throw std::runtime_error("producer_continuation_close");
                    WriteRecord({{"event","producer_frame_end"},{"frame",frame_.engine},{"phase",frame_.phase},
                        {"commands",frameCommands_},{"resourceOperations",frameOperations_},{"commandCapture",false},
                        {"cpuSnapshotBytes",cpuBytes_-startCPUBytes_},{"cpuSnapshotHashes",cpuSnapshotHashes_-startCPUHashes_},
                        {"stateSnapshotHashes",stateSnapshotHashes_-startStateHashes_},{"stateSnapshots",states_.size()-startStates_},
                        {"commandSnapshots",commands_-startCommandSnapshots_},
                        {"producerStateEntries",producerState_.Entries()},{"producerStateBuilds",producerState_.Builds()},
                        {"producerStateHits",producerState_.Hits()},{"producerStateEvictions",producerState_.Evictions()}});
                }else Write({{"event","frame_end"},{"frame",frame_.engine},{"phase",frame_.phase},{"commands",frameCommands_},{"resourceOperations",frameOperations_}});
                stream_.flush();
                if(persistCommands_&&sampler_.Enough()&&continuation_.Limit()&&!continuation_.Armed()){
                    if(frame_.phase!=Phase::World||!continuation_.Arm(frame_.engine))throw std::runtime_error("producer_continuation_anchor");
                }
            }
            if(sampler_.Enough()){
                if(!continuation_.Pending()){Stop("complete");return false;}
                if(!continuation_.Begin(frame.engine,unsigned(frame.phase))){Stop("producer_continuation_interrupted");return false;}
                persistCommands_=false;
            }
            const auto previousTrigger=sampler_.TriggerState();
            frame_=frame;haveFrame_=true;frameCommands_=frameOperations_=0;
            selected_=!persistCommands_||sampler_.Update(frame);
            startCPUBytes_=cpuBytes_;startCPUHashes_=cpuSnapshotHashes_;startStateHashes_=stateSnapshotHashes_;
            startStates_=states_.size();startCommandSnapshots_=commands_;
            if(previousTrigger!=sampler_.TriggerState())
                Write({{"event","capture_trigger"},{"frame",frame.engine},{"phase",frame.phase},{"state",sampler_.TriggerState()}});
            if(selected_){
                Write({{"event","frame_begin"},{"frame",frame.engine},{"control",frame.control},{"phase",frame.phase},{"thread",owner_.load()}});
                if(!persistCommands_)WriteRecord({{"event","producer_frame_begin"},{"frame",frame.engine},
                    {"control",frame.control},{"phase",frame.phase},{"commandCapture",false},{"cpuSnapshotPersistence",false}});
                if(targetOwnership_){
                    if(!rendererProvider_||!nativeTargets_.Refresh(context,rendererProvider_())){Stop("native_target_witness_unavailable");return false;}
                    JSON targets=JSON::array();
                    for(const auto& slot:nativeTargets_.Slots())targets.push_back({{"kind",unsigned(slot.kind)},{"target",slot.id},
                        {"resource",Resource(slot.texture.Get())}});
                    if(persistCommands_)for(const auto& slot:nativeTargets_.Slots())producerReadAudit_.NativeResource(slot.texture.Get());
                    if(!Write({{"event","native_targets"},{"frame",frame.engine},{"phase",frame.phase},
                        {"generation",nativeTargets_.Generation()},{"slots",targets},{"ownershipSource","verified_native_renderer_slots"},
                        {"storageDomainInferred",false},{"compactAuthorized",false}})){Stop("target_metadata_write");return false;}
                }
                ID3D11Texture2D* final=nullptr;
                for(const auto& slot:nativeTargets_.Slots())if(slot.kind==afw_native_targets::Kind::Color&&slot.id==114)final=slot.texture.Get();
                if(!persistCommands_&&afw_compact_trial::trial.GPUWorkReplay()&&continuation_.Completed()<2){
                    gpuReplayProducer_=continuation_.Completed()==1;
                    if(!gpuReplay_.Begin(context,gpuReplayProducer_))throw std::runtime_error("gpu_replay_begin");
                    gpuNativeOutput_=final;gpuReplayPending_=true;afw_gpu_replay::active=&gpuReplay_;
                }
                if(persistCommands_)afw_native_mirror::replay.Begin(context,frame.engine,unsigned(frame.phase),final);
                {afw_compact_trial::ProducerReadAudit::Scope scope(producerReadAudit_,context,persistCommands_);
                    afw_compact_trial::trial.Begin(context,frame.engine,unsigned(frame.phase),nativeTargets_.Slots(),frame.control,!persistCommands_);}
                if(persistCommands_&&producerReadAudit_.Enabled())Write({{"event","producer_boundary_access"},{"boundary","begin"},
                    {"frame",frame.engine},{"phase",frame.phase},{"producerAccess",producerReadAudit_.Report([&](ID3D11Resource* r){return Resource(r);})}});
            }
        }
        if(!selected_)return false;
        if(commands_==MaxCommands||frameCommands_==MaxFrameCommands){Stop("command_capacity");return false;}
        return running_;
    }
    void Command(const JSON& executionState,JSON command) {
        if(persistCommands_)afw_native_mirror::replay.Command(context_.Get(),executionState,command);
        const bool audit=persistCommands_&&afw_compact_trial::trial.ReplacementAccessAudit();
        afw_compact_trial::ReplacementAccess access;
        std::map<ID3D11Resource*,afw_compact_trial::Trial::WriteStamp> before;
        if(audit){
            access=afw_compact_trial::ReplacementAccess::Inspect(context_.Get(),executionState,
                command.value("arguments",uint64_t(0))!=0,afw_native_mirror::QueryGuard::Blocked(context_.Get()));
            for(const auto& [r,_]:access.resources)before.emplace(r,afw_compact_trial::trial.CommandWriteStamp(r));
            producerReadAudit_.RegisterNativeState(context_.Get(),executionState,access);
        }
        try{afw_compact_trial::ProducerReadAudit::Scope scope(producerReadAudit_,context_.Get(),audit);
            afw_compact_trial::trial.Command(context_.Get(),executionState,command,[&](ID3D11Buffer* b){return cpuShadow_.Find(std::to_string(ResourceIdentity(b)));});}
        catch(...){commandReplaced_=afw_compact_trial::trial.LastCommandReplaced();throw;}
        commandReplaced_=afw_compact_trial::trial.LastCommandReplaced();
        if(audit){
            command["replacementAccess"]=access.Report([&](ID3D11Resource* r){return Resource(r);},
                [&](ID3D11Resource* r){return before.at(r);},[&](ID3D11Resource* r){return afw_compact_trial::trial.CommandWriteStamp(r);});
            command["replacementAccess"]["nativeCommandSuppressed"]=commandReplaced_;
            if(producerReadAudit_.Enabled())command["producerAccess"]=producerReadAudit_.Report([&](ID3D11Resource* r){return Resource(r);});
        }
        // The producer reads the live CPU shadow above. It never needs the
        // capture's hashes, state interning, snapshot files, or command log.
        if(!persistCommands_){++frameCommands_;++continuationCommands_;return;}
        auto state=executionState;
        // An upload/provenance change is command data, not a new binding state.
        // Keep every exact snapshot (including misses and write identity) on
        // its command while interning only stable binding/IA/output metadata.
        command["constantSamples"]=JSON::array();
        for(const char* stage:{"vs","ps","cs","gs","hs","ds"}){
            if(!state.contains(stage)||!state[stage].is_object()||!state[stage].contains("bindings"))continue;
            for(auto& binding:state[stage]["bindings"])if(binding.contains("cpuContents")){
                JSON sample={{"stage",stage},{"slot",binding["slot"]},{"resource",binding["resource"]},
                    {"firstConstant",binding["firstConstant"]},{"constantCount",binding["constantCount"]},
                    {"cpuContents",std::move(binding["cpuContents"])}};
                binding.erase("cpuContents");
                if(binding.contains("cpuSnapshotScope")){sample["cpuSnapshotScope"]=std::move(binding["cpuSnapshotScope"]);binding.erase("cpuSnapshotScope");}
                command["constantSamples"].push_back(std::move(sample));
            }
        }
        const auto text=state.dump();afw_compact_shader::Digest digest{};
        ++stateSnapshotHashes_;
        if(!afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(text.data()),text.size()},digest))throw std::runtime_error("state_hash");
        const auto key=afw_compact_shader::Hex(digest);auto found=states_.find(key);
        if(found==states_.end()){
            if(states_.size()==StateLimit())throw std::runtime_error("state_capacity");
            const auto index=uint32_t(states_.size()+1);state["event"]="state";state["id"]=index;
            if(!Write(state))throw std::runtime_error("metadata_budget_or_write");found=states_.emplace(key,index).first;
        }
        command["event"]="command";command["state"]=found->second;command["frame"]=frame_.engine;
        command["phase"]=frame_.phase;command["ordinal"]=++commands_;++frameCommands_;
        command["thread"]=GetCurrentThreadId();
        command["order"]=++order_;
        if(!Write(command))throw std::runtime_error("metadata_budget_or_write");
    }
public:
    explicit Capture(size_t pendingBytes=64*1024*1024,size_t pendingPrograms=8192):pending_(pendingBytes,pendingPrograms){}
    void Final(ID3D11DeviceContext* context,Frame frame,const char* stage,bool before)noexcept{
        if(afw_native_mirror::issuing||!Active()||before)return;
        std::lock_guard lock(mutex_);
        if(!running_||!selected_||!haveFrame_||context_.Get()!=context||frame_.engine!=frame.engine||frame_.phase!=frame.phase)return;
        try{
            if(!afw_compact_trial::trial.CanFinalize(frame.engine,stage,before))return;
            const auto query=afw_native_mirror::QueryGuard::Inspect(context);
            Ptr<ID3D11Predicate> predicate;BOOL predicateValue=FALSE;context->GetPredication(&predicate,&predicateValue);
            if(query.Blocked()||predicate){
                Write({{"event","finished_boundary_rejected"},{"frame",frame.engine},{"queryState",afw_native_mirror::QueryGuard::Describe(query)},
                    {"predicated",bool(predicate)}});Stop("finished_boundary_query_or_predication");return;
            }
            bool finished=false;
            {afw_compact_trial::ProducerReadAudit::Scope scope(producerReadAudit_,context,persistCommands_);
                finished=afw_compact_trial::trial.Final(context,frame.engine,stage,before,frame.control);}
            if(persistCommands_&&producerReadAudit_.Enabled())Write({{"event","producer_boundary_access"},{"boundary","final"},
                {"frame",frame.engine},{"phase",frame.phase},{"producerAccess",producerReadAudit_.Report([&](ID3D11Resource* r){return Resource(r);})}});
            if(finished)
                Write({{"event","finished_boundary"},{"frame",frame.engine},{"control",frame.control},{"renderBeginControl",frame_.control},{"phase",frame.phase},
                    {"stage",stage},{"before",false},{"sameNativeFrame",true},{"thread",GetCurrentThreadId()},
                    {"queryState",afw_native_mirror::QueryGuard::Describe(query)},{"predicated",false}});
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("finished_boundary_exception");}
    }
    bool PrepareSubmissionRoute(ID3D11DeviceContext* context,Frame frame,const afw_compact_trial::FinishedPairRoute::Fovs& fovs,
        int colorSpace,unsigned flags,afw_compact_trial::FinishedPairRoute& route)noexcept{
        if(!Active())return false;
        std::lock_guard lock(mutex_);
        try{
            if(!running_||!selected_||!haveFrame_||context_.Get()!=context||frame_.engine!=frame.engine||
                frame_.phase!=frame.phase||afw_compact_trial::trial.SubmissionControl()!=frame.control)
                throw std::runtime_error("submission_route_contract");
            {afw_compact_trial::ProducerReadAudit::Scope scope(producerReadAudit_,context,persistCommands_);
                if(!afw_compact_trial::trial.PrepareSubmissionRoute(context,frame.engine,frame.control,fovs,colorSpace,flags,route))
                    throw std::runtime_error("submission_route_contract");}
            if(persistCommands_&&producerReadAudit_.Enabled())Write({{"event","producer_boundary_access"},{"boundary","route"},
                {"frame",frame.engine},{"phase",frame.phase},{"producerAccess",producerReadAudit_.Report([&](ID3D11Resource* r){return Resource(r);})}});
            return true;
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("submission_route_exception");}return false;
    }
    bool Submission(ID3D11DeviceContext* context,Frame frame,UINT eye,ID3D11Texture2D* native,const D3D11_BOX& box,bool flip,bool before,int result,bool forwarded=false)noexcept{
        if(afw_native_mirror::issuing||!Active())return false;
        std::lock_guard lock(mutex_);
        if(!running_||!selected_||!afw_compact_trial::trial.ExpectsSubmission())return false;
        try{
            if(!haveFrame_||context_.Get()!=context||frame_.engine!=frame.engine||afw_compact_trial::trial.SubmissionControl()!=frame.control||frame_.phase!=frame.phase){
                Write({{"event","submission_identity_rejected"},{"before",before},{"eye",eye},
                    {"expectedFrame",frame_.engine},{"observedFrame",frame.engine},
                    {"renderBeginControl",frame_.control},{"completionControl",afw_compact_trial::trial.SubmissionControl()},{"observedControl",frame.control},
                    {"expectedPhase",frame_.phase},{"observedPhase",frame.phase},{"contextMatches",context_.Get()==context}});
                throw std::runtime_error("submission_capture_frame_mismatch");
            }
            if(before){const auto query=afw_native_mirror::QueryGuard::Inspect(context);
                Ptr<ID3D11Predicate> predicate;BOOL value=FALSE;context->GetPredication(&predicate,&value);
                if(query.Blocked()||predicate)throw std::runtime_error("submission_query_or_predication");
                Write({{"event","finished_pair_submit_guard"},{"frame",frame.engine},{"control",frame.control},{"eye",eye},
                    {"queryState",afw_native_mirror::QueryGuard::Describe(query)},{"predicated",false}});}
            bool submitted=false;
            {afw_compact_trial::ProducerReadAudit::Scope scope(producerReadAudit_,context,persistCommands_);
                producerReadAudit_.NativeResource(native);
                submitted=afw_compact_trial::trial.Submission(context,frame.engine,frame.control,eye,native,box,flip,before,result,forwarded);}
            if(persistCommands_&&producerReadAudit_.Enabled())Write({{"event","producer_boundary_access"},{"boundary",before?"submit_before":"submit_after"},
                {"frame",frame.engine},{"phase",frame.phase},{"eye",eye},{"producerAccess",producerReadAudit_.Report([&](ID3D11Resource* r){return Resource(r);})}});
            return submitted;
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("submission_exception");}return false;
    }
    bool Requested()const{return requested_.load(std::memory_order_acquire);}
    bool Active()const{return active_.load(std::memory_order_acquire);}
    bool OnOwnerThread()const{return owner_.load()==GetCurrentThreadId();}
    const auto& Directory()const{return directory_;}
    bool SetRendererProvider(void* (*provider)()){
        std::lock_guard lock(mutex_);if(active_||!provider)return false;rendererProvider_=provider;return true;
    }
    bool Initialize(const std::filesystem::path& game) {
        std::lock_guard lock(mutex_);if(Requested())return running_;
        std::error_code error;if(!std::filesystem::exists(game/Request,error)||error)return false;
        requested_=true;
        try{
            std::ifstream request(game/Request,std::ios::binary);std::string policy;std::getline(request,policy);
            if(!policy.empty()&&policy.back()=='\r')policy.pop_back();
            std::string trigger;std::getline(request,trigger);
            if(!trigger.empty()&&trigger.back()=='\r')trigger.pop_back();
            if(!trigger.empty()&&trigger!="world-menu-cycle-v1")throw std::runtime_error("capture_trigger_policy");
            if(!trigger.empty()&&!sampler_.RequireMenuCycle())throw std::runtime_error("capture_trigger_configuration");
            afw_resource_creation::enabled=policy=="native-allocation-ownership-v1"||policy=="native-allocation-ownership-v2";
            targetOwnership_=policy=="native-target-ownership-v1"||afw_resource_creation::enabled;
            if(targetOwnership_&&!sampler_.PairsOnly())throw std::runtime_error("target_sampler_configuration");
            directory_=afw_compact_shader::LongPath(game/"NativePipelineCapture"/(std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64())));
            std::filesystem::create_directories(directory_/"unknown-dxbc");
            std::filesystem::create_directories(directory_/"cpu-constants");
            std::ifstream manifest(game/"NativePipelineCapture.known.json",std::ios::binary);
            if(manifest){
                auto data=JSON::parse(manifest);
                if(data.value("schema",0)!=2)throw std::runtime_error("known_manifest_schema");
                known_=data.at("knownPrograms");archived_=data.at("bytecodeFiles");
                pixelSnapshotPrograms_=PixelSnapshotPrograms(data);
                if(!known_.is_object()||known_.size()>MaxPrograms||!archived_.is_object()||archived_.size()>32768)
                    throw std::runtime_error("known_manifest");
            }
            stream_.open(directory_/"execution.jsonl",std::ios::binary|std::ios::trunc);
            running_=bool(stream_);
            // Creation retention starts now, but issued-work observation must
            // wait for the context and every required subscriber. Existing draw
            // hooks can run while kDataLoaded is still installing that set.
            active_=false;
            if(!running_)return false;
            afw_native_mirror::replay.Initialize(game/"NativePipelineReplay.request",directory_/"routing-control.jsonl");
            afw_compact_trial::trial.Initialize(game/"CompactSceneProbe.request",directory_/"compact-scene.jsonl");
            producerReadAudit_.Enable(afw_compact_trial::trial.ProducerReadAuditRequested());
            if(!continuation_.Configure(afw_compact_trial::trial.ContinuationFrames()))throw std::runtime_error("producer_continuation_configuration");
            if(afw_compact_trial::trial.ColorFrameLimit()>2){
                const bool menu=afw_compact_trial::trial.ColorPhase()==4;
                if(!targetOwnership_||!sampler_.PairsOnly(menu?2:afw_compact_trial::trial.ColorFrameLimit(),menu?afw_compact_trial::trial.ColorFrameLimit():2))
                    throw std::runtime_error("capture_history_sequence_policy");
            }
            if(afw_native_mirror::replay.Requested()||afw_compact_trial::trial.Requested())sampler_.RequireVisible();
            return Write({{"event","header"},{"schema",6},{"pid",GetCurrentProcessId()},{"knownPrograms",known_.size()},
                {"pixelConstantShaders",pixelSnapshotPrograms_},
                {"nativeTargetOwnership",targetOwnership_},{"shortPhasePairs",targetOwnership_},
                {"worldFrameQuota",sampler_.WorldQuota()},
                {"menuFrameQuota",sampler_.MenuQuota()},
                {"producerContinuationLimit",continuation_.Limit()},
                {"captureTrigger",trigger.empty()?"automatic":trigger},
                {"allocationCreationWitness",bool(afw_resource_creation::enabled)},
                {"allocationCreationScope","render/depth/UAV and uninitialized default SRV textures; legacy and Device3 public entries"},
                {"constantSnapshotStorage","per_command_exact_samples; stable_binding_states"},
                {"archivedPrograms",archived_.size()},{"shaderDetails","only sampled bound programs"},
                {"rareStageCodeLimitBytes",8*1024*1024},{"rareStageProgramLimit",512},
                {"metadataLimitBytes",MetadataLimit()},{"unknownDXBCLimitBytes",MaxCode},{"stateLimit",StateLimit()},
                {"commandLimit",MaxCommands},{"frameCommandLimit",MaxFrameCommands},{"readOnlyRendering",!afw_native_mirror::replay.Requested()&&!afw_compact_trial::trial.Requested()},
                {"offscreenNativeSizeReplay",afw_native_mirror::replay.Requested()},
                {"offscreenCompactSceneTrial",afw_compact_trial::trial.Requested()},
                {"resourceAPIs",{"Map","Unmap","CopySubresourceRegion","CopyResource","UpdateSubresource","ResolveSubresource",
                    "GenerateMips","ClearRenderTargetView","ClearUnorderedAccessViewUint","ClearUnorderedAccessViewFloat","ClearDepthStencilView","ExecuteCommandList",
                    "CopySubresourceRegion1","UpdateSubresource1","DiscardResource","DiscardView","ClearView","DiscardView1"}},
                {"resourceAPIsNotObserved",{"command list bodies","immutable texture/geometry asset creation"}},
                {"cpuSnapshotScope","compute CBs, direct small raster draws, reflected named globals, reflected VS PerGeometry on direct instanced draws, CPU-written indirect args; bounded CPU shadows only"},
                {"cpuConstantLimitBytes",MaxCPUBytes},
                {"visibleFinalColorRequired",afw_native_mirror::replay.Requested()||afw_compact_trial::trial.Requested()},
                {"sampler",targetOwnership_?"bounded adjacent world/menu frames after offset 16; replay also requires two visible final-color exports":
                    "six frames per phase; world offsets 16/17,256/257,1024/1025; other phases 16/17,136/137,256/257"}});
        }catch(...){Stop("initialize_exception");return false;}
    }
    bool Attach(ID3D11DeviceContext* context) {
        std::lock_guard lock(mutex_);
        if(!running_||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||(context_&&context_.Get()!=context))return false;
        context_=context;context_.As(&context1_);Ptr<ID3D11Device> device;context->GetDevice(&device);
        uavSlots_=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:D3D11_PS_CS_UAV_REGISTER_COUNT;
        return Write({{"event","context"},{"constantBufferRanges",bool(context1_)},{"uavSlots",uavSlots_}});
    }
    void Shader(ID3D11DeviceChild* shader,const void* data,size_t size,unsigned stage) noexcept {
        if(afw_native_mirror::issuing){
            try{producerReadAudit_.Created(shader,data,size,stage);}catch(...){producerReadAudit_.Invalidate("producer_shader_creation_exception");}
            return;
        }
        if(!Requested()||!shader||!data||!size||stage>5)return;
        std::lock_guard lock(mutex_);if(!running_)return;
        try {
            if(size>afw_compact_shader::MaximumCodeBytes)throw std::runtime_error("shader_size");
            Identity id{};id.stage=stage;
            if(!afw_compact_shader::Hash({static_cast<const uint8_t*>(data),size},id.code))throw std::runtime_error("shader_hash");
            const auto hash=afw_compact_shader::Hex(id.code);++creations_;
            if(stage>=3&&!programs_.contains(hash)&&!archived_.contains(hash))
                rareStages_.Remember(hash,{static_cast<const uint8_t*>(data),size});
            if(!programs_.contains(hash)&&!archived_.contains(hash)&&
               !pending_.Remember(hash,{static_cast<const uint8_t*>(data),size}))++creationNotRetained_;
            if(FAILED(shader->SetPrivateData(ShaderTag,sizeof(id),&id)))throw std::runtime_error("shader_identity_tag");
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("shader_exception");}
    }
    void InitialBuffer(ID3D11Buffer* buffer,const D3D11_SUBRESOURCE_DATA* initial)noexcept{
        if(afw_native_mirror::issuing)return;
        if(!Requested()||!buffer||!initial||!initial->pSysMem)return;
        std::lock_guard lock(mutex_);if(!running_)return;
        try{CPUWrite(buffer,initial->pSysMem,ShadowableBytes(buffer),"CreateBuffer",{});}catch(...){Stop("initial_cpu_data_exception");}
    }
    void ResourceOperation(ID3D11DeviceContext* context,Frame frame,const afw_native_resource::Operation& op)noexcept{
        if(afw_native_mirror::issuing)return;
        if(!Active())return;
        std::lock_guard lock(mutex_);if(!running_||!context||context_.Get()!=context)return;
        try{
            using K=afw_native_resource::Kind;
            const auto bytes=op.subresource==0?ShadowableBytes(op.destination):0;
            if(op.kind==K::Map&&bytes&&SUCCEEDED(op.result)&&op.data&&
               (op.map==D3D11_MAP_WRITE||op.map==D3D11_MAP_READ_WRITE||op.map==D3D11_MAP_WRITE_DISCARD||op.map==D3D11_MAP_WRITE_NO_OVERWRITE)){
                if(mappings_.size()>=512)throw std::runtime_error("cpu_mapping_capacity");
                const auto id=ResourceIdentity(op.destination);InvalidateCPU(op.destination);mappings_[id]={op.data,bytes,op.map};
            }else if(op.kind==K::Unmap&&bytes){
                const auto id=ResourceIdentity(op.destination);auto mapped=mappings_.find(id);
                if(mapped!=mappings_.end()){
                    // CPU address remains valid until the observer returns and
                    // its saved original Unmap runs. READ-only mappings never
                    // enter this path; no GPU readback is requested.
                    CPUWrite(op.destination,mapped->second.data,mapped->second.bytes,"Map/Unmap",frame);mappings_.erase(mapped);
                }
            }else if((op.kind==K::Update||op.kind==K::Update1)&&bytes){
                InvalidateCPU(op.destination);
                // Partial buffer updates need a valid-range model. Keep them
                // explicit/incomplete rather than inventing whole CB bytes.
                if(!op.box&&op.data)CPUWrite(op.destination,op.data,bytes,op.kind==K::Update?"UpdateSubresource":"UpdateSubresource1",frame);
            }else if(op.kind==K::Copy||op.kind==K::CopyRegion||op.kind==K::CopyRegion1||op.kind==K::Resolve||op.kind==K::DiscardResource)InvalidateCPU(op.destination);
            else if(op.kind==K::ClearFloat||op.kind==K::ClearUint||op.kind==K::ClearView||op.kind==K::DiscardView||op.kind==K::DiscardView1){
                Ptr<ID3D11Resource> resource;if(op.view){op.view->GetResource(&resource);InvalidateCPU(resource.Get());}
            }else if(op.kind==K::CommandList){cpuShadow_.Clear();cpuProvenance_.clear();}
            const bool selected=BeginCommand(context,frame);
            // Probe only an actual final-color export on its owning thread.
            // No metadata/full-frame capture budget is spent waiting for fade.
            if(running_&&sampler_.NeedsVisible(frame.phase)&&op.source&&op.sourceSubresource==0&&
                (op.kind==K::Copy||op.kind==K::CopyRegion||op.kind==K::CopyRegion1)&&
                (!haveVisibleProbe_||visibleProbePhase_!=frame.phase||
                    uint32_t(frame.engine-visibleProbeFrame_)>=(lastProbeVisible_?1u:8u))){
                ID3D11Texture2D* final=nullptr;D3D11_TEXTURE2D_DESC descriptor{};
                if(rendererProvider_&&afw_native_targets::Borrow(rendererProvider_(),afw_native_targets::Kind::Color,114,final,descriptor)&&final==op.source){
                    afw_native_mirror::Guard guard;
                    auto probe=afw_native_mirror::ImageComparison::VisibleProbe(context,final);
                    if(visibleProbePhase_!=frame.phase)visibleProbeStreak_=0;
                    haveVisibleProbe_=true;visibleProbePhase_=frame.phase;visibleProbeFrame_=frame.engine;
                    lastProbeVisible_=probe.value("visible",false);
                    visibleProbeStreak_=lastProbeVisible_?visibleProbeStreak_+1:0;
                    if(visibleProbeStreak_>=2){sampler_.Visible(frame.phase);
                        Write({{"event","visible_capture_ready"},{"phase",frame.phase},{"frame",frame.engine},{"probe",probe}});}
                }
            }
            if(!selected)return;
            if(resourceOperations_==MaxResourceOperations||frameOperations_==MaxFrameOperations)throw std::runtime_error("resource_operation_capacity");
            if(persistCommands_)afw_native_mirror::replay.Operation(context,op);
            const bool producerAudit=persistCommands_&&producerReadAudit_.Enabled()&&afw_compact_trial::trial.ReplacementAccessAudit();
            Ptr<ID3D11Resource> destination=op.destination;if(op.view)op.view->GetResource(&destination);
            const auto transferBefore=producerAudit?afw_compact_trial::trial.TransferRevision(destination.Get()):0;
            if(producerAudit){producerReadAudit_.NativeResource(op.source);producerReadAudit_.NativeResource(destination.Get());}
            {afw_compact_trial::ProducerReadAudit::Scope scope(producerReadAudit_,context,producerAudit);afw_compact_trial::trial.Operation(context,op);}
            if(!persistCommands_){++frameOperations_;++continuationOperations_;return;}
            static constexpr std::array<const char*,18> names{"Map","Unmap","CopySubresourceRegion","CopyResource","UpdateSubresource",
                "ResolveSubresource","GenerateMips","ClearRenderTargetView","ClearUnorderedAccessViewUint","ClearUnorderedAccessViewFloat","ClearDepthStencilView","ExecuteCommandList",
                "CopySubresourceRegion1","UpdateSubresource1","DiscardResource","DiscardView","ClearView","DiscardView1"};
            JSON row={{"event","resource_operation"},{"operation",names.at(unsigned(op.kind))},{"frame",frame_.engine},{"phase",frame_.phase},
                {"order",++order_},{"thread",GetCurrentThreadId()},{"destination",Resource(op.destination)},{"source",Resource(op.source)},
                {"subresource",op.subresource},{"sourceSubresource",op.sourceSubresource},{"xyz",{op.x,op.y,op.z}},
                {"flags",op.flags},{"format",op.format}};
            if(producerAudit){row["producerAccess"]=producerReadAudit_.Report([&](ID3D11Resource* r){return Resource(r);});
                row["privateTransfer"]={{"sourceRevision",afw_compact_trial::trial.TransferRevision(op.source)},
                    {"destinationBefore",transferBefore},{"destinationAfter",afw_compact_trial::trial.TransferRevision(destination.Get())}};}
            row["box"]=op.box?JSON({op.box->left,op.box->top,op.box->front,op.box->right,op.box->bottom,op.box->back}):JSON(nullptr);
            if(op.kind==K::Map){row["mapType"]=op.map;row["result"]=op.result;row["rowPitch"]=op.rowPitch;row["depthPitch"]=op.depthPitch;}
            if(op.kind==K::CommandList)row["commandListBodyObserved"]=false;
            if(op.kind==K::Update||op.kind==K::Update1){row["rowPitch"]=op.rowPitch;row["depthPitch"]=op.depthPitch;row["cpuBytesObserved"]=bool(bytes&&!op.box&&op.data);}
            if(op.view){
                if(op.kind==K::Mips)row["view"]=View(static_cast<ID3D11ShaderResourceView*>(op.view));
                if(op.kind==K::ClearColor)row["view"]=View(static_cast<ID3D11RenderTargetView*>(op.view));
                if(op.kind==K::ClearFloat||op.kind==K::ClearUint)row["view"]=View(static_cast<ID3D11UnorderedAccessView*>(op.view));
                if(op.kind==K::ClearDepth)row["view"]=View(static_cast<ID3D11DepthStencilView*>(op.view));
                if(op.kind==K::ClearView||op.kind==K::DiscardView||op.kind==K::DiscardView1)row["view"]=AnyView(op.view);
            }
            if(op.kind==K::ClearView||op.kind==K::DiscardView1){
                if(op.rectangleCount>256||(!op.rectangles&&op.rectangleCount))throw std::runtime_error("view_rectangle_capacity");
                row["rectangles"]=JSON::array();
                for(UINT i=0;i<op.rectangleCount;++i){const auto& r=op.rectangles[i];row["rectangles"].push_back({r.left,r.top,r.right,r.bottom});}
            }
            if(op.data&&(op.kind==K::ClearColor||op.kind==K::ClearFloat||op.kind==K::ClearView)){
                const auto p=static_cast<const float*>(op.data);row["values"]={p[0],p[1],p[2],p[3]};
            }else if(op.data&&op.kind==K::ClearUint){const auto p=static_cast<const UINT*>(op.data);row["values"]={p[0],p[1],p[2],p[3]};}
            else if(op.data&&op.kind==K::ClearDepth)row["depth"]=*static_cast<const float*>(op.data);
            ++resourceOperations_;++frameOperations_;if(!Write(row))throw std::runtime_error("metadata_budget_or_write");
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("resource_operation_exception");}
    }
    void Draw(ID3D11DeviceContext* context,Frame frame,JSON command,const char* boundary=nullptr,ID3D11Buffer* arguments=nullptr) noexcept {
        if(afw_native_mirror::issuing)return;
        if(!Requested())return;
        std::lock_guard lock(mutex_);
        try {
            if(running_&&context==context_.Get())InvalidateGPUWrites(context,false);
            if(!BeginCommand(context,frame))return;
            sampleConstants_=!arguments&&command.value("count",UINT_MAX)<=6&&command.value("instances",0u)<=1;
            sampleGeometry_=!arguments&&command.value("instances",0u)>1;
            if(!persistCommands_){
                const auto& state=producerState_.Get(context,false,[&](JSON& s,const char* n,ID3D11DeviceChild* p,UINT stage){Stage(s,n,p,stage,true);});
                command["arguments"]=ResourceIdentity(arguments);Command(state,std::move(command));return;
            }
            JSON state={{"kind","raster"},{"boundary",boundary?JSON(boundary):JSON(nullptr)}};
            Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;context->VSGetShader(&vs,nullptr,nullptr);context->PSGetShader(&ps,nullptr,nullptr);
            Stage(state,"vs",vs.Get(),0);Stage(state,"ps",ps.Get(),1);
            Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
            context->GSGetShader(&gs,nullptr,nullptr);context->HSGetShader(&hs,nullptr,nullptr);context->DSGetShader(&ds,nullptr,nullptr);
            Stage(state,"gs",gs.Get(),3);Stage(state,"hs",hs.Get(),4);Stage(state,"ds",ds.Get(),5);
            state["unobservedExtraStages"]={gs&&state["gs"].contains("identity"),hs&&state["hs"].contains("identity"),ds&&state["ds"].contains("identity")};
            std::array<ID3D11RenderTargetView*,8> raw{};Ptr<ID3D11DepthStencilView> depth;
            context->OMGetRenderTargets(UINT(raw.size()),raw.data(),&depth);state["outputs"]=JSON::array();
            std::array<Ptr<ID3D11RenderTargetView>,8> colors;for(size_t i=0;i<raw.size();++i)colors[i].Attach(raw[i]);
            for(auto& color:colors)state["outputs"].push_back(View(color.Get()));state["depth"]=View(depth.Get());
            Ptr<ID3D11DepthStencilState> depthState;context->OMGetDepthStencilState(&depthState,nullptr);
            D3D11_DEPTH_STENCIL_DESC dd{};
            if(depthState)depthState->GetDesc(&dd);else{
                dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;dd.DepthFunc=D3D11_COMPARISON_LESS;
            }
            state["depthStencil"]={{"depthEnabled",bool(dd.DepthEnable)},{"depthWriteMask",unsigned(dd.DepthWriteMask)},
                {"depthFunction",unsigned(dd.DepthFunc)},{"stencilEnabled",bool(dd.StencilEnable)},
                {"stencilWriteMask",unsigned(dd.StencilWriteMask)},
                {"frontOperations",{unsigned(dd.FrontFace.StencilFailOp),unsigned(dd.FrontFace.StencilDepthFailOp),unsigned(dd.FrontFace.StencilPassOp)}},
                {"backOperations",{unsigned(dd.BackFace.StencilFailOp),unsigned(dd.BackFace.StencilDepthFailOp),unsigned(dd.BackFace.StencilPassOp)}}};
            UINT count=16;std::array<D3D11_VIEWPORT,16> viewports{};context->RSGetViewports(&count,viewports.data());state["viewports"]=JSON::array();
            for(UINT i=0;i<count;++i){const auto& v=viewports[i];state["viewports"].push_back({v.TopLeftX,v.TopLeftY,v.Width,v.Height,v.MinDepth,v.MaxDepth});}
            count=16;std::array<D3D11_RECT,16> scissors{};context->RSGetScissorRects(&count,scissors.data());state["scissors"]=JSON::array();
            for(UINT i=0;i<count;++i){const auto& r=scissors[i];state["scissors"].push_back({r.left,r.top,r.right,r.bottom});}
            Ptr<ID3D11RasterizerState> raster;context->RSGetState(&raster);
            D3D11_RASTERIZER_DESC rasterDesc{};if(raster)raster->GetDesc(&rasterDesc);
            state["scissorEnabled"]=bool(rasterDesc.ScissorEnable);
            D3D11_PRIMITIVE_TOPOLOGY topology{};context->IAGetPrimitiveTopology(&topology);state["topology"]=topology;
            Ptr<ID3D11InputLayout> layout;context->IAGetInputLayout(&layout);
            JSON ia={{"layoutBound",bool(layout)},{"layoutAvailable",!layout},{"elements",JSON::array()},{"vertexBuffers",JSON::array()}};
            if(layout){UINT bytes=0;
                if(SUCCEEDED(layout->GetPrivateData(afw_ui_capture::Layout,&bytes,nullptr))&&bytes&&bytes<=32*sizeof(afw_ui_capture::Element)&&bytes%sizeof(afw_ui_capture::Element)==0){
                    std::array<afw_ui_capture::Element,32> elements{};const auto expected=bytes;
                    if(SUCCEEDED(layout->GetPrivateData(afw_ui_capture::Layout,&bytes,elements.data()))&&bytes==expected){
                        ia["layoutAvailable"]=true;++layoutSnapshots_;
                        for(UINT i=0;i<bytes/sizeof(afw_ui_capture::Element);++i){const auto& e=elements[i];
                            if(!memchr(e.semantic,0,sizeof(e.semantic)))throw std::runtime_error("layout_semantic_not_terminated");
                            ia["elements"].push_back({{"semantic",e.semantic},{"index",e.index},{"format",e.format},{"slot",e.slot},
                                {"offset",e.offset},{"classification",e.classification},{"step",e.step}});}
                    }
                }
                if(!ia["layoutAvailable"].get<bool>()){++layoutMissing_;ia["reason"]="creation_descriptor_not_observed";}
            }
            std::array<ID3D11Buffer*,32> vertices{};std::array<UINT,32> strides{},offsets{};
            context->IAGetVertexBuffers(0,UINT(vertices.size()),vertices.data(),strides.data(),offsets.data());
            std::array<Ptr<ID3D11Buffer>,32> vertexOwners;for(UINT i=0;i<vertices.size();++i)vertexOwners[i].Attach(vertices[i]);
            for(UINT i=0;i<vertices.size();++i)if(vertexOwners[i])
                ia["vertexBuffers"].push_back({{"slot",i},{"resource",Resource(vertexOwners[i].Get())},{"stride",strides[i]},{"offset",offsets[i]}});
            Ptr<ID3D11Buffer> index;DXGI_FORMAT format{};UINT offset=0;context->IAGetIndexBuffer(&index,&format,&offset);
            ia["indexBuffer"]={{"resource",Resource(index.Get())},{"format",format},{"offset",offset}};state["inputAssembler"]=std::move(ia);
            command["arguments"]=Resource(arguments);
            Command(std::move(state),std::move(command));
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("draw_exception");}
    }
    bool Dispatch(ID3D11DeviceContext* context,Frame frame,bool indirect,UINT x,UINT y,UINT z,
                  ID3D11Buffer* arguments=nullptr,UINT offset=0,const char* boundary=nullptr) noexcept {
        if(afw_native_mirror::issuing)return false;
        if(!Requested())return false;
        std::lock_guard lock(mutex_);
        commandReplaced_=false;
        try {
            if(running_&&context==context_.Get())InvalidateGPUWrites(context,true);
            if(!BeginCommand(context,frame))return false;
            sampleConstants_=true;
            sampleGeometry_=false;
            if(!persistCommands_){
                const auto& state=producerState_.Get(context,true,[&](JSON& s,const char* n,ID3D11DeviceChild* p,UINT stage){Stage(s,n,p,stage,true);});
                Command(state,{{"kind",indirect?"DispatchIndirect":"Dispatch"},{"groups",{x,y,z}},{"offset",offset},{"arguments",ResourceIdentity(arguments)}});return commandReplaced_;
            }
            JSON state={{"kind","compute"},{"boundary",boundary?JSON(boundary):JSON(nullptr)}};
            Ptr<ID3D11ComputeShader> cs;context->CSGetShader(&cs,nullptr,nullptr);Stage(state,"cs",cs.Get(),2);
            JSON command={{"kind",indirect?"DispatchIndirect":"Dispatch"},{"groups",{x,y,z}},{"offset",offset},
                {"arguments",Resource(arguments)}};
            if(arguments)command["cpuArguments"]=CPUContents(command["arguments"].get<uint64_t>());
            Command(std::move(state),std::move(command));
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("dispatch_exception");}
        return commandReplaced_;
    }
    bool Health(bool compute,bool draws,JSON details,bool start=false) noexcept {
        if(!Requested())return false;std::lock_guard lock(mutex_);if(!running_)return false;
        try{if(start)details["install"]=true;
            details["event"]="hook_health";details["compute"]=compute;details["draws"]=draws;
            details["captureThread"]=owner_.load();details["callingThread"]=GetCurrentThreadId();
            details["phaseFrames"]=sampler_.Counts();details["commandAttempts"]=attempts_;
            details["foreignContexts"]=foreign_;details["threadChanges"]=threadChanges_;
            details["contextAttached"]=bool(context_);details["startingObservation"]=start;
            if(!Write(details)||!compute||!draws||(start&&!context_)||
               (details.contains("resources")&&!details["resources"].get<bool>()))Stop("observer_coverage_failure");
            else if(details.contains("frame")){
                const auto frame=details["frame"].get<uint32_t>();
                if(!checkpoint_||uint32_t(frame-checkpointFrame_)>=300){stream_.flush();checkpoint_=true;checkpointFrame_=frame;}
            }
            if(start&&running_)active_.store(true,std::memory_order_release);
        }catch(...){Stop("health_exception");}
        return Active();
    }
    // Publish only after attachment and all public observers/boundaries succeed.
    // An installation failure still terminates evidence; elapsed time never
    // activates the census. Initial code/CPU data can be retained while pending.
    bool Start(bool compute,bool draws,JSON details) noexcept {
        return Health(compute,draws,std::move(details),true);
    }
    void Finish(const char* reason="complete") {std::lock_guard lock(mutex_);if(running_)Stop(reason);}
};
inline Capture capture;
}
