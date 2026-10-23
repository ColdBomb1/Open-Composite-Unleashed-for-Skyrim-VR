#define NOMINMAX
#include <Windows.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include "../src/AFWLateColorCapture.h"

using namespace afw_late_color;
unsigned checks=0;
void Check(bool b,const char* why){++checks;if(!b)throw std::runtime_error(why);}
void HR(HRESULT hr){Check(SUCCEEDED(hr),"D3D failure");}
std::vector<uint8_t> Read(const std::filesystem::path& p){std::ifstream in(p,std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};}
namespace afw_late_color {
struct CaptureTestAccess {
    static bool Failed(const Capture& c){return c.failed_;}
    static bool Pair(const Capture& c){return c.pair_;}
    static uint64_t Bytes(const Capture& c){return c.bytes_;}
    static size_t Planes(const Capture& c){return c.planes_.size();}
    static void Large(Capture& c,ID3D11DeviceContext* ctx,ID3D11Texture2D* t){c.Texture(ctx,t,"large");}
};
}
struct Texture {
    ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11ShaderResourceView> srv;ComPtr<ID3D11RenderTargetView> rtv;
    std::vector<uint8_t> bytes;
    Texture(ID3D11Device* d,UINT w,UINT h,bool mask=false){
        const UINT bpp=mask?1:4;bytes.resize(size_t(w)*h*bpp);
        for(size_t i=0;i<bytes.size();++i)bytes[i]=mask?uint8_t(i%19==0?255:0):uint8_t(i*17+i/23);
        D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=mask?DXGI_FORMAT_R8_UINT:DXGI_FORMAT_R8G8B8A8_UNORM;td.Usage=D3D11_USAGE_DEFAULT;
        td.BindFlags=D3D11_BIND_SHADER_RESOURCE|(mask?0:D3D11_BIND_RENDER_TARGET);
        D3D11_SUBRESOURCE_DATA initial{bytes.data(),w*bpp,0};HR(d->CreateTexture2D(&td,&initial,&texture));
        HR(d->CreateShaderResourceView(texture.Get(),nullptr,&srv));if(!mask)HR(d->CreateRenderTargetView(texture.Get(),nullptr,&rtv));
    }
};
int main(int argc,char** argv)try{
    Check(argc>=3,"usage: fixture-directory new-test-output [--hardware]");
    const auto fixture=std::filesystem::path(argv[1]),root=std::filesystem::path(argv[2]);
    Check(!std::filesystem::exists(root),"new output required");std::filesystem::create_directories(root);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    HR(D3D11CreateDevice(nullptr,argc>3?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context));
    ComPtr<ID3D11InfoQueue> messages;HR(device.As(&messages));
    const auto vsBytes=Read(fixture/"original.vso");ComPtr<ID3D11VertexShader> vs;
    HR(device->CreateVertexShader(vsBytes.data(),vsBytes.size(),nullptr,&vs));TagVertex(vs.Get(),vsBytes.data(),vsBytes.size());
    context->VSSetShader(vs.Get(),nullptr,0);context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const auto toneBytes=Read(fixture/"tonemap.pso"),vrBytes=Read(fixture/"fullscreen.pso");
    ComPtr<ID3D11PixelShader> tone,vr,unknown;
    HR(device->CreatePixelShader(toneBytes.data(),toneBytes.size(),nullptr,&tone));Tag(tone.Get(),toneBytes.data(),toneBytes.size());
    HR(device->CreatePixelShader(vrBytes.data(),vrBytes.size(),nullptr,&vr));Tag(vr.Get(),vrBytes.data(),vrBytes.size());
    HR(device->CreatePixelShader(vrBytes.data(),vrBytes.size(),nullptr,&unknown));
    auto corrupt=vrBytes;corrupt.back()^=1;Tag(unknown.Get(),corrupt.data(),corrupt.size());
    Check(Identity(tone.Get())==1&&Identity(vr.Get())==2&&!Identity(unknown.Get()),"exact code identity");
    Texture bloom(device.Get(),16,8),scene(device.Get(),64,32),avg(device.Get(),1,1),mid(device.Get(),64,32),final(device.Get(),64,32),mask(device.Get(),64,32,true);
    D3D11_TEXTURE2D_DESC depthDesc{};depthDesc.Width=64;depthDesc.Height=32;depthDesc.ArraySize=depthDesc.MipLevels=depthDesc.SampleDesc.Count=1;
    depthDesc.Format=DXGI_FORMAT_R24G8_TYPELESS;depthDesc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> depth;HR(device->CreateTexture2D(&depthDesc,nullptr,&depth));
    D3D11_DEPTH_STENCIL_VIEW_DESC dd{};dd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11DepthStencilView> ds;HR(device->CreateDepthStencilView(depth.Get(),&dd,&ds));
    context->ClearDepthStencilView(ds.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,.5f,123);
    D3D11_DEPTH_STENCIL_DESC dsd{};dsd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;dsd.DepthFunc=D3D11_COMPARISON_ALWAYS;
    dsd.StencilEnable=TRUE;dsd.StencilReadMask=255;dsd.FrontFace=dsd.BackFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_COMPARISON_NOT_EQUAL};
    ComPtr<ID3D11DepthStencilState> dsState;HR(device->CreateDepthStencilState(&dsd,&dsState));context->OMSetDepthStencilState(dsState.Get(),255);
    D3D11_RASTERIZER_DESC rsd{};rsd.FillMode=D3D11_FILL_SOLID;rsd.CullMode=D3D11_CULL_NONE;rsd.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> rs;HR(device->CreateRasterizerState(&rsd,&rs));context->RSSetState(rs.Get());
    D3D11_VIEWPORT viewport{0,0,64,32,0,1};context->RSSetViewports(1,&viewport);
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;HR(device->CreateSamplerState(&sd,&sampler));
    ID3D11SamplerState* samplers[]{sampler.Get(),sampler.Get(),sampler.Get()};context->PSSetSamplers(0,3,samplers);
    const auto buffer=[&](UINT size,UINT flags){D3D11_BUFFER_DESC d{};d.ByteWidth=size;d.BindFlags=flags;
        std::vector<uint8_t> data(size,57);D3D11_SUBRESOURCE_DATA i{data.data(),0,0};ComPtr<ID3D11Buffer> b;HR(device->CreateBuffer(&d,&i,&b));return b;};
    auto b2=buffer(368,D3D11_BIND_CONSTANT_BUFFER),b6=buffer(1120,D3D11_BIND_CONSTANT_BUFFER),b12=buffer(1392,D3D11_BIND_CONSTANT_BUFFER);
    auto vrConstants=buffer(64,D3D11_BIND_CONSTANT_BUFFER);
    std::array<float,16> vrData{};vrData[12]=vrData[13]=1;vrData[14]=63.f/64;vrData[15]=31.f/32;
    context->UpdateSubresource(vrConstants.Get(),0,nullptr,vrData.data(),0,0);
    auto vb=buffer(80,D3D11_BIND_VERTEX_BUFFER),ib=buffer(12,D3D11_BIND_INDEX_BUFFER);
    auto raw=b2.Get();context->PSSetConstantBuffers(2,1,&raw);raw=b6.Get();context->PSSetConstantBuffers(6,1,&raw);raw=b12.Get();context->PSSetConstantBuffers(12,1,&raw);
    raw=vb.Get();UINT stride=20,offset=0;context->IASetVertexBuffers(0,1,&raw,&stride,&offset);context->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);
    const auto bind=[&](bool first){ID3D11ShaderResourceView* nulls[3]{};context->PSSetShaderResources(0,3,nulls);
        auto out=first?mid.rtv.Get():final.rtv.Get();context->OMSetRenderTargets(1,&out,ds.Get());
        context->PSSetShader(first?tone.Get():vr.Get(),nullptr,0);
        auto constants=first?b2.Get():vrConstants.Get();context->PSSetConstantBuffers(2,1,&constants);
        ID3D11ShaderResourceView* inputs[]{first?bloom.srv.Get():mid.srv.Get(),first?scene.srv.Get():nullptr,first?avg.srv.Get():nullptr};context->PSSetShaderResources(0,3,inputs);};
    const auto sameState=[&](bool first){ComPtr<ID3D11PixelShader> ps;context->PSGetShader(&ps,nullptr,nullptr);Check(ps.Get()==(first?tone.Get():vr.Get()),"PS unchanged");
        ComPtr<ID3D11RenderTargetView> rt;ComPtr<ID3D11DepthStencilView> d;context->OMGetRenderTargets(1,&rt,&d);Check(rt.Get()==(first?mid.rtv.Get():final.rtv.Get())&&d==ds,"outputs unchanged");
        ComPtr<ID3D11ShaderResourceView> srv;context->PSGetShaderResources(0,1,&srv);Check(srv.Get()==(first?bloom.srv.Get():mid.srv.Get()),"input unchanged");};
    Capture absent;absent.Tick(context.Get(),root);Check(!absent.Active(),"opt in only");
    std::ofstream(root/Request)<<"test";
    Capture capture;capture.Tick(context.Get(),root);Check(capture.Active(),"request consumed");
    Check(!std::filesystem::exists(root/Request),"request moved");
    Texture large(device.Get(),2048,2048);
    for(UINT eye=0;eye<2;++eye){
        bind(true);capture.Observe(context.Get(),50+eye,eye,false,mask.texture.Get());Check(!CaptureTestAccess::Pair(capture),"eligibility gate");
        capture.Observe(context.Get(),50+eye,eye,true,nullptr);Check(!CaptureTestAccess::Pair(capture),"coverage required");
        capture.Observe(context.Get(),50+eye,eye,true,mask.texture.Get());Check(CaptureTestAccess::Pair(capture),"tone captured");sameState(true);
        if(eye==0)CaptureTestAccess::Large(capture,context.Get(),large.texture.Get());
        bind(false);capture.Observe(context.Get(),50+eye,eye,true,nullptr);Check(!CaptureTestAccess::Failed(capture),"pair captured");sameState(false);
        context->Flush(); // Test driver only; runtime never flushes or waits.
        for(unsigned i=0;i<2000&&capture.Saved()<=eye;++i){capture.Tick(context.Get(),root);Sleep(1);}
        Check(capture.Saved()==eye+1,"async save complete");
        const auto prefix=capture.Directory()/("eye-"+std::to_string(eye));
        if(eye==0)Check(Read(prefix.string()+"-large.bin")==large.bytes,"multi-tick plane exact");
        Check(Read(prefix.string()+"-tone-output.bin")==mid.bytes,"tone pixels exact");
        Check(Read(prefix.string()+"-vr-output.bin")==final.bytes,"VR pixels exact");
        Check(Read(prefix.string()+"-coverage.bin")==mask.bytes,"coverage exact");
        Check(Read(prefix.string()+"-tone-ps.bin")==toneBytes,"shader bytes exact");
    }
    Check(!capture.Active(),"bounded two-eye completion");
    for(bool wrongResource:{false,true}){
        const auto sub=root/(wrongResource?"wrong-resource":"wrong-sequence");std::filesystem::create_directories(sub);std::ofstream(sub/Request)<<"test";
        Capture rejected;rejected.Tick(context.Get(),sub);bind(true);rejected.Observe(context.Get(),1,0,true,mask.texture.Get());bind(false);
        if(wrongResource){auto input=scene.srv.Get();context->PSSetShaderResources(0,1,&input);}
        rejected.Observe(context.Get(),wrongResource?1:2,0,true,nullptr);
        Check(CaptureTestAccess::Failed(rejected)&&!rejected.Saved(),"bad pair rejected without publishing");
    }
    Check(messages->GetNumStoredMessagesAllowedByRetrievalFilter()==0,"no D3D warnings/errors");
    std::cout<<"PASS "<<checks<<" checks; exact two-eye readback, identity/eligibility/failure gates, state preserved; debug messages=0\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
