#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <cstring>
#include <stdexcept>
#include <algorithm>
namespace SKSE::log {
template<class... T>void info(const char*,T&&...){}
template<class... T>void warn(const char*,T&&...){}
template<class... T>void error(const char*,T&&...){}
}
#include "../src/AFWEngineEye.h"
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
#include "AFWVegetationVertices.h"
int main(int argc,char** argv)try{
    Check(argc==4,"usage: VegetationShaderTests installedShaderRoot artifactRoot hardware|warp");
    Includes native,patched;native.installed=patched.installed=argv[1];
    native.overlay=std::filesystem::path(argv[2])/"native";patched.overlay=std::filesystem::path(argv[2])/"overlay";
    const bool hardware=std::string(argv[3])=="hardware";
    Ptr<ID3D11Device> device;Check(SUCCEEDED(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,nullptr)),"create device");
    VegetationVertices(device.Get(),native,patched);
    const std::vector<Variant> variants{
        {"RunGrass.hlsl",32,{}}, {"RunGrass.hlsl",32,{"GRASS_LIGHTING"}},
        {"RunGrass.hlsl",32,{"GRASS_LIGHTING","GRASS_COLLISION"}},
        {"RunGrass.hlsl",32,{"GRASS_LIGHTING","GRASS_COLLISION","SCREEN_SPACE_SHADOWS","LIGHT_LIMIT_FIX","TERRAIN_SHADOWS","CLOUD_SHADOWS","SKYLIGHTING","DYNAMIC_CUBEMAPS","IBL"}},
        {"RunGrass.hlsl",0,{"RENDER_DEPTH"}},
        {"RunGrass.hlsl",0,{"RENDER_DEPTH","GRASS_LIGHTING","GRASS_COLLISION"}},
        {"DistantTree.hlsl",64,{}}, {"DistantTree.hlsl",64,{"DEFERRED"}},
        {"DistantTree.hlsl",64,{"DEFERRED","ALPHA_TEST","DYNAMIC_CUBEMAPS","IBL"}},
        {"DistantTree.hlsl",0,{"RENDER_DEPTH"}}, {"DistantTree.hlsl",0,{"RENDER_DEPTH","ALPHA_TEST"}},
        {"Utility.hlsl",0,{"RENDER_DEPTH"}}, {"Utility.hlsl",0,{"RENDER_SHADOWMAP"}},
        {"Lighting.hlsl",0,{"SKINNED"}}, {"Effect.hlsl",0,{"TEXCOORD","VC"}},
        {"Water.hlsl",0,{"SPECULAR","REFLECTIONS","REFRACTIONS"}}, {"Sky.hlsl",0,{"TEX","CLOUDS"}}
    };
    uint32_t compiled=0;
    for(const auto& v:variants)for(bool vertex:{true,false}){
        auto before=Compile(v,native,vertex),after=Compile(v,patched,vertex);compiled+=2;
        Ptr<ID3D11DeviceChild> shader;
        if(vertex){Ptr<ID3D11VertexShader> s;Check(SUCCEEDED(device->CreateVertexShader(after->GetBufferPointer(),after->GetBufferSize(),nullptr,&s)),"create VS");shader=s;}
        else{Ptr<ID3D11PixelShader> s;Check(SUCCEEDED(device->CreatePixelShader(after->GetBufferPointer(),after->GetBufferSize(),nullptr,&s)),"create PS");shader=s;}
        const bool tagged=afw_engine::TagVegetationEye(shader.Get(),after->GetBufferPointer(),after->GetBufferSize());
        Check(tagged==bool(v.family)&&afw_engine::VegetationEyeFamily(shader.Get())==v.family,"wrong vegetation contract");
        if(v.family){afw_engine::TagShader(shader.Get(),after->GetBufferPointer(),after->GetBufferSize());Check(!afw_engine::Supports(shader.Get()),"vegetation leaked into b7 helper contract");Check(!afw_engine::TagDepthEye(shader.Get(),after->GetBufferPointer(),after->GetBufferSize()),"vegetation leaked into depth contract");}
        if(!v.family)Check(before->GetBufferSize()==after->GetBufferSize()&&std::memcmp(before->GetBufferPointer(),after->GetBufferPointer(),before->GetBufferSize())==0,"excluded shader bytecode changed");
        std::cout<<"PASS "<<v.file<<" "<<(vertex?"VS":"PS")<<" family="<<v.family<<" flags=";
        for(auto flag:v.flags)std::cout<<flag<<",";std::cout<<"\n";
    }
    std::cout<<"PASS "<<compiled<<" native/patched shader compilations; b9 contracts; stereo depth unchanged\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
