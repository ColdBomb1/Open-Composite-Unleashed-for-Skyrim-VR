#pragma once

#include <cstdint>

// Publish the eye Skyrim should render for the next frame.  The shared-memory
// implementation lives with the D3D11 compositor because it already owns the
// OpenCompositeInput render-target bridge connection.
void OCBridge_SetAFWRenderControl(bool enabled, uint32_t renderEye);
