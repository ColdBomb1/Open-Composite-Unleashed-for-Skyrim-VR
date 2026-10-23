#pragma once
#include <Windows.h>
#include <d3d11.h>
#include <atomic>
#include <array>
#include <cstring>
#include <string>
#include <mutex>
#include <MinHook.h>
#include <utility>
#include "AFWInputLayoutMetadata.h"
#include "AFWDirectStereoRequest.h"
namespace afw_ui_capture {
// Opt-in, bounded metadata attached to the original objects. No shader rewrite.
inline constexpr GUID Bytecode{0x73c83022,0x35ce,0x481a,{0xb4,0x93,0xc1,0x10,0xa2,0x96,0x00,0x98}};
using afw_input_layout::Layout;
inline constexpr GUID Identity{0x73c83024,0x35ce,0x481a,{0xb4,0x93,0xc1,0x10,0xa2,0x96,0x00,0x98}};
// Compact identification survives the optional full-bytecode quota. Used only
// for offline cache matching; never a substitute for required vertex bytecode.
struct ShaderIdentity {UINT version=1,size=0;std::array<unsigned char,16> dxbc{};uint64_t fnv=14695981039346656037ull;};
static_assert(sizeof(ShaderIdentity)==32);
using afw_input_layout::Element;
inline bool Enabled(){
    if(afw_direct::Requested())return true;
    static const bool requested=[] {
        wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);
        std::wstring path(exe);path.resize(path.find_last_of(L"\\/")+1);
        return GetFileAttributesW((path+L"UIProducerCapture.request").c_str())!=INVALID_FILE_ATTRIBUTES ||
            GetFileAttributesW((path+L"HandGeometryCapture.request").c_str())!=INVALID_FILE_ATTRIBUTES;
    }();return requested;
}
inline std::atomic<uint64_t> stored=0;
inline std::atomic<uint64_t> vertexStored=0;
inline std::atomic<uint64_t> identityStored=0;
inline std::atomic<uint64_t> layoutStored=0,shaderRejected=0,layoutRejected=0,duplicates=0;
inline std::mutex metadataMutex;
inline bool Store(ID3D11DeviceChild* object,const GUID& key,const void* bytes,UINT size){
    if(!object||!bytes||!size||size>512*1024)return false;
    std::lock_guard lock(metadataMutex);
    // D3D interns shaders/layouts: repeated creation can return the same object.
    // Its first immutable creation record remains valid and must be charged once.
    UINT existing=0;
    if(SUCCEEDED(object->GetPrivateData(key,&existing,nullptr))&&existing){++duplicates;return true;}
    const bool layout=IsEqualGUID(key,Layout)!=0;
    if(IsEqualGUID(key,Bytecode)&&size>=32&&!memcmp(bytes,"DXBC",4)&&identityStored.load()+sizeof(ShaderIdentity)<=2ull*1024*1024){
        ShaderIdentity id;id.size=size;const auto* data=static_cast<const unsigned char*>(bytes);
        memcpy(id.dxbc.data(),data+4,id.dxbc.size());for(UINT i=0;i<size;++i){id.fnv^=data[i];id.fnv*=1099511628211ull;}
        UINT old=0;
        if(FAILED(object->GetPrivateData(Identity,&old,nullptr))||!old)
            if(SUCCEEDED(object->SetPrivateData(Identity,sizeof(id),&id)))identityStored+=sizeof(id);
    }
    ID3D11VertexShader* vertex=nullptr;
    const bool isVertex=!layout&&SUCCEEDED(object->QueryInterface(__uuidof(ID3D11VertexShader),reinterpret_cast<void**>(&vertex)));
    if(vertex)vertex->Release();
    auto& used=layout?layoutStored:isVertex?vertexStored:stored;
    auto& rejected=layout?layoutRejected:shaderRejected;
    // Shader permutations must not consume the small layout metadata reserve.
    const uint64_t budget=layout?8ull*1024*1024:isVertex?64ull*1024*1024:128ull*1024*1024;
    if(used.load()+size>budget){++rejected;return false;}
    if(FAILED(object->SetPrivateData(key,size,bytes))){++rejected;return false;}
    used.fetch_add(size);return true;
}
inline void Shader(ID3D11DeviceChild* object,const void* bytes,SIZE_T size){
    if(!Enabled()){
        static const bool finished=[] {wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::wstring path(exe);path.resize(path.find_last_of(L"\\/")+1);
            return GetFileAttributesW((path+L"FinishedEyeWorld.request").c_str())!=INVALID_FILE_ATTRIBUTES;}();
        if(!finished||!object)return;
        ID3D11VertexShader* vertex=nullptr;
        if(FAILED(object->QueryInterface(__uuidof(ID3D11VertexShader),reinterpret_cast<void**>(&vertex))))return;
        vertex->Release(); // Finished-eye retention needs VS signatures only.
    }
    if(size<=512*1024)Store(object,Bytecode,bytes,UINT(size));
}
inline bool DescribeLayout(ID3D11InputLayout* object,const D3D11_INPUT_ELEMENT_DESC* elements,UINT count){
    if(!object||!elements||!count||count>32)return false;
    std::array<Element,32> out{};
    for(UINT i=0;i<count;++i){const auto& e=elements[i];auto& v=out[i];
        if(!e.SemanticName||strnlen_s(e.SemanticName,64)>=64)return false;
        strcpy_s(v.semantic,e.SemanticName);v.index=e.SemanticIndex;v.format=e.Format;v.slot=e.InputSlot;
        v.offset=e.AlignedByteOffset;v.classification=e.InputSlotClass;v.step=e.InstanceDataStepRate;
    }
    return Store(object,Layout,out.data(),count*sizeof(Element));
}
// Different device wrappers can expose different public creation entries. Do
// not assume the first device seen while loading supplies every later layout.
class LayoutHooks {
    using Create=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const D3D11_INPUT_ELEMENT_DESC*,UINT,const void*,SIZE_T,ID3D11InputLayout**);
    struct Entry {void* target=nullptr;Create original=nullptr;};
    static inline std::array<Entry,8> entries_{};
    static inline size_t count_=0;
    static inline std::mutex mutex_;
    template<size_t I> static HRESULT STDMETHODCALLTYPE Make(ID3D11Device* d,const D3D11_INPUT_ELEMENT_DESC* e,UINT count,const void* code,SIZE_T size,ID3D11InputLayout** out){
        const auto hr=entries_[I].original(d,e,count,code,size,out);
        if(SUCCEEDED(hr)&&out&&*out){++created;DescribeLayout(*out,e,count);}return hr;
    }
    template<size_t... I> static auto Thunks(std::index_sequence<I...>){return std::array<Create,sizeof...(I)>{&Make<I>...};}
public:
    static inline std::atomic<uint64_t> created=0,failures=0;
    static bool Attach(ID3D11Device* d){
        if(!d)return false;
        std::lock_guard lock(mutex_);
        const auto target=(*reinterpret_cast<void***>(d))[11];
        for(size_t i=0;i<count_;++i)if(entries_[i].target==target)return true;
        if(!target||count_==entries_.size()){++failures;return false;}
        const auto init=MH_Initialize();if(init!=MH_OK&&init!=MH_ERROR_ALREADY_INITIALIZED){++failures;return false;}
        auto& entry=entries_[count_];
        static const auto thunks=Thunks(std::make_index_sequence<8>{});
        if(MH_CreateHook(target,reinterpret_cast<void*>(thunks[count_]),reinterpret_cast<void**>(&entry.original))!=MH_OK){++failures;return false;}
        entry.target=target;
        if(MH_EnableHook(target)!=MH_OK){MH_RemoveHook(target);entry={};++failures;return false;}
        ++count_;return true;
    }
};
}
