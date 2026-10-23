#pragma once
#include "../src/AFWNativeVolumetricBlur.h"
#include "../src/AFWNativeScreenPass.h"

static void NativeVolumetricTests(ID3D11Device* d,ID3D11DeviceContext* c,
    const std::array<afw_compact_trial::Bytes,2>& codes){
    using afw_compact_trial::NativeScreenPass;using afw_compact_trial::NativeVolumetricBlur;using afw_compact_trial::JSON;
    for(UINT w:{128u,1022u,7294u})for(UINT direction=0;direction<2;++direction){
        const UINT h=w==7294?557:31,half=w/2;const bool horizontal=direction==0;
        auto texture=[&](UINT width,DXGI_FORMAT format,const void* data,UINT stride){
            D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=h;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
            td.Format=format;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|(format==DXGI_FORMAT_R24G8_TYPELESS?D3D11_BIND_DEPTH_STENCIL:D3D11_BIND_UNORDERED_ACCESS);
            D3D11_SUBRESOURCE_DATA initial{data,width*stride,0};Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,&initial,&t),"volume image");return t;
        };
        const std::vector<uint16_t> poison(size_t(w)*h,0x6000);const std::vector<uint32_t> poisonDepth(size_t(w)*h,0xffffffffu);
        auto input=texture(w,DXGI_FORMAT_R16_FLOAT,poison.data(),2),output=texture(w,DXGI_FORMAT_R16_FLOAT,poison.data(),2),saved=texture(w,DXGI_FORMAT_R16_FLOAT,poison.data(),2);
        auto nativeDepth=texture(w,DXGI_FORMAT_R24G8_TYPELESS,poisonDepth.data(),4);
        NativeScreenPass::OwnedImage source,target,depth;source.revision=depth.revision=1;
        for(UINT eye=0;eye<2;++eye){std::vector<uint16_t> pixels(size_t(half)*h);std::vector<uint32_t> depths(pixels.size());
            for(UINT y=0;y<h;++y)for(UINT x=0;x<half;++x){pixels[size_t(y)*half+x]=uint16_t(0x2800+(x*37+y*91+eye*1031)%0x1200);
                depths[size_t(y)*half+x]=uint32_t((.2+.1*eye+.03*((x/51+y/31)%2)+.000003*x)*16777215.0)|(0x5au<<24);}
            source.eyes[eye]=texture(half,DXGI_FORMAT_R16_FLOAT,pixels.data(),2);depth.eyes[eye]=texture(half,DXGI_FORMAT_R24G8_TYPELESS,depths.data(),4);
            target.eyes[eye]=texture(half,DXGI_FORMAT_R16_FLOAT,poison.data(),2);
        }
        auto resolve=[&](ID3D11Texture2D* t){return t==input.Get()?source:t==output.Get()?target:t==nativeDepth.Get()?depth:NativeScreenPass::OwnedImage{};};
        Ptr<ID3D11ComputeShader> native;HR(d->CreateComputeShader(codes[direction].data(),codes[direction].size(),nullptr,&native),"native volume shader");
        Ptr<ID3D11ShaderResourceView> srv,zsrv;Ptr<ID3D11UnorderedAccessView> uav;HR(d->CreateShaderResourceView(input.Get(),nullptr,&srv),"volume SRV");
        D3D11_SHADER_RESOURCE_VIEW_DESC zd{};zd.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;zd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;zd.Texture2D.MipLevels=1;
        HR(d->CreateShaderResourceView(nativeDepth.Get(),&zd,&zsrv),"volume depth SRV");HR(d->CreateUnorderedAccessView(output.Get(),nullptr,&uav),"volume UAV");
        const UINT values[]{w,h,w-1,h-1};D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA initial{values};
        Ptr<ID3D11Buffer> parameters;HR(d->CreateBuffer(&bd,&initial,&parameters),"volume params");
        std::span<const uint8_t> bytes{reinterpret_cast<const uint8_t*>(values),sizeof(values)};
        Check(NativeVolumetricBlur::Parameters(bytes,0,1,w,h)&&!NativeVolumetricBlur::Parameters(bytes,0,1,w+1,h),"volume native dimensions");
        c->ClearState();c->CSSetShader(native.Get(),nullptr,0);c->CSSetShaderResources(0,1,srv.GetAddressOf());c->CSSetShaderResources(1,1,zsrv.GetAddressOf());
        c->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);c->CSSetConstantBuffers(1,1,parameters.GetAddressOf());c->CSSetConstantBuffers(13,1,parameters.GetAddressOf());
        const std::string name=horizontal?"volumetric_blur_h":"volumetric_blur_v",hash=horizontal?
            "8925048969d683bfffac58d2b6e2fd048b8c58847bae6fa66418759b57dd7128":"49d07b2de10aac48e585707a0a5e4558a14ccd4c0a297dc4974cd6a63be9950f";
        const JSON command={{"kind","Dispatch"},{"groups",horizontal?std::array<UINT,3>{(w+231)/232,h,1}:std::array<UINT,3>{w,(h+231)/232,1}}};
        NativeScreenPass reference,producer(false);NativeVolumetricBlur blur;
        Check(blur.Prepare(d,native.Get(),codes[direction],horizontal),"volume region preparation");
        Check(reference.ReplayCompute(c,name,hash,command,w,h,resolve),"volume independent reference");
        Check(producer.ReplayCompute(c,name,hash,command,w,h,resolve,[&](UINT eye){return blur.Draw(c,eye,w,h);}),"volume region dispatch");
        Check(producer.Export(c,name,resolve)&&reference.Capture(c,name,resolve),"volume export and capture");
        Check(producer.Report()["depthInputCopies"].get<UINT>()==2&&reference.Report()["depthInputCopies"].get<UINT>()==2,"owned depth input bridges counted");
        const auto results=reference.Results(c);for(const auto& row:results[0]["results"]){
            if(row["comparison"]["changedBytes"]!=0)std::cerr<<"volume w="<<w<<" horizontal="<<horizontal<<" "<<row.dump()<<'\n';
            Check(row["available"]==true&&row["comparison"]["changedBytes"]==0,"volume exact byte comparison");}
        Check(afw_native_mirror::ImageComparison::Compare(c,output.Get(),saved.Get())["changedBytes"]==0,"volume native output untouched");
        Check(afw_native_mirror::ImageComparison::Compare(c,input.Get(),saved.Get())["changedBytes"]==0,"volume native input untouched");
        Ptr<ID3D11ShaderResourceView> restoredDepth;c->CSGetShaderResources(1,1,&restoredDepth);Check(restoredDepth==zsrv,"volume depth input restored");
        Ptr<ID3D11Buffer> restored;c->CSGetConstantBuffers(13,1,&restored);Check(restored==parameters,"volume constant range restored");
        auto bad=codes[direction];bad[4]^=1;Check(!blur.Prepare(d,native.Get(),bad,horizontal),"volume cached source identity checked");
        const auto groups=NativeVolumetricBlur::Groups(horizontal,w,h);Check(groups[0]==(horizontal?(half+231)/232:half)&&groups[1]==(horizontal?h:(h+231)/232),"volume half-region work");
    }
    c->ClearState();
}

static void NativeVolumetricRasterTests(ID3D11Device* d,ID3D11DeviceContext* c){
    using afw_compact_trial::NativeScreenPass;using afw_compact_trial::JSON;
    Includes inc;constexpr UINT w=98,h=31,half=w/2;
    auto texture=[&](UINT width,const std::vector<F4>& data){D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=h;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;D3D11_SUBRESOURCE_DATA init{data.data(),width*16,0};
        Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,&init,&t),"volume raster image");return t;};
    auto vertex=Compile(inc,"float4 main(uint id:SV_VertexID):SV_Position{float2 p[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};return float4(p[id],0,1);}",0,{},"vs_5_0");
    auto pixel=Compile(inc,"Texture2D<float4> T:register(t0);float4 main(float4 p:SV_Position):SV_Target{return T.Load(int3(p.xy,0));}",0,{},"ps_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;HR(d->CreateVertexShader(vertex->GetBufferPointer(),vertex->GetBufferSize(),nullptr,&vs),"volume raster VS");
    HR(d->CreatePixelShader(pixel->GetBufferPointer(),pixel->GetBufferSize(),nullptr,&ps),"volume raster PS");
    const std::vector<F4> poison(w*h,{99,99,99,99});auto input=texture(w,poison),output=texture(w,poison),saved=texture(w,poison);
    Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11RenderTargetView> rtv;HR(d->CreateShaderResourceView(input.Get(),nullptr,&srv),"volume raster SRV");HR(d->CreateRenderTargetView(output.Get(),nullptr,&rtv),"volume raster RTV");
    for(bool composite:{false,true}){
        NativeScreenPass::OwnedImage source,target;source.revision=1;
        for(UINT eye=0;eye<2;++eye){source.eyes[eye]=texture(half,std::vector<F4>(half*h,{float(2+eye),4,0,1}));target.eyes[eye]=texture(half,std::vector<F4>(half*h,{float(10+eye),0,0,1}));}
        auto resolve=[&](ID3D11Texture2D* t){return t==input.Get()?source:t==output.Get()?target:NativeScreenPass::OwnedImage{};};
        D3D11_BLEND_DESC bd{};auto& blend=bd.RenderTarget[0];blend.RenderTargetWriteMask=15;blend.BlendEnable=composite;
        blend.SrcBlend=blend.DestBlend=blend.SrcBlendAlpha=blend.DestBlendAlpha=D3D11_BLEND_ONE;blend.BlendOp=blend.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        Ptr<ID3D11BlendState> bs;HR(d->CreateBlendState(&bd,&bs),"volume raster blend");D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
        Ptr<ID3D11RasterizerState> rs;HR(d->CreateRasterizerState(&rd,&rs),"volume raster RS");c->ClearState();c->RSSetState(rs.Get());c->OMSetBlendState(bs.Get(),nullptr,UINT_MAX);
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->PSSetShaderResources(0,1,srv.GetAddressOf());c->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);const D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};c->RSSetViewports(1,&vp);
        const char* name=composite?"volumetric_composite":"volumetric_apply";const JSON state={{"ps",{{"sha256","fixture"},{"bindings",JSON::array({{{"type",2},{"slot",0}}})}}}};
        const JSON command={{"kind",3},{"count",3},{"instances",1},{"start",0},{"firstInstance",0}};NativeScreenPass reference,producer(false);
        Check(reference.Replay(c,name,state,command,{},0,w,h,resolve),"volume raster reference");
        Check(producer.Replay(c,name,state,command,{},0,w,h,resolve,[&](UINT){c->Draw(3,0);return true;}),"volume raster producer");
        Check(producer.Export(c,name,resolve)&&reference.Capture(c,name,resolve),"volume raster export");
        const auto results=reference.Results(c);for(const auto& r:results[0]["results"])Check(r["comparison"]["changedBytes"]==0,"volume raster exact");
        for(UINT eye=0;eye<2;++eye){auto expected=texture(half,std::vector<F4>(half*h,{float(composite?12+2*eye:2+eye),4,0,float(composite?2:1)}));
            Check(afw_native_mirror::ImageComparison::Compare(c,target.eyes[eye].Get(),expected.Get())["changedBytes"]==0,"volume raster expected contents");}
        Check(afw_native_mirror::ImageComparison::Compare(c,output.Get(),saved.Get())["changedBytes"]==0,"volume raster native output untouched");
    }c->ClearState();
}
