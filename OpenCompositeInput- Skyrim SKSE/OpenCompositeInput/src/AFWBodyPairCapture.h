#pragma once
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWBodyCaptureContract.h"
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>
#include <vector>
#include <wrl/client.h>

namespace afw_probe {
// One in-flight GPU readback OR CPU writer. No waits/flushes in runtime Poll.
// Raw values are saved unchanged; preview conversion is an offline operation.
class BodyPairCapture {
    using MicrosoftComPtr = Microsoft::WRL::ComPtr<ID3D11Texture2D>;
    struct Plane {
        MicrosoftComPtr staging;
        UINT width{}, height{}, bpp{}, format{};
        std::vector<unsigned char> bytes;
    };
    struct Data {
        std::array<Plane, 6> planes;
        std::filesystem::path stem;
        std::string metadata;
    };
public:
    bool Busy() const { return pending_ || writer_.valid(); }
    // Returns S_OK when a bundle finishes, S_FALSE while idle/pending, error on failure.
    HRESULT Poll(ID3D11DeviceContext* ctx) {
        if (writer_.valid()) {
            if (writer_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return S_FALSE;
            try { return writer_.get() ? S_OK : E_FAIL; } catch (...) { return E_FAIL; }
        }
        if (!pending_) return S_FALSE;
        HRESULT hr = ctx->GetData(ready_.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr == S_FALSE) return S_FALSE;
        if (FAILED(hr)) { ResetPending(); return hr; }
        // Map all first: if even one is still drawing, leave the entire bundle pending.
        std::array<D3D11_MAPPED_SUBRESOURCE, 6> maps{};
        size_t mapped = 0;
        for (; mapped != maps.size(); ++mapped) {
            hr = ctx->Map(data_.planes[mapped].staging.Get(), 0, D3D11_MAP_READ,
                D3D11_MAP_FLAG_DO_NOT_WAIT, &maps[mapped]);
            if (FAILED(hr)) break;
        }
        if (mapped != maps.size()) {
            for (size_t i = 0; i < mapped; ++i) ctx->Unmap(data_.planes[i].staging.Get(), 0);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return S_FALSE;
            ResetPending(); return hr;
        }
        // Byte storage was allocated before any Map, so copying cannot throw and
        // leave a staging texture mapped. Strip driver row pitch only.
        for (size_t i = 0; i < maps.size(); ++i) {
            auto& plane = data_.planes[i];
            const size_t rowBytes = size_t(plane.width) * plane.bpp;
            for (UINT y = 0; y < plane.height; ++y)
                memcpy(plane.bytes.data() + y * rowBytes,
                    static_cast<const char*>(maps[i].pData) + y * maps[i].RowPitch, rowBytes);
            ctx->Unmap(plane.staging.Get(), 0);
            plane.staging.Reset();
        }
        pending_ = false; ready_.Reset();
        try { writer_ = std::async(std::launch::async, [data = std::move(data_)]() {
            const char* suffix[]{"-mask.pgm", "-player-depth.f32", "-native-color.bin", "-native-depth.f32",
                "-readonly-mask.pgm", "-readonly-player-depth.f32"};
            for (size_t i = 0; i < data.planes.size(); ++i) {
                const auto& plane = data.planes[i];
                std::ofstream file(data.stem.string() + suffix[i], std::ios::binary);
                if (i == 0 || i == 4) file << "P5\n" << plane.width << ' ' << plane.height << "\n255\n";
                file.write(reinterpret_cast<const char*>(plane.bytes.data()), plane.bytes.size());
                file.close(); if (!file) return false;
            }
            // This file is the completion marker. Partial bundles never get it.
            std::ofstream info(data.stem.string() + "-pair.txt");
            info << data.metadata << "pair_complete=1\n";
            info.close(); return bool(info);
        }); } catch (...) { data_ = {}; return E_OUTOFMEMORY; }
        return S_FALSE;
    }

    HRESULT Queue(ID3D11DeviceContext* ctx, ID3D11Texture2D* mask, ID3D11Texture2D* playerDepth,
        ID3D11Texture2D* readOnlyMask, ID3D11Texture2D* readOnlyDepth,
        const afw_capture::NativeFrameV1& frame, const std::filesystem::path& stem,
        const std::string& metadata) {
        if (Busy()) return S_FALSE;
        if (!ctx || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE ||
            frame.version != 1 || frame.byteSize != sizeof(frame) || frame.eye > 1) return E_INVALIDARG;
        Microsoft::WRL::ComPtr<ID3D11Device> device; ctx->GetDevice(&device);
        ID3D11Texture2D* sources[]{mask, playerDepth, frame.color, frame.depth, readOnlyMask, readOnlyDepth};
        D3D11_BOX boxes[]{frame.depthRect, frame.depthRect, frame.colorRect, frame.depthRect,
            frame.depthRect, frame.depthRect};
        Data next{}; next.stem = stem;
        std::ostringstream info; info << metadata;
        uint64_t totalBytes = 0;
        for (size_t i = 0; i < next.planes.size(); ++i) {
            if (!sources[i]) return E_INVALIDARG;
            Microsoft::WRL::ComPtr<ID3D11Device> owner; sources[i]->GetDevice(&owner);
            if (owner.Get() != device.Get()) return E_INVALIDARG;
            D3D11_TEXTURE2D_DESC desc{}; sources[i]->GetDesc(&desc);
            const auto box = boxes[i];
            if (desc.ArraySize != 1 || desc.MipLevels != 1 || desc.SampleDesc.Count != 1 ||
                box.front != 0 || box.back != 1 || box.left >= box.right || box.top >= box.bottom ||
                box.right > desc.Width || box.bottom > desc.Height) return E_INVALIDARG;
            const bool maskPlane = i == 0 || i == 4;
            if ((maskPlane && desc.Format != DXGI_FORMAT_R8_UINT) ||
                ((!maskPlane && i != 2) && desc.Format != DXGI_FORMAT_R32_FLOAT)) return E_INVALIDARG;
            UINT bpp = maskPlane ? 1 : 4;
            if (i == 2) {
                switch (desc.Format) {
                case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
                case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM:
                case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
                case DXGI_FORMAT_R10G10B10A2_UNORM: break;
                case DXGI_FORMAT_R16G16B16A16_FLOAT: bpp = 8; break;
                default: return E_INVALIDARG;
                }
            }
            auto& plane = next.planes[i];
            plane.width = box.right - box.left; plane.height = box.bottom - box.top;
            plane.bpp = bpp; plane.format = desc.Format;
            if (i && (plane.width != next.planes[0].width || plane.height != next.planes[0].height))
                return E_INVALIDARG; // No implicit scale/crop alignment assumptions.
            totalBytes += uint64_t(plane.width) * plane.height * bpp;
            if (totalBytes > 256ull * 1024 * 1024) return E_OUTOFMEMORY;
            info << "plane" << i << "_source=" << desc.Width << ',' << desc.Height << ',' << desc.Format
                << "\nplane" << i << "_rect=" << box.left << ',' << box.top << ',' << box.right << ',' << box.bottom
                << "\nplane" << i << "_bpp=" << bpp << '\n';
            desc.Width = plane.width; desc.Height = plane.height;
            desc.BindFlags = desc.MiscFlags = 0; desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            HRESULT hr = device->CreateTexture2D(&desc, nullptr, &plane.staging);
            if (FAILED(hr)) return hr;
            plane.bytes.resize(size_t(plane.width) * plane.height * bpp);
        }
        info << "pair_revision=2\nsequence=" << frame.sequence << "\nrender_eye=" << frame.eye
            << "\npair_width=" << next.planes[0].width << "\npair_height=" << next.planes[0].height
            << "\nmain_depth_identity=" << frame.mainDepthIdentity << "\nflags=" << frame.flags
            << "\ncolor_space=" << frame.colorSpace << "\njitter=" << frame.jitterX << ',' << frame.jitterY
            << "\nview_projection=";
        info.precision(9);
        for (size_t i = 0; i < 16; ++i) info << (i ? "," : "") << frame.viewProjection[i];
        info << "\nreference_stage=submitted_color_and_main_depth_before_afw_cache\n"
             << "visibility=player_draw_coverage_not_final_visible_ownership\n"
             << "readonly_candidate=live_player_main_depth_enabled_write_zero_equal_only\n"
             << "readonly_caveat=original_pixel_shader_discard_alpha_and_stencil_not_reproduced\n";
        next.metadata = info.str();
        D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0};
        HRESULT hr = device->CreateQuery(&query, &ready_); if (FAILED(hr)) return hr;
        for (size_t i = 0; i < next.planes.size(); ++i)
            ctx->CopySubresourceRegion(next.planes[i].staging.Get(), 0, 0, 0, 0, sources[i], 0, &boxes[i]);
        ctx->End(ready_.Get()); data_ = std::move(next); pending_ = true;
        return S_OK;
    }
private:
    void ResetPending() { pending_ = false; data_ = {}; ready_.Reset(); }
    bool pending_ = false;
    Data data_;
    Microsoft::WRL::ComPtr<ID3D11Query> ready_;
    std::future<bool> writer_;
};
} // namespace afw_probe
