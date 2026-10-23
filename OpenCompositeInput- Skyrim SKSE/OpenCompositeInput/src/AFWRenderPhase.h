#pragma once
#include <atomic>

// Shared render state, independent of whether diagnostic capture is enabled.
// Keep the namespace/values stable for existing capture receipts.
namespace afw_native_execution {
enum class Phase:unsigned { Unknown=0,MainMenu=1,Loading=2,World=3,Menu=4 };
inline Phase PhaseFromMenus(bool mainMenu,bool loading,bool menu) {
    return loading?Phase::Loading:mainMenu?Phase::MainMenu:menu?Phase::Menu:Phase::World;
}
inline std::atomic<Phase> menuPhase{Phase::Unknown};
// Called by the native UI event owner for capture AND direct rendering.
// Opt-in markers must never gate publication of this state.
inline void PublishMenus(bool mainMenu,bool loading,bool menu) {
    menuPhase.store(PhaseFromMenus(mainMenu,loading,menu),std::memory_order_release);
}
}
