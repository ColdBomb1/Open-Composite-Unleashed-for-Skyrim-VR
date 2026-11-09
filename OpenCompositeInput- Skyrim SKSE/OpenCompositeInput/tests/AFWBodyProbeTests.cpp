// Standalone D3D11 WARP test: no Skyrim or SKSE runtime required.
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>
#include <algorithm>
#include <iostream>
namespace RE { struct NiAVObject { NiAVObject* parent{}; }; }
namespace SKSE::log {
template<class... T> void info(const char*, T&&...) {}
template<class... T> void warn(const char*, T&&...) {}
}
#include "../src/AFWBodyProbe.h"
using Microsoft::WRL::ComPtr;
static afw_probe::BodyProbe* observedProbe{};
static uintptr_t observedDepth{};
static unsigned observedCallbacks{};
static unsigned newObserverCallbacks{}, legacyCalls{};
static afw_probe::ObservedDraw lastObserved{};
using LegacyDrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
static LegacyDrawFn legacyDraw{};
static void Observe(ID3D11DeviceContext* ctx, const afw_probe::ObservedDraw& draw) {
    ++observedCallbacks;
    lastObserved = draw;
    observedProbe->AfterDraw(ctx, observedDepth, [&] { draw.Replay(ctx); });
}
static void STDMETHODCALLTYPE LegacyDraw(ID3D11DeviceContext* ctx, UINT count, UINT start) {
    ++legacyCalls;
    legacyDraw(ctx, count, start);
    if (afw_probe::drawObserverDepth == 0) {
        afw_probe::ObservedDraw draw;
        draw.kind = afw_probe::ObservedDraw::Kind::Vertices;
        draw.original = reinterpret_cast<uintptr_t>(legacyDraw); draw.count = count; draw.start = start;
        Observe(ctx, draw);
    }
}
static void ObserveNew(ID3D11DeviceContext* ctx, const afw_probe::ObservedDraw& draw) {
    ++newObserverCallbacks;
    Observe(ctx, draw);
}
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void HR(HRESULT value) { Check(SUCCEEDED(value), "D3D operation failed"); }
namespace afw_probe {
struct BodyProbeTestAccess {
    static void Arm(BodyProbe& probe) { probe.checked_ = probe.active_ = true; }
    static void RuntimeOnly(BodyProbe& probe) { probe.checked_ = true; probe.SetRuntimeEnabled(true); }
    static void FinishCapture(BodyProbe& probe) { probe.active_ = true; probe.sample_ = 3; }
    static void EnablePair(BodyProbe& probe) { probe.pairMode_ = true; }
    static ID3D11Texture2D* Mask(BodyProbe& probe) { return probe.mask_.Get(); }
    static bool Scoped(BodyProbe& probe) { return probe.scopedPlayer_; }
    static uint32_t Rejected(BodyProbe& probe) { return probe.rejected_; }
    static uint32_t Observed(BodyProbe& probe) { return probe.observedDraws_; }
    static uint32_t ScopedDraws(BodyProbe& probe) { return probe.playerDraws_; }
    static uint32_t NonMain(BodyProbe& probe) { return probe.nonMainDepth_; }
    static uint32_t NoIdentity(BodyProbe& probe) { return probe.noMainIdentity_; }
    static size_t Observations(BodyProbe& probe) { return probe.targetCount_; }
    static ID3D11Texture2D* PlayerDepth(BodyProbe& probe) { return probe.playerDepth_.Get(); }
    static ID3D11Texture2D* ReadOnlyMask(BodyProbe& probe) { return probe.readOnlyMask_.Get(); }
    static ID3D11Texture2D* ReadOnlyDepth(BodyProbe& probe) { return probe.readOnlyDepth_.Get(); }
    static uint32_t ReadOnlyDraws(BodyProbe& probe) { return probe.readOnlyDraws_; }
    static void ArmPair(BodyProbe& probe, const std::filesystem::path& directory) {
        probe.pairMode_ = true; probe.started_ = GetTickCount64() - 10001; probe.directory_ = directory;
    }
    static HRESULT PollPair(BodyProbe& probe, ID3D11DeviceContext* ctx) { return probe.pairs_.Poll(ctx); }
};
}
std::vector<unsigned char> Readback(ID3D11Device* device, ID3D11DeviceContext* ctx,
    ID3D11Texture2D* texture, unsigned bpp)
{
    D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc);
    desc.BindFlags = 0; desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging; HR(device->CreateTexture2D(&desc, nullptr, &staging));
    ctx->CopyResource(staging.Get(), texture);
    D3D11_MAPPED_SUBRESOURCE map{}; HR(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map));
    std::vector<unsigned char> data(desc.Width * desc.Height * bpp);
    for (UINT y = 0; y < desc.Height; ++y)
        memcpy(data.data() + y * desc.Width * bpp, static_cast<char*>(map.pData) + y * map.RowPitch, desc.Width * bpp);
    ctx->Unmap(staging.Get(), 0); return data;
}
int main(int argc, char** argv) try {
    ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> ctx;
    const bool hardware = argc > 1 && std::string(argv[1]) == "--hardware";
    HR(D3D11CreateDevice(nullptr, hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &device, nullptr, &ctx));
    const auto drawEntries = [&] {
        const auto* table = *reinterpret_cast<const uintptr_t* const*>(ctx.Get());
        return std::array<uintptr_t, 6>{table[12], table[13], table[20], table[21], table[39], table[40]};
    };
    const auto initialEntries = drawEntries();
    ComPtr<ID3D11Multithread> multithread;
    HR(ctx.As(&multithread));
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = 16; desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> color, depth;
    ComPtr<ID3D11RenderTargetView> rtv; ComPtr<ID3D11DepthStencilView> dsv;
    HR(device->CreateTexture2D(&desc, nullptr, &color));
    HR(device->CreateRenderTargetView(color.Get(), nullptr, &rtv));
    desc.Format = DXGI_FORMAT_D32_FLOAT; desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    HR(device->CreateTexture2D(&desc, nullptr, &depth));
    HR(device->CreateDepthStencilView(depth.Get(), nullptr, &dsv));
    const char shader[] =
        "float4 VS(uint id:SV_VertexID):SV_Position { float2 v[3]={float2(-1,-1),float2(-1,1),float2(1,-1)}; return float4(v[id],0.5,1); }"
        "float4 PS():SV_Target { return float4(0.2,0.4,0.8,1); }";
    ComPtr<ID3DBlob> vsb, psb, error;
    HR(D3DCompile(shader, sizeof(shader)-1, "test", nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vsb, &error));
    HR(D3DCompile(shader, sizeof(shader)-1, "test", nullptr, nullptr, "PS", "ps_5_0", 0, 0, &psb, &error));
    ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps;
    HR(device->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs));
    HR(device->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps));
    D3D11_RASTERIZER_DESC raster{}; raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE; raster.DepthClipEnable = TRUE;
    ComPtr<ID3D11RasterizerState> rs; HR(device->CreateRasterizerState(&raster, &rs));
    ctx->RSSetState(rs.Get());
    D3D11_VIEWPORT vp{0,0,16,16,0,1}; ctx->RSSetViewports(1, &vp);
    ctx->VSSetShader(vs.Get(), nullptr, 0); ctx->PSSetShader(ps.Get(), nullptr, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto* target = rtv.Get(); ctx->OMSetRenderTargets(1, &target, dsv.Get());
    const FLOAT clear[4]{}; ctx->ClearRenderTargetView(rtv.Get(), clear);
    ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
    ctx->Draw(3,0);
    auto beforeColor = Readback(device.Get(), ctx.Get(), color.Get(), 4);
    auto beforeDepth = Readback(device.Get(), ctx.Get(), depth.Get(), 4);
    const auto identity = reinterpret_cast<uintptr_t>(depth.Get());
    RE::NiAVObject first, third, child{&first}, npc;
    afw_probe::BodyProbe probe;
    using Access = afw_probe::BodyProbeTestAccess;
    Access::Arm(probe);
    Access::EnablePair(probe);
    probe.Begin(ctx.Get(), 1, true, 0, &first, &third);
    probe.Geometry(&child); Check(Access::Scoped(probe), "first-person ancestry not accepted");
    probe.AfterSetup(ctx.Get(), identity);
    Check(Access::Observations(probe) == 1, "setup target evidence missing");
    unsigned replayed = 0;
    const auto draw = [&]{ ++replayed; ctx->Draw(3,0); };
    probe.AfterDraw(ctx.Get(), identity, draw);
    Check(replayed == 1, "expected exactly one mask draw");
    auto mask = Readback(device.Get(), ctx.Get(), Access::Mask(probe), 1);
    unsigned covered = 0;
    for (unsigned p = 0; p < mask.size(); ++p) {
        float z; memcpy(&z, beforeDepth.data() + 4*p, 4);
        Check((mask[p] != 0) == (z == 0.5f), "mask differs from original triangle depth coverage");
        covered += mask[p] != 0;
    }
    Check(covered > 0 && covered < mask.size(), "fixture did not draw a silhouette");
    Check(beforeColor == Readback(device.Get(), ctx.Get(), color.Get(), 4), "probe modified scene color");
    Check(beforeDepth == Readback(device.Get(), ctx.Get(), depth.Get(), 4), "probe modified scene depth");
    ComPtr<ID3D11PixelShader> restoredPS; ctx->PSGetShader(&restoredPS, nullptr, nullptr);
    ComPtr<ID3D11RenderTargetView> restoredRT; ComPtr<ID3D11DepthStencilView> restoredDS;
    ctx->OMGetRenderTargets(1, &restoredRT, &restoredDS);
    Check(restoredPS.Get() == ps.Get() && restoredRT.Get() == rtv.Get() && restoredDS.Get() == dsv.Get(), "pipeline bindings not restored");
    probe.Geometry(&npc); probe.AfterDraw(ctx.Get(), identity, draw);
    Check(replayed == 1, "NPC was classified as player");
    Check(Access::Observed(probe) == 2 && Access::ScopedDraws(probe) == 1, "outside-scope draws not distinguished");
    child.parent = &npc; probe.Geometry(&child);
    Check(!Access::Scoped(probe), "cached geometry identity survived reparenting to NPC");
    child.parent = &third; probe.Geometry(&child);
    Check(Access::Scoped(probe), "third-person player ancestry not accepted");
    probe.EndScope(); probe.AfterDraw(ctx.Get(), identity, draw);
    Check(replayed == 1, "scope leaked after restore");
    probe.Begin(ctx.Get(), 2, true, 1, &first, &third);
    mask = Readback(device.Get(), ctx.Get(), Access::Mask(probe), 1);
    Check(std::all_of(mask.begin(), mask.end(), [](auto v){return v == 0;}), "previous frame mask was not cleared");
    probe.Geometry(&child);
    probe.AfterDraw(ctx.Get(), identity + 8, draw);
    Check(replayed == 1, "non-main depth was accepted");
    Check(Access::NonMain(probe) == 1, "non-main rejection not recorded");
    probe.AfterDraw(ctx.Get(), 0, draw);
    Check(Access::NoIdentity(probe) == 1 && replayed == 1, "missing identity not recorded/rejected");
    D3D11_DEPTH_STENCIL_DESC ds{}; ds.DepthEnable = FALSE;
    ComPtr<ID3D11DepthStencilState> noDepth; HR(device->CreateDepthStencilState(&ds, &noDepth));
    ctx->OMSetDepthStencilState(noDepth.Get(), 3);
    probe.AfterDraw(ctx.Get(), identity, draw);
    Check(replayed == 1 && Access::Rejected(probe) == 1, "non-depth-writing draw was accepted");
    ComPtr<ID3D11DepthStencilState> restoredState; UINT restoredRef;
    ctx->OMGetDepthStencilState(&restoredState, &restoredRef);
    Check(restoredState.Get() == noDepth.Get() && restoredRef == 3, "rejected draw changed depth state");

    // Depth-prepassed player color passes are diagnostic candidates, not merged
    // into the strict mask. Other no-write passes remain rejected.
    ds.DepthEnable = TRUE; ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    ComPtr<ID3D11DepthStencilState> readOnlyLess, readOnlyEqual;
    HR(device->CreateDepthStencilState(&ds, &readOnlyLess));
    ctx->OMSetDepthStencilState(readOnlyLess.Get(), 7);
    probe.AfterDraw(ctx.Get(), identity, draw);
    Check(replayed == 1 && Access::Rejected(probe) == 2, "no-write LESS_EQUAL accepted as candidate");
    ds.DepthFunc = D3D11_COMPARISON_EQUAL;
    HR(device->CreateDepthStencilState(&ds, &readOnlyEqual));
    ctx->OMSetDepthStencilState(readOnlyEqual.Get(), 7);
    for (float z : {0.25f, 0.75f}) {
        ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, z, 0);
        probe.AfterDraw(ctx.Get(), identity, draw);
        auto candidate = Readback(device.Get(), ctx.Get(), Access::ReadOnlyMask(probe), 1);
        Check(std::all_of(candidate.begin(), candidate.end(), [](auto v){return v == 0;}),
            "read-only candidate ignored EQUAL depth test");
    }
    ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
    ctx->OMSetDepthStencilState(nullptr, 0); ctx->Draw(3, 0);
    ctx->OMSetDepthStencilState(readOnlyEqual.Get(), 7);
    probe.AfterDraw(ctx.Get(), identity, draw);
    Check(Access::ReadOnlyDraws(probe) == 3, "read-only candidate draws not counted separately");
    auto candidateMask = Readback(device.Get(), ctx.Get(), Access::ReadOnlyMask(probe), 1);
    auto candidateDepth = Readback(device.Get(), ctx.Get(), Access::ReadOnlyDepth(probe), 4);
    for (size_t p = 0; p < candidateMask.size(); ++p) {
        float expected, actual;
        memcpy(&expected, beforeDepth.data() + 4*p, 4);
        memcpy(&actual, candidateDepth.data() + 4*p, 4);
        Check((candidateMask[p] != 0) == (expected == 0.5f) && actual == expected,
            "read-only candidate silhouette/depth mismatch");
    }
    Check(mask == Readback(device.Get(), ctx.Get(), Access::Mask(probe), 1), "candidate polluted strict mask");
    Check(beforeColor == Readback(device.Get(), ctx.Get(), color.Get(), 4), "candidate changed native color");
    Check(beforeDepth == Readback(device.Get(), ctx.Get(), depth.Get(), 4), "candidate changed native depth");
    ctx->OMGetDepthStencilState(&restoredState, &restoredRef);
    ctx->PSGetShader(&restoredPS, nullptr, nullptr);
    ctx->OMGetRenderTargets(1, &restoredRT, &restoredDS);
    Check(restoredState.Get() == readOnlyEqual.Get() && restoredRef == 7 && restoredPS.Get() == ps.Get() &&
        restoredRT.Get() == rtv.Get() && restoredDS.Get() == dsv.Get(), "candidate failed to restore native state");
    const auto beforeNpcCandidate = replayed;
    probe.Geometry(&npc); probe.AfterDraw(ctx.Get(), identity, draw);
    Check(replayed == beforeNpcCandidate, "NPC entered read-only candidate mask");

    // Exercise the real public-slot observer, not a direct AfterDraw call.
    // The runtime exchanges these tables when thread protection changes. An
    // inline hook of only the startup target cannot guarantee later coverage.
    ctx->OMSetDepthStencilState(nullptr, 0);
    probe.Begin(ctx.Get(), 3, true, 0, &first, &third);
    auto clearedCandidate = Readback(device.Get(), ctx.Get(), Access::ReadOnlyMask(probe), 1);
    Check(std::all_of(clearedCandidate.begin(), clearedCandidate.end(), [](auto v){return v == 0;}),
        "read-only mask survived frame clear");
    auto clearedCandidateDepth = Readback(device.Get(), ctx.Get(), Access::ReadOnlyDepth(probe), 4);
    for (size_t p = 0; p < clearedCandidate.size(); ++p) {
        float z; memcpy(&z, clearedCandidateDepth.data() + p*4, 4);
        Check(z == 1.0f, "read-only depth survived frame clear");
    }
    probe.Geometry(&child);
    observedProbe = &probe; observedDepth = identity;
    using Observer = afw_probe::DrawObserver;
    Check(MH_Initialize() == MH_OK, "could not initialize legacy hook fixture");
    void* legacyTarget = reinterpret_cast<void*>(drawEntries()[1]);
    Check(MH_CreateHook(legacyTarget, reinterpret_cast<void*>(&LegacyDraw), reinterpret_cast<void**>(&legacyDraw)) == MH_OK,
        "could not install pre-existing SKSE-like hook");
    Check(MH_EnableHook(legacyTarget) == MH_OK, "could not enable pre-existing hook");
    Check(Observer::Attach(ctx.Get(), ObserveNew), "could not attach live draw observer");
    ctx->Draw(3, 0);
    Check(observedCallbacks == 1 && Access::ScopedDraws(probe) == 1, "native draw was missed or replay recursively observed");
    multithread->SetMultithreadProtected(TRUE);
    const auto protectedEntries = drawEntries();
    Check(Observer::Attach(ctx.Get(), ObserveNew), "could not observe replacement runtime table");
    ctx->Draw(3, 0);
    Check(observedCallbacks == 2, "replacement runtime table draw was missed or duplicated");
    Check(Observer::TableCount() == 2, "fixture did not exercise a vtable switch");
    multithread->SetMultithreadProtected(FALSE);
    Check(Observer::Attach(ctx.Get(), ObserveNew), "original hooked table not recognized on return");

    const uint32_t indices[]{99, 0, 1, 2};
    D3D11_BUFFER_DESC ibDesc{}; ibDesc.ByteWidth = sizeof(indices); ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA ibInit{indices, 0, 0}; ComPtr<ID3D11Buffer> ib;
    HR(device->CreateBuffer(&ibDesc, &ibInit, &ib));
    ctx->IASetIndexBuffer(ib.Get(), DXGI_FORMAT_R32_UINT, 0);
    Check(Observer::Attach(ctx.Get(), ObserveNew), "could not observe IA-bound draw variant");
    ctx->DrawIndexed(3, 1, 0);
    Check(lastObserved.kind == afw_probe::ObservedDraw::Kind::Indexed && lastObserved.count == 3 && lastObserved.start == 1, "DrawIndexed arguments lost");
    ctx->DrawInstanced(3, 2, 0, 4);
    Check(lastObserved.kind == afw_probe::ObservedDraw::Kind::Instanced && lastObserved.instances == 2 && lastObserved.firstInstance == 4, "DrawInstanced arguments lost");
    ctx->DrawIndexedInstanced(3, 2, 1, 0, 4);
    Check(lastObserved.kind == afw_probe::ObservedDraw::Kind::IndexedInstanced && lastObserved.start == 1 && lastObserved.firstInstance == 4, "DrawIndexedInstanced arguments lost");
    const UINT indexedArgs[]{0, 3, 2, 1, 0, 4};
    const UINT vertexArgs[]{0, 3, 2, 0, 4};
    D3D11_BUFFER_DESC argDesc{}; argDesc.ByteWidth = sizeof(indexedArgs); argDesc.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
    D3D11_SUBRESOURCE_DATA indexedInit{indexedArgs, 0, 0}; ComPtr<ID3D11Buffer> indexedBuffer;
    HR(device->CreateBuffer(&argDesc, &indexedInit, &indexedBuffer));
    argDesc.ByteWidth = sizeof(vertexArgs);
    D3D11_SUBRESOURCE_DATA vertexInit{vertexArgs, 0, 0}; ComPtr<ID3D11Buffer> vertexBuffer;
    HR(device->CreateBuffer(&argDesc, &vertexInit, &vertexBuffer));
    ctx->DrawIndexedInstancedIndirect(indexedBuffer.Get(), 4);
    Check(lastObserved.kind == afw_probe::ObservedDraw::Kind::IndexedIndirect && lastObserved.arguments == indexedBuffer.Get() && lastObserved.offset == 4, "indexed indirect arguments lost");
    ctx->DrawInstancedIndirect(vertexBuffer.Get(), 4);
    Check(lastObserved.kind == afw_probe::ObservedDraw::Kind::Indirect && lastObserved.arguments == vertexBuffer.Get() && lastObserved.offset == 4, "indirect arguments lost");
    Check(observedCallbacks == 7 && Access::ScopedDraws(probe) == 7, "draw/replay callback count mismatch");
    Check(beforeColor == Readback(device.Get(), ctx.Get(), color.Get(), 4), "observer changed scene color");
    Check(beforeDepth == Readback(device.Get(), ctx.Get(), depth.Get(), 4), "observer changed scene depth");
    mask = Readback(device.Get(), ctx.Get(), Access::Mask(probe), 1);
    Check(std::count_if(mask.begin(), mask.end(), [](auto v){return v != 0;}) == covered, "observer changed silhouette coverage");
    const auto scopedBefore = Access::ScopedDraws(probe);
    probe.EndScope(); ctx->Draw(3, 0);
    Check(Access::ScopedDraws(probe) == scopedBefore, "observer scope leaked into a world draw");
    Observer::Detach();
    const auto newBefore = newObserverCallbacks;
    Check(drawEntries() == initialEntries, "original runtime table not restored");
    multithread->SetMultithreadProtected(TRUE);
    Check(drawEntries() == protectedEntries, "replacement runtime table not restored");
    ctx->Draw(3, 0); Check(newObserverCallbacks == newBefore, "detached observer still captures");
    multithread->SetMultithreadProtected(FALSE);
    const auto legacyBefore = legacyCalls;
    ctx->Draw(3, 0); Check(legacyCalls > legacyBefore, "detaching new observer disabled pre-existing hook");
    Check(MH_DisableHook(legacyTarget) == MH_OK, "could not disable legacy fixture hook");

    // Same-frame pairing: cropped native resources and the mask snapshot must
    // survive later scene writes and the next frame's mask clear unchanged.
    auto directory = std::filesystem::temp_directory_path() /
        ("OCUAFWBodyPairTests-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    std::filesystem::create_directories(directory);
    Access::ArmPair(probe, directory);
    probe.Geometry(&child);
    ctx->OMSetDepthStencilState(readOnlyEqual.Get(), 7);
    probe.AfterDraw(ctx.Get(), identity, draw);
    ctx->OMSetDepthStencilState(nullptr, 0);
    candidateMask = Readback(device.Get(), ctx.Get(), Access::ReadOnlyMask(probe), 1);
    candidateDepth = Readback(device.Get(), ctx.Get(), Access::ReadOnlyDepth(probe), 4);
    Check(candidateMask == mask, "paired candidate fixture missing expected coverage");
    auto bodyDepth = Readback(device.Get(), ctx.Get(), Access::PlayerDepth(probe), 4);
    for (size_t p = 0; p < mask.size(); ++p) {
        float z; memcpy(&z, bodyDepth.data() + p * 4, 4);
        Check(z == (mask[p] ? 0.5f : 1.0f), "player draw depth differs from its mask coverage");
    }
    // A later occluder should be visible as a depth disagreement in the bundle,
    // not erase the original player draw's coverage or overwrite player depth.
    auto nativeDepthBytes = beforeDepth;
    const size_t occluded = 15 * 16;
    Check(mask[occluded] != 0, "occluder fixture must intersect player coverage");
    const float closer = 0.25f; memcpy(nativeDepthBytes.data() + occluded * 4, &closer, 4);
    D3D11_TEXTURE2D_DESC nativeDesc{}; nativeDesc.Width = nativeDesc.Height = 16;
    nativeDesc.ArraySize = nativeDesc.MipLevels = nativeDesc.SampleDesc.Count = 1;
    nativeDesc.Format = DXGI_FORMAT_R32_FLOAT; nativeDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA nativeInit{nativeDepthBytes.data(), 64, 0};
    ComPtr<ID3D11Texture2D> nativeDepth;
    HR(device->CreateTexture2D(&nativeDesc, &nativeInit, &nativeDepth));
    afw_capture::NativeFrameV1 frame;
    frame.sequence = 3; frame.eye = 0; frame.color = color.Get(); frame.depth = nativeDepth.Get();
    frame.mainDepthIdentity = identity;
    frame.colorRect = frame.depthRect = {0, 0, 0, 8, 16, 1};
    frame.flags = afw_capture::ColorFlipV | afw_capture::OCJitterEnabled;
    frame.jitterX = 0.25f; frame.jitterY = -0.125f;
    auto bad = frame; bad.sequence = 2;
    Check(FAILED(probe.CaptureNative(ctx.Get(), bad)), "stale mask/submit sequence accepted");
    bad = frame; bad.eye = 1;
    Check(probe.CaptureNative(ctx.Get(), bad) == S_FALSE, "skipped-eye submit accepted");
    bad = frame; bad.mainDepthIdentity = 1;
    Check(FAILED(probe.CaptureNative(ctx.Get(), bad)), "different main depth identity accepted");
    bad = frame; bad.depthRect.left = 1;
    Check(FAILED(probe.CaptureNative(ctx.Get(), bad)), "misaligned mask region accepted");
    bad = frame; bad.colorRect.right = 17;
    Check(FAILED(probe.CaptureNative(ctx.Get(), bad)), "out-of-bounds color rectangle accepted");
    bad = frame; bad.depth = depth.Get();
    Check(FAILED(probe.CaptureNative(ctx.Get(), bad)), "unextracted depth-stencil accepted");
    bad = frame; bad.colorRect.right = 7;
    Check(FAILED(probe.CaptureNative(ctx.Get(), bad)), "unmatched color/depth resolutions accepted");
    bad = frame; bad.version = 2;
    Check(FAILED(probe.CaptureNative(ctx.Get(), bad)), "unknown packet version accepted");
    const auto originalPS = ps.Get();
    Check(probe.CaptureNative(ctx.Get(), frame) == S_OK, "valid pair did not queue");
    Check(probe.CaptureNative(ctx.Get(), frame) == S_FALSE, "duplicate queue while busy");
    ComPtr<ID3D11PixelShader> afterPairPS; ctx->PSGetShader(&afterPairPS, nullptr, nullptr);
    Check(afterPairPS.Get() == originalPS, "pair readback changed PS binding");
    Check(beforeColor == Readback(device.Get(), ctx.Get(), color.Get(), 4), "pair changed native color");
    const FLOAT laterColor[]{1, 0, 0, 1}; ctx->ClearRenderTargetView(rtv.Get(), laterColor);
    ComPtr<ID3D11RenderTargetView> clearMask;
    HR(device->CreateRenderTargetView(Access::Mask(probe), nullptr, &clearMask));
    ctx->ClearRenderTargetView(clearMask.Get(), clear);
    ComPtr<ID3D11RenderTargetView> clearCandidate;
    HR(device->CreateRenderTargetView(Access::ReadOnlyMask(probe), nullptr, &clearCandidate));
    ctx->ClearRenderTargetView(clearCandidate.Get(), clear);
    // Explicit flush is confined to this test harness, never used by the runtime writer.
    ctx->Flush();
    HRESULT completion = S_FALSE;
    const auto deadline = GetTickCount64() + 10000;
    while (completion == S_FALSE && GetTickCount64() < deadline) {
        completion = Access::PollPair(probe, ctx.Get()); if (completion == S_FALSE) Sleep(1);
    }
    Check(completion == S_OK, "paired readback/writer did not complete");
    const auto readFile = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary); Check(bool(in), "pair file missing");
        return std::vector<unsigned char>(std::istreambuf_iterator<char>(in), {});
    };
    const auto savedColor = readFile(directory / "sample-0-native-color.bin");
    const auto savedBodyDepth = readFile(directory / "sample-0-player-depth.f32");
    const auto savedDepth = readFile(directory / "sample-0-native-depth.f32");
    const auto savedMask = readFile(directory / "sample-0-mask.pgm");
    const auto savedCandidateMask = readFile(directory / "sample-0-readonly-mask.pgm");
    const auto savedCandidateDepth = readFile(directory / "sample-0-readonly-player-depth.f32");
    Check(savedColor.size() == 8 * 16 * 4 && savedDepth.size() == savedColor.size() &&
        savedBodyDepth.size() == savedColor.size(), "pair byte layout/length mismatch");
    const std::string pgmHeader = "P5\n8 16\n255\n";
    Check(savedMask.size() == pgmHeader.size() + 8 * 16, "mask PGM layout mismatch");
    Check(savedCandidateMask.size() == savedMask.size() && savedCandidateDepth.size() == savedBodyDepth.size(),
        "candidate file layout/length mismatch");
    for (size_t y = 0; y < 16; ++y) {
        Check(!memcmp(savedColor.data() + y * 32, beforeColor.data() + y * 64, 32), "native color snapshot/crop corrupted");
        Check(!memcmp(savedDepth.data() + y * 32, nativeDepthBytes.data() + y * 64, 32), "native depth snapshot/crop corrupted");
        Check(!memcmp(savedBodyDepth.data() + y * 32, bodyDepth.data() + y * 64, 32), "player depth snapshot/crop corrupted");
        Check(!memcmp(savedMask.data() + pgmHeader.size() + y * 8, mask.data() + y * 16, 8), "mask snapshot/crop corrupted");
        Check(!memcmp(savedCandidateMask.data() + pgmHeader.size() + y * 8, candidateMask.data() + y * 16, 8),
            "candidate mask snapshot/crop corrupted");
        Check(!memcmp(savedCandidateDepth.data() + y * 32, candidateDepth.data() + y * 64, 32),
            "candidate depth snapshot/crop corrupted");
    }
    const auto savedInfo = readFile(directory / "sample-0-pair.txt");
    const std::string info(savedInfo.begin(), savedInfo.end());
    Check(info.find("pair_complete=1") != std::string::npos && info.find("jitter=0.25,-0.125") != std::string::npos,
        "pair completion/phase metadata missing");
    Check(info.find("pair_revision=2") != std::string::npos && info.find("readonly_caveat=") != std::string::npos,
        "candidate provenance/caveat metadata missing");
    // Runtime-only lifecycle: no request file, writer or capture deadline.
    afw_probe::BodyProbe runtime;
    Access::RuntimeOnly(runtime);
    ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
    ctx->OMSetDepthStencilState(nullptr, 0); ctx->Draw(3,0);
    const auto runtimeColor = Readback(device.Get(), ctx.Get(), color.Get(), 4);
    afw_player::RequestV1 request;
    request.sequence = 100; request.eye = 0; request.mainDepthIdentity = identity;
    request.finalDepth = nativeDepth.Get(); request.rect = {0,0,0,8,16,1};
    afw_player::ResultV1 result;
    const auto noMask = [&](const afw_player::RequestV1& req, afw_player::Status status) {
        afw_player::ResultV1 rejected;
        const auto hr = runtime.Resolve(ctx.Get(), req, rejected);
        Check(hr != S_OK && !rejected.mask && rejected.status == status, "invalid runtime mask was usable");
    };
    noMask(request, afw_player::Status::Unavailable);
    runtime.Begin(ctx.Get(), 100, true, 0, &first, &third);
    runtime.Geometry(&npc); runtime.AfterSetup(ctx.Get(), identity);
    Check(runtime.Resolve(ctx.Get(), request, result) == S_OK &&
        afw_player::Usable(request, result) && result.status == afw_player::Status::ReadyEmpty,
        "healthy no-player frame not valid-empty");
    auto resolved = Readback(device.Get(), ctx.Get(), result.mask, 1); result.mask->Release(); result.mask = nullptr;
    for (size_t y = 0; y < 16; ++y) for (size_t x = 0; x < 8; ++x)
        Check(resolved[y*16+x] == 0, "first empty frame contained garbage");
    runtime.Geometry(&child); Check(!runtime.PlayerScope(), "submitted frame accepted late geometry");

    // Both eye crops, strict and read-only-only clothing. The final depth has a
    // deliberate late occluder at (0,15); it must remove coverage, not punch
    // arbitrary holes elsewhere. Copy into caller-owned cache before next clear.
    for (uint32_t eye = 0; eye < 2; ++eye) {
        request.sequence = 101 + eye; request.eye = eye;
        request.rect = {eye*8,0,0,(eye+1)*8,16,1};
        runtime.Begin(ctx.Get(), request.sequence, true, eye, &first, &third);
        runtime.Geometry(&child); runtime.AfterSetup(ctx.Get(), identity);
        ctx->OMSetDepthStencilState(eye ? readOnlyEqual.Get() : nullptr, 0);
        runtime.AfterDraw(ctx.Get(), identity, draw);
        ctx->OMSetDepthStencilState(nullptr, 0);
        auto wrong = request; --wrong.sequence; noMask(wrong, afw_player::Status::Unavailable);
        wrong = request; wrong.eye ^= 1; noMask(wrong, afw_player::Status::Unavailable);
        wrong = request; wrong.mainDepthIdentity += 8; noMask(wrong, afw_player::Status::Unavailable);
        wrong = request; wrong.version = 2; noMask(wrong, afw_player::Status::Unavailable);
        wrong = request; ++wrong.rect.left; noMask(wrong, afw_player::Status::Unavailable);
        wrong = request; wrong.finalDepth = depth.Get(); noMask(wrong, afw_player::Status::Unavailable);

        // Exercise non-null saved CS SRV/CB state (OM/PS must also be preserved).
        ComPtr<ID3D11ShaderResourceView> sentinelSRV;
        HR(device->CreateShaderResourceView(nativeDepth.Get(), nullptr, &sentinelSRV));
        auto* sentinel = sentinelSRV.Get(); ctx->CSSetShaderResources(2, 1, &sentinel);
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 16; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ComPtr<ID3D11Buffer> sentinelBuffer; HR(device->CreateBuffer(&bd, nullptr, &sentinelBuffer));
        auto* sentinelCB = sentinelBuffer.Get(); ctx->CSSetConstantBuffers(0, 1, &sentinelCB);
        result = {};
        Check(runtime.Resolve(ctx.Get(), request, result) == S_OK && afw_player::Usable(request,result) &&
            result.status == afw_player::Status::Ready, "valid runtime eye did not resolve");
        ComPtr<ID3D11ShaderResourceView> restoredSRV; ctx->CSGetShaderResources(2, 1, &restoredSRV);
        ComPtr<ID3D11Buffer> restoredCB; ctx->CSGetConstantBuffers(0, 1, &restoredCB);
        Check(restoredSRV.Get() == sentinel && restoredCB.Get() == sentinelCB, "resolve did not restore compute state");
        auto mismatched = result; mismatched.sequence--;
        Check(!afw_player::Usable(request,mismatched), "consumer accepted stale response");
        mismatched = result; mismatched.status = afw_player::Status::Partial;
        Check(!afw_player::Usable(request,mismatched), "consumer accepted partial response");
        resolved = Readback(device.Get(), ctx.Get(), result.mask, 1);
        for (size_t y = 0; y < 16; ++y) for (size_t x = eye*8; x < (eye+1)*8; ++x) {
            const size_t p = y*16+x;
            Check((resolved[p] != 0) == (mask[p] != 0 && p != occluded), "runtime resolve silhouette/late visibility wrong");
        }
        D3D11_TEXTURE2D_DESC cacheDesc{}; result.mask->GetDesc(&cacheDesc); cacheDesc.Width = 8;
        ComPtr<ID3D11Texture2D> cached; HR(device->CreateTexture2D(&cacheDesc,nullptr,&cached));
        ctx->CopySubresourceRegion(cached.Get(),0,0,0,0,result.mask,0,&request.rect);
        const auto cachedBefore = Readback(device.Get(),ctx.Get(),cached.Get(),1);
        result.mask->Release(); result.mask = nullptr;
        runtime.SetRuntimeEnabled(false); noMask(request, afw_player::Status::Unavailable);
        runtime.SetRuntimeEnabled(true);
        noMask(request, afw_player::Status::Unavailable); // cannot revive prior frame
        runtime.Begin(ctx.Get(), request.sequence, true, eye, &first, &third);
        runtime.Geometry(&npc); runtime.AfterSetup(ctx.Get(), identity);
        Check(runtime.Resolve(ctx.Get(),request,result) == S_OK && result.status == afw_player::Status::ReadyEmpty,
            "player disappearance reused coverage or became unavailable");
        resolved = Readback(device.Get(),ctx.Get(),result.mask,1); result.mask->Release(); result.mask = nullptr;
        for (size_t y = 0; y < 16; ++y) for (size_t x = eye*8; x < (eye+1)*8; ++x)
            Check(resolved[y*16+x] == 0, "empty transition retained old player");
        Check(cachedBefore == Readback(device.Get(),ctx.Get(),cached.Get(),1), "next mask resolve corrupted cached generation");
    }
    request.sequence = 104; request.eye = 0; request.rect = {0,0,0,8,16,1};
    runtime.Begin(ctx.Get(),104,true,0,&first,&third);
    runtime.Geometry(&child); runtime.AfterSetup(ctx.Get(),identity);
    ctx->OMSetDepthStencilState(noDepth.Get(),0);
    runtime.AfterDraw(ctx.Get(),identity,draw); ctx->OMSetDepthStencilState(nullptr,0);
    noMask(request,afw_player::Status::Partial);
    request.sequence = 105; runtime.Begin(ctx.Get(),105,true,0,nullptr,nullptr);
    runtime.AfterSetup(ctx.Get(),identity); noMask(request,afw_player::Status::Partial);
    request.sequence = 106; runtime.Begin(ctx.Get(),106,false,0,&first,&third);
    noMask(request,afw_player::Status::Unavailable);
    // Finishing the optional capture does not stop the runtime collector.
    Access::FinishCapture(runtime);
    request.sequence = 107; runtime.Begin(ctx.Get(),107,true,0,&first,&third);
    Check(runtime.Active() && runtime.WantsGeometry(), "capture completion stopped runtime");
    runtime.Geometry(&npc); runtime.AfterSetup(ctx.Get(),identity);
    Check(runtime.Resolve(ctx.Get(),request,result) == S_OK, "runtime failed after capture completion");
    result.mask->Release(); result.mask = nullptr;
    // Native-oracle/recovery rendering: both eyes were really drawn in one
    // sequence, despite the raster-skip control being false. Resolve each crop
    // after sealing without clearing the shared full-stereo observations.
    afw_player::FrameControlV1 control;
    control.sequence = 108; control.nativeEyeBits = 3;
    HR(runtime.FrameControl(control));
    Check(runtime.RuntimeEyesFor(108,0)==3 && runtime.RuntimeEyesFor(109,2)==2,
        "native control lost dual-eye declaration or leaked into another sequence");
    auto badControl=control; badControl.nativeEyeBits=4;
    Check(runtime.FrameControl(badControl)==E_INVALIDARG, "bad eye bits accepted");
    badControl=control; badControl.version=2;
    Check(runtime.FrameControl(badControl)==E_INVALIDARG, "unknown control version accepted");
    runtime.SetRuntimeEnabled(runtime.RuntimeEyesFor(108,0)!=0);
    runtime.Begin(ctx.Get(),108,true,0,&first,&third);
    runtime.Geometry(&child); runtime.AfterSetup(ctx.Get(),identity);
    runtime.AfterDraw(ctx.Get(),identity,draw);
    // Match ordinary Skyrim submission: right first, then left. Existing
    // single-eye/runtime cases above retain coverage of left-first resolution.
    for(uint32_t eye : {1u,0u}) {
        request.sequence=108; request.eye=eye; request.rect={eye*8,0,0,(eye+1)*8,16,1};
        Check(runtime.Resolve(ctx.Get(),request,result)==S_OK && afw_player::Usable(request,result),
            "dual-native resolve failed after first eye sealed the frame");
        resolved=Readback(device.Get(),ctx.Get(),result.mask,1);result.mask->Release();result.mask=nullptr;
        for(size_t y=0;y<16;++y)for(size_t x=eye*8;x<(eye+1)*8;++x){
            const size_t p=y*16+x;
            Check((resolved[p]!=0)==(mask[p]!=0 && p!=occluded), "dual-native crop did not match silhouette");
        }
    }
    control.sequence=109;control.nativeEyeBits=2;HR(runtime.FrameControl(control));
    runtime.Begin(ctx.Get(),109,true,1,&first,&third);
    runtime.Geometry(&npc);runtime.AfterSetup(ctx.Get(),identity);
    request.sequence=109;request.eye=0;request.rect={0,0,0,8,16,1};
    noMask(request,afw_player::Status::Unavailable);
    request.eye=1;request.rect={8,0,0,16,16,1};
    Check(runtime.Resolve(ctx.Get(),request,result)==S_OK && result.status==afw_player::Status::ReadyEmpty,
        "return to native-right-only reused dual-eye coverage");
    result.mask->Release();result.mask=nullptr;
    control.sequence=110;control.nativeEyeBits=0;HR(runtime.FrameControl(control));
    runtime.SetRuntimeEnabled(runtime.RuntimeEyesFor(110,3)!=0);
    Check(!runtime.Active(), "explicit disabled control did not stop runtime collection");
    std::cout << "PASS: explicit native-eye control, dual-native oracle, seal/crop, single-eye return, stale/version rejection\n";
    // V72: keep ancestry for original native material routing, but do not
    // produce discarded legacy mask planes. Populate them first to detect
    // unintended clears as well as unintended redraws on a warm transition.
    afw_probe::BodyProbe semantic;
    Access::RuntimeOnly(semantic);
    semantic.Begin(ctx.Get(),200,true,0,&first,&third);
    semantic.Geometry(&child); semantic.AfterSetup(ctx.Get(),identity);
    semantic.AfterDraw(ctx.Get(),identity,draw);
    const std::array<ID3D11Texture2D*,4> planes{Access::Mask(semantic),Access::PlayerDepth(semantic),
        Access::ReadOnlyMask(semantic),Access::ReadOnlyDepth(semantic)};
    std::array<std::vector<unsigned char>,4> planeBefore;
    for(unsigned i=0;i<4;++i)planeBefore[i]=Readback(device.Get(),ctx.Get(),planes[i],i%2?4:1);
    afw_player::MaskPolicyV1 policy;policy.sequence=201;policy.scopeOnly=1;
    HR(semantic.MaskPolicy(policy));
    auto badPolicy=policy;badPolicy.scopeOnly=2;
    Check(semantic.MaskPolicy(badPolicy)==E_INVALIDARG,"unknown mask policy accepted");
    badPolicy=policy;badPolicy.version=2;
    Check(semantic.MaskPolicy(badPolicy)==E_INVALIDARG,"unknown mask policy version accepted");
    badPolicy=policy;badPolicy.byteSize++;
    Check(semantic.MaskPolicy(badPolicy)==E_INVALIDARG,"bad policy size accepted");
    Check(semantic.ScopeOnlyFor(201)&&!semantic.ScopeOnlyFor(202),"mask lease leaked sequence");
    semantic.Begin(ctx.Get(),201,true,1,&first,&third);
    const auto beforeReplay=replayed;
    for(auto* root : {&first,&third}){
        child.parent=root;semantic.Geometry(&child);
        Check(semantic.PlayerScope(),"scope-only lost player ancestry needed by native material routing");
        semantic.AfterSetup(ctx.Get(),identity);semantic.AfterDraw(ctx.Get(),identity,draw);
    }
    semantic.Geometry(&npc);Check(!semantic.PlayerScope(),"scope-only matched NPC");
    semantic.AfterDraw(ctx.Get(),identity,draw);
    Check(replayed==beforeReplay,"scope-only performed obsolete mask replay");
    for(unsigned i=0;i<4;++i)
        Check(planeBefore[i]==Readback(device.Get(),ctx.Get(),planes[i],i%2?4:1),"scope-only cleared/wrote legacy plane");
    request.sequence=201;request.eye=1;request.rect={8,0,0,16,16,1};result={};
    Check(semantic.Resolve(ctx.Get(),request,result)==S_FALSE&&!result.mask,"scope-only exposed stale mask");
    // Changing policy mid-frame cannot revive those untouched planes.
    policy.scopeOnly=0;HR(semantic.MaskPolicy(policy));
    Check(semantic.Resolve(ctx.Get(),request,result)==S_FALSE&&!result.mask,"mid-frame policy revived stale coverage");
    // No grant next frame restores the full collector and clears all planes.
    semantic.Begin(ctx.Get(),202,true,0,&first,&third);semantic.Geometry(&npc);semantic.AfterSetup(ctx.Get(),identity);
    request.sequence=202;request.eye=0;request.rect={0,0,0,8,16,1};
    Check(semantic.Resolve(ctx.Get(),request,result)==S_OK&&result.status==afw_player::Status::ReadyEmpty,
        "scope-only exit failed to clear/restore collector");
    resolved=Readback(device.Get(),ctx.Get(),result.mask,1);result.mask->Release();result.mask=nullptr;
    for(size_t y=0;y<16;++y)for(size_t x=0;x<8;++x)Check(!resolved[y*16+x],"scope-only exit leaked old coverage");
    // Opt-in captures retain planes even if a backend has already granted the
    // scope-only optimization. A cold scope-only frame allocates no planes.
    afw_probe::BodyProbe cold;Access::RuntimeOnly(cold);policy.sequence=203;policy.scopeOnly=1;
    HR(cold.MaskPolicy(policy));cold.Begin(ctx.Get(),203,true,0,&first,&third);
    cold.Geometry(&child);cold.AfterSetup(ctx.Get(),identity);cold.AfterDraw(ctx.Get(),identity,draw);
    Check(cold.PlayerScope()&&!Access::Mask(cold)&&replayed==beforeReplay,"cold scope-only allocated/replayed or lost ancestry");
    Access::Arm(cold);policy.sequence=204;HR(cold.MaskPolicy(policy));
    cold.Begin(ctx.Get(),204,true,0,&first,&third);cold.Geometry(&child);cold.AfterSetup(ctx.Get(),identity);
    cold.AfterDraw(ctx.Get(),identity,draw);
    Check(replayed==beforeReplay+1&&Access::Mask(cold),"capture failed to override scope-only policy");
    cold.EndScope();Check(!cold.PlayerScope(),"scope-only/capture scope leaked");
    std::cout << "PASS: V72 scope-only live ancestry, zero replays/clears/allocation, stale resolve rejection, lease expiry, capture override\n";
    Check(runtimeColor == Readback(device.Get(),ctx.Get(),color.Get(),4), "runtime changed scene color");
    Check(beforeDepth == Readback(device.Get(),ctx.Get(),depth.Get(),4), "runtime changed scene depth");
    Check(nativeDepthBytes == Readback(device.Get(),ctx.Get(),nativeDepth.Get(),4), "resolve changed input final depth");
    ctx->PSGetShader(&restoredPS,nullptr,nullptr); ctx->OMGetRenderTargets(1,&restoredRT,&restoredDS);
    Check(restoredPS.Get()==ps.Get() && restoredRT.Get()==rtv.Get() && restoredDS.Get()==dsv.Get(),
        "runtime changed native PS/OM state");
    std::cout << "PASS: runtime-only lifetime, both eye crops, final-depth occluder, valid-empty, stale/partial rejection, toggle/menu transitions, cache snapshot, state restore\n";
    std::cout << "PASS: separate read-only EQUAL candidate mask/depth, rejection, equality visibility, state restore, frame clear, snapshot\n";
    std::cout << "PASS: same-frame/eye identity, dimensions, native mask/color/depth snapshots, crop, phase, async writer, late occluder evidence\n";
    std::cout << "Pair fixture: " << directory.string() << '\n';
    std::cout << "PASS: ancestry, no NPC leakage, exact silhouette, unchanged color/depth, bindings, frame clear, scope, unsupported draw rejection\n";
    std::cout << "PASS: six live draw entry points, runtime table/IA switch, existing hook coexistence, no replay recursion, detach\n";
    return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
