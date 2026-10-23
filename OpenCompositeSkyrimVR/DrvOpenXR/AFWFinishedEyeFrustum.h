#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace afw_finished_eye {
// Future one-eye producer contract. The image must include the partner's
// frustum before color guard-band exclusion, at unchanged angular pixel density.
// This planner grants no permission to skip any game rendering by itself.
struct Fov {double left=0,right=0,up=0,down=0;};
struct Canvas {
    Fov render{};
    uint32_t width=0,height=0,realLeft=0,realTop=0,realWidth=0,realHeight=0;
    double pixelRatio=0;
};
inline bool Valid(const Fov& f) {
    return std::isfinite(f.left)&&std::isfinite(f.right)&&std::isfinite(f.up)&&std::isfinite(f.down)&&
        f.left<f.right&&f.down<f.up;
}
// partnerToReal maps view-space coordinates (negative forward Z), in the SAME
// length unit as minimumDepth. Camera matrices can be available without ever
// drawing the partner. No native partner image or depth buffer is required.
inline bool Plan(const Fov& real,const Fov& partner,const std::array<double,16>& partnerToReal,
                 double minimumDepth,uint32_t realWidth,uint32_t realHeight,double colorGuardFraction,
                 uint32_t maximumDimension,Canvas& result) {
    result={};
    if(!Valid(real)||!Valid(partner)||!realWidth||!realHeight||!std::isfinite(minimumDepth)||minimumDepth<=0||
        !std::isfinite(colorGuardFraction)||colorGuardFraction<0||colorGuardFraction>=.25)return false;
    for(double v:partnerToReal)if(!std::isfinite(v))return false;
    if(std::abs(partnerToReal[12])+std::abs(partnerToReal[13])+std::abs(partnerToReal[14])>1e-10||
        std::abs(partnerToReal[15]-1)>1e-10)return false;
    Fov bounds=real;
    // A positive-denominator projective map reaches each coordinate extremum
    // on a frustum vertex. Include near vertices and directions at infinity.
    for(double x:{partner.left,partner.right})for(double y:{partner.down,partner.up})for(int infinite:{0,1}) {
        double z=infinite?1:minimumDepth,w=infinite?0:1;
        std::array<double,4> p{x*z,y*z,-z,w},q{};
        for(int row=0;row<4;++row)for(int col=0;col<4;++col)q[row]+=partnerToReal[row*4+col]*p[col];
        if(!std::isfinite(q[0])||!std::isfinite(q[1])||!std::isfinite(q[2])||q[2]>=-1e-9)return false;
        double tx=q[0]/-q[2],ty=q[1]/-q[2];
        bounds.left=std::min(bounds.left,tx);bounds.right=std::max(bounds.right,tx);
        bounds.down=std::min(bounds.down,ty);bounds.up=std::max(bounds.up,ty);
    }
    const double densityX=realWidth/(real.right-real.left),densityY=realHeight/(real.up-real.down);
    auto padding=[](double pixels,uint32_t& destination){
        if(!std::isfinite(pixels)||pixels<0||pixels>double(UINT32_MAX)-1)return false;
        destination=uint32_t(std::ceil(pixels));return true;
    };
    // The shader's border is ceil(min(width,height)*fraction), rather than a
    // fraction of each axis. Solve with conservative rounded guard pixels.
    uint32_t left=0,right=0,top=0,bottom=0,guard=0;
    for(unsigned iteration=0;iteration<32;++iteration){
        if(!padding((real.left-bounds.left)*densityX+guard,left)||
           !padding((bounds.right-real.right)*densityX+guard,right)||
           !padding((bounds.up-real.up)*densityY+guard,top)||
           !padding((real.down-bounds.down)*densityY+guard,bottom))return false;
        uint64_t width=uint64_t(left)+realWidth+right,height=uint64_t(top)+realHeight+bottom;
        if(width>maximumDimension||height>maximumDimension)return false;
        const auto next=uint32_t(std::ceil(std::min(width,height)*colorGuardFraction))+1; // bilinear footprint
        if(next==guard){
            result={{real.left-left/densityX,real.right+right/densityX,real.up+top/densityY,real.down-bottom/densityY},
                    uint32_t(width),uint32_t(height),left,top,realWidth,realHeight,double(width)*height/(double(realWidth)*realHeight)};
            return true;
        }
        guard=next;
    }
    return false;
}

// Skyrim's packed resources need one fixed per-eye allocation, even when the
// source eye alternates. Pad the two geometric plans to a shared allocation,
// preserving angular density and integer native crops. Recompute the color
// guard against that allocation; simply taking max(width,height) can otherwise
// expose pixels within the enlarged image's newly larger exclusion band.
inline bool PlanPair(const std::array<Fov,2>& eyes,const std::array<std::array<double,16>,2>& partnerToReal,
                     double minimumDepth,uint32_t realWidth,uint32_t realHeight,double guardFraction,
                     uint32_t maximumDimension,std::array<Canvas,2>& result) {
    result={};std::array<Canvas,2> base{};
    for(unsigned eye=0;eye<2;++eye)
        if(!Plan(eyes[eye],eyes[1-eye],partnerToReal[eye],minimumDepth,realWidth,realHeight,
                 guardFraction,maximumDimension,base[eye]))return false;
    std::array<uint32_t,2> originalGuard{};
    uint64_t width=0,height=0;
    for(unsigned eye=0;eye<2;++eye){
        originalGuard[eye]=uint32_t(std::ceil(std::min(base[eye].width,base[eye].height)*guardFraction))+1;
        width=std::max(width,uint64_t(base[eye].width));height=std::max(height,uint64_t(base[eye].height));
    }
    for(unsigned iteration=0;iteration<32;++iteration){
        if(width>maximumDimension||height>maximumDimension)return false;
        const uint32_t sharedGuard=uint32_t(std::ceil(std::min(width,height)*guardFraction))+1;
        uint64_t nextWidth=width,nextHeight=height;
        for(unsigned eye=0;eye<2;++eye){
            const uint64_t extra=sharedGuard-originalGuard[eye];
            nextWidth=std::max(nextWidth,uint64_t(base[eye].width)+extra*2);
            nextHeight=std::max(nextHeight,uint64_t(base[eye].height)+extra*2);
        }
        if(nextWidth==width&&nextHeight==height){
            for(unsigned eye=0;eye<2;++eye){
                const auto& b=base[eye];const uint32_t left=uint32_t((width-b.width)/2),top=uint32_t((height-b.height)/2);
                const double dx=(b.render.right-b.render.left)/b.width,dy=(b.render.up-b.render.down)/b.height;
                result[eye]={{b.render.left-left*dx,b.render.right+(width-b.width-left)*dx,
                              b.render.up+top*dy,b.render.down-(height-b.height-top)*dy},
                             uint32_t(width),uint32_t(height),b.realLeft+left,b.realTop+top,realWidth,realHeight,
                             double(width)*height/(double(realWidth)*realHeight)};
            }
            return true;
        }
        width=nextWidth;height=nextHeight;
    }
    return false;
}
}
