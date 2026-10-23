#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <vector>
#include <string>
#include <mutex>
#include <cstring>
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWRenderIsolation.h"

namespace afw_compute_catalog {
template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
inline constexpr GUID Identity={0x71596743,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x43}};
// Public D3D debug-name key, also used by CS's shader creation helper.
inline constexpr GUID DebugName={0x429b8c22,0x9188,0x4b0c,{0x87,0x42,0xac,0xb0,0xbf,0x85,0xc2,0x00}};
struct Info {
    uint32_t id=0,bytes=0,x=0,y=0,z=0;
    uint64_t fingerprint=0; // Search aid only; IDs never use this hash for equality.
    std::string label="unclassified",bindings="none",objectName="unnamed";
};
// Bytecode capture is bounded and does not reflect or log in shader creation.
// Reflection and emission are deferred until the separate attribution window.
// IDs belong to COM shader objects, never recycled pointer addresses. Distinct
// objects may have identical bytecode; the report keeps them separately named.
class Catalog {
    struct Pending {Info info;std::vector<uint8_t> code;Ptr<ID3D11ComputeShader> shader;};
    std::array<Pending,afw_isolation::ComputeShaderCapacity> entries_;
    std::mutex mutex_;
    uint32_t next_=1,prepared_=1;
    size_t pendingBytes_=0;
public:
    static constexpr size_t ByteBudget=32*1024*1024, MaxShaderBytes=2*1024*1024;
    static std::string Token(const char* name){
        if(!name||!*name)return "unnamed";
        std::string result;
        for(size_t i=0;name[i]&&i<160;++i){const auto c=static_cast<unsigned char>(name[i]);
            result+=((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c==':'||c=='.'||c=='/'||c=='\\'||c=='-')?char(c):'_';}
        return result;
    }
    static uint32_t Read(ID3D11ComputeShader* shader){
        uint32_t id=0;UINT size=sizeof(id);
        return shader&&SUCCEEDED(shader->GetPrivateData(Identity,&size,&id))&&size==sizeof(id)&&
            id<afw_isolation::ComputeShaderCapacity?id:0;
    }
    static uint32_t Bound(ID3D11DeviceContext* context){
        if(!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return 0;
        Ptr<ID3D11ComputeShader> shader;context->CSGetShader(&shader,nullptr,nullptr);return Read(shader.Get());
    }
    uint32_t Count(){std::lock_guard lock(mutex_);return next_-1;}
    bool Capture(ID3D11ComputeShader* shader,const void* code,size_t size,const char* label){
        if(!shader||!code||!size||size>MaxShaderBytes)return false;
        std::lock_guard lock(mutex_);
        if(Read(shader))return true;
        if(next_==entries_.size()||pendingBytes_+size>ByteBudget)return false;
        auto& p=entries_[next_];p.info.id=next_;p.info.bytes=static_cast<uint32_t>(size);p.info.label=Token(label);
        p.code.resize(size);std::memcpy(p.code.data(),code,size);
        if(FAILED(shader->SetPrivateData(Identity,sizeof(next_),&next_))){p={};return false;}
        p.shader=shader;++next_;pendingBytes_+=size;return true;
    }
    template<class Emit> void Prepare(Emit emit){
        std::lock_guard lock(mutex_);
        for(;prepared_<next_;++prepared_){
            auto& p=entries_[prepared_];auto& info=p.info;
            // Naming happens after CreateComputeShader returns, so read it here
            // in the diagnostic phase, not while capturing bytecode.
            std::array<char,1024> name{};UINT nameSize=UINT(name.size()-1);
            if(p.shader&&SUCCEEDED(p.shader->GetPrivateData(DebugName,&nameSize,name.data())))info.objectName=Token(name.data());
            p.shader.Reset();
            uint64_t hash=14695981039346656037ull;
            for(auto byte:p.code){hash^=byte;hash*=1099511628211ull;}info.fingerprint=hash;
            Ptr<ID3D11ShaderReflection> reflection;
            if(SUCCEEDED(D3DReflect(p.code.data(),p.code.size(),IID_PPV_ARGS(&reflection)))){
                reflection->GetThreadGroupSize(&info.x,&info.y,&info.z);
                D3D11_SHADER_DESC desc{};reflection->GetDesc(&desc);std::string bindings;
                for(UINT i=0;i<desc.BoundResources;++i){
                    D3D11_SHADER_INPUT_BIND_DESC b{};
                    if(FAILED(reflection->GetResourceBindingDesc(i,&b)))continue;
                    if(!bindings.empty())bindings+=';';
                    bindings+=Token(b.Name)+":"+std::to_string(b.Type)+":"+std::to_string(b.BindPoint)+":"+
                        std::to_string(b.BindCount)+":"+std::to_string(b.Dimension);
                    if(b.Type==D3D_SIT_CBUFFER){D3D11_SHADER_BUFFER_DESC cb{};
                        if(SUCCEEDED(reflection->GetConstantBufferByName(b.Name)->GetDesc(&cb)))bindings+=":"+std::to_string(cb.Size);}
                }
                if(!bindings.empty())info.bindings=std::move(bindings);
            }
            pendingBytes_-=p.code.size();std::vector<uint8_t>().swap(p.code);
            emit(info);
        }
    }
};
inline Catalog catalog;
}
