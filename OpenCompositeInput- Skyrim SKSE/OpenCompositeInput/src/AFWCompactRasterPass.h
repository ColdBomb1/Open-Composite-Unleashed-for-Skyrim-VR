#pragma once
#include "AFWCompactSceneDraw.h"
#include "AFWCompactSharedDimensions.h"
#include <cmath>

// A registered compact scene raster transaction: IA + physical camera VS/PS +
// root dimensions + actual MRT/DSV geometry. This is not a readiness grant for
// copies, compute, temporal histories, native UI or the submission boundary.
namespace afw_compact_raster {
using afw_compact_shader::Ptr;
struct NativeExtent {UINT width=0,height=0;};
class GeometryLease {
    afw_compact_work::RasterScope scope_;
    bool active_=false;
public:
    GeometryLease()=default;GeometryLease(const GeometryLease&)=delete;GeometryLease& operator=(const GeometryLease&)=delete;
    bool Begin(ID3D11DeviceContext* context,const afw_compact_work::Frame& frame,NativeExtent native,
               afw_compact_work::Extent& extent,bool packedScissor=false){
        extent={};if(active_||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!frame.Valid()||!native.width||!native.height)return false;
        std::array<Ptr<ID3D11RenderTargetView>,D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> owners;
        std::array<ID3D11RenderTargetView*,D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> views{};
        Ptr<ID3D11DepthStencilView> depth;context->OMGetRenderTargets(UINT(views.size()),views.data(),&depth);
        for(size_t i=0;i<views.size();++i)owners[i].Attach(views[i]);
        auto include=[&](const afw_compact_work::Extent& e){
            if(e.storage!=afw_compact_work::Storage::CompactScene||
               (extent.width&&(extent.width!=e.width||extent.height!=e.height)))return false;
            extent=e;return true;};
        for(auto view:views)if(view){afw_compact_work::Extent e;
            if(!afw_compact_work::Query(view,frame.generation,e)||!include(e)){extent={};return false;}}
        if(depth){afw_compact_work::Extent e;
            if(!afw_compact_work::Query(depth.Get(),frame.generation,e)||!include(e)){extent={};return false;}}
        if(!extent.width)return false;
        UINT n=D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        std::array<D3D11_VIEWPORT,D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> viewports{};
        context->RSGetViewports(&n,viewports.data());
        if(n!=1)return false;const auto& v=viewports[0];
        if(v.TopLeftX||v.TopLeftY||v.Width!=float(native.width)||v.Height!=float(native.height)||
           !std::isfinite(v.MinDepth)||!std::isfinite(v.MaxDepth)||v.MinDepth<0||v.MaxDepth>1||v.MinDepth>v.MaxDepth)return false;
        std::array<D3D11_RECT,D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> scissors{};
        n=UINT(scissors.size());context->RSGetScissorRects(&n,scissors.data());
        Ptr<ID3D11RasterizerState> state;context->RSGetState(&state);
        D3D11_RASTERIZER_DESC sd{};if(state)state->GetDesc(&sd);
        afw_compact_work::Raster plan{};plan.extent=extent;
        plan.viewport={0,0,float(extent.width),float(extent.height),v.MinDepth,v.MaxDepth};
        plan.scissor={0,0,LONG(extent.width),LONG(extent.height)};
        // Disabled scissor rectangles are inert D3D state, often left over
        // from a menu. Preserve them on exit; do not use them to reject a draw.
        if(sd.ScissorEnable){
            if(n!=1)return false;
            const auto& r=scissors[0];if(r.right<r.left||r.bottom<r.top)return false;
            const bool full=r.left<=0&&r.top<=0&&int64_t(r.right)>=native.width&&int64_t(r.bottom)>=native.height;
            if(!full){
                // Scene geometry is a crop of the packed stereo raster, not
                // a scale of its scissor. Keep empty intersections empty.
                // Reduced/fullscreen grids require their own explicit contract.
                if(!packedScissor||uint64_t(extent.width)*2!=native.width||extent.height!=native.height)return false;
                const int64_t origin=int64_t(frame.physicalEye)*extent.width;
                auto x=[&](LONG value){return LONG((std::clamp)(int64_t(value)-origin,int64_t(0),int64_t(extent.width)));};
                auto y=[&](LONG value){return LONG((std::clamp)(int64_t(value),int64_t(0),int64_t(extent.height)));};
                plan.scissor={x(r.left),y(r.top),x(r.right),y(r.bottom)};
            }
        }
        plan.valid=true;
        active_=scope_.Begin(context,plan);return active_;
    }
    void End(){if(active_){scope_.End();active_=false;}}
    ~GeometryLease(){End();}
};

class ScenePass {
    afw_compact_scene::DrawLease draw_;
    afw_compact_shared::Dimensions vertexDimensions_;
    afw_compact_shared::ShaderLease pixel_;
    GeometryLease geometry_;
    bool prepared_=false,active_=false;
public:
    ScenePass()=default;ScenePass(const ScenePass&)=delete;ScenePass& operator=(const ScenePass&)=delete;
    bool AdvanceGeneration(uint64_t generation){return prepared_&&!active_&&draw_.AdvanceGeneration(generation);}
    bool Prepare(afw_compact_shader::Bank& bank,ID3D11Device* device,ID3D11VertexShader* vs,ID3D11PixelShader* ps,
                 ID3D11InputLayout* layout,std::span<const D3D11_INPUT_ELEMENT_DESC> elements,
                 std::span<const uint8_t> originalVS,std::span<const uint8_t> originalPS,
                 const std::array<afw_compact_shader::Code,2>& vertex,const std::array<afw_compact_shader::Code,2>& pixel,
                 UINT vertexUploadBytes,UINT pixelUploadBytes,uint64_t generation){
        if(prepared_||active_||!draw_.Prepare(bank,device,vs,layout,elements,originalVS,vertex[0],vertex[1],generation)||
           !vertexDimensions_.Prepare(device,afw_compact_shader::Stage::Vertex,originalVS,vertexUploadBytes)||
           !pixel_.Prepare(bank,device,ps,afw_compact_shader::Stage::Pixel,originalPS,pixel[0],pixel[1],pixelUploadBytes))return false;
        prepared_=true;return true;
    }
    afw_compact_instances::Plan Begin(ID3D11DeviceContext* c,afw_compact_shader::Bank& bank,
        const afw_compact_work::Frame& frame,ID3D11ShaderResourceView* root,afw_compact_constants::Image nativeRoot,
        NativeExtent nativePass,const afw_compact_shared::Upload& vertexUpload,const afw_compact_shared::Upload& pixelUpload,
        afw_compact_instances::Draw draw,bool stereoPairWitness){
        if(!prepared_||active_||!c||!frame.Valid()||!stereoPairWitness)return {};
        UINT count=0;Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,&count);if(gs||count)return {};
        c->HSGetShader(&hs,nullptr,&count);if(hs||count)return {};
        c->DSGetShader(&ds,nullptr,&count);if(ds||count)return {};
        afw_compact_work::Extent extent{};
        if(!geometry_.Begin(c,frame,nativePass,extent,true))return {};
        if(!pixel_.Begin(c,bank,frame,root,nativeRoot,pixelUpload)){geometry_.End();return {};}
        if(!vertexDimensions_.Begin(c,frame,root,nativeRoot,vertexUpload)){pixel_.End();geometry_.End();return {};}
        const auto plan=draw_.Begin(c,bank,extent,frame.physicalEye,draw,true);
        if(!plan.valid){vertexDimensions_.End();pixel_.End();geometry_.End();return {};}
        active_=true;return plan;
    }
    void End(){if(active_){draw_.End();vertexDimensions_.End();pixel_.End();geometry_.End();active_=false;}}
    ~ScenePass(){End();}
};
}
