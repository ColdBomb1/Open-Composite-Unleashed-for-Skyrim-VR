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
#include "../src/AFWEngineEyeShader.h"
#include "../src/AFWVegetationEye.h"
#include "../src/AFWFinishedEyeGeometry.h"
#include "../src/AFWSceneEye.h"
#include "../src/AFWDeferredEye.h"
using afw_engine::Ptr;
static void Check(bool b,const char* why){if(!b)throw std::runtime_error(why);}
struct Includes:ID3DInclude {
    std::filesystem::path overlay,installed;
    HRESULT Open(D3D_INCLUDE_TYPE,LPCSTR name,LPCVOID,LPCVOID* data,UINT* bytes)override{
        auto path=overlay/name;if(!std::filesystem::exists(path))path=installed/name;
        std::ifstream file(path,std::ios::binary);if(!file){std::cerr<<"Missing include: "<<path.string()<<"\n";return E_FAIL;}
        std::string text((std::istreambuf_iterator<char>(file)),{});
        auto copy=new char[text.size()];std::memcpy(copy,text.data(),text.size());*data=copy;*bytes=UINT(text.size());return S_OK;
    }
    HRESULT Close(LPCVOID data)override{delete[] static_cast<const char*>(data);return S_OK;}
};
struct Variant {const char* file;uint32_t family;std::vector<const char*> flags;};
static Ptr<ID3DBlob> Compile(const Variant& v,Includes& inc,bool vertex){
    std::vector<D3D_SHADER_MACRO> defs{{"VR","1"},{"WINPC","1"},{"DX11","1"},{vertex?"VSHADER":"PSHADER","1"}};
    std::vector<std::pair<std::string,std::string>> values;
    for(auto flag:v.flags){
        std::string text=flag;auto equal=text.find('=');
        values.emplace_back(text.substr(0,equal),equal==std::string::npos?"1":text.substr(equal+1));
    }
    for(const auto& [name,value]:values)defs.push_back({name.c_str(),value.c_str()});
    defs.push_back({nullptr,nullptr});
    auto path=inc.overlay/v.file;if(!std::filesystem::exists(path))path=inc.installed/v.file;
    Ptr<ID3DBlob> code,error;
    auto hr=D3DCompileFromFile(path.c_str(),defs.data(),&inc,"main",vertex?"vs_5_0":"ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr)){
        std::cerr<<v.file<<" "<<(vertex?"VS":"PS")<<"\n";
        for(auto flag:v.flags)std::cerr<<flag<<" ";std::cerr<<"\n";
        if(error&&error->GetBufferSize())std::cerr.write(static_cast<const char*>(error->GetBufferPointer()),error->GetBufferSize());
    }
    Check(SUCCEEDED(hr),"installed shader compilation failed");return code;
}
#include "AFWVegetationVertices.h"
#include "AFWDepthPixels.h"
#include "AFWCSXWaterVariants.h"
int main(int argc,char** argv)try{
    Check(argc==4,"usage: CSXShaderTests stockShaders artifactRoot hardware|warp");
    Includes native,patched;native.installed=patched.installed=argv[1];
    native.overlay=std::filesystem::path(argv[2])/"native";patched.overlay=std::filesystem::path(argv[2])/"overlay";
    Ptr<ID3D11Device> device;Check(SUCCEEDED(D3D11CreateDevice(nullptr,std::string(argv[3])=="hardware"?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,nullptr)),"device");
    VegetationVertices(device.Get(),native,patched);
    DepthPixels(device.Get(),native,patched);
    std::vector<Variant> variants{
        {"Lighting.hlsl",0,{}},{"Lighting.hlsl",0,{"SKINNED"}},{"Lighting.hlsl",0,{"LANDSCAPE"}},
        {"Lighting.hlsl",0,{"TREE_ANIM","DO_ALPHA_TEST"}},
        {"Effect.hlsl",1,{"TEXCOORD","VC"}},{"Effect.hlsl",1,{"TEXCOORD","VC","SKINNED","NORMALS","MOTIONVECTORS_NORMALS"}},
        {"Effect.hlsl",1,{"TEXCOORD","VC","SOFT"}},
        {"Water.hlsl",2,{"SPECULAR","REFLECTIONS","REFRACTIONS"}},
        {"Water.hlsl",2,{"SPECULAR","REFLECTIONS","REFRACTIONS","UNDERWATER"}},
        {"Sky.hlsl",4,{"TEX"}},{"Sky.hlsl",4,{"TEX","CLOUDS"}},{"Sky.hlsl",4,{"TEX","TEXLERP"}},
        {"Sky.hlsl",4,{"TEX","MOONMASK"}},{"Sky.hlsl",4,{"HORIZFADE"}},{"Sky.hlsl",4,{"OCCLUSION"}},
        {"RunGrass.hlsl",32,{}},{"RunGrass.hlsl",32,{"GRASS_LIGHTING","GRASS_COLLISION"}},
        {"DistantTree.hlsl",64,{}},{"DistantTree.hlsl",64,{"DEFERRED","ALPHA_TEST"}},
        {"DistantTree.hlsl",16,{"RENDER_DEPTH","ALPHA_TEST"}},
        {"Utility.hlsl",8,{"RENDER_DEPTH"}},{"Utility.hlsl",8,{"RENDER_DEPTH","VC","ALPHA_TEST","TEXTURE","SKINNED"}},
        {"Utility.hlsl",128,{"RENDER_SHADOWMAP"}},{"Utility.hlsl",128,{"STENCIL_ABOVE_WATER"}},
        { "RunGrass.hlsl",128,{"RENDER_DEPTH"}},
        {"RunGrass.hlsl",128,{"GRASS_OPTIMIZATIONS","GRASS_LIGHTING","GRASS_COLLISION"}},
        {"RunGrass.hlsl",128,{"PBR_GRASS","GRASS_LIGHTING"}}
    };
    AppendAdaptiveBalanceWaterVariants(variants);
    unsigned compiled=0;
    for(const auto& v:variants)for(bool vertex:{false,true}){
        auto before=Compile(v,native,vertex),after=Compile(v,patched,vertex);compiled+=2;
        Ptr<ID3D11DeviceChild> shader;
        if(vertex){Ptr<ID3D11VertexShader> p;Check(SUCCEEDED(device->CreateVertexShader(after->GetBufferPointer(),after->GetBufferSize(),nullptr,&p)),"VS");shader=p;}
        else{Ptr<ID3D11PixelShader> p;Check(SUCCEEDED(device->CreatePixelShader(after->GetBufferPointer(),after->GetBufferSize(),nullptr,&p)),"PS");shader=p;}
        afw_engine::TagShader(shader.Get(),after->GetBufferPointer(),after->GetBufferSize());
        bool vegetation=afw_engine::TagVegetationEye(shader.Get(),after->GetBufferPointer(),after->GetBufferSize());
        bool depth=afw_engine::TagDepthEye(shader.Get(),after->GetBufferPointer(),after->GetBufferSize());
        if(v.family<8)Check(afw_engine::Supports(shader.Get())&&afw_engine::ShaderFamily(shader.Get())==v.family&&!vegetation&&!depth,"geometry contract");
        else if(v.family==8||v.family==16)Check(depth&&!vegetation&&!afw_engine::Supports(shader.Get()),"depth contract");
        else if(v.family==32||v.family==64)Check(vegetation&&!depth&&!afw_engine::Supports(shader.Get()),"vegetation contract");
        else {Check(!depth&&!vegetation&&!afw_engine::Supports(shader.Get()),"excluded contract");Check(before->GetBufferSize()==after->GetBufferSize()&&!memcmp(before->GetBufferPointer(),after->GetBufferPointer(),before->GetBufferSize()),"excluded bytecode changed");}
        std::cout<<"PASS "<<v.file<<" "<<(vertex?"VS":"PS")<<" family="<<v.family<<"\n";
    }
    for(bool vr:{false,true}) {
        D3D_SHADER_MACRO defs[]={{vr?"VR":"FLATRIM","1"},{"COMPUTESHADER","1"},{"WINPC","1"},{"DX11","1"},{nullptr,nullptr}};
        Ptr<ID3DBlob> code,error;
        auto path=patched.overlay/"DeferredCompositeCS.hlsl";
        auto result=D3DCompileFromFile(path.c_str(),defs,&patched,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
        if(FAILED(result)&&error&&error->GetBufferSize())std::cout.write(static_cast<const char*>(error->GetBufferPointer()),error->GetBufferSize());
        if(FAILED(result))std::cout<<"Deferred HRESULT="<<std::hex<<result<<std::dec<<"\n";Check(SUCCEEDED(result),"deferred compile");
        Ptr<ID3D11ComputeShader> shader;Check(SUCCEEDED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader)),"deferred shader");
        Check(afw_deferred::TagShader(shader.Get(),code->GetBufferPointer(),code->GetBufferSize())==vr,"deferred contract");
        std::cout<<"PASS deferred VR="<<vr<<"\n";
    }
    Ptr<ID3D11InfoQueue> q;Check(SUCCEEDED(device.As(&q)),"info queue");
    for(UINT64 i=0;i<q->GetNumStoredMessages();++i){SIZE_T n=0;q->GetMessage(i,nullptr,&n);std::vector<uint8_t> b(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(b.data());q->GetMessage(i,m,&n);Check(m->Severity>D3D11_MESSAGE_SEVERITY_ERROR,m->pDescription);}
    std::cout<<"PASS CSX 3.20.1 AFW integration: "<<compiled<<" compilations, contracts, native depth/vegetation GPU equivalence, zero D3D errors\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
