#pragma once
#include <d3d11.h>
#include <MinHook.h>
#include <array>
#include <atomic>
#include <mutex>
#include <cstdint>
#include <utility>

namespace afw_context_map {
// One detour owns Map. Query tracking needs the complete call boundary from
// device creation; resource capture joins later and reads its result afterward.
class Observer {
public:
    using Boundary=void(*)(ID3D11DeviceContext*);
    using Result=void(*)(ID3D11DeviceContext*,ID3D11Resource*,UINT,D3D11_MAP,UINT,D3D11_MAPPED_SUBRESOURCE*,HRESULT);
private:
    using Fn=HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT,D3D11_MAP,UINT,D3D11_MAPPED_SUBRESOURCE*);
    static constexpr size_t Capacity=16;
    struct Entry {uintptr_t address=0;Fn original=nullptr;};
    static inline std::array<Entry,Capacity> entries_{};
    static inline size_t count_=0;
    static inline std::mutex mutex_;
    static inline std::atomic<Boundary> before_=nullptr,after_=nullptr,captureBefore_=nullptr;
    static inline std::atomic<Result> result_=nullptr;
    static inline std::atomic<bool> failed_=false;
    static inline thread_local unsigned depth_=0;
    template<size_t I>static HRESULT STDMETHODCALLTYPE Map(ID3D11DeviceContext* c,ID3D11Resource* r,UINT sub,
        D3D11_MAP type,UINT flags,D3D11_MAPPED_SUBRESOURCE* mapped){
        const bool outer=depth_++==0;
        const auto result=outer?result_.load():nullptr;
        if(outer)if(auto before=before_.load())before(c);
        if(result)captureBefore_.load()(c);
        const auto hr=entries_[I].original(c,r,sub,type,flags,mapped);
        if(outer)if(auto after=after_.load())after(c);
        // A capture callback can map a staging buffer itself. That is a new
        // public call requiring query coverage, not a nested runtime wrapper.
        --depth_;
        if(result)result(c,r,sub,type,flags,mapped,hr);
        return hr;
    }
    template<size_t... I>static auto Hooks(std::index_sequence<I...>){return std::array<Fn,Capacity>{Map<I>...};}
public:
    static bool Boundaries(Boundary before,Boundary after){
        std::lock_guard lock(mutex_);
        if((before_.load()&&before_.load()!=before)||(after_.load()&&after_.load()!=after))return false;
        before_=before;after_=after;return true;
    }
    static bool Results(Boundary before,Result result){
        std::lock_guard lock(mutex_);
        if(!before||!result||(result_.load()&&result_.load()!=result)||
            (captureBefore_.load()&&captureBefore_.load()!=before))return false;
        captureBefore_=before;result_=result;return true;
    }
    static bool Attach(ID3D11DeviceContext* c){
        if(!c)return false;std::lock_guard lock(mutex_);if(failed_)return false;
        const auto address=(*reinterpret_cast<uintptr_t**>(c))[14];
        for(size_t i=0;i<count_;++i)if(entries_[i].address==address)return true;
        if(!address||count_==Capacity){failed_=true;return false;}
        const auto init=MH_Initialize();
        if(init!=MH_OK&&init!=MH_ERROR_ALREADY_INITIALIZED){failed_=true;return false;}
        static const auto hooks=Hooks(std::make_index_sequence<Capacity>{});auto& entry=entries_[count_];
        if(MH_CreateHook(reinterpret_cast<void*>(address),reinterpret_cast<void*>(hooks[count_]),
            reinterpret_cast<void**>(&entry.original))!=MH_OK){failed_=true;return false;}
        entry.address=address;++count_;
        if(MH_EnableHook(reinterpret_cast<void*>(address))!=MH_OK){failed_=true;return false;}
        return true;
    }
    static bool Healthy(){return !failed_;}
    static size_t Entries(){std::lock_guard lock(mutex_);return count_;}
};
}
