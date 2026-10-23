#pragma once

#include <cstdint>

// Publish the eye Skyrim should render for the next frame.  The shared-memory
// implementation lives with the D3D11 compositor because it already owns the
// OpenCompositeInput render-target bridge connection.
void OCBridge_SetAFWRenderControl(bool enabled, uint32_t renderEye, uint32_t menuRecovery=0);
bool OCBridge_ReadAFWRenderControl(uint32_t& sequence,uint32_t& eye);
// Benchmark evidence only: complete gameplay native stereo, no menu/loading or
// color suppression. Does not grant any rendering override or fake AFW control.
bool OCBridge_ReadBenchmarkFrame(uint32_t& sequence,bool native);
// Native-output menu gate, read at render-control and final output. A qualified
// Journal uses current per-eye UI over pre-UI world history. Other menus and
// missing bridge state require native output; stale UI never qualifies.
bool OCBridge_IsAFWMenuOpen();

struct ID3D11DeviceContext;
bool OCBridge_CompositeAFWUI(ID3D11DeviceContext* context);
