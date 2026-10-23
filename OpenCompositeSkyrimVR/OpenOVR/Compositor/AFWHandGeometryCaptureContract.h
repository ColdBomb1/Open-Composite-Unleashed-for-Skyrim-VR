#pragma once
#include <d3d11.h>
#include <cstdint>
namespace afw_hand_geometry {
inline constexpr char ExportName[]="OCUAFWHandGeometryCaptureV1";
enum class Operation:uint32_t {Poll,Arm,Ready,Commit,Cancel};
struct ControlV1 {
    uint32_t byteSize=sizeof(ControlV1),version=1,sequence=0;
    Operation operation=Operation::Poll;
    ID3D11DeviceContext* context=nullptr;
    ID3D11Texture2D* mainDepth=nullptr;
};
static_assert(sizeof(ControlV1)==32);
inline bool Valid(const ControlV1& v){return v.byteSize==sizeof(v)&&v.version==1&&v.context&&
    uint32_t(v.operation)<=uint32_t(Operation::Cancel)&&
    (v.operation==Operation::Poll||v.operation==Operation::Cancel||v.mainDepth);}
using ControlFn=HRESULT(__cdecl*)(const ControlV1*);
}
