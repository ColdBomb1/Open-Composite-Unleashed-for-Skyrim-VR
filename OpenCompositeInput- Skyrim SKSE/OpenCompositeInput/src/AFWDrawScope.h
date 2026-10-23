#pragma once

namespace afw_probe {
// Shared by fixed entry hooks, discovered entry hooks and original/replay
// dispatch. D3D can forward a draw after a pipeline-state change; only its
// outer call owns observation and rendering policy.
inline thread_local unsigned drawObserverDepth = 0;
struct DrawObserverGuard {
    DrawObserverGuard() { ++drawObserverDepth; }
    ~DrawObserverGuard() { --drawObserverDepth; }
    DrawObserverGuard(const DrawObserverGuard&) = delete;
    DrawObserverGuard& operator=(const DrawObserverGuard&) = delete;
};
}
