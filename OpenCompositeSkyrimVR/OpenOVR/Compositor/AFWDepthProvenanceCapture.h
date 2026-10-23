#pragma once

// Passive, request-only projection/end-depth observation. This never grants a
// render exception and does not claim per-draw depth coverage or a native goal.
// All GPU operations stay on the owner render thread. Only owned CPU data goes
// to the disk worker. Destroy at shutdown: std::future may join its worker.
#include <d3d11_1.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace afw_depth_provenance {
using Microsoft::WRL::ComPtr;
struct TextureHeader {
    char magic[8]={'A','F','W','T','E','X','1',0};
    uint32_t version=1,headerBytes=36,width=0,height=0,format=41,bytesPerPixel=4,rowBytes=0;
};
static_assert(sizeof(TextureHeader)==36);

class Capture {
public:
    using Clock=uint64_t(*)() noexcept;
    explicit Capture(Clock clock=nullptr) noexcept : clock_(clock?clock:DefaultClock) {}
    Capture(const Capture&)=delete;
    Capture& operator=(const Capture&)=delete;
    ~Capture()=default;

    void BeginFrame(ID3D11DeviceContext* ctx,bool eligible,uint32_t sequence,unsigned worldEye,
        ID3D11Texture2D* mainDepth,const std::filesystem::path& gameRoot) noexcept
    {
        if(!PrepareOwner(ctx,eligible,worldEye,mainDepth,gameRoot))return;
        try {
            if(!armed_){if(Busy())Poll(ctx);return;}
            if(recording_ && (sequence!=sequence_ || ctx!=context_.Get() || !eligible || worldEye!=bundle_.eye || mainDepth!=main_.Get()))
                Close(ctx,eligible && ctx==context_.Get() && mainDepth==main_.Get()?nullptr:"producer domain changed");
            Poll(ctx);
            if(stopped_ || recording_)return;
            const auto now=clock_();
            if(!started_){if(!eligible || !ValidDomain(ctx,mainDepth,worldEye))return;started_=true;epoch_=now;}
            const uint64_t elapsed=now>=epoch_?now-epoch_:0;
            if(elapsed>=65000){deadline_=true;stopped_=true;ReportSchedule();return;}
            if(!eligible || selected_>=2 || Busy() || elapsed<Due[selected_] || worldEye!=selected_ || !ValidDomain(ctx,mainDepth,worldEye))return;
            if(selected_ && now-lastSelected_<1000)return;
            context_=ctx;main_=mainDepth;ctx->GetDevice(&device_);mainDepth->GetDesc(&layout_);
            sequence_=sequence;bundle_=Bundle{};bundle_.index=selected_;bundle_.eye=worldEye;bundle_.sequence=sequence;
            bundle_.elapsed=elapsed;bundle_.width=layout_.Width;bundle_.height=layout_.Height;
            bundle_.directory=root_/("sample-"+std::to_string(selected_)+"-world-eye-"+std::to_string(worldEye));
            recording_=true;lastSelected_=now;++selected_;identities_.clear();
            Add("format=AFWDepthProvenance1\nobservation=draw_projection_and_end_depth\nper_draw_before_after_depth=0\nnative_goal=0\nrender_policy_changes=0\n"
                "observer_records_may_repeat_original_draw=1\ncounters=observer_invocations_not_unique_gpu_draws\n"
                "sampling=writers_first_8_then_ordinals_divisible_by_64_per_class;maximum_32_per_class\n"
                "nonwriter_sampling=first_4_then_ordinals_divisible_by_64;maximum_8;not_a_depth_producer\n");
            Add("sequence="+std::to_string(sequence)+"\nworld_eye="+std::to_string(worldEye)+"\nmain_depth_identity="+Address(mainDepth)+"\n");
        } catch(...) {Abort("exception beginning capture");}
    }

    void ObserveDraw(ID3D11DeviceContext* ctx,bool retained,const char* kind,ID3D11RasterizerState* originalGameRaster) noexcept
    {
        if(!OwnerCall() || !recording_ || ctx!=context_.Get() || !bundle_.error.empty())return;
        try {
            ComPtr<ID3D11DepthStencilView> dsv;ID3D11RenderTargetView* raw[8]{};ctx->OMGetRenderTargets(8,raw,&dsv);
            std::array<ComPtr<ID3D11RenderTargetView>,8> rt;for(unsigned i=0;i<8;++i)rt[i].Attach(raw[i]);
            ComPtr<ID3D11Resource> depth;if(dsv)dsv->GetResource(&depth);
            if(depth.Get()!=main_.Get())return;
            ComPtr<ID3D11DepthStencilState> state;UINT ref=0;ctx->OMGetDepthStencilState(&state,&ref);
            D3D11_DEPTH_STENCIL_DESC ds{};ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;ds.DepthFunc=D3D11_COMPARISON_LESS;
            if(state)state->GetDesc(&ds);
            if(!ds.DepthEnable || (retained && ds.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ALL))return;
            const unsigned cls=ds.DepthWriteMask==D3D11_DEPTH_WRITE_MASK_ALL?(retained?0:1):2;
            const auto ordinal=++bundle_.seen[cls];const unsigned first=cls==2?4:8,limit=cls==2?8:32;
            if((ordinal>first && ordinal%64!=0) || bundle_.sampled[cls]>=limit){++bundle_.unsampled[cls];return;}
            if(!SafeContext(ctx)){++bundle_.predicateOmissions[cls];return;}
            ++bundle_.sampled[cls];
            const std::string prefix=std::string(cls==2?"depth-tested-nonwriter-":retained?"retained-":"ordinary-")+std::to_string(ordinal);
            std::ostringstream out;out.precision(9);out<<prefix<<"_kind="<<Clean(kind)<<'\n'<<prefix<<"_ordinal="<<ordinal<<'\n';
            out<<prefix<<"_depth_writer="<<(cls!=2)<<'\n';
            ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
            ctx->VSGetShader(&vs,nullptr,nullptr);ctx->PSGetShader(&ps,nullptr,nullptr);Keep(vs.Get());Keep(ps.Get());Keep(dsv.Get());Keep(depth.Get());
            out<<prefix<<"_vs="<<Address(vs.Get())<<'\n'<<prefix<<"_ps="<<Address(ps.Get())<<'\n';
            D3D11_DEPTH_STENCIL_VIEW_DESC vd{};dsv->GetDesc(&vd);
            out<<prefix<<"_dsv="<<Address(dsv.Get())<<','<<Address(depth.Get())<<','<<vd.Format<<','<<vd.ViewDimension<<','<<vd.Flags<<'\n';
            if(vd.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D)out<<prefix<<"_dsv_mip="<<vd.Texture2D.MipSlice<<'\n';
            out<<prefix<<"_depth="<<ds.DepthEnable<<','<<ds.DepthWriteMask<<','<<ds.DepthFunc<<','<<ds.StencilEnable<<','<<unsigned(ds.StencilReadMask)<<','<<unsigned(ds.StencilWriteMask)<<','<<ref<<'\n';
            Face(out,prefix+"_stencil_front",ds.FrontFace);Face(out,prefix+"_stencil_back",ds.BackFace);
            for(unsigned i=0;i<8;++i) {
                out<<prefix<<"_rtv"<<i<<'='<<Address(rt[i].Get());
                if(rt[i]){Keep(rt[i].Get());D3D11_RENDER_TARGET_VIEW_DESC rv{};rt[i]->GetDesc(&rv);ComPtr<ID3D11Resource> r;rt[i]->GetResource(&r);Keep(r.Get());
                    out<<','<<Address(r.Get())<<','<<rv.Format<<','<<rv.ViewDimension;if(rv.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D)out<<",mip:"<<rv.Texture2D.MipSlice;
                    ComPtr<ID3D11Texture2D> t;if(SUCCEEDED(r.As(&t))){D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);out<<','<<d.Width<<','<<d.Height<<','<<d.Format<<','<<d.MipLevels<<','<<d.ArraySize<<','<<d.SampleDesc.Count;}}
                out<<'\n';
            }
            std::array<D3D11_VIEWPORT,16> vp{};UINT nv=16;ctx->RSGetViewports(&nv,vp.data());out<<prefix<<"_viewports="<<nv;
            for(UINT i=0;i<nv;++i)out<<';'<<vp[i].TopLeftX<<','<<vp[i].TopLeftY<<','<<vp[i].Width<<','<<vp[i].Height<<','<<vp[i].MinDepth<<','<<vp[i].MaxDepth;
            out<<'\n';std::array<D3D11_RECT,16> sc{};UINT ns=16;ctx->RSGetScissorRects(&ns,sc.data());out<<prefix<<"_scissors="<<ns;
            for(UINT i=0;i<ns;++i)out<<';'<<sc[i].left<<','<<sc[i].top<<','<<sc[i].right<<','<<sc[i].bottom;out<<'\n';
            ComPtr<ID3D11RasterizerState> effective;ctx->RSGetState(&effective);Raster(out,prefix+"_effective_raster",effective.Get());Raster(out,prefix+"_original_game_raster",originalGameRaster);
            Add(out.str());StageConstants(ctx,prefix);
        } catch(...) {Fail("exception observing draw");}
    }

    void FinalDepth(ID3D11DeviceContext* ctx,unsigned eye,ID3D11Texture2D* extractedR32Depth,const std::string& cameraMetadata) noexcept
    {
        if(!OwnerCall() || !recording_ || ctx!=context_.Get() || !bundle_.error.empty())return;
        try {
            if(eye>1 || (bundle_.finalMask&(1u<<eye)) || !extractedR32Depth || !SafeContext(ctx)){Fail("invalid or repeated final depth");return;}
            if(cameraMetadata.size()>CameraLimit){Fail("camera metadata budget");return;}
            D3D11_TEXTURE2D_DESC d{};extractedR32Depth->GetDesc(&d);ComPtr<ID3D11Device> owner;extractedR32Depth->GetDevice(&owner);
            if(owner.Get()!=device_.Get() || d.Format!=DXGI_FORMAT_R32_FLOAT || d.Width!=layout_.Width || d.Height!=layout_.Height ||
                d.MipLevels!=1 || d.ArraySize!=1 || d.SampleDesc.Count!=1 || d.SampleDesc.Quality || (d.BindFlags&D3D11_BIND_DEPTH_STENCIL)) {Fail("unsupported final R32 depth domain");return;}
            Plane p;p.name="final-depth-eye-"+std::to_string(eye);p.texture=true;p.header.width=(std::min)(256u,d.Width/2);p.header.height=(std::min)(256u,d.Height);
            p.header.rowBytes=p.header.width*4;p.x=eye*(d.Width/2)+(d.Width/2-p.header.width)/2;
            const uint64_t cy=uint64_t(d.Height)*65/100;p.y=uint32_t((std::min<uint64_t>)(d.Height-p.header.height,cy>p.header.height/2?cy-p.header.height/2:0));
            p.size=size_t(p.header.rowBytes)*p.header.height;
            if(!Reserve(p.size))return;
            Add("camera_eye="+std::to_string(eye)+"\ncamera_metadata_bytes="+std::to_string(cameraMetadata.size())+"\n"+cameraMetadata+"\n");
            if(!bundle_.error.empty())return;
            d.Width=p.header.width;d.Height=p.header.height;d.Usage=D3D11_USAGE_STAGING;d.BindFlags=d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> stage;if(FAILED(device_->CreateTexture2D(&d,nullptr,&stage))){Fail("final depth staging allocation");return;}
            p.staging=stage;const D3D11_BOX box{p.x,p.y,0,p.x+d.Width,p.y+d.Height,1};ctx->CopySubresourceRegion(stage.Get(),0,0,0,0,extractedR32Depth,0,&box);
            bundle_.planes.push_back(std::move(p));bundle_.finalMask|=1u<<eye;
        } catch(...) {Fail("exception recording final depth");}
    }

    void Poll(ID3D11DeviceContext* ctx) noexcept
    {
        if(!OwnerCall())return;
        try {
            if(writer_.valid()) {
                if(writer_.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
                const bool ok=writer_.get();if(ok && writerSample_)++completed_;if(!ok){stopped_=true;if(failure_.empty())failure_="sample or disk write failed";}writerSample_=false;
            }
            // GPU/query completion never extends the request's resource lease.
            // Releasing our staging references does not cancel or alter already
            // queued D3D commands; the runtime owns their required references.
            const auto now=clock_();
            if(started_ && (recording_ || pending_) && now>=epoch_ && now-epoch_>=65000) {
                deadline_=true;Abort("65 second GPU capture deadline");return;
            }
            if(!pending_){if(stopped_ || completed_==2)ReportSchedule();return;}
            if(ctx!=context_.Get() || !SafeContext(ctx))return;
            const auto ready=ctx->GetData(event_.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(ready==S_FALSE)return;if(FAILED(ready)){Abort("event query failed");return;}
            if(nextPlane_>=bundle_.planes.size()){StartWriter();return;}
            auto& p=bundle_.planes[nextPlane_];p.bytes.resize(p.size);
            D3D11_MAPPED_SUBRESOURCE m{};const auto hr=ctx->Map(p.staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return;if(FAILED(hr)){Abort("nonblocking Map failed");return;}
            const bool valid=m.pData && (!p.texture || m.RowPitch>=p.header.rowBytes);
            if(valid){if(p.texture){for(UINT y=0;y<p.header.height;++y)std::memcpy(p.bytes.data()+size_t(y)*p.header.rowBytes,static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch,p.header.rowBytes);}else std::memcpy(p.bytes.data(),m.pData,p.size);}
            ctx->Unmap(p.staging.Get(),0);p.staging.Reset();if(!valid){Abort("invalid mapped memory");return;}
            ++nextPlane_;if(nextPlane_==bundle_.planes.size())StartWriter();
        } catch(...) {Abort("exception polling capture");}
    }
    bool OnOwnerThread() const noexcept{return ownerThread_.load(std::memory_order_acquire)==GetCurrentThreadId();}
    bool Active() const noexcept{return OnOwnerThread() && recording_;}
    bool Busy() const noexcept{return OnOwnerThread() && (recording_ || pending_ || writer_.valid());}
    // Call on the owner render thread. In the ordinary unarmed process this
    // becomes false after one marker check, before any D3D snapshot is needed.
    bool NeedsControl() const noexcept {
        const DWORD owner=ownerThread_.load(std::memory_order_acquire);
        if(!owner)return discoveryState_.load(std::memory_order_acquire)<2;if(owner!=GetCurrentThreadId())return false;
        return !attempted_ || Busy() || (armed_ && ((!stopped_ && completed_<2) || !scheduleQueued_));
    }
    DWORD DiscoveryThreadId() const noexcept{return discoveryThread_.load(std::memory_order_relaxed);}
    DWORD OwnerThreadId() const noexcept{return ownerThread_.load(std::memory_order_acquire);}
    unsigned StartupReasonCode() const noexcept{return startupReason_.load(std::memory_order_relaxed);}
    uint64_t StartupChecks() const noexcept{return startupChecks_.load(std::memory_order_relaxed);}
    uint64_t ForeignThreadCalls() const noexcept{return foreignThreadCalls_.load(std::memory_order_relaxed);}
    const char* StartupReason() const noexcept{return ReasonName(StartupReasonCode());}
    unsigned Selected() const noexcept{return selected_;}
    unsigned Completed() const noexcept{return completed_;}
    const std::string& Failure() const noexcept{return failure_;}
    const std::filesystem::path& Directory() const noexcept{return root_;}

private:
    static constexpr uint64_t Budget=16ull<<20,MetadataLimit=1ull<<20,CameraLimit=65536;
    static constexpr std::array<uint64_t,2> Due{10000,12000};
    struct Plane {std::string name;ComPtr<ID3D11Resource> staging;std::vector<uint8_t> bytes;size_t size=0;bool texture=false;TextureHeader header;uint32_t x=0,y=0;};
    struct Bundle {unsigned index=0,eye=0,finalMask=0;uint32_t sequence=0,width=0,height=0;uint64_t elapsed=0,payload=0;
        std::array<uint64_t,3> seen{},sampled{},unsampled{},predicateOmissions{};std::string metadata,error;std::vector<Plane> planes;std::filesystem::path directory;};
    Clock clock_;std::atomic<DWORD> ownerThread_{0},discoveryThread_{0};
    // CPU-only discovery may occur on a loading/initialization thread. It must
    // not claim the immediate-context owner. The nonblocking gate serializes
    // this bounded startup phase; ownership never transfers after acquisition.
    std::atomic_flag startupGate_=ATOMIC_FLAG_INIT;
    std::atomic<unsigned> discoveryState_{0},startupReason_{0}; // 0 unknown, 1 waiting, 2 inert, 3 owned
    std::atomic<uint64_t> startupChecks_{0},foreignThreadCalls_{0};
    uint64_t armedAt_=0;std::string startupDomain_;bool startupRejectionWritten_=false;
    bool attempted_=false,armed_=false,started_=false,recording_=false,pending_=false,stopped_=false,deadline_=false,scheduleQueued_=false,writerSample_=false;
    unsigned selected_=0,completed_=0;uint32_t sequence_=0;uint64_t epoch_=0,lastSelected_=0;size_t nextPlane_=0;
    std::filesystem::path root_;std::string failure_;Bundle bundle_;D3D11_TEXTURE2D_DESC layout_{};
    ComPtr<ID3D11DeviceContext> context_;ComPtr<ID3D11Device> device_;ComPtr<ID3D11Texture2D> main_;ComPtr<ID3D11Query> event_;
    std::vector<ComPtr<IUnknown>> identities_;std::future<bool> writer_;
    static uint64_t DefaultClock() noexcept{return GetTickCount64();}
    bool OwnerCall() noexcept {
        const DWORD owner=ownerThread_.load(std::memory_order_acquire);
        if(owner==GetCurrentThreadId())return true;
        if(owner)foreignThreadCalls_.fetch_add(1,std::memory_order_relaxed);
        return false;
    }
    static const char* ReasonName(unsigned reason) noexcept {
        static const char* names[]={"not_discovered","waiting_eligibility","null_context","deferred_context","predication",
            "missing_main_depth","invalid_eye","device_mismatch","invalid_dimensions","unsupported_subresources",
            "multisampling","not_depth_stencil","owner_claimed","marker_absent","startup_exception"};
        return reason<sizeof(names)/sizeof(names[0])?names[reason]:"unknown";
    }
    unsigned DomainReason(ID3D11DeviceContext* c,ID3D11Texture2D* t,unsigned eye) {
        // Only called after policy eligibility, never for an absent marker.
        // Keep the actual rejected domain rather than just a generic "invalid".
        std::ostringstream out;out<<"startup_context="<<Address(c)<<"\nstartup_main_depth="<<Address(t)<<"\nstartup_eye="<<eye<<'\n';
        ComPtr<ID3D11Predicate> p;BOOL value{};ComPtr<ID3D11Device> a,b;D3D11_TEXTURE2D_DESC d{};
        D3D11_DEVICE_CONTEXT_TYPE type=D3D11_DEVICE_CONTEXT_DEFERRED;
        if(c){type=c->GetType();c->GetDevice(&a);if(type==D3D11_DEVICE_CONTEXT_IMMEDIATE)c->GetPredication(&p,&value);}
        if(t){t->GetDevice(&b);t->GetDesc(&d);}
        out<<"startup_context_type="<<(c?int(type):-1)<<"\nstartup_predicate="<<Address(p.Get())
            <<"\nstartup_predicate_value="<<value<<"\nstartup_context_device="<<Address(a.Get())
            <<"\nstartup_depth_device="<<Address(b.Get())<<"\nstartup_depth_width="<<d.Width
            <<"\nstartup_depth_height="<<d.Height<<"\nstartup_depth_format="<<d.Format
            <<"\nstartup_depth_bind_flags="<<d.BindFlags<<"\nstartup_depth_mip_levels="<<d.MipLevels
            <<"\nstartup_depth_array_size="<<d.ArraySize<<"\nstartup_depth_sample_count="<<d.SampleDesc.Count
            <<"\nstartup_depth_sample_quality="<<d.SampleDesc.Quality<<'\n';
        startupDomain_=out.str();
        if(!c)return 2;if(type!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return 3;if(p)return 4;
        if(!t)return 5;if(eye>1)return 6;if(a.Get()!=b.Get())return 7;
        if(!d.Width || (d.Width&1) || !d.Height)return 8;
        if(d.MipLevels!=1 || d.ArraySize!=1)return 9;
        if(d.SampleDesc.Count!=1 || d.SampleDesc.Quality)return 10;
        if(!(d.BindFlags&D3D11_BIND_DEPTH_STENCIL))return 11;
        return 12;
    }
    bool WriteStartup(const char* state) {
        if(root_.empty())return true;
        std::ostringstream out;
        out<<"format=AFWDepthProvenance1\nstate="<<state<<"\nstartup_timeout_ms=180000\n"
            <<"discovery_thread="<<DiscoveryThreadId()<<"\nowner_thread="<<OwnerThreadId()
            <<"\nstartup_checks="<<StartupChecks()<<"\nlast_reason="<<StartupReason()
            <<"\nforeign_thread_calls="<<ForeignThreadCalls()<<"\narmed_tick="<<armedAt_
            <<"\nfirst_eligible_tick="<<(started_?epoch_:0)<<"\n"<<startupDomain_;
        return WriteText(root_/"startup.txt",out.str());
    }
    void StopStartup(const char* why,bool timeout) noexcept {
        stopped_=true;deadline_=timeout;
        try {
            failure_=why;
            if(!root_.empty()) {
                WriteStartup(timeout?"timed_out":"failed");WriteText(root_/"failure.txt",why);
                WriteText(root_/"schedule.txt","selected=0\ncompleted=0\nexpected=2\ndeadline_reached="
                    +std::to_string(timeout)+"\nfailure="+failure_+"\nstartup_timeout="+std::to_string(timeout)+"\n");
                scheduleQueued_=true;
            }
        }catch(...){}
        discoveryState_.store(2,std::memory_order_release);
    }
    bool PrepareOwner(ID3D11DeviceContext* ctx,bool eligible,unsigned eye,ID3D11Texture2D* mainDepth,
        const std::filesystem::path& gameRoot) noexcept {
        DWORD owner=ownerThread_.load(std::memory_order_acquire);
        if(owner)return OwnerCall();
        if(discoveryState_.load(std::memory_order_acquire)>=2)return false;
        if(startupGate_.test_and_set(std::memory_order_acquire))return false;
        struct Unlock {std::atomic_flag& flag;~Unlock(){flag.clear(std::memory_order_release);}} unlock{startupGate_};
        owner=ownerThread_.load(std::memory_order_acquire);
        if(owner)return OwnerCall();
        if(discoveryState_.load(std::memory_order_acquire)>=2)return false;
        try {
            if(!attempted_) {
                attempted_=true;discoveryThread_.store(GetCurrentThreadId(),std::memory_order_relaxed);Arm(gameRoot);
                if(!armed_){startupReason_.store(13,std::memory_order_relaxed);discoveryState_.store(2,std::memory_order_release);return false;}
                armedAt_=clock_();startupReason_.store(1,std::memory_order_relaxed);
                discoveryState_.store(1,std::memory_order_release);
                if(!WriteStartup("waiting"))throw std::runtime_error("startup receipt failed");
            }
            startupChecks_.fetch_add(1,std::memory_order_relaxed);
            const auto now=clock_();
            if(now>=armedAt_ && now-armedAt_>=180000){StopStartup("180 second startup deadline before an eligible depth domain",true);return false;}
            const unsigned reason=eligible?DomainReason(ctx,mainDepth,eye):1;
            startupReason_.store(reason,std::memory_order_relaxed);
            if(reason!=12) {
                // Preserve the first rejected eligible domain even when the
                // user quits before the startup deadline. One bounded write.
                if(eligible && !startupRejectionWritten_) {
                    startupRejectionWritten_=true;
                    if(!WriteStartup("domain_rejected"))throw std::runtime_error("domain rejection receipt failed");
                }
                return false;
            }
            started_=true;epoch_=now;
            ownerThread_.store(GetCurrentThreadId(),std::memory_order_release);
            discoveryState_.store(3,std::memory_order_release);
            if(!WriteStartup("owner_claimed"))throw std::runtime_error("owner receipt failed");
            return true;
        }catch(...) {
            startupReason_.store(14,std::memory_order_relaxed);
            if(ownerThread_.load(std::memory_order_acquire))Abort("exception preparing capture owner");
            else StopStartup("exception discovering capture request",false);
            return false;
        }
    }
    static std::string Address(const void* p){return std::to_string(reinterpret_cast<uintptr_t>(p));}
    static std::string Clean(const char* s){std::string out;if(!s)return "unknown";for(unsigned i=0;i<48 && s[i];++i){const unsigned char c=s[i];out+=c>=32 && c<=126 && c!='='?char(c):'_';}return out;}
    static bool SafeContext(ID3D11DeviceContext* c){if(!c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;ComPtr<ID3D11Predicate> p;BOOL b{};c->GetPredication(&p,&b);return !p;}
    static bool ValidDomain(ID3D11DeviceContext* c,ID3D11Texture2D* t,unsigned eye){if(eye>1 || !t || !SafeContext(c))return false;ComPtr<ID3D11Device> a,b;c->GetDevice(&a);t->GetDevice(&b);D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        return a.Get()==b.Get() && d.Width && !(d.Width&1) && d.Height && d.MipLevels==1 && d.ArraySize==1 && d.SampleDesc.Count==1 && !d.SampleDesc.Quality && (d.BindFlags&D3D11_BIND_DEPTH_STENCIL);}
    void Keep(IUnknown* p){if(!p)return;for(const auto& k:identities_)if(k.Get()==p)return;if(identities_.size()>=1024){Fail("identity budget");return;}identities_.emplace_back(p);}
    bool Reserve(uint64_t bytes){if(bytes>Budget-bundle_.payload){Fail("16 MiB payload budget");return false;}bundle_.payload+=bytes;return true;}
    void Add(const std::string& s){if(!bundle_.error.empty())return;if(s.size()>MetadataLimit-bundle_.metadata.size()){Fail("metadata budget");return;}if(Reserve(s.size()))bundle_.metadata+=s;}
    void Fail(const char* why){if(bundle_.error.empty())bundle_.error=why;if(failure_.empty())failure_=why;}
    void Abort(const char* why) noexcept {try{Fail(why);stopped_=true;recording_=false;pending_=false;event_.Reset();for(auto& p:bundle_.planes){p.staging.Reset();p.bytes.clear();}if(!root_.empty() && !writer_.valid()){if(bundle_.directory.empty())bundle_.directory=root_/"startup-failure";StartWriter();}}catch(...){stopped_=true;}}
    static void Face(std::ostream& o,const std::string& n,const D3D11_DEPTH_STENCILOP_DESC& d){o<<n<<'='<<d.StencilFailOp<<','<<d.StencilDepthFailOp<<','<<d.StencilPassOp<<','<<d.StencilFunc<<'\n';}
    static void Raster(std::ostream& o,const std::string& n,ID3D11RasterizerState* s){D3D11_RASTERIZER_DESC d{};d.FillMode=D3D11_FILL_SOLID;d.CullMode=D3D11_CULL_BACK;d.DepthClipEnable=TRUE;if(s)s->GetDesc(&d);
        o.precision(9);o<<n<<'='<<Address(s)<<','<<d.FillMode<<','<<d.CullMode<<','<<d.FrontCounterClockwise<<','<<d.DepthBias<<','<<d.DepthBiasClamp<<','<<d.SlopeScaledDepthBias<<','<<d.DepthClipEnable<<','<<d.ScissorEnable<<','<<d.MultisampleEnable<<','<<d.AntialiasedLineEnable<<'\n';}
    void StageConstants(ID3D11DeviceContext* c,const std::string& prefix) {
        if(!bundle_.error.empty())return;ComPtr<ID3D11Buffer> b;c->VSGetConstantBuffers(12,1,&b);Keep(b.Get());
        Add(prefix+"_vs_b12_identity="+Address(b.Get())+"\n");
        if(!b){Add(prefix+"_vs_b12_omission=unbound\n");return;}
        D3D11_BUFFER_DESC d{};b->GetDesc(&d);UINT first=0,count=d.ByteWidth/16;ComPtr<ID3D11DeviceContext1> c1;
        if(SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&c1)))) {ComPtr<ID3D11Buffer> ranged;c1->VSGetConstantBuffers1(12,1,&ranged,&first,&count);if(ranged.Get()!=b.Get()){Fail("constant binding changed");return;}}
        Add(prefix+"_vs_b12_range="+std::to_string(first)+","+std::to_string(count)+"\n"+prefix+"_vs_b12_byte_width="+std::to_string(d.ByteWidth)+"\n");
        if(!d.ByteWidth || d.ByteWidth>65536 || !count || uint64_t(first)*16>=d.ByteWidth){Add(prefix+"_vs_b12_omission=unsupported_size_or_range\n");return;}
        if(!Reserve(d.ByteWidth) || !bundle_.error.empty())return;ComPtr<ID3D11Device> owner;b->GetDevice(&owner);if(owner.Get()!=device_.Get()){Fail("constant device mismatch");return;}
        Plane p;p.name=prefix+"-vs-b12";p.size=d.ByteWidth;d.BindFlags=d.MiscFlags=d.StructureByteStride=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;if(FAILED(device_->CreateBuffer(&d,nullptr,&staging))){Fail("constant staging allocation");return;}
        p.staging=staging;c->CopyResource(staging.Get(),b.Get());bundle_.planes.push_back(std::move(p));
    }
    void Close(ID3D11DeviceContext* c,const char* error) {
        if(!recording_)return;recording_=false;if(error)Fail(error);
        if(bundle_.finalMask!=3)Fail("missing final eye depth");
        if(c!=context_.Get() || !SafeContext(c))Fail("unsupported final context or predication");
        if(!bundle_.error.empty()){Abort(bundle_.error.c_str());return;}
        D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};if(FAILED(device_->CreateQuery(&q,&event_))){Abort("event allocation failed");return;}
        c->End(event_.Get());pending_=true;nextPlane_=0;
    }
    static bool WriteText(const std::filesystem::path& p,const std::string& text){std::ofstream o(p,std::ios::binary|std::ios::trunc);o.write(text.data(),std::streamsize(text.size()));o.flush();const bool ok=bool(o);o.close();return ok && bool(o);}
    void Arm(const std::filesystem::path& gameRoot) {
        const auto marker=gameRoot/"NativeDepthProvenance.request";std::error_code ec;if(!std::filesystem::is_regular_file(marker,ec))return;
        root_=gameRoot/"AFWCaptures"/("DepthProvenance-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(clock_()));
        std::filesystem::create_directories(root_);std::filesystem::rename(marker,root_/"request-consumed.txt");
        if(!WriteText(root_/"capture.txt","format=AFWDepthProvenance1\nrequest=consumed\npassive=1\nrender_policy_changes=0\nper_draw_before_after_depth=0\nclock=first_eligible_frame\ndue_ms=10000,12000\nworld_eye_order=0,1\ntimeout_ms=65000\nmax_payload_bytes=16777216\nmax_draw_records_per_writer_class=32\nmax_nonwriter_records=8\n"))throw std::runtime_error("capture receipt failed");armed_=true;
    }
    void StartWriter() {
        pending_=false;event_.Reset();main_.Reset();device_.Reset();context_.Reset();identities_.clear();
        if(writer_.valid()){stopped_=true;return;}
        Bundle payload=std::move(bundle_);const auto root=root_;
        writer_=std::async(std::launch::async,[payload=std::move(payload),root]() mutable {
            try {
                std::filesystem::create_directories(payload.directory);
                std::ostringstream out;out<<"format=AFWDepthProvenance1\nstatus="<<(payload.error.empty()?"complete":"failed")<<"\nerror="<<payload.error<<"\nsample="<<payload.index<<"\nworld_eye="<<payload.eye<<"\nsequence="<<payload.sequence<<"\nelapsed_ms="<<payload.elapsed<<"\nfull_width="<<payload.width<<"\nfull_height="<<payload.height<<"\npayload_bytes="<<payload.payload<<"\nfinal_eye_mask="<<payload.finalMask<<'\n';
                out<<"observer_records_may_repeat_original_draw=1\ncounters=observer_invocations_not_unique_gpu_draws\n";
                for(unsigned i=0;i<3;++i){const char* name=i==2?"depth_tested_nonwriter":i?"ordinary":"retained";
                    out<<name<<(i==2?"_draws_seen=":"_writers_seen=")<<payload.seen[i]<<'\n'<<name<<"_sampled="<<payload.sampled[i]<<'\n'<<name<<"_not_sampled="<<payload.unsampled[i]<<'\n'<<name<<"_predicate_omissions="<<payload.predicateOmissions[i]<<'\n';}
                out<<"sampling_truncated="<<((payload.unsampled[0]+payload.unsampled[1]+payload.unsampled[2]+payload.predicateOmissions[0]+payload.predicateOmissions[1]+payload.predicateOmissions[2])!=0)<<"\ncomplete_producer_coverage=0\n";
                bool ok=WriteText(payload.directory/"metadata.txt",payload.metadata);
                for(const auto& p:payload.planes){out<<(p.texture?"plane=":"blob=")<<p.name<<" bytes="<<p.size;if(p.texture)out<<" x="<<p.x<<" y="<<p.y<<" width="<<p.header.width<<" height="<<p.header.height<<" full_width="<<payload.width<<" full_height="<<payload.height<<" format=41";out<<'\n';
                    if(!payload.error.empty())continue;if(p.bytes.size()!=p.size){ok=false;continue;}
                    std::ofstream f(payload.directory/(p.name+(p.texture?".afw":".bin")),std::ios::binary|std::ios::trunc);
                    if(p.texture)f.write(reinterpret_cast<const char*>(&p.header),sizeof(p.header));f.write(reinterpret_cast<const char*>(p.bytes.data()),std::streamsize(p.bytes.size()));f.flush();ok=bool(f)&&ok;f.close();ok=bool(f)&&ok;}
                if(!ok)out<<"io_error=1\n";ok=WriteText(payload.directory/"manifest.txt",out.str())&&ok;
                if(!ok || !payload.error.empty())WriteText(root/"failure.txt",payload.error.empty()?"capture file write failed":payload.error);
                return ok && payload.error.empty();
            } catch(...) {try{WriteText(root/"failure.txt","exception writing sample");}catch(...){}return false;}
        });writerSample_=true;
    }
    void ReportSchedule() {
        if(scheduleQueued_ || Busy() || root_.empty())return;const auto root=root_;const auto selected=selected_,completed=completed_;const bool deadline=deadline_;const auto failure=failure_;
        writer_=std::async(std::launch::async,[root,selected,completed,deadline,failure]{try{return WriteText(root/"schedule.txt","selected="+std::to_string(selected)+"\ncompleted="+std::to_string(completed)+"\nexpected=2\ndeadline_reached="+std::to_string(deadline)+"\nfailure="+failure+"\n");}catch(...){return false;}});writerSample_=false;scheduleQueued_=true;
    }
};
} // namespace afw_depth_provenance
