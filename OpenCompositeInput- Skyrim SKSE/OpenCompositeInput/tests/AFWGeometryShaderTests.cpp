#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <cstring>
#include <stdexcept>
namespace SKSE::log {
template<class... T>void info(const char*,T&&...){}
template<class... T>void warn(const char*,T&&...){}
template<class... T>void error(const char*,T&&...){}
}
#include "../src/AFWEngineEyeShader.h"
using afw_engine::Ptr;
static void Check(bool b,const char* why){if(!b)throw std::runtime_error(why);}
struct Includes:ID3DInclude {
    std::filesystem::path overlay,installed;
    HRESULT Open(D3D_INCLUDE_TYPE,LPCSTR name,LPCVOID,LPCVOID* data,UINT* bytes)override{
        auto path=overlay/name;if(!std::filesystem::exists(path))path=installed/name;
        std::ifstream file(path,std::ios::binary);if(!file)return E_FAIL;
        std::string text((std::istreambuf_iterator<char>(file)),{});
        auto copy=new char[text.size()];std::memcpy(copy,text.data(),text.size());*data=copy;*bytes=UINT(text.size());return S_OK;
    }
    HRESULT Close(LPCVOID data)override{delete[] static_cast<const char*>(data);return S_OK;}
};
struct Variant {const char* file;uint32_t family;std::vector<const char*> flags;};
static Ptr<ID3DBlob> Compile(const Variant& v,Includes& inc,bool vertex){
    std::vector<D3D_SHADER_MACRO> defs{{"VR","1"},{"WINPC","1"},{"DX11","1"},{vertex?"VSHADER":"PSHADER","1"}};
    for(auto flag:v.flags)defs.push_back({flag,"1"});defs.push_back({nullptr,nullptr});
    auto path=inc.overlay/v.file;if(!std::filesystem::exists(path))path=inc.installed/v.file;
    Ptr<ID3DBlob> code,error;
    auto hr=D3DCompileFromFile(path.c_str(),defs.data(),&inc,"main",vertex?"vs_5_0":"ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr)){std::cerr<<v.file<<" "<<(vertex?"VS":"PS")<<"\n";if(error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());}
    Check(SUCCEEDED(hr),"installed shader compilation failed");return code;
}
int main(int argc,char** argv)try{
    Check(argc==3,"usage: GeometryShaderTests installedShaderRoot artifactRoot");
    Includes native,patched;native.installed=patched.installed=argv[1];
    native.overlay=std::filesystem::path(argv[2])/"native";patched.overlay=std::filesystem::path(argv[2])/"overlay";
    Ptr<ID3D11Device> device;Check(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,nullptr)),"create device");
    const std::vector<Variant> variants{
        {"Effect.hlsl",1,{"TEXCOORD","VC"}},
        {"Effect.hlsl",1,{"TEXCOORD","VC","NORMALS","LIGHTING","MOTIONVECTORS_NORMALS"}},
        {"Effect.hlsl",1,{"TEXCOORD","VC","SKINNED","NORMALS","MOTIONVECTORS_NORMALS"}},
        {"Effect.hlsl",1,{"TEXCOORD","VC","SOFT"}},
        {"Effect.hlsl",1,{"TEXCOORD","MEMBRANE","NORMALS"}},
        {"Water.hlsl",2,{"SPECULAR","REFLECTIONS","REFRACTIONS"}},
        {"Water.hlsl",2,{"SPECULAR","REFLECTIONS","REFRACTIONS","UNDERWATER"}},
        {"Sky.hlsl",4,{"TEX"}}, {"Sky.hlsl",4,{"DITHER"}},
        {"Sky.hlsl",4,{"TEX","CLOUDS"}}, {"Sky.hlsl",4,{"TEX","TEXLERP"}},
        {"Sky.hlsl",4,{"TEX","MOONMASK"}}, {"Sky.hlsl",4,{"HORIZFADE"}},
        {"Sky.hlsl",4,{"OCCLUSION"}},
        {"Lighting.hlsl",0,{}}, {"Lighting.hlsl",0,{"SKINNED"}},
        {"Lighting.hlsl",0,{"LANDSCAPE"}}
    };
    uint32_t compiled=0;
    for(const auto& v:variants)for(bool vertex:{true,false}){
        auto before=Compile(v,native,vertex),after=Compile(v,patched,vertex);compiled+=2;
        Ptr<ID3D11DeviceChild> shader;
        if(vertex){Ptr<ID3D11VertexShader> s;Check(SUCCEEDED(device->CreateVertexShader(after->GetBufferPointer(),after->GetBufferSize(),nullptr,&s)),"create VS");shader=s;}
        else{Ptr<ID3D11PixelShader> s;Check(SUCCEEDED(device->CreatePixelShader(after->GetBufferPointer(),after->GetBufferSize(),nullptr,&s)),"create PS");shader=s;}
        afw_engine::TagShader(shader.Get(),after->GetBufferPointer(),after->GetBufferSize());
        Check(afw_engine::Supports(shader.Get())&&afw_engine::ShaderFamily(shader.Get())==v.family,"installed variant missing matching family contract");
        if(!v.family)Check(before->GetBufferSize()==after->GetBufferSize()&&std::memcmp(before->GetBufferPointer(),after->GetBufferPointer(),before->GetBufferSize())==0,"Lighting bytecode changed");
        std::cout<<"PASS "<<v.file<<" "<<(vertex?"VS":"PS")<<" family="<<v.family<<" flags=";
        for(auto flag:v.flags)std::cout<<flag<<",";std::cout<<"\n";
    }
    std::cout<<"PASS "<<compiled<<" native/patched shader compilations; family contracts; existing Lighting bytecode unchanged\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
