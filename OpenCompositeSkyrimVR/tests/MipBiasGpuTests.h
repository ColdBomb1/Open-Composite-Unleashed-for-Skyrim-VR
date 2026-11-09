#pragma once
// Each mip contains its level number. Real PS implicit-LOD sampling establishes
// whether sampler bias and shader SampleBias stack, without game captures.
static void MipBiasGpuTests(ID3D11Device* dev,ID3D11DeviceContext* ctx) {
    constexpr unsigned size=1024,levels=11,outputSize=32;
    std::array<std::vector<float>,levels> pixels;
    std::array<D3D11_SUBRESOURCE_DATA,levels> initial{};
    for(unsigned mip=0;mip<levels;++mip){const unsigned extent=size>>mip;
        pixels[mip].assign(extent*extent,float(mip));initial[mip]={pixels[mip].data(),extent*4,0};}
    D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=size;td.MipLevels=levels;
    td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R32_FLOAT;
    td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;Check(dev->CreateTexture2D(&td,initial.data(),&texture));
    ComPtr<ID3D11ShaderResourceView> srv;Check(dev->CreateShaderResourceView(texture.Get(),nullptr,&srv));
    td.Width=td.Height=outputSize;td.MipLevels=1;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> output;Check(dev->CreateTexture2D(&td,nullptr,&output));
    ComPtr<ID3D11RenderTargetView> rtv;Check(dev->CreateRenderTargetView(output.Get(),nullptr,&rtv));
    td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;Check(dev->CreateTexture2D(&td,nullptr,&staging));
    const char* hlsl=R"(
Texture2D<float> source : register(t0); SamplerState samplerState : register(s0);
cbuffer Params : register(b0) {float4 shaderBias;}
float4 VS(uint id:SV_VertexID):SV_Position {
    return float4(id==2?3:-1,id==1?3:-1,0,1);
}
float PS(float4 position:SV_Position):SV_Target {
    return source.SampleBias(samplerState,position.xy/32.0,shaderBias.x);
})";
    ComPtr<ID3DBlob> vsBlob,psBlob,error;
    Check(D3DCompile(hlsl,strlen(hlsl),"MipBias",nullptr,nullptr,"VS","vs_5_0",0,0,&vsBlob,&error));
    Check(D3DCompile(hlsl,strlen(hlsl),"MipBias",nullptr,nullptr,"PS","ps_5_0",0,0,&psBlob,&error));
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    Check(dev->CreateVertexShader(vsBlob->GetBufferPointer(),vsBlob->GetBufferSize(),nullptr,&vs));
    Check(dev->CreatePixelShader(psBlob->GetBufferPointer(),psBlob->GetBufferSize(),nullptr,&ps));
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.Usage=D3D11_USAGE_DEFAULT;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> cb;Check(dev->CreateBuffer(&bd,nullptr,&cb));
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=true;
    ComPtr<ID3D11RasterizerState> raster;Check(dev->CreateRasterizerState(&rd,&raster));
    ctx->ClearState();ctx->RSSetState(raster.Get());
    D3D11_VIEWPORT viewport{0,0,float(outputSize),float(outputSize),0,1};ctx->RSSetViewports(1,&viewport);
    ctx->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);
    ctx->PSSetShaderResources(0,1,srv.GetAddressOf());ctx->PSSetConstantBuffers(0,1,cb.GetAddressOf());
    const float bias=std::log2(.59f)-1;
    const std::array<std::array<float,2>,4> cases{{{0,0},{0,bias},{bias,0},{bias,bias}}};
    for(bool anisotropic:{false,true}) {
    std::array<float,4> actual{};
    for(unsigned i=0;i<cases.size();++i){
        D3D11_SAMPLER_DESC sd{};sd.Filter=anisotropic?D3D11_FILTER_ANISOTROPIC:D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxAnisotropy=16;sd.ComparisonFunc=D3D11_COMPARISON_NEVER;sd.MaxLOD=10;
        sd.MipLODBias=cases[i][0];ComPtr<ID3D11SamplerState> sampler;
        Check(dev->CreateSamplerState(&sd,&sampler));ctx->PSSetSamplers(0,1,sampler.GetAddressOf());
        const float constants[]{cases[i][1],0,0,0};ctx->UpdateSubresource(cb.Get(),0,nullptr,constants,0,0);
        ctx->Draw(3,0);ctx->CopyResource(staging.Get(),output.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};Check(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));
        actual[i]=reinterpret_cast<const float*>(static_cast<const uint8_t*>(mapped.pData)+16*mapped.RowPitch)[16];
        ctx->Unmap(staging.Get(),0);
        std::cout<<"MIP_BIAS aniso="<<anisotropic<<" sampler="<<cases[i][0]<<" shader="<<cases[i][1]<<" sampledMip="<<actual[i]<<'\n';
    }
    Require(std::abs(actual[0]-5)<.05f,"Unexpected implicit LOD baseline");
    Require(std::abs(actual[2]-actual[1])<.05f,"Sampler and shader bias differ");
    if(!anisotropic) {
        Require(std::abs(actual[1]-(5+bias))<.05f,"Shader bias not applied once");
        Require(std::abs(actual[3]-(5+2*bias))<.05f,"Combined biases did not stack");
    } else {
        // Anisotropic LOD/filter-footprint selection is implementation-dependent.
        // Validate the relevant consequence without assuming trilinear LOD math.
        Require(actual[1]<actual[0]-1 && actual[3]<actual[1]-1,
            "Anisotropic duplicated bias did not select substantially finer mips");
    }
    }
    ctx->ClearState();
}
