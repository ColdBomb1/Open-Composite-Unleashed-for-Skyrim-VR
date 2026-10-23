#pragma once
#include "AFWFinishedEyeFrame.h"
#include "AFWFinishedEyePlayer.h"
namespace afw_finished_player {
inline bool Build(const afw_finished_world::Camera& real,const afw_finished_world::Camera& target,const afw_finished_world::Camera* previous,
    const std::array<float,4>& depthRange,Projection& projection,ColorParameters& color,Crop& crop,int64_t maximumAge=1000000000,float maxJitterPixels=0){
    using namespace afw_finished_world;FramePlan plan;
    if(!Plan(real,target,previous,maximumAge,plan,maxJitterPixels))return false;
    projection={};color={};crop={};
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){
        projection.values[y*4+x]=target.vp[x*4+y];color.values[y*4+x]=real.vp[x*4+y];
        color.values[16+y*4+x]=previous?previous->vp[x*4+y]:float(x==y);
    }
    bool history=plan.hasHistory;
    for(unsigned i=0;i<3;++i){projection.values[16+i]=real.origin[i]-target.origin[i];
        projection.values[20+i]=real.previousOrigin[i]-target.previousOrigin[i];color.values[32+i]=target.origin[i]-real.origin[i];
        // Retained POSITION2 is expressed in the original draw's previous
        // origin. Only use the old target image if that coordinate frame agrees.
        if(previous&&std::abs(previous->origin[i]-target.previousOrigin[i])>.001f)history=false;
    }
    color.values[36]=plan.current.sourceInfinity;color.values[37]=history?plan.history.sourceInfinity:plan.current.sourceInfinity;
    color.values[38]=.002f;color.values[39]=float(plan.current.border);
    color.width=real.sourceWidth;color.height=real.sourceHeight;color.history=history;color.depthRange=depthRange;
    crop={target.crop[0],target.crop[1],target.crop[2],target.crop[3],real.sourceWidth,target.eye,1,1};return true;
}
}
