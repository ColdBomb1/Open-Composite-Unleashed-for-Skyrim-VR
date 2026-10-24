// Real-NGX smoke/regression test of DlssUpscaler.cpp, not a replacement algorithm.
// Place nvngx_dlss.dll beside this executable before running; needs NVIDIA DLSS.
#include "DlssTestSupport.h"
#include "../OpenOVR/Compositor/DlssUpscaler.h"
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>
using Microsoft::WRL::ComPtr;

static void Require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}
static void Check(HRESULT hr) { Require(SUCCEEDED(hr), "D3D11 operation failed"); }

static ComPtr<ID3D11Texture2D> Texture(ID3D11Device* dev, uint32_t w, uint32_t h,
    DXGI_FORMAT format, const void* data, uint32_t stride)
{
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width=w; desc.Height=h; desc.MipLevels=1; desc.ArraySize=1;
    desc.Format=format; desc.SampleDesc.Count=1; desc.Usage=D3D11_USAGE_DEFAULT;
    desc.BindFlags = format == DXGI_FORMAT_D32_FLOAT
        ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initial = {data, stride, 0};
    ComPtr<ID3D11Texture2D> texture;
    Check(dev->CreateTexture2D(&desc, data ? &initial : nullptr, &texture));
    return texture;
}

static std::array<double,3> MeanColor(ID3D11Device* dev, ID3D11DeviceContext* ctx,
    ID3D11Texture2D* texture)
{
    Require(texture != nullptr, "Missing DLSS output");
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> readback;
    Check(dev->CreateTexture2D(&desc,nullptr,&readback));
    ctx->CopyResource(readback.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE mapped;
    Check(ctx->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped));
    std::array<double,3> sum = {};
    for(uint32_t y=0;y<desc.Height;++y) {
        const auto* row=static_cast<const uint8_t*>(mapped.pData)+y*mapped.RowPitch;
        for(uint32_t x=0;x<desc.Width;++x)
            for(unsigned c=0;c<3;++c) sum[c]+=row[x*4+c];
    }
    ctx->Unmap(readback.Get(),0);
    for(auto& c:sum) c/=double(desc.Width)*desc.Height;
    return sum;
}

static void CheckDepth(ID3D11Device* dev, ID3D11DeviceContext* ctx,
    ID3D11Texture2D* texture, uint32_t w, uint32_t h, float expected)
{
    Require(texture != nullptr, "Missing evaluated depth");
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    Require(desc.Width==w && desc.Height==h && desc.Format==DXGI_FORMAT_R32_FLOAT,
        "Unexpected staged depth dimensions/format");
    desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> readback;
    Check(dev->CreateTexture2D(&desc,nullptr,&readback));
    ctx->CopyResource(readback.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE mapped;
    Check(ctx->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped));
    bool correct=true;
    for(uint32_t y=0;y<h;++y) {
        const auto* row=reinterpret_cast<const float*>(
            static_cast<const uint8_t*>(mapped.pData)+y*mapped.RowPitch);
        for(uint32_t x=0;x<w;++x)
            correct=correct && std::isfinite(row[x]) && std::abs(row[x]-expected)<1e-6f;
    }
    ctx->Unmap(readback.Get(),0);
    Require(correct,"Depth copy left stale/incorrect pixels in NGX input");
}

int main()
try {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    D3D_FEATURE_LEVEL fl;
    Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&device,&fl,&ctx));
    constexpr uint32_t w=640,h=360;
    std::vector<uint8_t> rgba(w*2*h*4);
    for(uint32_t y=0;y<h;++y) for(uint32_t x=0;x<w*2;++x) {
        auto* p=&rgba[(y*w*2+x)*4];
        p[0]=x<w?200:20; p[1]=50; p[2]=x<w?20:200; p[3]=255;
    }
    std::vector<uint32_t> zeroMV(w*h,0); // RG16F zero motion
    std::vector<float> depth(w*h,.8f);
    auto color=Texture(device.Get(),w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,rgba.data(),w*2*4);
    auto mv=Texture(device.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT,zeroMV.data(),w*4);
    auto z=Texture(device.Get(),w,h,DXGI_FORMAT_R32_FLOAT,depth.data(),w*4);
    D3D11_BOX left {0,0,0,w,h,1},right {w,0,0,w*2,h,1};
    DlssUpscaler upscaler;
    Require(upscaler.Initialize(device.Get()), "NGX init failed (GPU/driver/runtime availability)");
    Require(upscaler.Initialize(device.Get()), "Repeated init should be idempotent");
    DlssUpscaler::DispatchParams p = {};
    p.color=color.Get(); p.colorSourceRegion=&left;
    p.motionVectors=mv.Get(); p.depth=z.Get();
    p.renderWidth=w; p.renderHeight=h; p.outputWidth=1280; p.outputHeight=720;
    p.mvScaleX=w; p.mvScaleY=h; p.deltaTimeMs=13.3f;
    auto dispatch=[&](int eye,bool reset) {
        Require(upscaler.Dispatch(eye,ctx.Get(),p), "DLSS dispatch failed");
        Require(dlssTestRecorder.last.reset == reset,"Unexpected history reset");
        Require(dlssTestRecorder.last.handleIndex == eye,"Wrong NGX handle");
        Require(dlssTestRecorder.last.featureFlags == dlss_contract::FeatureFlags(p.depthInverted,p.motionVectorsJittered,p.highDynamicRange),
            "Wrong depth/motion feature flags");
    };
    dispatch(0,true);
    for(int frame=0;frame<8;++frame) {
        p.captureTemporalAFW=(frame%2)!=0;
        dispatch(0,false); // native/generated roles retain one healthy history
    }
    p.colorSourceRegion=&right;
    dispatch(1,true);
    const auto rgb=MeanColor(device.Get(),ctx.Get(),upscaler.GetOutputDX11(1));
    Require(rgb[2]>150 && rgb[0]<60,"Right-eye staging/output is stale or from left eye");
    p.depth=nullptr;
    unsigned before=dlssTestRecorder.evaluations;
    Require(!upscaler.Dispatch(1,ctx.Get(),p),"Null depth must be rejected");
    Require(dlssTestRecorder.evaluations==before,"Invalid input reached NGX");
    Require(!upscaler.GetOutputDX11(1),"Failed eye exposed stale output");
    p.depth=z.Get(); dispatch(1,true); dispatch(1,false);
    p.colorSourceRegion=&left; dispatch(0,false); // other eye unaffected
    D3D11_BOX shortRegion {0,0,0,w-1,h,1};
    p.colorSourceRegion=&shortRegion;
    Require(!upscaler.Dispatch(0,ctx.Get(),p),"Short staging copy must be rejected");
    p.colorSourceRegion=&left; dispatch(0,true);

    upscaler.SetPresetOverride(0); dispatch(0,true);
    Require(dlssTestRecorder.last.preset==0,"Same-size quality change ignored");
    oovr_global_configuration.model=0; dispatch(0,true);
    Require(dlssTestRecorder.last.model==0,"Model-to-default transition ignored");
    oovr_global_configuration.mode=-1; dispatch(0,true);
    p.depthInverted=true; dispatch(0,true);
    p.depthInverted=false; dispatch(0,true);
    // Above changes are lifecycle tests, not quality comparisons of reversed data.
    upscaler.InvalidateHistory(0); dispatch(0,true); dispatch(0,false);

    auto typedDepth=Texture(device.Get(),w*2,h,DXGI_FORMAT_D32_FLOAT,nullptr,0);
    ComPtr<ID3D11DepthStencilView> dsv;
    Check(device->CreateDepthStencilView(typedDepth.Get(),nullptr,&dsv));
    ctx->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.8f,0);
    p.depth=typedDepth.Get(); p.depthSourceRegion=&right;
    dispatch(0,false); // typed D32 -> R32 per-eye staging must work
    CheckDepth(device.Get(),ctx.Get(),dlssTestRecorder.lastDepth,w,h,.8f);
    auto singleDepth=Texture(device.Get(),w,h,DXGI_FORMAT_D32_FLOAT,nullptr,0);
    dsv.Reset();
    Check(device->CreateDepthStencilView(singleDepth.Get(),nullptr,&dsv));
    ctx->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.65f,0);
    p.depth=singleDepth.Get(); p.depthSourceRegion=nullptr;
    dispatch(0,false); // non-stereo typed input also needs a shader-readable copy
    CheckDepth(device.Get(),ctx.Get(),dlssTestRecorder.lastDepth,w,h,.65f);
    Require(upscaler.DispatchWarp(0,ctx.Get(),p),"Private ASW history dispatch failed");
    Require(dlssTestRecorder.last.handleIndex==2 && dlssTestRecorder.last.reset,
        "ASW handle/history was mixed with normal/AFW history");
    Require(!upscaler.Dispatch(-1,ctx.Get(),p),"Negative eye index accepted");
    Require(!upscaler.DispatchWarp(2,ctx.Get(),p),"Invalid warp eye accepted");
    Require(!upscaler.GetOutputDX11(99),"Invalid output eye accepted");
    p.depth=z.Get();p.depthSourceRegion=nullptr;
    p.motionVectors=z.Get();
    Require(!upscaler.Dispatch(0,ctx.Get(),p),"Wrong motion format accepted");
    p.motionVectors=mv.Get();dispatch(0,true);
    auto srgb=Texture(device.Get(),w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,rgba.data(),w*8);
    p.color=srgb.Get();dispatch(0,false);
    std::vector<uint16_t> hdr(w*2*h*4,0x3c00); // linear 1.0 in every RGBA16F component
    auto hdrColor=Texture(device.Get(),w*2,h,DXGI_FORMAT_R16G16B16A16_FLOAT,hdr.data(),w*2*8);
    p.color=hdrColor.Get();p.highDynamicRange=true;dispatch(0,true);
    D3D11_TEXTURE2D_DESC hdrDesc{};upscaler.GetOutputDX11(0)->GetDesc(&hdrDesc);
    Require(hdrDesc.Format==DXGI_FORMAT_R16G16B16A16_FLOAT,"HDR output silently quantized to RGBA8");
    p.color=color.Get();p.highDynamicRange=false;dispatch(0,true);
    p.outputWidth=w;p.outputHeight=h;dispatch(0,true);
    Require(dlssTestRecorder.last.preset==4,"Equal input/output dimensions must use DLAA");
    upscaler.Shutdown(); upscaler.Shutdown(); // no double NGX shutdown
    std::cout << "DLSS production-wrapper GPU tests passed; evaluations="
        << dlssTestRecorder.evaluations << ", rightRGB=" << rgb[0] << "," << rgb[1] << "," << rgb[2] << "\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr << "DLSS GPU test failed: " << e.what() << "\n";
    return 1;
}
