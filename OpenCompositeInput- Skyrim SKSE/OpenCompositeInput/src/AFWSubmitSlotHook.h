#pragma once
#include <Windows.h>
#include <atomic>
#include <mutex>

namespace afw_native_submission {
// IVRCompositor::Submit is slot 5 in Skyrim's OpenVR interface. Preserve the
// current target, including an existing proxy, and never replace a changed
// entry. The callback must forward the original arguments and return value.
class SubmitSlotHook {
    std::atomic<uintptr_t> original_{0};
    uintptr_t* slot_=nullptr;
    uintptr_t hook_=0;
    std::mutex mutex_;
public:
    uintptr_t Original()const{return original_.load(std::memory_order_acquire);}
    bool Install(void* compositor,uintptr_t hook){
        std::lock_guard lock(mutex_);
        if(!compositor||!hook)return false;
        auto* slot=*reinterpret_cast<uintptr_t**>(compositor)+5;
        if(slot_)return slot_==slot&&hook_==hook&&*slot==hook;
        const uintptr_t previous=*slot;if(!previous||previous==hook)return false;
        MEMORY_BASIC_INFORMATION code{};
        if(!VirtualQuery(reinterpret_cast<void*>(previous),&code,sizeof(code))||code.State!=MEM_COMMIT||
            !(code.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))return false;
        DWORD old=0;if(!VirtualProtect(slot,sizeof(*slot),PAGE_READWRITE,&old))return false;
        original_.store(previous,std::memory_order_release);
        const auto actual=reinterpret_cast<uintptr_t>(InterlockedCompareExchangePointer(
            reinterpret_cast<void* volatile*>(slot),reinterpret_cast<void*>(hook),reinterpret_cast<void*>(previous)));
        DWORD ignored=0;const bool protectedAgain=VirtualProtect(slot,sizeof(*slot),old,&ignored)!=FALSE;
        if(actual!=previous)return false;
        slot_=slot;hook_=hook;return protectedAgain;
    }
    // Tests only: restore exactly our entry, never undo someone else's hook.
    bool Restore(){
        std::lock_guard lock(mutex_);if(!slot_)return true;
        DWORD old=0;if(!VirtualProtect(slot_,sizeof(*slot_),PAGE_READWRITE,&old))return false;
        const auto actual=reinterpret_cast<uintptr_t>(InterlockedCompareExchangePointer(
            reinterpret_cast<void* volatile*>(slot_),reinterpret_cast<void*>(Original()),reinterpret_cast<void*>(hook_)));
        DWORD ignored=0;const bool ok=VirtualProtect(slot_,sizeof(*slot_),old,&ignored)!=FALSE;
        if(actual!=hook_)return false;slot_=nullptr;hook_=0;return ok;
    }
};
}
