#pragma once
#include "AFWFinishedEyeWorld.h"
#include "../../DrvOpenXR/AFWProjectionDepth.h"

namespace afw_finished_world {
// Camera data, not a native target texture. Skyrim updates both physical eye
// cameras even when only one eye's draws are issued. Origins are the renderer's
// per-eye PosAdjust values; actor position and OpenXR metres are not substitutes.
struct Camera {
    std::array<float,16> view{},vp{},previousVP{}; // engine column-major
    std::array<float,3> origin{},previousOrigin{};
    std::array<float,4> renderFov{},displayFov{}; // left/right/up/down tangents
    std::array<uint32_t,4> crop{}; // left/top/width/height in the source canvas
    uint32_t sourceWidth=0,sourceHeight=0,eye=2,sequence=0;
    uint64_t generation=0,sceneEpoch=0;
    int64_t displayTime=0;
};
struct FramePlan {
    Parameters current{},history{};
    std::array<float,20> historyCameraMotion{};
    bool hasHistory=false;
    const char* historyReason="not_supplied";
};
namespace frame_detail {
using Matrix=std::array<double,16>;
inline Matrix Identity(){Matrix a{};for(unsigned i=0;i<4;++i)a[i*4+i]=1;return a;}
inline Matrix Column(const std::array<float,16>& a){Matrix b{};for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)b[y*4+x]=a[x*4+y];return b;}
inline Matrix Multiply(const Matrix& a,const Matrix& b){Matrix c{};
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)for(unsigned k=0;k<4;++k)c[y*4+x]+=a[y*4+k]*b[k*4+x];return c;}
inline bool Invert(const Matrix& m,Matrix& result){
    double a[4][8]{};for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){if(!std::isfinite(m[y*4+x]))return false;a[y][x]=m[y*4+x];a[y][x+4]=x==y;}
    for(unsigned x=0;x<4;++x){unsigned pivot=x;for(unsigned y=x+1;y<4;++y)if(std::abs(a[y][x])>std::abs(a[pivot][x]))pivot=y;
        if(std::abs(a[pivot][x])<1e-10)return false;for(unsigned k=0;k<8;++k)std::swap(a[x][k],a[pivot][k]);
        const double scale=a[x][x];for(auto& v:a[x])v/=scale;
        for(unsigned y=0;y<4;++y)if(y!=x){const double s=a[y][x];for(unsigned k=0;k<8;++k)a[y][k]-=s*a[x][k];}}
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){result[y*4+x]=a[y][x+4];if(!std::isfinite(result[y*4+x]))return false;}return true;
}
inline Matrix Shift(const Camera& from,const Camera& to){auto a=Identity();for(unsigned i=0;i<3;++i)a[i*4+3]=double(from.origin[i])-to.origin[i];return a;}
inline bool Floats(const Matrix& m,std::array<float,16>& output){for(unsigned i=0;i<16;++i){output[i]=float(m[i]);if(!std::isfinite(output[i]))return false;}return true;}
inline bool ClipTransform(const Camera& from,const Camera& to,Matrix& output){Matrix inverse{};
    if(!Invert(Column(from.vp),inverse))return false;output=Multiply(Column(to.vp),Multiply(Shift(from,to),inverse));return true;}
inline bool CompatibleDepth(float nearA,float farA,float nearB,float farB){
    // Recovering farZ from float VP/view divides by a value very close to zero.
    // Compare the original depth scale instead: two float rounding steps in
    // VP construction/recovery must not look like a changed clipping plane.
    // Transforms still use each frame's actual matrix, never a rounded camera.
    const double a=double(farA)/(double(farA)-nearA),b=double(farB)/(double(farB)-nearB);
    return std::abs(nearA-nearB)<=nearA*.001f&&std::abs(a-b)<=2.384185791015625e-7;
}
inline bool Valid(const Camera& c,float& nearZ,float& farZ,float& infinity){
    if(c.eye>1||!c.generation||!c.sceneEpoch||c.displayTime<=0||c.sourceWidth<2||c.sourceHeight<2||
        c.sourceWidth>16384||c.sourceHeight>16384||c.crop[2]<2||c.crop[3]<2||
        uint64_t(c.crop[0])+c.crop[2]>c.sourceWidth||uint64_t(c.crop[1])+c.crop[3]>c.sourceHeight)return false;
    for(float f:c.origin)if(!std::isfinite(f))return false;
    for(float f:c.renderFov)if(!std::isfinite(f))return false;
    for(float f:c.displayFov)if(!std::isfinite(f))return false;
    if(c.renderFov[0]>=c.renderFov[1]||c.renderFov[2]<=c.renderFov[3]||
        c.displayFov[0]>=c.displayFov[1]||c.displayFov[2]<=c.displayFov[3]||!afw_projection::InfiniteDepth(c.vp.data(),infinity))return false;
    Matrix inverse{};if(!Invert(Column(c.view),inverse))return false;
    auto projection=Multiply(Column(c.vp),inverse);
    // The supported engine perspective has positive forward Z, no shear or
    // oblique near plane. Fail instead of interpreting another camera layout.
    const auto close=[](double a,double b,double tolerance=5e-4){return std::abs(a-b)<=tolerance;};
    if(!close(projection[14],1)||!close(projection[15],0)||projection[0]<=0||projection[5]<=0)return false;
    for(unsigned i:{1u,3u,4u,7u,8u,9u,12u,13u})if(!close(projection[i],0))return false;
    const double fov[]{(-1-projection[2])/projection[0],(1-projection[2])/projection[0],
        (1-projection[6])/projection[5],(-1-projection[6])/projection[5]};
    for(unsigned i=0;i<4;++i)if(!close(fov[i],c.renderFov[i]))return false;
    const double crop[]{c.renderFov[0]+double(c.renderFov[1]-c.renderFov[0])*c.crop[0]/c.sourceWidth,
        c.renderFov[0]+double(c.renderFov[1]-c.renderFov[0])*(c.crop[0]+c.crop[2])/c.sourceWidth,
        c.renderFov[2]+double(c.renderFov[3]-c.renderFov[2])*c.crop[1]/c.sourceHeight,
        c.renderFov[2]+double(c.renderFov[3]-c.renderFov[2])*(c.crop[1]+c.crop[3])/c.sourceHeight};
    for(unsigned i=0;i<4;++i)if(!close(crop[i],c.displayFov[i],2e-5))return false;
    const double a=projection[10],b=projection[11];nearZ=float(-b/a);farZ=float(b/(1-a));
    return std::isfinite(nearZ)&&std::isfinite(farZ)&&nearZ>0&&farZ>nearZ&&a>1;
}
}
// Input validity, never a fixed startup delay, decides whether a frame can be
// constructed. A rejected history only removes history; invalid current data
// rejects the entire plan. The owner increments sceneEpoch on load/reset and
// supplies its explicit maximum temporal interval in the display-time units.
inline bool CompatibleRasterFov(const Camera& a,const Camera& b,float maxCenterPixels=0){
    if(a.renderFov==b.renderFov)return true;
    if(!std::isfinite(maxCenterPixels)||maxCenterPixels<=0||maxCenterPixels>1.001f)return false;
    for(unsigned axis=0;axis<2;++axis){const unsigned i=axis*2;
        const double span=double(a.renderFov[i+1])-a.renderFov[i];
        const double next=double(b.renderFov[i+1])-b.renderFov[i];
        if(!std::isfinite(span)||!std::isfinite(next)||!span||std::abs(next-span)>std::abs(span)*1e-6)return false;
        const double shift=((double(b.renderFov[i])-a.renderFov[i])+(double(b.renderFov[i+1])-a.renderFov[i+1]))*.5;
        if(std::abs(shift/span)*(axis?a.sourceHeight:a.sourceWidth)>maxCenterPixels)return false;
    }return true;
}
inline bool Plan(const Camera& real,const Camera& target,const Camera* previous,int64_t maxHistoryInterval,FramePlan& output,float maxJitterPixels=0){
    using namespace frame_detail;
    output={};float nearZ=0,farZ=0,infinity=0,targetNear=0,targetFar=0,targetInfinity=0;
    if(!Valid(real,nearZ,farZ,infinity)||!Valid(target,targetNear,targetFar,targetInfinity)||
        real.eye==target.eye||real.generation!=target.generation||real.sceneEpoch!=target.sceneEpoch||
        real.sequence!=target.sequence||real.displayTime!=target.displayTime||
        !CompatibleDepth(nearZ,farZ,targetNear,targetFar))return false;
    FramePlan result;auto& p=result.current;
    p.width=target.crop[2];p.height=target.crop[3];p.sourceWidth=real.sourceWidth;p.sourceHeight=real.sourceHeight;
    std::copy(real.renderFov.begin(),real.renderFov.end(),p.source);std::copy(target.displayFov.begin(),target.displayFov.end(),p.target);
    p.nearZ=nearZ;p.farZ=farZ;p.sourceInfinity=infinity;p.targetInfinity=targetInfinity;
    p.excludeCurrentPlayer=1;p.border=uint32_t(std::ceil((std::min)(p.sourceWidth,p.sourceHeight)*.02));
    Matrix inverse{};if(!Invert(Column(real.view),inverse))return false;
    auto convention=Identity();convention[10]=-1;
    auto relative=Multiply(convention,Multiply(Column(target.view),Multiply(Shift(real,target),Multiply(inverse,convention))));
    if(!Floats(relative,p.transform))return false;
    auto finish=[&](const char* reason){result.historyReason=reason;output=result;return true;};
    if(!previous)return finish("not_supplied");
    const auto& old=*previous;
    if(old.generation!=real.generation||old.sceneEpoch!=real.sceneEpoch)return finish("generation_or_scene");
    if(old.eye!=target.eye||old.sequence+1u!=real.sequence)return finish("eye_or_sequence");
    if(maxHistoryInterval<=0||old.displayTime<=0||old.displayTime>=real.displayTime||real.displayTime-old.displayTime>maxHistoryInterval)return finish("age");
    float previousNear=0,previousFar=0,previousInfinity=0;
    if(!Valid(old,previousNear,previousFar,previousInfinity))return finish("camera");
    // Keep the same allocation/projection policy through history. A resize or
    // changed near plane must prime new history instead of mixing two layouts.
    if(old.sourceWidth!=target.sourceWidth||old.sourceHeight!=target.sourceHeight||old.crop!=target.crop||
        !CompatibleRasterFov(old,target,maxJitterPixels)||!CompatibleDepth(nearZ,farZ,previousNear,previousFar))return finish("projection_changed");
    auto& h=result.history;h=p;h.historical=1;h.sourceWidth=old.sourceWidth;h.sourceHeight=old.sourceHeight;
    h.border=uint32_t(std::ceil((std::min)(h.sourceWidth,h.sourceHeight)*.02));h.sourceInfinity=previousInfinity;
    std::copy(old.renderFov.begin(),old.renderFov.end(),h.source);
    Matrix forward{};if(!ClipTransform(old,target,forward))return finish("history_transform");
    auto crop=Identity();crop[0]=double(target.sourceWidth)/p.width;crop[5]=double(target.sourceHeight)/p.height;
    crop[3]=(double(target.sourceWidth)-2.*target.crop[0]-p.width)/p.width;
    crop[7]=(2.*target.crop[1]+p.height-double(target.sourceHeight))/p.height;
    if(!Floats(Multiply(crop,forward),h.transform))return finish("history_transform");
    Camera previousCamera=old;previousCamera.vp=old.previousVP;previousCamera.origin=old.previousOrigin;
    for(float f:previousCamera.origin)if(!std::isfinite(f))return finish("motion_origin");
    float previousCameraInfinity=0;
    if(!afw_projection::InfiniteDepth(previousCamera.vp.data(),previousCameraInfinity))return finish("motion_camera");
    Matrix motion{};std::array<float,16> motionFloat{};
    if(!ClipTransform(old,previousCamera,motion)||!Floats(motion,motionFloat))return finish("motion_transform");
    std::copy(motionFloat.begin(),motionFloat.end(),result.historyCameraMotion.begin());result.historyCameraMotion[16]=previousInfinity;
    result.hasHistory=true;return finish("ready");
}
}
