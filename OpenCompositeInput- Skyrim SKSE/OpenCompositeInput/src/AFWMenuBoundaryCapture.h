#pragma once
#include "AFWMaterialOracle.h"
#include "AFWUIShaderCapture.h"
#include "AFWCaptureRendererWitness.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWMenuBoundaryContract.h"
#include <memory>

namespace afw_probe {
// Two original menu frames, both eyes per frame. Own lifecycle; deliberately
// cannot return a native-material lease or alter any render-control field.
class MenuBoundaryCapture {
    using Clock=std::chrono::steady_clock;
    std::unique_ptr<MaterialOracle> data_;
    std::filesystem::path directory_;
    Clock::time_point deadline_{},menuSince_{};
    uint32_t lastSequence_=0;
    DWORD owner_=0;
    unsigned completed_=0;
    bool checked_=false,haveSequence_=false,menu_=false,finished_=false,fullSource_=false;
    bool named_=false,started_=false;
    bool outputAdded_=false;
    bool producerMode_=false,producerDraw_=false,producerFinal_=false;
    unsigned producerDraws_=0;
    uint32_t qualifiedSequence_=0;uint64_t qualifiedDepth_=0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> qualifiedUI_,finalWorld_;
    std::string namedPrefix_="named",lastNamedDraw_;
    std::string failure_;
    template<class F> void Guard(F&& fn) noexcept {
        try { fn(); } catch(const std::exception& e) { Stop(e.what()); }
        catch(...) { Stop("menu_observer_exception"); }
    }
public:
    CaptureRendererWitness rendererWitness;
    static bool CanAttach(bool hooksInstalled,const std::array<uintptr_t,6>& originals,
        DWORD nativeOwner,DWORD caller,bool nativeReady,bool contextMatches) {
        return hooksInstalled && nativeReady && contextMatches && nativeOwner && nativeOwner==caller &&
            std::all_of(originals.begin(),originals.end(),[](uintptr_t address){return address!=0;});
    }
    bool OnOwnerThread() const { return owner_ && owner_==GetCurrentThreadId(); }
    bool Requested() const { return !directory_.empty() && !finished_ && failure_.empty(); }
    // Producer capture observes raster draws and their actual final UI blend.
    // Its dispatch callbacks are no-ops and certify no compute producers.
    bool NeedsComputeObserver() const { return Requested() && !producerMode_; }
    static bool HooksReady(bool draw,bool scopes,bool needsCompute,bool compute) {
        return draw && scopes && (!needsCompute || compute);
    }
    bool AdoptRenderer(ID3D11DeviceContext* c,uint32_t sequence,uint64_t depth) {
        if(!rendererWitness.Matches(c,sequence,depth))return false;
        if(owner_ && !OnOwnerThread()) {
            // Completed GPU copies may drain on the new owner of the same
            // immediate context; an unfinished draw/pair cannot cross threads.
            if(data_ && (data_->Selected() || c!=data_->context_)) {Stop("menu_renderer_handoff_incomplete");return false;}
            qualifiedUI_.Reset();qualifiedDepth_=0;menu_=false;haveSequence_=false;
        }
        owner_=GetCurrentThreadId();return true;
    }
    bool Selected(uint32_t sequence) const { return Selected() && data_->sequence_==sequence; }
    bool Selected() const { return OnOwnerThread() && Requested() && data_ && data_->Selected(); }
    unsigned Completed() const { return completed_; }
    const auto& Directory() const { return directory_; }
    const auto& Failure() const { return failure_; }
    void Stop(const char* why) noexcept {
        if(finished_)return;
        try { failure_=why;if(data_)data_->Stop(why);
            if(!directory_.empty()){std::ofstream out(directory_/"failure.txt");out<<why<<'\n';} }
        catch(...) {}
    }
    void TryRequest(const std::filesystem::path& root) noexcept {
        if(checked_)return;checked_=true;
        Guard([&] {
            // AFW*.request is reserved by NativeMaterialTrial for diagnostics
            // that take rendering ownership. This observer must not trip it.
            const auto producer=root/"UIProducerCapture.request";
            const auto request=std::filesystem::exists(producer)?producer:root/"MenuBoundaryCapture.request";
            if(!std::filesystem::exists(request))return;
            if(request==producer&&std::filesystem::exists(root/"MenuBoundaryCapture.request"))throw std::runtime_error("conflicting_menu_requests");
            for(const auto& entry:std::filesystem::directory_iterator(root)) {
                const auto name=entry.path().filename().string();
                if(entry.path()!=request && entry.path().extension()==".request" &&
                    (name.starts_with("AFW") || name.starts_with("Native")))
                    throw std::runtime_error("conflicting_capture_request");
            }
            Arm(root/"AFWCaptures"/(std::string(request==producer?"UIProducerV98-":"MenuBoundary-")+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64())),request==producer);
            std::filesystem::rename(request,directory_/"request-consumed.txt");
        });
    }
    // Explicit path for offline tests. Runtime uses only the one-shot marker.
    void Arm(const std::filesystem::path& path,bool producer=false) {
        if(!directory_.empty())throw std::runtime_error("menu_rearm");
        std::filesystem::create_directories(path);directory_=path;checked_=true;producerMode_=producer;
    }
    void BeginFrame(ID3D11DeviceContext* c,uint32_t sequence,unsigned eye,ID3D11Texture2D* depth,
        bool world,bool menu,bool renderSkip,uint32_t reducedDraws,Clock::time_point now=Clock::now()) noexcept {
        // Loading workers may visit the same engine scopes. They must not query
        // the immediate context, change selection, or revoke a render-thread pair.
        if((owner_ && !OnOwnerThread()) || !Requested() || !c)return;
        Guard([&] {
            if(c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)throw std::runtime_error("menu_deferred_context");
            if(!owner_)owner_=GetCurrentThreadId();
            if(haveSequence_ && sequence==lastSequence_)return;
            haveSequence_=true;lastSequence_=sequence;
            if(data_) {
                if(c!=data_->context_)throw std::runtime_error("menu_context_changed");
                if(data_->Selected())throw std::runtime_error("menu_incomplete_eye_pair");
                data_->Poll(c);
                if(!data_->failure.empty())throw std::runtime_error(data_->failure);
                if(data_->saved) {
                    ++completed_;data_.reset();
                    if(completed_==2) {finished_=true;std::ofstream out(directory_/"complete.txt");
                        out<<"samples=2\noriginal_draws_only=1\nrender_policy_changed=0\n";return;}
                }
            }
            if(!started_ && world) {started_=true;deadline_=now+std::chrono::seconds(180);}
            if(started_ && now>deadline_)throw std::runtime_error("menu_capture_deadline");
            if(!world || !menu) {menu_=false;return;}
            if(!menu_) {menu_=true;menuSince_=now;}
            if(data_ || now-menuSince_<std::chrono::seconds(2))return;
            if(producerMode_&&(!qualifiedUI_||qualifiedSequence_+1u!=sequence))return;
            if(!depth || eye>1)throw std::runtime_error("menu_missing_world_domain");
            D3D11_TEXTURE2D_DESC desc{};depth->GetDesc(&desc);
            if(!MaterialOracle::Single(desc) || desc.Width%2 || desc.Width>32768 || desc.Height>16384)
                throw std::runtime_error("menu_world_grid");
            data_=std::make_unique<MaterialOracle>();auto& d=*data_;
            d.Arm(directory_);d.finalColor_=true;d.centerFinalCrop_=true;
            d.finalBoundaryOnly_=true;d.selected_=true;d.context_=c;
            d.identity_=reinterpret_cast<uint64_t>(depth);d.KeepIdentity(depth);
            d.sequence_=sequence;d.sourceEye_=eye;d.issued_=completed_+1;
            d.width_=desc.Width/2;d.height_=desc.Height;fullSource_=named_=outputAdded_=false;
            producerDraw_=producerFinal_=false;producerDraws_=0;
            if(producerMode_){
                d.capturePayloadOverride_=512ull*1024*1024;
                MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);std::error_code ec;
                auto disk=std::filesystem::space(directory_,ec);
                if(!GlobalMemoryStatusEx(&memory)||ec||memory.ullAvailPhys<(2ull<<30)||disk.available<(2ull<<30))throw std::runtime_error("ui_producer_memory_disk_budget");
                d.info_<<"ui_producer_version=98\nui_producer_payload_limit=536870912\nsubmit_observed=0\nshader_rewritten=0\n";
            }
            namedPrefix_="named";lastNamedDraw_.clear();
            d.info_<<"compute_producers_observed="<<(producerMode_?0:1)<<"\nmenu_boundary_capture_version=1\nsequence="<<sequence<<"\nsource_eye="<<eye
                <<"\nmenu_open=1\nworld_backed=1\nrender_skip="<<renderSkip<<"\nreduced_draws_at_control="<<reducedDraws
                <<"\nmain_depth_identity="<<d.identity_<<"\nowner_thread="<<owner_
                <<"\noriginal_draws_only=1\nrender_policy_changed=0\nproduction_input=0\n"
                <<"crop=center_512_square_no_resizing\nfull_source_policy=first_final_copy_t0_max_64MiB\n"
                <<"ui_coverage_certified=0\npre_ui_world_certified=0\ncopy_clear_api_events_observed=0\n";
        });
    }
    void NamedTarget(const char* name,ID3D11Texture2D* texture,ID3D11ShaderResourceView* view) noexcept {
        if(!Selected() || named_)return;
        Guard([&] { auto& d=*data_;const std::string key=namedPrefix_+"-"+name;
            d.Describe(key+"-texture",texture);d.KeepIdentity(view);
            d.info_<<key<<"_srv="<<reinterpret_cast<uintptr_t>(view)<<'\n';
            MaterialOracle::Ptr<ID3D11Resource> actual;if(view)view->GetResource(&actual);
            d.Describe(key+"-srv-resource",actual.Get());d.FinalMetadataBound(); });
    }
    void NamedTargetsComplete() { named_=true; }
    bool BeginDrawTargetSnapshot() {
        if(!Selected() || !data_->finalDestination_ || data_->finalPrefix_==lastNamedDraw_)return false;
        lastNamedDraw_=data_->finalPrefix_;namedPrefix_="named-"+lastNamedDraw_;named_=false;return true;
    }
    void Scope(ID3D11DeviceContext* c,const char* label,bool before) noexcept {
        if(!Selected()||producerMode_)return;
        if(before)data_->BeforeFinalPass(c,label);else data_->AfterFinalPass(c,label);
        if(!data_->failure.empty())Stop(data_->failure.c_str());
    }
    void BeforeDraw(ID3D11DeviceContext* c,const char* kind,UINT count,UINT instances,UINT start,INT base,UINT first) noexcept {
        if(!Selected())return;
        if(producerMode_){Guard([&]{
            auto& d=*data_;if(producerDraw_)return;
            if(c!=d.context_||qualifiedSequence_+1u!=d.sequence_||qualifiedDepth_!=d.identity_)return;
            MaterialOracle::Ptr<ID3D11RenderTargetView> rt;MaterialOracle::Ptr<ID3D11DepthStencilView> ds;
            c->OMGetRenderTargets(1,&rt,&ds);MaterialOracle::Ptr<ID3D11Resource> target,depth;
            if(rt)rt->GetResource(&target);if(ds)ds->GetResource(&depth);
            if(target.Get()!=qualifiedUI_.Get())return;
            if(reinterpret_cast<uint64_t>(depth.Get())!=d.identity_)throw std::runtime_error("ui_producer_depth_domain");
            MaterialOracle::Ptr<ID3D11GeometryShader> gs;MaterialOracle::Ptr<ID3D11HullShader> hs;MaterialOracle::Ptr<ID3D11DomainShader> dsStage;
            MaterialOracle::Ptr<ID3D11Predicate> predicate;BOOL predValue{};
            c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&dsStage,nullptr,nullptr);c->GetPredication(&predicate,&predValue);
            if(gs||hs||dsStage||predicate||!kind||std::string(kind).find("Indirect")!=std::string::npos)
                throw std::runtime_error("ui_producer_unsupported_stage_or_indirect");
            if(++producerDraws_>16)throw std::runtime_error("ui_producer_draw_budget");
            d.finalPass_="UI-producer-original";d.PrepareFinalDraw(c,kind,count,instances,start,base,first);producerDraw_=true;
            if(!d.finalDestination_){ // PrepareFinalDraw captures these itself for image-domain inputs.
                d.Constants(c,false,d.finalPrefix_+"-vs",false,true);d.Constants(c,true,d.finalPrefix_+"-ps",false);
                d.FinalSamplers(c,d.finalPrefix_,false);d.FinalGeometry(c);
            }
            const auto bytes=[&](ID3D11DeviceChild* object,const GUID& key,const std::string& name){
                UINT size=0;if(!object||FAILED(object->GetPrivateData(key,&size,nullptr))||!size||size>512*1024){
                    d.info_<<"missing_metadata="<<name<<"\nmetadata_shader_bytes="<<afw_ui_capture::stored.load()
                        <<"\nmetadata_layout_bytes="<<afw_ui_capture::layoutStored.load()<<"\nmetadata_shader_rejected="<<afw_ui_capture::shaderRejected.load()
                        <<"\nmetadata_layout_rejected="<<afw_ui_capture::layoutRejected.load()<<"\nmetadata_duplicates="<<afw_ui_capture::duplicates.load()<<'\n';
                    d.info_<<"metadata_layout_created="<<afw_ui_capture::LayoutHooks::created.load()<<"\nmetadata_layout_hook_failures="<<afw_ui_capture::LayoutHooks::failures.load()<<'\n';
                    throw std::runtime_error("ui_shader_or_layout_not_observed");
                }
                MaterialOracle::Plane p;p.name=name;p.width=size;p.height=p.bpp=1;p.bytes.resize(size);
                if(FAILED(object->GetPrivateData(key,&size,p.bytes.data()))||size!=p.width||!d.Reserve(size))throw std::runtime_error("ui_shader_metadata_read");
                d.info_<<name<<"_layout="<<size<<",1,0,1\n";d.planes_.push_back(std::move(p));
            };
            MaterialOracle::Ptr<ID3D11VertexShader> vs;MaterialOracle::Ptr<ID3D11PixelShader> ps;MaterialOracle::Ptr<ID3D11InputLayout> layout;
            c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);c->IAGetInputLayout(&layout);
            bytes(vs.Get(),afw_ui_capture::Bytecode,d.finalPrefix_+"-vs-bytecode");bytes(ps.Get(),afw_ui_capture::Bytecode,d.finalPrefix_+"-ps-bytecode");
            if(layout)bytes(layout.Get(),afw_ui_capture::Layout,d.finalPrefix_+"-layout-elements");
            // Keep every bound pixel texture separately, including the raw 2D
            // menu targets whose dimensions differ from the projected UI.
            ID3D11ShaderResourceView* raw[16]{};c->PSGetShaderResources(0,16,raw);
            std::array<MaterialOracle::Ptr<ID3D11ShaderResourceView>,16> srvs;for(unsigned i=0;i<16;++i)srvs[i].Attach(raw[i]);
            for(unsigned i=0;i<16;++i)if(srvs[i]){
                MaterialOracle::Ptr<ID3D11Resource> resource;MaterialOracle::Ptr<ID3D11Texture2D> texture;srvs[i]->GetResource(&resource);
                const auto name=d.finalPrefix_+"-raw-t"+std::to_string(i);d.Describe(name,resource.Get());
                D3D11_SHADER_RESOURCE_VIEW_DESC v{};srvs[i]->GetDesc(&v);
                d.info_<<name<<"_view="<<v.Format<<','<<v.ViewDimension<<','<<v.Texture2D.MostDetailedMip<<','<<v.Texture2D.MipLevels<<'\n';
                if(SUCCEEDED(resource.As(&texture))){D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);
                    if(MaterialOracle::Single(td)&&MaterialOracle::Bytes(td.Format)&&uint64_t(td.Width)*td.Height*MaterialOracle::Bytes(td.Format)<=32ull*1024*1024)
                        d.Texture(c,texture.Get(),name);
                    else d.info_<<name<<"_omitted=unsupported_or_over_32MiB\n";
                }
            }
            d.FinalMetadataBound();
        });return;}
        data_->BeforeDraw(c,kind,count,instances,start,base,first);
        Guard([&] {auto& d=*data_;
            if(!d.failure.empty())throw std::runtime_error(d.failure);
            if(!fullSource_ && d.finalPass_=="ISCopyDynamicFetchDisabled" && d.finalSources_[0]) {
                fullSource_=true;D3D11_TEXTURE2D_DESC desc{};d.finalSources_[0]->GetDesc(&desc);
                const auto bytes=uint64_t(desc.Width)*desc.Height*MaterialOracle::Bytes(desc.Format);
                if(bytes<=64ull*1024*1024 && bytes+d.total_+16ull*1024*1024<=MaterialOracle::FinalPayloadBudget)
                    d.Texture(c,d.finalSources_[0].Get(),"final-ui-source-full");
                else d.info_<<"full_source_omitted=payload_reserve\n";
            }
        });
    }
    void AfterDraw(ID3D11DeviceContext* c) noexcept {
        if(producerMode_){if(Selected()&&producerDraw_){data_->AfterDraw(c);data_->finalPass_.clear();producerDraw_=false;
            if(!data_->failure.empty())Stop(data_->failure.c_str());}return;}
        if(Selected()) {data_->AfterDraw(c);if(!data_->failure.empty())Stop(data_->failure.c_str());}
    }
    void BeforeDispatch(ID3D11DeviceContext* c,UINT x,UINT y,UINT z) noexcept {
        if(producerMode_)return;
        if(Selected()) {data_->BeforeDispatch(c,x,y,z);if(!data_->failure.empty())Stop(data_->failure.c_str());}
    }
    void AfterDispatch(ID3D11DeviceContext* c) noexcept {
        if(producerMode_)return;
        if(Selected()) {data_->AfterDispatch(c);if(!data_->failure.empty())Stop(data_->failure.c_str());}
    }
    // Submit has already finished the original pair. Append the actual final
    // AFW outputs before the next frame polls its readback fence; never label
    // these reconstructed images as a native reference.
    void WarpOutput(ID3D11DeviceContext* c,uint32_t sequence,ID3D11Texture2D* left,ID3D11Texture2D* right) noexcept {
        if(!OnOwnerThread() || !Requested() || !data_ || !data_->pending_ || outputAdded_ ||
            data_->sequence_!=sequence || c!=data_->context_)return;
        Guard([&] {auto& d=*data_;ID3D11Texture2D* outputs[]{left,right};
            for(unsigned eye=0;eye<2;++eye) {
                if(!outputs[eye])throw std::runtime_error("menu_warp_output_missing");
                D3D11_TEXTURE2D_DESC desc{};outputs[eye]->GetDesc(&desc);
                if(!MaterialOracle::Single(desc) || desc.Width!=d.width_ || desc.Height!=d.height_ ||
                    desc.Format!=DXGI_FORMAT_R8G8B8A8_UNORM)throw std::runtime_error("menu_warp_output_grid");
                auto crop=d.ObservedFinalCrop(0);d.Texture(c,outputs[eye],"eye"+std::to_string(eye)+"-warped-with-ui",&crop);
            }
            outputAdded_=true;d.info_<<"warp_output_eye_bits=3\nwarp_is_native_reference=0\n";
            d.FinalMetadataBound();MaterialOracle::Ptr<ID3D11Device> device;c->GetDevice(&device);
            MaterialOracle::Ptr<ID3D11Query> fence;D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};
            if(FAILED(device->CreateQuery(&query,&fence)))throw std::runtime_error("menu_output_query_allocation");
            c->End(fence.Get());d.ready_=std::move(fence); // Fence includes the appended copies without recycling an unread query.
        });
    }
    HRESULT Submit(ID3D11DeviceContext* c,const afw_capture::NativeFrameV1& frame) noexcept {
        if(producerMode_)return S_FALSE; // own final-boundary fence, not an OpenXR submit capture
        if(!Selected(frame.sequence))return S_FALSE;
        Guard([&] {auto& d=*data_;
            if(owner_!=GetCurrentThreadId() || c!=d.context_ || frame.byteSize!=sizeof(frame) || frame.version!=1 ||
                frame.eye>1 || !frame.color || frame.mainDepthIdentity!=d.identity_ || (d.submitted_&(1u<<frame.eye)) ||
                d.finalDrawPending_ || d.finalDispatchPending_ || !d.finalPassStack_.empty() || !d.finalPass_.empty())
                throw std::runtime_error("menu_submit_domain_or_pending_draw");
            const auto& r=frame.colorRect;
            if(r.right-r.left!=d.width_ || r.bottom-r.top!=d.height_ || r.front || r.back!=1)
                throw std::runtime_error("menu_submit_grid");
            auto box=d.ObservedFinalCrop(0);
            if(frame.flags&afw_capture::ColorFlipV){const auto y=box.top;box.top=d.height_-box.bottom;box.bottom=d.height_-y;}
            box.left+=r.left;box.right+=r.left;box.top+=r.top;box.bottom+=r.top;
            d.Texture(c,frame.color,"eye"+std::to_string(frame.eye)+"-submitted",&box);
            d.info_<<"eye"<<frame.eye<<"_submit_flags="<<frame.flags<<"\neye"<<frame.eye<<"_color_space="<<frame.colorSpace<<'\n';
            d.submitted_|=1u<<frame.eye;
            if(d.submitted_==3) {
                d.info_<<"final_events="<<d.finalEvents_<<"\nfinal_images="<<d.finalImages_<<"\nfinal_passes="<<d.finalPasses_
                    <<"\nfinal_unscoped_omitted="<<d.finalUnscopedOmitted_<<"\nsubmit_eye_bits=3\n";
                if(!d.finalImages_ || !d.finalPasses_)throw std::runtime_error("menu_no_observed_image_boundary");
                d.FinalMetadataBound();MaterialOracle::Ptr<ID3D11Device> device;c->GetDevice(&device);
                D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};
                if(FAILED(device->CreateQuery(&query,&d.ready_)))throw std::runtime_error("menu_query_allocation");
                c->End(d.ready_.Get());d.selected_=false;d.pending_=true;d.finalIdentities_.clear();
            }
        });
        return failure_.empty()?S_OK:E_FAIL;
    }
    // Called only around the original six-index final UI composite identified
    // by the existing image-space hook. Qualification retains the exact source
    // object; dimensions alone never identify a menu producer.
    void FinalUI(ID3D11DeviceContext* c,uint32_t sequence,uint64_t depth,bool before) noexcept {
        if(!producerMode_||!Requested()||!OnOwnerThread()||!c||!depth)return;
        Guard([&]{
            if(before){
                MaterialOracle::Ptr<ID3D11RenderTargetView> rt;MaterialOracle::Ptr<ID3D11DepthStencilView> ds;
                MaterialOracle::Ptr<ID3D11ShaderResourceView> srv;c->OMGetRenderTargets(1,&rt,&ds);c->PSGetShaderResources(0,1,&srv);
                MaterialOracle::Ptr<ID3D11Resource> a,b;MaterialOracle::Ptr<ID3D11Texture2D> world,ui;
                if(!rt||ds||!srv)return;rt->GetResource(&a);srv->GetResource(&b);
                if(FAILED(a.As(&world))||FAILED(b.As(&ui))||world==ui)return;
                D3D11_TEXTURE2D_DESC wd{},ud{};world->GetDesc(&wd);ui->GetDesc(&ud);
                MaterialOracle::Ptr<ID3D11BlendState> blend;FLOAT factors[4]{};UINT sampleMask{};c->OMGetBlendState(&blend,factors,&sampleMask);
                D3D11_BLEND_DESC bd{};if(blend)blend->GetDesc(&bd);const auto& bt=bd.RenderTarget[0];
                if(!MaterialOracle::Single(wd)||!MaterialOracle::Single(ud)||wd.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||ud.Format!=wd.Format||
                    wd.Width!=ud.Width||wd.Height!=ud.Height||wd.Width%2||!blend||!bt.BlendEnable||bt.SrcBlend!=D3D11_BLEND_ONE||
                    bt.DestBlend!=D3D11_BLEND_SRC_ALPHA||bt.BlendOp!=D3D11_BLEND_OP_ADD)return;
                if(Selected(sequence)){
                    if(ui!=qualifiedUI_||depth!=qualifiedDepth_||!producerDraws_)throw std::runtime_error("ui_producer_identity_changed_or_no_draws");
                    data_->Texture(c,world.Get(),"world-before-ui-full");data_->Texture(c,ui.Get(),"assembled-ui-full");
                    data_->info_<<"ui_producer_draws="<<producerDraws_<<"\nui_source_exact_identity=1\n";
                    finalWorld_=world;producerFinal_=true;
                }
                qualifiedUI_=ui;qualifiedSequence_=sequence;qualifiedDepth_=depth;
            }else if(Selected(sequence)&&producerFinal_){
                auto& d=*data_;d.Texture(c,finalWorld_.Get(),"world-after-ui-full");
                MaterialOracle::Ptr<ID3D11Device> dev;c->GetDevice(&dev);D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};
                if(FAILED(dev->CreateQuery(&query,&d.ready_)))throw std::runtime_error("ui_producer_fence");
                c->End(d.ready_.Get());d.selected_=false;d.pending_=true;producerFinal_=false;finalWorld_.Reset();
            }
        });
    }
};
inline MenuBoundaryCapture menuBoundaryCapture;
}
