// Exercise the compositor's actual shader with odd dimensions and stereo depth.
#include "../OpenOVR/Compositor/TemporalMVDilation.h"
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
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            unsigned expectedX=x,expectedY=y;
            // Only non-sky samples are the three explicit foreground points.
            if(!eye && x>=w-3 && y>=3 && y<=7) {expectedX=w-1;expectedY=5;}
            if(eye && x<=2 && y>=3 && y<=7) {expectedX=0;expectedY=5;}
            if(eye && x>=7 && x<=11 && y<=4) {expectedX=9;expectedY=2;}
            auto* pixel=reinterpret_cast<float*>(static_cast<uint8_t*>(mapped.pData)+y*mapped.RowPitch)+x*2;
            correct=correct && pixel[0]==float(expectedX) && pixel[1]==float(expectedY);
        }
        ctx->Unmap(read.Get(),0);
        Require(correct,"Dilation lost foreground coverage, sampled across stereo seam, or changed sky-only pixels");
    }
    std::cout<<"5x5 motion dilation: both depth offsets, eye boundaries, odd dispatch size and sky-only pixels passed\n";
}
