#pragma once
#include "AFWCompactSceneInputs.h"
#include "AFWNativeResourceObserver.h"
#include "AFWCompactRasterPhaseStore.h"
#include "AFWCompactNativeRaster.h"
#include "AFWCompactFullscreenPass.h"
#include "AFWCompactPostContracts.h"
#include "AFWCompactVolumetricHistory.h"
#include "AFWCompactBloom.h"
#include "AFWCompactReflectionSampling.h"
#include "AFWCompactAlphaHistory.h"
#include "AFWCompactExposureHistory.h"
#include "AFWCompactWaterHistory.h"
#include "AFWCompactWaterInputs.h"
#include "AFWCompactWaterCoverage.h"
#include "AFWCompactWaterBlendCoverage.h"
#include "AFWCompactWaterOutput.h"
#include "AFWCompactInactiveInputs.h"
#include "AFWCompactDrawBindings.h"
#include "AFWCompactSeedAudit.h"
#include "AFWDepthOnlyProgram.h"
#include "AFWNativeWaterRaster.h"
#include "AFWNativeWaterControl.h"
#include "AFWNativeGaussian.h"
#include "AFWNativeVolumetricBlur.h"
#include "AFWNativeRasterStateAudit.h"
#include "AFWNativeScreenAudit.h"
#include "AFWFinishedFrameOutput.h"
#include "AFWFinishedWaterEvidence.h"
#include "AFWFinishedWaterSource.h"

namespace afw_compact_trial {
inline bool ReflectionDrawContract(ID3D11DeviceContext*,const Rules&,std::span<const afw_native_targets::Slot>,const PostContract&,const UploadReader&,JSON&);
// Current bound upload, including a D3D11.1 subrange. Nothing is read back or
// inferred from a previously bound buffer of the same size.
inline bool SharedUpload(ID3D11DeviceContext* c,afw_compact_shader::Stage stage,const Program& program,
    const UploadReader& reader,afw_compact_shared::Upload& out){
    Ptr<ID3D11ShaderReflection> reflection;
    if(!afw_compact_shader::Reflection(program.original,stage,reflection))return false;
    D3D11_SHADER_INPUT_BIND_DESC binding{};
    if(FAILED(reflection->GetResourceBindingDescByName("SharedData::SharedData",&binding)))return true;
    D3D11_SHADER_VARIABLE_DESC field{};
    if(FAILED(reflection->GetConstantBufferByName(binding.Name)->GetVariableByName("SharedData::BufferDim")->GetDesc(&field)))return false;
    if(!(field.uFlags&D3D_SVF_USED))return true;
    Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));ID3D11Buffer* buffer=nullptr;UINT first=0,count=4096;
    if(stage==afw_compact_shader::Stage::Compute){if(c1)c1->CSGetConstantBuffers1(binding.BindPoint,1,&buffer,&first,&count);else c->CSGetConstantBuffers(binding.BindPoint,1,&buffer);}
    else if(stage==afw_compact_shader::Stage::Pixel){if(c1)c1->PSGetConstantBuffers1(binding.BindPoint,1,&buffer,&first,&count);else c->PSGetConstantBuffers(binding.BindPoint,1,&buffer);}
    else{if(c1)c1->VSGetConstantBuffers1(binding.BindPoint,1,&buffer,&first,&count);else c->VSGetConstantBuffers(binding.BindPoint,1,&buffer);}
    Ptr<ID3D11Buffer> owner;owner.Attach(buffer);if(!buffer)return false;
    const auto bytes=reader(buffer);if(!bytes)return false;out={buffer,first,count,*bytes};return true;
}
inline bool SharedUpload(ID3D11DeviceContext* c,bool pixel,const Program& program,const UploadReader& reader,afw_compact_shared::Upload& out){
    return SharedUpload(c,pixel?afw_compact_shader::Stage::Pixel:afw_compact_shader::Stage::Vertex,program,reader,out);
}
inline bool HDRDrawContract(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,
    const PostContract& post,const UploadReader& reader){
    if(!rules.hdrReduction)return false;
    Ptr<ID3D11ShaderResourceView> srv;c->PSGetShaderResources(0,1,&srv);
    Ptr<ID3D11RenderTargetView> rtv;Ptr<ID3D11DepthStencilView> dsv;c->OMGetRenderTargets(1,&rtv,&dsv);
    auto src=Texture(srv.Get()),dst=Texture(rtv.Get());if(!src||!dst||dsv)return false;
    auto id=[&](ID3D11Texture2D* t){UINT result=UINT_MAX;for(const auto& s:slots)if(s.kind==afw_native_targets::Kind::Color&&s.texture.Get()==t){
        if(result!=UINT_MAX)return UINT_MAX;result=s.id;}return result;};
    if(!HDRLink(post.name,id(src.Get()),id(dst.Get())))return false;
    afw_compact_resources::Allocation a,b;if(!rules.Resolve(slots,src.Get(),a,true)||!rules.Resolve(slots,dst.Get(),b,true))return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};srv->GetDesc(&vd);
    if(vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||vd.Texture2D.MostDetailedMip||vd.Texture2D.MipLevels!=1)return false;
    Ptr<ID3D11SamplerState> sampler;c->PSGetSamplers(0,1,&sampler);if(!sampler)return false;
    D3D11_SAMPLER_DESC sd{};sampler->GetDesc(&sd);
    // Point/linear min/mag/mip combinations preserve this pixel-domain
    // mapping. Anisotropy, comparison and reduction samplers need a separate contract.
    if((unsigned(sd.Filter)&~0x15u)||sd.AddressU!=D3D11_TEXTURE_ADDRESS_CLAMP||sd.AddressV!=D3D11_TEXTURE_ADDRESS_CLAMP)return false;
    Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;
    if(c1)c1->PSGetConstantBuffers1(2,1,&cb,&first,&count);else c->PSGetConstantBuffers(2,1,&cb);
    const auto bytes=cb?reader(cb.Get()):nullptr;
    if(!bytes||first||count<23||bytes->size()<368)return false;
    float scale[2]{};memcpy(scale,bytes->data()+96,sizeof(scale));
    if(!std::isfinite(scale[0])||!std::isfinite(scale[1])||
        std::abs(scale[0]*a.rule.native.Width-1.f)>0.00001f||std::abs(scale[1]*a.rule.native.Height-1.f)>0.00001f)return false;
    return true;
}

// Connected compact depth producer. Both physical cameras are exercised only
// for this bounded offscreen verification. The main buffer starts from an
// observed native clear, NEVER a stereo crop. Every subsequent writer must be
// reproduced or invalidate its provenance. Optional retained color targets
// likewise begin with observed clears; other inputs may remain native seeds.
// Native resources are never written.
class DepthStream {
    afw_compact_work::Eyes eyes_;
    ScreenAtlasCache screenAtlases_;
    FinishedFrameOutput finishedOutput_;
    std::shared_ptr<FinishedFrameStorage> finishedStorage_;
    std::shared_ptr<afw_compact_resources::TextureStorage> producerStorage_;
    bool reusePrograms_=false;
    Ptr<ID3D11Device> programDevice_;
    uint64_t programClock_=0,programPreparations_=0,programReuses_=0,programEvictions_=0,programEpochs_=0,programRetainedReuses_=0;
    bool imageComparisons_=true;
    bool referenceControls_=true;
    NativeSeedAudit nativeSeedAudit_;
    WaterInputs waterInputs_;
    NativeWaterRaster nativeWater_;
    NativeScreenPass reflectionControl_,reflectionNative_{false};bool nativeReflectionBatch_=false,nativeGaussianSampling_=false;
    std::array<NativeGaussian,2> nativeGaussians_;
    NativeScreenPass terminalControl_,terminalNative_{false};bool nativeTerminalSampling_=false;
    NativeScreenPass terminalRepeat_;
    JSON terminalStateAudit_=JSON::object(),terminalRepeatInputs_=nullptr,terminalRepeatEarlier_=nullptr;
    NativeScreenPass hdrControl_,hdrNative_{false};bool nativeHDRSampling_=false;
    NativeScreenAudit hdrRepeatAudit_;
    NativeScreenPass lightingControl_;bool nativeLightingAudit_=false;
    NativeScreenPass volumetricControl_,volumetricNative_{false};bool nativeVolumetricSampling_=false;
    std::array<NativeVolumetricBlur,2> nativeVolumetricBlurs_;
    NativeWaterControl waterControl_;bool waterControlEnabled_=false;
    NativeWaterPass waterNative_{false};bool waterNativeSampling_=false;
    uint64_t waterCameraInstances_=0;
    std::array<Ptr<ID3D11Texture2D>,2> nativeGeometryDepth_;
    bool waterInputsEnabled_=false,waterMaterialsEnabled_=false,waterMaterialFailed_=false;
    Ptr<ID3D11Texture2D> waterOutput_;
    unsigned waterMaterialDraws_=0;
    JSON waterMaterialAudit_=nullptr;
    JSON waterBlendCoverage_=JSON::array();
    bool waterBlendSourceConnected_=false;
    FinishedWaterEvidence* waterEvidence_=nullptr;
    FinishedWaterSource waterDetailSource_;
    JSON waterOutputStates_=JSON::array();
    JSON materialAliases_=JSON::array();
    std::map<std::string,InactiveMaterialInput> inactiveInputs_;
    Ptr<ID3D11ShaderResourceView> waterRefractionView_;
    struct Prepared {
        afw_compact_shader::Bank bank;afw_compact_raster::ScenePass pass;
        afw_compact_scene::DrawLease vertex;
        afw_compact_shared::Dimensions dimensions;
        afw_compact_raster::GeometryLease geometry;
        afw_compact_raster::FullscreenPass post;
        BloomConstants bloom;
        std::array<Ptr<ID3D11PixelShader>,2> nativeWaterPixels;
        afw_compact_shader::Bank waterBank;
        afw_compact_scene::DrawLease waterVertex;
        UINT waterSequence=0;
        bool noPixel=false,fullscreen=false;
        uint32_t sequence=0;
        uint64_t generation=0,lastUse=0;
        bool waterPrepared=false;
        std::vector<afw_compact_shader::Key> required;
        afw_compact_shader::Key waterKey;
        bool BeginGeneration(uint64_t next,afw_compact_work::Eyes eyes){
            if(next==generation)return bank.Ready();
            if(!next||next<generation)return false;
            if(generation){
                bank.Suspend();waterBank.Suspend();
                if((!fullscreen&&!(noPixel?vertex.AdvanceGeneration(next):pass.AdvanceGeneration(next)))||
                    (waterPrepared&&!waterVertex.AdvanceGeneration(next)))return false;
            }
            if(!bank.BeginEpoch(next,required,eyes.Mask())||
                (waterPrepared&&!waterBank.BeginEpoch(next,std::array{waterKey},eyes.Mask())))return false;
            sequence=waterSequence=eyes.First();generation=next;return true;
        }
        afw_compact_instances::Plan Start(ID3D11DeviceContext* c,uint64_t generation,unsigned eye,ID3D11ShaderResourceView* root,
            const Rules& rules,const afw_compact_shared::Upload& vu,const afw_compact_shared::Upload& pu,afw_compact_instances::Draw draw,
            afw_compact_raster::NativeExtent hdrExtent={}){
            const afw_compact_work::Frame frame{generation,sequence,eye};
            if(fullscreen)return {post.Begin(c,bank,frame,root,{rules.width,rules.height},pu,hdrExtent,hdrExtent.width!=0),{1,0}};
            if(!noPixel)return pass.Begin(c,bank,frame,root,{rules.width,rules.height},{rules.width,rules.height},vu,pu,draw,true);
            afw_compact_work::Extent extent;
            if(!geometry.Begin(c,frame,{rules.width,rules.height},extent,true))return {};
            if(!dimensions.Begin(c,frame,root,{rules.width,rules.height},vu)){geometry.End();return {};}
            auto plan=vertex.Begin(c,bank,extent,eye,draw,true);
            if(!plan.valid){dimensions.End();geometry.End();}return plan;
        }
        void Stop(){bloom.End();post.End();pass.End();vertex.End();dimensions.End();geometry.End();}
        explicit Prepared(ID3D11Device* d):bank(d),waterBank(d){}
    };
    using Key=std::tuple<ID3D11VertexShader*,ID3D11PixelShader*,ID3D11InputLayout*,UINT,UINT,bool,bool,
        afw_compact_shader::Key,afw_compact_shader::Key>;
    std::map<Key,std::unique_ptr<Prepared>> prepared_;
    void ClearPrograms(){prepared_.clear();programDevice_.Reset();programClock_=programPreparations_=programReuses_=programEvictions_=programEpochs_=programRetainedReuses_=0;}
    struct ResidualPixel {Program program;Ptr<ID3D11PixelShader> shader;JSON bindings;};
    std::map<std::string,ResidualPixel> residualPixels_;
    UINT residualDepthDraws_=0;
    std::map<std::string,UINT> residualDepthPrograms_;
    std::array<afw_compact_resources::Map,2> maps_;
    mutable std::array<RasterPhaseStore,2> phaseStores_;
    bool rasterPhase_=false;
    std::array<Ptr<ID3D11ShaderResourceView>,2> roots_;
    Ptr<ID3D11Texture2D> main_;
    bool ownedMainDepth_=false,ownedDepthFailed_=false;
    uint64_t ownedDepthRevision_=0;
    unsigned ownedDepthImports_=0,ownedDepthReads_=0,ownedDepthCopies_=0,ownedDepthFullCopies_=0;
    uint64_t ownedDepthFullBytes_=0;
    unsigned ownedDepthExtractCopies_=0;
    uint64_t ownedDepthExtractBytes_=0;
    std::array<afw_compact_resources::Map,2> sampledDepthMaps_;
    std::map<ID3D11Resource*,bool> sampledDepthValid_;
    Ptr<ID3D11Texture2D> ownedDepthFullBridge_;
    // Every validity assignment accompanies a new producer, clear, copy, seed,
    // or rejection. Keep its revision so private raster storage can retain an
    // exact synchronized image without copying it back after every read.
    struct ImageState {
        bool valid=false;
        uint64_t revision=0;
        ImageState()=default;
        ImageState(bool value):valid(value),revision(1){}
        ImageState& operator=(bool value){valid=value;++revision;return *this;}
        explicit operator bool()const{return valid;}
        void Written(){++revision;}
    };
    std::map<ID3D11Resource*,ImageState> valid_;
    std::map<ID3D11Resource*,UINT> colors_;
    std::map<ID3D11Resource*,unsigned> colorWrites_;
    uint64_t generation_=0,allocatedBytes_=0,budgetBytes_=1024ull*1024*1024;
    size_t imageBudget_=32;
    struct CachedAllocation {uint64_t bytes,lastUse;};
    std::map<ID3D11Resource*,CachedAllocation> allocations_;
    std::set<ID3D11Resource*> pinned_;
    uint64_t allocationClock_=0,peakBytes_=0;
    unsigned retiredScratch_=0;
    JSON allocationFailure_;
    void Pin(ID3D11View* view){if(view){Ptr<ID3D11Resource> r;view->GetResource(&r);pinned_.insert(r.Get());}}
    void PinCommand(ID3D11DeviceContext* c,const JSON& state){
        pinned_.clear();
        const char* names[]{"vs","ps","cs"};
        for(unsigned stage=0;stage<3;++stage){
            if(!state.contains(names[stage])||!state[names[stage]].is_object())continue;
            for(const auto& b:state[names[stage]].value("bindings",JSON::array())){
                if(!ShaderResourceBinding(b))continue;const UINT slot=b.at("slot");if(slot>=128)continue;
                Ptr<ID3D11ShaderResourceView> view;
                if(stage==0)c->VSGetShaderResources(slot,1,&view);else if(stage==1)c->PSGetShaderResources(slot,1,&view);else c->CSGetShaderResources(slot,1,&view);
                Pin(view.Get());
            }
        }
        std::array<ID3D11RenderTargetView*,8> rt{};Ptr<ID3D11DepthStencilView> depth;
        c->OMGetRenderTargets(UINT(rt.size()),rt.data(),&depth);Pin(depth.Get());
        for(auto v:rt)if(v){Pin(v);v->Release();}
        for(UINT i=0;i<8;++i){Ptr<ID3D11UnorderedAccessView> u;c->CSGetUnorderedAccessViews(i,1,&u);Pin(u.Get());}
    }
    unsigned draws_=0,clears_=0,copies_=0,colorDraws_=0,nativeInputSeeds_=0;
    unsigned colorClears_=0,retainedColorReads_=0;
    std::set<ID3D11Resource*> auxiliaryColors_;
    std::set<UINT> auxiliaryColorIds_;
    ID3D11Texture2D* ownedShadowSource_=nullptr;
    uint64_t ownedShadowRevision_=0;
    UINT ownedShadowImports_=0;
    unsigned colorOnlyDraws_=0,nativeCoordinateDraws_=0;
    std::map<std::string,unsigned> failures_;
    JSON witness_,firstFailure_,failureWitnesses_=JSON::object();
    std::set<std::string> computeAttempted_;
    std::map<ID3D11Resource*,std::string> computeOrigins_;
    std::vector<Ptr<ID3D11Texture2D>> computeOutputs_;
    JSON computePending_,computeEvents_=JSON::array();
    unsigned computeDispatches_=0,computeSeeds_=0;
    std::vector<Ptr<ID3D11Texture2D>> postOutputs_;
    JSON postPending_,postEvents_=JSON::array();
    unsigned fullscreenDraws_=0;
    VolumetricHistory* volumetricHistory_=nullptr;
    Ptr<ID3D11Texture2D> historyLightOutput_,historyDepthOutput_;
    unsigned historyImports_=0;
    AlphaHistory* alphaHistory_=nullptr;
    Ptr<ID3D11Texture2D> alphaOutput_;
    bool alphaCleared_=false,alphaRead_=false;
    unsigned alphaHistoryImports_=0;
    WaterHistory* waterHistory_=nullptr;
    std::array<Ptr<ID3D11Texture2D>,2> waterHistoryPair_;
    unsigned waterHistoryImports_=0;
    ExposureHistory* exposureHistory_=nullptr;
    Ptr<ID3D11Texture2D> exposureOutput_,exposureInput_;
    unsigned exposureHistoryImports_=0;
    static uint64_t Cost(const afw_compact_resources::Allocation& a){
        const auto bytes=afw_native_mirror::ImageComparison::Bytes(a.rule.compact.Format);
        return uint64_t(a.rule.compact.Width)*a.rule.compact.Height*(bytes?bytes:16);
    }
    bool Own(const afw_compact_resources::Allocation& a){
        auto t=a.native;if(!t)return false;
        pinned_.insert(t);
        if(eyes_.All([&](auto e){return maps_[e].Contains(t);})){allocations_[t].lastUse=++allocationClock_;return true;}
        while(maps_[eyes_.First()].Images()>=imageBudget_||allocatedBytes_+Cost(a)>budgetBytes_){
            auto victim=allocations_.end();
            for(auto i=allocations_.begin();i!=allocations_.end();++i){
                // Even invalid connected results retain their provenance: they
                // must never be retired then silently admitted as native seeds.
                if(valid_.contains(i->first)||pinned_.contains(i->first)||i->first==waterOutput_.Get())continue;
                if(victim==allocations_.end()||i->second.lastUse<victim->second.lastUse)victim=i;
            }
            if(victim==allocations_.end()){
                if(allocationFailure_.is_null())allocationFailure_={{"reason","working_set_budget"},{"format",unsigned(a.rule.compact.Format)},
                    {"requestedBytes",Cost(a)},{"residentBytes",allocatedBytes_},{"images",maps_[eyes_.First()].Images()},{"pinned",pinned_.size()}};
                return false;
            }
            if(std::any_of(eyes_.begin(),eyes_.end(),[&](auto e){return maps_[e].Busy();}))return false;
            for(auto e:eyes_){phaseStores_[e].Invalidate(maps_[e].Texture(victim->first));if(!maps_[e].Retire(victim->first))return false;}
            allocatedBytes_-=victim->second.bytes;allocations_.erase(victim);++retiredScratch_;
        }
        for(auto eye:eyes_){auto& m=maps_[eye];if(!m.Contains(t)&&!m.Extend(std::span(&a,1)))return false;}
        allocatedBytes_+=Cost(a);
        allocations_[t]={Cost(a),++allocationClock_};peakBytes_=(std::max)(peakBytes_,allocatedBytes_);
        if((a.rule.native.BindFlags&D3D11_BIND_DEPTH_STENCIL)||colors_.contains(t))valid_.try_emplace(t,false);
        return true;
    }
    bool Own(ID3D11Texture2D* t,const Rules& rules,std::span<const afw_native_targets::Slot> slots,bool reductionPass=false){
        afw_compact_resources::Allocation a;return rules.Resolve(slots,t,a,reductionPass)&&Own(a);
    }
    void Fail(ID3D11Resource* r,const char* reason){
        valid_[r]=false;++failures_[reason];
        if(firstFailure_.is_null()){firstFailure_=witness_;firstFailure_["reason"]=reason;}
        if(!failureWitnesses_.contains(reason)&&failureWitnesses_.size()<64)failureWitnesses_[reason]=witness_;
    }
    std::map<ID3D11Resource*,uint64_t> commandWrites_;
public:
    void EnableProducerStorage(bool enabled){
        if(enabled){if(!producerStorage_)producerStorage_=std::make_shared<afw_compact_resources::TextureStorage>();}
        else producerStorage_.reset();
    }
    void EnableProducerPrograms(bool enabled){if(!enabled)ClearPrograms();reusePrograms_=enabled;}
    void Reset(bool preservePrograms=false){commandWrites_.clear();EnableScreenAtlasReuse(false);if(!preservePrograms)ClearPrograms();waterDetailSource_=FinishedWaterSource{};waterEvidence_=nullptr;finishedOutput_.Reset();terminalRepeat_.Reset();terminalStateAudit_=JSON::object();terminalRepeatInputs_=terminalRepeatEarlier_=nullptr;terminalControl_.Reset();terminalNative_.Reset();nativeTerminalSampling_=false;lightingControl_.Reset();nativeLightingAudit_=false;hdrRepeatAudit_.Reset();hdrControl_.Reset();hdrNative_.Reset();nativeHDRSampling_=false;volumetricControl_.Reset();volumetricNative_.Reset();nativeVolumetricSampling_=false;reflectionControl_.Reset();reflectionNative_.Reset();nativeReflectionBatch_=nativeGaussianSampling_=false;waterNative_.Reset();waterNativeSampling_=false;waterCameraInstances_=0;waterControl_.Reset();waterControlEnabled_=false;ownedShadowSource_=nullptr;ownedShadowRevision_=0;ownedShadowImports_=0;auxiliaryColors_.clear();auxiliaryColorIds_.clear();nativeWater_.Reset();nativeGeometryDepth_={};geometryDepthRevision_=0;geometryDepthImports_=0;for(auto& m:sampledDepthMaps_)m.Reset();sampledDepthValid_.clear();ownedDepthFullBridge_.Reset();ownedMainDepth_=ownedDepthFailed_=false;ownedDepthRevision_=0;ownedDepthImports_=ownedDepthReads_=ownedDepthCopies_=ownedDepthFullCopies_=0;ownedDepthFullBytes_=ownedDepthExtractBytes_=0;ownedDepthExtractCopies_=0;nativeSeedAudit_.Reset();waterHistory_=nullptr;waterHistoryPair_={};waterHistoryImports_=0;waterBlendCoverage_=JSON::array();waterBlendSourceConnected_=false;materialAliases_=JSON::array();inactiveInputs_.clear();waterOutputStates_=JSON::array();failureWitnesses_=JSON::object();waterOutput_.Reset();
        waterMaterialsEnabled_=waterMaterialFailed_=false;waterMaterialDraws_=0;waterMaterialAudit_=nullptr;waterInputs_.Reset();waterInputsEnabled_=false;waterRefractionView_.Reset();exposureHistory_=nullptr;exposureOutput_.Reset();exposureInput_.Reset();exposureHistoryImports_=0;alphaHistory_=nullptr;alphaOutput_.Reset();alphaCleared_=alphaRead_=false;alphaHistoryImports_=0;volumetricHistory_=nullptr;historyLightOutput_.Reset();historyDepthOutput_.Reset();historyImports_=0;allocations_.clear();pinned_.clear();allocationClock_=peakBytes_=0;retiredScratch_=0;allocationFailure_=nullptr;postOutputs_.clear();postPending_=nullptr;postEvents_=JSON::array();fullscreenDraws_=0;computeAttempted_.clear();computeOrigins_.clear();computeOutputs_.clear();computePending_=nullptr;computeEvents_=JSON::array();computeDispatches_=computeSeeds_=0;residualPixels_.clear();residualDepthDraws_=0;residualDepthPrograms_.clear();roots_={};for(auto& p:phaseStores_)p.Reset();for(auto& m:maps_)m.Reset();main_.Reset();valid_.clear();colors_.clear();colorWrites_.clear();draws_=clears_=copies_=colorDraws_=nativeInputSeeds_=colorClears_=retainedColorReads_=colorOnlyDraws_=nativeCoordinateDraws_=0;allocatedBytes_=0;failures_.clear();witness_=firstFailure_=nullptr;rasterPhase_=false;}
    bool Compute(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,
        const Program& program,const JSON& command,const UploadReader& reader);
    JSON FlushCompute(ID3D11DeviceContext* c);
    bool CopyCompute(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,
        const Program& program,const JSON& command,const UploadReader& reader);
    bool VolumetricBlur(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,
        const Program& program,const JSON& command,const UploadReader& reader);
    bool ReflectionBlur(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,
        const Program& program,const JSON& command,const UploadReader& reader);
    JSON FlushPost(ID3D11DeviceContext* c){
        afw_gpu_replay::DiagnosticScope diagnostic;
        if(postOutputs_.empty())return nullptr;
        JSON result=postPending_;result["results"]=JSON::array();Ptr<ID3D11Device> d;c->GetDevice(&d);
        result["imageComparisons"]=imageComparisons_;
        if(imageComparisons_)for(size_t i=0;i<postOutputs_.size();++i)for(auto eye:eyes_){
            const auto native=postOutputs_[i].Get();auto compact=Get(native,eye);
            JSON row={{"output",i},{"eye",eye},{"available",false}};
            if(compact){auto reference=Scratch(d.Get(),compact);
                if(reference&&Crop(c,native,reference.Get(),eye,(HDRPass(result.value("pass",std::string()))||BloomPass(result.value("pass",std::string()))||result.value("pass",std::string())=="normal_downsample"||result.value("pass",std::string())=="ssr_raytrace"))){row["comparison"]=SceneComparison::Compare(c,reference.Get(),compact);row["available"]=row["comparison"].value("available",false);}}
            result["results"].push_back(row);
        }
        postOutputs_.clear();postPending_=nullptr;return result;
    }
    bool Begin(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,uint64_t generation,std::span<const UINT> colorTargets={},bool rasterPhase=false,
        VolumetricHistory* history=nullptr,uint32_t frame=0,AlphaHistory* alpha=nullptr,ExposureHistory* exposure=nullptr,WaterHistory* water=nullptr){
        Reset(reusePrograms_&&failures_.empty());EnableImageComparisons(true);EnableReferenceControls(true);eyes_=rules.eyes;if(!eyes_.Valid())return false;
        for(auto* pass:{&reflectionControl_,&reflectionNative_,&terminalControl_,&terminalNative_,&terminalRepeat_,&hdrControl_,&hdrNative_,&lightingControl_,&volumetricControl_,&volumetricNative_,&waterControl_,&waterNative_})if(!pass->SetEyes(eyes_))return false;
        if(!hdrRepeatAudit_.SetEyes(eyes_))return false;
        waterMaterialsEnabled_=rules.waterMaterials;waterInputsEnabled_=rules.waterInputs&&!colorTargets.empty();if(waterInputsEnabled_)waterInputs_.Reset(rules.width,rules.height,eyes_);generation_=generation;rasterPhase_=rasterPhase;volumetricHistory_=history;alphaHistory_=alpha;exposureHistory_=exposure;waterHistory_=water;
        // Two additional quarter-resolution bloom images in this offscreen
        // correctness trial. Keep the existing scene budget separately bounded.
        budgetBytes_=1024ull*1024*1024+(rules.bloomFilters?uint64_t((rules.width/4+1)/2)*(rules.height/4)*4*2:0);
        // Four reviewed reduced reflection targets, separately bounded.
        imageBudget_=rules.reflections?36:32;
        if(rules.reflections)budgetBytes_+=uint64_t((rules.width/2+1)/2)*(rules.height/2)*(4+8*3);
        if(alpha){
            if(!rules.reflections||std::find(colorTargets.begin(),colorTargets.end(),3)==colorTargets.end())return false;
            alpha->Begin(frame,rules.width/2,rules.height,eyes_,rules.followRealEyeHistory);
            // One additional retained full-resolution color image per eye.
            // Prior-frame snapshots live separately, as with volumetric history.
            budgetBytes_+=uint64_t(rules.width/2)*rules.height*4;++imageBudget_;
        }
        if(exposure){
            if(!rules.hdrReduction)return false;
            exposure->Begin(frame,rules.width/2,rules.height,eyes_,rules.followRealEyeHistory);
            // Previous exposure adds one 1x2 R11G11B10 image per eye.
            budgetBytes_+=8;++imageBudget_;
        }
        if(waterMaterialsEnabled_){
            if(!waterInputsEnabled_||!rules.reflections||std::find(colorTargets.begin(),colorTargets.end(),88)!=colorTargets.end())return false;
            budgetBytes_+=uint64_t(rules.width/2)*rules.height*4;++imageBudget_;
            for(const auto& s:slots)if(s.kind==afw_native_targets::Kind::Color&&s.id==88)waterOutput_=s.texture;
            if(!waterOutput_)return false;
        }
        if(water){
            if(colorTargets.empty())return false;
            for(const auto& s:slots)if(s.kind==afw_native_targets::Kind::Color&&(s.id==89||s.id==90))waterHistoryPair_[s.id-89]=s.texture;
            if(!water->Begin(frame,rules.width/2,rules.height,waterHistoryPair_,eyes_,rules.followRealEyeHistory))return false;
            // Previous and current RGBA16F images. Previous-frame snapshots
            // are retained separately; neither working image may be evicted.
            budgetBytes_+=uint64_t(rules.width/2)*rules.height*8*2;imageBudget_+=2;
        }
        if(history)history->Begin(frame,rules.width/2,rules.height,eyes_,rules.followRealEyeHistory);
        if(rasterPhase_&&(!(rules.width/2&1u)||rules.width%2))return false;
        for(const auto& s:slots)if(s.kind==afw_native_targets::Kind::Depth&&s.id==0)main_=s.texture;
        afw_compact_resources::Allocation a;if(!rules.Resolve(slots,main_.Get(),a))return false;
        Ptr<ID3D11Device> d;c->GetDevice(&d);
        if(programDevice_!=d){ClearPrograms();programDevice_=d;}
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};view.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;
        if(a.rule.compact.Format==DXGI_FORMAT_R24G8_TYPELESS)view.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        else if(a.rule.compact.Format==DXGI_FORMAT_R32_TYPELESS)view.Format=DXGI_FORMAT_R32_FLOAT;
        else return false;
        // The SRV is used for extent validation only, never sampled by this
        // producer. Preserve the native resource's exact bind contract.
        if(!(a.rule.compact.BindFlags&D3D11_BIND_SHADER_RESOURCE))return false;
        for(auto eye:eyes_){if(!maps_[eye].Prepare(d.Get(),generation,std::span(&a,1),{},producerStorage_)||
            FAILED(d->CreateShaderResourceView(maps_[eye].Texture(main_.Get()),&view,&roots_[eye])))return false;}
        allocatedBytes_=Cost(a);allocations_[main_.Get()]={Cost(a),++allocationClock_};peakBytes_=allocatedBytes_;valid_[main_.Get()]=false;
        if(colorTargets.size()>MaxRetainedColorTargets)return false;
        for(auto id:colorTargets){
            auto found=std::find_if(slots.begin(),slots.end(),[&](const auto& s){return s.kind==afw_native_targets::Kind::Color&&s.id==id;});
            if(found==slots.end()||!colors_.emplace(found->texture.Get(),id).second||!Own(found->texture.Get(),rules,slots))return false;
            if(id==3&&alphaHistory_)alphaOutput_=found->texture;
            if(id==7){
                // Diagnostic-only offscreen ownership: native motion has no
                // frame clear. Geometry writes its pixels, deferred fills sky.
                // Poison instead of copying stereo motion or silently filling
                // holes with zero. FlushCompute rejects any surviving holes.
                D3D11_TEXTURE2D_DESC motionDesc{};found->texture->GetDesc(&motionDesc);
                if(motionDesc.Format!=DXGI_FORMAT_R16G16_FLOAT)return false;
                const float poison[4]{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::quiet_NaN(),0,0};
                for(auto eye:eyes_){Ptr<ID3D11RenderTargetView> view;
                    if(FAILED(d->CreateRenderTargetView(maps_[eye].Texture(found->texture.Get()),nullptr,&view)))return false;
                    c->ClearRenderTargetView(view.Get(),poison);
                }
                valid_[found->texture.Get()]=true;computeOrigins_[found->texture.Get()]="motion_coverage_sentinel";
            }
        }
        if(waterHistory_)for(auto& image:waterHistoryPair_){
            if(!Own(image.Get(),rules,slots))return false;
            valid_[image.Get()]=false;
        }
        if(waterMaterialsEnabled_){
            if(!Own(waterOutput_.Get(),rules,slots))return false;
            D3D11_TEXTURE2D_DESC desc{};waterOutput_->GetDesc(&desc);
            if(desc.Format!=DXGI_FORMAT_R11G11B10_FLOAT)return false;
            const float poison[4]{NAN,NAN,NAN,NAN};
            for(auto eye:eyes_){auto& map=maps_[eye];Ptr<ID3D11RenderTargetView> view;
                if(FAILED(d->CreateRenderTargetView(map.Texture(waterOutput_.Get()),nullptr,&view)))return false;
                c->ClearRenderTargetView(view.Get(),poison);
            }
        }return true;
    }
    bool Valid(ID3D11Resource* native,unsigned eye)const{
        if(ownedMainDepth_&&ownedDepthFailed_&&native==main_.Get())return false;
        const auto i=valid_.find(native);return eyes_.Contains(eye)&&i!=valid_.end()&&i->second?maps_[eye].Texture(native):nullptr;
    }
    bool Ready(ID3D11Resource* native)const{return eyes_.All([&](auto eye){return Valid(native,eye);});}
    const afw_compact_work::Eyes& ActiveEyes()const{return eyes_;}
    uint64_t ContentRevision(ID3D11Resource* native)const{
        const auto found=valid_.find(native);return found==valid_.end()?0:found->second.revision;
    }
    uint64_t WriteSerial(ID3D11Resource* native)const{auto p=commandWrites_.find(native);return failures_.empty()&&p!=commandWrites_.end()?p->second:0;}
    void EnableNativeTerminalSampling(){nativeTerminalSampling_=true;}
    void EnableScreenAtlasReuse(bool enabled){
        screenAtlases_.Reset();
        for(auto* pass:{&reflectionNative_,&terminalNative_,&hdrNative_,&volumetricNative_,&waterNative_})
            pass->SetAtlasCache(enabled?&screenAtlases_:nullptr);
    }
    void EnableImageComparisons(bool enabled){
        imageComparisons_=enabled;
        for(auto* pass:{&reflectionControl_,&reflectionNative_,&terminalControl_,&terminalNative_,&terminalRepeat_,
            &hdrControl_,&hdrNative_,&lightingControl_,&volumetricControl_,&volumetricNative_,&waterControl_,&waterNative_})pass->EnableReadbacks(enabled);
        hdrRepeatAudit_.EnableReadbacks(enabled);
    }
    void EnableReferenceControls(bool enabled){
        referenceControls_=enabled;
        for(auto* pass:{&reflectionControl_,&terminalControl_,&terminalRepeat_,&hdrControl_,&lightingControl_,&volumetricControl_,&waterControl_})
            pass->EnableReference(enabled);
        hdrRepeatAudit_.EnableReference(enabled);
    }
    FinishedFrameOutput TakeFinishedOutput(){return std::move(finishedOutput_);}
    void CaptureWaterEvidence(FinishedWaterEvidence* evidence){waterEvidence_=evidence;}
    void EnableWaterDetail(ID3D11DeviceContext* c,uint32_t frame,const Rules& rules){
        Ptr<ID3D11Device> d;c->GetDevice(&d);waterDetailSource_.Begin(d.Get(),rules.width/2,rules.height,eyes_.First(),frame,generation_);
    }
    const FinishedWaterSource& WaterDetailSource()const{return waterDetailSource_;}
    const FinishedFrameOutput& FinishedOutput()const{return finishedOutput_;}
    bool EnableFinishedOutput(ID3D11DeviceContext* c,uint32_t frame,const Rules& rules,bool transfer=false){
        if(!finishedStorage_)finishedStorage_=std::make_shared<FinishedFrameStorage>();
        return eyes_.Size()==1&&nativeTerminalSampling_&&finishedOutput_.Begin(c,frame,generation_,eyes_.First(),rules.width/2,rules.height,finishedStorage_,transfer);
    }
    JSON FinishOutput(ID3D11DeviceContext* c,std::span<const afw_native_targets::Slot> slots,const std::filesystem::path& save={}){
        if(waterDetailSource_.Enabled())waterDetailSource_.Seal([&](ID3D11Texture2D* native){
            auto image=WaterControlImage(native);return std::pair{image.eyes[eyes_.First()].Get(),image.revision};});
        auto find=[&](afw_native_targets::Kind kind,UINT id)->ID3D11Texture2D*{
            ID3D11Texture2D* found=nullptr;for(const auto& slot:slots)if(slot.kind==kind&&slot.id==id){if(found)return nullptr;found=slot.texture.Get();}return found;
        };
        auto color=find(afw_native_targets::Kind::Color,114),motion=find(afw_native_targets::Kind::Color,7),ui=find(afw_native_targets::Kind::Color,14);
        const auto eye=eyes_.First();
        const std::array<ID3D11Texture2D*,4> native{color,main_.Get(),motion,ui};
        std::array<ID3D11Texture2D*,4> source{};
        for(UINT i=0;i<4;++i)source[i]=Get(native[i],eye); // Flush every producer before removing any mapping.
        std::array<afw_compact_resources::DetachedImage,4> transferred;
        if(finishedOutput_.TransfersSources()){
            std::array<afw_compact_resources::Map*,4> owners{};
            for(UINT i=0;i<4;++i){
                if(sampledDepthMaps_[eye].CanDetach(native[i],source[i]))owners[i]=&sampledDepthMaps_[eye];
                else if(maps_[eye].CanDetach(native[i],source[i]))owners[i]=&maps_[eye];
                if(!owners[i]||owners[i]->Generation()!=generation_||!failures_.empty())
                    throw std::runtime_error("trial_finished_output_transfer_owner");
            }
            for(UINT i=0;i<4;++i)transferred[i]=owners[i]->Detach(native[i],source[i]);
        }
        if(!failures_.empty()||!finishedOutput_.Seal(c,color,source[0],ContentRevision(color),
            main_.Get(),source[1],motion,source[2],ui,source[3],finishedOutput_.TransfersSources()?&transferred:nullptr))
            throw std::runtime_error("trial_finished_output_"+finishedOutput_.Report().value("failure",std::string("stream_failed")));
        auto report=finishedOutput_.Report();report["planes"]=save.empty()?JSON::array():finishedOutput_.Save(c,save);return report;
    }
    JSON FinishTerminalBatch(ID3D11DeviceContext* c){
        return {{"repeat",{{"states",terminalStateAudit_},{"inputs",terminalRepeatInputs_},{"earlierReference",terminalRepeatEarlier_},
            {"results",terminalRepeat_.Results(c)},{"report",terminalRepeat_.Report()}}},
        {"results",terminalControl_.Results(c)},{"report",terminalControl_.Report()},
        {"producer",{{"enabled",nativeTerminalSampling_},{"stages",terminalNative_.Stages()},{"report",terminalNative_.Report()}}}};}
    void EnableNativeHDRSampling(){nativeHDRSampling_=true;}
    void EnableNativeLightingAudit(){nativeLightingAudit_=true;}
    JSON FinishLightingAudit(ID3D11DeviceContext* c){return {{"results",lightingControl_.Results(c)},{"report",lightingControl_.Report()}};}
    JSON FinishHDRBatch(ID3D11DeviceContext* c){return {{"repeat",hdrRepeatAudit_.Report()},{"results",hdrControl_.Results(c)},{"report",hdrControl_.Report()},
        {"producer",{{"enabled",nativeHDRSampling_},{"stages",hdrNative_.Stages()},{"report",hdrNative_.Report()}}}};}
    void EnableNativeVolumetricSampling(){nativeVolumetricSampling_=true;}
    JSON FinishVolumetricBatch(ID3D11DeviceContext* c){return {{"results",volumetricControl_.Results(c)},{"report",volumetricControl_.Report()},
        {"producer",{{"enabled",nativeVolumetricSampling_},{"stages",volumetricNative_.Stages()},{"report",volumetricNative_.Report()}}}};}
    void EnableNativeGaussianSampling(){nativeGaussianSampling_=true;}
    void EnableNativeReflectionBatch(){nativeReflectionBatch_=true;}
    JSON FinishReflectionBatch(ID3D11DeviceContext* c){return {{"results",reflectionControl_.Results(c)},{"report",reflectionControl_.Report()},
        {"producer",{{"enabled",nativeReflectionBatch_},{"stages",reflectionNative_.Stages()},{"report",reflectionNative_.Report()}}}};}
    NativeScreenPass::OwnedImage ReflectionOutputImage(ID3D11Texture2D* native){
        NativeScreenPass::OwnedImage image;image.activeEyes=eyes_;
        // Outputs have already passed allocation/provenance checks but are not
        // published in valid_ until the complete draw transaction succeeds.
        for(auto eye:eyes_){image.eyes[eye]=maps_[eye].Texture(native);
            if(image.eyes[eye]){phaseStores_[eye].Flush(image.eyes[eye].Get());phaseStores_[eye].Invalidate(image.eyes[eye].Get());}}
        image.revision=ContentRevision(native);return image;
    }
    void EnableWaterControl(){waterControlEnabled_=true;}
    void EnableNativeWaterSampling(){waterNativeSampling_=true;}
    JSON FinishWaterControl(ID3D11DeviceContext* c){auto results=waterControl_.Results(c);return {{"results",results},{"report",waterControl_.Report()},
        {"producer",{{"enabled",waterNativeSampling_},{"stages",waterNative_.Stages()},{"report",waterNative_.Report()},{"cameraInstances",waterCameraInstances_}}}};}
    NativeWaterControl::OwnedImage WaterControlImage(ID3D11Texture2D* native){
        NativeWaterControl::OwnedImage image;image.activeEyes=eyes_;
        if(native==Texture(waterRefractionView_.Get()).Get()){
            for(auto e:eyes_)image.eyes[e]=waterInputs_.Resolve(waterRefractionView_.Get(),e);
            image.revision=waterInputs_.SnapshotRevision();return image;
        }
        for(auto e:eyes_){
            if(native==waterOutput_.Get())image.eyes[e]=maps_[e].Texture(native);
            else image.eyes[e]=Get(native,e);
            if(image.eyes[e])phaseStores_[e].Flush(image.eyes[e].Get());
        }
        image.revision=ContentRevision(native);return image;
    }
    NativeWaterControl::OwnedImage WaterExportImage(ID3D11Texture2D* native){
        auto image=WaterControlImage(native);for(auto e:eyes_)if(image.eyes[e])phaseStores_[e].Invalidate(image.eyes[e].Get());return image;
    }
    // Partial water output has its own coverage proof and intentionally does
    // not enter valid_. Recording a completed draw must neither look up a
    // nonexistent retained-image entry nor promote partial pixels to valid.
    void RecordColorWrite(ID3D11Resource* native){
        ++commandWrites_[native];
        ++colorWrites_[native];
        const auto found=valid_.find(native);
        if(found!=valid_.end())found->second.Written();
    }
    ID3D11Texture2D* Get(ID3D11Resource* native,unsigned eye)const{
        if(!Valid(native,eye))return nullptr;
        if(sampledDepthMaps_[eye].Contains(native)){
            const auto found=sampledDepthValid_.find(native);
            return !ownedDepthFailed_&&found!=sampledDepthValid_.end()&&found->second?sampledDepthMaps_[eye].Texture(native):nullptr;
        }
        auto image=maps_[eye].Texture(native);phaseStores_[eye].Flush(image);return image;
    }
    std::shared_ptr<const void> PinProducer(ID3D11Resource* native,unsigned eye)const{
        if(!eyes_.Contains(eye))return {};
        return sampledDepthMaps_[eye].Contains(native)?sampledDepthMaps_[eye].Pin(native):maps_[eye].Pin(native);
    }
    bool IsMain(ID3D11Resource* native)const{return main_&&native==main_.Get();}
    bool RetainAuxiliaryColor(const Rules& rules,std::span<const afw_native_targets::Slot> slots,UINT id){
        auto found=std::find_if(slots.begin(),slots.end(),[&](const auto& s){return s.kind==afw_native_targets::Kind::Color&&s.id==id;});
        if(found==slots.end()||colors_.contains(found->texture.Get())||auxiliaryColors_.contains(found->texture.Get())||auxiliaryColors_.size()>=5)return false;
        uint64_t reserve=0;
        if(id==18||id==14||id==85){
            // Shadow/UI/forward inputs were formerly transient. Retention must not evict a
            // still-needed post image at full resolution. Reserve exactly one
            // qualified image per eye (RGBA8 or forward RG8).
            afw_compact_resources::Allocation a;
            if(!rules.Resolve(slots,found->texture.Get(),a)||a.rule.compact.Format!=(id==85?DXGI_FORMAT_R8G8_UNORM:DXGI_FORMAT_R8G8B8A8_UNORM))return false;
            reserve=Cost(a);budgetBytes_+=reserve;++imageBudget_;
        }
        if(!Own(found->texture.Get(),rules,slots)){
            if(reserve){budgetBytes_-=reserve;--imageBudget_;}return false;
        }
        auxiliaryColors_.insert(found->texture.Get());auxiliaryColorIds_.insert(id);valid_[found->texture.Get()]=false;
        return true;
    }
    // V220 ownership trial: once materials have left the translated raster
    // path, remaining consumers can be tested against the exact producer DSV.
    // Keep this opt-in and separate from shader-sampled depth imports.
    uint64_t geometryDepthRevision_=0;
    UINT geometryDepthImports_=0;
    bool ImportGeometryDepth(ID3D11DeviceContext* c,ID3D11Texture2D* source,
        const std::array<ID3D11Texture2D*,2>& images,uint64_t revision,bool sharedAtlas=false){
        if(!ImportMainDepth(c,source,images,revision,sharedAtlas))return false;
        for(auto eye:eyes_)nativeGeometryDepth_[eye]=images[eye];
        if(revision==geometryDepthRevision_)return true;
        for(auto eye:eyes_){
            auto input=sampledDepthMaps_[eye].Texture(main_.Get());
            auto output=maps_[eye].Texture(main_.Get());
            if(!input||!output||!Valid(main_.Get(),eye)){RejectOwnedMainDepth();return false;}
            phaseStores_[eye].Invalidate(output);
            c->CopyResource(output,input);
        }
        geometryDepthRevision_=revision;++geometryDepthImports_;return true;
    }
    // Commit a native-addressed, independently rasterized material attachment.
    // Only replace an already valid color lineage: this must never repair a
    // rejected stream or disguise missing initialization with fallback pixels.
    bool ImportMaterialColor(ID3D11DeviceContext* c,ID3D11Texture2D* native,
        const std::array<ID3D11Texture2D*,2>& images){
        if(!failures_.empty()||(!colors_.contains(native)&&!auxiliaryColors_.contains(native))||!Ready(native))return false;
        for(auto eye:eyes_){
            auto destination=maps_[eye].Texture(native);
            D3D11_TEXTURE2D_DESC a{},b{};if(!images[eye]||images[eye]==native)return false;
            images[eye]->GetDesc(&a);destination->GetDesc(&b);
            if(a.Width!=2*b.Width||a.Height!=b.Height||a.Format!=b.Format||a.ArraySize!=1||a.MipLevels!=1||a.SampleDesc.Count!=1)return false;
        }
        for(auto eye:eyes_){
            auto destination=maps_[eye].Texture(native);phaseStores_[eye].Invalidate(destination);
            if(!Crop(c,images[eye],destination,eye))return false;
        }valid_.at(native).Written();return true;
    }
    void UseOwnedMainDepth(){ownedMainDepth_=true;ownedDepthFailed_=false;ownedDepthRevision_=0;ownedDepthImports_=ownedDepthReads_=ownedDepthCopies_=ownedDepthFullCopies_=ownedDepthExtractCopies_=0;ownedDepthFullBytes_=ownedDepthExtractBytes_=0;}
    void RejectOwnedMainDepth(){
        if(!ownedDepthFailed_){ownedDepthFailed_=true;Fail(main_.Get(),"owned_depth_source");}
    }
    // Exact sampled depth is independent of the translated geometry DSV.
    // Native-coordinate depth cannot be substituted for that DSV: raster depth
    // interpolation can differ by one or more quantization units.
    afw_compact_resources::Map* SampledDepthMap(unsigned eye){
        return ownedMainDepth_&&eyes_.Contains(eye)&&sampledDepthMaps_[eye].Device()?&sampledDepthMaps_[eye]:nullptr;
    }
    bool OwnSampledDepth(ID3D11DeviceContext* c,ID3D11Texture2D* native){
        if(!native||!maps_[eyes_.First()].Texture(native))return false;
        afw_compact_resources::Allocation a;a.native=native;
        a.rule.key={afw_compact_targets::Kind::Depth,0};a.rule.storage=afw_compact_work::Storage::CompactScene;
        native->GetDesc(&a.rule.native);maps_[eyes_.First()].Texture(native)->GetDesc(&a.rule.compact);
        a.rule.sampledDepthOnly=true;
        a.rule.compact.BindFlags&=~D3D11_BIND_DEPTH_STENCIL;
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        for(auto eye:eyes_){auto& m=sampledDepthMaps_[eye];if(!m.Contains(native)){
            if(m.Images()>=8)return false;
            if(m.Device()){if(!m.Extend(std::span(&a,1)))return false;}
            else if(!m.Prepare(device.Get(),generation_,std::span(&a,1),{},producerStorage_))return false;
        }
        }
        sampledDepthValid_.try_emplace(native,false);return true;
    }
    static bool ReadsResource(ID3D11DeviceContext* c,const JSON& state,ID3D11Resource* source){
        if(!source)return false;
        const char* stages[]{"vs","ps","cs"};
        for(unsigned stage=0;stage<3;++stage){
            if(!state.contains(stages[stage])||!state[stages[stage]].is_object())continue;
            for(const auto& b:state[stages[stage]].value("bindings",JSON::array())){
                if(!ShaderResourceBinding(b)||b.at("slot").get<UINT>()>=128)continue;
                const UINT slot=b.at("slot");Ptr<ID3D11ShaderResourceView> v;
                if(stage==0)c->VSGetShaderResources(slot,1,&v);
                else if(stage==1)c->PSGetShaderResources(slot,1,&v);else c->CSGetShaderResources(slot,1,&v);
                Ptr<ID3D11Resource> r;if(v)v->GetResource(&r);if(r.Get()==source)return true;
            }
        }return false;
    }
    bool ReadsMainDepth(ID3D11DeviceContext* c,const JSON& state)const{return ReadsResource(c,state,main_.Get());}
    static bool RasterDepthTests(ID3D11DeviceContext* c){
        if(!c)return true;
        Ptr<ID3D11DepthStencilState> state;c->OMGetDepthStencilState(&state,nullptr);
        if(!state)return true; // Default D3D11 depth testing is enabled.
        D3D11_DEPTH_STENCIL_DESC desc{};state->GetDesc(&desc);
        return desc.DepthEnable||desc.StencilEnable;
    }
    bool ImportOwnedShadowMask(ID3D11DeviceContext* c,ID3D11Texture2D* source,
        const std::array<ID3D11Texture2D*,2>& images,uint64_t revision,bool sharedAtlas=false){
        if(!source||!revision||!auxiliaryColors_.contains(source)||
           (ownedShadowSource_&&ownedShadowSource_!=source)||revision<ownedShadowRevision_||
           !eyes_.All([&](auto eye){return images[eye]!=nullptr;})||(eyes_.Size()==2&&(images[0]==images[1])!=sharedAtlas)||!eyes_.All([&](auto eye){return images[eye]!=source;})||
           !Ready(source))return false;
        // Validate ownership on every call, including a cached revision.
        D3D11_TEXTURE2D_DESC expected{};source->GetDesc(&expected);
        for(auto eye:eyes_){
            D3D11_TEXTURE2D_DESC actual{};images[eye]->GetDesc(&actual);
            if(images[eye]==maps_[eye].Texture(source)||actual.Width!=expected.Width||actual.Height!=expected.Height||
               actual.Format!=expected.Format||actual.MipLevels!=1||actual.ArraySize!=1||actual.SampleDesc.Count!=1||
               actual.SampleDesc.Quality)return false;
        }
        if(revision==ownedShadowRevision_)return true;
        if(!ImportMaterialColor(c,source,images))return false;
        ownedShadowSource_=source;ownedShadowRevision_=revision;++ownedShadowImports_;return true;
    }
    bool ImportOwnedMainDepth(ID3D11DeviceContext* c,ID3D11Texture2D* source,
        const std::array<ID3D11Texture2D*,2>& images,uint64_t revision){
        return ImportMainDepth(c,source,images,revision,false);
    }
    bool ImportOwnedMainDepthAtlas(ID3D11DeviceContext* c,ID3D11Texture2D* source,
        ID3D11Texture2D* atlas,uint64_t revision){
        return ImportMainDepth(c,source,{atlas,atlas},revision,true);
    }
private:
    bool ImportMainDepth(ID3D11DeviceContext* c,ID3D11Texture2D* source,
        const std::array<ID3D11Texture2D*,2>& images,uint64_t revision,bool sharedAtlas){
        if(ownedDepthFailed_)return false;
        auto reject=[&](){RejectOwnedMainDepth();return false;};
        if(!ownedMainDepth_||!c||!main_||source!=main_.Get()||!revision||!eyes_.All([&](auto eye){return images[eye]!=nullptr;})||
            !eyes_.All([&](auto eye){return images[eye]!=source;})||(eyes_.Size()==2&&(images[0]==images[1])!=sharedAtlas)||revision<ownedDepthRevision_)return reject();
        D3D11_TEXTURE2D_DESC native{};main_->GetDesc(&native);
        for(auto eye:eyes_){D3D11_TEXTURE2D_DESC image{};images[eye]->GetDesc(&image);
            if(image.Width!=native.Width||image.Height!=native.Height||image.Format!=native.Format||
                image.MipLevels!=1||image.ArraySize!=1||image.SampleDesc.Count!=1||image.SampleDesc.Quality||
                images[eye]==maps_[eye].Texture(main_.Get()))return reject();}
        if(revision==ownedDepthRevision_)return true;
        if(!ownedDepthFullBridge_){
            Ptr<ID3D11Device> device;c->GetDevice(&device);
            auto desc=native;desc.BindFlags=desc.MiscFlags=desc.CPUAccessFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
            if(FAILED(device->CreateTexture2D(&desc,nullptr,&ownedDepthFullBridge_)))return reject();
        }
        // Import only to shader-sampled storage. The geometry DSV remains in
        // its own raster coordinate system and continues its local prepass.
        if(!OwnSampledDepth(c,main_.Get()))return reject();
        const auto copyFull=[&](ID3D11Texture2D* image){
            c->CopyResource(ownedDepthFullBridge_.Get(),image);++ownedDepthFullCopies_;
            ownedDepthFullBytes_+=uint64_t(native.Width)*native.Height*4;
        };
        if(sharedAtlas)copyFull(images[eyes_.First()]);
        for(auto eye:eyes_){auto output=sampledDepthMaps_[eye].Texture(main_.Get());
            if(!output)return reject();
            // Neither endpoint has a depth-stencil bind flag. Extract directly
            // into shader-only storage, without an extra half-width bridge copy.
            const D3D11_BOX box{eye*(native.Width/2),0,0,(eye+1)*(native.Width/2),native.Height,1};
            if(!sharedAtlas)copyFull(images[eye]);
            c->CopySubresourceRegion(output,0,0,0,0,ownedDepthFullBridge_.Get(),0,&box);
            ++ownedDepthExtractCopies_;ownedDepthExtractBytes_+=uint64_t(native.Width/2)*native.Height*4;}
        sampledDepthValid_[main_.Get()]=true;ownedDepthRevision_=revision;++ownedDepthImports_;return true;
    }
public:
    unsigned DrawCount()const{return draws_;}
    JSON CompareMainDepth(ID3D11DeviceContext* c)const{
        JSON results=JSON::array();Ptr<ID3D11Device> device;c->GetDevice(&device);
        for(auto eye:eyes_){JSON row={{"eye",eye},{"available",false}};
            if(auto compact=Get(main_.Get(),eye)){
                auto native=Scratch(device.Get(),compact);
                if(native&&Crop(c,main_.Get(),native.Get(),eye)){
                    row["comparison"]=SceneComparison::Compare(c,native.Get(),compact);
                    row["available"]=row["comparison"].value("available",false);
                }
            }results.push_back(std::move(row));
        }return results;
    }
    ID3D11Texture2D* SampleColor(ID3D11Resource* native,unsigned eye,UINT& origin)const{
        origin=0;if(!colors_.contains(native)||!Valid(native,eye))return nullptr;
        return phaseStores_[eye].SampleSource(maps_[eye].Texture(native),origin);
    }
    bool ReadsColor(ID3D11DeviceContext* c,const JSON& state)const{
        for(const char* stage:{"vs","ps","cs"}){
            if(!state.contains(stage)||!state[stage].is_object()||!state[stage].contains("bindings"))continue;
            for(const auto& b:state[stage]["bindings"]){
                if(!ShaderResourceBinding(b))continue;
                const UINT slot=b.at("slot");if(slot>=128)continue;Ptr<ID3D11ShaderResourceView> view;
                if(!strcmp(stage,"vs"))c->VSGetShaderResources(slot,1,&view);
                else if(!strcmp(stage,"ps"))c->PSGetShaderResources(slot,1,&view);
                else c->CSGetShaderResources(slot,1,&view);
                Ptr<ID3D11Resource> r;if(view)view->GetResource(&r);if(colors_.contains(r.Get()))return true;
            }
        }return false;
    }
    JSON ZeroInitialization()const{return {{"reflection",reflectionNative_.ZeroInitialization()},
        {"terminal",terminalNative_.ZeroInitialization()},{"hdr",hdrNative_.ZeroInitialization()},
        {"volumetric",volumetricNative_.ZeroInitialization()},{"water",waterNative_.ZeroInitialization()}};}
    JSON Report()const{JSON colors=JSON::array();for(auto [r,id]:colors_)colors.push_back({{"target",id},{"valid",Ready(r)},{"draws",colorWrites_.contains(r)?colorWrites_.at(r):0}});
        return {{"nativeTerminalSampling",{{"enabled",nativeTerminalSampling_},{"control",terminalControl_.Report()},{"producer",terminalNative_.Report()}}},
        {"nativeHDRSampling",{{"enabled",nativeHDRSampling_},{"control",hdrControl_.Report()},{"producer",hdrNative_.Report()}}},
        {"nativeVolumetricSampling",{{"enabled",nativeVolumetricSampling_},{"control",volumetricControl_.Report()},{"producer",volumetricNative_.Report()}}},
        {"nativeWaterSampling",{{"enabled",waterNativeSampling_},{"stages",waterNative_.Stages()},{"report",waterNative_.Report()},{"cameraInstances",waterCameraInstances_}}},
        {"nativeWaterRaster",nativeWater_.Report()},{"nativeSeedAudit",nativeSeedAudit_.Report()},{"materialInputAliases",materialAliases_},{"waterMaterials",{{"enabled",waterMaterialsEnabled_},{"draws",waterMaterialDraws_},{"failed",waterMaterialFailed_},{"audit",waterMaterialAudit_},{"outputStates",waterOutputStates_},{"blendConnected",waterBlendSourceConnected_&&waterHistory_&&waterHistory_->Describe()["produced"].get<bool>()&&!waterHistory_->Describe()["failed"].get<bool>()},{"blendSourceConnected",waterBlendSourceConnected_},{"filteredCoverage",waterBlendCoverage_}}},{"waterInputs",waterInputs_.Report()},{"draws",draws_},{"colorAndDepthDraws",colorDraws_},{"nativeColorInputSeeds",nativeInputSeeds_},{"bytesPerEye",allocatedBytes_},{"budgetBytesPerEye",budgetBytes_},{"clears",clears_},{"copies",copies_},{"failures",failures_},{"failureWitnesses",failureWitnesses_},
        {"connectedComputeDispatches",computeDispatches_},{"computeNativeSeedImages",computeSeeds_},{"computeEvents",computeEvents_},
        {"retainedColors",colors},{"auxiliaryColorCount",auxiliaryColors_.size()},{"auxiliaryColorTargets",auxiliaryColorIds_},{"ownedShadowImports",ownedShadowImports_},{"ownedShadowRevision",ownedShadowRevision_},{"colorClears",colorClears_},{"retainedColorReads",retainedColorReads_},{"nativeRetainedColorSeeds",0},
        {"geometryDepthImports",geometryDepthImports_},{"geometryDepthRevision",geometryDepthRevision_},{"residualMaterialDepthDraws",residualDepthDraws_},{"residualMaterialDepthPrograms",residualDepthPrograms_},{"colorOnlyDraws",colorOnlyDraws_},{"nativeCoordinateDraws",nativeCoordinateDraws_},
        {"ownedMainDepth",ownedMainDepth_},{"ownedDepthFailed",ownedDepthFailed_},{"ownedDepthRevision",ownedDepthRevision_},
        {"ownedDepthImports",ownedDepthImports_},{"ownedDepthShaderReads",ownedDepthReads_},{"ownedDepthCopies",ownedDepthCopies_},
        {"ownedDepthFullCopies",ownedDepthFullCopies_},{"ownedDepthFullBytes",ownedDepthFullBytes_},
        {"ownedDepthExtractCopies",ownedDepthExtractCopies_},{"ownedDepthExtractBytes",ownedDepthExtractBytes_},
        {"ownedDepthIntermediateCopies",0},{"ownedDepthCopyPolicy","shader_only_direct_extract"},
        {"sampledDepthImagesPerEye",sampledDepthMaps_[eyes_.First()].Images()},
        {"sampledDepthImageCounts",JSON::array({sampledDepthMaps_[0].Images(),sampledDepthMaps_[1].Images()})},{"geometryDepthPreserved",true},
        {"fullscreenDraws",fullscreenDraws_},{"postEvents",postEvents_},
        {"volumetricHistory",volumetricHistory_?volumetricHistory_->Describe():JSON()},{"ownedHistoryImageImports",historyImports_},
        {"waterHistory",waterHistory_?waterHistory_->Describe():JSON()},{"waterHistoryImports",waterHistoryImports_},
        {"exposureHistory",exposureHistory_?exposureHistory_->Describe():JSON()},{"exposureHistoryImports",exposureHistoryImports_},
        {"alphaHistory",alphaHistory_?alphaHistory_->Describe():JSON()},{"alphaHistoryImports",alphaHistoryImports_},
        {"alphaCurrentClearObserved",alphaCleared_},{"alphaHistoryRead",alphaRead_},
        {"activeEyeMask",eyes_.Mask()},{"peakBytesPerEye",peakBytes_},{"residentImages",maps_[eyes_.First()].Images()},{"retiredScratchImages",retiredScratch_},{"allocationFailure",allocationFailure_},
        {"producerStorage",{{"enabled",bool(producerStorage_)},{"allocations",producerStorage_?producerStorage_->Allocations():0},
            {"reuses",producerStorage_?producerStorage_->Reuses():0},{"rejections",producerStorage_?producerStorage_->Rejections():0},
            {"images",producerStorage_?producerStorage_->Images():0},{"pinned",producerStorage_?producerStorage_->Pinned():0},
            {"bytes",producerStorage_?producerStorage_->Bytes():0},{"continuousProducer",false},{"performanceMeasured",false}}},
        {"producerPrograms",{{"enabled",reusePrograms_},{"preparations",programPreparations_},{"hits",programReuses_},
            {"retainedReuses",programRetainedReuses_},{"epochs",programEpochs_},{"evictions",programEvictions_},
            {"entries",prepared_.size()},{"continuousProducer",false},{"performanceMeasured",false}}},
        {"firstFailure",firstFailure_},{"mainValid",Ready(main_.Get())},{"preparedDrawLayouts",prepared_.size()},{"nativeDepthSeeded",false},
        {"connectedRasterPhase",rasterPhase_},{"phaseOutputAllocations",phaseStores_[1].Allocations()},
        {"phaseOutputSeeds",phaseStores_[1].Seeds()},{"phaseOutputFlushes",phaseStores_[1].Flushes()},{"phaseOutputDraws",phaseStores_[1].Draws()}};}
    bool CommitHistory(){
        if(!volumetricHistory_)return false;
        std::array<Ptr<ID3D11Texture2D>,2> light,depth;
        afw_compact_resources::ImageLeases lightLeases,depthLeases;
        // The unblurred apply output is next frame's input. The opposite
        // ping-pong image is overwritten by V blur for current composition.
        const bool provenance=historyLightOutput_&&historyDepthOutput_&&
            computeOrigins_[historyLightOutput_.Get()]=="volumetric_apply"&&
            computeOrigins_[historyDepthOutput_.Get()]=="volumetric_depth_history";
        if(provenance)for(auto e:eyes_){light[e]=Get(historyLightOutput_.Get(),e);depth[e]=Get(historyDepthOutput_.Get(),e);
            lightLeases[e]=PinProducer(historyLightOutput_.Get(),e);depthLeases[e]=PinProducer(historyDepthOutput_.Get(),e);}
        return volumetricHistory_->Commit(provenance?historyLightOutput_.Get():nullptr,
            provenance?historyDepthOutput_.Get():nullptr,light,depth,lightLeases,depthLeases);
    }
    bool CommitWaterHistory(){
        if(!waterHistory_)return false;
        auto native=waterHistory_->Current();std::array<Ptr<ID3D11Texture2D>,2> eyes;afw_compact_resources::ImageLeases leases;
        const bool produced=failures_.empty()&&Ready(main_.Get())&&native&&
            computeOrigins_[native]=="water_blend_history"&&Ready(native)&&
            (!waterMaterialsEnabled_||waterBlendSourceConnected_);
        if(produced)for(auto e:eyes_){eyes[e]=Get(native,e);leases[e]=PinProducer(native,e);}
        return waterHistory_->Commit(eyes,produced,leases);
    }
    bool CommitExposureHistory(){
        if(!exposureHistory_)return false;
        std::array<Ptr<ID3D11Texture2D>,2> eyes;
        afw_compact_resources::ImageLeases leases;
        const bool produced=exposureOutput_&&computeOrigins_[exposureOutput_.Get()]=="hdr_adapt"&&
            Ready(exposureOutput_.Get());
        if(produced)for(auto e:eyes_){eyes[e]=Get(exposureOutput_.Get(),e);leases[e]=PinProducer(exposureOutput_.Get(),e);}
        return exposureHistory_->Commit(produced?exposureOutput_.Get():nullptr,eyes,leases);
    }
    bool CommitAlphaHistory(){
        if(!alphaHistory_)return false;
        std::array<Ptr<ID3D11Texture2D>,2> eyes;
        afw_compact_resources::ImageLeases leases;
        const bool produced=alphaOutput_&&alphaCleared_&&Ready(alphaOutput_.Get());
        if(produced)for(auto e:eyes_){eyes[e]=Get(alphaOutput_.Get(),e);leases[e]=PinProducer(alphaOutput_.Get(),e);}
        return alphaHistory_->Commit(produced?alphaOutput_.Get():nullptr,eyes,leases);
    }
    JSON CompareAlphaHistory(ID3D11DeviceContext* c){
        afw_gpu_replay::DiagnosticScope diagnostic;
        JSON results=JSON::array();
        if(!alphaHistory_||!alphaOutput_||!alphaCleared_)return results;
        Ptr<ID3D11Device> d;c->GetDevice(&d);
        // The first general color consumer precedes alpha production. Compare
        // this output only after its current-frame clear and all alpha draws.
        for(auto eye:eyes_){
            JSON result={{"target",3},{"eye",eye},{"available",false}};
            if(auto compact=Get(alphaOutput_.Get(),eye)){
                auto reference=Scratch(d.Get(),compact);
                if(reference&&Crop(c,alphaOutput_.Get(),reference.Get(),eye)){
                    result["comparison"]=SceneComparison::Compare(c,reference.Get(),compact);
                    result["available"]=result["comparison"].value("available",false);
                }
            }
            results.push_back(std::move(result));
        }
        return results;
    }
    JSON CompareColors(ID3D11DeviceContext* c){
        afw_gpu_replay::DiagnosticScope diagnostic;
        JSON results=JSON::array();Ptr<ID3D11Device> d;c->GetDevice(&d);
        for(auto [r,id]:colors_)for(auto eye:eyes_){
            JSON result={{"target",id},{"eye",eye},{"available",false}};
            if(auto compact=Get(r,eye)){
                Ptr<ID3D11Texture2D> native;r->QueryInterface(IID_PPV_ARGS(&native));auto reference=Scratch(d.Get(),compact);
                if(reference&&Crop(c,native.Get(),reference.Get(),eye))result["comparison"]=SceneComparison::Compare(c,reference.Get(),compact);
                result["available"]=result.contains("comparison")&&result["comparison"].value("available",false);
            }results.push_back(std::move(result));
        }return results;
    }
    JSON CompareAuxiliaryColor(ID3D11DeviceContext* c,ID3D11Texture2D* source,UINT id){
        afw_gpu_replay::DiagnosticScope diagnostic;
        JSON results=JSON::array();if(!source||!auxiliaryColors_.contains(source))return results;
        Ptr<ID3D11Device> d;c->GetDevice(&d);
        for(auto eye:eyes_){
            JSON row={{"target",id},{"eye",eye},{"available",false}};
            if(auto compact=Get(source,eye)){
                auto reference=Scratch(d.Get(),compact);
                if(reference&&Crop(c,source,reference.Get(),eye)){
                    row["comparison"]=SceneComparison::Compare(c,reference.Get(),compact);
                    row["available"]=row["comparison"].value("available",false);
                }
            }
            results.push_back(std::move(row));
        }return results;
    }
    void Operation(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,const afw_native_resource::Operation& op){
        if(!main_||!maps_[eyes_.First()].Generation())return;witness_={{"operation",unsigned(op.kind)}};using K=afw_native_resource::Kind;
        pinned_.clear();pinned_.insert(op.source);pinned_.insert(op.destination);Pin(op.view);
        Ptr<ID3D11Resource> destination=op.destination;if(op.view)op.view->GetResource(&destination);
        if(waterMaterialsEnabled_&&(destination==waterOutput_||op.kind==K::CommandList)&&op.kind!=K::Unmap&&!(op.kind==K::Map&&op.map==D3D11_MAP_READ)){
            waterMaterialFailed_=true;++failures_["water_material_external_write"];
        }
        if(waterInputsEnabled_){
            waterInputs_.Invalidate(op);
            if(op.kind==K::Copy){
                std::array<ID3D11Texture2D*,2> owned{Get(op.source,0),Get(op.source,1)};
                waterInputs_.Capture(c,rules,slots,op,owned);
            }
        }
        if(op.kind==K::CommandList){if(waterHistory_)waterHistory_->Reject("command_list");for(auto& [r,v]:valid_)v=false;++failures_["command_list"];return;}
        if(waterHistory_&&waterHistory_->Owns(destination.Get())){
            if(op.kind==K::Unmap||(op.kind==K::Map&&op.map==D3D11_MAP_READ))return;
            if(op.kind!=K::ClearColor){waterHistory_->Reject("unexpected_history_write");Fail(destination.Get(),"water_history_external_write");return;}
            auto view=static_cast<ID3D11RenderTargetView*>(op.view);
            if(!waterHistory_->Clear(view,static_cast<const float*>(op.data))){Fail(destination.Get(),"water_history_clear");return;}
            std::array<Ptr<ID3D11RenderTargetView>,2> views;
            for(auto e:eyes_)if(!maps_[e].Resolve(view,views[e])){
                waterHistory_->Reject("clear_view");Fail(destination.Get(),"water_history_clear_view");return;
            }
            for(auto e:eyes_){phaseStores_[e].Invalidate(maps_[e].Texture(destination.Get()));
                c->ClearRenderTargetView(views[e].Get(),static_cast<const float*>(op.data));}
            valid_[destination.Get()]=true;++colorClears_;return;
        }
        if(op.kind==K::ClearColor&&(colors_.contains(destination.Get())||auxiliaryColors_.contains(destination.Get()))){
            auto native=static_cast<ID3D11RenderTargetView*>(op.view);D3D11_RENDER_TARGET_VIEW_DESC desc{};native->GetDesc(&desc);
            if(!op.data||desc.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||desc.Texture2D.MipSlice){Fail(destination.Get(),"color_clear_contract");return;}
            std::array<Ptr<ID3D11RenderTargetView>,2> views;
            for(auto e:eyes_)if(!maps_[e].Resolve(native,views[e])){Fail(destination.Get(),"color_clear_view");return;}
            for(auto e:eyes_){phaseStores_[e].Invalidate(maps_[e].Texture(destination.Get()));c->ClearRenderTargetView(views[e].Get(),static_cast<const float*>(op.data));}
            valid_[destination.Get()]=true;
            if(alphaHistory_&&destination.Get()==alphaOutput_.Get())alphaCleared_=true;
            ++colorClears_;return;
        }
        if(op.kind==K::ClearDepth&&destination==main_){
            if(sampledDepthValid_.contains(main_.Get()))sampledDepthValid_[main_.Get()]=false;
            auto native=static_cast<ID3D11DepthStencilView*>(op.view);D3D11_DEPTH_STENCIL_VIEW_DESC desc{};native->GetDesc(&desc);
            const UINT required=desc.Format==DXGI_FORMAT_D32_FLOAT?D3D11_CLEAR_DEPTH:D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL;
            if(!op.data||desc.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||desc.Texture2D.MipSlice||desc.Flags||
                (op.flags&~required)||!op.flags){Fail(destination.Get(),"clear_contract");return;}
            if((op.flags&required)!=required&&!Ready(main_.Get())){Fail(destination.Get(),"partial_initial_clear");return;}
            std::array<Ptr<ID3D11DepthStencilView>,2> views;
            for(auto e:eyes_)if(!maps_[e].Resolve(native,views[e])){Fail(destination.Get(),"clear_view");return;}
            for(auto e:eyes_){auto image=maps_[e].Texture(destination.Get());phaseStores_[e].Flush(image);phaseStores_[e].Invalidate(image);c->ClearDepthStencilView(views[e].Get(),op.flags,*static_cast<const float*>(op.data),UINT8(op.x));}
            valid_[main_.Get()]=true;++clears_;return;
        }
        if(op.kind==K::Copy&&Ready(op.source)){
            Ptr<ID3D11Texture2D> t;if(destination)destination.As(&t);
            D3D11_TEXTURE2D_DESC copied{};if(t)t->GetDesc(&copied);
            if((!(copied.BindFlags&D3D11_BIND_DEPTH_STENCIL)&&!colors_.contains(destination.Get())&&!valid_.contains(destination.Get()))||!Own(t.Get(),rules,slots)){if(valid_.contains(destination.Get()))Fail(destination.Get(),"copy_target");return;}
            for(auto e:eyes_){phaseStores_[e].Flush(maps_[e].Texture(op.source));phaseStores_[e].Invalidate(maps_[e].Texture(destination.Get()));
                if(!maps_[e].Copy(c,destination.Get(),op.source)){Fail(destination.Get(),"copy_contract");return;}}
            if(ownedMainDepth_&&sampledDepthMaps_[eyes_.First()].Contains(op.source)){
                auto found=sampledDepthValid_.find(op.source);
                if(ownedDepthFailed_||found==sampledDepthValid_.end()||!found->second||!OwnSampledDepth(c,t.Get())){
                    RejectOwnedMainDepth();return;
                }
                for(auto eye:eyes_)if(!sampledDepthMaps_[eye].Copy(c,destination.Get(),op.source)){RejectOwnedMainDepth();return;}
                sampledDepthValid_[destination.Get()]=true;++ownedDepthCopies_;
            }else if(sampledDepthValid_.contains(destination.Get())){
                RejectOwnedMainDepth();return;
            }
            valid_[destination.Get()]=true;
            if(computeOrigins_.contains(op.source))computeOrigins_[destination.Get()]=computeOrigins_.at(op.source);
            else computeOrigins_.erase(destination.Get());
            if(volumetricHistory_&&historyLightOutput_&&op.source==main_.Get()&&
                std::any_of(slots.begin(),slots.end(),[&](const auto& s){return s.kind==afw_native_targets::Kind::Depth&&s.id==1&&s.texture.Get()==destination.Get();})){
                historyDepthOutput_=t;computeOrigins_[destination.Get()]="volumetric_depth_history";
            }
            ++copies_;return;
        }
        if(valid_.contains(destination.Get())&&op.kind!=K::Unmap&&!(op.kind==K::Map&&op.map==D3D11_MAP_READ)){
            if(sampledDepthValid_.contains(destination.Get()))RejectOwnedMainDepth();
            Fail(destination.Get(),"unsupported_resource_write");
        }
    }
    bool DrawMaterialDepth(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,
        const std::map<std::string,Program>& programs,const JSON& state,const JSON& command,const UploadReader& reader){
        const auto hash=state.at("ps").at("sha256").get<std::string>();
        auto found=programs.find(hash);
        const auto effects=afw_native_mirror::QueryDrawEffects::Inspect(c);
        auto reject=[&](){Fail(main_.Get(),"residual_material_depth_contract");return false;};
        if(found==programs.end()||(!effects.depth&&!effects.stencil)||effects.uav||effects.streamOutput)return reject();
        Ptr<ID3D11PixelShader> originalPixel;UINT classes=0;c->PSGetShader(&originalPixel,nullptr,&classes);
        if(classes)return reject();
        Ptr<ID3D11BlendState> blend;c->OMGetBlendState(&blend,nullptr,nullptr);
        if(blend){D3D11_BLEND_DESC desc{};blend->GetDesc(&desc);if(desc.AlphaToCoverageEnable)return reject();}
        auto cached=residualPixels_.find(hash);
        if(cached==residualPixels_.end()){
            const auto& source=found->second;
            ResidualPixel item;item.program.original=source.depthOnly;item.program.probeRasterPhase=source.probeRasterPhase;
            if(source.depthOnly.empty()||!afw_compact_shader::DepthOnlyCompatible(source.original,source.depthOnly))return reject();
            Digest identity{};if(!afw_compact_shader::Hash(source.depthOnly,identity))return reject();
            for(auto eye:eyes_){
                const auto& bytes=source.residualDepthCameras[eye];
                if(bytes.empty()||!afw_compact_shader::DepthOnlyCompatible(source.depthOnly,bytes))return reject();
                auto key=source.cameras[eye].key;key.nativeCode=identity;
                item.program.cameras[eye]={key,eye,bytes};
            }
            Ptr<ID3D11Device> device;c->GetDevice(&device);
            if(FAILED(device->CreatePixelShader(source.depthOnly.data(),source.depthOnly.size(),nullptr,&item.shader)))return reject();
            Ptr<ID3D11ShaderReflection> reflection;
            if(!afw_compact_shader::Reflection(source.depthOnly,afw_compact_shader::Stage::Pixel,reflection))return reject();
            D3D11_SHADER_DESC desc{};reflection->GetDesc(&desc);item.bindings=JSON::array();
            for(UINT i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC binding{};
                if(FAILED(reflection->GetResourceBindingDesc(i,&binding)))return reject();
                for(UINT k=0;k<binding.BindCount;++k)item.bindings.push_back({{"type",UINT(binding.Type)},
                    {"slot",binding.BindPoint+k},{"name",binding.Name}});
            }
            cached=residualPixels_.emplace(hash,std::move(item)).first;
        }
        struct Restore {
            ID3D11DeviceContext* c;std::array<Ptr<ID3D11RenderTargetView>,8> rt;
            Ptr<ID3D11DepthStencilView> depth;Ptr<ID3D11PixelShader> pixel;
            ~Restore(){std::array<ID3D11RenderTargetView*,8> raw{};
                for(UINT i=0;i<8;++i)raw[i]=rt[i].Get();c->OMSetRenderTargets(8,raw.data(),depth.Get());c->PSSetShader(pixel.Get(),nullptr,0);}
        } restore{c};
        std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),&restore.depth);
        for(UINT i=0;i<8;++i)restore.rt[i].Attach(raw[i]);restore.pixel=originalPixel;
        if(!restore.depth||Texture(restore.depth.Get())!=main_)return reject();
        c->OMSetRenderTargets(0,nullptr,restore.depth.Get());c->PSSetShader(cached->second.shader.Get(),nullptr,0);
        auto residualState=state;residualState["ps"]["bindings"]=cached->second.bindings;
        residualState["ps"]["sha256"]=afw_compact_shader::Hex(cached->second.program.cameras[0].key.nativeCode);
        const auto before=draws_,colorBefore=colorDraws_+colorOnlyDraws_;
        Draw(c,rules,slots,programs,residualState,command,reader,&cached->second.program);
        if(!failures_.empty()||draws_!=before+1||colorDraws_+colorOnlyDraws_!=colorBefore)return reject();
        ++residualDepthDraws_;++residualDepthPrograms_[hash];return true;
    }
    void Draw(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,const std::map<std::string,Program>& programs,
        const JSON& state,const JSON& command,const UploadReader& reader,const Program* residualPixel=nullptr){
        if(!main_)return;
        PinCommand(c,state);
        if(state.value("kind","")=="compute"){
            if(!colors_.empty()&&state.contains("cs")&&state["cs"].is_object()){
                const auto program=programs.find(state["cs"].value("sha256",std::string()));
                if(program!=programs.end()&&!program->second.connectedCompute.empty()){
                    if(program->second.connectedCompute=="copy_region")CopyCompute(c,rules,slots,program->second,command,reader);
                    else if(program->second.connectedCompute=="volumetric_blur_h"||program->second.connectedCompute=="volumetric_blur_v")
                        VolumetricBlur(c,rules,slots,program->second,command,reader);
                    else if(program->second.connectedCompute=="ssr_blur_h"||program->second.connectedCompute=="ssr_blur_v")
                        ReflectionBlur(c,rules,slots,program->second,command,reader);
                    else Compute(c,rules,slots,program->second,command,reader);return;
                }
            }
            // A compute writer not reproduced by this raster stream poisons
            // only the retained outputs it can write, never claims success.
            if(colors_.empty())return;
            witness_={{"command",command},{"stage","compute"}};
            if(!state.contains("cs")||!state["cs"].is_object()||!state["cs"].contains("bindings")){
                for(auto& [r,v]:valid_)Fail(r,"unknown_compute_outputs");return;}
            for(const auto& b:state["cs"]["bindings"]){
                if(!UnorderedAccessBinding(b))continue;
                Ptr<ID3D11UnorderedAccessView> u;c->CSGetUnorderedAccessViews(b.at("slot"),1,&u);
                Ptr<ID3D11Resource> r;if(u)u->GetResource(&r);if(valid_.contains(r.Get()))Fail(r.Get(),"unreplayed_compute_writer");
            }return;
        }
        if(state.value("kind","")!="raster")return;
        if(!colors_.empty()){
            if(state.contains("ps")&&state["ps"].is_object()&&state["ps"].contains("bindings")){
                for(const auto& b:state["ps"]["bindings"]){
                    if(!UnorderedAccessBinding(b))continue;
                    Ptr<ID3D11UnorderedAccessView> u;c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,b.at("slot"),1,&u);
                    Ptr<ID3D11Resource> r;if(u)u->GetResource(&r);if(valid_.contains(r.Get()))Fail(r.Get(),"unreplayed_pixel_uav_writer");
                }
            }else if(afw_native_mirror::QueryDrawEffects::Inspect(c).uav){
                for(auto& [r,v]:valid_)Fail(r,"unknown_pixel_uav_outputs");
            }
        }
        const PostContract* postContract=nullptr;
        if(!residualPixel&&state.contains("ps")&&state["ps"].is_object()){
            auto pi=programs.find(state["ps"].value("sha256",std::string()));
            if(pi!=programs.end())postContract=FindPostContract(pi->second.connectedRaster);
        }
        const bool hdr=postContract&&HDRPass(postContract->name);
        const bool bloom=postContract&&BloomPass(postContract->name);
        const bool reflection=postContract&&(postContract->name=="normal_downsample"||postContract->name=="ssr_raytrace");
        const bool nativeVolume=nativeVolumetricSampling_&&postContract&&(postContract->name=="volumetric_apply"||postContract->name=="volumetric_composite");
        const bool nativeTerminal=nativeTerminalSampling_&&postContract&&NativeScreenPass::Terminal(postContract->name);
        const bool nativeHDR=nativeHDRSampling_&&(hdr||bloom);UINT hdrNativeTarget=UINT_MAX;
        const bool reduced=hdr||bloom||reflection;BloomUpload bloomUpload;
        ReflectionSampling reflectionSampling,exposureSampling;JSON reflectionDetails;
        afw_compact_raster::NativeExtent hdrExtent{};
        Ptr<ID3D11DepthStencilView> depth;c->OMGetRenderTargets(0,nullptr,&depth);auto t=Texture(depth.Get());
        const auto effects=afw_native_mirror::QueryDrawEffects::Inspect(c);
        std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(UINT(raw.size()),raw.data(),nullptr);
        std::array<Ptr<ID3D11RenderTargetView>,8> targets;std::set<ID3D11Resource*> affectedColors;
        for(size_t i=0;i<raw.size();++i){targets[i].Attach(raw[i]);auto image=Texture(raw[i]);
            if(effects.color&&postContract&&postContract->newOutput&&image&&
                std::any_of(slots.begin(),slots.end(),[&](const auto& s){return s.kind==afw_native_targets::Kind::Color&&PostOutputTarget(*postContract,s.id)&&s.texture==image;}))
                valid_.try_emplace(image.Get(),false);
            if(effects.color&&valid_.contains(image.Get()))affectedColors.insert(image.Get());}
        if(nativeHDR||nativeTerminal)for(const auto& slot:slots)if(slot.kind==afw_native_targets::Kind::Color&&slot.texture==Texture(targets[0].Get()))hdrNativeTarget=slot.id;
        const bool waterWriter=waterMaterialsEnabled_&&Texture(targets[0].Get())==waterOutput_;
        const bool waterMaterial=waterWriter&&state.contains("ps")&&state["ps"].is_object()&&WaterInputs::Material(state["ps"].value("sha256",std::string()));
        if(waterNativeSampling_&&postContract&&postContract->name=="water_blend"&&
            !waterNative_.Export(c,"water_material",[&](ID3D11Texture2D* image){return WaterExportImage(image);})){Fail(waterOutput_.Get(),"water_native_export");return;}
        JSON waterOutput;
        if(waterMaterial){
            waterOutput=WaterOutputContract::Inspect(c,targets[0].Get());
            auto found=std::find_if(waterOutputStates_.begin(),waterOutputStates_.end(),[&](const auto& row){return row["state"]==waterOutput;});
            if(found!=waterOutputStates_.end())(*found)["draws"]=(*found)["draws"].template get<unsigned>()+1;
            else if(waterOutputStates_.size()<16)waterOutputStates_.push_back({{"state",waterOutput},{"draws",1}});
        }
        if(waterWriter)affectedColors.insert(waterOutput_.Get());
        if(waterInputsEnabled_&&state.contains("ps")&&state["ps"].is_object()){
            const auto hash=state["ps"].value("sha256",std::string());
            if(WaterInputs::Material(hash)){
                auto target=Texture(targets[0].Get());
                const bool waterTarget=std::any_of(slots.begin(),slots.end(),[&](const auto& s){return s.kind==afw_native_targets::Kind::Color&&s.id==88&&s.texture==target;});
                if(waterTarget){
                    waterRefractionView_.Reset();c->PSGetShaderResources(1,1,&waterRefractionView_);
                    bool reflections=true;
                    for(UINT slot:{10u,11u}){Ptr<ID3D11ShaderResourceView> view;c->PSGetShaderResources(slot,1,&view);auto image=Texture(view.Get());
                        reflections&=image&&Ready(image.Get())&&computeOrigins_[image.Get()]==(slot==10?"ssr_blur_v":"ssr_raytrace");}
                    waterInputs_.ObserveMaterial(waterRefractionView_.Get(),reflections);
                    if(auto program=programs.find(hash);program!=programs.end())waterInputs_.ObserveConstants(c,hash,program->second,reader);
                }
            }
            if(postContract&&postContract->name=="water_blend"){
                Ptr<ID3D11ShaderResourceView> mask;c->PSGetShaderResources(4,1,&mask);
                if(imageComparisons_)waterInputs_.Audit(c,waterRefractionView_.Get(),Texture(mask.Get()).Get());
                if(imageComparisons_&&waterMaterialsEnabled_&&waterMaterialAudit_.is_null()){
                    waterMaterialAudit_=JSON::array();Ptr<ID3D11Device> device;c->GetDevice(&device);
                    for(auto e:eyes_){
                        auto image=maps_[e].Texture(waterOutput_.Get());phaseStores_[e].Flush(image);
                        auto native=Scratch(device.Get(),image);auto compactMask=Get(Texture(mask.Get()).Get(),e);
                        JSON row={{"eye",e},{"available",false}};
                        if(native&&compactMask&&Crop(c,waterOutput_.Get(),native.Get(),e)){
                            row["comparison"]=WaterCoverage::Compare(c,native.Get(),image,compactMask);
                            row["available"]=row["comparison"].value("available",false);
                        }waterMaterialAudit_.push_back(row);
                    }
                }
            }
        }
        const bool writesDepth=t&&valid_.contains(t.Get())&&(effects.depth||effects.stencil);

        if(!writesDepth&&affectedColors.empty())return;
        witness_={{"command",command},{"vs",state.value("vs",JSON())},{"ps",state.value("ps",JSON())}};
        // Keep only identities, not the full material/resource snapshot.
        for(const auto stage:{"vs","ps"})if(witness_[stage].is_object())witness_[stage]=witness_[stage].value("sha256",std::string());
        if(waterMaterial)witness_["waterOutput"]=waterOutput;
        auto fail=[&](const char* why){if(waterWriter)waterMaterialFailed_=true;if(writesDepth)Fail(t.Get(),why);for(auto r:affectedColors)Fail(r,why);};
        if(waterWriter&&(!waterMaterial||waterMaterialFailed_)){fail("water_material_writer");return;}
        if(!Ready(main_.Get())){if(!affectedColors.empty())fail("color_depth_provenance");return;}
        if(t!=main_&&!(postContract&&((!t&&postContract->allowsNoDepth)||(t&&Ready(t.Get())&&!effects.depth&&!effects.stencil)))){
            fail("unregistered_copy_writer");return;}
        if(draws_>=(colors_.empty()?2048u:4096u)){fail("draw_budget");return;}
        if(effects.uav||effects.streamOutput){fail("depth_external_side_effect");return;}
        const auto queryState=afw_native_mirror::QueryGuard::Inspect(c);
        if(queryState.Blocked()){
            witness_["queryState"]=afw_native_mirror::QueryGuard::Describe(queryState);
            fail("depth_query");return;
        }
        Ptr<ID3D11Predicate> predicate;c->GetPredication(&predicate,nullptr);if(predicate){fail("depth_predicate");return;}
        const auto kind=command.value("kind",99u),instances=command.value("instances",0u);
        const bool fullscreen=kind==0&&instances==0&&command.value("count",0u)==6&&
            command.value("start",1u)==0&&command.value("base",1)==0&&command.value("firstInstance",1u)==0;
        if(!fullscreen&&((kind!=2&&kind!=3)||instances<2||(instances&1))){fail("depth_draw_kind");return;}
        if(!state.at("vs").is_object()){fail("depth_program_absent");return;}
        auto vi=programs.find(state.at("vs").at("sha256"));
        if(vi==programs.end()){fail("depth_program_unknown");return;}
        const Program& vs=vi->second;const Program* ps=nullptr;
        if(vs.nativeRasterCoordinates&&!NativeRasterPlacement(c,vs,reader)){fail("native_raster_placement");return;}
        if(residualPixel)ps=residualPixel;
        else if(state.at("ps").is_object()){auto pi=programs.find(state.at("ps").at("sha256"));
            if(pi==programs.end()){fail("depth_program_unknown");return;}ps=&pi->second;}
        const bool ownedWaterHistory=waterHistory_&&postContract&&postContract->name=="water_blend";
        const bool ownedWaterBlend=waterMaterialsEnabled_&&postContract&&postContract->name=="water_blend";
        if(ownedWaterBlend&&(!ps||!WaterBlendCoverage::Identity(vs,*ps)||waterMaterialFailed_||!waterMaterialDraws_)){
            fail("water_blend_source_contract");return;
        }
        if(waterHistory_&&std::any_of(affectedColors.begin(),affectedColors.end(),[&](auto r){return waterHistory_->Owns(r);})&&!ownedWaterHistory){
            waterHistory_->Reject("unexpected_history_writer");fail("water_history_writer");return;
        }
        if(ownedWaterHistory){
            Ptr<ID3D11ShaderResourceView> input;c->PSGetShaderResources(1,1,&input);
            auto output=Texture(targets[1].Get());
            witness_["waterHistoryOutput"]=WaterHistory::OutputContract(c,targets[1].Get());
            if(!ps||!WaterBlendCoverage::Identity(vs,*ps)||!waterHistory_->Matches(Texture(input.Get()).Get(),output.Get())||
                !witness_["waterHistoryOutput"]["valid"].get<bool>()||!Ready(output.Get())){
                waterHistory_->Reject("draw_contract");fail("water_history_contract");return;
            }
            for(unsigned i=2;i<targets.size();++i)if(targets[i]){waterHistory_->Reject("extra_output");fail("water_history_extra_output");return;}
        }
        if(waterMaterial){
            std::array<float,3> optics{};
            if(!ps||!waterInputs_.SamplingContract(c,*ps,reader,waterDetailSource_.Enabled()?&optics:nullptr)||effects.depth||effects.stencil){fail("water_material_contract");return;}
            if(waterDetailSource_.Enabled())waterDetailSource_.ObserveOptics(optics);
            for(unsigned i=1;i<targets.size();++i)if(targets[i]){fail("water_material_extra_output");return;}
            if(!waterOutput.value("overwritesRGB",false)){fail("water_material_blend");return;}
        }
        if(fullscreen&&(!ps||ps->connectedRaster.empty()||!postOutputs_.empty())){fail("unregistered_fullscreen_draw");return;}
        if(!fullscreen&&ps&&!ps->connectedRaster.empty()){fail("fullscreen_draw_kind");return;}
        if(fullscreen){
            if(reduced){
                if(hdr&&!HDRDrawContract(c,rules,slots,*postContract,reader)){fail("hdr_draw_contract");return;}
                if(bloom&&!BloomDrawContract(c,rules,slots,postContract->name,reader,bloomUpload)){fail("bloom_draw_contract");return;}
                if(reflection){
                    const bool contract=ReflectionDrawContract(c,rules,slots,*postContract,reader,reflectionDetails);
                    const bool sampler=reflectionSampling.Prepare(c,false,postContract->name=="normal_downsample"?1u:4u);
                    reflectionDetails["sampling"]=reflectionSampling.description;
                    if(!contract||!sampler){
                        if(contract)reflectionDetails["reason"]="sampler";
                        witness_["reflectionContract"]=reflectionDetails;fail("reflection_draw_contract");return;
                    }
                }
                D3D11_TEXTURE2D_DESC d{};Texture(targets[0].Get())->GetDesc(&d);hdrExtent={d.Width,d.Height};
            }
            const auto id=state.at("ps").at("sha256").get<std::string>();
            if(!postContract||id!=postContract->hash){fail("fullscreen_program_contract");return;}
            Ptr<ID3D11ShaderResourceView> input;c->PSGetShaderResources(postContract->sourceSlot,1,&input);auto image=Texture(input.Get());
            auto targetIs=[&](ID3D11Texture2D* t,UINT id){return t&&std::any_of(slots.begin(),slots.end(),[&](const auto& s){
                return s.kind==afw_native_targets::Kind::Color&&s.id==id&&s.texture.Get()==t;});};
            const bool sourceTarget=image&&std::any_of(slots.begin(),slots.end(),[&](const auto& s){
                return unsigned(s.kind)==postContract->sourceKind&&PostSourceTarget(*postContract,s.id)&&s.texture==image;});
            if(!sourceTarget||
                (postContract->sourceConnected&&(!Ready(image.Get())))){fail("fullscreen_source_contract");return;}
            if(postContract->name=="volumetric_composite"&&std::any_of(programs.begin(),programs.end(),[](const auto& p){
                return p.second.connectedRaster=="volumetric_apply";})&&
                (!Ready(image.Get())||computeOrigins_[image.Get()]!="volumetric_blur_v")){
                fail("volumetric_connected_source_missing");return;
            }
            if(!std::any_of(slots.begin(),slots.end(),[&](const auto& s){return s.kind==afw_native_targets::Kind::Color&&
                PostOutputTarget(*postContract,s.id)&&s.texture==Texture(targets[0].Get());})){fail("fullscreen_output_contract");return;}
            if(postContract->name=="volumetric_apply"){
                // The 3D volume remains external. History can be supplied by
                // the preceding compact frame under an explicit trial policy.
                Ptr<ID3D11ShaderResourceView> history,previousDepth,motion;
                c->PSGetShaderResources(1,1,&history);c->PSGetShaderResources(6,1,&previousDepth);
                c->PSGetShaderResources(5,1,&motion);
                auto h=Texture(history.Get()),z=Texture(previousDepth.Get());
                if(!h||h==Texture(targets[0].Get())||(!targetIs(h.Get(),43)&&!targetIs(h.Get(),44))||!targetIs(Texture(motion.Get()).Get(),7)||
                    !std::any_of(slots.begin(),slots.end(),[&](const auto& s){return s.kind==afw_native_targets::Kind::Depth&&s.id==1&&s.texture==z;})){
                    fail("volumetric_history_contract");return;
                }
                if(volumetricHistory_&&(historyLightOutput_||!volumetricHistory_->Matches(h.Get(),z.Get()))){
                    fail("volumetric_history_provenance");return;
                }
                for(UINT slot=2;slot<=4;++slot){Ptr<ID3D11ShaderResourceView> v;c->PSGetShaderResources(slot,1,&v);
                    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};if(v)v->GetDesc(&desc);
                    const auto dimension=slot==2?D3D11_SRV_DIMENSION_TEXTURE3D:slot==3?D3D11_SRV_DIMENSION_TEXTURE1D:D3D11_SRV_DIMENSION_TEXTURE2D;
                    if(!v||desc.ViewDimension!=dimension){fail("volumetric_external_input_contract");return;}}
            }
            if(!postContract->newOutput&&(!Ready(Texture(targets[0].Get()).Get()))){
                fail("fullscreen_destination_provenance");return;
            }
            if(postContract->name!="water_blend")for(unsigned i=1;i<targets.size();++i)if(targets[i]){fail("fullscreen_extra_output");return;}
            // New destinations are full overwrites. Blending into undefined
            // scratch would make a seemingly connected image depend on stale data.
            if(postContract->newOutput){
                Ptr<ID3D11BlendState> blend;c->OMGetBlendState(&blend,nullptr,nullptr);D3D11_BLEND_DESC bd{};
                if(blend){blend->GetDesc(&bd);if(bd.AlphaToCoverageEnable||bd.RenderTarget[0].BlendEnable||bd.RenderTarget[0].RenderTargetWriteMask!=15){fail("fullscreen_overwrite_contract");return;}}
            }
        }
        if(ps&&ps->probeRasterPhase!=rasterPhase_){fail("depth_raster_phase_contract");return;}
        Ptr<ID3D11Device> device;c->GetDevice(&device);Ptr<ID3D11VertexShader> v;Ptr<ID3D11PixelShader> p;Ptr<ID3D11InputLayout> layout;UINT classes=0;
        c->VSGetShader(&v,nullptr,&classes);if(!v||classes){fail("depth_vs");return;}
        c->PSGetShader(&p,nullptr,&classes);if(bool(p)!=bool(ps)||classes){fail("depth_ps");return;}c->IAGetInputLayout(&layout);
        Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,&classes);if(gs||classes){fail("depth_geometry_stage");return;}
        c->HSGetShader(&hs,nullptr,&classes);if(hs||classes){fail("depth_hull_stage");return;}
        c->DSGetShader(&ds,nullptr,&classes);if(ds||classes){fail("depth_domain_stage");return;}
        // A depth producer may also write the G-buffer (e.g. distant terrain).
        // Explicit retained targets carry clear/draw provenance; other color
        // outputs stay scratch. Keep every original output and actual PS.
        // Fixed-function blending cannot feed back into a shader's depth write.
        for(const auto& rt:targets)if(rt){
            auto image=Texture(rt.Get());const bool created=image&&!maps_[eyes_.First()].Contains(image.Get());
            if(!Own(image.Get(),rules,slots,reduced)){fail("depth_color_output");return;}
            if(created)for(auto eye:eyes_){auto& m=maps_[eye];Ptr<ID3D11RenderTargetView> view;
                if(!m.Resolve(rt.Get(),view)){fail("depth_color_view");return;}
                const float zero[4]{};c->ClearRenderTargetView(view.Get(),zero);}
        }
        afw_compact_resources::Inputs inputs;std::set<ID3D11Texture2D*> seeds,historySeeds;
        std::map<ID3D11Texture2D*,JSON> seedReads;
        bool inactiveMaterialSlot=false;
        JSON connectedInputs=JSON::array(),seedInputs=JSON::array();
        for(unsigned stage=0;stage<(ps?2u:1u);++stage)for(const auto& b:state.at(stage?"ps":"vs").at("bindings")){
            if(!ShaderResourceBinding(b))continue;
            const auto slot=b.at("slot").get<UINT>();if(slot>=128){fail("depth_input_slot");return;}inputs.stage[stage].set(slot);
            witness_["input"]={{"stage",stage},{"slot",slot},{"binding",b}};
            auto seedRead=[&](unsigned kind,UINT target){return JSON{{"kind",kind},{"target",target},{"stage",stage},{"slot",slot},
                {"name",b.value("name",std::string())},{"shader",witness_[stage?"ps":"vs"]}};};
            Ptr<ID3D11ShaderResourceView> view;if(stage)c->PSGetShaderResources(slot,1,&view);else c->VSGetShaderResources(slot,1,&view);
            if(waterMaterial&&stage==1&&slot==1){
                if(!view||!eyes_.All([&](auto eye){return waterInputs_.Resolve(view.Get(),eye)!=nullptr;})){fail("water_refraction_missing");return;}
                inputs.stage[stage].reset(slot);continue; // Bound by a scoped owned-snapshot lease below.
            }
            if(!view)continue;Ptr<ID3D11Resource> r;view->GetResource(&r);auto texture=Texture(view.Get());
            if(ownedWaterBlend&&stage==1&&slot==0){
                // This one consumer may use the partial image only after the
                // exact filtered read has been certified below. Do not seed
                // over the owned water or mark it generally valid.
                if(texture!=waterOutput_||!maps_[eyes_.First()].Texture(texture.Get())){
                    fail("water_blend_source_identity");return;
                }
                for(auto e:eyes_)phaseStores_[e].Flush(maps_[e].Texture(texture.Get()));
                connectedInputs.push_back({{"stage",stage},{"slot",slot},{"kind",0},{"target",88},{"domain","filtered_partial_water"}});
                continue;
            }
            if(ownedWaterHistory&&stage==1&&slot==1){
                std::array<Ptr<ID3D11Texture2D>,2> eyes;
                for(auto e:eyes_){eyes[e]=maps_[e].Texture(texture.Get());phaseStores_[e].Invalidate(eyes[e].Get());}
                if(!waterHistory_->Load(c,view.Get(),eyes)){fail("water_history_load");return;}
                valid_[texture.Get()]=true;
                if(waterHistory_->Bootstrap())++nativeInputSeeds_;else ++waterHistoryImports_;
                const UINT id=texture==waterHistoryPair_[0]?89:90;
                JSON input={{"stage",stage},{"slot",slot},{"kind",0},{"target",id},
                    {"domain",waterHistory_->Bootstrap()?"initial_native_water_bootstrap":"previous_compact_water"}};
                (waterHistory_->Bootstrap()?seedInputs:connectedInputs).push_back(input);
                if(waterHistory_->Bootstrap())nativeSeedAudit_.Record(texture.Get(),eyes[eyes_.First()].Get(),JSON::array({seedRead(0,id)}),"initial_water_history",draws_+1);
                continue;
            }
            if(texture){
                afw_compact_resources::Allocation a;
                if(hdr&&postContract->name=="hdr_adapt"&&stage==1&&slot==1){
                    // Never seed from a current reduction level. The first
                    // captured frame may bootstrap; later frames require the
                    // immediately preceding compact HDR adaptation output.
                    if(!rules.Resolve(slots,texture.Get(),a,true)||(a.rule.key.id!=31&&a.rule.key.id!=33)||texture==Texture(targets[0].Get())){
                        fail("hdr_adaptation_history");return;
                    }
                    if(!exposureHistory_){
                        for(auto eye:eyes_)if(!maps_[eye].ReadOnly(r.Get())){fail("hdr_history_ownership");return;}
                        seedInputs.push_back({{"stage",stage},{"slot",slot},{"kind",0},{"target",a.rule.key.id},{"domain","native_four_pixel_exposure_history"}});
                        continue;
                    }
                    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};view->GetDesc(&vd);
                    if(vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||vd.Texture2D.MostDetailedMip||vd.Texture2D.MipLevels!=1||
                        !exposureHistory_->Matches(texture.Get())||(exposureInput_&&exposureInput_!=texture)){
                        fail("hdr_history_provenance");return;
                    }
                    if(!exposureSampling.Prepare(c,false,2)){fail("hdr_history_sampler");return;}
                    if(!Own(a)){fail("hdr_history_allocation");return;}
                    if(!exposureInput_){
                        for(auto e:eyes_){
                            if(exposureHistory_->Bootstrap()){
                                if(!Crop(c,texture.Get(),maps_[e].Texture(texture.Get()),e)){fail("hdr_history_bootstrap");return;}
                            }else if(!exposureHistory_->Import(c,texture.Get(),e,maps_[e].Texture(texture.Get()))){
                                fail("hdr_history_import");return;
                            }
                        }
                        exposureInput_=texture;valid_[texture.Get()]=true;
                        if(exposureHistory_->Bootstrap()){++nativeInputSeeds_;
                            nativeSeedAudit_.Record(texture.Get(),maps_[eyes_.First()].Texture(texture.Get()),JSON::array({seedRead(0,a.rule.key.id)}),"initial_exposure_history",draws_+1);
                        }else ++exposureHistoryImports_;
                    }
                    if(!Ready(texture.Get())){fail("hdr_history_invalidated");return;}
                    JSON input={{"stage",stage},{"slot",slot},{"kind",0},{"target",a.rule.key.id},
                        {"domain",exposureHistory_->Bootstrap()?"initial_native_exposure_bootstrap":"previous_compact_exposure"}};
                    (exposureHistory_->Bootstrap()?seedInputs:connectedInputs).push_back(input);
                    continue;
                }
                const bool waterReflection=waterMaterial&&stage==1&&(slot==10||slot==11);
                const bool reflectionConsumer=fullscreen&&rules.reflections&&postContract->name=="fog_reflections"&&stage==1&&slot==6;
                const bool owned=rules.Resolve(slots,texture.Get(),a,reduced||reflectionConsumer||waterReflection||(fullscreen&&postContract->name=="tonemap"&&stage==1&&(slot==2||(rules.bloomFilters&&slot==0))))||
                    (stage==1&&ps&&ShadowInput(*ps,slot,view.Get(),rules,a));
                if(owned){
                    if(waterReflection&&(a.rule.key.id!=(slot==10?109:110)||!Ready(texture.Get())||
                        computeOrigins_[texture.Get()]!=(slot==10?"ssr_blur_v":"ssr_raytrace"))){fail("water_reflection_provenance");return;}
                    if(reflectionConsumer&&((a.rule.key.id!=109)||!Ready(texture.Get())||computeOrigins_[texture.Get()]!="ssr_blur_v")){
                        fail("reflection_fog_provenance");return;
                    }
                    if(reflection&&stage==1&&postContract->name=="ssr_raytrace"&&slot<3&&
                        (!Ready(texture.Get())||(slot==0&&computeOrigins_[texture.Get()]!="normal_downsample"))){
                        fail("reflection_input_provenance");return;
                    }
                    if(fullscreen&&stage==1&&rules.hdrReduction&&((postContract->name=="tonemap"&&slot==2)||(postContract->name=="bloom_vertical"&&slot==1))&&
                        ((!Ready(texture.Get()))||computeOrigins_[texture.Get()]!="hdr_adapt")){
                        fail("hdr_exposure_provenance");return;
                    }
                    if(fullscreen&&stage==1&&rules.bloomFilters&&
                        ((postContract->name=="tonemap"&&slot==0)||(postContract->name=="bloom_horizontal"&&slot==0))&&
                        ((!Ready(texture.Get()))||computeOrigins_[texture.Get()]!=
                            (postContract->name=="tonemap"?"bloom_horizontal":"bloom_vertical"))){fail("bloom_input_provenance");return;}
                    if(!Own(a)){fail("depth_screen_allocation");return;}
                    const bool history=fullscreen&&postContract->name=="volumetric_apply"&&stage==1&&(slot==1||slot==6);
                    const bool alphaHistory=reflection&&postContract->name=="ssr_raytrace"&&stage==1&&slot==3;
                    if(alphaHistory){
                        // SSR reads last frame's alpha before the current
                        // clear and geometry. Only the initial capture frame
                        // may seed this history from the native texture.
                        if(alphaHistory_){
                            if(texture!=alphaOutput_||alphaCleared_||!alphaHistory_->Matches(texture.Get())){
                                fail("reflection_alpha_history_provenance");return;
                            }
                            if(!alphaRead_){
                                for(auto e:eyes_){
                                    phaseStores_[e].Invalidate(maps_[e].Texture(texture.Get()));
                                    if(alphaHistory_->Bootstrap()){
                                        if(!Crop(c,texture.Get(),maps_[e].Texture(texture.Get()),e)){fail("alpha_bootstrap_copy");return;}
                                    }else if(!alphaHistory_->Import(c,texture.Get(),e,maps_[e].Texture(texture.Get()))){
                                        fail("alpha_history_import");return;
                                    }
                                }
                                if(alphaHistory_->Bootstrap()){++nativeInputSeeds_;
                                    nativeSeedAudit_.Record(texture.Get(),maps_[eyes_.First()].Texture(texture.Get()),JSON::array({seedRead(0,a.rule.key.id)}),"initial_alpha_history",draws_+1);
                                }else ++alphaHistoryImports_;
                                valid_[texture.Get()]=true;alphaRead_=true;
                            }
                            if(!Ready(texture.Get())){fail("alpha_history_invalidated");return;}
                        }else{
                            if(valid_.contains(texture.Get())){fail("reflection_alpha_history_alias");return;}
                            seeds.insert(texture.Get());
                        }
                    }else if(history&&volumetricHistory_&&!volumetricHistory_->Bootstrap()){
                        for(auto e:eyes_){
                            phaseStores_[e].Invalidate(maps_[e].Texture(texture.Get()));
                            if(!volumetricHistory_->Import(c,texture.Get(),slot,e,maps_[e].Texture(texture.Get()))){
                                fail("volumetric_history_import");return;
                            }
                        }
                        valid_[texture.Get()]=true;computeOrigins_[texture.Get()]="previous_volumetric_history";++historyImports_;
                    }else if(history){seeds.insert(texture.Get());historySeeds.insert(texture.Get());}
                    else if(a.rule.native.BindFlags&D3D11_BIND_DEPTH_STENCIL){
                        if(!Ready(texture.Get())){fail("depth_input_provenance");return;}
                    }else if(valid_.contains(texture.Get())){
                        if(!Ready(texture.Get())){fail("color_input_provenance");return;}
                        ++retainedColorReads_;
                    }else seeds.insert(texture.Get());
                    if(seeds.contains(texture.Get())){
                        auto& reads=seedReads[texture.Get()];if(reads.is_null())reads=JSON::array();
                        reads.push_back(seedRead(unsigned(a.rule.key.kind),a.rule.key.id));
                    }
                    if(fullscreen){JSON input={{"stage",stage},{"slot",slot},{"kind",unsigned(a.rule.key.kind)},{"target",a.rule.key.id}};
                        if(history)input["domain"]=!volumetricHistory_?"native_temporal_history":
                            volumetricHistory_->Bootstrap()?"initial_native_history_bootstrap":"previous_compact_frame";
                        if(alphaHistory)input["domain"]=!alphaHistory_?"native_previous_alpha_history":
                            alphaHistory_->Bootstrap()?"initial_native_alpha_bootstrap":"previous_compact_alpha";
                        const bool seeded=seeds.contains(texture.Get())||(alphaHistory&&alphaHistory_&&alphaHistory_->Bootstrap());
                        (seeded?seedInputs:connectedInputs).push_back(input);}
                    for(auto e:eyes_)phaseStores_[e].Flush(maps_[e].Texture(texture.Get()));
                    continue;
                }
                D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
                if(reflection||reflectionConsumer||waterReflection){fail("reflection_input_missing");return;}
                if(d.Width==rules.width&&d.Height==rules.height){fail("depth_screen_input");return;}
                if(fullscreen&&rules.bloomFilters&&postContract->name=="tonemap"&&stage==1&&slot==0){fail("bloom_input_missing");return;}
                if(bloom){fail("bloom_input_missing");return;}
                if(fullscreen&&postContract->name=="tonemap"&&stage==1&&(slot==0||slot==2)){
                    const auto found=std::find_if(slots.begin(),slots.end(),[&](const auto& s){
                        return s.kind==afw_native_targets::Kind::Color&&NativeTonemapInput(slot,s.id)&&s.texture==texture;});
                    if(found==slots.end()){
                        fail("fullscreen_native_post_input");return;
                    }
                    seedInputs.push_back({{"stage",stage},{"slot",slot},{"kind",0},{"target",found->id},{"domain","native_stereo"}});
                }
                if(fullscreen&&ps->connectedRaster=="fog_reflections"&&stage==1&&slot==6){
                    // The half-resolution SSR branch is still a native input.
                    // Its PS variant explicitly maps local UV back to this
                    // packed image; it must not be mistaken for a compact SRV.
                    if(d.Width!=rules.width/2||d.Height!=rules.height/2||d.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT||
                        !std::any_of(slots.begin(),slots.end(),[&](const auto& s){return s.kind==afw_native_targets::Kind::Color&&s.id==109&&s.texture==texture;})){
                        fail("fullscreen_ssr_contract");return;
                    }
                    seedInputs.push_back({{"stage",stage},{"slot",slot},{"kind",0},{"target",109},{"domain","native_stereo"}});
                }
            }
            if(stage==1&&slot==6&&ps&&(maps_[eyes_.First()].Contains(r.Get()))){
                const std::string hash=state.at("ps").at("sha256");
                auto [it,created]=inactiveInputs_.try_emplace(hash);
                if(created)it->second.Prepare(*ps);
                JSON proof;const bool inactive=it->second.Evaluate(c,reader,proof);
                witness_["input"]["materialProof"]=proof;
                JSON detail={{"ps",hash},{"slot",slot},{"proof",proof}};
                auto prior=std::find_if(materialAliases_.begin(),materialAliases_.end(),[&](const auto& item){return item["detail"]==detail;});
                if(prior!=materialAliases_.end())(*prior)["draws"]=(*prior)["draws"].template get<unsigned>()+1;
                else if(materialAliases_.size()<32)materialAliases_.push_back({{"detail",detail},{"draws",1}});
                if(!inactive){fail(proof.value("available",false)?"material_alias_active":"material_alias_unproven");return;}
                inputs.stage[stage].reset(slot);inactiveMaterialSlot=true;continue;
            }
            for(auto eye:eyes_)if(!maps_[eye].ReadOnly(r.Get())){fail("depth_input_ownership");return;}
        }
        witness_.erase("input");
        // These non-depth inputs are explicitly native snapshots. Never use
        // scratch color from an earlier depth-only transaction as scene input.
        for(auto image:seeds){for(auto eye:eyes_){
            phaseStores_[eye].Invalidate(maps_[eye].Texture(image));
            if(!Crop(c,image,maps_[eye].Texture(image),eye)){fail("depth_color_input_seed");return;}}
            // History has a declared full-image initialization contract. Publish
            // only after both eyes have copied successfully, so the original-
            // coordinate sampler can resolve this same owned snapshot. Other
            // transient native seeds must not become retained valid inputs.
            if(historySeeds.contains(image)){valid_[image]=true;computeOrigins_[image]="initial_volumetric_history";}
            ++nativeInputSeeds_;
            nativeSeedAudit_.Record(image,maps_[eyes_.First()].Texture(image),seedReads.at(image),"draw_native_input",draws_+1);}
        afw_compact_shared::Upload vu,pu;
        if(!SharedUpload(c,false,vs,reader,vu)||(ps&&!SharedUpload(c,true,*ps,reader,pu))){fail("depth_upload");return;}
        const bool prepareWater=waterNativeSampling_&&waterMaterial;
        const Key key{v.Get(),p.Get(),layout.Get(),UINT(vu.bytes.size()),UINT(pu.bytes.size()),fullscreen,prepareWater,
            vs.cameras[0].key,ps?ps->cameras[0].key:afw_compact_shader::Key{}};auto found=prepared_.find(key);
        if(found==prepared_.end()){
            if(prepared_.size()>=128&&reusePrograms_){
                auto oldest=std::min_element(prepared_.begin(),prepared_.end(),[](const auto& a,const auto& b){return a.second->lastUse<b.second->lastUse;});
                prepared_.erase(oldest);++programEvictions_;
            }
            if(prepared_.size()>=128||!layout||!afw_compact_shader::NoteCreation(v.Get(),afw_compact_shader::Stage::Vertex,vs.original)||
               (ps&&!afw_compact_shader::NoteCreation(p.Get(),afw_compact_shader::Stage::Pixel,ps->original))){fail("depth_cache_identity");return;}
            std::array<afw_input_layout::Element,32> metadata{};UINT bytes=sizeof(metadata);
            if(FAILED(layout->GetPrivateData(afw_input_layout::Layout,&bytes,metadata.data()))||!bytes||bytes%sizeof(metadata[0])||bytes>sizeof(metadata)){fail("depth_layout");return;}
            std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
            for(UINT i=0;i<bytes/sizeof(metadata[0]);++i){const auto& e=metadata[i];if(!memchr(e.semantic,0,sizeof(e.semantic))){fail("depth_semantic");return;}
                elements.push_back({e.semantic,e.index,DXGI_FORMAT(e.format),e.slot,e.offset,D3D11_INPUT_CLASSIFICATION(e.classification),e.step});}
            auto entry=std::make_unique<Prepared>(device.Get());entry->sequence=entry->waterSequence=eyes_.First();
            entry->noPixel=!ps;entry->fullscreen=fullscreen;
            bool ok=false;
            if(fullscreen)ok=entry->post.Prepare(entry->bank,device.Get(),v.Get(),p.Get(),layout.Get(),elements,vs.original,ps->original,ps->cameras,UINT(pu.bytes.size()));
            else if(ps)ok=entry->pass.Prepare(entry->bank,device.Get(),v.Get(),p.Get(),layout.Get(),elements,vs.original,ps->original,vs.cameras,ps->cameras,
                UINT(vu.bytes.size()),UINT(pu.bytes.size()),generation_);
            else ok=entry->vertex.Prepare(entry->bank,device.Get(),v.Get(),layout.Get(),elements,vs.original,vs.cameras[0],vs.cameras[1],generation_)&&
                entry->dimensions.Prepare(device.Get(),afw_compact_shader::Stage::Vertex,vs.original,UINT(vu.bytes.size()));
            if(!ok){fail("depth_prepare");return;}
            if(prepareWater&&(!vs.nativeRasterCoordinates||
                !entry->waterVertex.Prepare(entry->waterBank,device.Get(),v.Get(),layout.Get(),elements,
                    vs.original,vs.cameras[0],vs.cameras[1],generation_))){fail("water_native_vertex_prepare");return;}
            entry->waterPrepared=prepareWater;entry->waterKey=vs.cameras[0].key;
            // Both immutable variants are prepared together so alternating
            // the real eye never adds work to a reused entry.
            if(ps&&!ps->nativeRasterPixels[0].empty())for(unsigned eye=0;eye<2;++eye){
                const auto& code=ps->nativeRasterPixels[eye];
                if(code.empty()||FAILED(device->CreatePixelShader(code.data(),code.size(),nullptr,&entry->nativeWaterPixels[eye]))){fail("native_water_prepare");return;}
            }
            if(!fullscreen)entry->required.push_back(vs.cameras[0].key);if(ps)entry->required.push_back(ps->cameras[0].key);
            found=prepared_.emplace(key,std::move(entry)).first;
            ++programPreparations_;
        }else ++programReuses_;
        auto& entry=*found->second;
        if(entry.generation!=generation_){
            const bool reused=entry.generation!=0;
            if(!entry.BeginGeneration(generation_,eyes_)){prepared_.erase(found);fail("depth_program_epoch");return;}
            ++programEpochs_;if(reused)++programRetainedReuses_;
        }
        entry.lastUse=++programClock_;
        const bool waterControl=waterControlEnabled_&&(waterMaterial||ownedWaterBlend);
        if(waterControl){
            auto resolve=[&](ID3D11Texture2D* t){return WaterControlImage(t);};
            if(ownedWaterBlend&&!waterControl_.Capture(c,"water_material",resolve)){fail("water_control_material_capture");return;}
            if(!waterControl_.Replay(c,waterMaterial?"water_material":"water_blend",state,command,
                nativeGeometryDepth_,geometryDepthRevision_,rules.width,rules.height,resolve)){
                fail("water_control_replay");return;
            }
        }
        const bool repeatTone=referenceControls_&&nativeTerminal&&postContract->name=="tonemap";
        const bool auditTone=repeatTone&&imageComparisons_;
        JSON toneInitial;
        if(auditTone)toneInitial=NativeRasterStateAudit::Capture(c);
        if(nativeTerminal&&!terminalControl_.Replay(c,std::string(postContract->name),state,command,{},0,rules.width,rules.height,
            [&](ID3D11Texture2D* image){return WaterControlImage(image);},{},hdrNativeTarget)){fail("terminal_control_draw");return;}
        if(auditTone){
            auto after=NativeRasterStateAudit::Capture(c);
            terminalStateAudit_["afterControl"]=NativeRasterStateAudit::Compare(toneInitial,after);
            terminalStateAudit_["initial"]=toneInitial;
        }
        if(nativeHDR&&!hdrRepeatAudit_.Begin(c,NativeScreenPass::StageKey(std::string(postContract->name),hdrNativeTarget))){fail("hdr_audit_begin");return;}
        if(nativeHDR&&!hdrControl_.Replay(c,std::string(postContract->name),state,command,{},0,rules.width,rules.height,
            [&](ID3D11Texture2D* image){return WaterControlImage(image);},{},hdrNativeTarget)){fail("hdr_control_draw");return;}
        if(nativeHDR)hdrRepeatAudit_.Check(c,"afterControl");
        if(nativeVolume&&!volumetricControl_.Replay(c,std::string(postContract->name),state,command,nativeGeometryDepth_,geometryDepthRevision_,
            rules.width,rules.height,[&](ID3D11Texture2D* image){return WaterControlImage(image);})){fail("volumetric_control_draw");return;}
        if(nativeReflectionBatch_&&reflection&&!reflectionControl_.Replay(c,std::string(postContract->name),state,command,{},0,
            rules.width,rules.height,[&](ID3D11Texture2D* image){return WaterControlImage(image);})){fail("reflection_control_draw");return;}
        if(reflection&&!reflectionSampling.Begin(c)){fail("reflection_sampler_begin");return;}
        if(hdr&&postContract->name=="hdr_adapt"&&exposureHistory_&&!exposureSampling.Begin(c)){
            fail("hdr_history_sampler_begin");return;
        }
        Ptr<ID3D11ShaderResourceView> nativeWaterMask;
        if(ownedWaterBlend)c->PSGetShaderResources(4,1,&nativeWaterMask);
        for(auto eye:eyes_){
            if(!entry.bank.BeginFrame(generation_,entry.sequence,eye)){fail("depth_frame");return;}
            DrawBindings bindings;
            if(!bindings.Begin(c,maps_[eye],generation_,inputs,waterMaterial?&waterInputs_:nullptr,
                waterRefractionView_.Get(),eye,inactiveMaterialSlot,SampledDepthMap(eye))){fail("depth_draw_bindings");return;}
            ownedDepthReads_+=bindings.SampledSources();
            const auto plan=entry.Start(c,generation_,eye,roots_[eye].Get(),rules,vu,pu,{instances,command.at("firstInstance")},hdrExtent);
            if(!plan.valid){
                // Capture effective raster state only on rejection. Stored
                // rectangles alone do not say whether scissor testing ran.
                Ptr<ID3D11RasterizerState> rs;c->RSGetState(&rs);D3D11_RASTERIZER_DESC rd{};if(rs)rs->GetDesc(&rd);
                witness_["scissorEnabled"]=bool(rd.ScissorEnable);witness_["physicalEye"]=eye;
                UINT n=16;std::array<D3D11_RECT,16> rectangles{};c->RSGetScissorRects(&n,rectangles.data());
                witness_["scissors"]=JSON::array();for(UINT i=0;i<n;++i)witness_["scissors"].push_back({rectangles[i].left,rectangles[i].top,rectangles[i].right,rectangles[i].bottom});
                fail("depth_begin");return;
            }
            if(ownedWaterBlend){
                Ptr<ID3D11ShaderResourceView> mask;c->PSGetShaderResources(4,1,&mask);
                auto proof=WaterBlendCoverage::Audit(c,maps_[eye].Texture(waterOutput_.Get()),Texture(mask.Get()).Get(),rasterPhase_?eye:0,reader);
                proof["eye"]=eye;waterBlendCoverage_.push_back(proof);
                if(!proof.value("certified",false)){entry.Stop();fail("water_blend_filtered_coverage");return;}
                if(waterEvidence_&&!waterEvidence_->Capture(c,eye,maps_[eye].Texture(waterOutput_.Get()),Texture(mask.Get()).Get(),
                    waterOutput_.Get(),Texture(nativeWaterMask.Get()).Get())){entry.Stop();fail("water_evidence_capture");return;}
                if(waterDetailSource_.Enabled()&&!waterDetailSource_.Observe(1,Texture(nativeWaterMask.Get()).Get(),Texture(mask.Get()).Get(),ContentRevision(Texture(nativeWaterMask.Get()).Get()))){
                    entry.Stop();fail("water_detail_mask_source");return;}
            }
            if((waterNativeSampling_&&(waterMaterial||ownedWaterBlend))||(nativeReflectionBatch_&&reflection)||nativeVolume||nativeHDR||nativeTerminal){
                // Keep the existing per-eye input/coverage validation, but the
                // actual draw below uses original PS math and native addresses.
                entry.Stop();bindings.End();if(!entry.bank.EndFrame()){fail("water_native_validation_end");return;}entry.sequence+=eyes_.Size()==2?1:2;continue;
            }
            const bool nativeWater=waterMaterial&&entry.nativeWaterPixels[eye];
            NativeWaterRaster::Pass waterPass;
            if(nativeWater){
                auto output=maps_[eye].Texture(waterOutput_.Get());
                phaseStores_[eye].Flush(output);phaseStores_[eye].Invalidate(output);
                if(!vs.nativeRasterCoordinates||!nativeGeometryDepth_[eye]||
                    !waterPass.Begin(nativeWater_,c,nativeGeometryDepth_[eye].Get(),entry.nativeWaterPixels[eye].Get(),eye,rules.width/2,rules.height)){
                    entry.Stop();fail("native_water_raster_begin");return;
                }
            }
            RasterPhaseStore::Pass phase;
            if(!nativeWater&&rasterPhase_&&!reduced&&!phase.Begin(phaseStores_[eye],c,rules.width/2,rules.height,eye)){entry.Stop();fail("depth_raster_phase_begin");return;}
            NativeRasterScope coordinates;
            if(!nativeWater&&vs.nativeRasterCoordinates&&!coordinates.Begin(c,rules.width/2,rules.height,eye,rasterPhase_?eye:0)){
                phase.Cancel();entry.Stop();fail("depth_native_raster_begin");return;}
            if(bloom&&!entry.bloom.Begin(c,bloomUpload,eye)){entry.Stop();fail("bloom_constants");return;}
            if(fullscreen)c->DrawIndexed(6,0,0);
            else if(kind==2)c->DrawIndexedInstanced(command.at("count"),plan.compact.instances,command.at("start"),command.at("base"),plan.compact.firstInstance);
            else c->DrawInstanced(command.at("count"),plan.compact.instances,command.at("start"),plan.compact.firstInstance);
            waterPass.Commit();coordinates.End();phase.Commit();entry.Stop();bindings.End();if(!entry.bank.EndFrame()){fail("depth_end");return;}entry.sequence+=eyes_.Size()==2?1:2;
        }
        if(waterNativeSampling_&&(waterMaterial||ownedWaterBlend)){
            if(waterMaterial&&waterDetailSource_.Enabled()){
                Ptr<ID3D11ShaderResourceView> depthView;c->PSGetShaderResources(7,1,&depthView);auto native=Texture(depthView.Get());
                auto opaque=WaterControlImage(native.Get());
                if(!waterDetailSource_.Observe(0,native.Get(),opaque.eyes[eyes_.First()].Get(),opaque.revision)){
                    fail("water_detail_opaque_source");return;}
            }
            if(waterMaterial&&waterEvidence_&&waterEvidence_->WantsRefraction()){
                Ptr<ID3D11ShaderResourceView> depthView;c->PSGetShaderResources(7,1,&depthView);
                auto nativeDepth=Texture(depthView.Get());
                auto opaque=WaterControlImage(nativeDepth.Get());
                for(auto eye:eyes_)if(!waterEvidence_->CaptureRefraction(c,eye,
                    waterInputs_.Resolve(waterRefractionView_.Get(),eye),opaque.eyes[eye].Get(),
                    Texture(waterRefractionView_.Get()).Get(),nativeDepth.Get())){
                    fail("water_refraction_evidence_capture");return;
                }
            }
            auto draw=[&](UINT eye){
                if(ownedWaterBlend){c->DrawIndexed(6,0,0);return true;}
                if(!entry.waterBank.BeginFrame(generation_,entry.waterSequence,eye))return false;
                const afw_compact_work::Extent extent{rules.width/2,rules.height,0,afw_compact_work::Storage::CompactScene,generation_};
                auto plan=entry.waterVertex.Begin(c,entry.waterBank,extent,eye,{instances,command.at("firstInstance")},true);
                if(!plan.valid){entry.waterBank.EndFrame();return false;}
                if(kind==2)c->DrawIndexedInstanced(command.at("count"),plan.compact.instances,command.at("start"),command.at("base"),plan.compact.firstInstance);
                else c->DrawInstanced(command.at("count"),plan.compact.instances,command.at("start"),plan.compact.firstInstance);
                waterCameraInstances_+=plan.compact.instances;entry.waterVertex.End();
                if(!entry.waterBank.EndFrame())return false;entry.waterSequence+=eyes_.Size()==2?1:2;return true;
            };
            if(!waterNative_.Replay(c,waterMaterial?"water_material":"water_blend",state,command,nativeGeometryDepth_,geometryDepthRevision_,
                rules.width,rules.height,[&](ID3D11Texture2D* image){return WaterControlImage(image);},draw)){
                fail("water_native_draw");return;
            }
            if(ownedWaterBlend&&!waterNative_.Export(c,"water_blend",[&](ID3D11Texture2D* image){return WaterExportImage(image);})){
                fail("water_native_blend_export");return;
            }
        }
        if(nativeReflectionBatch_&&reflection){
            reflectionSampling.End();
            auto resolve=[&](ID3D11Texture2D* image){return WaterControlImage(image);};
            auto destination=[&](ID3D11Texture2D* image){return ReflectionOutputImage(image);};
            if(!reflectionNative_.Replay(c,std::string(postContract->name),state,command,{},0,rules.width,rules.height,resolve,
                [&](UINT){c->DrawIndexed(6,0,0);return true;})||
                !reflectionNative_.Export(c,std::string(postContract->name),destination)||!reflectionControl_.Capture(c,std::string(postContract->name),destination)){
                fail("reflection_native_sampling");return;
            }
        }
        if(nativeTerminal){
            const auto name=std::string(postContract->name);
            auto destination=[&](ID3D11Texture2D* image){return ReflectionOutputImage(image);};
            if(auditTone){auto after=NativeRasterStateAudit::Capture(c);
                terminalStateAudit_["afterValidation"]=NativeRasterStateAudit::Compare(toneInitial,after);
                terminalStateAudit_["validated"]=after;}
            if(!terminalNative_.Replay(c,name,state,command,{},0,rules.width,rules.height,
                [&](ID3D11Texture2D* image){return WaterControlImage(image);},[&](UINT){c->DrawIndexed(6,0,0);return true;},hdrNativeTarget)){
                fail("terminal_native_sampling");return;
            }
            // Repeat the original draw before exporting any tone output. It
            // sees the same owned inputs and cannot modify production images.
            if(repeatTone){
                if(auditTone){auto after=NativeRasterStateAudit::Capture(c);
                    terminalStateAudit_["afterProducer"]=NativeRasterStateAudit::Compare(toneInitial,after);}
                if(!terminalRepeat_.Replay(c,name,state,command,{},0,rules.width,rules.height,
                    [&](ID3D11Texture2D* image){return WaterControlImage(image);},{},hdrNativeTarget)){
                    fail("terminal_repeat_draw");return;
                }
                if(auditTone){auto after=NativeRasterStateAudit::Capture(c);
                    terminalStateAudit_["afterRepeat"]=NativeRasterStateAudit::Compare(toneInitial,after);}
                terminalRepeatInputs_=terminalRepeat_.CompareInputs(c,terminalControl_);
                terminalRepeatEarlier_=terminalRepeat_.CompareOutput(c,name,terminalControl_);
            }
            if(!terminalNative_.Export(c,name,destination)||!terminalControl_.Capture(c,name,destination)||
                (repeatTone&&!terminalRepeat_.Capture(c,name,destination))){fail("terminal_native_export");return;}
        }
        if(nativeHDR){
            // The original shader consumes native pixel coordinates and its
            // original sampler/constant state. Validation above never draws.
            exposureSampling.End();
            const auto name=std::string(postContract->name),key=NativeScreenPass::StageKey(name,hdrNativeTarget);
            auto destination=[&](ID3D11Texture2D* image){return ReflectionOutputImage(image);};
            hdrRepeatAudit_.Check(c,"afterValidation");
            if(!hdrNative_.Replay(c,name,state,command,{},0,rules.width,rules.height,
                [&](ID3D11Texture2D* image){return WaterControlImage(image);},[&](UINT){c->DrawIndexed(6,0,0);return true;},hdrNativeTarget)){
                fail("hdr_native_sampling");return;
            }
            hdrRepeatAudit_.Check(c,"afterProducer");
            if(!hdrRepeatAudit_.Repeat(c,name,state,command,rules.width,rules.height,
                [&](ID3D11Texture2D* image){return WaterControlImage(image);},hdrNativeTarget,hdrControl_)||
                !hdrNative_.Export(c,key,destination)||!hdrControl_.Capture(c,key,destination)||
                !hdrRepeatAudit_.Capture(c,destination)){fail("hdr_repeat_sampling");return;}
        }
        if(nativeVolume){
            auto destination=[&](ID3D11Texture2D* image){return ReflectionOutputImage(image);};
            if(!volumetricNative_.Replay(c,std::string(postContract->name),state,command,nativeGeometryDepth_,geometryDepthRevision_,rules.width,rules.height,
                [&](ID3D11Texture2D* image){return WaterControlImage(image);},[&](UINT){c->DrawIndexed(6,0,0);return true;})||
                !volumetricNative_.Export(c,std::string(postContract->name),destination)||!volumetricControl_.Capture(c,std::string(postContract->name),destination)){
                fail("volumetric_native_sampling");return;
            }
        }
        if(waterMaterial)++waterMaterialDraws_;if(ownedWaterBlend)waterBlendSourceConnected_=true;
        if(waterControl&&ownedWaterBlend&&!waterControl_.Capture(c,"water_blend",
            [&](ID3D11Texture2D* t){return WaterControlImage(t);})){fail("water_control_blend_capture");return;}
        if(ownedWaterHistory){
            auto output=Texture(targets[1].Get());
            if(!waterHistory_->Produced(output.Get())){fail("water_history_producer");return;}
            computeOrigins_[output.Get()]="water_blend_history";
        }
        ++draws_;if(effects.color){if(writesDepth)++colorDraws_;else ++colorOnlyDraws_;}
        if(vs.nativeRasterCoordinates)++nativeCoordinateDraws_;
        for(auto r:affectedColors)RecordColorWrite(r);
        if(fullscreen&&postContract->newOutput)for(auto r:affectedColors){valid_[r]=true;computeOrigins_[r]=postContract->name;}
        // A newly published output advances its revision as well as its draw
        // count. Commit the atlas only after both transitions, never one early.
        for(auto r:affectedColors)screenAtlases_.Commit(r,ContentRevision(r));
        if(fullscreen){
            ++fullscreenDraws_;postPending_={{"event","connected_post"},{"pass",ps->connectedRaster},{"command",command},
                {"success",true},{"connectedInputs",connectedInputs},{"nativeSeedInputs",seedInputs},{"performanceMeasured",false}};
            if(reflection)postPending_["reflectionContract"]=reflectionDetails;
            if(ownedWaterHistory){postPending_["waterHistory"]=waterHistory_->Describe();
                postPending_["waterHistoryOutput"]=witness_["waterHistoryOutput"];}
            postPending_["outputTargets"]=JSON::array();
            for(const auto& rt:targets){auto image=Texture(rt.Get());if(!image||!affectedColors.contains(image.Get()))continue;
                postOutputs_.push_back(image);
                for(const auto& s:slots)if(s.texture.Get()==image.Get())postPending_["outputTargets"].push_back({{"kind",unsigned(s.kind)},{"target",s.id}});
            }
            if(postContract->name=="hdr_adapt"&&exposureHistory_){
                exposureOutput_=Texture(targets[0].Get());postPending_["exposureHistory"]=exposureHistory_->Describe();
                postPending_["exposureSampling"]=exposureSampling.description;
            }
            if(postContract->name=="volumetric_apply"){
                postPending_["externalVolumeInput"]=true;
                postPending_["temporalHistoryConnected"]=volumetricHistory_&&!volumetricHistory_->Bootstrap();
                postPending_["historyBootstrap"]=volumetricHistory_&&volumetricHistory_->Bootstrap();
                if(volumetricHistory_){historyLightOutput_=Texture(targets[0].Get());postPending_["historyFrame"]=volumetricHistory_->Describe();}
            }
            postEvents_.push_back(postPending_);
            if(finishedOutput_.Requested()&&nativeTerminal){
                auto native=Texture(targets[0].Get());
                if(!finishedOutput_.Post(c,postContract->name,native.Get(),Get(native.Get(),eyes_.First()),ContentRevision(native.Get())))
                    throw std::runtime_error("trial_finished_output_stage");
            }
        }
    }
};
}
#include "AFWCompactConnectedCompute.h"
#include "AFWCompactCopyCompute.h"
#include "AFWCompactVolumetricBlur.h"
#include "AFWCompactReflections.h"
