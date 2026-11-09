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
    desc.MiscFlags=0; desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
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
    desc.MiscFlags=0; desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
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


#include "FsrTestSupport.h"
#include "../OpenOVR/Compositor/Fsr3Upscaler.h"
#include "../OpenOVR/Compositor/TemporalProjection.h"
#include "../OpenOVR/Compositor/TemporalMotion.h"
#include "../OpenOVR/Compositor/FsrFrameContracts.h"
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <fstream>
#include <filesystem>
#include <sstream>
#include <limits>
#include <iomanip>
#include <cstring>

// Compare the real shader with analytic camera motion. Zero native vectors,
// tiny animation residuals and NaN fallback are tested independently.
static void MotionTests(ID3D11Device* dev,ID3D11DeviceContext* ctx)
{
    constexpr uint32_t w=64,h=32;
    ComPtr<ID3DBlob> blob,error;
    HRESULT hr=D3DCompile(kTemporalMotionHLSL,sizeof(kTemporalMotionHLSL)-1,"TemporalMotion",
        nullptr,nullptr,"CS_TemporalMV","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&blob,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());
    Check(hr);
    ComPtr<ID3D11ComputeShader> shader;Check(dev->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
    float view[16]{},cur[16]{},prev[16]{};
    for(unsigned i=0;i<4;++i)view[i*5]=1;
    cur[0]=prev[0]=.86f;cur[5]=prev[5]=.87f;
    cur[10]=prev[10]=100.f/99;cur[14]=prev[14]=-100.f/99;cur[11]=prev[11]=1;
    const float currentJ[2]{.3f/w,-.2f/h},previousJ[2]{-.1f/w,.25f/h};
    cur[8]=2*currentJ[0];cur[9]=-2*currentJ[1];
    prev[8]=2*previousJ[0];prev[9]=-2*previousJ[1];
    temporal_projection::Lens lens{};
    Require(temporal_projection::ExtractLens(view,cur,lens),"Could not recover renderer lens");
    Require(std::abs(lens.nearZ-1)<1e-5&&std::abs(lens.farZ-100)<.001,"Wrong standard depth planes");
    Require(std::abs(lens.fovY-2*std::atan(1/.87f))<1e-6,"Wrong asymmetric focal length");
    const float origin[3]{.2f,0,0},oldOrigin[3]{};
    struct CB { float matrix[16],size[2];int depthOffset[2];float delta[2],unused[2];int mvOffset[2];uint32_t use, pad,stats, pad2[3]; } cb{};
    static_assert(sizeof(CB)==128);
    Require(temporal_projection::ClipToPrevious(cur,prev,origin,oldOrigin,cb.matrix),"Camera transform failed");
    cb.size[0]=w;cb.size[1]=h;cb.delta[0]=previousJ[0]-currentJ[0];cb.delta[1]=previousJ[1]-currentJ[1];cb.use=1;
    const float camera=.86f*.2f*.5f/(100.f/(100.f-.5f*99.f));
    std::vector<float> z(w*h,.5f),native(w*h*2);
    for(unsigned i=0;i<w*h;++i){
        if(i%w<w/3){native[i*2]=0;native[i*2+1]=0;}
        else if(i%w<2*w/3){native[i*2]=camera+cb.delta[0]+.0001f;native[i*2+1]=cb.delta[1];}
        else {native[i*2]=std::numeric_limits<float>::quiet_NaN();native[i*2+1]=0;}
    }
    auto depth=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,z.data(),w*4);
    auto mv=Texture(dev,w,h,DXGI_FORMAT_R32G32_FLOAT,native.data(),w*8);
    ComPtr<ID3D11ShaderResourceView> ds,ms;Check(dev->CreateShaderResourceView(depth.Get(),nullptr,&ds));Check(dev->CreateShaderResourceView(mv.Get(),nullptr,&ms));
    D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R32G32_FLOAT;td.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> out,residual,mask;
    Check(dev->CreateTexture2D(&td,nullptr,&out));Check(dev->CreateTexture2D(&td,nullptr,&residual));
    td.Format=DXGI_FORMAT_R32_FLOAT;Check(dev->CreateTexture2D(&td,nullptr,&mask));
    ComPtr<ID3D11UnorderedAccessView> ou,ru,mu;
    Check(dev->CreateUnorderedAccessView(out.Get(),nullptr,&ou));Check(dev->CreateUnorderedAccessView(residual.Get(),nullptr,&ru));Check(dev->CreateUnorderedAccessView(mask.Get(),nullptr,&mu));
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(CB);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA data{&cb,0,0};ComPtr<ID3D11Buffer> constants;Check(dev->CreateBuffer(&bd,&data,&constants));
    ID3D11ShaderResourceView* srvs[]{ds.Get(),ms.Get()};ID3D11UnorderedAccessView* uavs[]{ou.Get(),ru.Get(),mu.Get()};
    ctx->CSSetShader(shader.Get(),nullptr,0);ctx->CSSetShaderResources(0,2,srvs);ctx->CSSetUnorderedAccessViews(0,3,uavs,nullptr);
    ID3D11Buffer* buffer=constants.Get();ctx->CSSetConstantBuffers(0,1,&buffer);ctx->Dispatch(w/8,h/8,1);
    ctx->ClearState();
    out->GetDesc(&td);td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> read;Check(dev->CreateTexture2D(&td,nullptr,&read));ctx->CopyResource(read.Get(),out.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};Check(ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped));
    double maximum=0;
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        auto* pixel=reinterpret_cast<float*>(static_cast<uint8_t*>(mapped.pData)+mapped.RowPitch*y)+x*2;
        const float expected=x<w/3?-cb.delta[0]:(x<2*w/3?camera+.0001f:camera);
        const float expectedY=x<w/3?-cb.delta[1]:0;
        maximum=std::max(maximum,double(std::max(std::abs(pixel[0]-expected),std::abs(pixel[1]-expectedY))));
    }
    ctx->Unmap(read.Get(),0);Require(maximum<2e-6,"Motion shader lost zero motion, small actor residual, or origin/jitter correction");
    std::cout<<"Motion shader max analytic UV error="<<maximum<<"\n";

    // Exercise actual rotation reconstruction, not just translation or SDK
    // inputs supplied by the fixture. Oracle projects world points directly.
    double rotationMaximum=0;
    for(unsigned axis=0;axis<2;++axis)for(float angle:{-.04f,.04f})for(float asym:{-.15f,.15f}) {
        const double c=cos(angle),s=sin(angle);
        // Camera-to-world rotation. Previous orientation is identity.
        const double rot[3][3]={{axis==0?c:1,0,axis==0?s:0},
            {0,axis==1?c:1,axis==1?-s:0},{axis==0?-s:0,axis==1?s:0,c}};
        temporal_projection::Matrix projection{},v{};
        projection[0]=.86;projection[5]=.87;projection[10]=100./99;
        projection[11]=-100./99;projection[14]=1;projection[2]=asym+2*currentJ[0];
        projection[6]=-.07-2*currentJ[1];v[15]=1;
        for(unsigned r=0;r<3;++r)for(unsigned k=0;k<3;++k)v[r*4+k]=rot[k][r];
        const auto vp=temporal_projection::Multiply(projection,v);
        projection[2]=asym+2*previousJ[0];projection[6]=-.07-2*previousJ[1];
        for(unsigned r=0;r<4;++r)for(unsigned k=0;k<4;++k){cur[k*4+r]=float(vp[r*4+k]);prev[k*4+r]=float(projection[r*4+k]);}
        const float rotatedOrigin[3]{.2f,-.1f,.3f};
        Require(temporal_projection::ClipToPrevious(cur,prev,rotatedOrigin,oldOrigin,cb.matrix),"Rotation camera transform failed");
        std::vector<double> oracle(w*h*2);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            const unsigned i=y*w+x;const double u=(x+.5)/w,vv=(y+.5)/h,depthZ=2.+(x%3)*20.;
            z[i]=float(100./99-(100./99)/depthZ);
            const double ray[3]{(2*u-1-asym-2*currentJ[0])/.86*depthZ,
                (1-2*vv+.07+2*currentJ[1])/.87*depthZ,depthZ};
            double world[3]{};for(unsigned r=0;r<3;++r){world[r]=rotatedOrigin[r];for(unsigned k=0;k<3;++k)world[r]+=rot[r][k]*ray[k];}
            const double oldU=(.86*world[0]/world[2]+asym+2*previousJ[0]+1)*.5;
            const double oldV=(1-(.87*world[1]/world[2]-.07-2*previousJ[1]))*.5;
            native[i*2]=float(oldU-u);native[i*2+1]=float(oldV-vv);
            oracle[i*2]=oldU-u-cb.delta[0];oracle[i*2+1]=oldV-vv-cb.delta[1];
        }
        ctx->UpdateSubresource(depth.Get(),0,nullptr,z.data(),w*4,0);
        ctx->UpdateSubresource(mv.Get(),0,nullptr,native.data(),w*8,0);
        for(unsigned useNative:{0u,1u}) {
            cb.use=useNative;ctx->UpdateSubresource(constants.Get(),0,nullptr,&cb,0,0);
            ctx->CSSetShader(shader.Get(),nullptr,0);ctx->CSSetShaderResources(0,2,srvs);
            ctx->CSSetUnorderedAccessViews(0,3,uavs,nullptr);ctx->CSSetConstantBuffers(0,1,&buffer);
            ctx->Dispatch(w/8,h/8,1);ctx->ClearState();ctx->CopyResource(read.Get(),out.Get());
            Check(ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped));
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
                auto* p=reinterpret_cast<float*>(static_cast<uint8_t*>(mapped.pData)+mapped.RowPitch*y)+x*2;
                for(unsigned k=0;k<2;++k)rotationMaximum=std::max(rotationMaximum,std::abs(p[k]-oracle[(y*w+x)*2+k]));
            }
            ctx->Unmap(read.Get(),0);
        }
    }
    Require(rotationMaximum<2e-6,"Camera-only/native yaw or pitch reconstruction disagrees with world projection");
    std::cout<<"Rotation shader max analytic UV error="<<rotationMaximum<<" (yaw/pitch, asymmetric eyes, jitter, origins, 3 depths, camera-only/native)\n";
}
#include "TemporalMVDilationTest.h"
#include "TemporalOutputMotionTest.h"
#include "LegacyMotionJitterTest.h"
static void FsrFrameTests() {
    fsr_frame::StereoClock leftFirst,rightFirst;
    double time=100;
    for(unsigned frame=0;frame<100;++frame) {
        const double interval=frame%3==0?8.:frame%3==1?13.:22.;time+=interval;
        const float l=leftFirst.Observe(1,frame,time),r=rightFirst.Observe(1,frame,time);
        Require(l==r,"FSR clock depends on first eye");
        Require(leftFirst.Observe(1,frame,time+3)==l&&rightFirst.Observe(1,frame,time+5)==r,"FSR eyes use different frame intervals");
        if(frame)Require(std::abs(l-interval)<.001,"FSR clock reused prior frame interval");
    }
    Require(std::abs(leftFirst.Observe(2,0,time+5000)-1000.f/90)<.001,"FSR bridge generation inherited old timing");
    Require(leftFirst.Observe(2,1,time+6000)==100,"FSR long pause not bounded");
    Require(leftFirst.Observe(2,2,time+6000.1)==1,"FSR tiny interval not bounded");
    Require(!fsr_frame::HasReactiveContributions(0,0,0)&&fsr_frame::HasReactiveContributions(.1f,0,0)&&
        fsr_frame::HasReactiveContributions(0,.1f,0)&&fsr_frame::HasReactiveContributions(0,0,.1f),"FSR reactive contribution detection");
    std::cout<<"FSR stereo timing: variable cadence, both eye orders, generation restart and interval bounds passed\n";
}
static void FsrTests(ID3D11Device* dev,ID3D11DeviceContext* ctx)
{
    constexpr uint32_t w=640,h=360;
    std::vector<uint8_t> rgba(w*2*h*4);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w*2;++x){
        auto* p=&rgba[(y*w*2+x)*4];p[0]=x<w?200:20;p[1]=50;p[2]=x<w?20:200;p[3]=255;
    }
    std::vector<uint32_t> zeros(w*h);std::vector<float> zs(w*h,.8f);
    auto color=Texture(dev,w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,rgba.data(),w*8);
    auto motion=Texture(dev,w,h,DXGI_FORMAT_R16G16_FLOAT,zeros.data(),w*4);
    auto depth=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,zs.data(),w*4);
    Fsr3Upscaler up;Require(up.Initialize(dev),"FSR provider init failed");
    D3D11_BOX left{0,0,0,w,h,1},right{w,0,0,w*2,h,1};
    Fsr3Upscaler::DispatchParams p{};
    p.color=color.Get();p.colorSourceRegion=&left;p.motionVectors=motion.Get();p.depth=depth.Get();
    p.renderWidth=w;p.renderHeight=h;p.outputWidth=w*2;p.outputHeight=h*2;
    p.cameraNear=13;p.cameraFar=354300;p.cameraFovY=1.7f;p.viewToMeters=.01428f;p.deltaTimeMs=13.3f;
    auto dispatch=[&](int eye,bool reset){
        Require(up.Dispatch(eye,ctx,p),"FSR dispatch failed");
        Require(fsrTestRecorder.reset==reset,"FSR reset/history contract failed");
        Require(fsrTestRecorder.index==eye,"FSR eye isolation failed");
        Require(!(fsrTestRecorder.contextFlags&8),"FSR standard depth was marked inverted");
        Require(!fsrTestRecorder.composition,"Reactive incorrectly used as composition");
    };
    dispatch(0,true);dispatch(0,false);
    p.colorSourceRegion=&right;dispatch(1,true);dispatch(1,false);
    const auto rgb=MeanColor(dev,ctx,up.GetOutputDX11(1));
    Require(rgb[2]>150&&rgb[0]<60,"FSR wrong/stale right eye output");
    p.depth=nullptr;const auto count=fsrTestRecorder.evaluations;
    Require(!up.Dispatch(1,ctx,p)&&fsrTestRecorder.evaluations==count&&!up.GetOutputDX11(1),"Missing depth accepted or stale output exposed");
    p.depth=depth.Get();dispatch(1,true);p.colorSourceRegion=&left;dispatch(0,false);
    p.jitterCancellation=true;dispatch(0,true);dispatch(0,false);
    p.jitterCancellation=false;dispatch(0,true);
    p.color=nullptr;Require(!up.Dispatch(0,ctx,p),"Null color accepted");p.color=color.Get();dispatch(0,true);
    D3D11_BOX invalid{0,0,0,w-1,h,1};p.colorSourceRegion=&invalid;
    Require(!up.Dispatch(0,ctx,p),"Short copy accepted");p.colorSourceRegion=&left;dispatch(0,true);
    p.motionVectors=depth.Get();Require(!up.Dispatch(0,ctx,p),"Wrong motion format accepted");
    p.motionVectors=motion.Get();dispatch(0,true);
    auto typed=Texture(dev,w*2,h,DXGI_FORMAT_D32_FLOAT,nullptr,0);
    ComPtr<ID3D11DepthStencilView> dsv;Check(dev->CreateDepthStencilView(typed.Get(),nullptr,&dsv));
    ctx->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.65f,0);
    p.depth=typed.Get();p.depthSourceRegion=&right;dispatch(0,false);
    CheckDepth(dev,ctx,fsrTestRecorder.depth,w,h,.65f);
    Require(up.DispatchWarp(0,ctx,p)&&fsrTestRecorder.reset&&fsrTestRecorder.index==2,"FSR synthetic history mixed with normal");
    Require(up.GetWarpOutputDX11(0)&&up.GetOutputDX11(0),"FSR outputs missing");
    up.InvalidateHistory(0);Require(!up.GetOutputDX11(0)&&up.GetWarpOutputDX11(0),"Invalidation crossed histories");dispatch(0,true);
    // sRGB resources must stage into UAV-compatible UNORM, with sRGB declared to FFX.
    auto srgb=Texture(dev,w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,rgba.data(),w*8);
    p.color=srgb.Get();dispatch(0,false);
    p.outputWidth=w;p.outputHeight=h;dispatch(0,true);
    Require(!up.GetOutputDX11(1),"Resize exposed stale other-eye output");
    p.colorSRGB=false;dispatch(0,true);
    std::vector<uint16_t> hdr(w*2*h*4,0x3c00);
    auto linear=Texture(dev,w*2,h,DXGI_FORMAT_R16G16B16A16_FLOAT,hdr.data(),w*2*8);
    p.color=linear.Get();p.highDynamicRange=true;dispatch(0,true);
    D3D11_TEXTURE2D_DESC outputDesc{};up.GetOutputDX11(0)->GetDesc(&outputDesc);
    Require(outputDesc.Format==DXGI_FORMAT_R16G16B16A16_FLOAT,"FSR float output was quantized");
    up.Shutdown();up.Shutdown();
    std::cout<<"FSR real-provider tests passed; evaluations="<<fsrTestRecorder.evaluations<<", rightRGB="<<rgb[0]<<","<<rgb[1]<<","<<rgb[2]<<"\n";
}

static double QualitySignal(double x,double y) {
    return 127.5 + 44*std::sin(x*1.73+y*.51) + 32*std::sin(y*1.89-x*.23)
        + 24*std::sin(x*.13+y*.19);
}
static double QualityError(ID3D11Device* dev,ID3D11DeviceContext* ctx,ID3D11Texture2D* texture) {
    D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;
    d.BindFlags=d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> read;Check(dev->CreateTexture2D(&d,nullptr,&read));ctx->CopyResource(read.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE m{};Check(ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&m));
    double sum=0,n=0;
    for(uint32_t y=8;y<d.Height-8;++y)for(uint32_t x=8;x<d.Width-8;++x){
        const auto* row=static_cast<const uint8_t*>(m.pData)+y*m.RowPitch;
        const double e=row[x*4]-QualitySignal(x+.5,y+.5);sum+=e*e;++n;
    }
    ctx->Unmap(read.Get(),0);return sum/n;
}
static uint16_t MotionHalf(float value) {
    uint32_t bits=0;std::memcpy(&bits,&value,4);
    const uint32_t sign=(bits>>16)&0x8000;
    int exp=int((bits>>23)&255)-127+15;
    uint32_t mantissa=bits&0x7fffff;
    if(exp<=0){
        if(exp<-10)return uint16_t(sign);
        mantissa=(mantissa|0x800000)>>(1-exp);
        return uint16_t(sign|((mantissa+0x1000)>>13));
    }
    if(exp>=31)return uint16_t(sign|0x7c00);
    return uint16_t(sign|((uint32_t(exp)<<23|mantissa)+0x1000)>>13);
}
static void AccumulationTests(ID3D11Device* dev,ID3D11DeviceContext* ctx,bool fsr) {
    constexpr unsigned w=320,h=180;
    Fsr3Upscaler amd;DlssUpscaler nv;
    Require(fsr?amd.Initialize(dev):nv.Initialize(dev),"Quality test SDK unavailable");
    std::vector<uint8_t> pixels(w*h*4);std::vector<float> depths(w*h,.8f);
    std::vector<uint32_t> zero(w*h);
    auto color=Texture(dev,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr,0);
    auto depth=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,depths.data(),w*4);
    auto motion=Texture(dev,w,h,DXGI_FORMAT_R16G16_FLOAT,zero.data(),w*4);
    double mse[4]{};float previousX=0,previousY=0;
    for(int frame=0;frame<48;++frame) {
        float jx=0,jy=0;Fsr3Upscaler::GetJitterOffset(&jx,&jy,frame,32);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            const auto c=static_cast<uint8_t>(std::clamp(std::lround(QualitySignal((x+.5-jx)*2,(y+.5-jy)*2)),0l,255l));
            auto* p=&pixels[(y*w+x)*4];p[0]=p[1]=p[2]=c;p[3]=255;
        }
        ctx->UpdateSubresource(color.Get(),0,nullptr,pixels.data(),w*4,0);
        ctx->UpdateSubresource(motion.Get(),0,nullptr,zero.data(),w*4,0);
        for(int variant=0;variant<4;++variant) {
            const float sign=variant==1?-1.f:1.f;
            if(variant==3) {
                const uint32_t packed=MotionHalf((previousX-jx)/w)|(uint32_t(MotionHalf((previousY-jy)/h))<<16);
                std::vector<uint32_t> jitterMotion(w*h,packed);
                ctx->UpdateSubresource(motion.Get(),0,nullptr,jitterMotion.data(),w*4,0);
            }
            ID3D11Texture2D* output=nullptr;
            if(fsr) {
                Fsr3Upscaler::DispatchParams p{};p.color=color.Get();p.depth=depth.Get();p.motionVectors=motion.Get();
                p.renderWidth=w;p.renderHeight=h;p.outputWidth=w*2;p.outputHeight=h*2;
                p.jitterX=jx*sign;p.jitterY=jy*sign;p.reset=variant==2;p.jitterCancellation=variant==3;
                p.cameraNear=13;p.cameraFar=354300;p.cameraFovY=1.7f;p.viewToMeters=.01428f;p.deltaTimeMs=16.667f;
                Require(variant>=2?amd.DispatchWarp(variant-2,ctx,p):amd.Dispatch(variant,ctx,p),"FSR quality dispatch failed");
                output=variant>=2?amd.GetWarpOutputDX11(variant-2):amd.GetOutputDX11(variant);
            } else {
                DlssUpscaler::DispatchParams p{};p.color=color.Get();p.depth=depth.Get();p.motionVectors=motion.Get();
                p.renderWidth=w;p.renderHeight=h;p.outputWidth=w*2;p.outputHeight=h*2;
                p.jitterX=jx*sign;p.jitterY=jy*sign;p.reset=variant==2;p.motionVectorsJittered=variant==3;p.mvScaleX=w;p.mvScaleY=h;p.deltaTimeMs=16.667f;
                Require(variant>=2?nv.DispatchWarp(variant-2,ctx,p):nv.Dispatch(variant,ctx,p),"DLSS quality dispatch failed");
                output=variant>=2?nv.GetWarpOutputDX11(variant-2):nv.GetOutputDX11(variant);
            }
            if(frame>=32)mse[variant]+=QualityError(dev,ctx,output)/16;
        }
        previousX=jx;previousY=jy;
    }
    std::cout<<(fsr?"FSR":"DLSS")<<" accumulation MSE: correct="<<mse[0]<<", reversed_jitter="<<mse[1]<<", reset_every_frame="<<mse[2]<<", jittered_motion="<<mse[3]<<"\n";
    Require(std::abs(mse[3]-mse[0])<mse[0]*.05+1,"SDK jitter cancellation does not match unjittered motion");
    Require(mse[0]<mse[1] && mse[0]<mse[2],"Temporal accumulation or raster-jitter convention regressed");
}



static std::vector<uint8_t> Readback(ID3D11Device* dev,ID3D11DeviceContext* ctx,ID3D11Texture2D* texture) {
    D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
    Require(d.Format==DXGI_FORMAT_R8G8B8A8_UNORM,"Replay output must be RGBA8");
    d.Usage=D3D11_USAGE_STAGING;d.BindFlags=d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> read;Check(dev->CreateTexture2D(&d,nullptr,&read));ctx->CopyResource(read.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE m{};Check(ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&m));
    std::vector<uint8_t> result(size_t(d.Width)*d.Height*4);
    for(unsigned y=0;y<d.Height;++y)std::memcpy(result.data()+size_t(y)*d.Width*4,
        static_cast<const uint8_t*>(m.pData)+y*m.RowPitch,size_t(d.Width)*4);
    ctx->Unmap(read.Get(),0);return result;
}
static ComPtr<ID3D11Texture2D> ReadAFW(ID3D11Device* dev,const std::string& path) {
    std::ifstream f(std::filesystem::u8path(path),std::ios::binary);
    char magic[8]{};uint32_t d[7]{};f.read(magic,8);f.read(reinterpret_cast<char*>(d),sizeof(d));
    Require(f.good()&&std::memcmp(magic,"AFWTEX1",7)==0&&d[0]==1&&d[1]==36,"Invalid AFWTEX header");
    Require(d[2]>0&&d[3]>0&&d[2]<=16384&&d[3]<=16384&&d[5]==4&&d[6]==d[2]*4,"Invalid AFWTEX dimensions/pitch");
    std::vector<uint8_t> bytes(size_t(d[6])*d[3]);f.read(reinterpret_cast<char*>(bytes.data()),bytes.size());
    Require(f.good(),"Truncated AFWTEX payload");
    return Texture(dev,d[2],d[3],static_cast<DXGI_FORMAT>(d[4]),bytes.data(),d[6]);
}
static void WriteAFW(const std::string& path,unsigned w,unsigned h,const std::vector<uint8_t>& pixels) {
    std::ofstream f(std::filesystem::u8path(path),std::ios::binary);const char magic[8]="AFWTEX1";
    const uint32_t d[]{1,36,w,h,28,4,w*4};f.write(magic,8);f.write(reinterpret_cast<const char*>(d),sizeof(d));
    f.write(reinterpret_cast<const char*>(pixels.data()),pixels.size());Require(f.good(),"Writing replay output failed");
}
static void Replay(ID3D11Device* dev,ID3D11DeviceContext* ctx,const char* jobs,const char* output,bool fsr) {
    Fsr3Upscaler amd;DlssUpscaler nv;
    if(fsr)Require(amd.Initialize(dev),"Replay FSR init failed");
    else {nv.SetPresetOverride(4);Require(nv.Initialize(dev),"Replay DLSS init failed");}
    std::ifstream input(jobs);Require(input.good(),"Could not open replay jobs");
    std::ofstream csv(std::string(output)+".csv");csv<<"frame,eye,mean_history_vs_reset,max_history_vs_reset,changed_rgb_fraction\n";
    int frame=0,eye=0;unsigned w=0,h=0;float nearZ=0,farZ=0,fov=0,dt=0,jx=0,jy=0;
    std::string colorFile,depthFile,motionFile;
    bool seen[2]{};unsigned count=0;double maxHistoryEffect=0;
    while(input>>frame>>eye>>w>>h>>nearZ>>farZ>>fov>>dt>>jx>>jy
        >>std::quoted(colorFile)>>std::quoted(depthFile)>>std::quoted(motionFile)) {
        Require(eye==0||eye==1,"Replay eye invalid");
        auto color=ReadAFW(dev,colorFile),depth=ReadAFW(dev,depthFile),motion=ReadAFW(dev,motionFile);
        std::vector<uint8_t> pixels[2];
        for(int reset=0;reset<2;++reset){
            ID3D11Texture2D* out=nullptr;
            if(fsr){
                Fsr3Upscaler::DispatchParams p{};p.color=color.Get();p.depth=depth.Get();p.motionVectors=motion.Get();
                p.renderWidth=p.outputWidth=w;p.renderHeight=p.outputHeight=h;p.cameraNear=nearZ;p.cameraFar=farZ;
                p.cameraFovY=fov;p.viewToMeters=.01428f;p.deltaTimeMs=dt;p.jitterX=jx;p.jitterY=jy;p.reset=reset!=0;
                Require(reset?amd.DispatchWarp(eye,ctx,p):amd.Dispatch(eye,ctx,p),"FSR replay dispatch failed");
                out=reset?amd.GetWarpOutputDX11(eye):amd.GetOutputDX11(eye);
            }else{
                DlssUpscaler::DispatchParams p{};p.color=color.Get();p.depth=depth.Get();p.motionVectors=motion.Get();
                p.renderWidth=p.outputWidth=w;p.renderHeight=p.outputHeight=h;p.deltaTimeMs=dt;p.jitterX=jx;p.jitterY=jy;
                p.mvScaleX=w;p.mvScaleY=h;p.reset=reset!=0;
                Require(reset?nv.DispatchWarp(eye,ctx,p):nv.Dispatch(eye,ctx,p),"DLSS replay dispatch failed");
                out=reset?nv.GetWarpOutputDX11(eye):nv.GetOutputDX11(eye);
            }
            pixels[reset]=Readback(dev,ctx,out);
        }
        Require(pixels[0].size()==pixels[1].size(),"Replay size mismatch");
        double sum=0,changed=0;unsigned maximum=0;
        for(size_t i=0;i<pixels[0].size();++i)if(i%4!=3){
            unsigned diff=std::abs(int(pixels[0][i])-pixels[1][i]);sum+=diff;maximum=std::max(maximum,diff);changed+=diff!=0;
        }
        const double n=double(w)*h*3,mean=sum/n;
        if(!seen[eye])Require(maximum==0,"Fresh histories differ from explicit reset");
        else maxHistoryEffect=std::max(maxHistoryEffect,mean);
        seen[eye]=true;++count;
        csv<<frame<<','<<eye<<','<<mean<<','<<maximum<<','<<changed/n<<"\n";csv.flush();
        // Keep only the latest pair for visual inspection; captures remain read-only.
        WriteAFW(std::string(output)+"-eye"+std::to_string(eye)+"-history.afwtex",w,h,pixels[0]);
        WriteAFW(std::string(output)+"-eye"+std::to_string(eye)+"-reset.afwtex",w,h,pixels[1]);
        std::cout<<"Replay frame="<<frame<<" eye="<<eye<<" history/reset MAE="<<mean<<"\n";
    }
    Require(input.eof()&&count>=4&&seen[0]&&seen[1],"Incomplete replay job stream");
    Require(maxHistoryEffect>0,"No measurable temporal history effect");
    std::cout<<(fsr?"FSR":"DLSS")<<" replay passed: "<<count<<" evaluations per history mode, max mean history effect="<<maxHistoryEffect<<" codes\n";
}


#include "TemporalColorExperiment.h"
#include "NativeTemporalReplay.h"
#include "TemporalDisocclusionTest.h"

static void CheckDebugErrors(ID3D11Device* device) {
    ComPtr<ID3D11InfoQueue> info;
    if(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&info)))){
        unsigned errors=0;
        for(uint64_t i=0;i<info->GetNumStoredMessages();++i){
            SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<uint8_t> bytes(size);
            auto* message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,message,&size);
            if(message->Severity<=D3D11_MESSAGE_SEVERITY_ERROR){++errors;std::cerr<<message->pDescription<<"\n";}
        }
        Require(!errors,"D3D11 debug layer errors");
        std::cout<<"D3D11 debug layer: zero errors\n";
    } else std::cout<<"D3D11 debug layer unavailable\n";
    Require(!fsrTestRecorder.debugErrors,"D3D12 debug errors");
}

#include "FsrRotationTests.h"
#include "MipBiasGpuTests.h"
#include "FsrMotionAuditTests.h"
#include "TemporalFrameAlignmentTests.h"
int main(int argc,char** argv)
try {
    ComPtr<ID3D12Debug> debug12;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug12)))) debug12->EnableDebugLayer();
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> ctx;D3D_FEATURE_LEVEL level;
    HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&device,&level,&ctx);
    if(FAILED(hr))Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,&level,&ctx));
    if(argc==2 && std::string(argv[1])=="--fsr-camera-test") {
        FsrRotationTests(device.Get(),ctx.Get());CheckDebugErrors(device.Get());return 0;
    }
    if(argc==2 && std::string(argv[1])=="--mip-bias-test") {
        MipBiasGpuTests(device.Get(),ctx.Get());CheckDebugErrors(device.Get());return 0;
    }
    if(argc==2 && std::string(argv[1])=="--fsr-motion-audit-test") {
        FsrMotionAuditTests(device.Get(),ctx.Get());CheckDebugErrors(device.Get());return 0;
    }
    if(argc==2 && std::string(argv[1])=="--fsr-motion-audit-wrapper-test") {
        FsrZeroMaskTests(device.Get(),ctx.Get(),true);CheckDebugErrors(device.Get());return 0;
    }
    if(argc==2 && std::string(argv[1])=="--fsr-camera-raw-test") {
        FsrRotationTests(device.Get(),ctx.Get(),true);CheckDebugErrors(device.Get());return 0;
    }
    if(argc==2 && std::string(argv[1])=="--fsr-camera-color-test") {
        FsrRotationTests(device.Get(),ctx.Get(),false,true);CheckDebugErrors(device.Get());return 0;
    }
    if(argc==2 && std::string(argv[1])=="--fsr-camera-rejection-test") {
        FsrRotationTests(device.Get(),ctx.Get(),false,false,true);CheckDebugErrors(device.Get());return 0;
    }
    if(argc==2 && std::string(argv[1])=="--output-motion-cost") {
        OutputMotionCost(device.Get(),ctx.Get());CheckDebugErrors(device.Get());return 0;
    }
    if(argc==2 && std::string(argv[1])=="--output-motion-sky-cost") {
        OutputMotionCost(device.Get(),ctx.Get(),true);CheckDebugErrors(device.Get());return 0;
    }
    if(argc==2 && std::string(argv[1])=="--output-motion-wide-cost") {
        for(unsigned scene:{0u,1u,2u})for(unsigned radius:{4u,8u,12u})
            OutputMotionCost(device.Get(),ctx.Get(),true,radius,scene==1,scene==2);
        CheckDebugErrors(device.Get());return 0;
    }
    if(argc==2 && std::string(argv[1])=="--output-motion-test") {
        OutputMotionTests(device.Get(),ctx.Get());CheckDebugErrors(device.Get());return 0;
    }
    if((argc==3||argc==4) && std::string(argv[1])=="--disocclusion") {
        const std::string mode=argc==4?argv[3]:"ldr";
        const std::vector<std::string> modes{"ldr","linearhdr","ldr-bright","linearhdr-bright","highmv",
            "mirror","stationary","detail","thin","thin-static","direct","fsr","fsr-bright","fsr-thin",
            "jitter04","thin-jitter04","dilate5","thin-dilate5"};
        Require(std::find(modes.begin(),modes.end(),mode)!=modes.end(),"Unknown disocclusion mode");
        const int scene=mode=="mirror"?1:mode=="stationary"?2:mode=="detail"?3:
            (mode=="thin"||mode=="fsr-thin"||mode=="thin-jitter04"||mode=="thin-dilate5")?4:mode=="thin-static"?5:0;
        DisocclusionProbe(device.Get(),ctx.Get(),argv[2],mode.find("linearhdr")==0,
            mode.find("bright")!=std::string::npos,mode=="highmv",scene,mode=="direct",mode.find("fsr")==0,
            mode.find("jitter04")!=std::string::npos?.4f:1.f,mode.find("dilate5")!=std::string::npos);
        CheckDebugErrors(device.Get());return 0;
    }
    if((argc==7||argc==11) && std::string(argv[1])=="--native-replay") {
        Require(std::string(argv[4])=="fsr"||std::string(argv[4])=="dlss","Unknown replay provider");
        std::array<unsigned,4> crop{};
        if(argc==11)for(unsigned n=0;n<4;++n)crop[n]=unsigned(std::stoul(argv[n+7]));
        NativeReplay(device.Get(),ctx.Get(),argv[2],argv[3],std::string(argv[4])=="fsr",std::stoi(argv[5]),argv[6],crop);
        CheckDebugErrors(device.Get());return 0;
    }
    if(argc==5 && std::string(argv[1])=="--replay") {
        Replay(device.Get(),ctx.Get(),argv[2],argv[3],std::string(argv[4])=="fsr");CheckDebugErrors(device.Get());return 0;
    }
    Require(argc==1,"Unknown test arguments or missing replay arguments");
    TemporalFrameAlignmentTests();FsrFrameTests();MotionTests(device.Get(),ctx.Get());MotionDilationTests(device.Get(),ctx.Get());OutputMotionTests(device.Get(),ctx.Get());LegacyMotionJitterTests(device.Get(),ctx.Get());FsrTests(device.Get(),ctx.Get());FsrZeroMaskTests(device.Get(),ctx.Get());
    AccumulationTests(device.Get(),ctx.Get(),true);
    AccumulationTests(device.Get(),ctx.Get(),false);
    CheckDebugErrors(device.Get());
    std::cout<<"Temporal GPU tests passed\n";return 0;
}catch(const std::exception& e){std::cerr<<"Temporal GPU test failed: "<<e.what()<<"\n";return 1;}
