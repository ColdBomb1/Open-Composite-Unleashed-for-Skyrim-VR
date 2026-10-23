#pragma once
#include <d3d11.h>
#include <cstdint>
namespace afw_ui {
inline constexpr char BoundaryExport[] = "OCUAFWUILayerBoundaryV1";
inline constexpr char PermissionExport[] = "OCUAFWUILayerMenuPermissionV1";
inline constexpr char JournalExport[] = "OCUAFWJournalOnlyV1";
inline constexpr char ProducerExport[] = "OCUAFWUIStereoProducerV1";
using BoundaryFn = void(__cdecl*)(ID3D11DeviceContext*, uint32_t, uint64_t, bool);
using PermissionFn = bool(__cdecl*)(uint32_t);
using JournalFn = bool(__cdecl*)();
using ProducerFn = bool(__cdecl*)(ID3D11DeviceContext*,uint32_t);
}
