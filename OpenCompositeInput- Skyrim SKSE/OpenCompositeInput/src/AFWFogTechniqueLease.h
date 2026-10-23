#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <limits>
#include <utility>

namespace afw_fog {
// Render-thread-only, one-use semantic permission. It never changes GPU state
// or issues work. The caller still must apply the strict Fog draw classifier.
// Frame/window/reset events belong to the same native-material control sequence.
class TechniqueLease {
public:
    void SetFrame(ID3D11DeviceContext* context, uint64_t sequence,
        uintptr_t exactFogVtable, bool trialActive) noexcept
    {
        DWORD unset = 0;
        ownerThread_.compare_exchange_strong(unset, GetCurrentThreadId());
        if (!OwnerThread()) { RevokeForeign(context, true); return; }
        ApplyForeignClose();
        if (context_ == context && sequence_ == sequence && fogVtable_ == exactFogVtable && active_ == trialActive) return;
        CloseWindow();
        context_ = context; publishedContext_.store(context, std::memory_order_release);
        sequence_ = sequence; fogVtable_ = exactFogVtable;
        active_ = trialActive && context && sequence && exactFogVtable &&
            context->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE;
    }
    bool OpenWindow(ID3D11DeviceContext* context, uint64_t sequence) noexcept
    {
        if (!OwnerThread()) { RevokeForeign(context, true); return false; }
        if (context != context_) return false;
        ApplyForeignClose();
        CloseWindow();
        window_ = active_ && context == context_ && sequence == sequence_ && !exhausted_;
        return window_;
    }
    void CloseWindow() noexcept
    { if (!OwnerThread()) { RevokeForeign(nullptr, true); return; } Invalidate(); window_ = false; }
    void CloseWindow(ID3D11DeviceContext* context) noexcept
    {
        if (!OwnerThread()) { RevokeForeign(context, true); return; }
        if (context == context_) CloseWindow();
    }
    void Reset() noexcept
    {
        if (!OwnerThread()) { RevokeForeign(nullptr, true); return; }
        ApplyForeignClose();
        CloseWindow(); context_ = nullptr; publishedContext_.store(nullptr, std::memory_order_release);
        sequence_ = 0; fogVtable_ = 0; active_ = false;
    }
    // Invalidate at every original owner-context draw/dispatch attempt and on
    // Pause. Preserve the window so a subsequent, fresh Fog Begin may qualify.
    void Invalidate() noexcept
    {
        if (!OwnerThread()) { RevokeForeign(nullptr, false); return; }
        pixelShader_.Reset(); armed_ = false; completedToken_ = 0;
        if (serial_ == (std::numeric_limits<uint64_t>::max)()) exhausted_ = true;
        else ++serial_;
    }
    void Invalidate(ID3D11DeviceContext* context) noexcept
    {
        if (!OwnerThread()) { RevokeForeign(context, false); return; }
        if (context == context_) Invalidate();
    }
    // Call at ENTRY, including failed/non-Fog/nested techniques. A nested Begin
    // advances serial_, so an older outer completion cannot restore permission.
    uint64_t Begin(ID3D11DeviceContext* context) noexcept
    {
        if (!OwnerThread()) { RevokeForeign(context, false); return 0; }
        if (context != context_) return 0;
        ApplyForeignClose();
        Invalidate();
        beginRevocationEpoch_ = revocationEpoch_.load(std::memory_order_acquire);
        return active_ && window_ && context == context_ && !exhausted_ ? serial_ : 0;
    }
    bool Complete(ID3D11DeviceContext* context, uint64_t token,
        uintptr_t shaderIdentity, uintptr_t actualVtable, uint32_t vertexDescriptor,
        uint32_t pixelDescriptor, bool skipPixelShader, bool result) noexcept
    {
        if (!OwnerThread()) { RevokeForeign(context, false); return false; }
        if (context != context_) return false;
        ApplyForeignClose();
        if (beginRevocationEpoch_ != revocationEpoch_.load(std::memory_order_acquire)) { Invalidate(); return false; }
        // A nested entry invalidates the whole outer operation, including any
        // permission its child may have established before the outer returned.
        if (token && token != serial_) { Invalidate(); return false; }
        if (!active_ || !window_ || exhausted_ || !token || token == completedToken_) return false;
        completedToken_ = token; // failed completion also cannot be retried
        if (armed_ || !shaderIdentity || actualVtable != fogVtable_ || vertexDescriptor || pixelDescriptor ||
            skipPixelShader || !result) return false;
        // Only an exact, successful Fog technique reaches this one getter/ref.
        context->PSGetShader(pixelShader_.ReleaseAndGetAddressOf(), nullptr, nullptr);
        if (beginRevocationEpoch_ != revocationEpoch_.load(std::memory_order_acquire)) { Invalidate(); return false; }
        armed_ = pixelShader_ != nullptr;
        return armed_;
    }
    bool ConsumeFirstDraw(ID3D11DeviceContext* context, uint64_t sequence) noexcept
    {
        if (!OwnerThread()) { RevokeForeign(context, false); return false; }
        if (context != context_) return false;
        ApplyForeignClose();
        // Spending happens even for the wrong PS, wrong layout, wrong sequence,
        // or a draw inside the original Begin. Nothing can rearm its old token.
        const bool eligible = active_ && window_ && !exhausted_ && armed_ &&
            context == context_ && sequence == sequence_ && beginRevocationEpoch_ == revocationEpoch_.load(std::memory_order_acquire);
        auto expected = std::move(pixelShader_);
        Invalidate();
        if (!eligible) return false;
        Microsoft::WRL::ComPtr<ID3D11PixelShader> actual;
        context->PSGetShader(actual.GetAddressOf(), nullptr, nullptr);
        return actual && actual.Get() == expected.Get() && beginRevocationEpoch_ == revocationEpoch_.load(std::memory_order_acquire);
    }
    bool Armed() const noexcept { return armed_; }
    bool WindowOpen() const noexcept { return window_; }
    uint64_t Serial() const noexcept { return serial_; }
    // Safe startup diagnostics from any thread; never inspect owner-only COM or
    // plain lease state to decide whether ownership may be migrated.
    DWORD OwnerThreadId() const noexcept { return ownerThread_.load(std::memory_order_acquire); }
private:
    bool OwnerThread() const noexcept
    { return ownerThread_.load(std::memory_order_relaxed) == GetCurrentThreadId(); }
    // Foreign hooks touch ONLY atomics. A serialized other-thread operation on
    // the same immediate context can preserve PS identity but still revoke an
    // old semantic token. Unknown context is conservatively treated as ours.
    void RevokeForeign(ID3D11DeviceContext* context, bool close) noexcept
    {
        const auto published = publishedContext_.load(std::memory_order_acquire);
        if (published && context && published != context) return;
        if (close) foreignCloseRequested_.store(true, std::memory_order_release);
        revocationEpoch_.fetch_add(1, std::memory_order_acq_rel);
    }
    void ApplyForeignClose() noexcept
    {
        if (foreignCloseRequested_.load(std::memory_order_acquire) &&
            foreignCloseRequested_.exchange(false, std::memory_order_acq_rel)) { Invalidate(); window_ = false; }
    }
    std::atomic<DWORD> ownerThread_ = 0;
    std::atomic<ID3D11DeviceContext*> publishedContext_ = nullptr;
    std::atomic<uint64_t> revocationEpoch_ = 0;
    std::atomic<bool> foreignCloseRequested_ = false;
    ID3D11DeviceContext* context_ = nullptr; // owner retains the context
    uint64_t sequence_ = 0, serial_ = 0, completedToken_ = 0, beginRevocationEpoch_ = 0;
    uintptr_t fogVtable_ = 0;
    bool active_ = false, window_ = false, armed_ = false, exhausted_ = false;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader_;
};
}
