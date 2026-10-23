#pragma once
#include <d3d11.h>
#include <MinHook.h>
#include <array>
#include <atomic>
#include <mutex>
#include <cstdint>
#include <utility>

namespace afw_context_commands {
// A single detour forwards command lists. Query coverage joins at device
// creation; resource capture can join later without competing for the entry.
class Observer {
public:
    using Boundary=void(*)(ID3D11DeviceContext*);
    using Capture=void(*)(ID3D11DeviceContext*,ID3D11CommandList*,BOOL);
private:
    using Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11CommandList*,BOOL);
    static constexpr size_t Capacity=16;
    struct Entry {uintptr_t address=0;Fn original=nullptr;};
    static inline std::array<Entry,Capacity> entries_{};
    static inline size_t count_=0;
    static inline std::mutex mutex_;
    static inline std::atomic<Boundary> before_=nullptr,after_=nullptr;
    static inline std::atomic<Capture> captureBefore_=nullptr,captureAfter_=nullptr;
    static inline std::atomic<bool> failed_=false;
    static inline thread_local unsigned depth_=0;
    template<size_t I>static void STDMETHODCALLTYPE Execute(ID3D11DeviceContext* c,ID3D11CommandList* list,BOOL restore){
        const bool outer=depth_++==0;
        const auto captureBefore=outer?captureBefore_.load():nullptr;
        const auto captureAfter=outer?captureAfter_.load():nullptr;
        if(outer)if(auto before=before_.load())before(c);
        if(captureBefore)captureBefore(c,list,restore);
        entries_[I].original(c,list,restore);
        if(outer)if(auto after=after_.load())after(c);
        --depth_;
        if(captureAfter)captureAfter(c,list,restore);
    }
    template<size_t... I>static auto Hooks(std::index_sequence<I...>){return std::array<Fn,Capacity>{Execute<I>...};}
public:
    static bool Boundaries(Boundary before,Boundary after){
        std::lock_guard lock(mutex_);
        if(!before||!after||(before_.load()&&before_.load()!=before)||(after_.load()&&after_.load()!=after))return false;
        before_=before;after_=after;return true;
    }
    static bool CaptureBoundaries(Capture before,Capture after){
        std::lock_guard lock(mutex_);
        if(!before||!after||(captureBefore_.load()&&captureBefore_.load()!=before)||(captureAfter_.load()&&captureAfter_.load()!=after))return false;
        captureBefore_=before;captureAfter_=after;return true;
    }
    static bool Attach(ID3D11DeviceContext* c){
        if(!c)return false;std::lock_guard lock(mutex_);if(failed_)return false;
        const auto address=(*reinterpret_cast<uintptr_t**>(c))[58];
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
