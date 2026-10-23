#pragma once
#include "AFWSourceVisibility.h"
#include <filesystem>

// Include after XrHMD/OpenXR globals and logging. This observer is diagnostic
// only: it never returns a mask to Skyrim, changes a projection, or omits work.
inline void ObserveSourceVisibility(const afw_source_canvas::State& sourcePlan,
    const std::array<afw_finished_eye::Fov,2>& display,
    const std::array<std::array<double,16>,2>& transforms) noexcept
{
    static const bool requested=[]{
        wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
        return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeVisibilityAudit.request",error)&&!error;
    }();
    if(!requested)return;
    static std::once_flag once;
    try{std::call_once(once,[&]{
        if(!xr_ext||!xr_session.get()||!xr_ext->xrGetVisibilityMaskKHR_Available()){
            OOVR_LOG("AFW Visibility V121 unavailable reason=extension_or_session renderingChanges=0");return;
        }
        std::array<afw_source_visibility::Mask,2> masks;
        for(unsigned eye=0;eye<2;++eye){
            XrVisibilityMaskKHR mask{XR_TYPE_VISIBILITY_MASK_KHR};XrResult result;
            {
                std::lock_guard<std::mutex> lock(xr_session_call_mutex);
                result=xr_ext->xrGetVisibilityMaskKHR(xr_session.get(),XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                    eye,XR_VISIBILITY_MASK_TYPE_VISIBLE_TRIANGLE_MESH_KHR,&mask);
            }
            if(XR_FAILED(result)||!mask.vertexCountOutput||!mask.indexCountOutput||mask.indexCountOutput%3||
                mask.vertexCountOutput>8192||mask.indexCountOutput>49152){
                OOVR_LOGF("AFW Visibility V121 unavailable eye=%u result=%d vertices=%u indices=%u renderingChanges=0",eye,int(result),mask.vertexCountOutput,mask.indexCountOutput);return;
            }
            std::vector<XrVector2f> vertices(mask.vertexCountOutput);std::vector<uint32_t> indices(mask.indexCountOutput);
            mask.vertexCapacityInput=UINT32(vertices.size());mask.indexCapacityInput=UINT32(indices.size());
            mask.vertices=vertices.data();mask.indices=indices.data();
            {
                std::lock_guard<std::mutex> lock(xr_session_call_mutex);
                result=xr_ext->xrGetVisibilityMaskKHR(xr_session.get(),XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                    eye,XR_VISIBILITY_MASK_TYPE_VISIBLE_TRIANGLE_MESH_KHR,&mask);
            }
            if(XR_FAILED(result)||!mask.vertexCountOutput||!mask.indexCountOutput||mask.indexCountOutput%3||
                mask.vertexCountOutput>vertices.size()||mask.indexCountOutput>indices.size()){
                OOVR_LOGF("AFW Visibility V121 unavailable eye=%u result=%d reason=mask_changed renderingChanges=0",eye,int(result));return;
            }
            vertices.resize(mask.vertexCountOutput);indices.resize(mask.indexCountOutput);
            for(auto v:vertices)masks[eye].vertices.push_back({v.x,v.y});masks[eye].indices=std::move(indices);
        }
        // These records permit offline reproduction of actual runtime geometry.
        // The two-percent halo is hypothetical: no post-filter certificate is
        // claimed and this cannot grant shading reduction.
        for(unsigned eye=0;eye<2;++eye){
            const auto& mask=masks[eye];const auto& f=display[eye];const auto& canvas=sourcePlan.eyes[eye];
            const auto& transform=transforms[eye];
            OOVR_LOGF("AFW Visibility V121 input eye=%u vertices=%u indices=%u source=%ux%u display=%ux%u minimumDepth=%.9f filterHaloPixels=%u renderFov=%.12f,%.12f,%.12f,%.12f displayFov=%.12f,%.12f,%.12f,%.12f renderingChanges=0 filterCertified=0 grid=recommended",
                eye,unsigned(mask.vertices.size()),unsigned(mask.indices.size()),canvas.width,canvas.height,
                sourcePlan.displayWidth,sourcePlan.displayHeight,5./27.,unsigned(std::ceil((std::min)(canvas.width,canvas.height)*.02)),
                canvas.render.left,canvas.render.right,canvas.render.up,canvas.render.down,f.left,f.right,f.up,f.down);
            for(unsigned row=0;row<4;++row)OOVR_LOGF("AFW Visibility V121 transform eye=%u row=%u value=%.12f,%.12f,%.12f,%.12f",
                eye,row,transform[row*4],transform[row*4+1],transform[row*4+2],transform[row*4+3]);
            for(unsigned vertex=0;vertex<mask.vertices.size();++vertex)OOVR_LOGF("AFW Visibility V121 vertex eye=%u index=%u xy=%.12f,%.12f",eye,vertex,mask.vertices[vertex].x,mask.vertices[vertex].y);
            for(unsigned triangle=0;triangle<mask.indices.size()/3;++triangle)OOVR_LOGF("AFW Visibility V121 triangle eye=%u index=%u vertices=%u,%u,%u",eye,triangle,mask.indices[triangle*3],mask.indices[triangle*3+1],mask.indices[triangle*3+2]);
        }
        for(unsigned eye=0;eye<2;++eye){afw_source_visibility::Plan plan;const auto& canvas=sourcePlan.eyes[eye];
            const auto halo=std::ceil((std::min)(canvas.width,canvas.height)*.02);
            if(!afw_source_visibility::Build(masks,display,transforms[eye],eye,5./27.,canvas,halo,plan)){
                OOVR_LOGF("AFW Visibility V121 rejected eye=%u reason=geometry_contract renderingChanges=0",eye);return;
            }
            OOVR_LOGF("AFW Visibility V121 plan eye=%u hiddenFraction=%.12f hullVertices=%u hiddenTriangles=%u renderingChanges=0 filterCertified=0 actualHeadsetGeometry=1",
                eye,plan.hiddenFraction,unsigned(plan.visibleHull.size()),unsigned(plan.hiddenTriangles.size()/3));
        }
        OOVR_LOG("AFW Visibility V121 complete=1 renderingChanges=0 filterCertified=0 imageReadback=0");
    });}catch(...){OOVR_LOG("AFW Visibility V121 unavailable reason=observer_exception renderingChanges=0");}
}
