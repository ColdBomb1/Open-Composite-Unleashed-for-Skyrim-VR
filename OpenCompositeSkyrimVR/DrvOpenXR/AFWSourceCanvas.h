#pragma once
#include "AFWFinishedEyeFrustum.h"
#include <mutex>

namespace afw_source_canvas {
// V96 producer validation. Reserve storage before OpenXR has valid poses/FOVs,
// then fit the geometric plan without changing the game's resource allocation.
// This is deliberately a native reference run, not the single-eye scheduler.
struct State {
    uint32_t displayWidth=0,displayHeight=0,width=0,height=0;
    bool ready=false;
    bool compact=false;
    std::array<afw_finished_eye::Canvas,2> eyes{};
};
inline std::mutex mutex;
inline State state;
inline bool Reserve(uint32_t w,uint32_t h,State& s) {
    s={};
    if(!w||!h||uint64_t(w)*3>16384||uint64_t(h)*108>1638400)return false;
    s.displayWidth=w;s.displayHeight=h;
    s.width=(w*3+1)/2;s.height=(h*108+99)/100;
    return s.width<=8192&&s.height<=16384;
}
// Use a valid early runtime view pair instead of a fixed 50%/8% reservation.
// Preserve the original near coverage, guard and angular density. Four extra
// pixels per side allow small floating-point differences between the early
// view query and the first game projection; Fit still certifies the latter.
inline bool ReserveCompact(uint32_t w,uint32_t h,
    const std::array<afw_finished_eye::Fov,2>& fovs,
    const std::array<std::array<double,16>,2>& transforms,State& s) {
    s={};std::array<afw_finished_eye::Canvas,2> plans;
    if(!afw_finished_eye::PlanPair(fovs,transforms,5.0/27.0,w,h,.02,16384,plans))return false;
    if(plans[0].width>8192-8||plans[0].height>16384-8)return false;
    s.displayWidth=w;s.displayHeight=h;s.width=plans[0].width+8;s.height=plans[0].height+8;s.compact=true;
    return true;
}
inline bool Fit(const State& allocation,const std::array<afw_finished_eye::Fov,2>& fovs,
                const std::array<std::array<double,16>,2>& transforms,State& output) {
    output={};std::array<afw_finished_eye::Canvas,2> plans;
    // Preserve the original 0.185185 m coverage plane. V102's renderer near
    // plane is 13 units at 70 units/m; moving this bound out is not this change.
    if(!afw_finished_eye::PlanPair(fovs,transforms,5.0/27.0,allocation.displayWidth,
        allocation.displayHeight,.02,16384,plans))return false;
    for(auto& p:plans){
        if(p.width>allocation.width||p.height>allocation.height)return false;
        const uint32_t x=(allocation.width-p.width)/2,y=(allocation.height-p.height)/2;
        const double dx=(p.render.right-p.render.left)/p.width,dy=(p.render.up-p.render.down)/p.height;
        p.render.left-=x*dx;p.render.right+=(allocation.width-p.width-x)*dx;
        p.render.up+=y*dy;p.render.down-=(allocation.height-p.height-y)*dy;
        p.realLeft+=x;p.realTop+=y;p.width=allocation.width;p.height=allocation.height;
        p.pixelRatio=double(p.width)*p.height/(double(p.realWidth)*p.realHeight);
        // Padding changes the shader's exclusion band. Reject a reservation
        // that could consume the original guaranteed guard, rather than guess.
        const auto guard=uint32_t(std::ceil(std::min(p.width,p.height)*.02))+1;
        const double gx=guard*dx,gy=guard*dy;
        afw_finished_eye::Canvas check;
        const auto eye=unsigned(&p-plans.data());
        if(!afw_finished_eye::Plan(fovs[eye],fovs[1-eye],transforms[eye],5.0/27.0,
            allocation.displayWidth,allocation.displayHeight,0,16384,check))return false;
        if(p.render.left+gx>check.render.left+dx||p.render.right-gx<check.render.right-dx||
           p.render.down+gy>check.render.down+dy||p.render.up-gy<check.render.up-dy)return false;
    }
    output=allocation;output.eyes=plans;output.ready=true;return true;
}
// OpenVR's recommended dimensions are not an allocation contract. Skyrim may
// scale them (e.g. fRenderTargetSizeMultiplier) while retaining the projection.
// Keep that rendered FOV immutable and map its native crop to the actual grid.
// Round OUTWARD, then describe the exact integer crop to OpenXR. Keeping the old
// FOV on a rounded crop would introduce a subpixel scale/position error; rounding
// inward could remove a native edge ray. This requires no extra rendering pass.
inline bool ResolveSubmittedEye(const State& plan,unsigned eye,uint32_t width,uint32_t height,
                                afw_finished_eye::Canvas& output,afw_finished_eye::Fov& display) {
    output={};display={};
    if(!plan.ready||eye>=2||!width||!height||width>8192||height>16384)return false;
    const auto& p=plan.eyes[eye];
    if(!p.width||!p.height||!p.realWidth||!p.realHeight||!afw_finished_eye::Valid(p.render)||
       uint64_t(p.realLeft)+p.realWidth>p.width||uint64_t(p.realTop)+p.realHeight>p.height)return false;
    const uint32_t left=uint64_t(p.realLeft)*width/p.width;
    const uint32_t top=uint64_t(p.realTop)*height/p.height;
    const uint32_t right=((uint64_t(p.realLeft)+p.realWidth)*width+p.width-1)/p.width;
    const uint32_t bottom=((uint64_t(p.realTop)+p.realHeight)*height+p.height-1)/p.height;
    if(left>=right||top>=bottom||right>width||bottom>height)return false;
    output=p;output.width=width;output.height=height;
    output.realLeft=left;output.realTop=top;output.realWidth=right-left;output.realHeight=bottom-top;
    output.pixelRatio=double(width)*height/(double(output.realWidth)*output.realHeight);
    const double dx=(p.render.right-p.render.left)/width,dy=(p.render.up-p.render.down)/height;
    display={p.render.left+left*dx,p.render.left+right*dx,p.render.up-top*dy,p.render.up-bottom*dy};
    return true;
}
inline State Snapshot(){std::lock_guard<std::mutex> lock(mutex);return state;}
}
