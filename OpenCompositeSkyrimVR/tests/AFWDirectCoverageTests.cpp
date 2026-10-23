// Offline candidate: consume the original R11 coverage in the existing final
// depth/hand producer, eliminating its intermediate R8 conversion dispatch.
#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <iostream>
#include <vector>
#include <stdexcept>
#include <string>
#include <cstring>
#include "../OpenOVR/Compositor/AFWNativeHands.h"
using Microsoft::WRL::ComPtr;
static uint64_t checks=0,pixels=0,activePixels=0;
static void Check(bool b,const char* why){++checks;if(!b)throw std::runtime_error(why);}
static void HR(HRESULT h){Check(SUCCEEDED(h),"D3D call failed");}
#include "AFWBandwidthBenchmark.h"
static ComPtr<ID3D11ComputeShader> Compile(ID3D11Device* d,const std::string& s){
    ComPtr<ID3DBlob> code,error;auto hr=D3DCompile(s.data(),s.size(),nullptr,nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_IEEE_STRICTNESS,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr);
    ComPtr<ID3D11ComputeShader> result;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&result));return result;
}
static std::vector<uint8_t> Read(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t,UINT bpp){
    D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging));c->CopyResource(staging.Get(),t);
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m));std::vector<uint8_t> data(size_t(td.Width)*td.Height*bpp);
    for(UINT y=0;y<td.Height;++y)memcpy(data.data()+size_t(y)*td.Width*bpp,static_cast<char*>(m.pData)+size_t(y)*m.RowPitch,td.Width*bpp);
    c->Unmap(staging.Get(),0);return data;
}
int main(int argc,char**argv)try{
    bool hardware=false,bench=false;for(int i=1;i<argc;++i){hardware|=std::string(argv[i])=="--hardware";bench|=std::string(argv[i])=="--benchmark";}
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,bench?0:D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;if(!bench)HR(d.As(&messages));
    const char conversion[]=R"(
Texture2D<float3> WrittenColor:register(t0);RWTexture2D<uint> Coverage:register(u0);
[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){uint w,h;Coverage.GetDimensions(w,h);
if(p.x<w&&p.y<h)Coverage[p.xy]=all(isfinite(WrittenColor.Load(int3(p.xy,0))))?255:0;})";
    auto resolve=Compile(d.Get(),conversion),baseline=Compile(d.Get(),afw_native_hands::ExtractShader);
    std::string direct=afw_native_hands::ExtractShader;
    auto replace=[&](const std::string& a,const std::string& b){auto p=direct.find(a);Check(p!=std::string::npos,"shader source changed");direct.replace(p,a.size(),b);};
    replace("Texture2D<uint> coverage","Texture2D<float3> coverage");replace("coverage[p]!=255","!all(isfinite(coverage.Load(int3(p,0))))");
    auto candidate=Compile(d.Get(),direct);
    D3D11_BUFFER_DESC cb{};cb.ByteWidth=16;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;ComPtr<ID3D11Buffer> bounds;HR(d->CreateBuffer(&cb,nullptr,&bounds));
    for(UINT w:bench?std::vector<UINT>{5156}:std::vector<UINT>{34,66,5156}){
        UINT h=bench?2578:19;size_t n=size_t(w)*h;
        auto texture=[&](DXGI_FORMAT f,UINT bind,const void* data,UINT bpp){D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;td.Format=f;td.BindFlags=bind;
            D3D11_SUBRESOURCE_DATA init{data,w*bpp,0};ComPtr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,data?&init:nullptr,&t));return t;};
        std::vector<uint32_t> colors(n),material(n),final(n);
        for(size_t i=0;i<n;++i){uint32_t z=uint32_t((i*65537+17)%0x1000000);if(i%13==0)z=0xffffff;if(i%17==0)z=0;
            material[i]=z|((i%256)<<24);final[i]=uint32_t(std::clamp(int(z)+int(i%9)-4,0,0xffffff))|(((i+17)%256)<<24);}
        auto raw=texture(DXGI_FORMAT_R11G11B10_FLOAT,D3D11_BIND_SHADER_RESOURCE,nullptr,4);
        auto z0=texture(DXGI_FORMAT_R24G8_TYPELESS,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL,material.data(),4);
        auto z1=texture(DXGI_FORMAT_R24G8_TYPELESS,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL,final.data(),4);
        auto intermediate=texture(DXGI_FORMAT_R8_UINT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,nullptr,1);
        auto outputM=texture(DXGI_FORMAT_R8_UINT,D3D11_BIND_UNORDERED_ACCESS,nullptr,1);
        auto outputZ=texture(DXGI_FORMAT_R32_FLOAT,D3D11_BIND_UNORDERED_ACCESS,nullptr,4);
        ComPtr<ID3D11ShaderResourceView> rawView,maskView,z0v,z1v;HR(d->CreateShaderResourceView(raw.Get(),nullptr,&rawView));HR(d->CreateShaderResourceView(intermediate.Get(),nullptr,&maskView));
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;
        HR(d->CreateShaderResourceView(z0.Get(),&sv,&z0v));HR(d->CreateShaderResourceView(z1.Get(),&sv,&z1v));
        ComPtr<ID3D11UnorderedAccessView> mv,mout,zout;HR(d->CreateUnorderedAccessView(intermediate.Get(),nullptr,&mv));HR(d->CreateUnorderedAccessView(outputM.Get(),nullptr,&mout));HR(d->CreateUnorderedAccessView(outputZ.Get(),nullptr,&zout));
        auto run=[&](bool fused,UINT eye=2){
            ID3D11ShaderResourceView* nulls[3]{};ID3D11UnorderedAccessView* zeros[2]{};
            if(!fused){c->CSSetShader(resolve.Get(),nullptr,0);c->CSSetShaderResources(0,1,rawView.GetAddressOf());c->CSSetUnorderedAccessViews(0,1,mv.GetAddressOf(),nullptr);c->Dispatch((w+7)/8,(h+7)/8,1);c->CSSetUnorderedAccessViews(0,1,zeros,nullptr);}
            c->CSSetShader(fused?candidate.Get():baseline.Get(),nullptr,0);ID3D11ShaderResourceView* in[]{fused?rawView.Get():maskView.Get(),z0v.Get(),z1v.Get()};ID3D11UnorderedAccessView* out[]{mout.Get(),zout.Get()};
            c->CSSetShaderResources(0,3,in);c->CSSetUnorderedAccessViews(0,2,out,nullptr);c->CSSetConstantBuffers(0,1,bounds.GetAddressOf());
            for(UINT e=eye==2?0:eye;e<(eye==2?2:eye+1);++e){UINT b[]={e*w/2,0,w/2,h};c->UpdateSubresource(bounds.Get(),0,nullptr,b,0,0);c->Dispatch((w/2+7)/8,(h+7)/8,1);}
            c->CSSetShaderResources(0,3,nulls);c->CSSetUnorderedAccessViews(0,2,zeros,nullptr);
        };
        for(UINT density:bench?std::vector<UINT>{0,1,5,25,100}:std::vector<UINT>{50})for(UINT pattern:bench?std::vector<UINT>{0,1}:std::vector<UINT>{1}){
            for(size_t i=0;i<n;++i){bool finite=pattern?i%100<density:i%(w/2)<w/2*density/100;
                if(finite)colors[i]=i%5?uint32_t(i*7919)&0xf7bdffbf:0; // finite channels, including black
                else {const uint32_t invalid[]={0x7c0,0x7c1,0x3e0000,0x3e0800,0xf8000000,0xfc000000};colors[i]=invalid[i%6];}}
            c->UpdateSubresource(raw.Get(),0,nullptr,colors.data(),w*4,0);
            run(false);auto expectM=Read(d.Get(),c.Get(),outputM.Get(),1),expectZ=Read(d.Get(),c.Get(),outputZ.Get(),4);
            run(true);auto actualM=Read(d.Get(),c.Get(),outputM.Get(),1),actualZ=Read(d.Get(),c.Get(),outputZ.Get(),4);
            Check(expectM==actualM&&expectZ==actualZ,"direct coverage differs");pixels+=n;
            for(size_t i=0;i<n;++i){bool finite=(colors[i]&0x7c0)!=0x7c0&&(colors[i]&0x3e0000)!=0x3e0000&&(colors[i]&0xf8000000)!=0xf8000000;
                Check(finite||actualM[i]==0,"nonfinite marker became visible");activePixels+=actualM[i]==255;}
            // Second eye reads changed live depth and must preserve first-eye results.
            D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;ComPtr<ID3D11DepthStencilView> dsv;HR(d->CreateDepthStencilView(z1.Get(),&dv,&dsv));
            c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.375f,0);run(true,1);auto changedM=Read(d.Get(),c.Get(),outputM.Get(),1),changedZ=Read(d.Get(),c.Get(),outputZ.Get(),4);
            for(UINT y=0;y<h;++y){size_t i=size_t(y)*w;Check(!memcmp(changedM.data()+i,actualM.data()+i,w/2)&&!memcmp(changedZ.data()+i*4,actualZ.data()+i*4,w/2*4),"second eye overwrote first");}
            run(false,1);Check(changedM==Read(d.Get(),c.Get(),outputM.Get(),1)&&changedZ==Read(d.Get(),c.Get(),outputZ.Get(),4),"changed depth differs");
            c->UpdateSubresource(z1.Get(),0,nullptr,final.data(),w*4,0);
            if(bench){std::string label="direct-coverage-"+std::to_string(density)+(pattern?"-scattered":"-contiguous");BandwidthBenchmark(d.Get(),c.Get(),label.c_str(),[&](bool fused){run(fused);});}
        }
    }
    Check(activePixels>0,"fixture never produced visible hands");c->ClearState();
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;HR(messages->GetMessage(i,nullptr,&n));std::vector<char> bytes(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(messages->GetMessage(i,m,&n));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS direct coverage exactPixels="<<pixels<<" activePixels="<<activePixels<<" checks="<<checks<<" hardware="<<hardware<<" debug="<<!bench<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
