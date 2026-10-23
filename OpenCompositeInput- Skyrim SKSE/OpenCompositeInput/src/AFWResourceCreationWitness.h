#pragma once
#include <Windows.h>
#include <d3d11_3.h>
#include <MinHook.h>
#include <array>
#include <atomic>
#include <mutex>
#include <filesystem>
#include <vector>
#include <cstring>
#include <nlohmann/json.hpp>

// Optional creation provenance, retained on the original COM object so reused
// addresses cannot inherit an old allocation's identity. No resource contents,
// descriptors, reference counts or rendering commands are changed.
namespace afw_resource_creation {
inline constexpr GUID Tag={0x71ceab38,0xb513,0x407a,{0x8f,0x63,0xe9,0x62,0x81,0xa2,0xbc,0x74}};
struct Record {
    uint32_t version=2,kind=0,words=0,initialData=0,thread=0,frames=0,apiVersion=0,textureLayout=0;
    uint64_t ordinal=0;
    std::array<uint32_t,11> descriptor{};
    std::array<uintptr_t,16> stack{};
};
inline std::atomic<bool> enabled=false;
inline std::atomic<uint64_t> observed=0,retained=0,rejected=0,duplicates=0;
inline std::mutex recordMutex;
inline void Store(ID3D11Resource* resource,uint32_t kind,const void* descriptor,uint32_t bytes,bool initial,
    uint32_t apiVersion=0,uint32_t textureLayout=0)noexcept{
    if(!enabled.load(std::memory_order_relaxed)||!resource||!descriptor||!bytes||bytes>44||bytes%4)return;
    std::lock_guard lock(recordMutex);
    Record old{};UINT size=sizeof(old);
    if(SUCCEEDED(resource->GetPrivateData(Tag,&size,&old))){++duplicates;return;}
    const auto ordinal=++observed;if(ordinal>32768){++rejected;return;}
    Record row;row.kind=kind;row.words=bytes/4;row.initialData=initial;row.thread=GetCurrentThreadId();row.ordinal=ordinal;
    row.apiVersion=apiVersion;row.textureLayout=textureLayout;
    memcpy(row.descriptor.data(),descriptor,bytes);
    row.frames=RtlCaptureStackBackTrace(1,UINT(row.stack.size()),reinterpret_cast<void**>(row.stack.data()),nullptr);
    if(!row.frames||FAILED(resource->SetPrivateData(Tag,sizeof(row),&row))){++rejected;return;}
    ++retained;
}
inline void Buffer(ID3D11Buffer* object,const D3D11_BUFFER_DESC* desc,bool initial)noexcept{
    // Capture writable/SRV work buffers, not asset vertex/index uploads.
    if(desc&&(desc->BindFlags&(D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE)))
        Store(object,D3D11_RESOURCE_DIMENSION_BUFFER,desc,sizeof(*desc),initial);
}
inline nlohmann::json Describe(ID3D11Resource* resource){
    using JSON=nlohmann::json;Record row{};UINT size=sizeof(row);
    if(!resource||FAILED(resource->GetPrivateData(Tag,&size,&row))||size!=sizeof(row)||row.version!=2||
       row.words>row.descriptor.size()||!row.words||row.frames>row.stack.size())return {{"available",false}};
    JSON frames=JSON::array();
    for(unsigned i=0;i<row.frames;++i){const auto pc=row.stack[i];HMODULE module=nullptr;
        if(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(pc),&module)){
            std::array<wchar_t,32768> path{};DWORD n=GetModuleFileNameW(module,path.data(),DWORD(path.size()));
            if(n&&n<path.size())frames.push_back({{"module",std::filesystem::path(path.data()).string()},
                {"rva",pc-reinterpret_cast<uintptr_t>(module)}});
            else frames.push_back({{"unresolvedAddress",pc}});
        }else frames.push_back({{"unresolvedAddress",pc}});
    }
    return {{"available",true},{"ordinal",row.ordinal},{"kind",row.kind},{"thread",row.thread},
        {"initialData",bool(row.initialData)},{"apiVersion",row.apiVersion},{"textureLayout",row.textureLayout},
        {"requestedDescriptor",std::vector<uint32_t>(row.descriptor.begin(),row.descriptor.begin()+row.words)},
        {"stack",frames},{"scope","creation caller evidence; not compact ownership authorization"}};
}
class Hooks {
    using Create2=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const D3D11_TEXTURE2D_DESC*,const D3D11_SUBRESOURCE_DATA*,ID3D11Texture2D**);
    using Create3=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const D3D11_TEXTURE3D_DESC*,const D3D11_SUBRESOURCE_DATA*,ID3D11Texture3D**);
    using Create21=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device3*,const D3D11_TEXTURE2D_DESC1*,const D3D11_SUBRESOURCE_DATA*,ID3D11Texture2D1**);
    using Create31=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device3*,const D3D11_TEXTURE3D_DESC1*,const D3D11_SUBRESOURCE_DATA*,ID3D11Texture3D1**);
    struct Entry {void* target=nullptr;void* original=nullptr;uint32_t kind=0;};
    inline static std::array<Entry,16> entries_{};
    inline static size_t count_=0;
    inline static std::mutex mutex_;
    // Some implementations route the newer entry through the legacy one. Keep
    // the public outer call's descriptor/layout instead of its internal wrapper.
    inline static thread_local unsigned nesting_=0;
    struct CallScope { bool outer=nesting_++==0; ~CallScope(){--nesting_;} };
    template<class D>static bool WorkingTexture(const D* desc,const D3D11_SUBRESOURCE_DATA* initial){
        return desc&&((desc->BindFlags&(D3D11_BIND_RENDER_TARGET|D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_UNORDERED_ACCESS))||
            (!initial&&desc->Usage==D3D11_USAGE_DEFAULT&&(desc->BindFlags&D3D11_BIND_SHADER_RESOURCE)));
    }
    template<size_t I>static HRESULT STDMETHODCALLTYPE Two(ID3D11Device* device,const D3D11_TEXTURE2D_DESC* desc,
        const D3D11_SUBRESOURCE_DATA* initial,ID3D11Texture2D** out){
        CallScope call;const auto result=reinterpret_cast<Create2>(entries_[I].original)(device,desc,initial,out);
        if(call.outer&&SUCCEEDED(result)&&out&&*out&&WorkingTexture(desc,initial))
            Store(*out,D3D11_RESOURCE_DIMENSION_TEXTURE2D,desc,sizeof(*desc),initial!=nullptr);
        return result;
    }
    template<size_t I>static HRESULT STDMETHODCALLTYPE Three(ID3D11Device* device,const D3D11_TEXTURE3D_DESC* desc,
        const D3D11_SUBRESOURCE_DATA* initial,ID3D11Texture3D** out){
        CallScope call;const auto result=reinterpret_cast<Create3>(entries_[I].original)(device,desc,initial,out);
        if(call.outer&&SUCCEEDED(result)&&out&&*out&&WorkingTexture(desc,initial))
            Store(*out,D3D11_RESOURCE_DIMENSION_TEXTURE3D,desc,sizeof(*desc),initial!=nullptr);
        return result;
    }
    template<size_t I>static HRESULT STDMETHODCALLTYPE Two1(ID3D11Device3* device,const D3D11_TEXTURE2D_DESC1* desc,
        const D3D11_SUBRESOURCE_DATA* initial,ID3D11Texture2D1** out){
        CallScope call;const auto result=reinterpret_cast<Create21>(entries_[I].original)(device,desc,initial,out);
        static_assert(offsetof(D3D11_TEXTURE2D_DESC1,TextureLayout)==sizeof(D3D11_TEXTURE2D_DESC));
        if(call.outer&&SUCCEEDED(result)&&out&&*out&&WorkingTexture(desc,initial))
            Store(*out,D3D11_RESOURCE_DIMENSION_TEXTURE2D,desc,sizeof(D3D11_TEXTURE2D_DESC),initial!=nullptr,1,desc->TextureLayout);
        return result;
    }
    template<size_t I>static HRESULT STDMETHODCALLTYPE Three1(ID3D11Device3* device,const D3D11_TEXTURE3D_DESC1* desc,
        const D3D11_SUBRESOURCE_DATA* initial,ID3D11Texture3D1** out){
        CallScope call;const auto result=reinterpret_cast<Create31>(entries_[I].original)(device,desc,initial,out);
        static_assert(offsetof(D3D11_TEXTURE3D_DESC1,TextureLayout)==sizeof(D3D11_TEXTURE3D_DESC));
        if(call.outer&&SUCCEEDED(result)&&out&&*out&&WorkingTexture(desc,initial))
            Store(*out,D3D11_RESOURCE_DIMENSION_TEXTURE3D,desc,sizeof(D3D11_TEXTURE3D_DESC),initial!=nullptr,1,desc->TextureLayout);
        return result;
    }
    static bool One(void* target,uint32_t kind){
        for(size_t i=0;i<count_;++i)if(entries_[i].target==target)return entries_[i].kind==kind;
        if(count_==entries_.size())return false;
        static constexpr Create2 twos[]{Two<0>,Two<1>,Two<2>,Two<3>,Two<4>,Two<5>,Two<6>,Two<7>,Two<8>,Two<9>,Two<10>,Two<11>,Two<12>,Two<13>,Two<14>,Two<15>};
        static constexpr Create3 threes[]{Three<0>,Three<1>,Three<2>,Three<3>,Three<4>,Three<5>,Three<6>,Three<7>,Three<8>,Three<9>,Three<10>,Three<11>,Three<12>,Three<13>,Three<14>,Three<15>};
        static constexpr Create21 twos1[]{Two1<0>,Two1<1>,Two1<2>,Two1<3>,Two1<4>,Two1<5>,Two1<6>,Two1<7>,Two1<8>,Two1<9>,Two1<10>,Two1<11>,Two1<12>,Two1<13>,Two1<14>,Two1<15>};
        static constexpr Create31 threes1[]{Three1<0>,Three1<1>,Three1<2>,Three1<3>,Three1<4>,Three1<5>,Three1<6>,Three1<7>,Three1<8>,Three1<9>,Three1<10>,Three1<11>,Three1<12>,Three1<13>,Three1<14>,Three1<15>};
        auto& entry=entries_[count_];entry.target=target;entry.kind=kind;
        void* thunk=kind==3?reinterpret_cast<void*>(twos[count_]):kind==4?reinterpret_cast<void*>(threes[count_]):
            kind==13?reinterpret_cast<void*>(twos1[count_]):reinterpret_cast<void*>(threes1[count_]);
        if(MH_CreateHook(target,thunk,&entry.original)!=MH_OK){entry={};return false;}
        if(MH_EnableHook(target)!=MH_OK){MH_RemoveHook(target);entry={};return false;}
        ++count_;return true;
    }
public:
    static bool Attach(ID3D11Device* device){
        if(!enabled)return true;if(!device)return false;std::lock_guard lock(mutex_);
        auto table=*reinterpret_cast<void***>(device);bool two=One(table[5],3),three=One(table[6],4),extended=true;
        ID3D11Device3* newer=nullptr;
        if(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&newer)))){
            auto t=*reinterpret_cast<void***>(newer);bool a=One(t[54],13),b=One(t[55],14);extended=a&&b;newer->Release();
        }
        return two&&three&&extended;
    }
    static size_t Entries(){std::lock_guard lock(mutex_);return count_;}
};
}
