#pragma once
#include <array>
#include <wrl/client.h>
#include <d3dcompiler.h>
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWPlayerMaskContract.h"

namespace afw_probe {
// Depth-validated union of independently recorded opaque and prepassed player
// coverage. No dilation, interpolation, world-distance cutoffs or readback.
class PlayerMaskResolve {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
public:
    HRESULT Run(ID3D11DeviceContext* ctx, const afw_player::RequestV1& req,
        const std::array<ID3D11Texture2D*, 4>& coverage, ID3D11Texture2D** output) {
        *output = nullptr;
        Ptr<ID3D11Device> device; ctx->GetDevice(&device);
        D3D11_TEXTURE2D_DESC desc{}; req.finalDepth->GetDesc(&desc);
        if (!shader_) {
            static const char source[] = R"(
Texture2D<uint> strictMask : register(t0);
Texture2D<float> strictZ : register(t1);
Texture2D<uint> prepassedMask : register(t2);
Texture2D<float> prepassedZ : register(t3);
Texture2D<float> finalZ : register(t4);
RWTexture2D<uint> result : register(u0);
cbuffer Bounds : register(b0) { uint2 origin; uint2 extent; };
bool visible(float p, float z) {
    // Two float ULPs near far-Z bound R24 quantization + float conversion.
    // Reject nonfinite/clear depth. This is device-depth precision, NOT a
    // metre-scale tolerance (and not the loose 1e-6 capture audit tolerance).
    return p >= 0 && p < 1 && z >= 0 && z < 1 && abs(p-z) <= 1.1920928955078125e-7;
}
[numthreads(8,8,1)] void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= extent)) return;
    uint2 p = origin + id.xy;
    float z = finalZ[p];
    result[p] = ((strictMask[p] != 0 && visible(strictZ[p],z)) ||
        (prepassedMask[p] != 0 && visible(prepassedZ[p],z))) ? 255u : 0u;
})";
            Ptr<ID3DBlob> blob, error;
            HRESULT hr = D3DCompile(source, sizeof(source)-1, "AFWPlayerMaskResolveV1", nullptr, nullptr,
                "main", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &blob, &error);
            if (FAILED(hr)) return hr;
            hr = device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &shader_);
            if (FAILED(hr)) return hr;
        }
        if (!constants_) {
            D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 16; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            HRESULT hr = device->CreateBuffer(&bd, nullptr, &constants_); if (FAILED(hr)) return hr;
        }
        if (!output_ || width_ != desc.Width || height_ != desc.Height) {
            output_.Reset(); outputView_.Reset();
            D3D11_TEXTURE2D_DESC od{};
            od.Width = desc.Width; od.Height = desc.Height;
            od.ArraySize = od.MipLevels = od.SampleDesc.Count = 1;
            od.Format = DXGI_FORMAT_R8_UINT;
            od.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
            HRESULT hr = device->CreateTexture2D(&od, nullptr, &output_); if (FAILED(hr)) return hr;
            hr = device->CreateUnorderedAccessView(output_.Get(), nullptr, &outputView_);
            if (FAILED(hr)) { output_.Reset(); return hr; }
            width_ = desc.Width; height_ = desc.Height;
        }
        ID3D11Texture2D* textures[]{coverage[0],coverage[1],coverage[2],coverage[3],req.finalDepth};
        for (unsigned i = 0; i < 5; ++i) {
            if (textures_[i].Get() != textures[i] || !views_[i]) {
                views_[i].Reset(); textures_[i] = textures[i];
                HRESULT hr = device->CreateShaderResourceView(textures[i], nullptr, &views_[i]);
                if (FAILED(hr)) return hr;
            }
        }
        // Only CS state is changed. All input planes are detached RTVs, and
        // finalDepth is OC's extraction copy, never the currently bound DSV.
        Ptr<ID3D11ComputeShader> savedShader;
        ID3D11ClassInstance* classes[256]{}; UINT classCount = 256;
        ctx->CSGetShader(&savedShader, classes, &classCount);
        ID3D11ShaderResourceView* savedViews[5]{};
        ctx->CSGetShaderResources(0, 5, savedViews);
        Ptr<ID3D11UnorderedAccessView> savedUav; ctx->CSGetUnorderedAccessViews(0, 1, &savedUav);
        Ptr<ID3D11Buffer> savedBuffer; ctx->CSGetConstantBuffers(0, 1, &savedBuffer);
        const UINT bounds[]{req.rect.left,req.rect.top,req.rect.right-req.rect.left,req.rect.bottom-req.rect.top};
        ctx->UpdateSubresource(constants_.Get(), 0, nullptr, bounds, 0, 0);
        ID3D11ShaderResourceView* inputs[]{views_[0].Get(),views_[1].Get(),views_[2].Get(),views_[3].Get(),views_[4].Get()};
        auto* buffer = constants_.Get(); auto* uav = outputView_.Get();
        ctx->CSSetShader(shader_.Get(), nullptr, 0);
        ctx->CSSetConstantBuffers(0, 1, &buffer);
        ctx->CSSetShaderResources(0, 5, inputs);
        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        ctx->Dispatch((bounds[2]+7)/8, (bounds[3]+7)/8, 1);
        ID3D11UnorderedAccessView* nullUav = nullptr;
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
        ctx->CSSetShaderResources(0, 5, savedViews);
        uav = savedUav.Get(); ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        buffer = savedBuffer.Get(); ctx->CSSetConstantBuffers(0, 1, &buffer);
        ctx->CSSetShader(savedShader.Get(), classes, classCount);
        for (auto* view : savedViews) if (view) view->Release();
        for (UINT i = 0; i < classCount; ++i) if (classes[i]) classes[i]->Release();
        *output = output_.Get(); (*output)->AddRef();
        return S_OK;
    }
private:
    Ptr<ID3D11ComputeShader> shader_;
    Ptr<ID3D11Buffer> constants_;
    Ptr<ID3D11Texture2D> output_;
    Ptr<ID3D11UnorderedAccessView> outputView_;
    std::array<Ptr<ID3D11Texture2D>,5> textures_;
    std::array<Ptr<ID3D11ShaderResourceView>,5> views_;
    UINT width_{}, height_{};
};
} // namespace afw_probe
