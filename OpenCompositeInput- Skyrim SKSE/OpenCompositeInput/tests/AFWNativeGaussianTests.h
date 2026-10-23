#pragma once
#include "../src/AFWNativeGaussian.h"
#include "../src/AFWNativeScreenPass.h"

static void NativeGaussianTests(ID3D11Device* d,ID3D11DeviceContext* c,
    const std::array<afw_compact_trial::Bytes,2>& codes){
    using afw_compact_trial::NativeScreenPass;
    using afw_compact_trial::NativeGaussian;
    using afw_compact_trial::JSON;
    for(UINT w:{64u,511u,3647u})for(UINT direction=0;direction<2;++direction){
        const UINT h=w==3647?557:31,half=(w+1)/2;const bool horizontal=direction==0;
        auto texture=[&](UINT width,const std::vector<uint16_t>& pixels){
            D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=h;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
            td.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
            D3D11_SUBRESOURCE_DATA data{pixels.data(),width*8,0};Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,&data,&t),"Gaussian image");return t;
        };
        const std::vector<uint16_t> poison(size_t(w)*h*4,0x6000);
        auto input=texture(w,poison),output=texture(w,poison),saved=texture(w,poison);
        NativeScreenPass::OwnedImage source,target;source.revision=1;
        for(UINT eye=0;eye<2;++eye){std::vector<uint16_t> pixels(size_t(half)*h*4);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<half;++x)for(UINT k=0;k<4;++k)
                pixels[(size_t(y)*half+x)*4+k]=k==3?0x3c00:uint16_t(0x2800+((x*37+y*91+k*613+eye*1031)%0x1200));
            source.eyes[eye]=texture(half,pixels);target.eyes[eye]=texture(half,std::vector<uint16_t>(pixels.size(),0x6000));}
        auto resolve=[&](ID3D11Texture2D* t){return t==input.Get()?source:t==output.Get()?target:NativeScreenPass::OwnedImage{};};
        Ptr<ID3D11ComputeShader> native;HR(d->CreateComputeShader(codes[direction].data(),codes[direction].size(),nullptr,&native),"native Gaussian shader");
        Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11UnorderedAccessView> uav;HR(d->CreateShaderResourceView(input.Get(),nullptr,&srv),"Gaussian SRV");
        HR(d->CreateUnorderedAccessView(output.Get(),nullptr,&uav),"Gaussian UAV");
        const float values[]{1.f/w,1.f/h,0,0,1.f-1.f/w,1.f-1.f/h,0,0};
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=32;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA initial{values};
        Ptr<ID3D11Buffer> parameters;HR(d->CreateBuffer(&bd,&initial,&parameters),"Gaussian params");
        std::span<const uint8_t> bytes{reinterpret_cast<const uint8_t*>(values),sizeof(values)};
        Check(NativeGaussian::Parameters(bytes,0,2,w,h),"native Gaussian dimensions accepted");
        Check(!NativeGaussian::Parameters(bytes,0,2,w+1,h),"stale native Gaussian dimensions rejected");
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD=D3D11_FLOAT32_MAX;Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"Gaussian sampler");
        c->ClearState();c->CSSetShader(native.Get(),nullptr,0);c->CSSetShaderResources(0,1,srv.GetAddressOf());c->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);
        c->CSSetConstantBuffers(0,1,parameters.GetAddressOf());c->CSSetConstantBuffers(13,1,parameters.GetAddressOf());c->CSSetSamplers(0,1,sampler.GetAddressOf());
        const std::string name=horizontal?"ssr_blur_h":"ssr_blur_v",hash=horizontal?
            "514b24ca90c4e4cd804981e4fb027e05c0227e4b3c3fe52e34d3a99d86494bd2":"7f319d9761ae91b57a8a039b619d94a95458e8cb9d914928708dc2b54d3d7edc";
        const JSON command={{"kind","Dispatch"},{"groups",horizontal?std::array<UINT,3>{(w+959)/960,h,1}:std::array<UINT,3>{w,(h+539)/540,1}}};
        NativeScreenPass reference,producer(false);NativeGaussian gaussian;
        Check(gaussian.Prepare(d,native.Get(),codes[direction],horizontal),"native coordinate Gaussian preparation");
        Check(reference.ReplayCompute(c,name,hash,command,2*w,2*h,resolve),"independent native Gaussian reference");
        Check(producer.ReplayCompute(c,name,hash,command,2*w,2*h,resolve,[&](UINT eye){return gaussian.Draw(c,eye,w,h);}),"eye-only Gaussian dispatch");
        Check(producer.Export(c,name,resolve),"Gaussian producer export");
        Check(reference.Capture(c,name,resolve),"Gaussian result capture");
        const auto results=reference.Results(c);
        for(const auto& row:results[0]["results"]){
            if(!row["available"].get<bool>()||row["comparison"]["changedBytes"]!=0){std::cerr<<"native Gaussian w="<<w<<" horizontal="<<horizontal<<" "<<row.dump()<<'\n';}
            Check(row["available"]==true&&row["comparison"]["changedBytes"]==0,"Gaussian exact byte comparison");
        }
        Check(producer.Stages()[0]["cameraDispatches"]==2&&producer.Stages()[0]["referenceDispatches"]==0,"Gaussian single-eye work count");
        Check(producer.Report()["readbackBytes"]==0&&producer.Report()["nativeColorSeeds"]==0,"Gaussian no diagnostic input");
        Check(afw_native_mirror::ImageComparison::Compare(c,output.Get(),saved.Get())["changedBytes"]==0,"native Gaussian output untouched");
        Check(afw_native_mirror::ImageComparison::Compare(c,input.Get(),saved.Get())["changedBytes"]==0,"native Gaussian input untouched");
        Ptr<ID3D11ComputeShader> restored;c->CSGetShader(&restored,nullptr,nullptr);Check(restored==native,"Gaussian shader restored");
        Ptr<ID3D11Buffer> restoredParameters;c->CSGetConstantBuffers(13,1,&restoredParameters);Check(restoredParameters==parameters,"Gaussian private constant binding restored");
        auto bad=codes[direction];bad[4]^=1;NativeGaussian rejected;Check(!rejected.Prepare(d,native.Get(),bad,horizontal),"changed Gaussian code rejected");
        Check(!gaussian.Prepare(d,native.Get(),bad,horizontal),"cached Gaussian still validates source identity");
        const auto groups=NativeGaussian::Groups(horizontal,w,h);
        Check(groups[0]==(horizontal?(half+959)/960:half)&&groups[1]==(horizontal?h:(h+539)/540),"Gaussian dispatch covers only eye region and halo");
    }c->ClearState();
}
