#include "AFWNativeLayerComposite.h"
#include <d3dcompiler.h>
#include <cstddef>

namespace afw_native_layer {
namespace {
constexpr char Shader[] = R"(
Texture2D<float4> baseColor : register(t0);
Texture2D<float> baseDepth : register(t1);
Texture2D<float2> baseMotion : register(t2);
Texture2D<uint> baseOwner : register(t3);
Texture2D<float4> playerColor : register(t4);
Texture2D<float> playerDepth : register(t5);
Texture2D<float2> playerMotion : register(t6);
Texture2D<uint> playerCoverage : register(t7);
RWTexture2D<float4> outColor : register(u0);
RWTexture2D<float> outDepth : register(u1);
RWTexture2D<float2> outMotion : register(u2);
RWTexture2D<uint> outOwner : register(u3);
RWTexture2D<uint> outDecision : register(u4);
cbuffer Params : register(b0) { uint width, height, emptyLayer, reserved; };
[numthreads(8,8,1)] void Main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= width || tid.y >= height) return;
    uint2 p = tid.xy;
    float4 color = baseColor[p];
    float depth = baseDepth[p];
    float2 motion = baseMotion[p];
    uint owner = baseOwner[p], decision = emptyLayer ? 4 : 0;
    if (!emptyLayer) {
        uint coverage = playerCoverage[p];
        if (coverage == 1) {
            float4 pc = playerColor[p];
            float pd = playerDepth[p];
            float2 pm = playerMotion[p];
            if (all(isfinite(pc)) && isfinite(pd) && pd >= 0 && pd <= 1 && all(isfinite(pm))) {
                color = pc; depth = pd; motion = pm; owner = 2; decision = 1;
            } else decision = 3;
        } else if (coverage != 0) decision = 2;
    }
    // One ownership decision for the complete tuple. No scatter, interpolation,
    // dilation, blending, historical-hand preservation or motion threshold.
    // Coverage must ALREADY include fresh current-target world occlusion. Base
    // warped depth is not a valid oracle for rejecting current native geometry.
    outColor[p] = color; outDepth[p] = depth; outMotion[p] = motion;
    outOwner[p] = owner; outDecision[p] = decision;
}
)";
static_assert(static_cast<uint32_t>(Owner::NativePlayer) == 2);
static_assert(static_cast<uint32_t>(Decision::Base) == 0 && static_cast<uint32_t>(Decision::NativePlayer) == 1 &&
    static_cast<uint32_t>(Decision::InvalidCoverage) == 2 && static_cast<uint32_t>(Decision::InvalidNativeTuple) == 3 &&
    static_cast<uint32_t>(Decision::EmptyLayer) == 4);

bool SameDevice(ID3D11DeviceChild* child, ID3D11Device* device) {
    Ptr<ID3D11Device> owner;
    if (!child) return false;
    child->GetDevice(&owner); return owner.Get() == device;
}
uint32_t Bytes(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R32G32_FLOAT: return 8;
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R16G16_FLOAT: case DXGI_FORMAT_R32_UINT: return 4;
    case DXGI_FORMAT_R8_UINT: return 1;
    default: return 0;
    }
}
bool FormatAllowed(size_t role, DXGI_FORMAT f) {
    if (role == 0) return f == DXGI_FORMAT_R32G32B32A32_FLOAT || f == DXGI_FORMAT_R16G16B16A16_FLOAT ||
        f == DXGI_FORMAT_R8G8B8A8_UNORM;
    if (role == 1) return f == DXGI_FORMAT_R32_FLOAT;
    if (role == 2) return f == DXGI_FORMAT_R32G32_FLOAT || f == DXGI_FORMAT_R16G16_FLOAT;
    return f == DXGI_FORMAT_R8_UINT || f == DXGI_FORMAT_R32_UINT;
}
bool Inspect(ID3D11ShaderResourceView* srv, ID3D11Device* device, const FrameKey& key,
    size_t role, DXGI_FORMAT& format) {
    if (!SameDevice(srv, device)) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC view{}; srv->GetDesc(&view);
    if (view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || view.Texture2D.MostDetailedMip ||
        view.Texture2D.MipLevels != 1 || !FormatAllowed(role, view.Format)) return false;
    Ptr<ID3D11Resource> resource; srv->GetResource(&resource);
    Ptr<ID3D11Texture2D> texture;
    if (FAILED(resource.As(&texture))) return false;
    D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc);
    if (desc.Width != key.width || desc.Height != key.height || desc.MipLevels != 1 ||
        desc.ArraySize != 1 || desc.SampleDesc.Count != 1 || desc.SampleDesc.Quality ||
        desc.Format != view.Format) return false;
    format = desc.Format; return true;
}
}

HRESULT Composite::Initialize(ID3D11Device* device) {
    device_.Reset(); deferred_.Reset(); shader_.Reset();
    if (!device || device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) return E_INVALIDARG;
    Ptr<ID3DBlob> code, error;
    HRESULT hr = D3DCompile(Shader, sizeof(Shader)-1, "AFWNativeLayerComposite", nullptr, nullptr,
        "Main", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_WARNINGS_ARE_ERRORS, 0, &code, &error);
    if (FAILED(hr)) return hr;
    hr = device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader_);
    if (FAILED(hr)) return hr;
    hr = device->CreateDeferredContext(0, &deferred_);
    if (FAILED(hr)) { shader_.Reset(); return hr; }
    device_ = device; return S_OK;
}

HRESULT Composite::Run(ID3D11DeviceContext* immediate, const FrameKey& key, const PlaneSet& base,
    const NativeLayer& layer, CompositeResult& result) {
    result = {};
    if (!device_ || !deferred_ || !shader_ || !SameDevice(immediate, device_.Get()) || immediate->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE ||
        Validate(key, layer.metadata) != Rejection::None) return E_INVALIDARG;
    const bool empty = layer.metadata.status == Status::ReadyEmpty;
    std::array<DXGI_FORMAT, 5> formats{};
    for (size_t i=0; i<4; ++i) {
        if (!Inspect(base.views[i], device_.Get(), key, i, formats[i])) return E_INVALIDARG;
        if (!empty) {
            DXGI_FORMAT f;
            if (!Inspect(layer.planes.views[i], device_.Get(), key, i, f) || (i<3 && f!=formats[i])) return E_INVALIDARG;
        }
    }
    formats[3] = formats[4] = DXGI_FORMAT_R32_UINT;
    uint64_t bytes = 0;
    for (auto f : formats) bytes += uint64_t(key.width)*key.height*Bytes(f);
    if (bytes > 512ull*1024*1024) return E_OUTOFMEMORY;

    CompositeResult next;
    std::array<Ptr<ID3D11UnorderedAccessView>, 5> uavs;
    for (size_t i=0; i<5; ++i) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=key.width; d.Height=key.height; d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=formats[i]; d.Usage=D3D11_USAGE_DEFAULT;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        HRESULT hr = device_->CreateTexture2D(&d, nullptr, &next.textures[i]);
        if (FAILED(hr)) return hr;
        hr = device_->CreateUnorderedAccessView(next.textures[i].Get(), nullptr, &uavs[i]);
        if (FAILED(hr)) return hr;
    }
    const uint32_t values[]{key.width, key.height, empty ? 1u : 0u, 0};
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth=sizeof(values); bd.Usage=D3D11_USAGE_IMMUTABLE;
    bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{values,0,0}; Ptr<ID3D11Buffer> cb;
    HRESULT hr = device_->CreateBuffer(&bd, &initial, &cb);
    if (FAILED(hr)) return hr;
    ID3D11ShaderResourceView* srvs[8]{};
    for (size_t i=0; i<4; ++i) { srvs[i]=base.views[i]; srvs[i+4]=empty ? base.views[i] : layer.planes.views[i]; }
    ID3D11UnorderedAccessView* raw[5]{};
    for (size_t i=0; i<5; ++i) raw[i]=uavs[i].Get();
    auto* buffer=cb.Get();
    deferred_->SetPredication(nullptr, FALSE);
    deferred_->CSSetShader(shader_.Get(), nullptr, 0);
    deferred_->CSSetShaderResources(0,8,srvs);
    deferred_->CSSetUnorderedAccessViews(0,5,raw,nullptr);
    deferred_->CSSetConstantBuffers(0,1,&buffer);
    deferred_->Dispatch((key.width+7)/8,(key.height+7)/8,1);
    Ptr<ID3D11CommandList> commands;
    hr = deferred_->FinishCommandList(FALSE, &commands);
    if (FAILED(hr)) {
        // ClearState alone appends commands; it does not discard a failed
        // recording. Require reinitialization rather than replay stale work.
        deferred_.Reset(); shader_.Reset(); device_.Reset(); return hr;
    }
    // Disable the immediate predicate around command-list execution as well.
    // On hardware, a false caller predicate suppressed the entire list even
    // with SetPredication(nullptr) recorded inside it; WARP did not reproduce
    // that failure. Restore the caller's exact predicate/value afterwards.
    Ptr<ID3D11Predicate> predicate; BOOL predicateValue=FALSE;
    immediate->GetPredication(&predicate, &predicateValue);
    immediate->SetPredication(nullptr, FALSE);
    // Private outputs + a self-contained command list. The caller's graphics
    // and compute bindings are restored by D3D11. No Flush/Map/wait.
    // This scaffolding is for correctness; allocation/command-list overhead
    // needs benchmarking and bounded pooling before any live integration.
    immediate->ExecuteCommandList(commands.Get(), TRUE);
    immediate->SetPredication(predicate.Get(), predicateValue);
    hr = device_->GetDeviceRemovedReason();
    if (FAILED(hr)) return hr;
    next.key=key; next.queued=true; result=std::move(next); return S_OK;
}
}
