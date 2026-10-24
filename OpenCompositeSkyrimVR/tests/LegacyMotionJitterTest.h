#include "../OpenOVR/Compositor/LegacyCameraMotion.h"
// Compile the actual unchanged legacy shader. Check both camera-selected and
// native-selected pixels, both jitter signs, and the original invalid-depth path.
static void LegacyMotionJitterTests(ID3D11Device* dev,ID3D11DeviceContext* ctx)
{
    constexpr unsigned w=17,h=9;
    ComPtr<ID3DBlob> blob,error;
    Check(D3DCompile(kLegacyCameraMotionHLSL,sizeof(kLegacyCameraMotionHLSL)-1,
        "LegacyMotionJitter",nullptr,nullptr,"CS_CameraMV","cs_5_0",
        D3DCOMPILE_ENABLE_STRICTNESS,0,&blob,&error));
    ComPtr<ID3D11ComputeShader> shader;
    Check(dev->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
    struct CB { float matrix[16],size[2];int depthOffset[2];float delta[2],current[2];int mvOffset[2];unsigned use,pad,stats,pad2[3]; } cb{};
    static_assert(sizeof(cb)==128);
    for(unsigned i=0;i<4;++i)cb.matrix[i*5]=1;
    cb.matrix[12]=.004f;cb.matrix[13]=.002f; // Analytic UV camera flow (.002,-.001).
    cb.size[0]=w;cb.size[1]=h;cb.use=1;cb.current[0]=.01f;cb.current[1]=-.02f;
    std::vector<float> z(w*h,.5f),motion(w*h*2);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
        if(!y)z[y*w+x]=0;
        if(x%2) {motion[(y*w+x)*2]=.03f;motion[(y*w+x)*2+1]=-.02f;}
    }
    auto depth=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,z.data(),w*4);
    auto mv=Texture(dev,w,h,DXGI_FORMAT_R32G32_FLOAT,motion.data(),w*8);
    ComPtr<ID3D11ShaderResourceView> ds,ms;
    Check(dev->CreateShaderResourceView(depth.Get(),nullptr,&ds));Check(dev->CreateShaderResourceView(mv.Get(),nullptr,&ms));
    D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R32G32_FLOAT;td.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> out,residual,mask,read;
    Check(dev->CreateTexture2D(&td,nullptr,&out));Check(dev->CreateTexture2D(&td,nullptr,&residual));
    td.Format=DXGI_FORMAT_R32_FLOAT;Check(dev->CreateTexture2D(&td,nullptr,&mask));
    ComPtr<ID3D11UnorderedAccessView> ou,ru,mu;
    Check(dev->CreateUnorderedAccessView(out.Get(),nullptr,&ou));Check(dev->CreateUnorderedAccessView(residual.Get(),nullptr,&ru));
    Check(dev->CreateUnorderedAccessView(mask.Get(),nullptr,&mu));
    td.Format=DXGI_FORMAT_R32G32_FLOAT;td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Check(dev->CreateTexture2D(&td,nullptr,&read));
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(cb);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> constants;Check(dev->CreateBuffer(&bd,nullptr,&constants));
    for(int sign=-1;sign<=1;++sign) {
        const float jitterX=sign*.003f,jitterY=-sign*.005f;
        cb.delta[0]=-jitterX;cb.delta[1]=jitterY;
        ctx->UpdateSubresource(constants.Get(),0,nullptr,&cb,0,0);
        auto* b=constants.Get();ID3D11ShaderResourceView* srvs[]{ds.Get(),ms.Get()};ID3D11UnorderedAccessView* uavs[]{ou.Get(),ru.Get(),mu.Get()};
        ctx->CSSetShader(shader.Get(),nullptr,0);ctx->CSSetShaderResources(0,2,srvs);
        ctx->CSSetUnorderedAccessViews(0,3,uavs,nullptr);ctx->CSSetConstantBuffers(0,1,&b);
        ctx->Dispatch((w+7)/8,(h+7)/8,1);ctx->ClearState();ctx->CopyResource(read.Get(),out.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};Check(ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped));
        bool correct=true;
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            auto* p=reinterpret_cast<float*>(static_cast<uint8_t*>(mapped.pData)+y*mapped.RowPitch)+x*2;
            const float ex=y?((x%2?.03f:.002f)-jitterX):0;
            const float ey=y?((x%2?-.02f:-.001f)-jitterY):0;
            correct=correct && std::abs(p[0]-ex)<2e-6f && std::abs(p[1]-ey)<2e-6f;
        }
        ctx->Unmap(read.Get(),0);Require(correct,"Legacy jitter removal changed selection or used incorrect X/Y signs");
    }
    std::cout<<"Legacy motion jitter removal: native/camera selection, both axis signs, invalid depth passed\n";
}
