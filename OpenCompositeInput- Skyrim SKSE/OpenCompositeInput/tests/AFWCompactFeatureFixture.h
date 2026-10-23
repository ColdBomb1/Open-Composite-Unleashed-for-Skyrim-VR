#pragma once
#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <array>
#include <string>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include "../src/AFWCompactShaderBank.h"
#include "../src/AFWCompactWorkDomain.h"
using Microsoft::WRL::ComPtr;
template<class T>using Ptr=ComPtr<T>;
static void Check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
static void HR(HRESULT hr,const char* why){Check(SUCCEEDED(hr),why);}
static void Near(float a,float b,const char* why){if(!std::isfinite(a)||std::abs(a-b)>3e-4f){std::cerr<<why<<" "<<a<<" != "<<b<<"\n";throw std::runtime_error(why);}}
struct F4{float x,y,z,w;};
static std::string Read(const std::filesystem::path& p){std::ifstream f(p,std::ios::binary);Check(bool(f),"read source");return {(std::istreambuf_iterator<char>(f)),{}};}
struct Includes:ID3DInclude {
    std::filesystem::path native,overlay;
    std::filesystem::path Path(const char* name){auto p=(overlay/name).make_preferred();if(overlay.empty()||!std::filesystem::exists(p))p=(native/name).make_preferred();return p;}
    HRESULT Open(D3D_INCLUDE_TYPE,LPCSTR name,LPCVOID,LPCVOID* data,UINT* size)override{
        std::ifstream f(Path(name),std::ios::binary);if(!f)return E_FAIL;std::string s((std::istreambuf_iterator<char>(f)),{});
        auto p=new char[s.size()];memcpy(p,s.data(),s.size());*data=p;*size=UINT(s.size());return S_OK;
    }
    HRESULT Close(LPCVOID p)override{delete[] static_cast<const char*>(p);return S_OK;}
};
static Ptr<ID3DBlob> Compile(Includes& inc,const std::string& source,int eye,std::vector<D3D_SHADER_MACRO> defs,const char* profile="cs_5_0"){
    std::string e=std::to_string(eye);if(eye>=0)defs.push_back({"AFW_COMPACT_EYE",e.c_str()});defs.push_back({nullptr,nullptr});
    Ptr<ID3DBlob> code,error;auto hr=D3DCompile(source.data(),source.size(),"compact-feature",defs.data(),&inc,"main",profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer())<<"\n";HR(hr,"compile feature");return code;
}
static std::span<const uint8_t> Bytes(ID3DBlob* b){return {static_cast<const uint8_t*>(b->GetBufferPointer()),b->GetBufferSize()};}
static Ptr<ID3D11ShaderReflection> Reflect(ID3DBlob* b){Ptr<ID3D11ShaderReflection> r;HR(D3DReflect(b->GetBufferPointer(),b->GetBufferSize(),IID_PPV_ARGS(&r)),"reflect feature");return r;}
struct Constants {
    struct CB{std::string name;UINT slot;std::vector<uint8_t> bytes;ID3D11ShaderReflectionConstantBuffer* reflection;};
    std::vector<CB> cbs;
    Ptr<ID3D11ShaderReflection> r;
    explicit Constants(ID3DBlob* code):r(Reflect(code)){
        D3D11_SHADER_DESC sd{};HR(r->GetDesc(&sd),"shader desc");
        for(UINT i=0;i<sd.ConstantBuffers;++i){auto cb=r->GetConstantBufferByIndex(i);D3D11_SHADER_BUFFER_DESC d{};HR(cb->GetDesc(&d),"CB desc");
            D3D11_SHADER_INPUT_BIND_DESC binding{};if(FAILED(r->GetResourceBindingDescByName(d.Name,&binding))||binding.Type!=D3D_SIT_CBUFFER)continue;
            cbs.push_back({d.Name,binding.BindPoint,std::vector<uint8_t>(d.Size),cb});
            auto& bytes=cbs.back().bytes;
            for(UINT v=0;v<d.Variables;++v){auto var=cb->GetVariableByIndex(v);D3D11_SHADER_VARIABLE_DESC vd{};D3D11_SHADER_TYPE_DESC td{};
                HR(var->GetDesc(&vd),"var desc");HR(var->GetType()->GetDesc(&td),"type desc");
                if((td.Class==D3D_SVC_MATRIX_ROWS||td.Class==D3D_SVC_MATRIX_COLUMNS)&&td.Rows==4&&td.Columns==4)
                    for(UINT m=0;m<std::max(1u,td.Elements);++m)for(UINT k=0;k<4;++k){float one=1;memcpy(bytes.data()+vd.StartOffset+m*64+k*20,&one,4);}
            }
        }
    }
    void Set(const char* name,const void* data,size_t size){
        for(auto& cb:cbs){D3D11_SHADER_BUFFER_DESC d{};cb.reflection->GetDesc(&d);
            for(UINT i=0;i<d.Variables;++i){D3D11_SHADER_VARIABLE_DESC v{};cb.reflection->GetVariableByIndex(i)->GetDesc(&v);
                std::string n=v.Name;auto pos=n.rfind("::");if(pos!=std::string::npos)n=n.substr(pos+2);
                if(n==name)memcpy(cb.bytes.data()+v.StartOffset,data,std::min<size_t>(size,v.Size));
            }
        }
    }
    void Set(const char* name,F4 value){Set(name,&value,sizeof(value));}
    void Bind(ID3D11Device* d,ID3D11DeviceContext* c){for(auto& cb:cbs){
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(cb.bytes.size());bd.Usage=D3D11_USAGE_DEFAULT;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA initial{cb.bytes.data()};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&initial,&b),"feature CB");auto raw=b.Get();c->CSSetConstantBuffers(cb.slot,1,&raw);
    }}
};
struct Texture {Ptr<ID3D11Texture2D> texture;Ptr<ID3D11ShaderResourceView> srv;std::vector<Ptr<ID3D11UnorderedAccessView>> uavs;};
static Texture Tex(ID3D11Device* d,UINT w,UINT h,UINT mips,const std::vector<F4>* input=nullptr,DXGI_FORMAT format=DXGI_FORMAT_R32G32B32A32_FLOAT){
    Texture t;D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=mips;td.ArraySize=td.SampleDesc.Count=1;
    td.Format=format;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_RENDER_TARGET;
    std::vector<uint16_t> normalized;
    if(input&&format==DXGI_FORMAT_R16G16B16A16_UNORM){normalized.resize(input->size()*4);for(size_t i=0;i<input->size();++i)for(unsigned k=0;k<4;++k)
        normalized[i*4+k]=uint16_t(std::round(std::clamp(reinterpret_cast<const float*>(&(*input)[i])[k],0.f,1.f)*65535.f));}
    const bool unorm=format==DXGI_FORMAT_R16G16B16A16_UNORM;
    D3D11_SUBRESOURCE_DATA init{input?(unorm?static_cast<const void*>(normalized.data()):input->data()):nullptr,w*(unorm?8u:16u),0};HR(d->CreateTexture2D(&td,input?&init:nullptr,&t.texture),"feature texture");
    HR(d->CreateShaderResourceView(t.texture.Get(),nullptr,&t.srv),"feature SRV");
    for(UINT mip=0;mip<mips;++mip){D3D11_UNORDERED_ACCESS_VIEW_DESC vd{};vd.Format=td.Format;vd.ViewDimension=D3D11_UAV_DIMENSION_TEXTURE2D;vd.Texture2D.MipSlice=mip;
        Ptr<ID3D11UnorderedAccessView> u;HR(d->CreateUnorderedAccessView(t.texture.Get(),&vd,&u),"feature UAV");t.uavs.push_back(u);}
    return t;
}
static std::vector<F4> Readback(ID3D11Device* d,ID3D11DeviceContext* c,Texture& t,UINT mip=0){
    c->ClearState();D3D11_TEXTURE2D_DESC td{};t.texture->GetDesc(&td);UINT w=std::max(1u,td.Width>>mip),h=std::max(1u,td.Height>>mip);
    td.Width=w;td.Height=h;td.MipLevels=1;td.BindFlags=td.MiscFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"staging feature");c->CopySubresourceRegion(staging.Get(),0,0,0,0,t.texture.Get(),mip,nullptr);
    D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map),"map feature");std::vector<F4> result(w*h);
    for(UINT y=0;y<h;++y){auto row=static_cast<const char*>(map.pData)+y*map.RowPitch;
        if(td.Format==DXGI_FORMAT_R16G16B16A16_UNORM){auto values=reinterpret_cast<const uint16_t*>(row);for(UINT x=0;x<w;++x)for(unsigned k=0;k<4;++k)reinterpret_cast<float*>(&result[y*w+x])[k]=values[x*4+k]/65535.f;}
        else memcpy(result.data()+y*w,row,w*sizeof(F4));}
    c->Unmap(staging.Get(),0);return result;
}
static Constants Defaults(ID3DBlob* code,UINT w,UINT h){
    Constants cb(code);cb.Set("FrameDim",F4{float(w),float(h)});cb.Set("RcpFrameDim",F4{1.f/w,1.f/h});cb.Set("TexDim",F4{float(w),float(h)});cb.Set("RcpTexDim",F4{1.f/w,1.f/h});
    cb.Set("BufferDim",F4{float(w),float(h),1.f/w,1.f/h});cb.Set("CameraData",F4{100,0,99,100});cb.Set("StereoEnabled",F4{1});
    cb.Set("DynamicResolutionParams1",F4{1,1,1,1});cb.Set("DynamicResolutionParams2",F4{1,1,1,1});cb.Set("DispatchExtent",F4{float(w),float(h)});
    cb.Set("DepthSigma",F4{.01f});cb.Set("MaxBlendFactor",F4{.5f});return cb;
}
static void Run(ID3D11Device* d,ID3D11DeviceContext* c,ID3DBlob* code,Constants& cb,const afw_compact_work::Dispatch& plan,
                std::span<ID3D11ShaderResourceView* const> inputs,std::span<ID3D11UnorderedAccessView* const> outputs,unsigned legacyEye=2){
    Check(plan.valid,"valid actual-view dispatch");c->ClearState();cb.Bind(d,c);
    if(legacyEye<2){const uint32_t packedLease[8]={0x41465742u,1u,legacyEye,1u,97u,53u,13u,7u};
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(packedLease);bd.Usage=D3D11_USAGE_DEFAULT;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init{packedLease};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&init,&b),"stale legacy eye lease");auto raw=b.Get();c->CSSetConstantBuffers(7,1,&raw);}
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> s;HR(d->CreateSamplerState(&sd,&s),"sampler");ID3D11SamplerState* samplers[2]={s.Get(),s.Get()};c->CSSetSamplers(0,2,samplers);
    c->CSSetShaderResources(0,UINT(inputs.size()),inputs.data());c->CSSetUnorderedAccessViews(0,UINT(outputs.size()),outputs.data(),nullptr);
    Ptr<ID3D11ComputeShader> cs;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&cs),"feature CS");c->CSSetShader(cs.Get(),nullptr,0);c->Dispatch(plan.x,plan.y,plan.z);c->ClearState();
}
