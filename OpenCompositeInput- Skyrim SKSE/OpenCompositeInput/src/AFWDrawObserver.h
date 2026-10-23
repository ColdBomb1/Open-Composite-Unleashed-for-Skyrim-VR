#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <utility>
#include <cstring>
#include <MinHook.h>
#include "AFWDrawDetail.h"
#include "AFWDrawScope.h"

namespace afw_probe {
// Both the existing inline hooks and this opt-in observer can see a call. Only
// the outermost observer may capture it; a mask replay must not recurse either.
struct ObservedDraw {
    enum class Kind { Indexed, Vertices, IndexedInstanced, Instanced, IndexedIndirect, Indirect };
    Kind kind{};
    uintptr_t original{};
    UINT count{}, instances{}, start{}, firstInstance{}, offset{};
    INT base{};
    ID3D11Buffer* arguments{};

    void Replay(ID3D11DeviceContext* ctx) const {
        DrawObserverGuard dispatch;
        afw_gpu_replay::DrawScope gpu(ctx,{uint32_t(kind),count,instances,start,firstInstance,offset,base,arguments});
        afw_draw_detail::Scope profile(ctx,uint32_t(kind),count,instances);
        using DI = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
        using D = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
        using DII = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
        using DIP = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
        using Indirect = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT);
        switch (kind) {
        case Kind::Indexed: reinterpret_cast<DI>(original)(ctx, count, start, base); break;
        case Kind::Vertices: reinterpret_cast<D>(original)(ctx, count, start); break;
        case Kind::IndexedInstanced: reinterpret_cast<DII>(original)(ctx, count, instances, start, base, firstInstance); break;
        case Kind::Instanced: reinterpret_cast<DIP>(original)(ctx, count, instances, start, firstInstance); break;
        default: reinterpret_cast<Indirect>(original)(ctx, arguments, offset); break;
        }
    }
};

// Capture-only, bounded discovery of CURRENT public draw entry points. The
// runtime rewrites its vtable slots when IA state/thread protection changes.
// Hook the discovered function bodies, NOT the mutable slots, and sample both
// setup and pre-restore (after native IA binding) to learn later mesh variants.
// Never change runtime mode or hook undocumented private driver functions.
// Records/trampolines live for the process lifetime.
class DrawObserver {
public:
    using Callback = void(*)(ID3D11DeviceContext*, const ObservedDraw&);
    // Optional original-draw routing. true = handler owns original issuance.
    // Ordinary handlers issue synchronously. The request-gated pending-tone
    // handler freezes its inputs and flushes before resource/query consumers.
    // AfterDraw still sees the original arguments and bound pipeline.
    using BeforeCallback = bool(*)(ID3D11DeviceContext*, const ObservedDraw&);
    static void SetBeforeCallback(BeforeCallback callback) { before_ = callback; }
    static constexpr std::array<size_t, 6> slots{12, 13, 20, 21, 39, 40};
    static constexpr size_t capacity = 8;
    struct Failure {const char* reason="none";size_t slot=0;MH_STATUS status=MH_OK;};
    static Failure LastFailure(){return failure_;}

    static bool Attach(ID3D11DeviceContext* context, Callback callback) {
        if (!context || !callback) {failure_={"null_context_or_callback"};return false;}
        if (context_.load() && context_.load() != context) {failure_={"foreign_context"};return false;}
        auto* table = *reinterpret_cast<uintptr_t**>(context);
        std::array<uintptr_t, 6> targets{};
        bool allKnown = true;
        for (size_t s = 0; s < slots.size(); ++s) {
            targets[s] = table[slots[s]];
            bool knownEntry = false;
            for (size_t i = 0; i < count_; ++i) knownEntry |= records_[i].targets[s] == targets[s];
            allKnown &= knownEntry;
        }
        if (allKnown) return true;
        if (count_ == capacity) { failure_={"capacity"};++errors_; return false; }
        const auto initialized = MH_Initialize();
        if (initialized != MH_OK && initialized != MH_ERROR_ALREADY_INITIALIZED) { failure_={"initialize",0,initialized};++errors_; return false; }
        auto& record = records_[count_];
        record.targets = targets;
        record.hooks = HookTables()[count_];
        context_ = context;
        callback_ = callback;
        bool success = true;
        for (size_t s = 0; s < slots.size(); ++s) {
            bool known = false;
            for (size_t i = 0; i < count_; ++i) known |= records_[i].targets[s] == targets[s];
            if (known) continue;
            const auto status = MH_CreateHook(reinterpret_cast<void*>(targets[s]),
                reinterpret_cast<void*>(record.hooks[s]), reinterpret_cast<void**>(&record.original[s]));
            if (status == MH_ERROR_ALREADY_CREATED) continue; // Existing SKSE hook already calls AfterDraw.
            if (status != MH_OK) { failure_={"create_hook",slots[s],status};success = false; record.targets[s] = 0; continue; }
            record.owned[s] = true;
            const auto queued=MH_QueueEnableHook(reinterpret_cast<void*>(targets[s]));
            if (queued != MH_OK) {failure_={"queue_hook",slots[s],queued};success = false;}
        }
        ++count_; // Publish records before callbacks become reachable.
        const auto applied=MH_ApplyQueued();
        if (applied != MH_OK) {failure_={"apply_hooks",0,applied};success = false;}
        for (size_t s = 0; s < slots.size(); ++s)
            if (record.owned[s]) memcpy(record.patch[s].data(), reinterpret_cast<void*>(targets[s]), record.patch[s].size());
        if (!success) ++errors_;
        return success;
    }

    static void Detach() {
        before_ = nullptr;
        callback_ = nullptr;
        for (size_t i = 0; i < count_; ++i) {
            auto& record = records_[i];
            for (size_t s = 0; s < slots.size(); ++s) {
                if (!record.owned[s]) continue;
                // Do not restore over a later code patch made by another hook.
                if (memcmp(record.patch[s].data(), reinterpret_cast<void*>(record.targets[s]), record.patch[s].size()) == 0)
                    MH_QueueDisableHook(reinterpret_cast<void*>(record.targets[s]));
            }
        }
        MH_ApplyQueued();
        // Do not erase records: another hook may have retained a forwarding
        // pointer. This observer is deliberately one-shot per process.
    }

    static size_t TableCount() { return count_; }
    static size_t FailureCount() { return errors_; }
    static uintptr_t Original(size_t table, size_t draw) { return records_[table].targets[draw]; }

private:
    struct Record {
        std::array<uintptr_t, 6> targets{}, original{}, hooks{};
        std::array<bool, 6> owned{};
        std::array<std::array<unsigned char, 5>, 6> patch{};
    };
    static void Invoke(size_t record, ID3D11DeviceContext* ctx, ObservedDraw draw) {
        draw.original = records_[record].original[static_cast<size_t>(draw.kind)];
        const bool outermost = drawObserverDepth == 0;
        {
            DrawObserverGuard guard;
            const auto before=before_.load();
            if (!(outermost && ctx == context_.load() && before && before(ctx,draw))) draw.Replay(ctx);
        }
        const auto callback = callback_.load();
        if (outermost && ctx == context_.load() && callback) callback(ctx, draw);
    }
    template<size_t R> static void STDMETHODCALLTYPE DI(ID3D11DeviceContext* c, UINT n, UINT s, INT b) {
        ObservedDraw d; d.kind = ObservedDraw::Kind::Indexed; d.count = n; d.start = s; d.base = b; Invoke(R,c,d);
    }
    template<size_t R> static void STDMETHODCALLTYPE D(ID3D11DeviceContext* c, UINT n, UINT s) {
        ObservedDraw d; d.kind = ObservedDraw::Kind::Vertices; d.count = n; d.start = s; Invoke(R,c,d);
    }
    template<size_t R> static void STDMETHODCALLTYPE DII(ID3D11DeviceContext* c, UINT n, UINT i, UINT s, INT b, UINT f) {
        ObservedDraw d; d.kind = ObservedDraw::Kind::IndexedInstanced; d.count = n; d.instances = i; d.start = s; d.base = b; d.firstInstance = f; Invoke(R,c,d);
    }
    template<size_t R> static void STDMETHODCALLTYPE DIp(ID3D11DeviceContext* c, UINT n, UINT i, UINT s, UINT f) {
        ObservedDraw d; d.kind = ObservedDraw::Kind::Instanced; d.count = n; d.instances = i; d.start = s; d.firstInstance = f; Invoke(R,c,d);
    }
    template<size_t R> static void STDMETHODCALLTYPE DIIi(ID3D11DeviceContext* c, ID3D11Buffer* a, UINT o) {
        ObservedDraw d; d.kind = ObservedDraw::Kind::IndexedIndirect; d.arguments = a; d.offset = o; Invoke(R,c,d);
    }
    template<size_t R> static void STDMETHODCALLTYPE Di(ID3D11DeviceContext* c, ID3D11Buffer* a, UINT o) {
        ObservedDraw d; d.kind = ObservedDraw::Kind::Indirect; d.arguments = a; d.offset = o; Invoke(R,c,d);
    }
    template<size_t R> static std::array<uintptr_t, 6> Hooks() {
        return {reinterpret_cast<uintptr_t>(&DI<R>), reinterpret_cast<uintptr_t>(&D<R>),
            reinterpret_cast<uintptr_t>(&DII<R>), reinterpret_cast<uintptr_t>(&DIp<R>),
            reinterpret_cast<uintptr_t>(&DIIi<R>), reinterpret_cast<uintptr_t>(&Di<R>)};
    }
    template<size_t... R> static auto MakeHookTables(std::index_sequence<R...>) {
        return std::array<std::array<uintptr_t, 6>, capacity>{Hooks<R>()...};
    }
    static const auto& HookTables() {
        static const auto tables = MakeHookTables(std::make_index_sequence<capacity>{});
        return tables;
    }
    static inline std::array<Record, capacity> records_{};
    static inline size_t count_{}, errors_{};
    static inline Failure failure_;
    static inline std::atomic<ID3D11DeviceContext*> context_{};
    static inline std::atomic<Callback> callback_{};
    static inline std::atomic<BeforeCallback> before_{};
};
} // namespace afw_probe
