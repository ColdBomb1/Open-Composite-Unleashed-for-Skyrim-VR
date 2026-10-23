#pragma once
#include <d3d11.h>
#include <cstdint>
namespace afw_finished_geometry {
inline constexpr char ExportName[]="OCUAFWFinishedEyeGeometryV1";
enum class Operation:uint32_t {Begin,Get,Cancel,BeginSelectedEye,BeginSelectedEyeDepth,GetDepth,BeginSelectedEyeRenderOnly};
struct DrawV1 {ID3D11Buffer* vertices=nullptr;ID3D11RasterizerState* raster=nullptr;uint32_t offset=0,count=0;float minDepth=0,maxDepth=1;};
struct RequestV1 {uint32_t byteSize=sizeof(RequestV1),version=1,sequence=0;Operation operation=Operation::Cancel;
    ID3D11DeviceContext* context=nullptr;ID3D11Texture2D* mainDepth=nullptr;uint32_t sourceEye=0,reserved=0;};
struct ResultV1 {uint32_t byteSize=sizeof(ResultV1),version=1,sequence=0,sourceEye=0,count=0,vertices=0;
    // GetDepth reports original selected player prepass draws in count and
    // per-instance indices/vertices in vertices; draws is null. No SO retention.
    // Get borrows until the next Begin/Cancel. Consume on the original immediate
    // render context before advancing the collector. Other eye ranges excluded.
    const DrawV1* draws=nullptr;char failure[96]{};};
inline bool Valid(const RequestV1& r){return r.byteSize==sizeof(r)&&r.version==1&&r.context&&r.sourceEye<2&&!r.reserved&&
    uint32_t(r.operation)<=uint32_t(Operation::BeginSelectedEyeRenderOnly)&&(r.operation==Operation::Cancel||r.mainDepth);}
using ControlFn=HRESULT(__cdecl*)(const RequestV1*,ResultV1*);
static_assert(sizeof(DrawV1)==32&&sizeof(RequestV1)==40&&sizeof(ResultV1)==128);
}
