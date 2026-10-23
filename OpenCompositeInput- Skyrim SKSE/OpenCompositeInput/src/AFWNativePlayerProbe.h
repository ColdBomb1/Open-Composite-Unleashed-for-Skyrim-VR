#pragma once
#include "AFWBodyPairCapture.h"
#include "AFWDrawObserver.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativePlayerProbeContract.h"
#include <iomanip>
#include <memory>

namespace afw_probe {
inline thread_local unsigned nativePlayerReplayDepth = 0;

// Independent of BodyProbe's lighting-only runtime scope. Utility observation
// must not publish depth-prepass draws as production body-mask lighting.
struct NativeUtilityScope {
    bool active = false, player = false;
    uintptr_t geometry = 0;
    uint32_t technique = 0, flags = 0;
    template<class Node> void Enter(Node* node, Node* first, Node* third, uint32_t pass, uint32_t renderFlags) {
        *this = {}; active = true; geometry = reinterpret_cast<uintptr_t>(node);
        technique = pass; flags = renderFlags;
        for (unsigned n = 0; node && n < 64; ++n, node = node->parent)
            if (node == first || node == third) { player = true; break; }
    }
};

// Original shaders, original draw arguments, private MRTs and private depth.
// Diagnostic ONLY: world occlusion, deferred lighting and HUD are not provided.
// EQUAL draws are deliberately NOT changed to ALWAYS: missing prerequisite
// depth must be visible in the result, not hidden by a permissive depth test.
class NativePlayerReplay {
public:
    using Texture = Microsoft::WRL::ComPtr<ID3D11Texture2D>;
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Target { Texture original, texture; Ptr<ID3D11RenderTargetView> view; };
    std::vector<Target> targets;
    Texture depth;
    Ptr<ID3D11DepthStencilView> depthView;
    uint32_t draws = 0, rejected = 0, utilityDraws = 0;
    // Real-eye color/MV crops and full main depth copied immediately after the corresponding
    // accepted player lighting draw, NOT from the final/postprocessed submit.
    // Staging surfaces are refreshed on the GPU and mapped only after Submit.
    std::array<Texture, 3> sameStage; // original depth, slot-0 color, slot-1 raw channels
    uint32_t sameStageDraw = 0, sameStageEye = 2;
    size_t sameStageColorIndex = SIZE_MAX, sameStageMotionIndex = SIZE_MAX;
    std::string sameStageFailure = "no_accepted_lighting_snapshot";
    uint64_t sameStageBytes = 0;
    uint64_t allocated = 0;
    std::ostringstream trace;
    static constexpr uint64_t Budget = 512ull * 1024 * 1024;
    static UINT Bytes(DXGI_FORMAT f) {
        switch (f) {
        case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_UNORM:
        case DXGI_FORMAT_R32G8X24_TYPELESS: return 8;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R11G11B10_FLOAT:
        case DXGI_FORMAT_R16G16_FLOAT: case DXGI_FORMAT_R16G16_UNORM:
        case DXGI_FORMAT_R32_FLOAT: case DXGI_FORMAT_R32_TYPELESS:
        case DXGI_FORMAT_R24G8_TYPELESS: return 4;
        case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_R16_UNORM: return 2;
        case DXGI_FORMAT_R8_UNORM: case DXGI_FORMAT_R8_UINT: return 1;
        default: return 0;
        }
    }
    static bool Single(const D3D11_TEXTURE2D_DESC& d) {
        return d.Width && d.Height && d.MipLevels == 1 && d.ArraySize == 1 && d.SampleDesc.Count == 1;
    }
    bool Allocate(ID3D11Device* device, D3D11_TEXTURE2D_DESC d, UINT bind, Texture& out) {
        const auto bytes = uint64_t(d.Width)*d.Height*Bytes(d.Format);
        if (!Single(d) || !bytes || bytes > Budget - allocated) return false;
        d.BindFlags = bind; d.Usage = D3D11_USAGE_DEFAULT; d.CPUAccessFlags = d.MiscFlags = 0;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &out))) return false;
        allocated += bytes; return true;
    }
    bool Reject(const char* why) { ++rejected; trace << " reject=" << why << '\n'; return false; }

    bool SameStageReady() const {
        return sameStageFailure.empty() && sameStageDraw == draws && sameStageEye < 2 &&
            sameStage[0] && sameStage[1] && sameStage[2] &&
            sameStageColorIndex < targets.size() && sameStageMotionIndex < targets.size();
    }
    void SnapshotSameStage(ID3D11DeviceContext* ctx, ID3D11Device* device, ID3D11Texture2D* originalDepth,
        uint32_t eye, size_t colorIndex, size_t motionIndex) {
        sameStageFailure = "missing_distinct_mrt01";
        if (eye > 1 || colorIndex >= targets.size() || motionIndex >= targets.size() || colorIndex == motionIndex) return;
        ID3D11Texture2D* sources[]{originalDepth, targets[colorIndex].original.Get(), targets[motionIndex].original.Get()};
        uint64_t bytes = 0;
        for (size_t i=0; i<3; ++i) {
            D3D11_TEXTURE2D_DESC desc{}; sources[i]->GetDesc(&desc);
            if (!Single(desc) || desc.Width % 2 || !Bytes(desc.Format)) { sameStageFailure="snapshot_layout"; return; }
            // D3D11 requires a whole-subresource copy for depth/stencil.
            // Save both depth halves, but only the current real half is an oracle.
            if (i) desc.Width /= 2;
            bytes += uint64_t(desc.Width)*desc.Height*Bytes(desc.Format);
            if (bytes > Budget) { sameStageFailure="snapshot_budget"; return; }
            desc.BindFlags=desc.MiscFlags=0; desc.Usage=D3D11_USAGE_STAGING; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if (sameStage[i]) {
                D3D11_TEXTURE2D_DESC old{}; sameStage[i]->GetDesc(&old);
                if (old.Width!=desc.Width || old.Height!=desc.Height || old.Format!=desc.Format) {
                    sameStageFailure="snapshot_layout_changed"; return;
                }
            } else if (FAILED(device->CreateTexture2D(&desc,nullptr,&sameStage[i]))) {
                sameStageFailure="snapshot_allocate"; return;
            }
            if (!i) ctx->CopyResource(sameStage[i].Get(),sources[i]);
            else {
                D3D11_BOX box{eye*desc.Width,0,0,(eye+1)*desc.Width,desc.Height,1};
                ctx->CopySubresourceRegion(sameStage[i].Get(),0,0,0,0,sources[i],0,&box);
            }
        }
        sameStageBytes=bytes; sameStageDraw=draws; sameStageEye=eye;
        sameStageColorIndex=colorIndex; sameStageMotionIndex=motionIndex; sameStageFailure.clear();
        trace << " same_stage_snapshot_draw="<<draws<<" eye="<<eye<<" color_index="<<colorIndex
              <<" motion_index="<<motionIndex<<'\n';
    }

    static bool NeedsBlendValidation(const D3D11_RENDER_TARGET_BLEND_DESC& b) {
        if (!b.BlendEnable || !b.RenderTargetWriteMask) return false;
        const bool color = (b.RenderTargetWriteMask & 7) &&
            (b.SrcBlend != D3D11_BLEND_ONE || b.DestBlend != D3D11_BLEND_ZERO || b.BlendOp != D3D11_BLEND_OP_ADD);
        const bool alpha = (b.RenderTargetWriteMask & 8) &&
            (b.SrcBlendAlpha != D3D11_BLEND_ONE || b.DestBlendAlpha != D3D11_BLEND_ZERO || b.BlendOpAlpha != D3D11_BLEND_OP_ADD);
        return color || alpha;
    }

    template<class Draw>
    bool DrawPlayer(ID3D11DeviceContext* ctx, uintptr_t identity,
        const afw_native_probe::RasterV1& game, Draw draw, bool utility = false, uint32_t referenceEye = 2) {
        if (!ctx || !identity || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE ||
            game.scissorCount > D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE)
            return Reject("context_or_raster");
        Ptr<ID3D11DepthStencilView> savedDepth;
        std::array<Ptr<ID3D11RenderTargetView>, 8> saved;
        ID3D11RenderTargetView* raw[8]{};
        ctx->OMGetRenderTargets(8, raw, &savedDepth);
        for (size_t i = 0; i < 8; ++i) saved[i].Attach(raw[i]);
        Ptr<ID3D11Resource> resource;
        if (savedDepth) savedDepth->GetResource(&resource);
        if (!resource || reinterpret_cast<uintptr_t>(resource.Get()) != identity) return Reject("non_main_depth");
        Texture originalDepth;
        if (FAILED(resource.As(&originalDepth))) return Reject("depth_resource");
        D3D11_TEXTURE2D_DESC desc{}; originalDepth->GetDesc(&desc);
        D3D11_DEPTH_STENCIL_VIEW_DESC view{}; savedDepth->GetDesc(&view);
        trace << " depth_layout=" << desc.Width << ',' << desc.Height << ',' << desc.Format
              << ',' << view.Format << ',' << view.Flags << " samples=" << desc.SampleDesc.Count;
        if (!Single(desc) || desc.Width % 2 || view.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2D ||
            view.Texture2D.MipSlice || view.Flags) return Reject("depth_layout_or_readonly_view");
        Ptr<ID3D11VertexShader> vs; Ptr<ID3D11PixelShader> ps; Ptr<ID3D11GeometryShader> gs;
        ctx->VSGetShader(&vs, nullptr, nullptr); ctx->PSGetShader(&ps, nullptr, nullptr); ctx->GSGetShader(&gs, nullptr, nullptr);
        trace << " vs=" << vs.Get() << " ps=" << ps.Get() << " gs=" << gs.Get();
        Ptr<ID3D11DepthStencilState> ds; UINT ref{}; ctx->OMGetDepthStencilState(&ds, &ref);
        D3D11_DEPTH_STENCIL_DESC state{};
        state.DepthEnable = TRUE; state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        state.DepthFunc = D3D11_COMPARISON_LESS;
        if (ds) ds->GetDesc(&state);
        trace << " draw=" << draws << " depth_write=" << state.DepthWriteMask << " depth_func=" << state.DepthFunc
              << " depth_enable=" << state.DepthEnable << " stencil_enable=" << state.StencilEnable
              << " stencil_ref=" << ref << " stencil_masks=" << unsigned(state.StencilReadMask) << ',' << unsigned(state.StencilWriteMask);
        if (!state.DepthEnable || state.StencilEnable ||
            (state.DepthFunc != D3D11_COMPARISON_LESS && state.DepthFunc != D3D11_COMPARISON_LESS_EQUAL &&
             state.DepthFunc != D3D11_COMPARISON_EQUAL)) return Reject("depth_or_stencil");
        if (utility && state.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ALL)
            return Reject("utility_not_depth_writer");
        Ptr<ID3D11BlendState> blend; FLOAT factors[4]; UINT sampleMask;
        ctx->OMGetBlendState(&blend, factors, &sampleMask);
        D3D11_BLEND_DESC bd{};
        for (auto& b : bd.RenderTarget) {
            b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;
            b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_ZERO;
            b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;
            b.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        }
        if (blend) blend->GetDesc(&bd);
        trace << " blend_independent=" << bd.IndependentBlendEnable << " a2c=" << bd.AlphaToCoverageEnable
              << " sample_mask=" << sampleMask << " blend_factor=" << factors[0] << ',' << factors[1] << ',' << factors[2] << ',' << factors[3];
        bool needsDestination = false;
        for (size_t i = 0; i < 8; ++i) if (saved[i]) {
            const auto& b = bd.RenderTarget[bd.IndependentBlendEnable ? i : 0];
            // Log every bound target even when rejecting. BlendEnable alone is
            // not proof of transparency (ONE/ZERO/ADD is an opaque overwrite).
            trace << " blend" << i << '=' << b.BlendEnable << ',' << unsigned(b.RenderTargetWriteMask)
                  << ',' << b.SrcBlend << ',' << b.DestBlend << ',' << b.BlendOp
                  << ',' << b.SrcBlendAlpha << ',' << b.DestBlendAlpha << ',' << b.BlendOpAlpha;
            needsDestination |= NeedsBlendValidation(b);
        }
        if (bd.AlphaToCoverageEnable) return Reject("alpha_to_coverage");
        // Still conservative about unused PS outputs: log, don't label these
        // draws transparent or claim a final-alpha contract from scratch MRTs.
        if (needsDestination) return Reject("unverified_blend_equation");
        ID3D11Buffer* so[4]{}; ctx->SOGetTargets(4, so);
        bool sideEffect = false;
        for (auto* p : so) if (p) { sideEffect = true; p->Release(); }
        ID3D11UnorderedAccessView* uav[8]{};
        ctx->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 8, uav);
        for (auto* p : uav) if (p) { sideEffect = true; p->Release(); }
        if (sideEffect) return Reject("stream_output_or_uav");
        Ptr<ID3D11Device> device; ctx->GetDevice(&device);
        if (!depth) {
            if (!Allocate(device.Get(), desc, D3D11_BIND_DEPTH_STENCIL, depth) ||
                FAILED(device->CreateDepthStencilView(depth.Get(), &view, &depthView))) return Reject("depth_allocate");
            const uint32_t tag=1;
            if (FAILED(depth->SetPrivateData(afw_native_probe::PrivateDepthGuid,sizeof(tag),&tag)))
                return Reject("private_depth_tag");
            // Independent player geometry, NOT a copy of stale skipped-eye depth.
            const UINT clearFlags = D3D11_CLEAR_DEPTH |
                ((view.Format==DXGI_FORMAT_D24_UNORM_S8_UINT || view.Format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT) ? D3D11_CLEAR_STENCIL : 0);
            ctx->ClearDepthStencilView(depthView.Get(), clearFlags, 1, 0);
        } else {
            D3D11_TEXTURE2D_DESC old{}; depth->GetDesc(&old);
            D3D11_DEPTH_STENCIL_VIEW_DESC oldView{}; depthView->GetDesc(&oldView);
            if (old.Width != desc.Width || old.Height != desc.Height || old.Format != desc.Format ||
                oldView.Format != view.Format) return Reject("depth_changed_midframe");
        }
        ID3D11RenderTargetView* output[8]{};
        std::array<size_t, 8> indices; indices.fill(SIZE_MAX);
        for (size_t i = 0; i < 8; ++i) if (saved[i]) {
            Ptr<ID3D11Resource> r; saved[i]->GetResource(&r); Texture t;
            if (FAILED(r.As(&t))) return Reject("mrt_resource");
            D3D11_TEXTURE2D_DESC td{}; t->GetDesc(&td);
            D3D11_RENDER_TARGET_VIEW_DESC vd{}; saved[i]->GetDesc(&vd);
            if (td.Width != desc.Width || td.Height != desc.Height || !Single(td) ||
                vd.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D || vd.Texture2D.MipSlice)
                return Reject("mrt_layout");
            size_t index = 0;
            for (; index < targets.size(); ++index) if (targets[index].original == t) break;
            if (index == targets.size()) {
                if (targets.size() == 8) return Reject("mrt_count");
                Target next; next.original = t;
                if (!Allocate(device.Get(), td, D3D11_BIND_RENDER_TARGET, next.texture) ||
                    FAILED(device->CreateRenderTargetView(next.texture.Get(), &vd, &next.view))) return Reject("mrt_allocate");
                const FLOAT zero[4]{}; ctx->ClearRenderTargetView(next.view.Get(), zero);
                targets.push_back(std::move(next));
            }
            D3D11_RENDER_TARGET_VIEW_DESC old{}; targets[index].view->GetDesc(&old);
            if (old.Format != vd.Format) return Reject("mrt_view_changed");
            output[i] = targets[index].view.Get();
            indices[i] = index;
            trace << " rt" << i << '=' << index << ':' << vd.Format;
        }
        D3D11_VIEWPORT vp[16]{}; UINT numVP=16; ctx->RSGetViewports(&numVP,vp);
        for (UINT i=0;i<numVP;++i) trace << " vp"<<i<<'='<<vp[i].TopLeftX<<','<<vp[i].TopLeftY<<','<<vp[i].Width<<','<<vp[i].Height<<','<<vp[i].MinDepth<<','<<vp[i].MaxDepth;
        trace << '\n';
        // Changing to a private DSV exits OC's main-eye raster scope. Restore
        // the original GAME state, not the already clipped AFW clone.
        ctx->OMSetRenderTargets(8, output, depthView.Get());
        ctx->RSSetState(game.rasterizer);
        ctx->RSSetScissorRects(game.scissorCount, game.scissorCount ? game.scissors : nullptr);
        { DrawObserverGuard guard; ++nativePlayerReplayDepth; draw(); --nativePlayerReplayDepth; }
        // No VS/PS/material/depth/blend/viewport bindings were modified.
        // Rebinding main DSV re-enters OC's eye clipping with original game RS.
        ctx->OMSetRenderTargets(8, raw, savedDepth.Get());
        ++draws; if (utility) ++utilityDraws;
        if (sameStageDraw) sameStageFailure="accepted_draw_after_snapshot";
        // State was restored before any snapshot allocation can fail/throw.
        // A later accepted Utility draw invalidates readiness through the draw
        // ordinal until another matching Lighting snapshot is obtained.
        if (!utility && referenceEye < 2)
            SnapshotSameStage(ctx,device.Get(),originalDepth.Get(),referenceEye,indices[0],indices[1]);
        return true;
    }
};

// One bundle in flight. Three isolated frames, at least five seconds apart.
// Readbacks never wait or flush; bytes are written on a background worker.
class NativePlayerProbe {
    friend struct NativePlayerProbeTestAccess;
    using Texture = NativePlayerReplay::Texture;
    template<class T> using Ptr = NativePlayerReplay::Ptr<T>;
    struct Plane { Texture staging; D3D11_TEXTURE2D_DESC desc{}; std::vector<uint8_t> bytes; std::string name; };
    bool checked_{}, armed_{}, selected_{}, pending_{};
    uint32_t sequence_{}, eye_{}, samples_{}, completed_{}, lastEye_ = 2;
    ULONGLONG started_{};
    ID3D11DeviceContext* context_{};
    uintptr_t identity_{};
    std::filesystem::path directory_;
    std::unique_ptr<NativePlayerReplay> replay_;
    Ptr<ID3D11Query> ready_;
    std::vector<Plane> planes_;
    std::string metadata_;
    std::future<bool> writer_;
    afw_native_probe::QueryRasterV1 query_{};
    NativeUtilityScope utility_;
    uint32_t lightingTechnique_{}, lightingFlags_{};
    bool utilityHooksInstalled_{};
    void Fail(const char* reason) {
        selected_ = armed_ = false;
        SKSE::log::warn("AFW NativePlayerProbe: disabled: {}", reason);
    }
    void Poll(ID3D11DeviceContext* ctx) {
        if (writer_.valid()) {
            if (writer_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            if (writer_.get()) { ++completed_; SKSE::log::info("AFW NativePlayerProbe: saved bundle {}/3", completed_); }
            else Fail("write failure");
        }
        if (!pending_) return;
        auto hr = ctx->GetData(ready_.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr == S_FALSE) return;
        if (FAILED(hr)) { pending_ = false; planes_.clear(); Fail("GPU query failure"); return; }
        // At most one plane copied to RAM per rendered frame, avoiding a large
        // all-planes memcpy pause. Storage allocation precedes Map.
        for (auto& p : planes_) if (p.staging) {
            p.bytes.resize(size_t(p.desc.Width)*p.desc.Height*NativePlayerReplay::Bytes(p.desc.Format));
            D3D11_MAPPED_SUBRESOURCE m{};
            hr = ctx->Map(p.staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
            if (FAILED(hr)) { pending_ = false; planes_.clear(); Fail("map failure"); return; }
            const size_t row = size_t(p.desc.Width)*NativePlayerReplay::Bytes(p.desc.Format);
            for (UINT y=0; y<p.desc.Height; ++y) memcpy(p.bytes.data()+y*row, static_cast<char*>(m.pData)+y*m.RowPitch, row);
            ctx->Unmap(p.staging.Get(), 0); p.staging.Reset(); return;
        }
        pending_ = false; ready_.Reset();
        const auto path = directory_ / ("sample-" + std::to_string(samples_-1));
        writer_ = std::async(std::launch::async, [planes=std::move(planes_), info=std::move(metadata_), path]() {
            for (const auto& p : planes) {
                std::ofstream f(path.string()+"-"+p.name+".bin", std::ios::binary);
                f.write(reinterpret_cast<const char*>(p.bytes.data()), p.bytes.size()); f.close(); if (!f) return false;
            }
            std::ofstream f(path.string()+"-complete.txt"); f << info << "bundle_complete=1\n";
            f.close(); return bool(f);
        });
    }
    void BeginImpl(ID3D11DeviceContext* ctx, uint32_t seq, bool gameplay, uint32_t eye) {
        if (!checked_) {
            checked_ = true; std::error_code ec;
            auto req = std::filesystem::current_path(ec) / "AFWNativePlayerProbe.request";
            if (ec || !std::filesystem::exists(req, ec)) return;
            SYSTEMTIME t{}; GetLocalTime(&t); char name[96];
            snprintf(name, sizeof(name), "NativePlayer-%04u%02u%02u-%02u%02u%02u-%lu",
                t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,GetCurrentProcessId());
            directory_ = req.parent_path()/"AFWCaptures"/name;
            std::filesystem::create_directories(directory_,ec); if (ec) return;
            std::filesystem::rename(req,directory_/"request-consumed.txt",ec); if (ec) return;
            if (!utilityHooksInstalled_) { Fail("required Utility observer hooks missing"); return; }
            auto module = GetModuleHandleW(L"openvr_api.dll");
            query_ = module ? reinterpret_cast<afw_native_probe::QueryRasterV1>(GetProcAddress(module, afw_native_probe::RasterExport)) : nullptr;
            if (!query_) { Fail("matching OC raster query export missing"); return; }
            armed_ = true; SKSE::log::info("AFW NativePlayerProbe: armed isolated original-shader capture: {}", directory_.string());
        }
        if (!ctx || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE || (context_ && context_ != ctx)) return;
        if (seq == sequence_ && context_) return;
        Poll(ctx);
        if (selected_) Fail("selected frame never reached native submit");
        sequence_=seq; context_=ctx; eye_=eye; identity_=0; replay_.reset(); selected_=false; utility_={};
        if (!armed_ || samples_ == 3) return;
        if (!gameplay) { started_=0; return; }
        const auto now=GetTickCount64(); if (!started_) started_=now;
        if (now-started_>45000) { Fail("capture deadline"); return; }
        if (!pending_ && !writer_.valid() && eye<2 && eye!=lastEye_ && now-started_>=10000+5000*samples_) {
            selected_=true; replay_=std::make_unique<NativePlayerReplay>();
            SKSE::log::info("AFW NativePlayerProbe: selected seq={} realEye={} (display unchanged)",seq,eye);
        }
    }
public:
    bool WantsGeometry() const { return selected_; }
    bool UtilityPlayerScope() const { return selected_ && utility_.active && utility_.player; }
    void UtilityHooksInstalled() { utilityHooksInstalled_ = true; }
    template<class Node> void BeginUtility(Node* node, Node* first, Node* third, uint32_t pass, uint32_t flags) {
        if (!selected_) return;
        if (utility_.active) { Fail("nested utility geometry scope"); utility_={}; return; }
        utility_.Enter(node,first,third,pass,flags);
    }
    void EndUtility() { utility_={}; }
    void LightingPass(uint32_t technique, uint32_t flags) {
        if (selected_ && utility_.active) { Fail("nested utility/lighting scope"); utility_={}; }
        lightingTechnique_=technique; lightingFlags_=flags;
    }
    void ObserverFailure() { if (selected_) Fail("utility draw observer unavailable"); }
    void Begin(ID3D11DeviceContext* ctx, uint32_t seq, bool gameplay, uint32_t eye) noexcept {
        try { BeginImpl(ctx,seq,gameplay,eye); }
        catch (...) { Fail("capture setup/readback exception"); }
    }
    template<class Draw> void AfterDraw(ID3D11DeviceContext* ctx, uintptr_t identity, bool player, Draw draw,
        const ObservedDraw& args, uintptr_t geometry) noexcept {
        if (!selected_ || ctx!=context_ || drawObserverDepth || nativePlayerReplayDepth) return;
        if (utility_.active) { player=utility_.player; geometry=utility_.geometry; }
        if (!player) return;
        try {
        replay_->trace << "geometry="<<geometry<<" family="<<(utility_.active ? "utility" : "lighting")
            <<" technique="<<(utility_.active ? utility_.technique : lightingTechnique_)
            <<" render_flags="<<(utility_.active ? utility_.flags : lightingFlags_)
            <<" kind="<<static_cast<unsigned>(args.kind)
            <<" count="<<args.count<<" instances="<<args.instances<<" start="<<args.start
            <<" base="<<args.base<<" first_instance="<<args.firstInstance
            <<" argument_buffer="<<args.arguments<<" argument_offset="<<args.offset<<'\n';
        afw_native_probe::RasterV1 game; game.sequence=sequence_; game.mainDepthIdentity=identity;
        const auto hr=query_(ctx,&game);
        Ptr<ID3D11RasterizerState> state; state.Attach(game.rasterizer);
        if (hr!=S_OK || game.worldEye!=eye_ || (identity_ && identity_!=identity)) {
            Ptr<ID3D11DepthStencilView> dsv; Ptr<ID3D11Resource> bound;
            ctx->OMGetRenderTargets(0,nullptr,&dsv); if (dsv) dsv->GetResource(&bound);
            replay_->trace << " query_hr=" << uint32_t(hr) << " requested_depth=" << identity
                           << " bound_depth=" << reinterpret_cast<uintptr_t>(bound.Get());
            Texture texture;
            if (bound && SUCCEEDED(bound.As(&texture))) {
                D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc);
                replay_->trace << " bound_layout=" << desc.Width << ',' << desc.Height << ',' << desc.Format;
            }
            replay_->Reject("raster_scope_or_sequence"); return;
        }
        identity_=identity;
        replay_->DrawPlayer(ctx,identity,game,draw,utility_.active,eye_);
        } catch (...) { Fail("capture draw setup exception"); }
    }
    void Submit(ID3D11DeviceContext* ctx, const afw_capture::NativeFrameV1& frame) {
        if (!selected_ || ctx!=context_ || frame.sequence!=sequence_ || frame.eye!=eye_) return;
        selected_=false;
        if (!replay_ || !frame.mainDepthIdentity || (identity_ && frame.mainDepthIdentity!=identity_)) {
            Fail("native submit identity mismatch"); return;
        }
        std::ostringstream info;
        info << "revision=3\nsequence="<<sequence_<<"\nreal_eye="<<eye_<<"\nworld_skip_active=1\n"
             << "mode=isolated_original_player_utility_and_lighting_shaders\nproduction_layer_ready=0\n"
             << "utility_hooks_installed="<<utilityHooksInstalled_<<"\n"
             << "accepted_utility_depth_draws="<<replay_->utilityDraws<<"\n"
             << "accepted_lighting_draws="<<(replay_->draws-replay_->utilityDraws)<<"\n"
             << "matched_main_scope="<<(identity_!=0)<<"\n"
             << "submit_main_depth_identity="<<frame.mainDepthIdentity<<"\n"
             << "private_depth_clear=1\nworld_occlusion=absent\nhud=excluded\n"
             << "color_stage=raw_original_MRT_not_final_lit_color\nmotion_semantics=unverified_MRT\n"
             << "same_stage_ready="<<replay_->SameStageReady()<<"\n"
             << "same_stage_role=after_last_accepted_player_lighting_draw_not_final_shading\n"
             << "same_stage_draw="<<replay_->sameStageDraw<<"\nsame_stage_eye="<<replay_->sameStageEye<<"\n"
             << "same_stage_color_index="<<replay_->sameStageColorIndex<<"\n"
             << "same_stage_motion_index="<<replay_->sameStageMotionIndex<<"\n"
             << "same_stage_failure="<<replay_->sameStageFailure<<"\n"
             << "readback_mrts=slot0_color_and_slot1_raw_channels_only\n"
             << "main_depth_identity="<<identity_<<"\naccepted="<<replay_->draws<<"\nrejected="<<replay_->rejected
             <<"\ncolor_space="<<frame.colorSpace<<"\nflags="<<frame.flags<<"\njitter="<<frame.jitterX<<','<<frame.jitterY<<'\n';
        Ptr<ID3D11Device> device; ctx->GetDevice(&device); uint64_t total=0;
        const auto describe = [&](const Plane& p) {
            info << p.name<<"="<<p.desc.Width<<','<<p.desc.Height<<','<<p.desc.Format<<','<<NativePlayerReplay::Bytes(p.desc.Format)<<'\n';
        };
        // Reuse the already-cropped same-stage staging snapshots. Never refresh
        // them from original resources at Submit: deferred/post passes changed them.
        if (replay_->SameStageReady()) {
            const std::string names[]{"same-stage-main-depth",
                "same-stage-real-eye-mrt"+std::to_string(replay_->sameStageColorIndex),
                "same-stage-real-eye-mrt"+std::to_string(replay_->sameStageMotionIndex)};
            for (size_t i=0;i<3;++i) {
                Plane p; p.staging=std::move(replay_->sameStage[i]); p.staging->GetDesc(&p.desc); p.name=names[i];
                total+=uint64_t(p.desc.Width)*p.desc.Height*NativePlayerReplay::Bytes(p.desc.Format);
                describe(p); planes_.push_back(std::move(p));
            }
        }
        const auto queue = [&](ID3D11Texture2D* texture, const std::string& name, const D3D11_BOX* box=nullptr) {
            if (!texture) return false;
            Plane p; texture->GetDesc(&p.desc);
            if (!NativePlayerReplay::Single(p.desc)) return false;
            if (box) {
                if (box->front || box->back!=1 || box->left>=box->right || box->top>=box->bottom ||
                    box->right>p.desc.Width || box->bottom>p.desc.Height) return false;
                p.desc.Width=box->right-box->left; p.desc.Height=box->bottom-box->top;
            }
            auto n=uint64_t(p.desc.Width)*p.desc.Height*NativePlayerReplay::Bytes(p.desc.Format);
            if (!n || n>NativePlayerReplay::Budget-total) return false;
            total+=n; p.name=name; p.desc.BindFlags=p.desc.MiscFlags=0;
            p.desc.Usage=D3D11_USAGE_STAGING; p.desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&p.desc,nullptr,&p.staging))) return false;
            ctx->CopySubresourceRegion(p.staging.Get(),0,0,0,0,texture,0,box);
            describe(p);
            planes_.push_back(std::move(p)); return true;
        };
        // Preserve rejected-pass evidence and the real-eye context even when
        // nothing was drawable. Completion means saved, NEVER ready geometry.
        bool ok=!replay_->depth || queue(replay_->depth.Get(),"player-depth");
        // Still execute the original full MRT layout, but don't read back six
        // additional material planes for this targeted stage-fidelity question.
        for (size_t i=0; ok && i<replay_->targets.size(); ++i)
            if (i==replay_->sameStageColorIndex || i==replay_->sameStageMotionIndex ||
                (replay_->sameStageColorIndex==SIZE_MAX && i<2))
                ok=queue(replay_->targets[i].texture.Get(),"player-mrt"+std::to_string(i));
        ok=ok && queue(frame.color,"reference-real-eye-color",&frame.colorRect) && queue(frame.depth,"reference-real-eye-depth",&frame.depthRect);
        if (!ok) { planes_.clear(); Fail("readback allocation/layout/budget"); return; }
        info << "reference_role=real_eye_only_not_missing_eye_oracle\nreference_view_projection=";
        for (unsigned i=0;i<16;++i) info << (i?",":"") << std::setprecision(9) << frame.viewProjection[i];
        info << '\n' << replay_->trace.str();
        metadata_=info.str(); D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
        if (FAILED(device->CreateQuery(&q,&ready_))) { planes_.clear(); Fail("query allocation"); return; }
        ctx->End(ready_.Get()); pending_=true; ++samples_; lastEye_=eye_; replay_.reset();
        SKSE::log::info("AFW NativePlayerProbe: queued bundle {}/3; asynchronous bytes={}",samples_,total);
    }
};
inline NativePlayerProbe nativePlayerProbe;
}
