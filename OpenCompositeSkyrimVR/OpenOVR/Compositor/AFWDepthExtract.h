#pragma once
#include <d3d11_1.h>
#include <wrl/client.h>
#include <array>

namespace afw_depth_extract {
struct Bounds {UINT x,y,width,height;};
inline bool Select(UINT width,UINT height,const D3D11_BOX* region,Bounds& bounds){
    if(!width||!height)return false;
    bounds={0,0,width,height};
    if(!region)return true;
    if(region->front||region->back!=1||region->left>=region->right||region->top>=region->bottom||
        region->right>width||region->bottom>height)return false;
    bounds={region->left,region->top,region->right-region->left,region->bottom-region->top};return true;
}
inline constexpr char Shader[]=R"(
Texture2D<float> DepthIn:register(t0);
RWTexture2D<float> DepthOut:register(u0);
cbuffer Bounds:register(b0){uint2 origin;uint2 extent;};
[numthreads(8,8,1)] void CS_DepthExtract(uint3 id:SV_DispatchThreadID){
    if(any(id.xy>=extent))return;
    uint2 p=origin+id.xy;
    DepthOut[p]=DepthIn.Load(int3(p,0));
})";
// Only the requested rectangle is written. Both eye submissions run extraction
// against their current depth; there is no assumption that the second submission
// sees an unchanged first-submission resource. Full-frame callers keep full work.
inline bool Run(ID3D11DeviceContext* c,ID3D11ComputeShader* shader,ID3D11ShaderResourceView* input,
    ID3D11UnorderedAccessView* output,ID3D11Buffer* constants,const Bounds& bounds){
    if(!c||!shader||!input||!output||!constants||!bounds.width||!bounds.height)return false;
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11ComputeShader> oldCS;ID3D11ClassInstance* classes[256]{};UINT count=256;
    c->CSGetShader(&oldCS,classes,&count);
    ComPtr<ID3D11ShaderResourceView> oldSRV;c->CSGetShaderResources(0,1,&oldSRV);
    ComPtr<ID3D11UnorderedAccessView> oldUAV;c->CSGetUnorderedAccessViews(0,1,&oldUAV);
    ComPtr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
    ComPtr<ID3D11Buffer> oldCB;UINT first=0,length=0;
    if(c1)c1->CSGetConstantBuffers1(0,1,&oldCB,&first,&length);else c->CSGetConstantBuffers(0,1,&oldCB);
    ComPtr<ID3D11Predicate> predicate;BOOL predicateValue=FALSE;c->GetPredication(&predicate,&predicateValue);
    c->SetPredication(nullptr,FALSE);
    c->UpdateSubresource(constants,0,nullptr,&bounds,0,0);
    c->CSSetShader(shader,nullptr,0);c->CSSetConstantBuffers(0,1,&constants);
    c->CSSetShaderResources(0,1,&input);c->CSSetUnorderedAccessViews(0,1,&output,nullptr);
    c->Dispatch((bounds.width+7)/8,(bounds.height+7)/8,1);
    ID3D11UnorderedAccessView* none=nullptr;c->CSSetUnorderedAccessViews(0,1,&none,nullptr);
    c->CSSetShaderResources(0,1,oldSRV.GetAddressOf());c->CSSetUnorderedAccessViews(0,1,oldUAV.GetAddressOf(),nullptr);
    if(c1)c1->CSSetConstantBuffers1(0,1,oldCB.GetAddressOf(),&first,&length);else c->CSSetConstantBuffers(0,1,oldCB.GetAddressOf());
    c->CSSetShader(oldCS.Get(),classes,count);c->SetPredication(predicate.Get(),predicateValue);
    for(UINT i=0;i<count;++i)classes[i]->Release();
    return true;
}
}
