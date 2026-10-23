// Offline upper-bound CPU experiment. No production hooks or caches changed.
#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <iostream>
#include <chrono>
#include <vector>
#include <algorithm>
#include <stdexcept>
#include <wrl/client.h>
#include <array>
#include <utility>
#include "../src/AFWEngineEyeShader.h"
using afw_engine::Ptr;
void Check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
void HR(HRESULT result){Check(SUCCEEDED(result),"D3D call failed");}
struct FamilyCache {
    Ptr<ID3D11DeviceChild> shader;bool supported=false;uint32_t family=0;
    bool Read(ID3D11DeviceChild* value,uint32_t& output) {
        // Retain the object to prevent pointer reuse. Valid only for immutable
        // creation metadata; production integration would need that contract.
        if(shader.Get()!=value){shader=value;supported=afw_engine::ReadShaderFamily(value,family);}
        output=family;return supported;
    }
};
struct Queries {
    FamilyCache vsCache,psCache;
    Ptr<ID3D11DepthStencilView> savedDSV;Ptr<ID3D11Resource> savedResource;
    bool Pair(ID3D11DeviceContext* c,bool cached){
        Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;Ptr<ID3D11GeometryShader> gs;
        c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);c->GSGetShader(&gs,nullptr,nullptr);
        uint32_t vf=0,pf=0;
        return !gs&&(cached?vsCache.Read(vs.Get(),vf):afw_engine::ReadShaderFamily(vs.Get(),vf))&&
            (cached?psCache.Read(ps.Get(),pf):afw_engine::ReadShaderFamily(ps.Get(),pf))&&vf==pf;
    }
    bool Depth(ID3D11DeviceContext* c,ID3D11Resource* main,bool cached){
        Ptr<ID3D11DepthStencilView> view;c->OMGetRenderTargets(0,nullptr,&view);if(!view)return false;
        if(cached){if(view!=savedDSV){savedDSV=view;view->GetResource(savedResource.ReleaseAndGetAddressOf());}return savedResource.Get()==main;}
        Ptr<ID3D11Resource> resource;view->GetResource(&resource);return resource.Get()==main;
    }
};
int main()try {
    Ptr<ID3D11Device> device;Ptr<ID3D11DeviceContext> context;
    HR(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context));
    const char* source="cbuffer AFWEngineEyeV1:register(b7){uint4 control;} float4 main():SV_Position{return float4(control);}";
    Ptr<ID3DBlob> vb,pb,error;HR(D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&vb,&error));
    const char* pixel="cbuffer AFWEngineEyeV1:register(b7){uint4 control;} float4 main():SV_Target{return float4(control);}";
    HR(D3DCompile(pixel,strlen(pixel),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&pb,&error));
    std::array<Ptr<ID3D11VertexShader>,2> vs;std::array<Ptr<ID3D11PixelShader>,2> ps;
    std::array<Ptr<ID3D11Texture2D>,2> depth;std::array<Ptr<ID3D11DepthStencilView>,2> views;
    for(unsigned i=0;i<2;++i){HR(device->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs[i]));
        HR(device->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps[i]));
        afw_engine::TagShader(vs[i].Get(),vb->GetBufferPointer(),vb->GetBufferSize());
        afw_engine::TagShader(ps[i].Get(),pb->GetBufferPointer(),pb->GetBufferSize());
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=16;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;d.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        HR(device->CreateTexture2D(&d,nullptr,&depth[i]));HR(device->CreateDepthStencilView(depth[i].Get(),nullptr,&views[i]));}
    Queries q;uint64_t sum=0;
    const auto bind=[&](unsigned i){context->VSSetShader(vs[i].Get(),nullptr,0);context->PSSetShader(ps[i].Get(),nullptr,0);context->OMSetRenderTargets(0,nullptr,views[i].Get());};
    for(unsigned i=0;i<2;++i){bind(i);Check(q.Pair(context.Get(),true)==q.Pair(context.Get(),false),"pair transition mismatch");
        Check(q.Depth(context.Get(),depth[0].Get(),true)==q.Depth(context.Get(),depth[0].Get(),false),"target transition mismatch");}
    context->PSSetShader(nullptr,nullptr,0);Check(!q.Pair(context.Get(),true),"null pixel shader qualified");
    context->OMSetRenderTargets(0,nullptr,nullptr);Check(!q.Depth(context.Get(),depth[0].Get(),true),"null depth qualified");
    // Repeated state is the optimistic case; changes every 8 calls also count
    // cache misses and actual state-set costs equally on both paths.
    for(unsigned changes:{0u,8u}){
        std::array<std::vector<double>,2> values;
        for(unsigned phase=0;phase<4;++phase)for(unsigned sample=0;sample<16;++sample){
            const bool cached=phase==1||phase==2;bind(0);const auto start=std::chrono::steady_clock::now();
            for(unsigned i=0;i<20000;++i){if(changes&&i%changes==0)bind((i/changes)%2);
                sum+=q.Pair(context.Get(),cached);sum+=q.Depth(context.Get(),depth[0].Get(),cached);}
            double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            values[cached].push_back(ms/10); // normalized to 2,000 query pairs
            std::cout<<"SAMPLE changes="<<changes<<" phase="<<phase<<" sample="<<sample<<" cpuMsPer2000="<<ms/10<<'\n';
        }
        for(auto& v:values)std::sort(v.begin(),v.end());
        auto a=(values[0][15]+values[0][16])/2,b=(values[1][15]+values[1][16])/2;
        std::cout<<"BENCH changes="<<changes<<" baselineCpuMsPer2000="<<a<<" cachedCpuMsPer2000="<<b<<" savedCpuMsPer2000="<<a-b<<'\n';
    }
    std::cout<<"PASS accumulated="<<sum<<" cpu_microbenchmark_only=1 not_game_savings=1 deployed=0\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
