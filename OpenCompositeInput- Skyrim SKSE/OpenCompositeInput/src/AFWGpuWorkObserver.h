#pragma once
#include <d3d11.h>

// The hot hooks depend only on this small interface. Resource cloning, JSON
// reports and replay validation stay in the optional workload recorder.
namespace afw_gpu_replay {
inline thread_local bool producer=false;
// Explicitly tagged comparison work never feeds the private renderer. Keep it
// visible to observers, but separate its native reads from production inputs.
inline thread_local unsigned diagnostic=0;
struct DiagnosticScope {DiagnosticScope(){++diagnostic;}~DiagnosticScope(){--diagnostic;}
    DiagnosticScope(const DiagnosticScope&)=delete;DiagnosticScope& operator=(const DiagnosticScope&)=delete;};
inline thread_local unsigned internal=0,issueDepth=0;
struct Internal {Internal(){++internal;}~Internal(){--internal;}};
struct Draw {unsigned kind=0,count=0,instances=0,start=0,first=0,offset=0;int base=0;ID3D11Buffer* arguments=nullptr;};
struct Observer {
    virtual bool Matches(ID3D11DeviceContext*)const=0;
    virtual void Reject(const char*)=0;
    virtual void DrawCommand(const Draw&)=0;
    virtual void Dispatch(UINT,UINT,UINT,ID3D11Buffer*,UINT)=0;
    virtual void StreamTargets(ID3D11DeviceContext*,UINT,ID3D11Buffer*const*,const UINT*)=0;
    virtual void Operation(unsigned,ID3D11Resource*,ID3D11Resource*,ID3D11View*,UINT,UINT,
        UINT,UINT,UINT,const D3D11_BOX*,const void*,UINT,UINT,UINT,DXGI_FORMAT,const D3D11_RECT*,UINT)=0;
protected:
    virtual ~Observer()=default;
};
inline thread_local Observer* active=nullptr;
// Only callers that own an explicit SO offset can publish it. GetSO offers no
// offset getter, so untracked/append streams must still reject frozen replay.
inline void KnownStreamTargets(ID3D11DeviceContext* c,UINT count,ID3D11Buffer*const* buffers,const UINT* offsets){
    if(!active||internal)return;
    try{if(active->Matches(c))active->StreamTargets(c,count,buffers,offsets);else active->Reject("foreign_context");}
    catch(...){active->Reject("capture_exception");}
}
struct DrawScope {
    bool entered=false;
    DrawScope(ID3D11DeviceContext* c,const Draw& d){if(!active||internal)return;entered=true;const bool outer=issueDepth++==0;if(outer)try{
        if(active->Matches(c))active->DrawCommand(d);else active->Reject("foreign_context");}catch(...){active->Reject("capture_exception");}}
    ~DrawScope(){if(entered)--issueDepth;}
};
struct DispatchScope {
    bool entered=false;
    DispatchScope(ID3D11DeviceContext* c,UINT x,UINT y,UINT z,ID3D11Buffer* b=nullptr,UINT offset=0){if(!active||internal)return;entered=true;const bool outer=issueDepth++==0;if(outer)try{
        if(active->Matches(c))active->Dispatch(x,y,z,b,offset);else active->Reject("foreign_context");}catch(...){active->Reject("capture_exception");}}
    ~DispatchScope(){if(entered)--issueDepth;}
};
struct ResourceScope {
    bool entered=false;
    template<class Operation>ResourceScope(ID3D11DeviceContext* c,const Operation& op){
        if(!active||internal)return;entered=true;const bool outer=issueDepth++==0;if(outer)try{
            if(active->Matches(c))active->Operation(unsigned(op.kind),op.destination,op.source,op.view,op.subresource,
                op.sourceSubresource,op.x,op.y,op.z,op.box,op.data,op.rowPitch,op.depthPitch,op.flags,op.format,op.rectangles,op.rectangleCount);
            else active->Reject("foreign_context");}catch(...){active->Reject("capture_exception");}
    }
    ~ResourceScope(){if(entered)--issueDepth;}
};
}
