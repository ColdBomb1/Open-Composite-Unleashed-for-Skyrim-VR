#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>
#include <array>
#include <utility>
#include <cstring>

namespace afw_engine {
inline constexpr GUID VegetationEyeContract={0x71596726,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x55}};
inline bool TagVegetationEye(ID3D11DeviceChild* shader,const void* code,SIZE_T bytes){
    if(!shader||!code)return false;
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> r;
    if(FAILED(D3DReflect(code,bytes,IID_PPV_ARGS(&r))))return false;
    for(const auto& [name,family]:std::array<std::pair<const char*,uint32_t>,2>{{{"AFWGrassEyeV1",32},{"AFWTreeEyeV1",64}}}){
        D3D11_SHADER_INPUT_BIND_DESC binding{};D3D11_SHADER_BUFFER_DESC buffer{};
        if(FAILED(r->GetResourceBindingDescByName(name,&binding))||binding.Type!=D3D_SIT_CBUFFER||binding.BindPoint!=9||binding.BindCount!=1||
            FAILED(r->GetConstantBufferByName(name)->GetDesc(&buffer))||buffer.Size!=16)continue;
        // Reject a shader whose features introduced another owner of b9.
        D3D11_SHADER_DESC desc{};if(FAILED(r->GetDesc(&desc)))return false;
        for(UINT i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};
            if(FAILED(r->GetResourceBindingDesc(i,&b)))return false;
            if(b.Type==D3D_SIT_CBUFFER&&b.BindPoint<=9&&b.BindPoint+b.BindCount>9&&std::strcmp(b.Name,name))return false;
        }
        return SUCCEEDED(shader->SetPrivateData(VegetationEyeContract,sizeof(family),&family));
    }
    return false;
}
inline uint32_t VegetationEyeFamily(ID3D11DeviceChild* shader){
    UINT bytes=4;uint32_t family=0;
    if(!shader||FAILED(shader->GetPrivateData(VegetationEyeContract,&bytes,&family))||bytes!=4)return 0;
    return family==32||family==64?family:0;
}
// Exact main-depth identity is checked by the caller. Requiring a color
// target and both shaders excludes the depth/occlusion producer and null PS.
inline bool VegetationEyePair(ID3D11DeviceContext* c,ID3D11VertexShader* vs,ID3D11PixelShader* ps,uint32_t& family){
    family=VegetationEyeFamily(vs);
    if(!family||VegetationEyeFamily(ps)!=family)return false;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> color;c->OMGetRenderTargets(1,&color,nullptr);
    return bool(color);
}
}
