#pragma once
#include "../src/AFWNativeScreenPass.h"

static void NativeReflectionTests(ID3D11Device* d,ID3D11DeviceContext* c){
    using Pass=afw_compact_trial::NativeScreenPass;
    using JSON=afw_compact_trial::JSON;
    Includes inc;
    auto vertex=Compile(inc,R"(float4 main(uint id:SV_VertexID):SV_Position{float2 p[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};return float4(p[id],0,1);})",0,{},"vs_5_0");
    Ptr<ID3D11VertexShader> vs;HR(d->CreateVertexShader(vertex->GetBufferPointer(),vertex->GetBufferSize(),nullptr,&vs),"reflection VS");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"reflection raster");
    for(UINT width:{7u,8u})for(UINT ratio:{1u,2u}){
        constexpr UINT height=5;const UINT inputWidth=width*ratio,half=(inputWidth+1)/2,outHalf=(width+1)/2;
        auto create=[&](UINT w,const std::vector<uint32_t>& pixels){
            D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
            td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET|D3D11_BIND_UNORDERED_ACCESS;
            D3D11_SUBRESOURCE_DATA initial{pixels.data(),w*4,0};Ptr<ID3D11Texture2D> t;
            HR(d->CreateTexture2D(&td,&initial,&t),"reflection texture");return t;
        };
        std::vector<uint32_t> poison(inputWidth*height,0xffabcdef),empty(width*height,0xff556677);
        auto input=create(inputWidth,poison),output=create(width,empty),nativeSaved=create(width,empty),inputSaved=create(inputWidth,poison);
        Pass::OwnedImage source,target;std::array<std::vector<uint32_t>,2> sourcePixels;
        for(UINT eye=0;eye<2;++eye){sourcePixels[eye].resize(half*height);
            for(UINT y=0;y<height;++y)for(UINT x=0;x<half;++x)sourcePixels[eye][y*half+x]=0xff000000u|((eye+1)*60)<<16|(y*20)<<8|(x*10+3);
            source.eyes[eye]=create(half,sourcePixels[eye]);target.eyes[eye]=create(outHalf,std::vector<uint32_t>(outHalf*height));
        }source.revision=1;
        auto resolve=[&](ID3D11Texture2D* t){return t==input.Get()?source:t==output.Get()?target:Pass::OwnedImage{};};
        auto expect=[&](UINT eye,bool blur){
            std::vector<uint32_t> packed(inputWidth*height),pixels(outHalf*height);
            for(UINT i=0;i<2;++i){const UINT from=i?eye:1-eye;
                for(UINT y=0;y<height;++y)for(UINT x=0;x<half;++x)packed[y*inputWidth+from*(inputWidth/2)+x]=sourcePixels[from][y*half+x];}
            for(UINT y=0;y<height;++y)for(UINT x=0;x<outHalf;++x){UINT at=(eye*(width/2)+x)*ratio;
                if(blur)at=(std::min)(at+1,inputWidth-1);pixels[y*outHalf+x]=packed[y*inputWidth+at];}
            return create(outHalf,pixels);
        };
        auto psCode=Compile(inc,"Texture2D<float4> a:register(t0);float4 main(float4 p:SV_Position):SV_Target{return a.Load(int3(uint(p.x)*"+std::to_string(ratio)+",uint(p.y),0));}",0,{},"ps_5_0");
        Ptr<ID3D11PixelShader> ps;HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"reflection PS");
        Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11RenderTargetView> rtv;Ptr<ID3D11UnorderedAccessView> uav;
        HR(d->CreateShaderResourceView(input.Get(),nullptr,&srv),"reflection SRV");HR(d->CreateRenderTargetView(output.Get(),nullptr,&rtv),"reflection RTV");
        HR(d->CreateUnorderedAccessView(output.Get(),nullptr,&uav),"reflection UAV");
        const JSON state={{"ps",{{"sha256","reflection_fixture"},{"bindings",JSON::array({{{"type",2},{"slot",0}}})}}}};
        const JSON command={{"kind",3},{"count",3},{"instances",1},{"start",0},{"firstInstance",0}};
        for(const char* name:{"normal_downsample","ssr_raytrace"}){
            c->ClearState();c->RSSetState(raster.Get());c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
            c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);const D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};c->RSSetViewports(1,&vp);
            c->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);c->PSSetShaderResources(0,1,srv.GetAddressOf());
            Pass reference,producer(false);
            Check(reference.Replay(c,name,state,command,{},0,2*width,2*height,resolve),"reflection independent reference");
            Check(producer.Replay(c,name,state,command,{},0,2*width,2*height,resolve,[&](UINT){c->Draw(3,0);return true;}),"reflection producer");
            Check(producer.Export(c,name,resolve),"reflection odd output export");
            for(UINT eye=0;eye<2;++eye)Check(afw_native_mirror::ImageComparison::Compare(c,target.eyes[eye].Get(),expect(eye,false).Get())["changedBytes"]==0,"exact eye output including overlapping center");
            Check(reference.Capture(c,name,resolve),"reflection capture");
            auto referenceResults=reference.Results(c);for(auto& row:referenceResults[0]["results"])Check(row["comparison"]["changedBytes"]==0,"reflection matched reference");
            Check(afw_native_mirror::ImageComparison::Compare(c,output.Get(),nativeSaved.Get())["changedBytes"]==0,"reflection leaves native output unchanged");
            Check(afw_native_mirror::ImageComparison::Compare(c,input.Get(),inputSaved.Get())["changedBytes"]==0,"reflection leaves native source unchanged");
            Ptr<ID3D11ShaderResourceView> restored;c->PSGetShaderResources(0,1,&restored);Check(restored==srv,"reflection restores native SRV");
            Check(producer.Report()["readbackBytes"]==0&&producer.Report()["nativeColorSeeds"]==0,"producer contains no reference readback or seed");
            Check(!reference.Export(c,name,resolve),"reflection diagnostic cannot export");
        }
        for(const char* name:{"ssr_blur_h","ssr_blur_v"}){
            auto csCode=Compile(inc,"Texture2D<float4> a:register(t0);RWTexture2D<float4> b:register(u0);[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){if(p.x<"+std::to_string(width)+" && p.y<5)b[p.xy]=a.Load(int3(min(p.x*"+std::to_string(ratio)+"+1,"+std::to_string(inputWidth-1)+"),p.y,0));}",0,{},"cs_5_0");
            Ptr<ID3D11ComputeShader> cs;HR(d->CreateComputeShader(csCode->GetBufferPointer(),csCode->GetBufferSize(),nullptr,&cs),"reflection compute");
            c->ClearState();c->CSSetShader(cs.Get(),nullptr,0);c->CSSetShaderResources(0,1,srv.GetAddressOf());c->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);
            const JSON dispatch={{"kind","Dispatch"},{"groups",{1,1,1}}};Pass reference;
            Check(reference.ReplayCompute(c,name,"blur_fixture",dispatch,2*width,2*height,resolve),"native blur control");
            for(UINT eye=0;eye<2;++eye)target.eyes[eye]=expect(eye,true);
            Check(reference.Capture(c,name,resolve),"blur candidate capture");
            auto results=reference.Results(c);for(auto& row:results[0]["results"])Check(row["comparison"]["changedBytes"]==0,"blur matched reference");
            Check(results[0]["referenceDispatches"]==2,"both independent blur eye references");
            Check(afw_native_mirror::ImageComparison::Compare(c,output.Get(),nativeSaved.Get())["changedBytes"]==0,"blur reference leaves native output unchanged");
            Ptr<ID3D11UnorderedAccessView> restored;c->CSGetUnorderedAccessViews(0,1,&restored);Check(restored==uav,"blur restores UAV");
            Pass wrong;Check(wrong.ReplayCompute(c,name,"blur_fixture",dispatch,2*width,2*height,resolve),"negative blur control");
            target.eyes[0]=create(outHalf,std::vector<uint32_t>(outHalf*height));
            Check(wrong.Capture(c,name,resolve),"negative blur capture");Check(wrong.Results(c)[0]["results"][0]["comparison"]["changedBytes"].get<UINT>()>0,"blur mismatch stays visible");
            Pass producer(false);Check(!producer.ReplayCompute(c,name,"blur_fixture",dispatch,2*width,2*height,resolve),"diagnostic dispatch cannot route to producer");
        }
    }c->ClearState();
}
