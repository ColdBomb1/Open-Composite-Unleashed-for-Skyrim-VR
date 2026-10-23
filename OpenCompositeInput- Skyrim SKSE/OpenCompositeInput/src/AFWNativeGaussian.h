#pragma once
#include "AFWCompactSceneInputs.h"
#include "AFWShaderDeclarations.h"

namespace afw_compact_trial {
// Keep the captured Gaussian arithmetic and native normalized addresses. The
// dispatch origin changes only integer pixel placement; all halo lanes still
// reach the barrier. Only stores are restricted to the selected eye.
class NativeGaussian {
    Ptr<ID3D11ComputeShader> native_,shader_;
    Ptr<ID3D11Buffer> bounds_,previousBounds_;
    Ptr<ID3D11DeviceContext> context_;
    bool horizontal_=false;
public:
    bool Prepare(ID3D11Device* device,ID3D11ComputeShader* native,const Bytes& bytes,bool horizontal){
        Digest hash{};
        const auto wanted=horizontal?"514b24ca90c4e4cd804981e4fb027e05c0227e4b3c3fe52e34d3a99d86494bd2":
            "7f319d9761ae91b57a8a039b619d94a95458e8cb9d914928708dc2b54d3d7edc";
        if(!device||!native||!afw_compact_shader::Hash(bytes,hash)||afw_compact_shader::Hex(hash)!=wanted)return false;
        Ptr<ID3D11Device> owner;native->GetDevice(&owner);if(owner.Get()!=device)return false;
        if(shader_)return native_.Get()==native&&horizontal_==horizontal;
        const char* source=R"(
cbuffer NativeParameters:register(b0){float2 InvSize;float2 Reserved0;float2 MaximumUV;float2 Reserved1;};
cbuffer EyeRegion:register(b13){uint OriginX;uint LowerX;uint UpperX;uint Padding;};
Texture2D<float4> Source:register(t0);
RWTexture2D<float4> Destination:register(u0);
SamplerState NativeSampler:register(s0);
#if HORIZONTAL
#define LANES 978
#define SPAN 960
#else
#define LANES 558
#define SPAN 540
#endif
groupshared float4 Shared[LANES];
#if HORIZONTAL
[numthreads(LANES,1,1)]
#else
[numthreads(1,LANES,1)]
#endif
void main(uint3 group:SV_GroupID,uint3 thread:SV_GroupThreadID){
#if HORIZONTAL
    uint lane=thread.x;
    int relative=int(lane)-9;
    int2 pixel=int2(int(group.x)*SPAN+relative+int(OriginX),int(group.y));
#else
    uint lane=thread.y;
    int relative=int(lane)-9;
    int2 pixel=int2(int(group.x)+int(OriginX),int(group.y)*SPAN+relative);
#endif
    float2 uv=min((float2(pixel)+float2(0.5,0.5))*InvSize,MaximumUV);
    float4 center=Source.SampleLevel(NativeSampler,uv,0);
    Shared[lane]=center;
    GroupMemoryBarrierWithGroupSync();
    if(relative>=0&&relative<SPAN&&pixel.x>=int(LowerX)&&pixel.x<int(UpperX)){
        precise float4 value=Shared[lane-6]*asfloat(0x3d89b1fb);
        value=mad(Shared[lane-8],asfloat(0x3ce9bbf1),value);
        value=mad(Shared[lane-4],asfloat(0x3dfdf86e),value);
        value=mad(Shared[lane-2],asfloat(0x3e37574f),value);
        value=mad(center,asfloat(0x3e4f3776),value);
        value=mad(Shared[lane+2],asfloat(0x3e37574f),value);
        value=mad(Shared[lane+4],asfloat(0x3dfdf86e),value);
        value=mad(Shared[lane+6],asfloat(0x3d89b1fb),value);
        value=mad(Shared[lane+8],asfloat(0x3ce9bbf1),value);
        Destination[pixel]=value;
    }
})";
        const D3D_SHADER_MACRO macros[]={{"HORIZONTAL",horizontal?"1":"0"},{nullptr,nullptr}};
        Ptr<ID3DBlob> code,errors;
        if(FAILED(D3DCompile(source,strlen(source),"AFWNativeGaussian",macros,nullptr,"main","cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors)))return false;
        const std::span<const uint8_t> compiled{static_cast<const uint8_t*>(code->GetBufferPointer()),code->GetBufferSize()};
        const auto declarations=afw_shader_declarations::Prepare(compiled);
        std::set<std::pair<unsigned,unsigned>> bindings;for(const auto& b:declarations.bindings)bindings.insert({unsigned(b.kind),b.slot});
        if(!declarations.valid||bindings!=std::set<std::pair<unsigned,unsigned>>{{0,0},{0,13},{1,0},{2,0},{3,0}}||
            declarations.threads!=(horizontal?std::array<unsigned,3>{978,1,1}:std::array<unsigned,3>{1,558,1}))return false;
        Ptr<ID3D11ComputeShader> shader;if(FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader)))return false;
        D3D11_BUFFER_DESC desc{};desc.ByteWidth=16;desc.Usage=D3D11_USAGE_DYNAMIC;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        Ptr<ID3D11Buffer> buffer;if(FAILED(device->CreateBuffer(&desc,nullptr,&buffer)))return false;
        native_=native;shader_=shader;bounds_=buffer;horizontal_=horizontal;return true;
    }
    static std::array<UINT,3> Groups(bool horizontal,UINT width,UINT height){
        return horizontal?std::array<UINT,3>{((width+1)/2+959)/960,height,1}:
            std::array<UINT,3>{(width+1)/2,(height+539)/540,1};
    }
    static bool Parameters(std::span<const uint8_t> bytes,UINT first,UINT count,UINT width,UINT height){
        if(first||count<2||bytes.size()<32||!width||!height)return false;
        const float expected[]{1.f/width,1.f/height,1.f-1.f/width,1.f-1.f/height};
        for(UINT i=0;i<4;++i){float value;memcpy(&value,bytes.data()+(i<2?i*4:16+(i-2)*4),4);if(value!=expected[i])return false;}
        return true;
    }
    bool Draw(ID3D11DeviceContext* c,UINT eye,UINT width,UINT height){
        if(!shader_||!c||context_||eye>1||!width||!height)return false;
        Ptr<ID3D11ComputeShader> bound;UINT classes=0;c->CSGetShader(&bound,nullptr,&classes);if(bound!=native_||classes)return false;
        // Slot b13 is private to this qualified shader. Restore its exact range.
        Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));UINT first=0,count=4096;
        if(c1)c1->CSGetConstantBuffers1(13,1,&previousBounds_,&first,&count);else c->CSGetConstantBuffers(13,1,&previousBounds_);
        const UINT origin=eye*(width/2),end=origin+(width+1)/2;
        const UINT values[]{origin,origin,end,0};D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(c->Map(bounds_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))return false;
        memcpy(mapped.pData,values,sizeof(values));c->Unmap(bounds_.Get(),0);
        context_=c;c->CSSetConstantBuffers(13,1,bounds_.GetAddressOf());c->CSSetShader(shader_.Get(),nullptr,0);
        const auto groups=Groups(horizontal_,width,height);c->Dispatch(groups[0],groups[1],groups[2]);
        c->CSSetShader(native_.Get(),nullptr,0);auto previous=previousBounds_.Get();
        if(c1)c1->CSSetConstantBuffers1(13,1,&previous,&first,&count);else c->CSSetConstantBuffers(13,1,&previous);
        previousBounds_.Reset();context_.Reset();return true;
    }
};
}
