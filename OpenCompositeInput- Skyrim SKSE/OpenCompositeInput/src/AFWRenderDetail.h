#pragma once
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWRuntimeProfile.h"
namespace afw_render_detail {
using Mark=bool(*)(ID3D11DeviceContext*,afw_runtime::Stage,uint32_t,bool);
inline thread_local Mark mark=nullptr;
using BeforeOperation=void(*)(ID3D11DeviceContext*);
inline thread_local BeforeOperation beforeOperation=nullptr;
class Scope {
    ID3D11DeviceContext* context_;afw_runtime::Stage stage_;uint32_t id_;Mark end_;
public:
    Scope(ID3D11DeviceContext* c,afw_runtime::Stage s,uint32_t id,bool enabled=true):
        context_(c),stage_(s),id_(id),end_(nullptr){
        if(enabled&&s==afw_runtime::GameTransfers&&beforeOperation)beforeOperation(c);
        end_=enabled&&mark&&mark(c,s,id,true)?mark:nullptr;
    }
    ~Scope(){if(end_)end_(context_,stage_,id_,false);}
    Scope(const Scope&)=delete;
};
// Transfers: 1 CopyResource, 2 CopySubresourceRegion, 3 clear UAV uint,
// 4 clear UAV float, 5 clear RTV, 6 clear DSV. Deferred command lists remain
// inside their enclosing semantic capture scope, not individual API timings.
// V81 copy IDs >=1024 identify resource/caller/region tuples in CopyLedger.
// Native capture: 1 original player material, 2 private coverage replay and
// preparation, 3 coverage resolve, 4 material-depth snapshot.
}
