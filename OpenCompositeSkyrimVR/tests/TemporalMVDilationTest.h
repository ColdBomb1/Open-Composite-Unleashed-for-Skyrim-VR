// Exercise the compositor's actual shader with odd dimensions and stereo depth.
#include "../OpenOVR/Compositor/TemporalMVDilation.h"
#include "../OpenOVR/Compositor/TemporalSkyMotionExtension.h"
static void MotionDilationTests(ID3D11Device* dev,ID3D11DeviceContext* ctx)
{
    constexpr unsigned w=19,h=11;
    ComPtr<ID3DBlob> blob,error;
    Check(D3DCompile(kTemporalMVDilationHLSL,sizeof(kTemporalMVDilationHLSL)-1,
        "TemporalMVDilation",nullptr,nullptr,"CS_MVDilate","cs_5_0",
        D3DCOMPILE_ENABLE_STRICTNESS,0,&blob,&error));
    ComPtr<ID3D11ComputeShader> shader;
    Check(dev->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
    std::vector<float> z(w*2*h,1),motion(w*h*2);
    // Left/right have different foreground pixels, including opposite seam edges.
    z[5*w*2+w-1]=.1f;z[5*w*2+w]=.2f;z[2*w*2+w+9]=.3f;
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
        motion[(y*w+x)*2]=float(x);motion[(y*w+x)*2+1]=float(y);
    }
    auto depth=Texture(dev,w*2,h,DXGI_FORMAT_R32_FLOAT,z.data(),w*8);
    auto mv=Texture(dev,w,h,DXGI_FORMAT_R32G32_FLOAT,motion.data(),w*8);
    ComPtr<ID3D11ShaderResourceView> ds,ms;
    Check(dev->CreateShaderResourceView(depth.Get(),nullptr,&ds));
    Check(dev->CreateShaderResourceView(mv.Get(),nullptr,&ms));
    D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R32G32_FLOAT;td.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> out,read;Check(dev->CreateTexture2D(&td,nullptr,&out));
    ComPtr<ID3D11UnorderedAccessView> uav;Check(dev->CreateUnorderedAccessView(out.Get(),nullptr,&uav));
    td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Check(dev->CreateTexture2D(&td,nullptr,&read));
    std::vector<float> baseline[2];
    for(int variant=0;variant<2;++variant) {
    if(variant) {
        blob.Reset();error.Reset();
        Check(D3DCompile(kTemporalSkyMotionExtensionHLSL,sizeof(kTemporalSkyMotionExtensionHLSL)-1,
            "TemporalSkyMotionExtension",nullptr,nullptr,"CS_MVDilateSky","cs_5_0",
            D3DCOMPILE_ENABLE_STRICTNESS,0,&blob,&error));
        shader.Reset();Check(dev->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
    }
    for(int eye=0;eye<2;++eye) {
        int cb[4]={eye*int(w),0,int(w),int(h)};
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(cb);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA data{cb,0,0};ComPtr<ID3D11Buffer> constants;
        Check(dev->CreateBuffer(&bd,&data,&constants));
        ID3D11ShaderResourceView* srvs[]{ms.Get(),ds.Get()};auto* u=uav.Get();auto* b=constants.Get();
        ctx->CSSetShader(shader.Get(),nullptr,0);ctx->CSSetShaderResources(0,2,srvs);
        ctx->CSSetUnorderedAccessViews(0,1,&u,nullptr);ctx->CSSetConstantBuffers(0,1,&b);
        ctx->Dispatch((w+7)/8,(h+7)/8,1);ctx->ClearState();ctx->CopyResource(read.Get(),out.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};Check(ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped));
        bool correct=true;
        if(!variant)baseline[eye].resize(w*h*2);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            unsigned expectedX=x,expectedY=y;
            // Only non-sky samples are the three explicit foreground points.
            if(!eye && x>=w-3 && y>=3 && y<=7) {expectedX=w-1;expectedY=5;}
            if(eye && x<=2 && y>=3 && y<=7) {expectedX=0;expectedY=5;}
            if(eye && x>=7 && x<=11 && y<=4) {expectedX=9;expectedY=2;}
            const bool supported=expectedX!=x || expectedY!=y || z[y*w*2+eye*w+x]<1;
            if(variant && !supported) {
                if(!eye && x>=w-5 && y>=1 && y<=9) {expectedX=w-1;expectedY=5;}
                if(eye && x<=4 && y>=1 && y<=9) {expectedX=0;expectedY=5;}
                if(eye && x>=5 && x<=13 && y<=6) {expectedX=9;expectedY=2;}
            }
            auto* pixel=reinterpret_cast<float*>(static_cast<uint8_t*>(mapped.pData)+y*mapped.RowPitch)+x*2;
            correct=correct && pixel[0]==float(expectedX) && pixel[1]==float(expectedY);
            if(!variant){baseline[eye][(y*w+x)*2]=pixel[0];baseline[eye][(y*w+x)*2+1]=pixel[1];}
            else if(supported)correct=correct && pixel[0]==baseline[eye][(y*w+x)*2] && pixel[1]==baseline[eye][(y*w+x)*2+1];
        }
        ctx->Unmap(read.Get(),0);
        Require(correct,"Dilation lost coverage, crossed stereo seam, or changed a protected baseline pixel");
    }
    }
    // A closer outer-ring sample must never displace an inner winner. Invalid
    // outer motion must be ignored, while a farther valid candidate still works.
    for(int test=0;test<3;++test) {
        std::fill(z.begin(),z.end(),1.f);
        z[5*w*2+12]=.1f; // four pixels right of the pixel under test (8,5)
        motion[(5*w+12)*2]=test?std::numeric_limits<float>::quiet_NaN():12.f;
        if(test==0)z[5*w*2+9]=.8f; // existing 5x5 winner, less near in depth
        if(test==1)z[5*w*2+5]=.7f; // valid outer candidate to the left
        ctx->UpdateSubresource(depth.Get(),0,nullptr,z.data(),w*8,0);
        ctx->UpdateSubresource(mv.Get(),0,nullptr,motion.data(),w*8,0);
        int cb[4]={0,0,int(w),int(h)};
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(cb);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA data{cb,0,0};ComPtr<ID3D11Buffer> constants;
        Check(dev->CreateBuffer(&bd,&data,&constants));
        ID3D11ShaderResourceView* srvs[]{ms.Get(),ds.Get()};auto* u=uav.Get();auto* b=constants.Get();
        ctx->CSSetShader(shader.Get(),nullptr,0);ctx->CSSetShaderResources(0,2,srvs);
        ctx->CSSetUnorderedAccessViews(0,1,&u,nullptr);ctx->CSSetConstantBuffers(0,1,&b);
        ctx->Dispatch((w+7)/8,(h+7)/8,1);ctx->ClearState();ctx->CopyResource(read.Get(),out.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};Check(ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped));
        auto* pixel=reinterpret_cast<float*>(static_cast<uint8_t*>(mapped.pData)+5*mapped.RowPitch)+8*2;
        const float expectedX=test==0?9.f:(test==1?5.f:8.f);
        const bool correct=pixel[0]==expectedX && pixel[1]==5.f;
        ctx->Unmap(read.Get(),0);
        Require(correct,"Sky extension replaced an inner winner or used invalid outer motion");
    }
    std::cout<<"5x5/sky extension: stereo boundaries, odd dispatch size, far sky, baseline winner preservation and invalid outer motion passed\n";
}
