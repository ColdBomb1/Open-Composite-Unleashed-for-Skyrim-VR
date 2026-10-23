// Standalone: cl /nologo /EHsc /O2 /std:c++17 AFWHandTrailCaptureTests.cpp
// /link d3d11.lib dxgi.lib ; run with optional --hardware.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "../DrvOpenXR/AFWHandTrailCapture.h"
#include <d3d11sdklayers.h>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using afw_hand_trail::Capture;
uint64_t fakeNow = 1000;
uint64_t Clock() noexcept { return fakeNow; }
unsigned checks = 0;
void Assert(bool condition, const char* message) {
    ++checks; if (!condition) throw std::runtime_error(message);
}
void Check(HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("D3D HRESULT " + std::to_string(uint32_t(hr))); }
std::string Read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("read failed: " + path.string());
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
void Marker(const fs::path& root, const char* name = "NativeHandTrail.request") {
    fs::create_directories(root);
    std::ofstream file(root / name); file << "test marker\n";
    if (!file) throw std::runtime_error("marker write failed");
}
fs::path CaptureRoot(const fs::path& root) {
    for (const auto& p : fs::directory_iterator(root / "AFWCaptures")) if (p.is_directory()) return p.path();
    throw std::runtime_error("capture root absent");
}
void Drain(Capture& capture, ID3D11DeviceContext* ctx) {
    // The standalone test has no normal Present to submit the command stream.
    // Flush here is a test driver action, deliberately absent from the helper.
    ctx->Flush();
    const uint64_t limit = GetTickCount64() + 20000;
    while (capture.Busy() && GetTickCount64() < limit) { capture.Poll(ctx); Sleep(1); }
    Assert(!capture.Busy(), "nonblocking capture did not drain");
}
struct Texture {
    ComPtr<ID3D11Texture2D> texture; ComPtr<ID3D11ShaderResourceView> srv;
    unsigned width = 0, height = 0, bpp = 0; std::vector<uint8_t> bytes;
};
Texture Make(ID3D11Device* dev, unsigned w, unsigned h, DXGI_FORMAT format, unsigned bpp) {
    Texture t; t.width = w; t.height = h; t.bpp = bpp; t.bytes.resize(size_t(w) * h * bpp);
    for (unsigned y = 0; y < h; ++y) for (unsigned x = 0; x < w; ++x) for (unsigned c = 0; c < bpp; ++c)
        t.bytes[(size_t(y) * w + x) * bpp + c] = uint8_t((x * 7 + y * 11 + c * 17) % 251);
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w; desc.Height = h; desc.MipLevels = desc.ArraySize = 1;
    desc.Format = format; desc.SampleDesc.Count = 1; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{t.bytes.data(), w * bpp, 0};
    Check(dev->CreateTexture2D(&desc, &init, &t.texture));
    Check(dev->CreateShaderResourceView(t.texture.Get(), nullptr, &t.srv)); return t;
}
void Verify(const fs::path& file, const Texture& original, bool full = false,
    unsigned originX = 0, unsigned regionWidth = 0) {
    const std::string bytes = Read(file);
    Assert(bytes.size() >= sizeof(afw_hand_trail::TextureHeader), "short texture header");
    afw_hand_trail::TextureHeader h; memcpy(&h, bytes.data(), sizeof(h));
    Assert(!memcmp(h.magic, "AFWTEX1", 8) && h.version == 1 && h.headerBytes == 36, "header ABI mismatch");
    const unsigned width = regionWidth ? regionWidth : original.width;
    const unsigned cw = full ? width : (std::min)(1280u, width), ch = full ? original.height : (std::min)(1280u, original.height);
    const unsigned x = originX + (width - cw) / 2;
    const unsigned center = original.height * 65 / 100;
    const unsigned y = (std::min)(original.height - ch, center > ch / 2 ? center - ch / 2 : 0);
    Assert(h.width == cw && h.height == ch && h.bytesPerPixel == original.bpp && h.rowBytes == cw * original.bpp,
        "crop dimensions or row packing mismatch");
    Assert(bytes.size() == sizeof(h) + size_t(h.rowBytes) * ch, "dump payload size mismatch");
    for (unsigned row = 0; row < ch; ++row)
        Assert(!memcmp(bytes.data() + sizeof(h) + size_t(row) * h.rowBytes,
            original.bytes.data() + (size_t(y + row) * original.width + x) * original.bpp, h.rowBytes), "cropped texels corrupted");
}
void Start(Capture& capture, ID3D11DeviceContext* ctx, const fs::path& root,
    const char* marker = "NativeHandTrail.request") {
    fakeNow = 1000; Marker(root, marker);
    Assert(!capture.Begin(ctx, true, 0, 1, root, "initial"), "warmup unexpectedly captured");
    Assert(!fs::exists(root / marker), "marker was not consumed");
    fakeNow = 11000;
    Assert(capture.Begin(ctx, true, 0, 101, root, "native_world_goal=false\nframe=test\n"), "first sample not selected");
}
template<class F>
void Failure(ID3D11DeviceContext* ctx, const fs::path& root, F action, const char* expected,
    const char* marker = "NativeHandTrail.request") {
    Capture capture(Clock); Start(capture, ctx, root, marker); action(capture); capture.End(ctx); Drain(capture, ctx);
    const auto output = CaptureRoot(root);
    Assert(fs::exists(output / "failure.txt"), "failure did not produce durable receipt");
    Assert(Read(output / "failure.txt").find(expected) != std::string::npos, "wrong failure reason");
    fakeNow = 36000; Assert(!capture.Begin(ctx, true, 1, 200, root, ""), "failed diagnostic selected another sample");
}

int main(int argc, char** argv) try {
    const bool hardware = argc > 1 && std::string(argv[1]) == "--hardware";
    ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr, hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP,
        nullptr, D3D11_CREATE_DEVICE_DEBUG, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx));
    ComPtr<ID3D11InfoQueue> messages; Check(dev.As(&messages));
    const fs::path root = fs::temp_directory_path() / (std::string("AFWHandTrailTests-") +
        (hardware ? "hardware-" : "warp-") + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    fs::create_directories(root);
    auto smallTex = Make(dev.Get(), 37, 23, DXGI_FORMAT_R8G8B8A8_UNORM, 4);
    {
        Capture inert(Clock);
        Assert(!inert.Begin(ctx.Get(), true, 0, 1, root / "inert", ""), "no-marker path selected");
        inert.Texture(ctx.Get(), "ignored", smallTex.srv.Get()); inert.End(ctx.Get()); inert.Poll(ctx.Get());
        Assert(!inert.Active() && !inert.Busy() && !fs::exists(root / "inert"), "no-marker path created output");
        Marker(root / "inert"); fakeNow += 5000;
        Assert(!inert.Begin(ctx.Get(), true, 0, 2, root / "inert", "") &&
            fs::exists(root / "inert" / "NativeHandTrail.request"), "inert path polled filesystem again");
    }
    {
        Capture capture(Clock); const auto caseRoot = root / "schedule"; Start(capture, ctx.Get(), caseRoot);
        auto* binding = smallTex.srv.Get(); ctx->CSSetShaderResources(4, 1, &binding);
        capture.Texture(ctx.Get(), "rgba", smallTex.srv.Get());
        const uint32_t constants[]{17, 29, 53}; capture.Bytes("constants", constants, sizeof(constants));
        // Exercise every requested format on a non-multiple-of-eight grid.
        const std::pair<DXGI_FORMAT, unsigned> formats[]{
            {DXGI_FORMAT_R8_UINT, 1}, {DXGI_FORMAT_R16G16_FLOAT, 4}, {DXGI_FORMAT_R32_FLOAT, 4},
            {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 4}, {DXGI_FORMAT_R11G11B10_FLOAT, 4},
            {DXGI_FORMAT_R16G16B16A16_FLOAT, 8}, {DXGI_FORMAT_R32G32_FLOAT, 8}};
        std::vector<Texture> textureCases;
        for (unsigned i = 0; i < std::size(formats); ++i) {
            textureCases.push_back(Make(dev.Get(), 37, 23, formats[i].first, formats[i].second));
            capture.Texture(ctx.Get(), ("format" + std::to_string(i)).c_str(), textureCases.back().texture.Get());
        }
        capture.End(ctx.Get()); Assert(!capture.Active() && capture.Busy(), "End state incorrect");
        ComPtr<ID3D11ShaderResourceView> after; ctx->CSGetShaderResources(4, 1, &after);
        Assert(after.Get() == binding, "capture modified graphics binding");
        fakeNow = 13000; Assert(!capture.Begin(ctx.Get(), true, 1, 102, caseRoot, ""), "overlapped pending bundle");
        Drain(capture, ctx.Get()); ctx->ClearState();
        const auto output = CaptureRoot(caseRoot); const auto first = output / "sample-0-eye-0";
        Verify(first / "rgba.afw", smallTex);
        for (unsigned i = 0; i < textureCases.size(); ++i) Verify(first / ("format" + std::to_string(i) + ".afw"), textureCases[i]);
        Assert(Read(first / "constants.bin") == std::string(reinterpret_cast<const char*>(constants), sizeof(constants)), "metadata bytes changed");
        Assert(Read(first / "metadata.txt").find("native_world_goal=false") != std::string::npos, "metadata text missing");
        Assert(output.filename().string().find("HandTrail-") == 0 &&
            Read(output / "capture.txt").find("passive_persistent") == std::string::npos &&
            Read(first / "metadata.txt").find("capture_profile") == std::string::npos,
            "legacy profile receipt changed");
        Assert(Read(first / "manifest.txt").find("x=0 y=0 width=37 height=23") != std::string::npos, "manifest crop absent");
        for (unsigned i = 1; i < 4; ++i) {
            fakeNow = std::array<uint64_t, 4>{11000,13000,36000,38000}[i] - 1;
            Assert(!capture.Begin(ctx.Get(), true, i & 1, 103 + i, caseRoot, ""), "sample selected before deadline");
            ++fakeNow;
            Assert(!capture.Begin(ctx.Get(), true, (i & 1) ^ 1, 103 + i, caseRoot, ""), "wrong eye selected");
            Assert(capture.Begin(ctx.Get(), true, i & 1, 103 + i, caseRoot, "schedule"), "scheduled parity not selected");
            capture.Texture(ctx.Get(), "rgba", smallTex.texture.Get()); capture.End(ctx.Get()); Drain(capture, ctx.Get());
            Verify(output / ("sample-" + std::to_string(i) + "-eye-" + std::to_string(i & 1)) / "rgba.afw", smallTex);
        }
        fakeNow = 66000; Assert(!capture.Begin(ctx.Get(), false, 0, 500, caseRoot, ""), "timeout selected"); Drain(capture, ctx.Get());
        Assert(Read(output / "schedule.txt").find("selected=4") != std::string::npos, "schedule receipt absent");
        Marker(caseRoot); fakeNow += 2000;
        Assert(!capture.Begin(ctx.Get(), true, 0, 600, caseRoot, "") && fs::exists(caseRoot / "NativeHandTrail.request"), "consumed second request in same process");
    }
    {
        // A markerless process never starts polling for the new profile either.
        Capture capture(Clock); const auto caseRoot = root / "passive-late";
        fakeNow = 1000;
        Assert(!capture.Begin(ctx.Get(), false, 0, 1, caseRoot, ""), "unarmed passive capture selected");
        Marker(caseRoot, "NativeParallaxAudit.request"); fakeNow = 30000;
        Assert(!capture.Begin(ctx.Get(), true, 0, 2, caseRoot, "") &&
            fs::exists(caseRoot / "NativeParallaxAudit.request") && !fs::exists(caseRoot / "AFWCaptures"),
            "passive request was discovered after startup");
    }
    {
        Capture capture(Clock); const auto caseRoot = root / "passive-conflict";
        Marker(caseRoot); Marker(caseRoot, "NativeParallaxAudit.request"); fakeNow = 1000;
        Assert(!capture.Begin(ctx.Get(), true, 0, 1, caseRoot, "") && !capture.Busy(), "conflicting profiles armed");
        Assert(fs::exists(caseRoot / "NativeHandTrail.request") && fs::exists(caseRoot / "NativeParallaxAudit.request"),
            "conflict consumed a request");
        Assert(Read(caseRoot / "NativeParallaxAudit.failure.txt").find("neither request consumed") != std::string::npos &&
            !fs::exists(caseRoot / "AFWCaptures"), "conflict failure receipt absent");
        // Removing one conflicting marker cannot silently turn this process
        // into a different diagnostic after its one-time ownership decision.
        fs::remove(caseRoot / "NativeHandTrail.request"); fakeNow = 15000;
        Assert(!capture.Begin(ctx.Get(), true, 0, 2, caseRoot, "") &&
            fs::exists(caseRoot / "NativeParallaxAudit.request"), "conflict recovered without restart");
    }
    {
        Capture capture(Clock); const auto caseRoot = root / "passive-schedule";
        Marker(caseRoot, "NativeParallaxAudit.request"); fakeNow = 1000;
        Assert(!capture.Begin(nullptr, false, 0, 1, caseRoot, "") && !capture.Busy(), "ineligible passive frame selected");
        const auto output = CaptureRoot(caseRoot);
        Assert(!fs::exists(caseRoot / "NativeParallaxAudit.request") &&
            !fs::exists(caseRoot / "AFWNativeHands.request") &&
            output.filename().string().find("ParallaxAudit-") == 0, "passive request changed policy or directory identity");
        const auto receipt = Read(output / "capture.txt");
        Assert(receipt.find("capture_profile=passive_parallax") != std::string::npos &&
            receipt.find("passive_persistent=1") != std::string::npos &&
            receipt.find("not_native_world_goal=1") != std::string::npos &&
            receipt.find("render_policy_changes=0") != std::string::npos, "passive receipt provenance absent");
        Assert(receipt.find("due_ms=10000,12000,35000,37000") != std::string::npos &&
            receipt.find("max_payload_bytes=134217728") != std::string::npos &&
            receipt.find("max_crop=1280x1280") != std::string::npos, "passive schedule or resource bounds changed");
        fakeNow = 90000;
        Assert(!capture.Begin(nullptr, false, 0, 2, caseRoot, ""), "passive elapsed clock started before native qualification");
        Assert(!capture.Begin(ctx.Get(), true, 0, 3, caseRoot, ""), "first qualified passive frame skipped warmup");
        const uint64_t epoch = fakeNow;
        auto* binding = smallTex.srv.Get(); ctx->CSSetShaderResources(4, 1, &binding);
        for (unsigned i = 0; i < 4; ++i) {
            fakeNow = epoch + std::array<uint64_t, 4>{10000,12000,35000,37000}[i] - 1;
            Assert(!capture.Begin(ctx.Get(), true, i & 1, 100 + i, caseRoot, ""), "passive selected before deadline");
            ++fakeNow;
            Assert(!capture.Begin(nullptr, false, i & 1, 100 + i, caseRoot, ""), "passive bypassed native qualification");
            Assert(!capture.Begin(ctx.Get(), true, (i & 1) ^ 1, 100 + i, caseRoot, ""), "passive selected wrong eye");
            Assert(capture.Begin(ctx.Get(), true, i & 1, 100 + i, caseRoot, "history_first=1\n"), "passive sample not selected");
            capture.Texture(ctx.Get(), "after-history", smallTex.srv.Get());
            const uint32_t constants[]{19, 23, 31}; capture.Bytes("warp-constants", constants, sizeof(constants));
            capture.End(ctx.Get());
            Assert(!capture.Begin(ctx.Get(), true, i & 1, 200 + i, caseRoot, ""), "passive overlapped pending bundle");
            Drain(capture, ctx.Get());
            const auto sample = output / ("sample-" + std::to_string(i) + "-eye-" + std::to_string(i & 1));
            Verify(sample / "after-history.afw", smallTex);
            const auto metadata = Read(sample / "metadata.txt");
            Assert(metadata.find("passive_persistent=1") != std::string::npos &&
                metadata.find("not_native_world_goal=1") != std::string::npos &&
                metadata.find("history_first=1") != std::string::npos, "passive frame metadata lost provenance");
            Assert(Read(sample / "warp-constants.bin") == std::string(reinterpret_cast<const char*>(constants), sizeof(constants)),
                "passive constants changed");
            ComPtr<ID3D11ShaderResourceView> after; ctx->CSGetShaderResources(4, 1, &after);
            Assert(after.Get() == binding, "passive capture changed GPU binding");
        }
        ctx->ClearState();
        Assert(Read(output / "schedule.txt").find("completed=4") != std::string::npos, "passive schedule did not complete");
        Marker(caseRoot, "NativeParallaxAudit.request"); fakeNow += 2000;
        Assert(!capture.Begin(ctx.Get(), true, 0, 999, caseRoot, "") &&
            fs::exists(caseRoot / "NativeParallaxAudit.request"), "passive profile rearmed itself");
    }
    Failure(ctx.Get(), root / "passive-budget", [&](Capture& c) {
        auto wide = Make(dev.Get(), 1280, 1280, DXGI_FORMAT_R32G32B32A32_FLOAT, 16);
        for (unsigned i = 0; i < 6; ++i) c.Texture(ctx.Get(), ("p" + std::to_string(i)).c_str(), wide.texture.Get());
        }, "payload limit", "NativeParallaxAudit.request");
    {
        // Full-eye mode preserves both outer edges, and records each half of
        // the packed UI texture without changing any D3D binding or texel.
        auto large=Make(dev.Get(),1303,1307,DXGI_FORMAT_R8G8B8A8_UNORM,4);
        auto packed=Make(dev.Get(),2606,1307,DXGI_FORMAT_R8G8B8A8_UNORM,4);
        Capture capture(Clock);const auto caseRoot=root/"edges";
        Start(capture,ctx.Get(),caseRoot,"NativeEdgeAudit.request");
        const auto output=CaptureRoot(caseRoot);
        Assert(capture.FullEye()&&capture.Eye()==0,"full-eye profile not selected");
        Assert(Read(output/"capture.txt").find("max_payload_bytes=536870912")!=std::string::npos,
            "full-eye budget receipt incorrect");
        for(unsigned i=0;i<4;++i){
            if(i){fakeNow=std::array<uint64_t,4>{11000,13000,36000,38000}[i];
                Assert(capture.Begin(ctx.Get(),true,i&1,200+i,caseRoot,""),"edge sample not selected");}
            auto* binding=packed.srv.Get();ctx->PSSetShaderResources(0,1,&binding);
            // All twenty production planes fit, including the UI handoff.
            for(unsigned p=0;p<19;++p)capture.Texture(ctx.Get(),("p"+std::to_string(p)).c_str(),large.srv.Get());
            const D3D11_BOX region{(i&1)*1303u,0,0,((i&1)+1)*1303u,1307,1};
            capture.Texture(ctx.Get(),"ui",packed.srv.Get(),&region);
            capture.End(ctx.Get());Drain(capture,ctx.Get());
            const auto sample=output/("sample-"+std::to_string(i)+"-eye-"+std::to_string(i&1));
            Verify(sample/"p0.afw",large,true);Verify(sample/"ui.afw",packed,true,region.left,1303);
            Assert(Read(sample/"metadata.txt").find("crop=full_eye")!=std::string::npos,"full-eye metadata missing");
            Assert(Read(sample/"manifest.txt").find("source_width=2606 source_height=1307 origin_x="+
                std::to_string(region.left))!=std::string::npos,"UI source origin missing");
            ComPtr<ID3D11ShaderResourceView> after;ctx->PSGetShaderResources(0,1,&after);
            Assert(after.Get()==binding,"full-eye capture changed UI binding");
        }
        ctx->ClearState();Assert(Read(output/"schedule.txt").find("completed=4")!=std::string::npos,"edge schedule incomplete");
    }
    for(const char* other:{"NativeHandTrail.request","NativeParallaxAudit.request"}){
        const auto caseRoot=root/(std::string("edge-conflict-")+other);
        Marker(caseRoot,other);Marker(caseRoot,"NativeEdgeAudit.request");Capture capture(Clock);
        Assert(!capture.Begin(ctx.Get(),true,0,1,caseRoot,""),"conflicting edge profile armed");
        Assert(fs::exists(caseRoot/other)&&fs::exists(caseRoot/"NativeEdgeAudit.request"),"edge conflict consumed marker");
        Assert(Read(caseRoot/"NativeEdgeAudit.failure.txt").find("conflicting")!=std::string::npos,"edge conflict not reported");
    }
    Failure(ctx.Get(),root/"edge-region",[&](Capture& c){
        const D3D11_BOX invalid{0,0,0,smallTex.width+1,smallTex.height,1};
        c.Texture(ctx.Get(),"bad",smallTex.srv.Get(),&invalid);
    },"invalid texture region","NativeEdgeAudit.request");
    {
        Capture capture(Clock);const auto caseRoot=root/"edge-never-qualified";
        fakeNow=1000;Marker(caseRoot,afw_hand_trail::EdgeRequest);
        Assert(!capture.Begin(ctx.Get(),false,0,1,caseRoot,""),"unqualified edge capture selected");
        fakeNow=66000;
        Assert(!capture.Begin(ctx.Get(),false,0,2,caseRoot,""),"deadline bypassed qualification");
        Drain(capture,ctx.Get());
        Assert(Read(CaptureRoot(caseRoot)/"failure.txt").find("no qualified")!=std::string::npos,"missing qualification was silent");
    }
    {
        Capture capture(Clock);const auto caseRoot=root/"missing-ui";
        Start(capture,ctx.Get(),caseRoot,"NativeEdgeAudit.request");
        capture.Texture(ctx.Get(),"after-history",smallTex.srv.Get());
        capture.Abort("frame ended without UI composition",ctx.Get());Drain(capture,ctx.Get());
        Assert(Read(CaptureRoot(caseRoot)/"failure.txt").find("without UI")!=std::string::npos,"missing UI accepted");
    }
    {
        auto large = Make(dev.Get(), 1303, 2003, DXGI_FORMAT_R8G8B8A8_UNORM, 4);
        Capture capture(Clock); const auto caseRoot = root / "crop"; Start(capture, ctx.Get(), caseRoot);
        capture.Texture(ctx.Get(), "rgba", large.texture.Get()); capture.End(ctx.Get()); Drain(capture, ctx.Get());
        const auto output = CaptureRoot(caseRoot) / "sample-0-eye-0"; Verify(output / "rgba.afw", large);
        Assert(Read(output / "manifest.txt").find("x=11 y=661 width=1280 height=1280") != std::string::npos, "large crop origin incorrect");
    }
    Failure(ctx.Get(), root / "grid", [&](Capture& c) {
        c.Texture(ctx.Get(), "a", smallTex.texture.Get()); auto mismatch = Make(dev.Get(), 39, 23, DXGI_FORMAT_R8_UINT, 1);
        c.Texture(ctx.Get(), "b", mismatch.texture.Get()); }, "grid mismatch");
    Failure(ctx.Get(), root / "duplicate", [&](Capture& c) {
        c.Texture(ctx.Get(), "a", smallTex.texture.Get()); c.Texture(ctx.Get(), "a", smallTex.texture.Get()); }, "duplicate");
    Failure(ctx.Get(), root / "path", [&](Capture& c) { c.Texture(ctx.Get(), "../escape", smallTex.texture.Get()); }, "invalid");
    Failure(ctx.Get(), root / "planes", [&](Capture& c) {
        for (unsigned i = 0; i < 21; ++i) c.Texture(ctx.Get(), ("p" + std::to_string(i)).c_str(), smallTex.texture.Get()); }, "plane limit");
    Failure(ctx.Get(), root / "bytes", [&](Capture& c) {
        c.Texture(ctx.Get(), "a", smallTex.texture.Get()); std::vector<uint8_t> oversized(65537); c.Bytes("bad", oversized.data(), oversized.size()); }, "oversized");
    Failure(ctx.Get(), root / "format", [&](Capture& c) {
        auto unsupported = Make(dev.Get(), 37, 23, DXGI_FORMAT_R8G8_UNORM, 2); c.Texture(ctx.Get(), "bad", unsupported.texture.Get()); }, "unsupported texture");
    for (unsigned layout = 0; layout < 3; ++layout) {
        Failure(ctx.Get(), root / ("layout" + std::to_string(layout)), [&](Capture& c) {
            D3D11_TEXTURE2D_DESC desc{}; smallTex.texture->GetDesc(&desc);
            if (layout == 0) desc.MipLevels = 2;
            if (layout == 1) desc.ArraySize = 2;
            if (layout == 2) desc.SampleDesc.Count = 2;
            ComPtr<ID3D11Texture2D> texture; Check(dev->CreateTexture2D(&desc, nullptr, &texture));
            c.Texture(ctx.Get(), "bad", texture.Get()); }, "unsupported texture");
    }
    Failure(ctx.Get(), root / "budget", [&](Capture& c) {
        auto wide = Make(dev.Get(), 1280, 1280, DXGI_FORMAT_R32G32B32A32_FLOAT, 16);
        for (unsigned i = 0; i < 6; ++i) c.Texture(ctx.Get(), ("p" + std::to_string(i)).c_str(), wide.texture.Get()); }, "payload limit");
    {
        Capture capture(Clock); const auto caseRoot = root / "predication"; Marker(caseRoot); fakeNow = 1000;
        capture.Begin(ctx.Get(), true, 0, 1, caseRoot, "");
        D3D11_QUERY_DESC pd{D3D11_QUERY_OCCLUSION_PREDICATE, 0}; ComPtr<ID3D11Predicate> predicate;
        Check(dev->CreatePredicate(&pd, &predicate));
        ctx->Begin(predicate.Get()); ctx->End(predicate.Get()); ctx->SetPredication(predicate.Get(), TRUE);
        fakeNow = 11000; Assert(!capture.Begin(ctx.Get(), true, 0, 2, caseRoot, ""), "predication accepted");
        ComPtr<ID3D11Predicate> after; BOOL condition = FALSE; ctx->GetPredication(&after, &condition);
        Assert(after.Get() == predicate.Get() && condition, "predication changed");
        ctx->SetPredication(nullptr, FALSE); Drain(capture, ctx.Get());
        Assert(Read(CaptureRoot(caseRoot) / "failure.txt").find("predication") != std::string::npos, "predication failure absent");
    }
    {
        Capture capture(Clock); const auto caseRoot = root / "deferred"; Marker(caseRoot); fakeNow = 1000;
        capture.Begin(ctx.Get(), true, 0, 1, caseRoot, ""); ComPtr<ID3D11DeviceContext> deferred;
        Check(dev->CreateDeferredContext(0, &deferred)); fakeNow = 11000;
        Assert(!capture.Begin(deferred.Get(), true, 0, 2, caseRoot, ""), "deferred context accepted"); Drain(capture, ctx.Get());
    }
    {
        Capture capture(Clock); const auto caseRoot = root / "timeout-drain"; Start(capture, ctx.Get(), caseRoot);
        capture.Texture(ctx.Get(), "rgba", smallTex.texture.Get()); capture.End(ctx.Get());
        fakeNow = 66000;
        Assert(!capture.Begin(ctx.Get(), false, 0, 500, caseRoot, ""), "pending timeout selected");
        Drain(capture, ctx.Get());
        const auto output = CaptureRoot(caseRoot);
        Verify(output / "sample-0-eye-0" / "rgba.afw", smallTex);
        const auto schedule = Read(output / "schedule.txt");
        Assert(schedule.find("deadline_reached=1") != std::string::npos && schedule.find("completed=1") != std::string::npos,
            "busy timeout lost schedule receipt");
    }
    ctx->ClearState();
    for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
        SIZE_T n = 0; Check(messages->GetMessage(i, nullptr, &n)); std::vector<uint8_t> storage(n);
        auto* message = reinterpret_cast<D3D11_MESSAGE*>(storage.data()); Check(messages->GetMessage(i, message, &n));
        if (message->Severity <= D3D11_MESSAGE_SEVERITY_WARNING) throw std::runtime_error(message->pDescription);
    }
    std::cout << "PASS " << checks << " checks, " << (hardware ? "hardware" : "WARP") << " debug\nArtifacts: " << root.string() << '\n';
    return 0;
} catch (const std::exception& e) { std::cerr << "FAIL " << e.what() << '\n'; return 1; }
