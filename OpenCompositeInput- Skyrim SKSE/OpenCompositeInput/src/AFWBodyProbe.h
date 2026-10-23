#pragma once

// Local-player lighting ownership collector, with independent opt-in capture.
// Runtime export resolves the validated pass union against final main depth.
// No render-target-size or index-buffer-size heuristic identifies an object.
#include <filesystem>
#include <fstream>
#include <array>
#include <atomic>
#include <wrl/client.h>
#include "AFWDrawObserver.h"
#include "AFWBodyPairCapture.h"
#include "AFWPlayerMaskResolve.h"

namespace afw_probe {
using Microsoft::WRL::ComPtr;

class BodyProbe {
    friend struct BodyProbeTestAccess;
public:
    HRESULT MaskPolicy(const afw_player::MaskPolicyV1& policy) {
        if (!afw_player::Valid(policy)) return E_INVALIDARG;
        maskPolicy_.store((uint64_t(policy.sequence) << 32) | 2u | policy.scopeOnly,
            std::memory_order_release);
        return S_OK;
    }
    bool ScopeOnlyFor(uint32_t sequence) const {
        const auto policy = maskPolicy_.load(std::memory_order_acquire);
        return (policy & 2u) && uint32_t(policy >> 32) == sequence && (policy & 1u);
    }
    HRESULT FrameControl(const afw_player::FrameControlV1& control) {
        if (!afw_player::Valid(control)) return E_INVALIDARG;
        frameControl_.store((uint64_t(control.sequence) << 32) | 4u | control.nativeEyeBits,
            std::memory_order_release);
        return S_OK;
    }
    uint32_t RuntimeEyesFor(uint32_t sequence, uint32_t legacyEyes) const {
        const auto control = frameControl_.load(std::memory_order_acquire);
        return (control & 4u) && uint32_t(control >> 32) == sequence ?
            uint32_t(control & 3u) : legacyEyes;
    }
    void SetRuntimeEnabled(bool enabled) {
        if (enabled != runtimeEnabled_) {
            runtimeEnabled_ = enabled; hasFrame_ = false; scopedPlayer_ = false;
        }
    }
    bool NeedsFrame(uint32_t sequence) const {
        return !checked_ || (Active() && (!hasFrame_ || sequence != sequence_));
    }
    bool WantsGeometry() const { return Active() && hasFrame_ && gameplay_ && !sealed_; }
    bool Active() const { return active_ || runtimeEnabled_; }
    bool PlayerScope() const { return WantsGeometry() && scopedPlayer_; }
    uintptr_t GeometryIdentity() const { return geometry_; }
    void ObserverAttached(bool success) { if (!success) ++observerFailures_; }
    void Begin(ID3D11DeviceContext* ctx, uint32_t sequence, bool gameplay,
        uint32_t renderEye, RE::NiAVObject* firstPerson, RE::NiAVObject* thirdPerson)
    {
        scopedPlayer_ = false;
        if (!checked_) {
            checked_ = true;
            // Failure/absence of a capture request never disables runtime use.
            const auto armCapture = [&] {
            std::error_code ec;
            auto request = std::filesystem::current_path(ec) / "AFWBodyPair.request";
            if (ec) return;
            pairMode_ = std::filesystem::exists(request, ec);
            if (!pairMode_) request = request.parent_path() / "AFWBodyProbe.request";
            if (!std::filesystem::exists(request, ec)) return;
            SYSTEMTIME now{};
            GetLocalTime(&now);
            char name[96];
            snprintf(name, sizeof(name), "%s-%04u%02u%02u-%02u%02u%02u-%lu",
                pairMode_ ? "BodyPair" : "BodyIdentity", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
                GetCurrentProcessId());
            directory_ = request.parent_path() / "AFWCaptures" / name;
            std::filesystem::create_directories(directory_, ec);
            if (ec) return;
            std::filesystem::rename(request, directory_ / "request-consumed.txt", ec);
            if (ec) return;
            active_ = true;
            SKSE::log::info("AFW BodyProbe: armed capture-only ownership check: {}", directory_.string());
            };
            armCapture();
        }
        if (!Active() || !ctx || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
        if (hasFrame_ && sequence == sequence_) return;

        // This is before the first lighting draw of the next frame. Readback is
        // polled without flushing/waiting; the previous complete mask is intact.
        if (active_) {
        Poll(ctx);
        const auto pairedResult = pairs_.Poll(ctx);
        if (pairedResult == S_OK) {
            ++pairsCompleted_;
            SKSE::log::info("AFW BodyPair: completed bundle {}/3", pairsCompleted_);
        } else if (FAILED(pairedResult)) {
            active_ = false;
            SKSE::log::warn("AFW BodyPair: readback/write failed hr={:08X}; disabling capture", uint32_t(pairedResult));
        }
        const auto now = GetTickCount64();
        if (started_ && now - started_ > 35000) {
            active_ = false;
            SKSE::log::warn("AFW BodyProbe: capture deadline reached; disabling probe (saved/queued={})", sample_);
        }
        if (active_ && !pairMode_ && hasFrame_ && gameplay_ && gameplay && started_ &&
            sample_ < 3 && now - started_ >= 10000 + sample_ * 5000 && !pending_) {
            Queue(ctx);
        }
        if (!gameplay) started_ = 0;
        else if (!started_) started_ = now;
        if (sample_ == 3 && !pending_ && !pairs_.Busy()) {
            active_ = false;
            staging_.Reset();
            SKSE::log::info("AFW BodyProbe: capture finished; runtime collector enabled={}", runtimeEnabled_);
        }
        }
        if (!Active()) return;
        sequence_ = sequence; eye_ = renderEye; gameplay_ = gameplay; hasFrame_ = true;
        nativeEyeBits_ = RuntimeEyesFor(sequence, renderEye < 2 ? (1u << renderEye) : 0u);
        // Snapshot once; a missing/stale grant or an explicit capture retains
        // full collection. Never disable Geometry()/PlayerScope(): original
        // native material routing uses their live ancestry, not these planes.
        collectCoverage_ = active_ || !ScopeOnlyFor(sequence);
        if (ScopeOnlyFor(sequence) && (++policyFrames_ <= 4 || policyFrames_ % 600 == 0))
            SKSE::log::info("AFW PlayerMask V72 seq={} scopeOnly=1 capture={} legacyPlanes={}",
                sequence,active_?1:0,collectCoverage_?1:0);
        sealed_ = false;
        frameContext_ = ctx; frameMainDepth_ = 0;
        sawMainSetup_ = false;
        mainWidth_ = mainHeight_ = 0;
        roots_[0] = firstPerson; roots_[1] = thirdPerson;
        draws_ = readOnlyDraws_ = rejected_ = firstSetups_ = thirdSetups_ = 0;
        observedDraws_ = playerDraws_ = noMainIdentity_ = deferredDraws_ = nonMainDepth_ = 0;
        targetCount_ = 0;
        observerFailures_ = 0;
        if (!collectCoverage_) return;
        if (rtv_) { const float zero[4]{}; ctx->ClearRenderTargetView(rtv_.Get(), zero); }
        if (playerDepthRTV_) { const float farDepth[4]{1,1,1,1}; ctx->ClearRenderTargetView(playerDepthRTV_.Get(), farDepth); }
        if (readOnlyRTV_) { const float zero[4]{}; ctx->ClearRenderTargetView(readOnlyRTV_.Get(), zero); }
        if (readOnlyDepthRTV_) { const float farDepth[4]{1,1,1,1}; ctx->ClearRenderTargetView(readOnlyDepthRTV_.Get(), farDepth); }
    }

    HRESULT Resolve(ID3D11DeviceContext* ctx, const afw_player::RequestV1& req,
        afw_player::ResultV1& result) {
        result = {};
        result.sequence = sequence_; result.eye = req.eye; result.mainDepthIdentity = frameMainDepth_;
        result.strictDraws = draws_; result.prepassedDraws = readOnlyDraws_; result.unsupportedDraws = rejected_;
        if (req.byteSize != sizeof(req) || req.version != 1 || !ctx || !req.finalDepth) return E_INVALIDARG;
        if (!collectCoverage_ || !runtimeEnabled_ || !hasFrame_ || !gameplay_ || ctx != frameContext_ ||
            ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE || req.sequence != sequence_ ||
            req.eye > 1 || !(nativeEyeBits_ & (1u << req.eye)) || !req.mainDepthIdentity ||
            req.mainDepthIdentity != frameMainDepth_) return S_FALSE;
        D3D11_TEXTURE2D_DESC desc{}; req.finalDepth->GetDesc(&desc);
        if (desc.Format != DXGI_FORMAT_R32_FLOAT || desc.ArraySize != 1 || desc.MipLevels != 1 ||
            desc.SampleDesc.Count != 1 || !(desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) ||
            !desc.Width || desc.Width % 2 || !desc.Height ||
            req.rect.left != req.eye*(desc.Width/2) || req.rect.right != (req.eye+1)*(desc.Width/2) ||
            req.rect.top != 0 || req.rect.bottom != desc.Height || req.rect.front != 0 || req.rect.back != 1)
            return E_INVALIDARG;
        ComPtr<ID3D11Device> device, inputDevice; ctx->GetDevice(&device); req.finalDepth->GetDevice(&inputDevice);
        if (device.Get() != inputDevice.Get()) return E_INVALIDARG;
        // Do not label missing observations as an empty player. ReadyEmpty is
        // restricted to a healthy main lighting frame with known live roots.
        result.failureFlags = ((!roots_[0] && !roots_[1]) ? 1u : 0u) | (!sawMainSetup_ ? 2u : 0u) |
            (rejected_ ? 4u : 0u) | (observerFailures_ ? 8u : 0u) | (noMainIdentity_ ? 16u : 0u) |
            (deferredDraws_ ? 32u : 0u) | (((firstSetups_ || thirdSetups_) && !draws_ && !readOnlyDraws_) ? 64u : 0u);
        if (result.failureFlags) {
            result.status = afw_player::Status::Partial; return S_FALSE;
        }
        if (desc.Width != mainWidth_ || desc.Height != mainHeight_) return E_INVALIDARG;
        if ((draws_ || readOnlyDraws_) && (desc.Width != width_ || desc.Height != height_)) return E_INVALIDARG;
        if (!Ensure(ctx, desc)) return E_FAIL;
        // Seal at native submission: late setup/draw callbacks cannot modify
        // this frame's coverage after it has been associated with native color.
        sealed_ = true; scopedPlayer_ = false;
        const HRESULT hr = resolver_.Run(ctx, req,
            {mask_.Get(), playerDepth_.Get(), readOnlyMask_.Get(), readOnlyDepth_.Get()}, &result.mask);
        if (hr == S_OK) result.status = (draws_ || readOnlyDraws_) ?
            afw_player::Status::Ready : afw_player::Status::ReadyEmpty;
        return hr;
    }

    HRESULT CaptureNative(ID3D11DeviceContext* ctx, const afw_capture::NativeFrameV1& frame) {
        if (!active_ || !pairMode_ || !gameplay_ || !started_ || sample_ >= 3 || pairs_.Busy() ||
            GetTickCount64() - started_ < 10000 + sample_ * 5000) return S_FALSE;
        // A skipped eye and a stale mask must never become a supposedly native pair.
        if (frame.eye != eye_) return S_FALSE;
        HRESULT hr = E_INVALIDARG;
        if (frame.sequence == sequence_ && ctx == frameContext_ &&
            frame.mainDepthIdentity && frame.mainDepthIdentity == frameMainDepth_ &&
            mask_ && playerDepth_ && readOnlyMask_ && readOnlyDepth_ && (draws_ || readOnlyDraws_) && width_ % 2 == 0 &&
            frame.depthRect.left == eye_ * (width_ / 2) && frame.depthRect.top == 0 &&
            frame.depthRect.right == (eye_ + 1) * (width_ / 2) && frame.depthRect.bottom == height_) {
            const auto stem = directory_ / ("sample-" + std::to_string(sample_));
            hr = pairs_.Queue(ctx, mask_.Get(), playerDepth_.Get(), readOnlyMask_.Get(), readOnlyDepth_.Get(),
                frame, stem, Describe());
            if (hr == S_OK) {
                WriteDiagnostics(stem);
                ++sample_;
                SKSE::log::info("AFW BodyPair: queued sample={} seq={} eye={} draws={} readonlyCandidate={} rejectedFrames={}",
                    sample_ - 1, sequence_, eye_, draws_, readOnlyDraws_, pairRejectedFrames_);
            }
        }
        if (FAILED(hr) && pairRejectedFrames_++ < 6)
            SKSE::log::warn("AFW BodyPair: rejected native pair hr={:08X} maskSeq={} submitSeq={} eye={} maskDepth={} submitDepth={}",
                uint32_t(hr), sequence_, frame.sequence, frame.eye, frameMainDepth_, frame.mainDepthIdentity);
        return hr;
    }

    void Geometry(RE::NiAVObject* geometry)
    {
        scopedPlayer_ = false;
        geometry_ = reinterpret_cast<uintptr_t>(geometry);
        if (!WantsGeometry()) return;
        // Re-walk the LIVE ancestry; cached addresses may be recycled and VRIK
        // can use the third-person player tree. NPCs never match either root.
        for (unsigned depth = 0; geometry && depth != 64; ++depth, geometry = geometry->parent) {
            if (geometry == roots_[0] || geometry == roots_[1]) {
                scopedPlayer_ = true;
                if (geometry == roots_[0]) ++firstSetups_; else ++thirdSetups_;
                return;
            }
        }
    }

    void EndScope() { scopedPlayer_ = false; }

    void AfterSetup(ID3D11DeviceContext* ctx, uintptr_t mainDepthIdentity) {
        if (runtimeEnabled_ && WantsGeometry() && ctx == frameContext_ && mainDepthIdentity && !sawMainSetup_) {
            ComPtr<ID3D11DepthStencilView> dsv; ctx->OMGetRenderTargets(0, nullptr, &dsv);
            if (dsv) {
                ComPtr<ID3D11Resource> resource; dsv->GetResource(&resource);
                if (reinterpret_cast<uintptr_t>(resource.Get()) == mainDepthIdentity) {
                    ComPtr<ID3D11Texture2D> texture;
                    if (SUCCEEDED(resource.As(&texture))) {
                        D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc);
                        D3D11_DEPTH_STENCIL_VIEW_DESC view{}; dsv->GetDesc(&view);
                        if (desc.SampleDesc.Count == 1 && desc.ArraySize == 1 &&
                            view.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2D && view.Texture2D.MipSlice == 0) {
                            sawMainSetup_ = true; frameMainDepth_ = mainDepthIdentity;
                            mainWidth_ = desc.Width; mainHeight_ = desc.Height;
                        }
                    }
                }
            }
        }
        if (active_ && gameplay_ && scopedPlayer_ && ctx)
            ObserveTarget(ctx, mainDepthIdentity, false);
    }

    template<class Draw>
    void AfterDraw(ID3D11DeviceContext* ctx, uintptr_t mainDepthIdentity, Draw draw)
    {
        if (!collectCoverage_ || !WantsGeometry() || drawObserverDepth != 0) return;
        ++observedDraws_;
        if (!scopedPlayer_) return;
        ++playerDraws_;
        if (active_) ObserveTarget(ctx, mainDepthIdentity, true);
        if (!mainDepthIdentity) { ++noMainIdentity_; return; }
        if (ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) { ++deferredDraws_; return; }

        ComPtr<ID3D11DepthStencilView> dsv;
        ctx->OMGetRenderTargets(0, nullptr, &dsv);
        if (!dsv) { ++rejected_; return; }
        ComPtr<ID3D11Resource> resource;
        dsv->GetResource(&resource);
        if (reinterpret_cast<uintptr_t>(resource.Get()) != mainDepthIdentity) { ++nonMainDepth_; return; }
        if (runtimeEnabled_ && frameMainDepth_ && frameMainDepth_ != mainDepthIdentity) { ++rejected_; return; }
        ComPtr<ID3D11Texture2D> depth;
        if (FAILED(resource.As(&depth))) { ++rejected_; return; }
        D3D11_TEXTURE2D_DESC desc{}; depth->GetDesc(&desc);
        D3D11_DEPTH_STENCIL_VIEW_DESC view{}; dsv->GetDesc(&view);
        if (desc.SampleDesc.Count != 1 || desc.ArraySize != 1 ||
            view.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2D || view.Texture2D.MipSlice != 0) {
            ++rejected_; return;
        }
        ComPtr<ID3D11DepthStencilState> savedDSS;
        UINT stencilRef{};
        ctx->OMGetDepthStencilState(&savedDSS, &stencilRef);
        bool readOnlyCandidate = false;
        if (savedDSS) {
            D3D11_DEPTH_STENCIL_DESC ds{}; savedDSS->GetDesc(&ds);
            // A depth-prepassed opaque surface can shade with EQUAL + no write.
            // Keep it as a separate plane until final-depth visibility resolve:
            // the replacement PS does not reproduce original discard/alpha.
            readOnlyCandidate = (pairMode_ || runtimeEnabled_) && ds.DepthEnable &&
                ds.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ZERO && ds.DepthFunc == D3D11_COMPARISON_EQUAL;
            if (!ds.DepthEnable || (ds.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ALL && !readOnlyCandidate)) {
                ++rejected_; return;
            }
        }
        // Replaying a shader must not modify stream-output buffers or discard
        // pixel-UAV bindings. Unsupported draws are explicitly counted instead.
        ID3D11Buffer* so[4]{}; ctx->SOGetTargets(4, so);
        ID3D11UnorderedAccessView* uavs[8]{};
        ctx->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 8, uavs);
        bool unsupported = false;
        for (auto* item : so) if (item) { unsupported = true; item->Release(); }
        for (auto* item : uavs) if (item) { unsupported = true; item->Release(); }
        if (unsupported || !Ensure(ctx, desc)) { ++rejected_; return; }

        ID3D11RenderTargetView* targets[8]{};
        ctx->OMGetRenderTargets(8, targets, nullptr);
        ComPtr<ID3D11PixelShader> savedPS;
        ID3D11ClassInstance* classes[256]{}; UINT classCount = 256;
        ctx->PSGetShader(&savedPS, classes, &classCount);
        ComPtr<ID3D11BlendState> blend;
        FLOAT factors[4]; UINT sampleMask;
        ctx->OMGetBlendState(&blend, factors, &sampleMask);

        ID3D11RenderTargetView* maskTargets[]{readOnlyCandidate ? readOnlyRTV_.Get() : rtv_.Get(),
            readOnlyCandidate ? readOnlyDepthRTV_.Get() : playerDepthRTV_.Get()};
        ctx->OMSetRenderTargets(2, maskTargets, dsv.Get());
        ctx->OMSetDepthStencilState(equalDepth_.Get(), 0);
        ctx->OMSetBlendState(nullptr, nullptr, sampleMask);
        ctx->PSSetShader(pixel_.Get(), nullptr, 0);
        { DrawObserverGuard guard; draw(); } // Exact original arguments; no nested capture.
        ctx->OMSetRenderTargets(8, targets, dsv.Get());
        ctx->OMSetDepthStencilState(savedDSS.Get(), stencilRef);
        ctx->OMSetBlendState(blend.Get(), factors, sampleMask);
        ctx->PSSetShader(savedPS.Get(), classes, classCount);
        for (auto* item : targets) if (item) item->Release();
        for (UINT i = 0; i != classCount; ++i) if (classes[i]) classes[i]->Release();
        if (readOnlyCandidate) ++readOnlyDraws_; else ++draws_;
        frameMainDepth_ = mainDepthIdentity;
    }

private:
    struct TargetObservation {
        uintptr_t geometry{}, context{}, depth{}, mainDepth{};
        UINT width{}, height{}, format{}, samples{}, contextType{};
        UINT depthEnabled{}, depthWrite{}, depthFunction{}, dsvFlags{};
        bool draw{};
    };
    void ObserveTarget(ID3D11DeviceContext* ctx, uintptr_t mainDepthIdentity, bool draw)
    {
        // Bounded per-frame evidence distinguishes missing hook/scope coverage
        // from a correct player draw rejected for using a different depth target.
        if (!ctx || targetCount_ == targets_.size()) return;
        auto& item = targets_[targetCount_++]; item = {};
        item.geometry = geometry_; item.context = reinterpret_cast<uintptr_t>(ctx);
        item.mainDepth = mainDepthIdentity; item.draw = draw;
        item.contextType = ctx->GetType();
        ComPtr<ID3D11DepthStencilView> dsv; ctx->OMGetRenderTargets(0, nullptr, &dsv);
        if (!dsv) return;
        D3D11_DEPTH_STENCIL_VIEW_DESC view{}; dsv->GetDesc(&view); item.dsvFlags = view.Flags;
        ComPtr<ID3D11DepthStencilState> state; UINT ref{};
        ctx->OMGetDepthStencilState(&state, &ref);
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE; ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; ds.DepthFunc = D3D11_COMPARISON_LESS;
        if (state) state->GetDesc(&ds);
        item.depthEnabled = ds.DepthEnable; item.depthWrite = ds.DepthWriteMask; item.depthFunction = ds.DepthFunc;
        ComPtr<ID3D11Resource> resource; dsv->GetResource(&resource);
        item.depth = reinterpret_cast<uintptr_t>(resource.Get());
        ComPtr<ID3D11Texture2D> texture;
        if (SUCCEEDED(resource.As(&texture))) {
            D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc);
            item.width = desc.Width; item.height = desc.Height;
            item.format = desc.Format; item.samples = desc.SampleDesc.Count;
        }
    }
    bool Ensure(ID3D11DeviceContext* ctx, const D3D11_TEXTURE2D_DESC& depth)
    {
        ComPtr<ID3D11Device> device; ctx->GetDevice(&device);
        if (pixel_) {
            ComPtr<ID3D11Device> owner; pixel_->GetDevice(&owner);
            if (owner.Get() != device.Get()) return false; // never bind another device's cached resources
        }
        if (!pixel_) {
            const char code[] = "struct Out { uint mask:SV_Target0; float z:SV_Target1; };"
                "Out main(float4 p:SV_Position) { Out o; o.mask=255u; o.z=p.z; return o; }";
            ComPtr<ID3DBlob> bytes, error;
            if (FAILED(D3DCompile(code, sizeof(code)-1, "AFWBodyProbe", nullptr, nullptr,
                "main", "ps_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &bytes, &error)) ||
                FAILED(device->CreatePixelShader(bytes->GetBufferPointer(), bytes->GetBufferSize(), nullptr, &pixel_))) return false;
        }
        if (!equalDepth_) {
            D3D11_DEPTH_STENCIL_DESC ds{};
            ds.DepthEnable = TRUE; ds.DepthFunc = D3D11_COMPARISON_EQUAL;
            ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            if (FAILED(device->CreateDepthStencilState(&ds, &equalDepth_))) return false;
        }
        if (mask_ && rtv_ && playerDepth_ && playerDepthRTV_ &&
            (!(pairMode_ || runtimeEnabled_) || (readOnlyMask_ && readOnlyRTV_ && readOnlyDepth_ && readOnlyDepthRTV_)) &&
            width_ == depth.Width && height_ == depth.Height) return true;
        mask_.Reset(); rtv_.Reset(); playerDepth_.Reset(); playerDepthRTV_.Reset();
        readOnlyMask_.Reset(); readOnlyRTV_.Reset(); readOnlyDepth_.Reset(); readOnlyDepthRTV_.Reset();
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = depth.Width; desc.Height = depth.Height;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8_UINT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &mask_)) ||
            FAILED(device->CreateRenderTargetView(mask_.Get(), nullptr, &rtv_))) return false;
        desc.Format = DXGI_FORMAT_R32_FLOAT;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &playerDepth_)) ||
            FAILED(device->CreateRenderTargetView(playerDepth_.Get(), nullptr, &playerDepthRTV_))) return false;
        if (pairMode_ || runtimeEnabled_) {
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &readOnlyDepth_)) ||
                FAILED(device->CreateRenderTargetView(readOnlyDepth_.Get(), nullptr, &readOnlyDepthRTV_))) return false;
            desc.Format = DXGI_FORMAT_R8_UINT;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &readOnlyMask_)) ||
                FAILED(device->CreateRenderTargetView(readOnlyMask_.Get(), nullptr, &readOnlyRTV_))) return false;
        }
        width_ = desc.Width; height_ = desc.Height;
        const float zero[4]{}; ctx->ClearRenderTargetView(rtv_.Get(), zero);
        const float farDepth[4]{1,1,1,1}; ctx->ClearRenderTargetView(playerDepthRTV_.Get(), farDepth);
        if (readOnlyRTV_) ctx->ClearRenderTargetView(readOnlyRTV_.Get(), zero);
        if (readOnlyDepthRTV_) ctx->ClearRenderTargetView(readOnlyDepthRTV_.Get(), farDepth);
        return true;
    }

    std::string Describe() const
    {
        std::ostringstream info;
        info << "capture_only=1\nprobe_revision=5\npaired_capture=" << pairMode_
             << "\nsequence=" << sequence_ << "\nrender_eye=" << eye_
             << "\nfirst_person_setups=" << firstSetups_ << "\nthird_person_setups=" << thirdSetups_
             << "\naccepted_draws=" << draws_ << "\nunsupported_draws=" << rejected_
             << "\nreadonly_equal_candidate_draws=" << readOnlyDraws_
             << "\nobserved_draw_calls=" << observedDraws_ << "\nplayer_scoped_draw_calls=" << playerDraws_
             << "\nmissing_main_identity=" << noMainIdentity_ << "\ndeferred_context_draws=" << deferredDraws_
             << "\nnon_main_depth_draws=" << nonMainDepth_ << "\ntarget_observations=" << targetCount_
             << "\nobserved_vtables=" << DrawObserver::TableCount() << "\nobserver_attach_failures=" << observerFailures_
             << "\nobserver_total_failures=" << DrawObserver::FailureCount()
             << "\npair_rejected_frames=" << pairRejectedFrames_
             << "\ngameplay_elapsed_ms=" << (started_ ? GetTickCount64() - started_ : 0)
             << "\ncoverage_status=partial_player_lighting_geometry_separate_readonly_candidate"
             << "\nfirst_root=" << roots_[0] << "\nthird_root=" << roots_[1]
             << "\nwidth=" << width_ << "\nheight=" << height_
             << "\nNOTE=depth-equal local-player draw coverage, not a final visibility oracle\n";
        return info.str();
    }
    void WriteDiagnostics(const std::filesystem::path& stem) const
    {
        std::ofstream info(stem.string() + ".txt");
        info << Describe();
        std::ofstream targets(stem.string() + "-targets.csv");
        targets << "stage,geometry,context,context_type,depth,main_depth,width,height,format,samples,depth_enabled,depth_write,depth_function,dsv_flags\n";
        for (size_t i = 0; i < targetCount_; ++i) {
            const auto& item = targets_[i];
            targets << (item.draw ? "draw" : "setup") << ',' << item.geometry << ',' << item.context
                << ',' << item.contextType << ',' << item.depth << ',' << item.mainDepth
                << ',' << item.width << ',' << item.height << ',' << item.format << ',' << item.samples
                << ',' << item.depthEnabled << ',' << item.depthWrite << ',' << item.depthFunction << ',' << item.dsvFlags << '\n';
        }
        std::ofstream entries(stem.string() + "-draw-entries.csv");
        entries << "variant,draw_kind,address\n";
        for (size_t variant = 0; variant < DrawObserver::TableCount(); ++variant)
            for (size_t kind = 0; kind < DrawObserver::slots.size(); ++kind)
                entries << variant << ',' << kind << ',' << DrawObserver::Original(variant, kind) << '\n';
        SKSE::log::info("AFW BodyProbe v5: seq={} setups={}/{} observed={} playerScoped={} nonMain={} accepted={} readonlyCandidate={} unsupported={}",
            sequence_, firstSetups_, thirdSetups_, observedDraws_, playerDraws_, nonMainDepth_, draws_, readOnlyDraws_, rejected_);
    }
    void Queue(ID3D11DeviceContext* ctx)
    {
        // Legacy mask-only mode; paired mode queues at Submit, never on the next frame.
        const auto stem = directory_ / ("sample-" + std::to_string(sample_));
        WriteDiagnostics(stem);
        ++sample_;
        if (!mask_ || draws_ == 0) {
            SKSE::log::warn("AFW BodyProbe: no accepted mask draws; saved metadata only: {}", stem.string());
            return;
        }
        ComPtr<ID3D11Device> device; ctx->GetDevice(&device);
        D3D11_TEXTURE2D_DESC desc{}; mask_->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging_.Reset(); ready_.Reset();
        D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0};
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging_)) ||
            FAILED(device->CreateQuery(&query, &ready_))) return;
        ctx->CopyResource(staging_.Get(), mask_.Get()); ctx->End(ready_.Get());
        pendingPath_ = stem.string() + ".pgm";
        pendingWidth_ = width_; pendingHeight_ = height_; pending_ = true;
    }

    void Poll(ID3D11DeviceContext* ctx)
    {
        if (!pending_) return;
        const HRESULT result = ctx->GetData(ready_.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (result == S_FALSE) return;
        if (FAILED(result)) { pending_ = false; return; }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT mapResult = ctx->Map(staging_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (mapResult == DXGI_ERROR_WAS_STILL_DRAWING) return;
        pending_ = false;
        if (FAILED(mapResult)) return;
        std::ofstream image(pendingPath_, std::ios::binary);
        image << "P5\n" << pendingWidth_ << " " << pendingHeight_ << "\n255\n";
        uint64_t covered = 0;
        for (UINT y = 0; y < pendingHeight_; ++y) {
            const auto* row = static_cast<const unsigned char*>(mapped.pData) + y * mapped.RowPitch;
            image.write(reinterpret_cast<const char*>(row), pendingWidth_);
            for (UINT x = 0; x < pendingWidth_; ++x) covered += row[x] != 0;
        }
        ctx->Unmap(staging_.Get(), 0);
        image.close();
        if (image)
            SKSE::log::info("AFW BodyProbe: saved {} coverage={:.4f}%", pendingPath_,
                100.0 * covered / (double(pendingWidth_) * pendingHeight_));
        else
            SKSE::log::warn("AFW BodyProbe: failed writing {}", pendingPath_);
        staging_.Reset(); ready_.Reset();
    }

    bool checked_{}, active_{}, scopedPlayer_{}, gameplay_{}, hasFrame_{}, pending_{};
    std::atomic<uint64_t> frameControl_{0};
    std::atomic<uint64_t> maskPolicy_{0};
    bool collectCoverage_=true;
    uint64_t policyFrames_=0;
    uint32_t nativeEyeBits_{};
    bool runtimeEnabled_{}, sealed_{}, sawMainSetup_{};
    PlayerMaskResolve resolver_;
    uint32_t sequence_{}, eye_{}, sample_{}, draws_{}, rejected_{}, firstSetups_{}, thirdSetups_{};
    uint32_t readOnlyDraws_{};
    uint32_t observedDraws_{}, playerDraws_{}, noMainIdentity_{}, deferredDraws_{}, nonMainDepth_{};
    uint32_t observerFailures_{};
    bool pairMode_{};
    uint32_t pairsCompleted_{}, pairRejectedFrames_{};
    uintptr_t frameMainDepth_{};
    ID3D11DeviceContext* frameContext_{};
    BodyPairCapture pairs_;
    uintptr_t geometry_{};
    size_t targetCount_{};
    std::array<TargetObservation, 64> targets_{};
    UINT width_{}, height_{}, pendingWidth_{}, pendingHeight_{};
    UINT mainWidth_{}, mainHeight_{};
    ULONGLONG started_{};
    RE::NiAVObject* roots_[2]{};
    std::filesystem::path directory_;
    std::string pendingPath_;
    ComPtr<ID3D11Texture2D> mask_, staging_;
    ComPtr<ID3D11RenderTargetView> rtv_;
    ComPtr<ID3D11Texture2D> playerDepth_;
    ComPtr<ID3D11RenderTargetView> playerDepthRTV_;
    ComPtr<ID3D11Texture2D> readOnlyMask_, readOnlyDepth_;
    ComPtr<ID3D11RenderTargetView> readOnlyRTV_, readOnlyDepthRTV_;
    ComPtr<ID3D11PixelShader> pixel_;
    ComPtr<ID3D11DepthStencilState> equalDepth_;
    ComPtr<ID3D11Query> ready_;
};
inline BodyProbe body;
} // namespace afw_probe
