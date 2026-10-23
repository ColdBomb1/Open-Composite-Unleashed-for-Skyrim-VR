#pragma once

namespace afw_binding_readiness {
// The scene observer must attach after the backend's target hooks when that
// configuration installs them. Native source-input tests install neither hook;
// their public entries are already ready for the scene observer.
inline constexpr bool HooksRequested(bool afw, bool renderSkip, bool asw, bool experimental) {
    return (afw && renderSkip) || (asw && experimental);
}
inline constexpr bool Ready(bool immediate, bool requested, bool attempted,
    bool matchingContext, bool hooksReady) {
    return immediate && (!(requested || attempted) || (matchingContext && hooksReady));
}
}
