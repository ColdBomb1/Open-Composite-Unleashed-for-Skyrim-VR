#pragma once
#include <cstdint>
namespace afw_finished_scene {
enum class State { Unknown, Suspended, Live };
// Observation never grants a reduction. Native gameplay can establish the
// render owner even when no selected-eye reservation exists.
inline State Classify(bool contextValid,bool bridgeValid,uint32_t status,
    bool mainMenu,bool loading,bool menu){
    if(!contextValid||!bridgeValid)return State::Unknown;
    return status==1&&!mainMenu&&!loading&&!menu?State::Live:State::Suspended;
}
}
