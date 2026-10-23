#pragma once
#include "AFWCompactSceneInputs.h"
#include "AFWShaderDeclarations.h"

namespace afw_compact_trial {
// Keep the captured bilateral arithmetic and native integer addresses. The
// dispatch origin changes only integer pixel placement; all halo lanes still
// reach the barrier. Only stores are restricted to the selected eye.
class NativeVolumetricBlur {
    Ptr<ID3D11ComputeShader> native_,shader_;
    Ptr<ID3D11Buffer> bounds_,previousBounds_;
    Ptr<ID3D11DeviceContext> context_;
    bool horizontal_=false;
public:
    bool Prepare(ID3D11Device* device,ID3D11ComputeShader* native,const Bytes& bytes,bool horizontal){
        Digest hash{};
        const auto wanted=horizontal?"8925048969d683bfffac58d2b6e2fd048b8c58847bae6fa66418759b57dd7128":
            "49d07b2de10aac48e585707a0a5e4558a14ccd4c0a297dc4974cd6a63be9950f";
        if(!device||!native||!afw_compact_shader::Hash(bytes,hash)||afw_compact_shader::Hex(hash)!=wanted)return false;
        Ptr<ID3D11Device> owner;native->GetDevice(&owner);if(owner.Get()!=device)return false;
        if(shader_)return native_.Get()==native&&horizontal_==horizontal;
        const char* source=R"(
cbuffer NativeParameters:register(b1){int2 ScreenSize;int2 ScreenSizeMin1;};
cbuffer EyeRegion:register(b13){uint OriginX;uint LowerX;uint UpperX;uint Padding;};
Texture2D<float> Source:register(t0);
Texture2D<float> Depth:register(t1);
RWTexture2D<float> Destination:register(u0);
groupshared float Shared[256];
groupshared float SharedDepth[256];
#if HORIZONTAL
[numthreads(256,1,1)]
#else
[numthreads(1,256,1)]
#endif
void main(uint3 group:SV_GroupID,uint3 thread:SV_GroupThreadID){
#if HORIZONTAL
    uint lane=thread.x;
    int relative=int(lane)-12;
    int2 pixel=int2(int(group.x)*232+relative+int(OriginX),int(group.y));
#else
    uint lane=thread.y;
    int relative=int(lane)-12;
    int2 pixel=int2(int(group.x)+int(OriginX),int(group.y)*232+relative);
#endif
    int2 samplePixel=min(pixel,ScreenSizeMin1);
    float center=Source.Load(int3(samplePixel,0));
    float centerDepth=Depth.Load(int3(samplePixel,0));
    Shared[lane]=center;SharedDepth[lane]=centerDepth;
    GroupMemoryBarrierWithGroupSync();
    if(relative>=0&&relative<232&&pixel.x>=int(LowerX)&&pixel.x<int(UpperX)){
        precise float diff=mad(centerDepth,4.0,-SharedDepth[lane-12]);
        diff=diff-SharedDepth[lane-6];diff=diff-SharedDepth[lane+6];diff=diff-SharedDepth[lane+12];
        precise float value=Shared[lane-6]*0.210431;
        value=mad(Shared[lane-12],0.178400,value);
        value=mad(center,0.222338,value);
        value=mad(Shared[lane+6],0.210431,value);
        value=mad(Shared[lane+12],0.178400,value);
        Destination[pixel]=abs(diff)<=0.002?value:center;
    }
})";
        const D3D_SHADER_MACRO macros[]={{"HORIZONTAL",horizontal?"1":"0"},{nullptr,nullptr}};
        Ptr<ID3DBlob> code,errors;
        if(FAILED(D3DCompile(source,strlen(source),"AFWNativeVolumetricBlur",macros,nullptr,"main","cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors)))return false;
        const std::span<const uint8_t> compiled{static_cast<const uint8_t*>(code->GetBufferPointer()),code->GetBufferSize()};
        const auto declarations=afw_shader_declarations::Prepare(compiled);
        std::set<std::pair<unsigned,unsigned>> bindings;for(const auto& b:declarations.bindings)bindings.insert({unsigned(b.kind),b.slot});
        if(!declarations.valid||bindings!=std::set<std::pair<unsigned,unsigned>>{{0,1},{0,13},{1,0},{1,1},{2,0}}||
            declarations.threads!=(horizontal?std::array<unsigned,3>{256,1,1}:std::array<unsigned,3>{1,256,1}))return false;
        Ptr<ID3D11ComputeShader> shader;if(FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader)))return false;
        D3D11_BUFFER_DESC desc{};desc.ByteWidth=16;desc.Usage=D3D11_USAGE_DYNAMIC;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        Ptr<ID3D11Buffer> buffer;if(FAILED(device->CreateBuffer(&desc,nullptr,&buffer)))return false;
        native_=native;shader_=shader;bounds_=buffer;horizontal_=horizontal;return true;
    }
    static std::array<UINT,3> Groups(bool horizontal,UINT width,UINT height){
        return horizontal?std::array<UINT,3>{((width+1)/2+231)/232,height,1}:
            std::array<UINT,3>{(width+1)/2,(height+231)/232,1};
    }
    static bool Parameters(std::span<const uint8_t> bytes,UINT first,UINT count,UINT width,UINT height){
        if(first||count<1||bytes.size()<16||!width||!height)return false;
        const uint32_t expected[]{width,height,width-1,height-1};
        return !memcmp(bytes.data(),expected,sizeof(expected));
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
