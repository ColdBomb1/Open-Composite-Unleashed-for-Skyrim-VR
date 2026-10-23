#pragma once
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <utility>
namespace afw_engine {
template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
inline constexpr GUID ShaderContract={0x71596726,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x36}};
inline constexpr uint32_t Magic=0x41465736;
struct Constants {uint32_t magic=Magic,version=1,eye=0,enabled=1;};
static_assert(sizeof(Constants)==16);

// Shader-created metadata is checked on the actual bound COM objects, never a
// technique name or an address that may have been recycled after reload.
inline void TagShader(ID3D11DeviceChild* shader,const void* code,SIZE_T size) {
    if(!shader||!code)return;
    Ptr<ID3D11ShaderReflection> reflection;
    if(FAILED(D3DReflect(code,size,IID_PPV_ARGS(&reflection))))return;
    const char* name="AFWEngineEyeV1";uint32_t family=0;
    D3D11_SHADER_INPUT_BIND_DESC binding{};
    for(const auto& entry:std::array<std::pair<const char*,uint32_t>,3>{{{"AFWEffectEyeV1",1},{"AFWWaterEyeV1",2},{"AFWSkyEyeV1",4}}})
        if(SUCCEEDED(reflection->GetResourceBindingDescByName(entry.first,&binding))){name=entry.first;family=entry.second;break;}
    if(FAILED(reflection->GetResourceBindingDescByName(name,&binding)) ||
        binding.Type!=D3D_SIT_CBUFFER || binding.BindPoint!=7 || binding.BindCount!=1)return;
    D3D11_SHADER_BUFFER_DESC buffer{};
    if(FAILED(reflection->GetConstantBufferByName(name)->GetDesc(&buffer))||buffer.Size!=16)return;
    const uint32_t version=1|(family<<8);
    shader->SetPrivateData(ShaderContract,sizeof(version),&version);
}
inline bool ReadShaderFamily(ID3D11DeviceChild* shader,uint32_t& family){
    UINT bytes=4;uint32_t value=0;
    if(!shader||FAILED(shader->GetPrivateData(ShaderContract,&bytes,&value))||bytes!=4)return false;
    family=value>>8;
    return (value&255u)==1&&(family==0||family==1||family==2||family==4);
}
inline uint32_t ShaderFamily(ID3D11DeviceChild* shader){
    uint32_t family=0;ReadShaderFamily(shader,family);return family;
}
inline bool Supports(ID3D11DeviceChild* shader) {
    uint32_t family=0;return ReadShaderFamily(shader,family);
}
}
