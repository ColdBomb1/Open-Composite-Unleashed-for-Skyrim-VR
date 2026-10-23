#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>
#include <array>
#include <utility>

namespace afw_engine {
inline constexpr GUID DepthEyeContract={0x71596726,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x54}};
// A separate contract: world shaders must never qualify a depth lease, or vice versa.
inline bool TagDepthEye(ID3D11DeviceChild* shader,const void* data,SIZE_T bytes){
    if(!shader||!data)return false;
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> r;
    if(FAILED(D3DReflect(data,bytes,IID_PPV_ARGS(&r))))return false;
    for(const auto& [name,family]:std::array<std::pair<const char*,uint32_t>,2>{{{"AFWDepthUtilityEyeV1",8},{"AFWDepthTreeEyeV1",16}}}){
        D3D11_SHADER_INPUT_BIND_DESC binding{};D3D11_SHADER_BUFFER_DESC buffer{};
        if(SUCCEEDED(r->GetResourceBindingDescByName(name,&binding))&&binding.Type==D3D_SIT_CBUFFER&&binding.BindPoint==7&&binding.BindCount==1&&
            SUCCEEDED(r->GetConstantBufferByName(name)->GetDesc(&buffer))&&buffer.Size==16){
            shader->SetPrivateData(DepthEyeContract,sizeof(family),&family);return true;
        }
    }
    return false;
}
inline uint32_t DepthEyeFamily(ID3D11DeviceChild* shader){
    UINT bytes=4;uint32_t family=0;
    if(!shader||FAILED(shader->GetPrivateData(DepthEyeContract,&bytes,&family))||bytes!=4)return 0;
    return family==8||family==16?family:0;
}
inline bool DepthEyePair(ID3D11DeviceContext* c,Microsoft::WRL::ComPtr<ID3D11VertexShader>& vs,
    Microsoft::WRL::ComPtr<ID3D11PixelShader>& ps,uint32_t& family){
    Microsoft::WRL::ComPtr<ID3D11GeometryShader> gs;
    c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);c->GSGetShader(&gs,nullptr,nullptr);
    family=DepthEyeFamily(vs.Get());
    return !gs&&family&&((!ps&&family==8)||DepthEyeFamily(ps.Get())==family);
}
// The caller separately verifies the exact registered main-depth identity.
// Shared shadow maps, color/normal passes, stencil work and auxiliary targets
// cannot inherit a lease merely because a depth-capable shader is bound.
inline bool DepthEyeTarget(ID3D11DeviceContext* c){
    std::array<ID3D11RenderTargetView*,8> colors{};
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> dsv;
    c->OMGetRenderTargets(UINT(colors.size()),colors.data(),&dsv);
    bool color=false;for(auto p:colors)if(p){color=true;p->Release();}
    if(color||!dsv)return false;
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};dsv->GetDesc(&vd);
    if(vd.Format!=DXGI_FORMAT_D24_UNORM_S8_UINT||vd.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||vd.Flags)return false;
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    dsv->GetResource(&resource);if(FAILED(resource.As(&texture)))return false;
    D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);
    if(td.ArraySize!=1||td.SampleDesc.Count!=1||td.Width!=2*td.Height)return false;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> state;UINT ref=0;c->OMGetDepthStencilState(&state,&ref);
    if(!state)return false; // Default LESS is not the observed LESS_EQUAL prepass.
    D3D11_DEPTH_STENCIL_DESC sd{};state->GetDesc(&sd);
    return sd.DepthEnable&&sd.DepthWriteMask==D3D11_DEPTH_WRITE_MASK_ALL&&sd.DepthFunc==D3D11_COMPARISON_LESS_EQUAL&&!sd.StencilEnable;
}
// Finished-eye canvases are rectangular. Qualify by the exact registered
// resource and full packed grid, never by a guessed width/height relationship.
// Original Utility MRTs may write white in this same depth accumulator.
inline bool RegisteredDepthEyeTarget(ID3D11DeviceContext* c,ID3D11Texture2D* expected){
    if(!c||!expected)return false;
    D3D11_TEXTURE2D_DESC grid{};expected->GetDesc(&grid);
    if(!grid.Width||(grid.Width&1)||!grid.Height||grid.MipLevels!=1||grid.ArraySize!=1||grid.SampleDesc.Count!=1)return false;
    std::array<ID3D11RenderTargetView*,8> colors{};Microsoft::WRL::ComPtr<ID3D11DepthStencilView> dsv;
    c->OMGetRenderTargets(UINT(colors.size()),colors.data(),&dsv);
    bool matching=true;
    for(auto* rtv:colors)if(rtv){
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        D3D11_RENDER_TARGET_VIEW_DESC view{};rtv->GetDesc(&view);rtv->GetResource(&resource);rtv->Release();
        if(FAILED(resource.As(&texture)))matching=false;
        else{D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
            matching&=d.Width==grid.Width&&d.Height==grid.Height&&d.MipLevels==1&&d.ArraySize==1&&d.SampleDesc.Count==1&&
                view.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D&&view.Texture2D.MipSlice==0;}
    }
    if(!matching||!dsv)return false;
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;dsv->GetResource(&resource);
    D3D11_DEPTH_STENCIL_VIEW_DESC view{};dsv->GetDesc(&view);
    if(resource.Get()!=expected||view.Format!=DXGI_FORMAT_D24_UNORM_S8_UINT||view.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||view.Flags||view.Texture2D.MipSlice)return false;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> state;UINT ref=0;c->OMGetDepthStencilState(&state,&ref);
    D3D11_DEPTH_STENCIL_DESC desc{};if(state)state->GetDesc(&desc);
    UINT count=1;D3D11_VIEWPORT viewport{};c->RSGetViewports(&count,&viewport);
    return state&&desc.DepthEnable&&desc.DepthWriteMask==D3D11_DEPTH_WRITE_MASK_ALL&&desc.DepthFunc==D3D11_COMPARISON_LESS_EQUAL&&!desc.StencilEnable&&
        count==1&&!viewport.TopLeftX&&!viewport.TopLeftY&&viewport.Width==grid.Width&&viewport.Height==grid.Height;
}
}
