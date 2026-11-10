#pragma once
#include "AFWDirectStereoWarp.h"
#include "AFWDirectStereoRequest.h"
#include "AFWRenderPhase.h"
#include "AFWDirectStereoManifest.h"
#include "AFWDirectStereoConstants.h"
#include "AFWDirectStereoTiming.h"
#include "AFWDirectStereoProjection.h"
#include "AFWDirectStereoPost.h"
#include "AFWDirectStereoSourceEvidence.h"
#include "AFWDirectWaterHistory.h"
#include "AFWNativeTargetWitness.h"
#include "AFWReplayQueryGuard.h"
#include "AFWDrawObserver.h"
#include "AFWComputeReadObserver.h"
#include "AFWVolumetricBlur.h"

namespace afw_direct {
// Opt-in performance prototype, independent of the diagnostic image companion.
// Selected native attachments are updated in place. Unsupported/shared work
// remains native. This measures partial reduction, not full pipeline closure.
class Runtime {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11DeviceContext> context_;Ptr<ID3D11Device> device_;
    Ptr<ID3D11Texture2D> main_,depth_,sampledDepth_,ui_,blank_;
    StereoPlans plans_;ProgramPack pack_;Constants constants_;DirectTimer timer_;DirectSchedule schedule_;
    struct ComputeEntry{Ptr<ID3D11ComputeShader> native;std::unique_ptr<StereoCompute> plan;uint32_t magic=0;};
    std::map<ID3D11ComputeShader*,ComputeEntry> compute_;
    std::vector<TimingRow> rows_;
    afw_direct_post::RasterHalf postRaster_;void* renderer_=nullptr;
    afw_blur::Router blur_;uint64_t blurReplaced_=0;
    std::array<std::array<uint64_t,3>,std::size(afw_compact_trial::PostContracts)> postTotals_{};
    std::filesystem::path output_;std::string error_;
    uint32_t frame_=0,width_=0,height_=0,phase_=0;DWORD thread_=0;
    FrameCounts counts_{},previous_{},lastWorld_{};
    bool ready_=false,inPlayer_=false,frameOpen_=false,frameValid_=false,reduce_=false,settled_=false,dirty_=false;
    unsigned eye_=0,submissionMask_=0,lastPhase_=99,lastEpoch_=0;
    uint64_t completed_=0,invalid_=0,seen_=0;
    ProjectionWitness projection_;
    LiveWarp warp_;Ptr<ID3D11Texture2D> warpOutput_;bool withWarp_=false;
    bool continuous_=false,pairedCapture_=false;uint64_t diagnosticPlayerDraws_=0;
    SourceEvidence sourceEvidence_;
    NativeWaterHistory waterHistory_;
    unsigned warpSubmitWitness_=0;
    uint64_t maxWorldCandidates_=0;
    std::array<UINT,3> submitShape_{};bool submitStable_=true;
    std::array<uint64_t,5> menuFrames_{};
    uint32_t hookMask_=0;
    bool targetsReady_=false,hooksReady_=false,legacyInactive_=false,prepared_=false;
    const char* WaitingFor()const{
        if(!ready_)return "initialization";
        if(!error_.empty())return error_.c_str();
        if(phase_!=3)return phase_==0?"gameplay_state_unknown":phase_==1?"main_menu":phase_==2?"loading":"menu_close";
        if(!targetsReady_)return "native_targets";
        if(!hooksReady_)return "hook_coverage";
        if(!legacyInactive_)return "legacy_reduction_still_active";
        if(!projection_.Ready())return "projection_observation";
        if(!submitStable_)return "stable_projection_and_submission";
        if(previous_.candidates<=10)return "qualified_stereo_draws";
        if(previous_.prepare)return "program_preparation";
        if(withWarp_&&!warp_.Ready())return "finished_eye_source_or_camera";
        if(withWarp_&&warpSubmitWitness_!=3)return "finished_eye_submission_contract";
        return schedule_.WaitingFor();
    }

    bool ResourceShape(ID3D11Resource* r)const{
        Ptr<ID3D11Texture2D> t;if(!r||FAILED(r->QueryInterface(IID_PPV_ARGS(&t))))return false;
        D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        return d.Width==width_&&d.Height==height_&&d.ArraySize==1&&d.MipLevels==1&&d.SampleDesc.Count==1;
    }
    bool Targets(void* renderer){
        ID3D11Texture2D *m=nullptr,*d=nullptr,*s=nullptr,*u=nullptr;D3D11_TEXTURE2D_DESC md{},dd{},sd{},ud{};
        if(!afw_native_targets::Borrow(renderer,afw_native_targets::Kind::Color,1,m,md)||!m||
            !afw_native_targets::Borrow(renderer,afw_native_targets::Kind::Depth,0,d,dd)||!d||
            !afw_native_targets::Borrow(renderer,afw_native_targets::Kind::Depth,7,s,sd)||
            !md.Width||(md.Width&1)||md.Width!=dd.Width||md.Height!=dd.Height||md.SampleDesc.Count!=1)return false;
        if(main_.Get()!=m||depth_.Get()!=d||width_!=md.Width||height_!=md.Height){
            main_=m;depth_=d;width_=md.Width;height_=md.Height;schedule_.Preparation(GetTickCount64());}
        afw_native_targets::Borrow(renderer,afw_native_targets::Kind::Color,14,u,ud);
        sampledDepth_=s;ui_=u;return true;
    }
    bool SceneAttachments(){
        std::array<ID3D11RenderTargetView*,8> rt{};Ptr<ID3D11DepthStencilView> ds;
        context_->OMGetRenderTargets(8,rt.data(),&ds);
        bool known=false,shape=true;
        if(ds){Ptr<ID3D11Resource> r;ds->GetResource(&r);known=r.Get()==depth_.Get()||r.Get()==sampledDepth_.Get();
            D3D11_DEPTH_STENCIL_VIEW_DESC v{};ds->GetDesc(&v);shape=known&&ResourceShape(r.Get())&&v.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D&&!v.Texture2D.MipSlice;}
        for(auto* v:rt)if(v){Ptr<ID3D11Resource> r;v->GetResource(&r);D3D11_RENDER_TARGET_VIEW_DESC vd{};v->GetDesc(&vd);
            if(!ds&&r.Get()==main_.Get())known=true;
            // UI geometry uses the world depth buffer but is a separate stereo
            // layer. Sharing a DSV must never admit it into scene reduction.
            shape&=r.Get()!=ui_.Get()&&ResourceShape(r.Get())&&vd.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D&&!vd.Texture2D.MipSlice;v->Release();}
        return shape&&known;
    }
    bool NoGraphicsUAV(){
        std::array<ID3D11UnorderedAccessView*,64> u{};const UINT n=device_->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        context_->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,n,u.data());bool empty=true;
        for(auto* v:u)if(v){empty=false;v->Release();}return empty;
    }
    ComputeEntry* ComputePlan(){
        Ptr<ID3D11ComputeShader> cs;UINT classes=0;context_->CSGetShader(&cs,nullptr,&classes);if(!cs||classes)return nullptr;
        auto i=compute_.find(cs.Get());if(i!=compute_.end())return &i->second;
        if(compute_.size()>=128)return nullptr;ComputeEntry entry;entry.native=cs;
        UINT size=0;cs->GetPrivateData(afw_ui_capture::Bytecode,&size,nullptr);
        if(size&&size<=512*1024){afw_compact_shader::Bytes bytes(size);
            if(SUCCEEDED(cs->GetPrivateData(afw_ui_capture::Bytecode,&size,bytes.data())))for(const auto& p:pack_.computes)if(bytes==p.native){
                auto next=std::make_unique<StereoCompute>();
                if(next->Prepare(device_.Get(),cs.Get(),bytes,p.cameras)){
                    entry.plan=std::move(next);
                    // Native reflection establishes which legacy dispatch branch exists.
                    Ptr<ID3D11ShaderReflection> reflection;afw_compact_shader::Reflection(bytes,afw_compact_shader::Stage::Compute,reflection);
                    D3D11_SHADER_INPUT_BIND_DESC b{};
                    if(SUCCEEDED(reflection->GetResourceBindingDescByName("AFWDeferredEyeV1",&b))&&b.BindPoint==7)entry.magic=0x41465741u;
                    else if(SUCCEEDED(reflection->GetResourceBindingDescByName("AFWBurleyEyeV1",&b))&&b.BindPoint==7)entry.magic=0x41465742u;
                    else entry.plan.reset();
                }break;}
        }
        ++counts_.prepare;schedule_.Preparation(GetTickCount64());
        return &compute_.emplace(cs.Get(),std::move(entry)).first->second;
    }
public:
    bool Initialize(ID3D11DeviceContext* context,const JSON& request){
        if(ready_)return context_.Get()==context;if(!context)return false;
        try{
            continuous_=request.at("kind")=="continuous_gameplay";
            if(continuous_&&(request.value("pairedCapture",false)||request.value("sourceEvidence",false)||
                request.value("sourceEvidenceOffcenterWater",false)||request.value("waterMaterialEvidence",false)))
                throw std::runtime_error("gameplay_diagnostics_forbidden");
            withWarp_=continuous_||request.at("kind")=="render_warp_comparison";
            if(!withWarp_&&request.at("kind")!="render_only_abba")throw std::runtime_error("request_kind");
            if(withWarp_){const auto manifest=JSON::parse(VerifiedFile(request.at("warpPrograms")));warp_.Enable(manifest);schedule_.WithWarp();
                if(manifest.contains("nativeWaterHistory"))waterHistory_.Enable(VerifiedFile(manifest.at("nativeWaterHistory")));}
            if(continuous_)schedule_.Continuous();
            output_=std::filesystem::path(request.at("output").get<std::string>());
            pairedCapture_=request.value("pairedCapture",false);if(pairedCapture_&&!withWarp_)throw std::runtime_error("paired_capture_requires_warp");
            if(pairedCapture_)warp_.EnableEvidence(output_/"captures");
            if(request.value("sourceEvidence",false)){
                if(!withWarp_||pairedCapture_)throw std::runtime_error("source_evidence_request");
                sourceEvidence_.Enable(output_/"source-evidence",request.value("sourceEvidenceOffcenterWater",false));
                if(request.value("waterMaterialEvidence",false)){
                    if(!request.value("sourceEvidenceOffcenterWater",false))throw std::runtime_error("material_evidence_requires_offcenter");
                    const auto manifest=JSON::parse(VerifiedFile(request.at("warpPrograms")));
                    for(const auto& p:manifest.at("waterMaterialEvidence"))
                        sourceEvidence_.MaterialProgram(Digest(p.at("nativeSHA256")),VerifiedFile(p.at("diagnostic")));
                }
            }
            std::filesystem::create_directories(output_);pack_=ProgramPack::Load(request.at("programs"));
            context_=context;context_->GetDevice(&device_);if(!continuous_)rows_.reserve(16000);
            for(auto p:pack_.vertices)if(!plans_.Add(device_.Get(),std::move(p)))throw std::runtime_error("vertex_pack");
            if(!continuous_&&!timer_.Init(context))throw std::runtime_error("timer_initialization");
            ready_=true;Save();return true;
        }catch(const std::exception& e){error_=e.what();Save();return false;}
    }
    bool Initialize(ID3D11DeviceContext* context){
        if(!Requested())return false;
        try{return Initialize(context,JSON::parse(File(Directory()/"AFWDirectStereo.request")));}
        catch(const std::exception& e){error_=e.what();return false;}
    }
    bool Ready()const{return ready_;}
    bool Continuous()const{return continuous_;}
    const char* State()const{return WaitingFor();}
    const std::string& Error()const{return error_;}
    void Hooks(uint32_t mask){hookMask_=mask;}
    void Projection(const std::array<float,8>& fovs){
        projection_.Observe(fovs);
    }
    void Invalidate(){frameValid_=frameOpen_=false;timer_.Cancel();}
    void Resource(ID3D11DeviceContext* c,const afw_native_resource::Operation& op){if(ready_&&c==context_.Get()){constants_.Observe(op);warp_.Resource(op);}}
    void Begin(uint32_t frame,unsigned menuPhase,void* renderer,bool hooksHealthy,bool legacyInactive,uint64_t now=GetTickCount64()){
        if(!ready_||inPlayer_)return;
        if(!continuous_)timer_.Poll([&](const TimingRow& r){if(rows_.size()<16000){rows_.push_back(r);dirty_=true;}});
        const bool previousComplete=frameValid_&&submissionMask_==3;
        timer_.Cancel();blur_.End();blur_.ResetCounts();thread_=GetCurrentThreadId();frame_=frame;phase_=menuPhase;submissionMask_=0;previous_=counts_;counts_={};++seen_;
        renderer_=renderer;const bool targets=Targets(renderer);
        const auto rebases=projection_.Rebases();
        const bool projected=targets&&projection_.Check(width_,height_,schedule_.Epoch()!=0);
        if(!projection_.Stable())error_=projection_.Failure();
        if(projection_.Rebases()!=rebases)schedule_.Preparation(now);
        bool warpReady=true;
        if(withWarp_){
            try{warpReady=targets&&warp_.Prepare(context_.Get(),renderer,width_,height_)&&warp_.Ready()&&warpSubmitWitness_==3;}
            catch(const std::exception& e){warp_.Fail(e.what());}
            if(!warp_.Failure().empty())error_=warp_.Failure();
        }
        const bool prepared=targets&&hooksHealthy&&legacyInactive&&projected&&submitStable_&&previous_.candidates>10&&!previous_.prepare&&warpReady&&
            (!continuous_||previousComplete);
        if(menuPhase<menuFrames_.size())++menuFrames_[menuPhase];
        targetsReady_=targets;hooksReady_=hooksHealthy;legacyInactive_=legacyInactive;prepared_=prepared;
        schedule_.Tick(menuPhase,now,prepared);
        eye_=withWarp_?(frame&1u):schedule_.Eye();reduce_=schedule_.Armed()&&schedule_.Reduced()&&error_.empty();settled_=schedule_.Settled(now);
        if(pairedCapture_)reduce_=schedule_.Armed()&&schedule_.Phase()==3&&error_.empty();
        warpOutput_.Reset();
        if(withWarp_)try{
            warp_.Begin(frame,eye_,schedule_.Armed()&&schedule_.Warp()&&(reduce_||pairedCapture_)&&error_.empty());
            if(pairedCapture_)warp_.EvidenceFrame(frame,eye_,schedule_.Phase()==2?0:schedule_.Phase()==3?1:-1,settled_&&prepared&&menuPhase==3);
        }catch(const std::exception& e){warp_.Fail(e.what());error_=e.what();reduce_=false;}
        if(lastPhase_!=schedule_.Phase()||lastEpoch_!=schedule_.Epoch()||seen_%(continuous_?600:120)==0){
            lastPhase_=schedule_.Phase();lastEpoch_=schedule_.Epoch();Save();}
        frameValid_=menuPhase==3&&targets&&hooksHealthy&&legacyInactive&&projected&&submitStable_&&error_.empty();frameOpen_=frameValid_;inPlayer_=true;
        sourceEvidence_.Begin(context_.Get(),frame,eye_,schedule_.Phase(),frameValid_&&settled_&&prepared&&schedule_.Armed(),reduce_);
        waterHistory_.Begin(frame,eye_,frameValid_&&reduce_);
        // Sample alternate engine frames. Preparation/initial allocations are
        // flagged in the completed row and never accepted as settled timing.
        if(!continuous_&&!pairedCapture_&&!sourceEvidence_.Enabled()&&frameValid_&&schedule_.Armed()&&(withWarp_?frame%3==0:!(frame&1)))timer_.Begin({.frame=frame,.phase=schedule_.Phase(),.eye=eye_,
            .width=width_,.height=height_,.epoch=schedule_.Epoch(),.reduced=reduce_,.settled=settled_});
    }
    void PlayerEnd(){if(!ready_||GetCurrentThreadId()!=thread_)return;inPlayer_=false;
        if(phase_==3){lastWorld_=counts_;maxWorldCandidates_=(std::max)(maxWorldCandidates_,counts_.candidates);}}
    bool InFrame(ID3D11DeviceContext* c)const{return ready_&&frameOpen_&&c==context_.Get()&&GetCurrentThreadId()==thread_;}
    bool Draw(ID3D11DeviceContext* c,const afw_probe::ObservedDraw& draw,bool player=false){
        if(!InFrame(c))return false;
        if(!inPlayer_){
            // Some callers composite UI after player-view returns. Keep the
            // same verified consumer boundary alive until the first Submit.
            if(withWarp_&&submissionMask_==0){const auto* post=afw_direct_post::Find(c,true);UINT w=0,h=0;
                if(post&&std::string_view(post->name)=="ui_composite"&&afw_direct_post::Attachments(c,renderer_,*post,w,h))
                    try{warp_.UI(c);}catch(const std::exception& e){warp_.Fail(e.what());error_=e.what();}
            }return false;
        }
        const double began=continuous_?0:ClockMs();struct CPU{FrameCounts& c;double began;~CPU(){if(began)c.handlerMs+=ClockMs()-began;}} cpu{counts_,began};
        ++counts_.draws;
        if(withWarp_)warp_.WaterMaterial(c,constants_);
        using K=afw_probe::ObservedDraw::Kind;
        if(draw.kind==K::Indexed||draw.kind==K::Vertices){
            const auto* post=afw_direct_post::Find(c,withWarp_);if(!post)return false;
            if(std::string_view(post->name)=="ui_composite"){
                UINT w=0,h=0;
                if(afw_direct_post::Attachments(c,renderer_,*post,w,h))try{warp_.UI(c);}
                    catch(const std::exception& e){warp_.Fail(e.what());error_=e.what();}
                return false; // Native stereo UI composition, never scissored.
            }
            auto& totals=postTotals_[post-afw_compact_trial::PostContracts];++totals[0];
            UINT w=0,h=0;bool created=false;
            const bool attachments=afw_direct_post::Attachments(c,renderer_,*post,w,h);
            bool captureWater=false;
            // A valid water consumer can be observed even when its temporal
            // history producer is intentionally not admitted for reduction.
            if(withWarp_&&std::string_view(post->name)=="water_blend"){
                UINT waterWidth=0,waterHeight=0;
                if(afw_direct_post::Attachments(c,renderer_,*post,waterWidth,waterHeight,afw_direct_post::AttachmentPurpose::WaterSnapshot)){
                    warp_.WaterBlend(c);
                    bool historyCreated=false;
                    const bool historyPrepared=waterHistory_.Prepare(c,depth_.Get(),waterWidth,waterHeight,historyCreated);
                    if(historyCreated){++counts_.prepare;schedule_.Preparation(GetTickCount64());}
                    // Both history target identities are admitted here only
                    // with explicit physical-eye history ownership.
                    bool historyBound=false;
                    if(reduce_&&historyPrepared&&!afw_native_mirror::QueryGuard::Blocked(c)&&postRaster_.Prepare(c,created)){
                        if(created){++counts_.prepare;schedule_.Preparation(GetTickCount64());}
                        if(postRaster_.Begin(c,eye_,waterWidth,waterHeight)){
                            historyBound=waterHistory_.Bind(c,constants_,warp_.CurrentCamera(eye_));
                            if(!historyBound)postRaster_.End();
                        }
                    }
                    if(sourceEvidence_.Active()){
                        ID3D11RenderTargetView* rt[2]{};c->OMGetRenderTargets(2,rt,nullptr);
                        Ptr<ID3D11Resource> r;Ptr<ID3D11Texture2D> t;if(rt[1])rt[1]->GetResource(&r);if(r)r.As(&t);
                        for(auto* v:rt)if(v)v->Release();
                        const UINT target=afw_direct_post::Owned(renderer_,afw_native_targets::Kind::Color,89,t.Get())?89u:90u;
                        sourceEvidence_.BeforeWater(c,constants_,179-target,target,depth_.Get());captureWater=sourceEvidence_.Active();
                        if(const auto* camera=warp_.CurrentCamera(eye_))sourceEvidence_.Camera({
                            {"eye",camera->eye},{"sequence",camera->sequence},{"vp",camera->vp},{"view",camera->view},
                            {"origin",camera->origin},{"previousVP",camera->previousVP},{"previousOrigin",camera->previousOrigin}});
                        if(historyBound)sourceEvidence_.HistoryOverride(waterHistory_.Evidence());
                    }
                    if(historyBound){draw.Replay(c);if(captureWater)sourceEvidence_.AfterWater(c,true);
                        waterHistory_.End(true);postRaster_.End();++counts_.postCandidates;++counts_.postReplaced;++totals[1];
                        counts_.postPixelsAvoided+=uint64_t(waterWidth/2)*waterHeight;return true;}
                }
            }
            // Evidence brackets the original draw exactly once, including the
            // history90 producer which is not admitted to the reduction path.
            auto nativeWater=[&](){if(!captureWater)return false;
                draw.Replay(c);sourceEvidence_.AfterWater(c,false);return true;};
            if(!attachments||afw_native_mirror::QueryGuard::Blocked(c)||
                !postRaster_.Prepare(c,created)){++counts_.postRejected;++totals[2];return nativeWater();}
            if(created){++counts_.prepare;schedule_.Preparation(GetTickCount64());}
            ++counts_.postCandidates;if(!reduce_){
                if(withWarp_&&std::string_view(post->name)=="fullscreen_vr"){
                    draw.Replay(c);try{warp_.World(c);}catch(const std::exception& e){warp_.Fail(e.what());error_=e.what();}return true;
                }return nativeWater();
            }
            if(!postRaster_.Begin(c,eye_,w,h)){++counts_.postRejected;++totals[2];return nativeWater();}
            draw.Replay(c);postRaster_.End();++counts_.postReplaced;++totals[1];
            if(captureWater)sourceEvidence_.AfterWater(c,true);
            if(withWarp_&&std::string_view(post->name)=="fullscreen_vr")try{warp_.World(c);}catch(const std::exception& e){warp_.Fail(e.what());error_=e.what();}
            counts_.postPixelsAvoided+=uint64_t(w/2)*h;return true;
        }
        if((draw.kind!=K::IndexedInstanced&&draw.kind!=K::Instanced)||draw.instances<2||(draw.instances&1))return false;
        const auto before=plans_.Size();const auto found=plans_.FindOrPrepare(c);
        if(plans_.Size()!=before){++counts_.prepare;schedule_.Preparation(GetTickCount64());}
        if(!found.plan){++counts_.unknown;return false;}
        if(!SceneAttachments()){++counts_.targetRejected;++counts_.unadmitted;return false;}
        if(withWarp_)try{warp_.Camera(c,found.plan->NativeCode(),constants_);}
            catch(const std::exception& e){warp_.Fail(e.what());error_=e.what();frameValid_=reduce_=false;}
        if(!constants_.Stereo(c)){++counts_.stereoRejected;++counts_.unadmitted;return false;}
        if(!constants_.LegacyInactive(c,false,found.plan->LegacySlot())){++counts_.legacyRejected;++counts_.unadmitted;return false;}
        if(!NoGraphicsUAV()){++counts_.uavRejected;++counts_.unadmitted;return false;}
        if(afw_native_mirror::QueryGuard::Blocked(c)){++counts_.queries;return false;}
        ++counts_.candidates;if(!reduce_){
            // Diagnostic native reference: retain selected player vertices in
            // an SO-only replay, then let the untouched stereo draw run once.
            // No second material/depth writes and no native partner as input.
            if(pairedCapture_&&warp_.Active()&&player){
                Ptr<ID3D11RenderTargetView> rt;c->OMGetRenderTargets(1,&rt,nullptr);Ptr<ID3D11Resource> r;if(rt)rt->GetResource(&r);
                if(r.Get()==main_.Get()){
                    auto plan=found.plan->Begin(c,eye_,{draw.instances,draw.firstInstance},{true,true,true,true,true,width_,height_});
                    if(!plan.valid){error_="paired_player_plan";warp_.Fail(error_.c_str());return false;}
                    try{auto selected=draw;selected.instances=plan.compact.instances;selected.firstInstance=plan.compact.firstInstance;
                        auto retained=warp_.PlayerDraw(c,found.plan->EyeCode(eye_),selected.count,selected.instances,false);
                        selected.Replay(c);++diagnosticPlayerDraws_;
                    }catch(const std::exception& e){warp_.Fail(e.what());error_=e.what();}
                    found.plan->End();
                }
            }
            if(sourceEvidence_.WantsMaterial(c)){auto evidence=sourceEvidence_.Material(c,constants_);draw.Replay(c);return true;}
            return false;
        }
        auto plan=found.plan->Begin(c,eye_,{draw.instances,draw.firstInstance},{true,true,true,true,true,width_,height_});
        if(!plan.valid){++counts_.planRejected;++counts_.unadmitted;return false;}
        auto selected=draw;selected.instances=plan.compact.instances;selected.firstInstance=plan.compact.firstInstance;
        std::unique_ptr<afw_compact_trial::FinishedFrameGeometry::Lease> retained;
        if(player&&warp_.Active()){
            Ptr<ID3D11RenderTargetView> rt;c->OMGetRenderTargets(1,&rt,nullptr);Ptr<ID3D11Resource> r;if(rt)rt->GetResource(&r);
            if(r.Get()==main_.Get())try{retained=warp_.PlayerDraw(c,found.plan->EyeCode(eye_),selected.count,selected.instances);}
                catch(const std::exception& e){warp_.Fail(e.what());error_=e.what();}
        }
        {auto evidence=sourceEvidence_.Material(c,constants_);selected.Replay(c);}
        retained.reset();found.plan->End();++counts_.replaced;counts_.instancesRemoved+=draw.instances-selected.instances;return true;
    }
    bool ComputeBefore(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch& d,UINT& x,UINT& y,UINT& z){
        if(!InFrame(c)||!inPlayer_)return false;++counts_.dispatches;if(d.indirect)return false;
        // Preserve the accepted full-output vertical blur optimization. It is
        // independent of eye selection: both halves and native bindings remain
        // valid. Admission still verifies exact bytecode, views, CB and grid.
        if(continuous_&&reduce_&&!afw_native_mirror::QueryGuard::Blocked(c)&&blur_.Begin(c,x,y,z,true,main_.Get())){
            ++blurReplaced_;return true;
        }
        auto* p=ComputePlan();if(!p||!p->plan||!constants_.LegacyInactive(c,true,7,p->magic)||afw_native_mirror::QueryGuard::Blocked(c))return false;
        std::array<ID3D11UnorderedAccessView*,8> views{};c->CSGetUnorderedAccessViews(0,8,views.data());
        Ptr<ID3D11Resource> first;bool valid=views[0]!=nullptr;
        for(unsigned i=0;i<views.size();++i)if(views[i]){Ptr<ID3D11Resource> r;views[i]->GetResource(&r);if(!i)first=r;
            D3D11_UNORDERED_ACCESS_VIEW_DESC v{};views[i]->GetDesc(&v);
            valid&=ResourceShape(r.Get())&&v.ViewDimension==D3D11_UAV_DIMENSION_TEXTURE2D&&!v.Texture2D.MipSlice;views[i]->Release();}
        if(!valid||d.x!=(width_+7)/8||d.y!=(height_+7)/8||d.z!=1)return false;
        ++counts_.computeCandidates;if(!reduce_)return false;
        const auto launch=p->plan->Begin(c,eye_,d.x,d.y,d.z,first.Get(),width_,height_,true);if(!launch.valid)return false;
        x=launch.x;y=launch.y;z=launch.z;++counts_.computeReplaced;counts_.groupsRemoved+=uint64_t(d.x-launch.x)*d.y*d.z;return true;
    }
    void ComputeAfter(){blur_.End();for(auto& [_,p]:compute_)if(p.plan)p.plan->End();}
    static bool WarpSubmitContract(unsigned eye,const std::array<float,4>& bounds,int colorSpace,unsigned flags){
        if(eye>1||flags||(colorSpace!=0&&colorSpace!=1))return false;
        const std::array<float,4> expected{eye*.5f,0,(eye+1)*.5f,1};
        for(unsigned i=0;i<4;++i)if(!std::isfinite(bounds[i])||std::abs(bounds[i]-expected[i])>1e-6f)return false;
        return true;
    }
    ID3D11Texture2D* Submission(ID3D11Texture2D* native,uint32_t frame,unsigned eye,bool world,
        const std::array<float,4>& bounds={0,0,1,1},int colorSpace=0,unsigned flags=0){
        if(!ready_)return nullptr;
        if(frame!=frame_||!world||eye>1||!frameOpen_){timer_.Cancel();frameOpen_=false;return nullptr;}
        if(submissionMask_&(1u<<eye)){frameValid_=false;timer_.Cancel();return nullptr;}
        // Finished native color is now entering the compositor. Its draws must
        // not be counted or reduced as Skyrim geometry, even when Submit is
        // nested inside the hooked player-view function.
        timer_.BeforeSubmit(inPlayer_);inPlayer_=false;
        D3D11_TEXTURE2D_DESC submitted{};native->GetDesc(&submitted);
        const std::array<UINT,3> shape{submitted.Width,submitted.Height,UINT(submitted.Format)};
        if(submitShape_[0]&&shape!=submitShape_){
            if(schedule_.Epoch()!=0){submitStable_=false;frameValid_=false;error_="submit_allocation_changed";}
            else schedule_.Preparation(GetTickCount64());
        }
        submitShape_=shape;
        if(!submissionMask_)sourceEvidence_.Submit(context_.Get(),native);
        if(withWarp_){
            const bool valid=WarpSubmitContract(eye,bounds,colorSpace,flags)&&warp_.SourceIdentity(native)&&warp_.MatchesProjection(projection_.Reference());
            if(valid)warpSubmitWitness_|=1u<<eye;else{
                warpSubmitWitness_=0;frameValid_=false;
                if(schedule_.Armed()){error_="finished_eye_submission_contract";warp_.Fail(error_.c_str());reduce_=false;}
                return nullptr;
            }
        }
        if(withWarp_&&schedule_.Warp()&&warp_.Active()&&(reduce_||pairedCapture_)){
            if(!warpOutput_)try{
                if(pairedCapture_)warp_.EvidenceMetadata("renderCounts",{{"reduced",reduce_},{"geometryReplaced",counts_.replaced},
                    {"postReplaced",counts_.postReplaced},{"computeReplaced",counts_.computeReplaced},{"phase",schedule_.Phase()}});
                warpOutput_=warp_.Complete(native,projection_.Reference(),continuous_?nullptr:&timer_);++counts_.warpCompleted;}
                catch(const std::exception& e){warp_.Fail(e.what());error_=e.what();++counts_.warpFailed;frameValid_=false;reduce_=false;}
            if(warpOutput_)return eye==eye_?nullptr:warpOutput_.Get();
            return nullptr;
        }
        // Native comparison blocks display the untouched complete native pair.
        if(withWarp_&&!reduce_)return nullptr;
        if(continuous_)return nullptr; // No blank allocation/submission in gameplay, even on failure.
        if(!schedule_.Armed()||eye==eye_)return nullptr;
        D3D11_TEXTURE2D_DESC d{},b{};native->GetDesc(&d);if(blank_)blank_->GetDesc(&b);
        if(!blank_||d.Width!=b.Width||d.Height!=b.Height||d.Format!=b.Format){
            // Same native submit allocation/bounds in both modes. Never crop
            // the real eye or alter the configured resolution/FOV.
            frameValid_=false;blank_.Reset();d.MipLevels=d.ArraySize=1;d.Usage=D3D11_USAGE_DEFAULT;
            d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;d.CPUAccessFlags=d.MiscFlags=0;
            Ptr<ID3D11RenderTargetView> rt;
            if(FAILED(device_->CreateTexture2D(&d,nullptr,&blank_))||FAILED(device_->CreateRenderTargetView(blank_.Get(),nullptr,&rt))){error_="blank_allocation";return nullptr;}
            const float black[]{0,0,0,1};context_->ClearRenderTargetView(rt.Get(),black);
            schedule_.Preparation(GetTickCount64());
        }
        return blank_.Get();
    }
    void Submitted(uint32_t frame,unsigned eye,bool success){
        if(!frameOpen_||frame!=frame_||eye>1)return;frameValid_&=success;submissionMask_|=1u<<eye;
        if(submissionMask_==3){
            const bool valid=frameValid_&&!counts_.prepare&&(!reduce_||counts_.replaced>10);
            timer_.Finish(counts_,valid);frameOpen_=false;++completed_;if(!valid)++invalid_;
        }
    }
    void Save(){
        if(output_.empty())return;
        JSON j{{"schema",2},{"kind","direct_native_atlas_render_only"},{"initialized",ready_},{"error",error_},
            {"phase",schedule_.Phase()},{"epoch",schedule_.Epoch()},{"framesSeen",seen_},{"completed",completed_},{"invalid",invalid_},
            {"programsSHA256",pack_.sha},{"width",width_},{"height",height_},{"fullPipelineClaim",false},
            {"projectionRaw",projection_.Reference()},{"projectionStable",projection_.Ready()},{"submitShape",submitShape_},{"submitStable",submitStable_},
            {"warpEnabled",false},{"timingMeaning","GPU queue elapsed; may include CPU starvation, not GPU busy"},
            {"scope","player-view entry, before first Submit, after both Submits; independent of player return; pre-player work excluded"},
            {"timestampOrder",{"player_entry","before_first_submit","both_submits_complete"}},
            {"timestampErrors","cancel=1 disjoint=2 read_failed=4 missing_marker=8 nonmonotonic=16"},
            {"partner","blank in native and reduced blocks; original submit dimensions and bounds"},
            {"readiness","world observed, menu opened/closed, 120 prepared frames; 3s/120 frame settling after switches"},
            {"remainingNative","unknown/unadmitted geometry/post, shared effects/exposure, other compute"},
            {"imageCorrectness","not validated across native cross-eye filters/history; performance prototype"}};
        j["projectionCheck"]={{"policy","fixed spans and allocation; <=1 pixel center shift from fixed reference"},
            {"current",projection_.Current()},{"maxCenterPixels",projection_.MaxCenterPixels()},
            {"preComparisonRebases",projection_.Rebases()},{"failure",projection_.Failure()}};
        if(withWarp_){j["kind"]="direct_render_and_warp_comparison";j["warpEnabled"]=true;
            j["phaseModes"]={"native","render_only","render_plus_warp","render_plus_warp","render_only","native"};
            j["partner"]="native in baseline, blank in render-only, reconstructed in warp blocks";j["warp"]=warp_.Report();}
        if(continuous_){j["kind"]="direct_continuous_gameplay";j["performanceBenchmark"]=false;
            j["phaseModes"]={"native_preparation","continuous_render_plus_warp"};
            j["partner"]="native during preparation/menus, reconstructed in admitted gameplay; never blank";
            j["readiness"]="120 prepared gameplay frames with completed native pair and 3 seconds after preparation; no menu trigger";
            j["timingMeaning"]="disabled: no GPU timing queries or per-draw CPU clocks";
            j["imageCorrectness"]="V333 reconstruction; current gameplay requires user validation";}
        j["gpuTimingQueriesAllocated"]=timer_.Initialized();
        j["blankTextureAllocated"]=blank_!=nullptr;
        j["fullOutputVerticalBlurReplacements"]=blurReplaced_;
        if(pairedCapture_){j["kind"]="direct_paired_warp_diagnostic";j["performanceBenchmark"]=false;j["captures"]=warp_.EvidenceReport();
            j["phaseModes"]={"native","native","native_fed_warp","reduced_afw","native","native"};
            j["diagnosticPlayerStreamOnlyDraws"]=diagnosticPlayerDraws_;
            j["partner"]="generated in both middle phases; same-frame native partner is score-only in native_fed_warp";}
        j["nativeWaterHistory"]=waterHistory_.Report();
        if(sourceEvidence_.Enabled()){
            j["sourceEvidence"]=sourceEvidence_.Report();j["performanceBenchmark"]=false;
            j["timingMeaning"]="diagnostic image copies/readback active; timing is not a clean performance comparison";
        }
        j["warpSubmissionWitness"]=warpSubmitWitness_;
        j["activation"]={{"waitingFor",WaitingFor()},{"menuPhase",phase_},{"menuFrames",menuFrames_},
            {"targetsReady",targetsReady_},{"hooksReady",hooksReady_},{"hookMask",hookMask_},
            {"hookBits","draw=1 query=2 compute=4 resource=8 submit=16"},
            {"legacyInactive",legacyInactive_},{"prepared",prepared_},{"constantBuffersTracked",constants_.Tracked()}};
        if(context_)j["queryCoverage"]=afw_native_mirror::QueryGuard::Describe(afw_native_mirror::QueryGuard::Inspect(context_.Get()));
        auto counts=[](const FrameCounts& c){return JSON{{"draws",c.draws},{"candidates",c.candidates},{"replaced",c.replaced},
            {"instancesRemoved",c.instancesRemoved},{"unknown",c.unknown},{"unadmitted",c.unadmitted},{"queries",c.queries},{"prepare",c.prepare},
            {"dispatches",c.dispatches},{"computeCandidates",c.computeCandidates},{"computeReplaced",c.computeReplaced},
            {"groupsRemoved",c.groupsRemoved},{"postCandidates",c.postCandidates},{"postReplaced",c.postReplaced},
            {"warpCompleted",c.warpCompleted},{"warpFailed",c.warpFailed},
            {"postRejected",c.postRejected},{"postPixelsAvoided",c.postPixelsAvoided},{"handlerMs",c.handlerMs},{"targetRejected",c.targetRejected},
            {"stereoRejected",c.stereoRejected},{"legacyRejected",c.legacyRejected},{"uavRejected",c.uavRejected},{"planRejected",c.planRejected}};};
        j["postPasses"]=JSON::array();for(size_t i=0;i<postTotals_.size();++i){const auto& p=afw_compact_trial::PostContracts[i];
            j["postPasses"].push_back({{"name",p.name},{"sha256",p.hash},{"enabled",afw_direct_post::Allowed(p.name)},
                {"observed",postTotals_[i][0]},{"replaced",postTotals_[i][1]},{"rejected",postTotals_[i][2]}});}
        j["postPolicy"]="native shaders/coordinates/targets; selected raster half for 11 exact PS contracts; HDR exposure chain and UI retained";
        j["lastFrame"]=counts(previous_);j["lastWorldFrame"]=counts(lastWorld_);j["maxWorldCandidates"]=maxWorldCandidates_;
        const auto stats=plans_.Statistics();j["plans"]={{"prepared",stats.prepared},{"hits",stats.hits},
            {"unknown",stats.unknown},{"rejected",stats.rejected},{"capacity",stats.capacity}};
        j["warpStageNames"]=WarpStageNames;
        j["warpStageMeaning"]="queue intervals within Submit; pre-Submit capture/support excluded; no image readback or waits";
        j["samples"]=JSON::array();for(const auto& r:rows_)j["samples"].push_back({{"frame",r.frame},{"phase",r.phase},{"eye",r.eye},
            {"epoch",r.epoch},{"width",r.width},{"height",r.height},{"reduced",r.reduced},{"settled",r.settled},{"valid",r.valid},{"error",r.error},
            {"cpuToSubmitMs",r.cpuToSubmit},{"cpuWithSubmitMs",r.cpuWithSubmit},
            {"gpuToSubmitMs",r.gpuToSubmit},{"gpuWithSubmitMs",r.gpuWithSubmit},{"counts",counts(r.counts)},
            {"submitBeforePlayerReturn",r.submitBeforePlayerReturn},
            {"warpStageMs",r.warpMs},{"warpTimestampTicks",r.warpTicks},{"warpTimestampMask",r.warpTimestampMask},
            {"timestampMask",r.timestampMask},{"timestampTicks",r.ticks},{"timestampFrequency",r.frequency}});
        auto tmp=output_/"runtime.tmp";std::ofstream f(tmp);f<<j.dump();f.close();
        if(f)MoveFileExW(tmp.c_str(),(output_/"runtime.json").c_str(),MOVEFILE_REPLACE_EXISTING);dirty_=false;
    }
};
inline Runtime runtime;
}
