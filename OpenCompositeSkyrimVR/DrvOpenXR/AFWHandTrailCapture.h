#pragma once

// Diagnostic-only, cropped provenance capture. Never changes graphics state or
// asks the engine to render anything. Poll does not Flush, wait for the GPU, or
// perform disk I/O. Destruction may join the disk worker: destroy at shutdown,
// not while rendering. One staging/CPU bundle and one writer are mutually
// exclusive; normally at most 128 MiB payload / 256 MiB staging + CPU.
// NativeEdgeAudit.request opts into full-eye provenance, bounded to 512 MiB
// payload / 1 GiB staging + CPU. Four samples; no change to rendering policy.
// NativeParallaxAudit.request is a separate passive profile. Unlike the legacy
// NativeHandTrail diagnostic marker, it does not claim Input diagnostic policy:
// the caller must still supply its already-qualified native/history-first gate.
// Neither profile authorizes native rendering or changes the runtime lifetime.
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace afw_hand_trail {
using Microsoft::WRL::ComPtr;
// AFW*.request is reserved by Input for policy-owning legacy experiments.
// Keep this observer in the passive NativeParallaxAudit naming family.
inline constexpr char EdgeRequest[] = "NativeEdgeAudit.request";

struct TextureHeader {
    char magic[8] = {'A','F','W','T','E','X','1',0};
    uint32_t version = 1, headerBytes = 36;
    uint32_t width = 0, height = 0, format = 0, bytesPerPixel = 0, rowBytes = 0;
};
static_assert(sizeof(TextureHeader) == 36, "AFWTEX1 disk ABI");

class Capture {
public:
    using Clock = uint64_t (*)() noexcept;
    explicit Capture(Clock clock = nullptr) noexcept : clock_(clock ? clock : DefaultClock) {}
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;
    // std::future joins an outstanding disk write only here, at shutdown.
    ~Capture() = default;

    bool Begin(ID3D11DeviceContext* ctx, bool eligibleNative, unsigned eye,
        uint64_t generation, const std::filesystem::path& gameRoot,
        const std::string& metadata) noexcept
    {
        try {
            if (recording_) { Fail("Begin before End"); return false; }
            const uint64_t now = clock_();
            // The request is armed before launch. No recurring filesystem probe
            // in a normal gameplay session that has no capture marker.
            if (!attempted_) { attempted_ = true; Arm(gameRoot, now); }
            if (!armed_ || stopped_ || eye > 1) return false;
            if (!eligibleNative && !started_) {
                // The edge observer is reached only once temporal rendering is
                // running. Make a missing qualification durable instead of
                // leaving an armed directory with no explanation indefinitely.
                if(fullEye_ && now>=armedAt_ && now-armedAt_>=65000)
                    Stop("no qualified native-hands/history-first frame within diagnostic deadline");
                return false;
            }
            if (!started_) { started_ = true; epoch_ = now; }
            const uint64_t elapsed = now >= epoch_ ? now - epoch_ : 0;
            if (elapsed >= 65000) { stopped_ = true; deadlineReached_ = true; ReportSchedule(); return false; }
            if (!eligibleNative) return false;
            if (slot_ == DueMs.size() || pending_ || writer_.valid()) return false;
            if (elapsed < DueMs[slot_] || eye != (slot_ & 1u)) return false;
            // Do not burst several old deadlines after one delayed readback.
            // Each subsequent sample must be at least one second later.
            if (slot_ && now - lastSelected_ < 1000) return false;
            if (!SafeContext(ctx)) { Stop("unsupported context or active predication"); return false; }
            const char* profileMetadata = fullEye_ ?
                "capture_profile=passive_edges\npassive_persistent=1\nnot_native_world_goal=1\nrender_policy_changes=0\ncrop=full_eye\n" : passivePersistent_ ?
                "capture_profile=passive_parallax\npassive_persistent=1\nnot_native_world_goal=1\nrender_policy_changes=0\n" : "";
            if (metadata.size() > MetadataBudget - std::strlen(profileMetadata)) { Stop("frame metadata exceeds 64 KiB"); return false; }
            bundle_ = Bundle{};
            bundle_.index = slot_; bundle_.eye = eye;
            bundle_.generation = generation; bundle_.elapsedMs = elapsed;
            bundle_.metadata = profileMetadata + std::string(fullEye_ ? "" :
                "crop=unscaled_lower_center; outside_crop_unknown_do_not_score\n") + metadata;
            bundle_.payloadBytes = bundle_.metadata.size();
            bundle_.directory = root_ / (std::string("sample-") + std::to_string(slot_) + "-eye-" + std::to_string(eye));
            ctx->GetDevice(&device_);
            recording_ = true; lastSelected_ = now; ++slot_;
            return true;
        } catch (...) { Stop("exception starting diagnostic sample"); return false; }
    }

    void Texture(ID3D11DeviceContext* ctx, const char* name, ID3D11ShaderResourceView* view,
        const D3D11_BOX* region = nullptr) noexcept
    {
        if (!recording_ || !bundle_.error.empty()) return;
        try {
            if (!view) { Fail("null shader resource view"); return; }
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{}; view->GetDesc(&vd);
            if (vd.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || vd.Texture2D.MostDetailedMip != 0 ||
                (vd.Texture2D.MipLevels != 1 && vd.Texture2D.MipLevels != UINT(-1))) {
                Fail("unsupported SRV mip or array layout"); return;
            }
            ComPtr<ID3D11Resource> resource; view->GetResource(&resource);
            ComPtr<ID3D11Texture2D> texture;
            if (FAILED(resource.As(&texture))) { Fail("SRV is not a 2D texture"); return; }
            D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc);
            if (vd.Format != desc.Format) { Fail("typeless or reinterpreted SRV unsupported"); return; }
            Texture(ctx, name, texture.Get(), region);
        } catch (...) { Fail("exception queueing SRV"); }
    }

    void Texture(ID3D11DeviceContext* ctx, const char* name, ID3D11Texture2D* texture,
        const D3D11_BOX* region = nullptr) noexcept
    {
        if (!recording_ || !bundle_.error.empty()) return;
        try {
            if (!SafeContext(ctx) || !texture) { Fail("null texture, unsupported context, or predication"); return; }
            if (!ValidName(name) || HasName(name)) { Fail("invalid or duplicate plane name"); return; }
            if (bundle_.planes.size() >= PlaneLimit) { Fail("plane limit exceeded"); return; }
            ComPtr<ID3D11Device> owner, contextDevice;
            texture->GetDevice(&owner); ctx->GetDevice(&contextDevice);
            if (owner.Get() != device_.Get() || contextDevice.Get() != device_.Get()) {
                Fail("texture/context device mismatch"); return;
            }
            D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc);
            const uint32_t bpp = BytesPerPixel(desc.Format);
            if (!bpp || desc.MipLevels != 1 || desc.ArraySize != 1 || desc.SampleDesc.Count != 1 ||
                desc.SampleDesc.Quality != 0 || !desc.Width || !desc.Height) {
                Fail("unsupported texture format, mips, array, or MSAA"); return;
            }
            const D3D11_BOX r = region ? *region : D3D11_BOX{0,0,0,desc.Width,desc.Height,1};
            if (r.left >= r.right || r.top >= r.bottom || r.right > desc.Width || r.bottom > desc.Height ||
                r.front != 0 || r.back != 1) { Fail("invalid texture region"); return; }
            const uint32_t width=r.right-r.left, height=r.bottom-r.top;
            if (bundle_.fullWidth && (width != bundle_.fullWidth || height != bundle_.fullHeight)) {
                Fail("plane grid mismatch"); return;
            }
            bundle_.fullWidth = width; bundle_.fullHeight = height;
            Plane p; p.name = name;
            p.sourceWidth=desc.Width; p.sourceHeight=desc.Height; p.originX=r.left; p.originY=r.top;
            p.header.width = fullEye_ ? width : (std::min)(width, 1280u);
            p.header.height = fullEye_ ? height : (std::min)(height, 1280u);
            p.header.format = static_cast<uint32_t>(desc.Format);
            p.header.bytesPerPixel = bpp; p.header.rowBytes = p.header.width * bpp;
            p.x = (width - p.header.width) / 2;
            const uint64_t centerY = uint64_t(height) * 65 / 100;
            p.y = static_cast<uint32_t>((std::min<uint64_t>)(height - p.header.height,
                centerY > p.header.height / 2 ? centerY - p.header.height / 2 : 0));
            const uint64_t size = uint64_t(p.header.rowBytes) * p.header.height;
            if (size > PayloadLimit() - bundle_.payloadBytes) { Fail("payload limit exceeded"); return; }
            D3D11_TEXTURE2D_DESC stage = desc;
            stage.Width = p.header.width; stage.Height = p.header.height;
            stage.Usage = D3D11_USAGE_STAGING; stage.BindFlags = 0;
            stage.CPUAccessFlags = D3D11_CPU_ACCESS_READ; stage.MiscFlags = 0;
            const HRESULT hr = device_->CreateTexture2D(&stage, nullptr, &p.staging);
            if (FAILED(hr)) { Fail("CreateTexture2D staging failed", hr); return; }
            const D3D11_BOX box{r.left+p.x, r.top+p.y, 0, r.left+p.x+stage.Width, r.top+p.y+stage.Height, 1};
            ctx->CopySubresourceRegion(p.staging.Get(), 0, 0, 0, 0, texture, 0, &box);
            bundle_.payloadBytes += size;
            bundle_.planes.push_back(std::move(p));
        } catch (...) { Fail("exception queueing texture"); }
    }

    void Bytes(const char* name, const void* data, size_t size) noexcept
    {
        if (!recording_ || !bundle_.error.empty()) return;
        try {
            if (!ValidName(name) || HasName(name) || !data || !size || size > MetadataBudget ||
                bundle_.blobs.size() >= 16 || size > MetadataBudget - bundle_.metadataBytes ||
                size > PayloadLimit() - bundle_.payloadBytes) {
                Fail("invalid or oversized metadata bytes"); return;
            }
            Blob b; b.name = name;
            b.bytes.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
            bundle_.metadataBytes += size;
            bundle_.payloadBytes += size;
            bundle_.blobs.push_back(std::move(b));
        } catch (...) { Fail("exception copying metadata bytes"); }
    }

    void End(ID3D11DeviceContext* ctx) noexcept
    {
        if (!recording_) return;
        try {
            recording_ = false;
            if (bundle_.planes.empty()) Fail("sample has no texture planes");
            if (bundle_.error.empty() && !SafeContext(ctx)) Fail("unsupported End context or predication");
            if (bundle_.error.empty()) {
                ComPtr<ID3D11Device> contextDevice; ctx->GetDevice(&contextDevice);
                if (contextDevice.Get() != device_.Get()) Fail("End device mismatch");
            }
            if (!bundle_.error.empty()) { FinishFailed(); return; }
            D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
            const HRESULT hr = device_->CreateQuery(&qd, &event_);
            if (FAILED(hr)) { Fail("CreateQuery failed", hr); FinishFailed(); return; }
            ctx->End(event_.Get()); pending_ = true; nextPlane_ = 0;
        } catch (...) { Fail("exception ending sample"); FinishFailed(); }
    }

    void Poll(ID3D11DeviceContext* ctx) noexcept
    {
        try {
            if (writer_.valid()) {
                if (writer_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
                const bool ok = writer_.get();
                if (ok && writerIsSample_) ++completed_;
                if (!ok) stopped_ = true;
                writerIsSample_ = false;
            }
            if (!pending_) {
                if (deadlineReached_ || completed_ == DueMs.size()) ReportSchedule();
                return;
            }
            if (!SafeContext(ctx)) { Fail("unsupported polling context or predication"); FinishFailed(); return; }
            ComPtr<ID3D11Device> contextDevice; ctx->GetDevice(&contextDevice);
            if (contextDevice.Get() != device_.Get()) { Fail("polling device mismatch"); FinishFailed(); return; }
            const HRESULT ready = ctx->GetData(event_.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (ready == S_FALSE) return;
            if (FAILED(ready)) { Fail("event query failed", ready); FinishFailed(); return; }
            if (nextPlane_ >= bundle_.planes.size()) { StartWriter(); return; }
            Plane& p = bundle_.planes[nextPlane_];
            // Allocate before Map, so allocation failure cannot leave it mapped.
            if (p.bytes.empty()) p.bytes.resize(size_t(p.header.rowBytes) * p.header.height);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            const HRESULT hr = ctx->Map(p.staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
            if (FAILED(hr)) { Fail("nonblocking Map failed", hr); FinishFailed(); return; }
            const bool validPitch = mapped.pData && mapped.RowPitch >= p.header.rowBytes;
            if (validPitch) {
                for (uint32_t y = 0; y < p.header.height; ++y)
                    std::memcpy(p.bytes.data() + size_t(y) * p.header.rowBytes,
                        static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.RowPitch, p.header.rowBytes);
            }
            p.mappedRowPitch = mapped.RowPitch;
            ctx->Unmap(p.staging.Get(), 0); p.staging.Reset();
            if (!validPitch) { Fail("invalid mapped row pitch"); FinishFailed(); return; }
            ++nextPlane_; // At most one Map per Poll, even if every plane is ready.
            if (nextPlane_ == bundle_.planes.size()) StartWriter();
        } catch (...) { Fail("exception polling diagnostic"); FinishFailed(); }
    }

    bool Active() const noexcept { return recording_; }
    bool Busy() const noexcept { return recording_ || pending_ || writer_.valid(); }
    bool FullEye() const noexcept { return fullEye_; }
    unsigned Eye() const noexcept { return bundle_.eye; }
    void Abort(const char* reason, ID3D11DeviceContext* ctx) noexcept {
        if(recording_) { Fail(reason); End(ctx); }
    }

private:
    static constexpr uint64_t PayloadBudget = 128ull << 20;
    uint64_t PayloadLimit() const noexcept { return fullEye_ ? 512ull << 20 : PayloadBudget; }
    static constexpr size_t MetadataBudget = 64u << 10, PlaneLimit = 20;
    inline static constexpr std::array<uint64_t, 4> DueMs{{10000, 12000, 35000, 37000}};
    struct Plane {
        std::string name; TextureHeader header;
        uint32_t x = 0, y = 0, mappedRowPitch = 0;
        uint32_t sourceWidth=0, sourceHeight=0, originX=0, originY=0;
        ComPtr<ID3D11Texture2D> staging; std::vector<uint8_t> bytes;
    };
    struct Blob { std::string name; std::vector<uint8_t> bytes; };
    struct Bundle {
        unsigned index = 0, eye = 0; uint64_t generation = 0, elapsedMs = 0, payloadBytes = 0;
        uint32_t fullWidth = 0, fullHeight = 0; size_t metadataBytes = 0;
        std::filesystem::path directory; std::string metadata, error;
        std::vector<Plane> planes; std::vector<Blob> blobs;
    };
    Clock clock_; bool attempted_ = false, armed_ = false, started_ = false, stopped_ = false;
    bool passivePersistent_ = false, fullEye_ = false;
    bool recording_ = false, pending_ = false;
    bool deadlineReached_ = false, scheduleQueued_ = false, writerIsSample_ = false;
    uint64_t epoch_ = 0, lastSelected_ = 0, armedAt_ = 0;
    unsigned slot_ = 0, completed_ = 0; size_t nextPlane_ = 0;
    std::filesystem::path root_; Bundle bundle_;
    ComPtr<ID3D11Device> device_; ComPtr<ID3D11Query> event_;
    std::future<bool> writer_;

    static uint64_t DefaultClock() noexcept { return GetTickCount64(); }
    static uint32_t BytesPerPixel(DXGI_FORMAT f) noexcept {
        switch (f) {
        case DXGI_FORMAT_R8_UINT: case DXGI_FORMAT_R8_UNORM: return 1;
        case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_R16_UINT: return 2;
        case DXGI_FORMAT_R16G16_FLOAT: case DXGI_FORMAT_R32_FLOAT: case DXGI_FORMAT_R32_UINT:
        case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_R11G11B10_FLOAT: return 4;
        case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R32G32_FLOAT: return 8;
        case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
        default: return 0;
        }
    }
    static bool SafeContext(ID3D11DeviceContext* ctx) noexcept {
        if (!ctx || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return false;
        ComPtr<ID3D11Predicate> predicate; BOOL value = FALSE;
        ctx->GetPredication(&predicate, &value);
        return !predicate;
    }
    static bool ValidName(const char* n) noexcept {
        if (!n || !*n) return false;
        size_t size = 0;
        for (; *n; ++n) {
            if (++size > 80 || !((*n >= 'a' && *n <= 'z') || (*n >= 'A' && *n <= 'Z') ||
                (*n >= '0' && *n <= '9') || *n == '_' || *n == '-')) return false;
        }
        return true;
    }
    bool HasName(const char* name) const {
        for (const auto& p : bundle_.planes) if (p.name == name) return true;
        for (const auto& b : bundle_.blobs) if (b.name == name) return true;
        return false;
    }
    static bool WriteFile(const std::filesystem::path& path, const void* bytes, size_t size) {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file) return false;
        file.write(static_cast<const char*>(bytes), static_cast<std::streamsize>(size));
        file.flush(); const bool ok = bool(file); file.close(); return ok && bool(file);
    }
    static bool WriteText(const std::filesystem::path& path, const std::string& text) {
        return WriteFile(path, text.data(), text.size());
    }
    void Arm(const std::filesystem::path& gameRoot, uint64_t now) {
        const auto legacyMarker = gameRoot / "NativeHandTrail.request";
        const auto passiveMarker = gameRoot / "NativeParallaxAudit.request";
        const auto edgeMarker = gameRoot / EdgeRequest;
        std::error_code ec;
        const bool legacy = std::filesystem::is_regular_file(legacyMarker, ec);
        ec.clear();
        const bool passive = std::filesystem::is_regular_file(passiveMarker, ec);
        ec.clear();
        const bool edge = std::filesystem::is_regular_file(edgeMarker, ec);
        if (unsigned(legacy) + unsigned(passive) + unsigned(edge) > 1) {
            // A policy-owning legacy diagnostic and passive runtime observation
            // must never silently substitute for one another. Consume neither.
            WriteText(gameRoot / (edge ? "NativeEdgeAudit.failure.txt" : "NativeParallaxAudit.failure.txt"),
                "conflicting capture markers; neither request consumed\n");
            stopped_ = true; return;
        }
        if (!legacy && !passive && !edge) return;
        passivePersistent_ = passive || edge; fullEye_ = edge;
        const auto& marker = edge ? edgeMarker : passive ? passiveMarker : legacyMarker;
        const auto failure = edge ? "NativeEdgeAudit.failure.txt" : passive ? "NativeParallaxAudit.failure.txt" : "NativeHandTrail.failure.txt";
        root_ = gameRoot / "AFWCaptures" / (std::string(edge ? "EdgeAudit-" : passive ? "ParallaxAudit-" : "HandTrail-") +
            std::to_string(GetCurrentProcessId()) + "-" + std::to_string(now));
        std::filesystem::create_directories(root_, ec);
        if (ec) { WriteText(gameRoot / failure,
            "capture directory creation failed: " + ec.message()); stopped_ = true; return; }
        std::filesystem::rename(marker, root_ / "request-consumed.txt", ec);
        if (ec) { WriteText(root_ / "failure.txt", "request consumption failed: " + ec.message()); stopped_ = true; return; }
        const std::string profile = edge ?
            "capture_profile=passive_edges\nrequest_marker=NativeEdgeAudit.request\npassive_persistent=1\nnot_native_world_goal=1\nrender_policy_changes=0\n" : passive ?
            "capture_profile=passive_parallax\nrequest_marker=NativeParallaxAudit.request\npassive_persistent=1\nnot_native_world_goal=1\nrender_policy_changes=0\n" : "";
        const std::string bounds=edge ? "max_payload_bytes=536870912\nmax_crop=full_eye\n" :
            "max_payload_bytes=134217728\nmax_crop=1280x1280\n";
        if (!WriteText(root_ / "capture.txt", "format=AFWHandTrail1\nrequest=consumed\nclock=first eligible native frame\ndue_ms=10000,12000,35000,37000\neye_order=0,1,0,1\ntimeout_ms=65000\nmax_planes=20\nfull_world_render_requested=0\nnot_a_native_world_goal=1\n" + bounds + profile)) {
            WriteText(root_ / "failure.txt", "capture receipt write failed"); stopped_ = true; return;
        }
        armedAt_=now;armed_ = true;
    }
    void Fail(const char* reason, HRESULT hr = S_OK) noexcept {
        try {
            if (bundle_.error.empty()) {
                bundle_.error = reason;
                if (FAILED(hr)) bundle_.error += " HRESULT=" + std::to_string(static_cast<uint32_t>(hr));
            }
        } catch (...) { stopped_ = true; }
    }
    void Stop(const char* reason) noexcept {
        stopped_ = true;
        try {
            if (root_.empty() || writer_.valid() || pending_ || recording_) return;
            const auto root = root_; const std::string error(reason);
            writer_ = std::async(std::launch::async, [root, error] {
                try { return WriteText(root / "failure.txt", error); } catch (...) { return false; }
            });
        } catch (...) {} // Thread/resource exhaustion must not escape into game.
    }
    void ReportSchedule() noexcept {
        try {
            if (scheduleQueued_ || writer_.valid() || pending_ || recording_) return;
            const auto root = root_; const auto count = slot_, completed = completed_; const bool deadline = deadlineReached_;
            writer_ = std::async(std::launch::async, [root, count, completed, deadline] {
                try { return WriteText(root / "schedule.txt", "deadline_reached=" + std::to_string(deadline) +
                    "\nselected=" + std::to_string(count) + "\ncompleted=" + std::to_string(completed) + "\nexpected=4\n"); }
                catch (...) { return false; }
            });
            scheduleQueued_ = true;
        } catch (...) {}
    }
    void FinishFailed() noexcept {
        recording_ = false; pending_ = false; stopped_ = true; event_.Reset();
        try {
            for (auto& p : bundle_.planes) { p.staging.Reset(); p.bytes.clear(); }
            StartWriter();
        } catch (...) { Stop("exception reporting capture failure"); }
    }
    void StartWriter() {
        pending_ = false; event_.Reset(); device_.Reset();
        if (writer_.valid()) { stopped_ = true; return; }
        Bundle payload = std::move(bundle_);
        const auto root = root_;
        writer_ = std::async(std::launch::async, [payload = std::move(payload), root]() mutable {
            // Only owned CPU vectors and filesystem paths cross into the writer.
            try {
                std::error_code ec; std::filesystem::create_directories(payload.directory, ec);
                if (ec) { WriteText(root / "failure.txt", "sample directory creation failed: " + ec.message()); return false; }
                std::ostringstream manifest;
                manifest << "format=AFWHandTrail1\nsample=" << payload.index << "\neye=" << payload.eye
                    << "\ngeneration=" << payload.generation << "\nelapsed_ms=" << payload.elapsedMs
                    << "\nfull_width=" << payload.fullWidth << "\nfull_height=" << payload.fullHeight
                    << "\npayload_bytes=" << payload.payloadBytes << "\nstatus=" << (payload.error.empty() ? "complete" : "failed")
                    << "\nerror=" << payload.error << '\n';
                bool ok = WriteText(payload.directory / "metadata.txt", payload.metadata);
                for (const auto& p : payload.planes) {
                    manifest << "plane=" << p.name << " x=" << p.x << " y=" << p.y << " width=" << p.header.width
                        << " height=" << p.header.height << " format=" << p.header.format << " bpp=" << p.header.bytesPerPixel
                        << " row_bytes=" << p.header.rowBytes << " mapped_row_pitch=" << p.mappedRowPitch
                        << " full_width=" << payload.fullWidth << " full_height=" << payload.fullHeight
                        << " source_width=" << p.sourceWidth << " source_height=" << p.sourceHeight
                        << " origin_x=" << p.originX << " origin_y=" << p.originY << '\n';
                    if (payload.error.empty()) {
                        std::ofstream file(payload.directory / (p.name + ".afw"), std::ios::binary | std::ios::trunc);
                        if (!file) { ok = false; continue; }
                        file.write(reinterpret_cast<const char*>(&p.header), sizeof(p.header));
                        file.write(reinterpret_cast<const char*>(p.bytes.data()), static_cast<std::streamsize>(p.bytes.size()));
                        file.flush(); ok = bool(file) && ok; file.close(); ok = bool(file) && ok;
                    }
                }
                for (const auto& b : payload.blobs) {
                    manifest << "blob=" << b.name << " bytes=" << b.bytes.size() << '\n';
                    ok = WriteFile(payload.directory / (b.name + ".bin"), b.bytes.data(), b.bytes.size()) && ok;
                }
                if (!ok) manifest << "io_error=1\n";
                ok = WriteText(payload.directory / "manifest.txt", manifest.str()) && ok;
                if (!ok || !payload.error.empty()) WriteText(root / "failure.txt", ok ? payload.error : "sample file open/write/close failed");
                return ok && payload.error.empty();
            } catch (...) {
                try { WriteText(root / "failure.txt", "exception in disk writer"); } catch (...) {}
                return false;
            }
        });
        writerIsSample_ = true;
    }
};
} // namespace afw_hand_trail
