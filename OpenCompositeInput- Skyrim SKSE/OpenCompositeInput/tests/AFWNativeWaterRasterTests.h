#pragma once
#include "../src/AFWNativeWaterRaster.h"

static void NativeWaterRasterTests(ID3D11Device* d,ID3D11DeviceContext* c,bool r32){
    constexpr UINT w=49,h=31;
    Includes inc;
    const std::string vsSource=R"(
float4 main(uint id:SV_VertexID):SV_Position {
    const float3 p[3]={float3(-.91,-.83,.073),float3(.87,-.63,.714),float3(-.23,.91,.381)};
    float3 v=p[id];v.x=v.x*.5+(AFW_COMPACT_EYE==0?-.5:.5);return float4(v,1);
})";
    const std::string psSource=R"(
float4 main(float4 p:SV_Position):SV_Target {
    p.x-=AFW_COMPACT_EYE*49;
    return float4(frac(p.x/17),p.z,frac(p.y/13),1);
})";
    std::array<Ptr<ID3D11VertexShader>,2> vs;
    std::array<Ptr<ID3D11PixelShader>,2> ps;
    for(UINT eye=0;eye<2;++eye){
        auto v=Compile(inc,vsSource,int(eye),{},"vs_5_0");auto p=Compile(inc,psSource,int(eye),{},"ps_5_0");
        HR(d->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs[eye]),"water VS");
        HR(d->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps[eye]),"water PS");
    }
    D3D11_TEXTURE2D_DESC td{};td.Width=2*w;td.Height=h;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
    td.Format=r32?DXGI_FORMAT_R32_TYPELESS:DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> depth,compactDepth;HR(d->CreateTexture2D(&td,nullptr,&depth),"native water depth");
    td.Width=w;HR(d->CreateTexture2D(&td,nullptr,&compactDepth),"compact water depth");
    D3D11_DEPTH_STENCIL_VIEW_DESC zd{};zd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    zd.Format=r32?DXGI_FORMAT_D32_FLOAT:DXGI_FORMAT_D24_UNORM_S8_UINT;
    Ptr<ID3D11DepthStencilView> z,compactZ;HR(d->CreateDepthStencilView(depth.Get(),&zd,&z),"native water DSV");
    HR(d->CreateDepthStencilView(compactDepth.Get(),&zd,&compactZ),"compact water DSV");
    td.Width=2*w;td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    Ptr<ID3D11Texture2D> reference,compact;Ptr<ID3D11RenderTargetView> rt,compactRT;
    HR(d->CreateTexture2D(&td,nullptr,&reference),"native water color");HR(d->CreateRenderTargetView(reference.Get(),nullptr,&rt),"native water RTV");
    td.Width=w;HR(d->CreateTexture2D(&td,nullptr,&compact),"compact water color");HR(d->CreateRenderTargetView(compact.Get(),nullptr,&compactRT),"compact water RTV");
    D3D11_DEPTH_STENCIL_DESC ds{};ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;ds.DepthFunc=D3D11_COMPARISON_ALWAYS;
    Ptr<ID3D11DepthStencilState> write,equal;HR(d->CreateDepthStencilState(&ds,&write),"water depth write");
    ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;ds.DepthFunc=D3D11_COMPARISON_EQUAL;
    HR(d->CreateDepthStencilState(&ds,&equal),"water EQUAL");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"water raster");
    c->ClearState();c->RSSetState(raster.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D11_VIEWPORT nativeVP{0,0,float(2*w),float(h),0,1},compactVP{0,0,float(w),float(h),0,1};
    const D3D11_RECT sc{0,0,LONG(w),LONG(h)};
    c->RSSetViewports(1,&nativeVP);c->OMSetRenderTargets(0,nullptr,z.Get());c->OMSetDepthStencilState(write.Get(),0);
    c->ClearDepthStencilView(z.Get(),r32?D3D11_CLEAR_DEPTH:D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
    for(auto& shader:vs){c->VSSetShader(shader.Get(),nullptr,0);c->Draw(3,0);}
    c->OMSetRenderTargets(0,nullptr,nullptr);
    auto depthBefore=afw_compact_trial::Scratch(d,depth.Get());c->CopyResource(depthBefore.Get(),depth.Get());
    afw_compact_trial::NativeWaterRaster bridge;
    const float clear[]{-.5f,-.25f,-.75f,1};
    for(UINT eye=0;eye<2;++eye){
        c->RSSetViewports(1,&nativeVP);c->OMSetDepthStencilState(equal.Get(),0);auto raw=rt.Get();
        c->OMSetRenderTargets(1,&raw,z.Get());c->ClearRenderTargetView(rt.Get(),clear);
        c->VSSetShader(vs[eye].Get(),nullptr,0);c->PSSetShader(ps[eye].Get(),nullptr,0);c->Draw(3,0);
        c->OMSetRenderTargets(0,nullptr,nullptr);
        auto expected=afw_compact_trial::Scratch(d,compact.Get());D3D11_BOX box{eye*w,0,0,(eye+1)*w,h,1};
        c->CopySubresourceRegion(expected.Get(),0,0,0,0,reference.Get(),0,&box);
        c->ClearRenderTargetView(compactRT.Get(),clear);
        auto empty=afw_compact_trial::Scratch(d,compact.Get());c->CopyResource(empty.Get(),compact.Get());
        Check(afw_native_mirror::ImageComparison::Compare(c,expected.Get(),empty.Get())["changedPixels"].get<UINT>()>100,"water reference is nonvacuous");
        auto out=compactRT.Get();c->OMSetRenderTargets(1,&out,compactZ.Get());c->RSSetViewports(1,&compactVP);c->RSSetScissorRects(1,&sc);
        {
            afw_compact_trial::NativeWaterRaster::Pass pass;
            Check(pass.Begin(bridge,c,depth.Get(),ps[eye].Get(),eye,w,h),"water native raster begin");
            c->Draw(3,0);pass.Commit();
        }
        D3D11_VIEWPORT restored{};UINT count=1;c->RSGetViewports(&count,&restored);
        Check(count==1&&memcmp(&restored,&compactVP,sizeof(restored))==0,"water viewport restored");
        Ptr<ID3D11DepthStencilView> restoredZ;Ptr<ID3D11RenderTargetView> restoredRT;c->OMGetRenderTargets(1,&restoredRT,&restoredZ);
        Check(restoredZ==compactZ&&restoredRT==compactRT,"water targets restored");
        Ptr<ID3D11RasterizerState> restoredRS;c->RSGetState(&restoredRS);Check(restoredRS==raster,"water scissor state restored");
        Check(afw_native_mirror::ImageComparison::Compare(c,compact.Get(),expected.Get())["changedBytes"]==0,"water EQUAL coverage and color exact");
        Check(afw_native_mirror::ImageComparison::Compare(c,depth.Get(),depthBefore.Get())["changedBytes"]==0,"water owned depth unchanged");
        {afw_compact_trial::NativeWaterRaster::Pass pass;Check(!pass.Begin(bridge,c,compactDepth.Get(),ps[eye].Get(),eye,w,h),"water wrong depth extent rejected");}
        {afw_compact_trial::NativeWaterRaster::Pass pass;Check(!pass.Begin(bridge,c,depth.Get(),ps[eye].Get(),2,w,h),"water invalid eye rejected");}
        c->OMSetDepthStencilState(write.Get(),0);
        {afw_compact_trial::NativeWaterRaster::Pass pass;Check(!pass.Begin(bridge,c,depth.Get(),ps[eye].Get(),eye,w,h),"water writable pipeline rejected");}
        c->OMSetDepthStencilState(equal.Get(),0);
        {afw_compact_trial::NativeWaterRaster::Pass pass;Check(pass.Begin(bridge,c,depth.Get(),ps[eye].Get(),eye,w,h),"water cancel begin");c->Draw(3,0);}
        Check(afw_native_mirror::ImageComparison::Compare(c,compact.Get(),expected.Get())["changedBytes"]==0,"water cancelled output unchanged");
    }
    Check(bridge.Report()["draws"]==2,"water one draw per camera");c->ClearState();
}
