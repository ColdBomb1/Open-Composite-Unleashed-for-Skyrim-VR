#pragma once
#include "../src/AFWNativeWaterControl.h"

static void NativeWaterControlTests(ID3D11Device* d,ID3D11DeviceContext* c){
    using Control=afw_compact_trial::NativeWaterControl;
    using JSON=afw_compact_trial::JSON;
    constexpr UINT w=49,h=31;
    Includes inc;
    auto code=Compile(inc,R"(float4 main(uint id:SV_VertexID):SV_Position{float2 p[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};return float4(p[id],0,1);})",0,{},"vs_5_0");
    Ptr<ID3D11VertexShader> vs;HR(d->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs),"control VS");
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;dd.DepthFunc=D3D11_COMPARISON_LESS;
    Ptr<ID3D11DepthStencilState> depth;HR(d->CreateDepthStencilState(&dd,&depth),"control depth");
    D3D11_TEXTURE2D_DESC zd{};zd.Width=2*w;zd.Height=h;zd.ArraySize=zd.MipLevels=zd.SampleDesc.Count=1;
    zd.Format=DXGI_FORMAT_R24G8_TYPELESS;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> nativeDepth,ownedDepth;Ptr<ID3D11DepthStencilView> nativeZ,ownedZ;
    HR(d->CreateTexture2D(&zd,nullptr,&nativeDepth),"native control depth");HR(d->CreateTexture2D(&zd,nullptr,&ownedDepth),"owned control depth");
    D3D11_DEPTH_STENCIL_VIEW_DESC zv{};zv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;zv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    HR(d->CreateDepthStencilView(nativeDepth.Get(),&zv,&nativeZ),"native control DSV");HR(d->CreateDepthStencilView(ownedDepth.Get(),&zv,&ownedZ),"owned control DSV");
    c->ClearDepthStencilView(nativeZ.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,0,0);
    c->ClearDepthStencilView(ownedZ.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,.5f,0);
    const std::array<Ptr<ID3D11Texture2D>,2> ownedDepths{ownedDepth,ownedDepth};
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"control raster");
    auto texture=[&](UINT width,const std::vector<std::array<float,4>>& pixels){
        D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{pixels.data(),width*16,0};Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,&data,&t),"control image");return t;};
    for(bool blend:{false,true})for(bool odd:{false,true}){
        const std::string stage=blend?"water_blend":"water_material";
        const UINT inputWidth=odd?w:2*w,eyeWidth=(inputWidth+1)/2;
        std::vector<std::array<float,4>> nativePixels(inputWidth*h,{99,99,99,1}),empty(2*w*h,{-1,-1,-1,1}),eyeEmpty(w*h,{-1,-1,-1,1});
        auto input=texture(inputWidth,nativePixels),output=texture(2*w,empty),output2=texture(2*w,empty);
        Control::OwnedImage source,target,target2;
        for(UINT eye=0;eye<2;++eye){std::vector<std::array<float,4>> p(eyeWidth*h);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<eyeWidth;++x)p[y*eyeWidth+x]={float(eye+1),float(x)/32,float(y)/32,1};
            source.eyes[eye]=texture(eyeWidth,p);target.eyes[eye]=texture(w,eyeEmpty);target2.eyes[eye]=texture(w,eyeEmpty);
        }source.revision=target.revision=1;
        auto resolver=[&](ID3D11Texture2D* t){return t==input.Get()?source:t==output.Get()?target:t==output2.Get()?target2:Control::OwnedImage{};};
        const std::string resultType=blend?"struct O {float4 a:SV_Target0;float4 b:SV_Target1;};O":"float4";
        const auto psCode=Compile(inc,std::string("Texture2D<float4> a:register(t0);")+resultType+" main(float4 p:SV_Position)"+(blend?"":":SV_Target")+
            "{if((uint(p.y)&1)==0)discard;float4 v=a.Load(int3(uint(p.x)/"+(odd?"2":"1")+",uint(p.y),0))+float4(.125,0,0,0);"+
            (blend?"O o;o.a=v;o.b=v;return o;}":"return v;}"),0,{},"ps_5_0");
        Ptr<ID3D11PixelShader> ps;HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"control PS");
        Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11RenderTargetView> rt,rt2;
        HR(d->CreateShaderResourceView(input.Get(),nullptr,&srv),"control SRV");HR(d->CreateRenderTargetView(output.Get(),nullptr,&rt),"control RTV");
        HR(d->CreateRenderTargetView(output2.Get(),nullptr,&rt2),"control secondary RTV");
        c->ClearState();c->OMSetDepthStencilState(depth.Get(),0);c->RSSetState(raster.Get());c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);const D3D11_VIEWPORT vp{0,0,float(2*w),float(h),0,1};c->RSSetViewports(1,&vp);
        ID3D11RenderTargetView* raw[]{rt.Get(),rt2.Get()};c->OMSetRenderTargets(blend?2:1,raw,nativeZ.Get());c->PSSetShaderResources(0,1,srv.GetAddressOf());
        const JSON state={{"ps",{{"sha256","fixture"},{"bindings",JSON::array({{{"type",2},{"slot",0}}})}}}};
        const JSON command={{"kind",3},{"count",3},{"instances",1},{"start",0},{"firstInstance",0}};
        Control audit;
        Check(audit.Replay(c,stage,state,command,ownedDepths,1,2*w,h,resolver),audit.Report().dump().c_str());
        const auto copies=audit.Report()["imageCopies"];
        Check(audit.Replay(c,stage,state,command,ownedDepths,1,2*w,h,resolver),"cached input replay");
        Check(audit.Report()["imageCopies"]==copies,"stable input revision avoids redundant copies");
        Check(audit.Report()["depthCopies"]==1,"owned depth copied once per revision");
        std::vector<std::array<float,4>> changed(eyeWidth*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<eyeWidth;++x)changed[y*eyeWidth+x]={1.25f,float(x)/32,float(y)/32,1};
        c->UpdateSubresource(source.eyes[0].Get(),0,nullptr,changed.data(),eyeWidth*16,0);++source.revision;
        Check(audit.Replay(c,stage,state,command,ownedDepths,1,2*w,h,resolver),"new input revision replay");
        Check(audit.Report()["imageCopies"].get<UINT>()>copies.get<UINT>(),"new input revision is refreshed");
        for(UINT eye=0;eye<2;++eye){std::vector<std::array<float,4>> expected(w*h);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const UINT local=odd?(eye*w+x)/2-eye*(inputWidth/2):x;
                expected[y*w+x]=(y&1)?std::array<float,4>{float(eye+1)+.125f+(eye?0:.25f),float(local)/32,float(y)/32,1}:std::array<float,4>{-1,-1,-1,1};}
            c->UpdateSubresource(target.eyes[eye].Get(),0,nullptr,expected.data(),w*16,0);
            c->UpdateSubresource(target2.eyes[eye].Get(),0,nullptr,expected.data(),w*16,0);
        }
        Check(audit.Capture(c,stage,resolver),"capture water control");
        auto result=audit.Results(c);Check(result.size()==1&&result[0]["draws"]==3,"all water draws replayed");
        for(auto& row:result[0]["results"])Check(row["available"]==true&&row["comparison"]["changedBytes"]==0,"owned inputs and original shader agree per eye, including odd overlap");
        Ptr<ID3D11ShaderResourceView> restored;c->PSGetShaderResources(0,1,&restored);Check(restored==srv,"native input restored");
        Ptr<ID3D11RenderTargetView> restoredRT;Ptr<ID3D11DepthStencilView> restoredZ;c->OMGetRenderTargets(1,&restoredRT,&restoredZ);
        Check(restoredRT==rt&&restoredZ==nativeZ,"native output and depth restored");
        Ptr<ID3D11RasterizerState> restoredRS;c->RSGetState(&restoredRS);Check(restoredRS==raster,"scissor state restored");
        auto originalOutput=texture(2*w,empty),originalInput=texture(inputWidth,nativePixels);
        Check(afw_native_mirror::ImageComparison::Compare(c,output.Get(),originalOutput.Get())["changedBytes"]==0,"native output never modified");
        Check(afw_native_mirror::ImageComparison::Compare(c,input.Get(),originalInput.Get())["changedBytes"]==0,"native input never modified");
        afw_compact_trial::NativeWaterPass producer(false);
        auto oneCamera=[&](UINT){c->Draw(3,0);return true;};
        Check(producer.Replay(c,stage,state,command,ownedDepths,1,2*w,h,resolver,oneCamera),"one-camera native sampling producer");
        Check(producer.Report()["depthCopies"]==0&&producer.Report()["oneCameraPerDraw"]==true,"producer borrows read-only owned depth");
        Check(producer.Stages()[0]["referenceDraws"]==0&&producer.Stages()[0]["cameraDraws"]==2,"producer is separate from reference replay");
        std::array<Ptr<ID3D11Texture2D>,2> saved,saved2;
        for(UINT eye=0;eye<2;++eye){
            saved[eye]=afw_compact_trial::Scratch(d,target.eyes[eye].Get());c->CopyResource(saved[eye].Get(),target.eyes[eye].Get());
            saved2[eye]=afw_compact_trial::Scratch(d,target2.eyes[eye].Get());c->CopyResource(saved2[eye].Get(),target2.eyes[eye].Get());
            c->UpdateSubresource(target.eyes[eye].Get(),0,nullptr,eyeEmpty.data(),w*16,0);
            c->UpdateSubresource(target2.eyes[eye].Get(),0,nullptr,eyeEmpty.data(),w*16,0);
        }
        Check(producer.Export(c,stage,resolver),"only producer images may be exported");
        for(UINT eye=0;eye<2;++eye){
            Check(afw_native_mirror::ImageComparison::Compare(c,target.eyes[eye].Get(),saved[eye].Get())["changedBytes"]==0,"producer output exact");
            if(blend)Check(afw_native_mirror::ImageComparison::Compare(c,target2.eyes[eye].Get(),saved2[eye].Get())["changedBytes"]==0,"producer history output exact");
        }
        Check(afw_native_mirror::ImageComparison::Compare(c,output.Get(),originalOutput.Get())["changedBytes"]==0,"producer export never writes native output");
        Check(!audit.Export(c,stage,resolver),"reference export forbidden");
        Control missing;auto unowned=[&](ID3D11Texture2D* t){return t==output.Get()?target:Control::OwnedImage{};};
        if(!odd)Check(!missing.Replay(c,stage,state,command,ownedDepths,1,2*w,h,unowned),"unowned full-screen input rejected");
        Control wrong;Check(wrong.Replay(c,stage,state,command,ownedDepths,1,2*w,h,resolver),"negative comparison replay");
        c->UpdateSubresource(target.eyes[0].Get(),0,nullptr,eyeEmpty.data(),w*16,0);
        Check(wrong.Capture(c,stage,resolver),"negative comparison capture");
        Check(wrong.Results(c)[0]["results"][0]["comparison"]["changedBytes"].get<UINT>()>0,"bad producer remains a reported mismatch");
    }c->ClearState();
}
