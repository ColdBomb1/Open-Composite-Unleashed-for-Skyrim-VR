// Standalone lifecycle test: only process-local fake engine vtables are patched.
// No Skyrim singleton, real engine address, D3D resource, or GPU draw is used.
// Building this TU also checks the real CommonLib VR vtable symbols and ABI.
#include "../src/PCH.h"
#include "../src/AFWFinalColorHooks.h"
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace afw_probe {
struct FinalColorHooksTestAccess {
    using Tables = std::array<std::array<uintptr_t, 14>, FinalColorHooks::StageCount>;
    template<size_t... Indices>
    static void Install(Tables& tables, std::index_sequence<Indices...>)
    {
        (FinalColorHooks::Install<Indices>(reinterpret_cast<uintptr_t>(tables[Indices].data())), ...);
    }
    static void Install(Tables& tables)
    {
        Install(tables, std::make_index_sequence<FinalColorHooks::StageCount>{});
    }
    static void Observe(ID3D11DeviceContext* context, FinalColorHooks::Callback callback)
    {
        FinalColorHooks::context_.store(context);
        FinalColorHooks::callback_.store(callback);
    }
    static void Profiler(FinalColorHooks::Callback callback){FinalColorHooks::profiler_.store(callback);}
    static void Passive(FinalColorHooks::Callback callback) { FinalColorHooks::observer_.store(callback); }
};
}

namespace {
using Hooks = afw_probe::FinalColorHooks;
using Access = afw_probe::FinalColorHooksTestAccess;
using Render = void(*)(void*, RE::BSTriShape*, RE::ImageSpaceEffectParam*);
using Dispatch = void(*)(void*, uint32_t, uint32_t, uint32_t);
Access::Tables tables{};
std::vector<std::string> events;
ID3D11DeviceContext* const context = reinterpret_cast<ID3D11DeviceContext*>(0x12340);
RE::BSTriShape* const shape = reinterpret_cast<RE::BSTriShape*>(0x23450);
RE::ImageSpaceEffectParam* const param = reinterpret_cast<RE::ImageSpaceEffectParam*>(0x34560);
constexpr uint32_t dispatchX = 0x12345678, dispatchY = 0xFEDCBA98, dispatchZ = 0x87654321;
constexpr size_t nestedDispatch = Hooks::ShaderCount + 4; // CopySubRegionCS.
constexpr uintptr_t untouchedSlot = 0xABCDE;
struct Shader { size_t stage = 0; uint32_t calls = 0; };
std::array<Shader, Hooks::StageCount> shaders{};
bool nested = false, recursiveCallback = false, throwingCallback = false, pauseDuringOriginal = false;
uint32_t callbackBefore = 0, callbackAfter = 0, laterCalls = 0, laterDispatchCalls = 0;
Render laterOriginal = nullptr;
Dispatch laterDispatchOriginal = nullptr;

void Require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}
void Call(size_t stage)
{
    const auto entry = tables[stage][Hooks::StageSlot(stage)];
    if (stage < Hooks::ShaderCount) reinterpret_cast<Render>(entry)(&shaders[stage], shape, param);
    else reinterpret_cast<Dispatch>(entry)(&shaders[stage], dispatchX, dispatchY, dispatchZ);
}
void OriginalBody(void* self)
{
    auto& shader = *static_cast<Shader*>(self);
    ++shader.calls;
    events.emplace_back(std::string("draw:") + Hooks::StageLabel(shader.stage));
    if (pauseDuringOriginal) Hooks::Pause();
    if (nested && (shader.stage == 0 || shader.stage == nestedDispatch)) {
        Require(Hooks::ActiveStage() == Hooks::StageLabel(shader.stage), "outer scope missing");
        Call(shader.stage == 0 ? nestedDispatch : 1); // Render -> Dispatch -> Render.
        Require(Hooks::ActiveStage() == Hooks::StageLabel(shader.stage), "nested scope not restored");
    }
}
void OriginalRender(void* self, RE::BSTriShape* actualShape, RE::ImageSpaceEffectParam* actualParam)
{
    Require(actualShape == shape && actualParam == param, "Render arguments changed");
    Require(static_cast<Shader*>(self)->stage < Hooks::ShaderCount, "wrong Render this pointer/ABI");
    OriginalBody(self);
}
void OriginalDispatch(void* self, uint32_t x, uint32_t y, uint32_t z)
{
    Require(x == dispatchX && y == dispatchY && z == dispatchZ, "Dispatch arguments changed");
    Require(static_cast<Shader*>(self)->stage >= Hooks::ShaderCount, "wrong Dispatch this pointer/ABI");
    OriginalBody(self);
}
void Callback(ID3D11DeviceContext* actualContext, const char* label, bool before)
{
    Require(actualContext == context, "callback context changed");
    Require(Hooks::ActiveStage() == label, "callback active label differs");
    events.emplace_back(std::string(before ? "before:" : "after:") + label);
    if (before) ++callbackBefore; else ++callbackAfter;
    if (throwingCallback && before) throw std::runtime_error("intentional diagnostic failure");
    if (recursiveCallback && before) {
        Call(2);
        Call(Hooks::ShaderCount + 2); // Both methods forward without recursive notifications.
    }
}
void LaterWrapper(void* self, RE::BSTriShape* actualShape, RE::ImageSpaceEffectParam* actualParam)
{
    ++laterCalls;
    laterOriginal(self, actualShape, actualParam);
}
void LaterDispatchWrapper(void* self, uint32_t x, uint32_t y, uint32_t z)
{
    ++laterDispatchCalls;
    laterDispatchOriginal(self, x, y, z);
}
void ResetObservation()
{
    events.clear(); callbackBefore = callbackAfter = 0;
    nested = recursiveCallback = throwingCallback = pauseDuringOriginal = false;
    Access::Observe(context, Callback);
}
}

int main() try {
    // Disabled requests must not resolve native tables or attach anything.
    Require(!Hooks::Attach(false, nullptr, nullptr), "disabled capture attempted installation");
    Require(Hooks::InstalledCount() == 0, "disabled capture installed hooks");
    static_assert(Hooks::ShaderCount == 11 && Hooks::StageCount == 22);
    const std::array<const char*, Hooks::ShaderCount> expectedLabels{
        "ISFullScreenVR", "ISCopyDynamicFetchDisabled", "ISCopy", "ISBasicCopy",
        "ISCopySubRegionCS", "ISHDRTonemapBlendCinematic", "ISHDRTonemapBlendCinematicFade",
        "ISUpsampleDynamicResolution", "ISCopyScaleBias", "ISCopyGrayScale", "ISSAOCompositeFog"};
    for (size_t i = 0; i < tables.size(); ++i) {
        shaders[i].stage = i;
        tables[i].fill(untouchedSlot);
        const auto expectedSlot = i < Hooks::ShaderCount ? 1u : 0xCu;
        Require(Hooks::StageSlot(i) == expectedSlot, "wrong native slot contract");
        tables[i][expectedSlot] = i < Hooks::ShaderCount ?
            reinterpret_cast<uintptr_t>(&OriginalRender) : reinterpret_cast<uintptr_t>(&OriginalDispatch);
        const auto expectedLabel = std::string(expectedLabels[i % Hooks::ShaderCount]) +
            (i < Hooks::ShaderCount ? "" : "/Dispatch");
        Require(Hooks::StageLabel(i) == expectedLabel, "stage label contract changed");
    }
    Access::Install(tables);
    Require(Hooks::InstalledCount() == Hooks::StageCount && Hooks::Errors() == 0, "local vtable install failed");
    Require(Hooks::OuterSlotChangedCount() == 0, "fresh hook entry reported changed");
    for (size_t i = 0; i < tables.size(); ++i) {
        for (size_t slot = 0; slot < tables[i].size(); ++slot) {
            if (slot != Hooks::StageSlot(i)) Require(tables[i][slot] == untouchedSlot,
                "unrelated native slot changed (including VR FakeDispatch slot 0xD)");
        }
    }

    for (size_t i = 0; i < Hooks::StageCount; ++i) {
        ResetObservation(); const auto calls = shaders[i].calls;
        Call(i);
        Require(shaders[i].calls == calls + 1, "original method not called exactly once");
        const std::string label = Hooks::StageLabel(i);
        Require(events == std::vector<std::string>{"before:" + label, "draw:" + label, "after:" + label},
            "callbacks not around original method");
        Require(!Hooks::ActiveStage(), "stage leaked after method");
    }
    Require(!Hooks::StageLabel(Hooks::StageCount), "out-of-range label not rejected");

    ResetObservation(); nested = true;
    const auto nested0 = shaders[0].calls, nested1 = shaders[1].calls, nestedD = shaders[nestedDispatch].calls;
    Call(0);
    Require(shaders[0].calls == nested0 + 1 && shaders[1].calls == nested1 + 1 && shaders[nestedDispatch].calls == nestedD + 1,
        "nested Render/Dispatch duplicated");
    Require(callbackBefore == 3 && callbackAfter == 3 && !Hooks::ActiveStage(), "nested boundary loss/leak");
    Require(events == std::vector<std::string>{
        "before:ISFullScreenVR", "draw:ISFullScreenVR",
        "before:ISCopySubRegionCS/Dispatch", "draw:ISCopySubRegionCS/Dispatch",
        "before:ISCopyDynamicFetchDisabled", "draw:ISCopyDynamicFetchDisabled", "after:ISCopyDynamicFetchDisabled",
        "after:ISCopySubRegionCS/Dispatch", "after:ISFullScreenVR"}, "mixed nested callback order wrong");

    ResetObservation(); recursiveCallback = true;
    const auto recursive0 = shaders[0].calls, recursive2 = shaders[2].calls, recursiveD = shaders[Hooks::ShaderCount + 2].calls;
    Call(0);
    Require(shaders[0].calls == recursive0 + 1 && shaders[2].calls == recursive2 + 1 &&
        shaders[Hooks::ShaderCount + 2].calls == recursiveD + 1, "callback-induced Render/Dispatch lost");
    Require(callbackBefore == 1 && callbackAfter == 1, "callback reentrancy not suppressed");

    for (size_t stage : {size_t(0), nestedDispatch, size_t(8), size_t(9), size_t(10),
        Hooks::ShaderCount + 8, Hooks::ShaderCount + 9, Hooks::ShaderCount + 10}) {
        ResetObservation(); const auto paused = shaders[stage].calls;
        Hooks::Pause(); Call(stage);
        Require(shaders[stage].calls == paused + 1 && callbackBefore == 0 && callbackAfter == 0,
            "paused diagnostic altered method or called observer");
        Require(!Hooks::ActiveStage(), "paused hook created stage scope");

        ResetObservation(); pauseDuringOriginal = true; Call(stage);
        Require(callbackBefore == 1 && callbackAfter == 1, "mid-method pause lost paired boundary");
        Call(stage);
        Require(callbackBefore == 1 && callbackAfter == 1, "paused callback not inert next call");

        ResetObservation(); throwingCallback = true;
        const auto exceptions = Hooks::Errors(), failOpen = shaders[stage].calls;
        Call(stage);
        Require(shaders[stage].calls == failOpen + 1 && Hooks::Errors() == exceptions + 1,
            "diagnostic exception blocked original method");
        Require(callbackBefore == 1 && callbackAfter == 1 && !Hooks::ActiveStage(), "exception lost boundary/scope");
        Call(stage);
        Require(shaders[stage].calls == failOpen + 2 && callbackBefore == 1, "exception did not pause callbacks");
    }

    ResetObservation(); laterOriginal = reinterpret_cast<Render>(tables[0][1]);
    tables[0][1] = reinterpret_cast<uintptr_t>(&LaterWrapper);
    Require(Hooks::OuterSlotChangedCount() == 1, "later outer wrapper not reported");
    Access::Install(tables);
    Require(tables[0][1] == reinterpret_cast<uintptr_t>(&LaterWrapper), "retry overwrote later wrapper");
    const auto chained = shaders[0].calls; Call(0);
    Require(laterCalls == 1 && shaders[0].calls == chained + 1 && callbackBefore == 1 && callbackAfter == 1,
        "later wrapper/original chain not preserved");

    ResetObservation(); laterDispatchOriginal = reinterpret_cast<Dispatch>(tables[nestedDispatch][0xC]);
    tables[nestedDispatch][0xC] = reinterpret_cast<uintptr_t>(&LaterDispatchWrapper);
    Require(Hooks::OuterSlotChangedCount() == 2, "later Dispatch wrapper not reported");
    Access::Install(tables);
    Require(tables[nestedDispatch][0xC] == reinterpret_cast<uintptr_t>(&LaterDispatchWrapper), "retry overwrote later Dispatch wrapper");
    const auto dispatchChained = shaders[nestedDispatch].calls; Call(nestedDispatch);
    Require(laterDispatchCalls == 1 && shaders[nestedDispatch].calls == dispatchChained + 1 && callbackBefore == 1 && callbackAfter == 1,
        "later Dispatch wrapper/original chain not preserved");
    Hooks::Pause();
    ResetObservation();
    Access::Passive(Callback);Hooks::Pause();
    const auto menuOriginal=shaders[1].calls;
    Call(1);
    Require(callbackBefore==1 && callbackAfter==1 && shaders[1].calls==menuOriginal+1,
        "native pause disabled passive menu subscriber or duplicated original");
    Hooks::PauseObserver();Call(1);
    Require(callbackBefore==1 && callbackAfter==1 && !Hooks::ActiveStage(),"passive pause leaked callback/scope");
    ResetObservation();Access::Passive([](ID3D11DeviceContext*,const char*,bool before) {
        if(before)throw std::runtime_error("passive failure");
    });
    Call(1);Call(1);
    Require(callbackBefore==2 && callbackAfter==2,"passive exception disabled native subscriber");
    Hooks::Pause();Hooks::PauseObserver();
    ResetObservation();Access::Profiler(Callback);Hooks::Pause();Hooks::PauseObserver();
    const auto beforeProfileOriginal=shaders[1].calls;
    Call(1);
    Require(callbackBefore==1&&callbackAfter==1&&shaders[1].calls==beforeProfileOriginal+1,
        "production/menu pause stopped profiler or changed original count");
    Require(Hooks::ProfilerActiveFor(context,Callback),"profiler health falsely reports inactive");
    Hooks::PauseProfiler();Call(1);
    Require(callbackBefore==1&&callbackAfter==1&&!Hooks::ProfilerActiveFor(context,Callback),"profiler pause or health incorrect");
    ResetObservation();Access::Profiler([](ID3D11DeviceContext*,const char*,bool before){if(before)throw std::runtime_error("profile failure");});
    Call(1);Call(1);
    Require(callbackBefore==2&&callbackAfter==2,"profiler exception disabled native subscriber");
    Hooks::Pause();Hooks::PauseObserver();Hooks::PauseProfiler();
    std::puts("AFW final-color engine hooks: all 22 Render/Dispatch lifecycle/forwarding tests passed.");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1;
}
