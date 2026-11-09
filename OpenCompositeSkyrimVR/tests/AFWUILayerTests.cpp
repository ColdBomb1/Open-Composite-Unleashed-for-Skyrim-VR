#define NOMINMAX
#include <Windows.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include <vector>
#include <stdexcept>
#include <thread>
#include "../OpenOVR/Compositor/AFWUILayer.h"
#include "../../OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWCaptureRendererWitness.h"
#include "AFWJournalPixels.h"
using afw_ui::Ptr;
unsigned checks=0;
void Check(bool value,const char* reason){++checks;if(!value)throw std::runtime_error(reason);}
void HR(HRESULT hr){Check(SUCCEEDED(hr),"D3D operation failed");}
#include "AFWBandwidthBenchmark.h"
std::vector<unsigned char> Read(ID3D11DeviceContext* c,ID3D11Texture2D* texture){
    Ptr<ID3D11Device> d;c->GetDevice(&d);D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.BindFlags=desc.MiscFlags=0;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&desc,nullptr,&staging));c->CopyResource(staging.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));
    std::vector<unsigned char> data(desc.Width*desc.Height*4);
    for(unsigned y=0;y<desc.Height;++y)memcpy(data.data()+y*desc.Width*4,static_cast<char*>(mapped.pData)+y*mapped.RowPitch,desc.Width*4);
    c->Unmap(staging.Get(),0);return data;
}
int main(int argc,char** argv) try {
    bool hardware=false;for(int i=1;i<argc;++i)hardware|=std::string(argv[i])=="--hardware";
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    Ptr<ID3D11InfoQueue> messages;HR(d.As(&messages));
    constexpr unsigned W=128,H=64;
    D3D11_TEXTURE2D_DESC desc{};desc.Width=W;desc.Height=H;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    std::vector<unsigned char> background(W*H*4),overlay(W*H*4);
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){unsigned p=(y*W+x)*4;
        background[p]=(x*3+y)%256;background[p+1]=(x+y*7)%256;background[p+2]=(x*5+y*11)%256;background[p+3]=255;
        overlay[p]=x<W/2 ? (y%20)*3 : 0;overlay[p+1]=x>=W/2 ? (y%19)*4 : 0;overlay[p+2]=x%7;
        overlay[p+3]=y%3==0?0:y%3==1?128:255;
        if(y%3==2)overlay[p]=overlay[p+1]=overlay[p+2]=0; // neutral (0,0,0,1)
    }
    for(unsigned i=0;i<std::size(journalPixels);++i) {
        memcpy(background.data()+i*4,journalPixels[i],4);memcpy(overlay.data()+i*4,journalPixels[i]+4,4);
    }
    Ptr<ID3D11Texture2D> output,source;D3D11_SUBRESOURCE_DATA bg{background.data(),W*4,0},ui{overlay.data(),W*4,0};
    HR(d->CreateTexture2D(&desc,&bg,&output));HR(d->CreateTexture2D(&desc,&ui,&source));
    Ptr<ID3D11RenderTargetView> rtv;Ptr<ID3D11ShaderResourceView> srv;
    HR(d->CreateRenderTargetView(output.Get(),nullptr,&rtv));HR(d->CreateShaderResourceView(source.Get(),nullptr,&srv));
    Ptr<ID3DBlob> binary,error;Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    const char* v="float4 main(uint i:SV_VertexID):SV_Position{return float4((i&1)?1:-1,(i&2)?-1:1,0,1);}";
    HR(D3DCompile(v,strlen(v),nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&binary,&error));HR(d->CreateVertexShader(binary->GetBufferPointer(),binary->GetBufferSize(),nullptr,&vs));
    const char* p="Texture2D<float4> T:register(t0);float4 main(float4 p:SV_Position):SV_Target{return T.Load(int3(p.xy,0));}";
    HR(D3DCompile(p,strlen(p),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&binary,&error));HR(d->CreatePixelShader(binary->GetBufferPointer(),binary->GetBufferSize(),nullptr,&ps));
    D3D11_BLEND_DESC bd{};auto& b=bd.RenderTarget[0];b.BlendEnable=TRUE;b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;
    b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_SRC_ALPHA;b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=15;
    Ptr<ID3D11BlendState> blend;HR(d->CreateBlendState(&bd,&blend));
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster));
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler));
    Ptr<ID3D11Buffer> ib,vb;D3D11_BUFFER_DESC buffer{};buffer.ByteWidth=12;buffer.BindFlags=D3D11_BIND_INDEX_BUFFER;
    const uint16_t indices[]{0,1,2,2,1,3};D3D11_SUBRESOURCE_DATA indexData{indices,0,0};HR(d->CreateBuffer(&buffer,&indexData,&ib));
    buffer.ByteWidth=80;buffer.BindFlags=D3D11_BIND_VERTEX_BUFFER;HR(d->CreateBuffer(&buffer,nullptr,&vb));
    auto bind=[&]{c->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);c->PSSetShaderResources(0,1,srv.GetAddressOf());
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->RSSetState(raster.Get());c->OMSetBlendState(blend.Get(),nullptr,~0u);
        c->PSSetSamplers(0,1,sampler.GetAddressOf());D3D11_VIEWPORT vp{0,0,float(W),float(H),0,1};c->RSSetViewports(1,&vp);
        c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);UINT stride=20,offset=0;c->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);};
    bind();afw_ui::Layers layers;
    auto frame=[&](unsigned sequence,bool shared=false){c->UpdateSubresource(output.Get(),0,nullptr,background.data(),W*4,0);
        Check(layers.Before(c.Get(),sequence,123,false,shared),"verified layout rejected");c->DrawIndexed(6,0,0);layers.After(c.Get(),sequence);};
    auto submit=[&](unsigned sequence){for(unsigned eye=0;eye<2;++eye){D3D11_BOX rect{eye*W/2,0,0,(eye+1)*W/2,H,1};
        Check(layers.Submit(c.Get(),sequence,eye,123,output.Get(),rect,false),"same sequence pair rejected");}};
    frame(10);submit(10);Check(!layers.Ready(10),"single frame granted skip");frame(11);submit(11);Check(layers.Ready(11),"stable pair did not qualify");
    Check(!layers.Ready(10)&&!layers.Ready(12),"stale sequence granted skip");
    const auto native=Read(c.Get(),output.Get());Check(Read(c.Get(),layers.World())==background,"UI contaminated world history");
    for(unsigned i=0;i<std::size(journalPixels);++i)for(unsigned component=0;component<4;++component)
        Check(abs(int(native[i*4+component])-int(journalPixels[i][8+component]))<=1,"GPU equation does not match captured Journal pixels");
    // Reproduce the production gap: a world target and the assembled UI target
    // use the SAME DSV. Only the color identity distinguishes their suppression.
    Ptr<ID3D11RenderTargetView> uiRTV;HR(d->CreateRenderTargetView(source.Get(),nullptr,&uiRTV));
    Check(layers.ProducerTarget(c.Get(),12,123,1,uiRTV.GetAddressOf()),"qualified UI producer rejected");
    Check(!layers.ProducerTarget(c.Get(),12,123,1,rtv.GetAddressOf()),"world color granted UI exception");
    Check(!layers.ProducerTarget(c.Get(),13,123,1,uiRTV.GetAddressOf()),"stale UI producer accepted");
    Check(!layers.ProducerTarget(c.Get(),12,124,1,uiRTV.GetAddressOf()),"changed producer depth accepted");
    ID3D11RenderTargetView* mixed[]{uiRTV.Get(),rtv.Get()};
    Check(!layers.ProducerTarget(c.Get(),12,123,2,mixed),"mixed world/UI MRT accepted");
    D3D11_TEXTURE2D_DESC zd=desc;zd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> z;Ptr<ID3D11DepthStencilView> zView;
    HR(d->CreateTexture2D(&zd,nullptr,&z));HR(d->CreateDepthStencilView(z.Get(),nullptr,&zView));
    const char* stereoVS="struct O{float4 p:SV_Position;nointerpolation uint e:TEXCOORD0;};O main(uint v:SV_VertexID,uint e:SV_InstanceID){O o;o.p=float4(((v&1)?1:-1)*.5+(e?.5:-.5),(v&2)?-1:1,0,1);o.e=e;return o;}";
    const char* stereoPS="float4 main(float4 p:SV_Position,nointerpolation uint e:TEXCOORD0):SV_Target{return e?float4(0,.75,0,0):float4(.6,0,0,0);}";
    Ptr<ID3D11VertexShader> projectedVS;Ptr<ID3D11PixelShader> projectedPS;
    HR(D3DCompile(stereoVS,strlen(stereoVS),nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&binary,&error));HR(d->CreateVertexShader(binary->GetBufferPointer(),binary->GetBufferSize(),nullptr,&projectedVS));
    HR(D3DCompile(stereoPS,strlen(stereoPS),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&binary,&error));HR(d->CreatePixelShader(binary->GetBufferPointer(),binary->GetBufferSize(),nullptr,&projectedPS));
    auto clippedDesc=rd;clippedDesc.ScissorEnable=TRUE;Ptr<ID3D11RasterizerState> clipped;HR(d->CreateRasterizerState(&clippedDesc,&clipped));
    c->VSSetShader(projectedVS.Get(),nullptr,0);c->PSSetShader(projectedPS.Get(),nullptr,0);c->OMSetBlendState(nullptr,nullptr,~0u);
    ID3D11ShaderResourceView* noSource=nullptr;c->PSSetShaderResources(0,1,&noSource);
    for(unsigned target=0;target<2;++target) {
        auto* color=target?uiRTV.Get():rtv.Get();const float clear[]{0,0,0,0};c->ClearRenderTargetView(color,clear);
        c->ClearDepthStencilView(zView.Get(),D3D11_CLEAR_DEPTH,1,0);c->OMSetRenderTargets(1,&color,zView.Get());
        const bool preserveUI=layers.ProducerTarget(c.Get(),12,123,1,&color);
        c->RSSetState(preserveUI?raster.Get():clipped.Get());D3D11_RECT leftEye{0,0,W/2,H};c->RSSetScissorRects(1,&leftEye);
        c->DrawIndexedInstanced(6,preserveUI?2:1,0,0,0);
    }
    const auto skippedWorld=Read(c.Get(),output.Get()),stereoUI=Read(c.Get(),source.Get());
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x) {
        const auto index=(y*W+x)*4;
        Check((x<W/2?skippedWorld[index]>100:skippedWorld[index]==0) && skippedWorld[index+1]==0,"world eye suppression changed");
        Check(stereoUI[index+(x<W/2?0:1)]>100,"shared-depth UI lost an eye before composition");
    }
    bind(); // Return to the unchanged original final-copy graphics pipeline.
    // Destructive changes to original textures cannot alter the retained frame.
    std::vector<unsigned char> cleared(W*H*4);c->UpdateSubresource(output.Get(),0,nullptr,cleared.data(),W*4,0);c->UpdateSubresource(source.Get(),0,nullptr,cleared.data(),W*4,0);
    Ptr<ID3D11Texture2D> world[2];Ptr<ID3D11ShaderResourceView> views[2];desc.Width=W/2;
    for(unsigned eye=0;eye<2;++eye){HR(d->CreateTexture2D(&desc,nullptr,&world[eye]));HR(d->CreateShaderResourceView(world[eye].Get(),nullptr,&views[eye]));
        D3D11_BOX rect{eye*W/2,0,0,(eye+1)*W/2,H,1};c->CopySubresourceRegion(world[eye].Get(),0,0,0,0,layers.World(),0,&rect);}
    ID3D11Texture2D* worlds[]{world[0].Get(),world[1].Get()};ID3D11ShaderResourceView* worldViews[]{views[0].Get(),views[1].Get()};
    // A ranged CB and unrelated bindings must survive composition.
    buffer.ByteWidth=1024;buffer.BindFlags=D3D11_BIND_CONSTANT_BUFFER;Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&buffer,nullptr,&cb));
    Ptr<ID3D11DeviceContext1> c1;HR(c.As(&c1));UINT first=16,length=16;c1->CSSetConstantBuffers1(0,1,cb.GetAddressOf(),&first,&length);
    c->CSSetShaderResources(0,1,srv.GetAddressOf());
    afw_ui::Composer composer;Check(composer.Apply(c.Get(),layers.UI(),worlds,worldViews,W/2,H),"composition failed");
    Ptr<ID3D11Buffer> restored;UINT rf=0,rl=0;c1->CSGetConstantBuffers1(0,1,&restored,&rf,&rl);
    Check(restored==cb&&rf==first&&rl==length,"compute constant buffer range changed");
    Ptr<ID3D11ShaderResourceView> restoredSource;c->CSGetShaderResources(0,1,&restoredSource);Check(restoredSource==srv,"compute SRV changed");
    Ptr<ID3D11RenderTargetView> restoredRT;c->OMGetRenderTargets(1,&restoredRT,nullptr);Check(restoredRT==rtv,"graphics target changed");
    for(unsigned eye=0;eye<2;++eye){auto actual=Read(c.Get(),world[eye].Get());
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W/2;++x)for(unsigned component=0;component<4;++component){
            const auto expected=native[(y*W+x+eye*W/2)*4+component];
            Check(abs(int(actual[(y*W/2+x)*4+component])-int(expected))<=1,"current same-eye result differs from original blend");}}
    Check(Read(c.Get(),layers.World())==background,"composition overwrote world history");
    Check(!composer.Apply(c.Get(),layers.UI(),worlds,worldViews,W/2+1,H),"wrong UI dimensions accepted");
    D3D11_FEATURE_DATA_FORMAT_SUPPORT2 typed{DXGI_FORMAT_R8G8B8A8_UNORM,0};
    const bool typedLoad=SUCCEEDED(d->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&typed,sizeof(typed)))&&
        (typed.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD);
    uint64_t exactPixels=0;
    for(const auto size:std::array<std::array<UINT,2>,2>{{{33,19},{2578,2578}}}){
        const auto w=size[0],h=size[1];
        std::vector<unsigned char> uiBytes(size_t(w)*h*8),worldBytes(size_t(w)*h*4);
        for(size_t i=0;i<uiBytes.size();++i)uiBytes[i]=static_cast<unsigned char>((i*37+i/257)%256);
        for(size_t i=0;i<worldBytes.size();++i)worldBytes[i]=static_cast<unsigned char>((i*23+i/113)%256);
        D3D11_TEXTURE2D_DESC td{};td.Width=w*2;td.Height=h;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA initial{uiBytes.data(),w*8,0};Ptr<ID3D11Texture2D> uiTex;HR(d->CreateTexture2D(&td,&initial,&uiTex));
        Ptr<ID3D11ShaderResourceView> uiView;HR(d->CreateShaderResourceView(uiTex.Get(),nullptr,&uiView));
        td.Width=w;td.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;initial={worldBytes.data(),w*4,0};
        std::array<Ptr<ID3D11Texture2D>,2> eyes;std::array<Ptr<ID3D11ShaderResourceView>,2> eyeViews;
        for(UINT eye=0;eye<2;++eye){HR(d->CreateTexture2D(&td,&initial,&eyes[eye]));HR(d->CreateShaderResourceView(eyes[eye].Get(),nullptr,&eyeViews[eye]));}
        ID3D11Texture2D* targets[]{eyes[0].Get(),eyes[1].Get()};ID3D11ShaderResourceView* inputs[]{eyeViews[0].Get(),eyeViews[1].Get()};
        afw_ui::Composer optimized;
        Check(optimized.Apply(c.Get(),uiView.Get(),targets,inputs,w,h,false,false),"reference UI failed");
        Check(!optimized.LastDirect(),"forced scratch did not use scratch");
        const std::array reference{Read(c.Get(),targets[0]),Read(c.Get(),targets[1])};
        for(auto* t:targets)c->UpdateSubresource(t,0,nullptr,worldBytes.data(),w*4,0);
        Check(optimized.Apply(c.Get(),uiView.Get(),targets,inputs,w,h),"direct UI failed");
        Check(optimized.LastDirect()==typedLoad,"typed UAV support did not select expected path");
        for(UINT eye=0;eye<2;++eye){Check(Read(c.Get(),targets[eye])==reference[eye],"direct UI differs from scratch");exactPixels+=uint64_t(w)*h;}
        Check(Read(c.Get(),uiTex.Get())==uiBytes,"direct UI overwrote original overlay");
        c1->CSGetConstantBuffers1(0,1,&restored,&rf,&rl);Check(restored==cb&&rf==first&&rl==length,"direct UI changed CB range");
        c->CSGetShaderResources(0,1,&restoredSource);Check(restoredSource==srv,"direct UI changed SRV");
        c->OMGetRenderTargets(1,&restoredRT,nullptr);Check(restoredRT==rtv,"direct UI changed graphics target");
        if(hardware&&w==2578)BandwidthBenchmark(d.Get(),c.Get(),"UI-two-eyes",[&](bool direct){
            Check(optimized.Apply(c.Get(),uiView.Get(),targets,inputs,w,h,false,direct),"benchmark UI failed");});
    }
    std::cout<<"UI direct="<<typedLoad<<" exactPixels="<<exactPixels<<" (same scratch shader arithmetic, no output copy)\n";
    c->UpdateSubresource(source.Get(),0,nullptr,overlay.data(),W*4,0);bind();
    D3D11_BOX left{0,0,0,W/2,H,1},right{W/2,0,0,W,H,1};
    frame(12);Check(!layers.Submit(c.Get(),12,1,123,output.Get(),right,false),"out-of-order eye accepted");Check(!layers.Ready(12),"rejected pair remained ready");
    frame(13);Check(!layers.Submit(c.Get(),13,0,124,output.Get(),left,false),"changed depth identity accepted");
    frame(14);Check(!layers.Submit(c.Get(),14,0,123,source.Get(),left,false),"changed submission accepted");
    frame(15);Check(!layers.Submit(c.Get(),15,0,123,output.Get(),left,true),"vertical flip accepted");
    frame(16);Check(!layers.Before(c.Get(),16,123),"duplicate final-copy boundary accepted");
    frame(17);submit(17);frame(19);submit(19);Check(!layers.Ready(19),"gap preserved qualification");
    c->OMSetBlendState(nullptr,nullptr,~0u);Check(!layers.Before(c.Get(),20,123),"wrong blend accepted");
    Check(!layers.Current(20),"bad boundary preserved stale UI");
    bind();frame(21,true);submit(21);frame(22,true);submit(22);
    Check(layers.Ready(22)&&!layers.World(),"shared boundary did not qualify");
    auto snapshot=layers.WorldSnapshot();Check(bool(snapshot),"shared boundary has no snapshot");
    for(unsigned eye=0;eye<2;++eye){
        Check(snapshot->Matches(c.Get(),22,eye,W/2,H,false),"boundary snapshot identity changed");
        const auto pixels=Read(c.Get(),snapshot->Color(eye));
        for(unsigned y=0;y<H;++y)Check(memcmp(pixels.data()+y*W*2,background.data()+(y*W+eye*W/2)*4,W*2)==0,"boundary snapshot pixels changed");
    }
    frame(23,false);submit(23);Check(!layers.WorldSnapshot()&&layers.World(),"copied route retained stale snapshot");
    const auto retainedLeft=Read(c.Get(),snapshot->Color(0));
    for(unsigned y=0;y<H;++y)Check(memcmp(retainedLeft.data()+y*W*2,background.data()+y*W*4,W*2)==0,"route switch corrupted history");
    // Production native order is right then left, unlike AFW's ordered pair.
    // Keep all resource/rectangle/current-frame validation and fail closed on
    // duplicate eyes. Native use must never qualify AFW producer permission.
    frame(100);
    Check(layers.SubmitNative(c.Get(),100,1,123,output.Get(),right,false),"native right-first rejected");
    Check(!layers.Submitted(100),"half pair marked submitted");
    Check(layers.SubmitNative(c.Get(),100,0,123,output.Get(),left,false),"native second left rejected");
    Check(layers.Submitted(100)&&!layers.Ready(100),"native pair granted AFW qualification");
    frame(101);
    Check(layers.SubmitNative(c.Get(),101,0,123,output.Get(),left,false),"native left-first rejected");
    Check(layers.SubmitNative(c.Get(),101,1,123,output.Get(),right,false),"native second right rejected");
    Check(!layers.Ready(101),"repeated native pair granted AFW qualification");
    Check(!layers.SubmitNative(c.Get(),101,1,123,output.Get(),right,false)&&!layers.Current(101),"duplicate native eye accepted");
    Check(std::string(layers.Failure())=="duplicate_eye","duplicate cause lost");
    frame(102);Check(!layers.SubmitNative(c.Get(),103,1,123,output.Get(),right,false),"stale native boundary accepted");
    frame(104);Check(!layers.SubmitNative(c.Get(),104,1,124,output.Get(),right,false),"native wrong depth accepted");
    frame(105);Check(!layers.SubmitNative(c.Get(),105,1,123,source.Get(),right,false),"native wrong color accepted");
    frame(106);Check(!layers.SubmitNative(c.Get(),106,1,123,output.Get(),left,false),"native wrong rectangle accepted");
    frame(107);Check(!layers.SubmitNative(c.Get(),107,1,123,output.Get(),right,true),"native flipped input accepted");
    frame(108);Check(!layers.SubmitNative(c.Get(),108,2,123,output.Get(),right,false),"native invalid eye accepted");
    frame(109);Check(!layers.SubmitNative(nullptr,109,1,123,output.Get(),right,false),"native wrong context accepted");
    afw_ui::Layers unobserved;
    Check(!unobserved.SubmitNative(c.Get(),110,1,123,output.Get(),right,false)&&
        std::string(unobserved.Failure())=="not_observed","observer startup cause lost");
    c->OMSetBlendState(nullptr,nullptr,~0u);
    Check(!layers.Before(c.Get(),110,123),"native bad blend accepted");
    Check(!layers.SubmitNative(c.Get(),110,1,123,output.Get(),right,false)&&
        std::string(layers.Failure())=="blend","boundary failure cause lost");
    bind();
    Check(layers.Before(c.Get(),111,123,false,false,0),"selected capture rejected");layers.After(c.Get(),111);
    Check(!layers.SubmitNative(c.Get(),111,1,123,output.Get(),right,false),"partial UI capture accepted for native stereo");

    // Peripheral protection uses conservative UI coverage, not replacement
    // composition. Culling/scissoring may remove UI pixels but must never
    // leave a pixel actually changed by the original draw unprotected.
    afw_ui::Layers coverage,strictRaster;
    unsigned rasterSequence=120;uint64_t visibleUIPixels=0;
    for(unsigned variant=0;variant<7;++variant) {
        auto rasterDesc=rd;rasterDesc.CullMode=static_cast<D3D11_CULL_MODE>(D3D11_CULL_NONE+variant%3);
        rasterDesc.ScissorEnable=variant>=3;
        Ptr<ID3D11RasterizerState> variantRaster;
        if(variant<6)HR(d->CreateRasterizerState(&rasterDesc,&variantRaster));
        c->RSSetState(variantRaster.Get());D3D11_RECT clip{LONG(W/4),LONG(H/4),LONG(3*W/4),LONG(3*H/4)};c->RSSetScissorRects(1,&clip);
        c->UpdateSubresource(output.Get(),0,nullptr,background.data(),W*4,0);
        const bool exact=variant==0;
        Check(strictRaster.Before(c.Get(),rasterSequence,123)==exact,"AFW raster requirement changed");
        Check(coverage.BeforeNative(c.Get(),rasterSequence,123),"conservative native raster rejected");
        c->DrawIndexed(6,0,0);coverage.After(c.Get(),rasterSequence);
        if(exact)strictRaster.After(c.Get(),rasterSequence);
        Check(coverage.SubmitNative(c.Get(),rasterSequence,1,123,output.Get(),right,false)&&
            coverage.SubmitNative(c.Get(),rasterSequence,0,123,output.Get(),left,false),"conservative raster eye pair rejected");
        Check(!coverage.Ready(rasterSequence),"conservative coverage qualified for AFW replacement");
        Ptr<ID3D11Resource> uiResource;coverage.UI()->GetResource(&uiResource);Ptr<ID3D11Texture2D> uiTexture;HR(uiResource.As(&uiTexture));
        const auto protectedUI=Read(c.Get(),uiTexture.Get()),drawn=Read(c.Get(),output.Get());
        for(size_t pixel=0;pixel<size_t(W)*H;++pixel) {
            const size_t i=pixel*4;
            if(memcmp(drawn.data()+i,background.data()+i,3)) {
                ++visibleUIPixels;
                Check(protectedUI[i]||protectedUI[i+1]||protectedUI[i+2]||protectedUI[i+3]<255,
                    "visible original UI pixel escaped conservative protection");
            }
        }
        Ptr<ID3D11RasterizerState> restoredRaster;c->RSGetState(&restoredRaster);
        Check(restoredRaster==variantRaster,"native observation changed raster state");
        ++rasterSequence;
    }
    Check(visibleUIPixels>W*H,"raster cases did not exercise visible UI");
    bind();Check(coverage.BeforeNative(c.Get(),130,123),"native raster failed to resume");coverage.After(c.Get(),130);
    Check(!coverage.Submit(c.Get(),130,0,123,output.Get(),left,false),"native coverage accepted by AFW Submit");
    auto wireDesc=rd;wireDesc.FillMode=D3D11_FILL_WIREFRAME;Ptr<ID3D11RasterizerState> wire;
    HR(d->CreateRasterizerState(&wireDesc,&wire));c->RSSetState(wire.Get());
    Check(!coverage.BeforeNative(c.Get(),131,123),"native wireframe accepted");
    bind();c->OMSetBlendState(nullptr,nullptr,~0u);
    Check(!coverage.BeforeNative(c.Get(),132,123),"native wrong blend accepted");bind();

    // Exercise the exact companion witness used without AFW/capture startup.
    afw_probe::CaptureRendererWitness witness;
    afw_source_inputs::SubmitV1 observed;observed.sequence=200;observed.context=c.Get();observed.mainDepth=z.Get();observed.worldReady=1;
    const auto depthId=reinterpret_cast<uint64_t>(z.Get());
    Check(!witness.Matches(c.Get(),201,depthId),"unobserved renderer accepted");
    Check(witness.Observe(observed)==S_OK&&witness.Matches(c.Get(),201,depthId),"native renderer failed to arm next frame");
    Check(!witness.Matches(c.Get(),200,depthId)&&!witness.Matches(c.Get(),202,depthId),"witness escaped next-frame scope");
    Check(!witness.Matches(nullptr,201,depthId)&&!witness.Matches(c.Get(),201,depthId+1),"foreign renderer accepted");
    Check(witness.Observe(observed)==S_OK,"same-frame second eye rejected by witness");
    HRESULT workerResult=S_OK;bool workerMatches=true;
    std::thread worker([&]{workerMatches=witness.Matches(c.Get(),201,depthId);workerResult=witness.Observe(observed);});worker.join();
    Check(!workerMatches&&workerResult==RPC_E_WRONG_THREAD,"worker stole renderer ownership");
    observed.sequence=199;Check(witness.Observe(observed)==E_INVALIDARG,"old submit stole witness");
    Check(witness.Matches(c.Get(),201,depthId),"invalid submit revoked current witness");
    observed.sequence=201;observed.worldReady=0;
    Check(witness.Observe(observed)==S_FALSE&&!witness.Matches(c.Get(),202,depthId),"loading failed to revoke witness");
    observed.sequence=202;observed.worldReady=1;
    Check(witness.Observe(observed)==S_OK&&witness.Matches(c.Get(),203,depthId),"renderer failed to resume");
    c->ClearState();c->Flush();
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T bytes=0;messages->GetMessage(i,nullptr,&bytes);std::vector<char> storage(bytes);
        auto* message=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(messages->GetMessage(i,message,&bytes));
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<message->pDescription<<'\n';Check(false,"D3D debug warning");}}
    std::cout<<"PASS "<<checks<<" checks; "<<(hardware?"hardware":"WARP")<<" debug; original blend equivalence, per-eye UI, world history, state and invalidation\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
