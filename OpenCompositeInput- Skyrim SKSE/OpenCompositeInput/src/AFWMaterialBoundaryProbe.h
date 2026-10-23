#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>
#include <vector>
#include <cstring>
#include <cstdint>
#include <set>
#include <algorithm>
#include "AFWComputeReadObserver.h"

namespace afw_probe {
// Diagnostic only. Observes actual bound MRT identities in the main-depth
// domain, and their subsequent PS/CS SRV use. Bindings are NOT shader semantics,
// executed pixel coverage, or proof of a complete prepass. Copies only depth;
// never supplies a material/native-player texture to the displayed image.
class MaterialBoundaryProbe {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    using Clock=std::chrono::steady_clock;
    struct Attachment { Ptr<ID3D11Resource> resource; unsigned slot{}; };
    std::array<Attachment,32> attachments_{};
    unsigned attachmentCount_=0, eventCount_=0, attempts_=0, eyes_=0;
    uint32_t sequence_=0, eye_=2, lastTick_=UINT32_MAX;
    uint64_t identity_=0;
    ID3D11DeviceContext* context_=nullptr;
    Ptr<ID3D11Texture2D> depth_, staging_;
    Ptr<ID3D11Query> ready_;
    D3D11_TEXTURE2D_DESC layout_{};
    std::ostringstream trace_;
    std::set<std::string> readEvents_;
    std::set<std::string> computeEvents_;
    uint64_t repeatedReadEvents_=0;
    uint64_t draws_=0, dispatches_=0, computeDropped_=0;
    ComputeReadObserver::Stats computeBegin_{};
    std::future<bool> writer_;
    Clock::time_point start_{}, next_{};
    bool started_=false, selected_=false, closed_=false, copied_=false, pending_=false;
    bool initialized_=false, stopped_=false;
    bool boundaryOnly_=false;
    unsigned serial_=0;
    std::filesystem::path directory_;
    void Event(const std::string& s) {
        if(eventCount_++<96) trace_<<s<<'\n';
    }
    static std::string DebugName(ID3D11DeviceChild* object) {
        // Optional application-supplied label, not reflection/semantic proof.
        const GUID nameId{0x429b8c22,0x9188,0x4b0c,{0x87,0x42,0xac,0xb0,0xbf,0x85,0xc2,0x00}};
        char bytes[512]{}; UINT size=sizeof(bytes);
        if(!object || FAILED(object->GetPrivateData(nameId,&size,bytes))) return {};
        size=(std::min)(size,UINT(sizeof(bytes)));
        std::string text(bytes,bytes+size);
        for(auto& ch:text) if(static_cast<unsigned char>(ch)<32 || ch=='"') ch=' ';
        return text;
    }
    static void Describe(std::ostream& out,ID3D11Resource* resource) {
        out<<resource;
        Ptr<ID3D11Texture2D> t;
        if(resource && SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&t)))) {
            D3D11_TEXTURE2D_DESC d{}; t->GetDesc(&d);
            out<<'['<<d.Width<<','<<d.Height<<','<<d.Format<<']';
        }
        const auto label=DebugName(resource); if(!label.empty()) out<<" name=\""<<label<<'"';
    }
    void ComputeBindings(ID3D11DeviceContext* c,ID3D11ShaderResourceView* const* srvs,const ObservedDispatch& dispatch) {
        Ptr<ID3D11ComputeShader> cs; c->CSGetShader(&cs,nullptr,nullptr);
        std::ostringstream event;
        event<<"compute_bindings shader="<<cs.Get()<<" label=\""<<DebugName(cs.Get())<<"\" caller="<<std::hex<<dispatch.caller<<std::dec
             <<" indirect="<<dispatch.indirect<<" groups="<<dispatch.x<<','<<dispatch.y<<','<<dispatch.z
             <<" arguments="<<dispatch.arguments<<" offset="<<dispatch.offset;
        Ptr<ID3D11Predicate> pred; BOOL value{}; c->GetPredication(&pred,&value);
        event<<" predicate="<<pred.Get()<<','<<value;
        for(unsigned i=0;i<128;++i) if(srvs[i]) {
            Ptr<ID3D11Resource> r; srvs[i]->GetResource(&r);
            event<<" t"<<i<<'='; Describe(event,r.Get());
        }
        ID3D11UnorderedAccessView* raw[8]{}; c->CSGetUnorderedAccessViews(0,8,raw);
        for(unsigned i=0;i<8;++i) {
            Ptr<ID3D11UnorderedAccessView> uav; uav.Attach(raw[i]);
            if(!uav) continue;
            Ptr<ID3D11Resource> r; uav->GetResource(&r);
            event<<" u"<<i<<'='; Describe(event,r.Get());
        }
        const auto text=event.str();
        if(computeEvents_.contains(text)) return;
        // Separate budget: unrelated early dispatches cannot exhaust the MRT
        // dependency trace. At most 64 unique binding records per sample.
        if(computeEvents_.size()>=64) { ++computeDropped_; return; }
        computeEvents_.insert(text);
        trace_<<text<<'\n';
        MEMORY_BASIC_INFORMATION mbi{};
        if(dispatch.caller && VirtualQuery(reinterpret_cast<void*>(dispatch.caller),&mbi,sizeof(mbi)) && mbi.Type==MEM_IMAGE) {
            char path[1024]{};
            if(GetModuleFileNameA(static_cast<HMODULE>(mbi.AllocationBase),path,sizeof(path)))
                trace_<<"compute_callsite caller="<<std::hex<<dispatch.caller<<" rva="
                    <<dispatch.caller-reinterpret_cast<uintptr_t>(mbi.AllocationBase)<<std::dec<<" module="<<path<<'\n';
        }
    }
    void DropFrame(const char* why) {
        Event(std::string("frame_end=")+why);
        selected_=false; closed_=true;
        attachments_={}; attachmentCount_=0; depth_.Reset();
    }
    void Save(std::vector<uint8_t> bytes={}) {
        auto info=trace_.str(); trace_.str(""); trace_.clear();
        auto file=directory_/ ("sample-"+std::to_string(++serial_));
        writer_=std::async(std::launch::async,[file,info=std::move(info),bytes=std::move(bytes)] {
            if(!bytes.empty()) {
                std::ofstream out(file.string()+"-depth.bin",std::ios::binary);
                out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
                if(!out) return false;
            }
            std::ofstream meta(file.string()+".txt");
            meta<<info<<"depth_bytes="<<bytes.size()<<"\nbundle_complete=1\n";
            return bool(meta);
        });
        pending_=closed_=false; staging_.Reset(); ready_.Reset();
    }
    void Poll(ID3D11DeviceContext* c) {
        if(writer_.valid()) {
            if(writer_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            if(writer_.get()) ++saved; else { failure="writer_failed"; stopped_=true; }
        }
        if(!closed_ || !pending_ || c!=context_) return;
        if(!copied_) { Save(); return; }
        const auto hr=c->GetData(ready_.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if(hr==S_FALSE) return;
        if(FAILED(hr)) { failure="depth_query_failed"; stopped_=true; return; }
        D3D11_MAPPED_SUBRESOURCE m{};
        const auto map=c->Map(staging_.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
        if(map==DXGI_ERROR_WAS_STILL_DRAWING) return;
        if(FAILED(map)) { failure="depth_map_failed"; stopped_=true; return; }
        auto keep=staging_;
        struct Unmap { ID3D11DeviceContext* c; ID3D11Texture2D* t; ~Unmap(){c->Unmap(t,0);} } unmap{c,keep.Get()};
        // Allocate only after the GPU is ready. One staging + one CPU payload,
        // and no second sample until the previous background write is done.
        std::vector<uint8_t> bytes(size_t(layout_.Width)*layout_.Height*4);
        for(UINT y=0;y<layout_.Height;++y)
            memcpy(bytes.data()+size_t(y)*layout_.Width*4,static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch,layout_.Width*4);
        // Keep the staging COM reference alive until Unmap, even though Save
        // releases the member and transfers only the CPU payload to the worker.
        Save(std::move(bytes));
    }
    void Snapshot(ID3D11DeviceContext* c) {
        if(copied_ || !depth_) return;
        depth_->GetDesc(&layout_);
        const auto& d=layout_;
        const bool format=d.Format==DXGI_FORMAT_R24G8_TYPELESS || d.Format==DXGI_FORMAT_D24_UNORM_S8_UINT ||
            d.Format==DXGI_FORMAT_R32_TYPELESS || d.Format==DXGI_FORMAT_D32_FLOAT;
        if(!format || !d.Width || d.Width%2 || !d.Height || d.MipLevels!=1 || d.ArraySize!=1 || d.SampleDesc.Count!=1 ||
            uint64_t(d.Width)*d.Height*4>MaxPlaneBytes) { Event("depth_snapshot_rejected=layout_or_budget"); return; }
        Ptr<ID3D11Device> device; c->GetDevice(&device);
        auto desc=d; desc.BindFlags=desc.MiscFlags=0; desc.Usage=D3D11_USAGE_STAGING; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(device->CreateTexture2D(&desc,nullptr,&staging_))) { Event("depth_snapshot_rejected=allocation"); return; }
        D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT,0};
        if(FAILED(device->CreateQuery(&qd,&ready_))) { staging_.Reset(); Event("depth_snapshot_rejected=query"); return; }
        // Full depth subresource copy (D3D11 restriction). No raster/binding or
        // predicate changes, no render-thread wait/Flush, and no native oracle
        // rendered. Copied data is the experiment's current depth, NOT truth.
        c->CopyResource(staging_.Get(),depth_.Get()); c->End(ready_.Get()); copied_=true;
        trace_<<"depth_layout="<<d.Width<<','<<d.Height<<','<<d.Format<<"\n"
              <<"depth_snapshot_event="<<eventCount_<<"\ndepth_is_native_oracle=0\n";
    }
    void Read(ID3D11DeviceContext* c,bool compute,const ObservedDispatch& dispatch={}) {
        ID3D11ShaderResourceView* raw[128]{};
        if(compute) c->CSGetShaderResources(0,128,raw); else c->PSGetShaderResources(0,128,raw);
        std::array<Ptr<ID3D11ShaderResourceView>,128> keep;
        for(unsigned i=0;i<128;++i) keep[i].Attach(raw[i]);
        if(compute) ComputeBindings(c,raw,dispatch);
        uint32_t materialSlots=0; bool depthRead=false;
        std::ostringstream event; event<<(compute?"dispatch":"draw")<<" bound_read_candidates";
        for(unsigned i=0;i<128;++i) {
            auto& srv=keep[i];
            if(!srv) continue;
            Ptr<ID3D11Resource> r; srv->GetResource(&r);
            if(r.Get()==depth_.Get()) { depthRead=true; event<<" depth@"<<i; }
            for(unsigned j=0;j<attachmentCount_;++j) if(r==attachments_[j].resource) {
                materialSlots|=1u<<attachments_[j].slot;
                event<<" mrt"<<attachments_[j].slot<<'@'<<i;
            }
        }
        if(!materialSlots && !depthRead) return;
        Ptr<ID3D11ComputeShader> cs; Ptr<ID3D11PixelShader> ps;
        if(compute) c->CSGetShader(&cs,nullptr,nullptr); else c->PSGetShader(&ps,nullptr,nullptr);
        if((compute && !cs) || (!compute && !ps)) return;
        // Shader execution boundary, but NOT shader-bytecode reflection: a
        // bound SRV may be unused by this shader. Treat it as a candidate.
        event<<" shader="<<(compute?static_cast<void*>(cs.Get()):static_cast<void*>(ps.Get()));
        Ptr<ID3D11Predicate> pred; BOOL value{}; c->GetPredication(&pred,&value);
        event<<" predicate="<<pred.Get()<<','<<value;
        const auto text=event.str();
        if(readEvents_.find(text)!=readEvents_.end()) ++repeatedReadEvents_;
        else if(readEvents_.size()<96) { readEvents_.insert(text); Event(text); }
        // Slot-zero-only reads include Utility shadow masks (observed PS t14),
        // long before material completion. Require a higher MRT dependency.
        // Still only a candidate boundary, NOT shader semantics/visibility proof.
        if((materialSlots&~1u) && !copied_ && !pred) Snapshot(c);
    }
public:
    static constexpr uint64_t MaxPlaneBytes=64ull*1024*1024; // <=128 MiB staging+CPU
    unsigned saved=0;
    std::string failure;
    bool Active() const { return selected_ && !stopped_; }
    bool Done() const { return stopped_ || (eyes_==3 && !selected_ && !pending_ && !writer_.valid()); }
    const std::filesystem::path& Directory() const { return directory_; }
    bool BoundaryOnly() const { return boundaryOnly_; }
    // Arm once per process. Directory is caller-owned, never recursively removed.
    void Arm(const std::filesystem::path& path) {
        if(initialized_) return;
        std::filesystem::create_directories(path); directory_=path; initialized_=true;
    }
    void TryRequest(const std::filesystem::path& root) noexcept {
        if(initialized_) return;
        try {
            initialized_=true; // only check once, not every geometry/draw
            auto request=root/"AFWMaterialBoundary.request";
            const auto boundaryRequest=root/"AFWMaterialBoundaryOnly.request";
            if(std::filesystem::exists(boundaryRequest)) {
                if(std::filesystem::exists(request)) { Stop("ambiguous_requests"); return; }
                request=boundaryRequest; boundaryOnly_=true;
            }
            if(!std::filesystem::exists(request)) return;
            directory_=root/"AFWCaptures"/("MaterialBoundary-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
            std::filesystem::create_directories(directory_);
            std::filesystem::rename(request,directory_/"request-consumed.txt");
        } catch(...) { stopped_=true; failure="request_failed"; }
    }
    void Stop(const char* reason) noexcept { stopped_=true; failure=reason; }
    void Tick(ID3D11DeviceContext* c,uint32_t sequence,unsigned eye,uint64_t identity,bool gameplay,
        uint64_t issued,uint64_t rejected,uint64_t missingClear,Clock::time_point now=Clock::now()) noexcept {
        if(directory_.empty() || stopped_) return;
        try {
            if(c && c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE) Poll(c);
            if(lastTick_==sequence && gameplay && c==context_ && identity==identity_) return;
            lastTick_=sequence;
            if(selected_) {
                trace_<<"depth_issued_end="<<issued<<"\ndepth_rejected_end="<<rejected<<"\ndepth_missing_clear_end="<<missingClear
                    <<"\nrepeated_read_events="<<repeatedReadEvents_<<'\n';
                const auto cs=ComputeReadObserver::Counters();
                trace_<<"draw_observations="<<draws_<<"\ndispatch_observations="<<dispatches_
                    <<"\ncompute_unique="<<computeEvents_.size()<<"\ncompute_records_dropped="<<computeDropped_
                    <<"\ncompute_direct="<<cs.direct-computeBegin_.direct<<"\ncompute_indirect="<<cs.indirect-computeBegin_.indirect
                    <<"\ncompute_foreign="<<cs.foreign-computeBegin_.foreign<<"\ncompute_zero="<<cs.zero-computeBegin_.zero
                    <<"\ncompute_bindings="<<cs.bindings-computeBegin_.bindings<<"\ncompute_entries="<<cs.entries
                    <<"\ncompute_observer_failed="<<cs.failed<<"\ncompute_coverage_certified=0\n";
                DropFrame(gameplay && c==context_ && identity==identity_ ? "next_frame" : "domain_changed");
            }
            if(!gameplay || !c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !identity || eye>1) { started_=false; return; }
            if(!started_) { start_=now; next_=now+std::chrono::seconds(10); started_=true; }
            if(now-start_>std::chrono::seconds(35)) { Stop("timeout"); return; }
            if(pending_ || writer_.valid() || eyes_==3 || now<next_ || (eyes_&(1u<<eye))) return;
            if(attempts_++>=4) { Stop("attempt_limit"); return; }
            context_=c; identity_=identity; sequence_=sequence; eye_=eye;
            selected_=pending_=true; closed_=copied_=false; eventCount_=0;
            readEvents_.clear(); repeatedReadEvents_=0;
            computeEvents_.clear(); computeDropped_=draws_=dispatches_=0;
            computeBegin_=ComputeReadObserver::Counters();
            attachments_={}; attachmentCount_=0;
            eyes_|=1u<<eye; next_=now+std::chrono::seconds(2);
            trace_<<"probe_version=3\nsequence="<<sequence<<"\nworld_eye="<<eye<<"\nmain_depth_identity="<<identity
                  <<"\ndepth_issued_begin="<<issued<<"\ndepth_rejected_begin="<<rejected<<"\ndepth_missing_clear_begin="<<missingClear
                  <<"\nfirst_scope_may_be_partial=1\nvisibility_certified=0\ncolor_changes=0\n";
        } catch(...) { Stop("tick_exception"); }
    }
    // Called at actual public draw entry, not shader setup: IA/OM state may be
    // installed after SetupGeometry. Duplicate observation is idempotent for
    // attachment identity; these are candidate writes, never pixel/draw counts.
    void BeforeDraw(ID3D11DeviceContext* c) noexcept {
        if(!Active() || c!=context_) return;
        try {
            ++draws_;
            Read(c,false);
            Ptr<ID3D11DepthStencilView> dsv; ID3D11RenderTargetView* raw[8]{};
            c->OMGetRenderTargets(8,raw,&dsv);
            std::array<Ptr<ID3D11RenderTargetView>,8> rt;
            for(unsigned i=0;i<8;++i) rt[i].Attach(raw[i]);
            Ptr<ID3D11Resource> resource; if(dsv) dsv->GetResource(&resource);
            if(reinterpret_cast<uint64_t>(resource.Get())!=identity_) return;
            if(FAILED(resource.As(&depth_))) return;
            Ptr<ID3D11BlendState> bs; FLOAT factors[4]{}; UINT mask{}; c->OMGetBlendState(&bs,factors,&mask);
            D3D11_BLEND_DESC blend{}; for(auto& b:blend.RenderTarget) b.RenderTargetWriteMask=15;
            if(bs) bs->GetDesc(&blend);
            for(unsigned i=0;i<8;++i) if(rt[i] && blend.RenderTarget[blend.IndependentBlendEnable?i:0].RenderTargetWriteMask) {
                Ptr<ID3D11Resource> r; rt[i]->GetResource(&r);
                bool known=false; for(unsigned j=0;j<attachmentCount_;++j) known|=attachments_[j].resource==r && attachments_[j].slot==i;
                if(known) continue;
                if(attachmentCount_==attachments_.size()) { Event("attachment_capacity_exceeded=1"); continue; }
                attachments_[attachmentCount_++]={r,i};
                Ptr<ID3D11Texture2D> t; D3D11_TEXTURE2D_DESC d{}; if(SUCCEEDED(r.As(&t))) t->GetDesc(&d);
                D3D11_RENDER_TARGET_VIEW_DESC view{}; rt[i]->GetDesc(&view);
                std::ostringstream s; s<<"attachment slot="<<i<<" resource="<<r.Get()<<" layout="<<d.Width<<','<<d.Height<<','<<d.Format
                    <<" view_format="<<view.Format<<" write_mask="<<unsigned(blend.RenderTarget[blend.IndependentBlendEnable?i:0].RenderTargetWriteMask);
                Event(s.str());
            }
        } catch(...) { Stop("draw_observation_exception"); }
    }
    void BeforeDispatch(ID3D11DeviceContext* c,const ObservedDispatch& dispatch={}) noexcept {
        if(!Active() || c!=context_) return;
        try { ++dispatches_; Read(c,true,dispatch); } catch(...) { Stop("compute_observation_exception"); }
    }
};
inline MaterialBoundaryProbe materialBoundaryProbe;
} // namespace afw_probe
