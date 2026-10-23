#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <tuple>
#include <cstdint>
#include "AFWRenderDetail.h"
#include "AFWPostDrawAudit.h"
#include "AFWDrawScope.h"
#include "AFWGpuWorkObserver.h"

namespace afw_draw_detail {
using Microsoft::WRL::ComPtr;
using Active=bool(*)(ID3D11DeviceContext*);
inline thread_local Active active=nullptr;
inline thread_local unsigned nesting=0;
// Diagnostic identity only. Strong references prevent recycled shader/resource
// addresses from conflating draws. No reflection, GPU commands, or log emission.
class Catalog {
public:
    static constexpr uint32_t ObjectCapacity=2048, DrawCapacity=768;
    struct Object {ComPtr<ID3D11DeviceChild> object;uint32_t kind=0;}; // 1 VS, 2 PS, 3 GS, 4 RT/DS resource
    struct Key {
        std::array<uint32_t,5> objects{}; // VS, PS, GS, RTV0 resource, DSV resource
        uint32_t kind=0;
        bool operator==(const Key&)const=default;
    };
    struct Draw {Key key;uint64_t calls=0,elements=0,instances=0,indirect=0;};
private:
    std::array<Object,ObjectCapacity> objects_{};
    std::array<Draw,DrawCapacity> draws_{};
    uint32_t objectsUsed_=0,drawsUsed_=0;
    uint64_t failures_=0,events_=0;
    uint32_t ObjectId(ID3D11DeviceChild* p,uint32_t kind){
        if(!p)return 0;
        for(uint32_t i=0;i<objectsUsed_;++i)if(objects_[i].object.Get()==p&&objects_[i].kind==kind)return i+1;
        if(objectsUsed_==ObjectCapacity){++failures_;return 0;}
        objects_[objectsUsed_]={p,kind};return ++objectsUsed_;
    }
public:
    uint32_t Capture(ID3D11DeviceContext* c,uint32_t kind,UINT count,UINT instances){
        ++events_;
        if(!c||kind>5){++failures_;return 0;}
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;ComPtr<ID3D11GeometryShader> gs;
        UINT vc=0,pc=0,gc=0;c->VSGetShader(&vs,nullptr,&vc);c->PSGetShader(&ps,nullptr,&pc);c->GSGetShader(&gs,nullptr,&gc);
        // Dynamically linked class identities are not represented by this key.
        if(vc||pc||gc){++failures_;return 0;}
        ComPtr<ID3D11RenderTargetView> rt;ComPtr<ID3D11DepthStencilView> ds;c->OMGetRenderTargets(1,&rt,&ds);
        ComPtr<ID3D11Resource> color,depth;if(rt)rt->GetResource(&color);if(ds)ds->GetResource(&depth);
        const auto before=failures_;
        Key key{{ObjectId(vs.Get(),1),ObjectId(ps.Get(),2),ObjectId(gs.Get(),3),ObjectId(color.Get(),4),ObjectId(depth.Get(),4)},kind};
        if(failures_!=before)return 0;
        uint32_t i=0;for(;i<drawsUsed_;++i)if(draws_[i].key==key)break;
        if(i==drawsUsed_){if(drawsUsed_==DrawCapacity){++failures_;return 0;}draws_[drawsUsed_++].key=key;}
        auto& d=draws_[i];++d.calls;
        if(kind>=4)++d.indirect;
        else {const uint64_t n=(kind==2||kind==3)?instances:1;d.elements+=uint64_t(count)*n;d.instances+=n;}
        return i+1;
    }
    template<class EmitObject,class EmitDraw> void Emit(EmitObject object,EmitDraw draw)const{
        for(uint32_t i=0;i<objectsUsed_;++i)object(i+1,objects_[i]);
        for(uint32_t i=0;i<drawsUsed_;++i)draw(i+1,draws_[i]);
    }
    uint32_t Objects()const{return objectsUsed_;}
    uint32_t Draws()const{return drawsUsed_;}
    uint64_t Failures()const{return failures_;}
    uint64_t Events()const{return events_;}
};
inline Catalog catalog;

// Wrap the actual issued API, including routed player draws. Entry-point hooks
// and forwarding trampolines may both reach this wrapper; nested issues count
// once. Deferred command-list contents and DrawAuto are intentionally outside it.
class Scope {
    ID3D11DeviceContext* context_;uint32_t id_=0;afw_render_detail::Mark end_=nullptr;bool guarded_=false;
public:
    Scope(ID3D11DeviceContext* c,uint32_t kind,UINT count,UINT instances):context_(c){
        if(!active)return;
        guarded_=true;const bool outer=nesting++==0;
        if(!outer||!active(c)||!afw_render_detail::mark)return;
        id_=catalog.Capture(c,kind,count,instances);
        afw_post_draw::catalog.Capture(c,id_,kind,count);
        if(afw_render_detail::mark(c,afw_runtime::GameDraws,id_,true))end_=afw_render_detail::mark;
    }
    ~Scope(){if(end_)end_(context_,afw_runtime::GameDraws,id_,false);if(guarded_)--nesting;}
    Scope(const Scope&)=delete;
};
template<uint32_t Kind,class Fn,class... Args> void Issue(Fn fn,ID3D11DeviceContext* c,Args... args){
    afw_probe::DrawObserverGuard dispatch;
    afw_gpu_replay::Draw draw;draw.kind=Kind;auto values=std::tuple(args...);
    if constexpr(Kind<4){draw.count=UINT(std::get<0>(values));
        if constexpr(Kind==0){draw.start=UINT(std::get<1>(values));draw.base=INT(std::get<2>(values));}
        if constexpr(Kind==1)draw.start=UINT(std::get<1>(values));
        if constexpr(Kind==2){draw.instances=UINT(std::get<1>(values));draw.start=UINT(std::get<2>(values));draw.base=INT(std::get<3>(values));draw.first=UINT(std::get<4>(values));}
        if constexpr(Kind==3){draw.instances=UINT(std::get<1>(values));draw.start=UINT(std::get<2>(values));draw.first=UINT(std::get<3>(values));}
    }else{draw.arguments=std::get<0>(values);draw.offset=UINT(std::get<1>(values));}
    afw_gpu_replay::DrawScope gpu(c,draw);
    if(!active){fn(c,args...);return;}
    UINT count=0,instances=0;
    if constexpr(Kind<4){auto tuple=std::tuple(args...);count=UINT(std::get<0>(tuple));
        if constexpr(Kind==2||Kind==3)instances=UINT(std::get<1>(tuple));else instances=1;}
    Scope scope(c,Kind,count,instances);fn(c,args...);
}
template<uint32_t Kind,class Fn,class... Args> bool ForwardNested(Fn fn,ID3D11DeviceContext* c,Args... args){
    if(!afw_probe::drawObserverDepth)return false;
    Issue<Kind>(fn,c,args...);return true;
}
}
