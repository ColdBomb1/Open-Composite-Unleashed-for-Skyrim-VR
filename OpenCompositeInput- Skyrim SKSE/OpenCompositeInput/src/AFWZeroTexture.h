#pragma once
#include "AFWImageComparison.h"

namespace afw_compact_resources {
// Keep the inactive half of private atlases defined without uploading a
// native-size CPU zero array. Depth/copy bridges keep their exact bindings.
class ZeroTexture {
    uint64_t gpuImages_=0,gpuBytes_=0,cpuImages_=0,cpuBytes_=0;
    uint64_t depthImages_=0,depthBridgeImages_=0,depthBridgeBytes_=0,overwriteImages_=0,overwriteBytes_=0;
    uint64_t peakScratchBytes_=0;
public:
    static DXGI_FORMAT ColorView(DXGI_FORMAT f){
        switch(f){
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R32G32B32A32_FLOAT:case DXGI_FORMAT_R32G32_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R16G16B16A16_UNORM:
        case DXGI_FORMAT_R10G10B10A2_UNORM:case DXGI_FORMAT_R11G11B10_FLOAT:
        case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R32_FLOAT:
        case DXGI_FORMAT_R16_FLOAT:case DXGI_FORMAT_R16_UNORM:
        case DXGI_FORMAT_R8G8_UNORM:case DXGI_FORMAT_R8_UNORM:return f;
        default:return DXGI_FORMAT_UNKNOWN;
        }
    }
    static DXGI_FORMAT DepthView(DXGI_FORMAT f){
        switch(f){
        case DXGI_FORMAT_R24G8_TYPELESS:return DXGI_FORMAT_D24_UNORM_S8_UINT;
        case DXGI_FORMAT_R32_TYPELESS:return DXGI_FORMAT_D32_FLOAT;
        case DXGI_FORMAT_R16_TYPELESS:return DXGI_FORMAT_D16_UNORM;
        default:return DXGI_FORMAT_UNKNOWN;
        }
    }
    void Reset(){gpuImages_=gpuBytes_=cpuImages_=cpuBytes_=0;depthImages_=depthBridgeImages_=depthBridgeBytes_=overwriteImages_=overwriteBytes_=peakScratchBytes_=0;}
    afw_native_mirror::ImageComparison::JSON Report()const{
        return {{"gpuImages",gpuImages_},{"gpuBytes",gpuBytes_},{"cpuImages",cpuImages_},{"cpuBytes",cpuBytes_},
            {"depthGpuImages",depthImages_},{"depthBridgeImages",depthBridgeImages_},{"depthBridgeBytes",depthBridgeBytes_},
            {"fullyOverwrittenImages",overwriteImages_},{"fullyOverwrittenBytes",overwriteBytes_},
            {"peakScratchBytes",peakScratchBytes_},
            {"policy","private_color_and_depth_gpu_zero_with_cpu_fallback"}};
    }
    // fullyOverwritten is admitted only for an immediate full-resource copy
    // or clear before use. A predicate can suppress that write, so it retains
    // the original zero initialization instead of exposing undefined pixels.
    HRESULT Create(ID3D11DeviceContext* c,const D3D11_TEXTURE2D_DESC& requested,bool zero,
                   Microsoft::WRL::ComPtr<ID3D11Texture2D>& target,bool fullyOverwritten=false,uint64_t scratchBudget=UINT64_MAX){
        if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return E_INVALIDARG;
        const UINT pixelBytes=afw_native_mirror::ImageComparison::Bytes(requested.Format);
        if(!pixelBytes||!requested.Width||!requested.Height||requested.MipLevels!=1||requested.ArraySize!=1||
            requested.SampleDesc.Count!=1||requested.SampleDesc.Quality||requested.Usage!=D3D11_USAGE_DEFAULT||
            requested.CPUAccessFlags||requested.MiscFlags)return E_INVALIDARG;
        Microsoft::WRL::ComPtr<ID3D11Device> device;c->GetDevice(&device);
        if(!zero)return device->CreateTexture2D(&requested,nullptr,&target);
        const auto bytes=uint64_t(requested.Width)*requested.Height*pixelBytes;
        const auto format=ColorView(requested.Format);
        Microsoft::WRL::ComPtr<ID3D11Predicate> predicate;BOOL predicateValue=FALSE;c->GetPredication(&predicate,&predicateValue);
        if(fullyOverwritten&&!predicate){
            const auto hr=device->CreateTexture2D(&requested,nullptr,&target);
            if(SUCCEEDED(hr)){++overwriteImages_;overwriteBytes_+=bytes;}return hr;
        }
        const auto depthFormat=DepthView(requested.Format);
        if(!predicate&&depthFormat!=DXGI_FORMAT_UNKNOWN&&
            !(requested.BindFlags&~UINT(D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL))){
            // A copy bridge must stay unbound (or SRV-only) so a later partial
            // copy of owned depth is legal. Clear a separate compatible depth
            // image, then copy its full depth+stencil storage into that bridge.
            const bool bridge=!(requested.BindFlags&D3D11_BIND_DEPTH_STENCIL);
            auto desc=requested;if(bridge)desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> image,destination;
            Microsoft::WRL::ComPtr<ID3D11DepthStencilView> view;
            D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=depthFormat;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
            if((!bridge||bytes<=scratchBudget)&&SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&image))&&
                SUCCEEDED(device->CreateDepthStencilView(image.Get(),&vd,&view))&&
                (!bridge||SUCCEEDED(device->CreateTexture2D(&requested,nullptr,&destination)))){
                c->ClearDepthStencilView(view.Get(),D3D11_CLEAR_DEPTH|(depthFormat==DXGI_FORMAT_D24_UNORM_S8_UINT?D3D11_CLEAR_STENCIL:0),0.0f,0);
                if(bridge){c->CopyResource(destination.Get(),image.Get());++depthBridgeImages_;depthBridgeBytes_+=bytes;
                    peakScratchBytes_=(std::max)(peakScratchBytes_,bytes);target=std::move(destination);}
                else target=std::move(image);
                ++gpuImages_;gpuBytes_+=bytes;++depthImages_;return S_OK;
            }
        }
        UINT support=0;
        // Clear calls are predicated. Preserve the caller's predicate and use
        // the original CPU initialization if it could suppress the clear.
        if(!predicate&&format!=DXGI_FORMAT_UNKNOWN&&!(requested.BindFlags&D3D11_BIND_DEPTH_STENCIL)&&
            SUCCEEDED(device->CheckFormatSupport(format,&support))&&(support&D3D11_FORMAT_SUPPORT_RENDER_TARGET)){
            auto desc=requested;desc.BindFlags|=D3D11_BIND_RENDER_TARGET;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> image;
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
            D3D11_RENDER_TARGET_VIEW_DESC vd{};vd.Format=format;vd.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
            if(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&image))&&
                SUCCEEDED(device->CreateRenderTargetView(image.Get(),&vd,&view))){
                const float zeros[4]{};c->ClearRenderTargetView(view.Get(),zeros);
                target=std::move(image);++gpuImages_;gpuBytes_+=bytes;return S_OK;
            }
        }
        // Unsupported formats and predicated writes keep CPU initialization.
        if(bytes>SIZE_MAX||uint64_t(requested.Width)*pixelBytes>UINT_MAX)return E_INVALIDARG;
        std::vector<uint8_t> initial(size_t(bytes),0);
        D3D11_SUBRESOURCE_DATA data{initial.data(),requested.Width*pixelBytes,0};
        const auto hr=device->CreateTexture2D(&requested,&data,&target);
        if(SUCCEEDED(hr)){++cpuImages_;cpuBytes_+=bytes;}return hr;
    }
};
}
