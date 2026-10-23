#pragma once

// Include after the project's CommonLib headers (which must precede Windows.h).
#include <RE/Offsets_VTABLE.h>
#include <REL/Module.h>
#include <Windows.h>
#include <d3d11.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>

namespace RE { class BSTriShape; class ImageSpaceEffectParam; }

namespace afw_probe {

// Named engine boundaries, not shader replacements. Used for capture and the
// request-gated native-hands image-space transfers; this class only scopes callbacks.
// The image-space
// Render base is vtable [3], slot 1; Dispatch is vtable [0], slot 0xC, with
// (this, uint32_t x, y, z), matching the existing annotation/upscaling hooks.
// VR's additional FakeDispatch entry is deliberately not modified. Saving the CURRENT
// entry preserves those hooks, including when Community Shaders is absent.
//
// A Render method may bind its input/output internally. The callbacks therefore
// describe the method boundary only: use ActiveStage() in the existing D3D draw
// observer to record the actual draw's resources/raster state. An output view
// saved before Render must remain referenced if inspected/copied after Render.
// No GPU reads, copies, replay, raster changes, or frame selection happen here.
class FinalColorHooks {
public:
    using Callback = void(*)(ID3D11DeviceContext*, const char* stage, bool before);
    static constexpr size_t ShaderCount = 11;
    static constexpr size_t StageCount = ShaderCount * 2;
    static constexpr size_t StageSlot(size_t index) { return index < ShaderCount ? 1 : 0xC; }

    // Call on the render thread only after an explicit capture/native-hands request.
    // Each native slot is attempted once per process. A later plugin replacing
    // our slot is never overwritten by a retry (it may still chain through us).
    // A false result can mean partial installation: consult InstalledCount().
    static bool Attach(bool requestEnabled, ID3D11DeviceContext* context, Callback callback)
    { return AttachChannel(requestEnabled, context, callback, false); }

    // Independent passive subscriber: native runtime suspension must not stop
    // menu-boundary evidence collection or grant any rendering exemption.
    static bool AttachObserver(bool requestEnabled, ID3D11DeviceContext* context, Callback callback)
    { return AttachChannel(requestEnabled, context, callback, true); }
    static void PauseObserver() { observer_.store(nullptr, std::memory_order_release); }
    static bool AttachProfiler(bool enabled,ID3D11DeviceContext* c,Callback callback)
    {return AttachChannel(enabled,c,callback,2);}
    static void PauseProfiler(){profiler_.store(nullptr,std::memory_order_release);}
    static bool ProfilerActiveFor(ID3D11DeviceContext* c,Callback cb){return context_==c&&profiler_==cb;}


private:
    static bool AttachChannel(bool requestEnabled, ID3D11DeviceContext* context, Callback callback, unsigned channel)
    {
        const auto pause = [channel] { if(channel==2)PauseProfiler();else if(channel==1)PauseObserver();else Pause(); };
        if (!requestEnabled) { pause(); return false; }
        if (!context || !callback || context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE ||
            !REL::Module::IsVR()) { pause(); return false; }
        std::lock_guard lock(installMutex_);
        auto* retained = context_.load(std::memory_order_acquire);
        if (retained && retained != context) { pause(); return false; }
        if (!retained) {
            context->AddRef(); // Hooks/context intentionally live until process exit.
            context_.store(context, std::memory_order_release);
        }
        InstallPair<0>(RE::VTABLE_BSImagespaceShaderISFullScreenVR);
        InstallPair<1>(RE::VTABLE_BSImagespaceShaderCopyDynamicFetchDisabled);
        InstallPair<2>(RE::VTABLE_BSImagespaceShaderCopy);
        InstallPair<3>(RE::VTABLE_BSImagespaceShaderISBasicCopy);
        InstallPair<4>(RE::VTABLE_BSImagespaceShaderISCopySubRegionCS);
        InstallPair<5>(RE::VTABLE_BSImagespaceShaderHDRTonemapBlendCinematic);
        InstallPair<6>(RE::VTABLE_BSImagespaceShaderHDRTonemapBlendCinematicFade);
        InstallPair<7>(RE::VTABLE_BSImagespaceShaderISUpsampleDynamicResolution);
        InstallPair<8>(RE::VTABLE_BSImagespaceShaderCopyScaleBias);
        InstallPair<9>(RE::VTABLE_BSImagespaceShaderGreyScale);
        InstallPair<10>(RE::VTABLE_BSImagespaceShaderISSAOCompositeFog);
        (channel==2?profiler_:channel==1?observer_:callback_).store(callback, std::memory_order_release);
        return InstalledCount() == StageCount;
    }

public:
    // Never unpatch another component's forwarding chain. With callbacks paused,
    // each hook only loads the callback pointer and forwards the original call.
    static void Pause() { callback_.store(nullptr, std::memory_order_release); }
    static const char* ActiveStage() { return activeStage_; }
    static const char* StageLabel(size_t index) { return index < StageCount ? labels_[index] : nullptr; }
    static uint32_t Errors() { return errors_.load(std::memory_order_relaxed); }
    static uint32_t InstalledCount()
    {
        uint32_t result = 0;
        for (const auto& installed : installed_) result += installed.load(std::memory_order_acquire) ? 1u : 0u;
        return result;
    }
    // A changed outer entry is diagnostic information, not proof we stopped
    // observing: a later hook can correctly preserve our forwarding entry.
    static uint32_t OuterSlotChangedCount()
    {
        uint32_t result = 0;
        const auto hooks = HookAddresses();
        for (size_t i = 0; i < StageCount; ++i) {
            if (!installed_[i].load(std::memory_order_acquire)) continue;
            const auto* slot = slots_[i].load(std::memory_order_acquire);
            if (slot && *slot != hooks[i]) ++result;
        }
        return result;
    }

private:
    friend struct FinalColorHooksTestAccess;
    using Render = void(*)(void*, RE::BSTriShape*, RE::ImageSpaceEffectParam*);
    using Dispatch = void(*)(void*, uint32_t, uint32_t, uint32_t);
    // Preserve the original Render labels. Dispatch has an explicit suffix so
    // consumers can distinguish the engine method without inferring GPU work.
    static inline constexpr std::array<const char*, StageCount> labels_{
        "ISFullScreenVR", "ISCopyDynamicFetchDisabled", "ISCopy", "ISBasicCopy",
        "ISCopySubRegionCS", "ISHDRTonemapBlendCinematic", "ISHDRTonemapBlendCinematicFade", "ISUpsampleDynamicResolution",
        "ISCopyScaleBias", "ISCopyGrayScale", "ISSAOCompositeFog",
        "ISFullScreenVR/Dispatch", "ISCopyDynamicFetchDisabled/Dispatch", "ISCopy/Dispatch", "ISBasicCopy/Dispatch",
        "ISCopySubRegionCS/Dispatch", "ISHDRTonemapBlendCinematic/Dispatch", "ISHDRTonemapBlendCinematicFade/Dispatch",
        "ISUpsampleDynamicResolution/Dispatch", "ISCopyScaleBias/Dispatch", "ISCopyGrayScale/Dispatch",
        "ISSAOCompositeFog/Dispatch"};
    static inline std::array<std::atomic<uintptr_t>, StageCount> originals_{};
    static inline std::array<std::atomic<uintptr_t*>, StageCount> slots_{};
    static inline std::array<std::atomic<bool>, StageCount> installed_{};
    static inline std::array<bool, StageCount> attempted_{};
    static inline std::atomic<ID3D11DeviceContext*> context_{};
    static inline std::atomic<Callback> callback_{};
    static inline std::atomic<Callback> observer_{};
    static inline std::atomic<Callback> profiler_{};
    static inline std::atomic<uint32_t> errors_{};
    static inline std::mutex installMutex_;
    static inline thread_local const char* activeStage_{};
    static inline thread_local unsigned callbackDepth_{};

    struct StageScope {
        const char* previous;
        explicit StageScope(const char* label) : previous(activeStage_) { activeStage_ = label; }
        ~StageScope() { activeStage_ = previous; }
    };
    static void Notify(Callback callback, ID3D11DeviceContext* context, const char* label, bool before, unsigned channel = 0)
    {
        struct Guard { Guard() { ++callbackDepth_; } ~Guard() { --callbackDepth_; } } guard;
        // A failed diagnostic must never prevent the original render operation.
        try { callback(context, label, before); }
        catch (...) { errors_.fetch_add(1, std::memory_order_relaxed); if(channel==2)PauseProfiler();else if(channel==1)PauseObserver();else Pause(); }
    }

    template<size_t Index, class Fn, class... Args>
    static void Invoke(Fn original, Args... args)
    {
        const auto callback = callback_.load(std::memory_order_acquire);
        const auto observer = observer_.load(std::memory_order_acquire);
        const auto profiler = profiler_.load(std::memory_order_acquire);
        if ((!callback && !observer && !profiler) || callbackDepth_ != 0) { original(args...); return; }
        auto* context = context_.load(std::memory_order_acquire);
        StageScope scope(labels_[Index]);
        if (callback) Notify(callback, context, labels_[Index], true);
        if (observer) Notify(observer, context, labels_[Index], true, true);
        if (profiler) Notify(profiler, context, labels_[Index], true, 2);
        original(args...); // Exactly once; retain all prior wrappers.
        // Use the entry callback for a paired boundary even if capture pauses in
        // the original render. The callback still owns its bounded-frame gate.
        if (profiler) Notify(profiler, context, labels_[Index], false, 2);
        if (observer) Notify(observer, context, labels_[Index], false, true);
        if (callback) Notify(callback, context, labels_[Index], false);
    }

    template<size_t Index>
    static void RenderThunk(void* shader, RE::BSTriShape* shape, RE::ImageSpaceEffectParam* param)
    {
        const auto original = reinterpret_cast<Render>(originals_[Index].load(std::memory_order_acquire));
        Invoke<Index>(original, shader, shape, param);
    }
    template<size_t Index>
    static void DispatchThunk(void* shader, uint32_t x, uint32_t y, uint32_t z)
    {
        const auto original = reinterpret_cast<Dispatch>(originals_[Index].load(std::memory_order_acquire));
        Invoke<Index>(original, shader, x, y, z);
    }
    template<size_t Index>
    static uintptr_t HookAddress()
    {
        if constexpr (Index < ShaderCount) return reinterpret_cast<uintptr_t>(&RenderThunk<Index>);
        else return reinterpret_cast<uintptr_t>(&DispatchThunk<Index>);
    }
    template<size_t... Indices>
    static std::array<uintptr_t, StageCount> HookAddresses(std::index_sequence<Indices...>)
    {
        return {HookAddress<Indices>()...};
    }
    static std::array<uintptr_t, StageCount> HookAddresses()
    {
        return HookAddresses(std::make_index_sequence<StageCount>{});
    }
    template<size_t Index, class Table>
    static void InstallPair(const Table& table)
    {
        Install<Index>(table[3].address());
        Install<Index + ShaderCount>(table[0].address());
    }

    template<size_t Index>
    static void Install(uintptr_t tableAddress)
    {
        if (attempted_[Index]) return;
        attempted_[Index] = true;
        if (!tableAddress) { ++errors_; return; }
        auto* slot = reinterpret_cast<uintptr_t*>(tableAddress) + StageSlot(Index);
        const auto hook = HookAddress<Index>();
        const auto previous = *slot;
        if (!previous || previous == hook) { ++errors_; return; }
        DWORD oldProtect = 0;
        if (!VirtualProtect(slot, sizeof(*slot), PAGE_EXECUTE_READWRITE, &oldProtect)) { ++errors_; return; }
        // Publish forwarding pointer before the hook becomes callable. Compare
        // the entry before writing so a concurrent installer is not overwritten.
        originals_[Index].store(previous, std::memory_order_release);
        const auto observed = reinterpret_cast<uintptr_t>(InterlockedCompareExchangePointer(
            reinterpret_cast<void* volatile*>(slot), reinterpret_cast<void*>(hook), reinterpret_cast<void*>(previous)));
        DWORD ignored = 0;
        if (!VirtualProtect(slot, sizeof(*slot), oldProtect, &ignored)) ++errors_;
        if (observed != previous) { ++errors_; return; }
        slots_[Index].store(slot, std::memory_order_release);
        installed_[Index].store(true, std::memory_order_release);
    }
};

} // namespace afw_probe
