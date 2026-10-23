#include "../DrvOpenXR/AFWFinishedEyeFrustum.h"
#include "../DrvOpenXR/AFWSourceCanvas.h"
#include <iostream>
#include <stdexcept>
using namespace afw_finished_eye;
uint64_t checks=0;
void Check(bool value,const char* why){++checks;if(!value)throw std::runtime_error(why);}
int main()try {
    const Fov eyes[]={{-1.4255894,.89994538,.95646673,-1.3371325},{-.91958946,1.4012612,.96311104,-1.3397716}};
    for(int eye=0;eye<2;++eye)for(double nearDepth:{5.,20.,100.})for(double guard:{0.,.01,.02})for(double yaw:{0.,.03,-.03}) {
        const double c=std::cos(yaw),s=std::sin(yaw);
        std::array<double,16> m{c,0,s,eye?-1.6595:1.6595,0,1,0,0,-s,0,c,0,0,0,0,1};Canvas canvas;
        Check(Plan(eyes[eye],eyes[1-eye],m,nearDepth,2578,2578,guard,16384,canvas),"valid frustum rejected");
        const double densityX=2578/(eyes[eye].right-eyes[eye].left),densityY=2578/(eyes[eye].up-eyes[eye].down);
        Check(std::abs(canvas.width/(canvas.render.right-canvas.render.left)-densityX)<1e-8,"angular horizontal density changed");
        Check(std::abs(canvas.height/(canvas.render.up-canvas.render.down)-densityY)<1e-8,"angular vertical density changed");
        Check(std::abs((eyes[eye].left-canvas.render.left)*densityX-canvas.realLeft)<1e-8,"native crop x not exact");
        Check(std::abs((canvas.render.up-eyes[eye].up)*densityY-canvas.realTop)<1e-8,"native crop y not exact");
        const double inset=std::ceil(std::min(canvas.width,canvas.height)*guard)+.5;
        // Test interior rays and several depths too, not just the corner proof.
        for(int x=0;x<=12;++x)for(int y=0;y<=12;++y)for(double z:{nearDepth,nearDepth*1.3,nearDepth*9,1e12}){
            double px=(eyes[1-eye].left+(eyes[1-eye].right-eyes[1-eye].left)*x/12)*z;
            double py=(eyes[1-eye].down+(eyes[1-eye].up-eyes[1-eye].down)*y/12)*z;
            double tx=(m[0]*px-m[2]*z+m[3])/-(m[8]*px-m[10]*z),ty=py/-(m[8]*px-m[10]*z);
            double u=(tx-canvas.render.left)*densityX,v=(canvas.render.up-ty)*densityY;
            Check(u>=inset-1e-7&&u<=canvas.width-inset+1e-7&&v>=inset-1e-7&&v<=canvas.height-inset+1e-7,"partner ray outside guarded canvas");
        }
        if(yaw==0&&guard==.02)std::cout<<"CANVAS eye="<<eye<<" minimumDepth="<<nearDepth<<" size="<<canvas.width<<"x"<<canvas.height<<" ratio="<<canvas.pixelRatio<<'\n';
    }
    std::array<double,16> identity{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};Canvas invalid;
    Check(!Plan(eyes[0],eyes[1],identity,0,2578,2578,.02,16384,invalid),"zero near accepted");
    Check(!Plan(eyes[0],eyes[1],identity,5,2578,2578,.25,16384,invalid),"excessive guard accepted");
    Check(!Plan(eyes[0],eyes[1],identity,5,2578,2578,.02,2578,invalid),"oversized canvas accepted");
    identity[11]=6;Check(!Plan(eyes[0],eyes[1],identity,5,2578,2578,.02,16384,invalid),"camera-plane crossing accepted");
    Check(invalid.width==0&&invalid.height==0,"failure published stale canvas");
    // Asymmetric/canted FOVs can produce very different guard sizes. A shared
    // allocation must not shrink either eye's valid region or rescale its crop.
    for(unsigned w:{67u,2578u,3560u})for(double guard:{0.,.02,.1})for(double skew:{0.,.7}) {
        std::array<Fov,2> pair{eyes[0],eyes[1]};pair[1].up+=skew;
        std::array<std::array<double,16>,2> transforms{};
        for(unsigned eye=0;eye<2;++eye)transforms[eye]={1,0,0,eye?-1.6595:1.6595,0,1,0,0,0,0,1,0,0,0,0,1};
        std::array<Canvas,2> plans;
        Check(PlanPair(pair,transforms,5,w,w-7,guard,16384,plans),"pair planning failed");
        Check(plans[0].width==plans[1].width&&plans[0].height==plans[1].height,"alternation resizes source");
        for(unsigned eye=0;eye<2;++eye){
            const auto& p=plans[eye];const double dx=w/(pair[eye].right-pair[eye].left),dy=(w-7)/(pair[eye].up-pair[eye].down);
            Check(std::abs((pair[eye].left-p.render.left)*dx-p.realLeft)<1e-8,"shared crop x changed");
            Check(std::abs((p.render.up-pair[eye].up)*dy-p.realTop)<1e-8,"shared crop y changed");
            Check(std::abs(p.width/(p.render.right-p.render.left)-dx)<1e-8,"shared density x changed");
            Check(std::abs(p.height/(p.render.up-p.render.down)-dy)<1e-8,"shared density y changed");
            const double inset=std::ceil(std::min(p.width,p.height)*guard)+.5;
            for(double x:{pair[1-eye].left,pair[1-eye].right})for(double y:{pair[1-eye].down,pair[1-eye].up})for(double z:{5.,100.,1e12}){
                const double tx=x+transforms[eye][3]/z,px=(tx-p.render.left)*dx,py=(p.render.up-y)*dy;
                Check(px>=inset&&px<=p.width-inset&&py>=inset&&py<=p.height-inset,"shared canvas loses guarded coverage");
            }
        }
        if(w==3560&&guard==.02&&skew==0)std::cout<<"PAIR source="<<plans[0].width<<"x"<<plans[0].height<<" display="<<w<<"x"<<w-7<<" ratio="<<plans[0].pixelRatio<<'\n';
    }
    std::array<Canvas,2> invalidPair;
    const std::array<std::array<double,16>,2> invalidTransforms{identity,identity};
    Check(!PlanPair({eyes[0],eyes[1]},invalidTransforms,5,2578,2578,.02,16384,invalidPair),"invalid pair accepted");
    Check(invalidPair[0].width==0&&invalidPair[1].width==0,"invalid pair published stale canvas");
    for(unsigned w:{2492u,2578u,3560u})for(unsigned h:{2492u,2578u,3560u}){
        afw_source_canvas::State allocation,fitted;
        Check(afw_source_canvas::Reserve(w,h,allocation),"source reservation rejected");
        std::array<std::array<double,16>,2> transforms{};
        for(unsigned eye=0;eye<2;++eye)transforms[eye]={1,0,0,(eye?-1.6595:1.6595)/27.,0,1,0,0,0,0,1,0,0,0,0,1};
        Check(afw_source_canvas::Fit(allocation,{eyes[0],eyes[1]},transforms,fitted),"runtime reservation cannot fit real headset");
        for(unsigned eye=0;eye<2;++eye){
            const auto& p=fitted.eyes[eye];
            const auto cropLeft=p.render.left+(p.render.right-p.render.left)*p.realLeft/p.width;
            const auto cropTop=p.render.up-(p.render.up-p.render.down)*p.realTop/p.height;
            Check(std::abs(cropLeft-eyes[eye].left)<1e-12&&std::abs(cropTop-eyes[eye].up)<1e-12,"runtime display crop FOV changed");
            Check(p.realLeft+p.realWidth<=p.width&&p.realTop+p.realHeight<=p.height,"runtime crop out of bounds");
            // The game applies its own resolution scale after OpenVR's size
            // recommendation. Test that full native rays survive quantization
            // and land at the same texels through the submitted OpenXR crop.
            for(double sx:{.5,1.,std::sqrt(1.05),1.25})for(double sy:{.75,1.,std::sqrt(1.05)}){
                const auto actualW=uint32_t(p.width*sx),actualH=uint32_t(p.height*sy);
                Canvas actual;Fov display;
                Check(afw_source_canvas::ResolveSubmittedEye(fitted,eye,actualW,actualH,actual,display),"scaled game allocation rejected");
                Check(actual.width==actualW&&actual.height==actualH,"capture dimensions are recommendation, not actual");
                Check(actual.render.left==p.render.left&&actual.render.right==p.render.right&&actual.render.up==p.render.up&&actual.render.down==p.render.down,"submitted allocation changed rendered projection");
                Check(actual.realLeft+actual.realWidth<=actualW&&actual.realTop+actual.realHeight<=actualH,"scaled crop exceeds source");
                const double dx=(p.render.right-p.render.left)/actualW,dy=(p.render.up-p.render.down)/actualH;
                Check(display.left<=eyes[eye].left+1e-12&&display.right>=eyes[eye].right-1e-12&&display.up>=eyes[eye].up-1e-12&&display.down<=eyes[eye].down+1e-12,"scaled crop loses native rays");
                Check(eyes[eye].left-display.left<dx+1e-12&&display.right-eyes[eye].right<dx+1e-12&&display.up-eyes[eye].up<dy+1e-12&&eyes[eye].down-display.down<dy+1e-12,"crop padding exceeds one actual texel");
                for(double u:{0.,.2,.5,.9,1.})for(double v:{0.,.2,.5,.9,1.}){
                    const double rayX=eyes[eye].left+(eyes[eye].right-eyes[eye].left)*u;
                    const double rayY=eyes[eye].up-(eyes[eye].up-eyes[eye].down)*v;
                    const double sourceX=(rayX-p.render.left)/dx,sourceY=(p.render.up-rayY)/dy;
                    const double cropU=(rayX-display.left)/(display.right-display.left),cropV=(display.up-rayY)/(display.up-display.down);
                    Check(std::abs(sourceX-(actual.realLeft+cropU*actual.realWidth))<1e-9,"scaled horizontal crop moves ray");
                    Check(std::abs(sourceY-(actual.realTop+cropV*actual.realHeight))<1e-9,"scaled vertical crop moves ray");
                    const auto flippedTop=actualH-actual.realTop-actual.realHeight;
                    Check(std::abs((actualH-sourceY)-(flippedTop+(1-cropV)*actual.realHeight))<1e-9,"flipped crop moves ray");
                }
                if(sx==1&&sy==1)Check(actual.realLeft==p.realLeft&&actual.realTop==p.realTop&&actual.realWidth==p.realWidth&&actual.realHeight==p.realHeight,"unscaled crop changed");
            }
        }
        std::cout<<"RESERVED source="<<fitted.width<<"x"<<fitted.height<<" display="<<w<<"x"<<h<<'\n';
    }
    afw_source_canvas::State bad;
    // Compact storage retains the SAME near-plane ray guarantee, angular
    // density, two-percent guard and scaled-submit contract as the reservation.
    for(unsigned w:{67u,2492u,3560u})for(double ipd:{.055,.06146,.075})for(double cant:{0.,.015}){
        std::array<std::array<double,16>,2> transforms{};
        for(unsigned eye=0;eye<2;++eye){const double a=eye?-cant:cant,c=std::cos(a),s=std::sin(a);
            transforms[eye]={c,0,s,eye?-ipd:ipd,0,1,0,0,-s,0,c,0,0,0,0,1};}
        afw_source_canvas::State allocation,fitted,legacy;
        Check(afw_source_canvas::ReserveCompact(w,w,{eyes[0],eyes[1]},transforms,allocation),"compact reservation rejected");
        Check(allocation.compact&&!allocation.ready,"early allocation incorrectly grants rendering readiness");
        Check(afw_source_canvas::Fit(allocation,{eyes[0],eyes[1]},transforms,fitted),"compact projection certification failed");
        Check(afw_source_canvas::Reserve(w,w,legacy),"legacy comparison allocation failed");
        for(unsigned eye=0;eye<2;++eye){const auto& p=fitted.eyes[eye];const auto& m=transforms[eye];
            const double dx=w/(eyes[eye].right-eyes[eye].left),dy=w/(eyes[eye].up-eyes[eye].down);
            Check(std::abs(p.width/(p.render.right-p.render.left)-dx)<1e-8,"compact angular density changed");
            Check(std::abs((eyes[eye].left-p.render.left)*dx-p.realLeft)<1e-8,"compact crop changed");
            const double guard=std::ceil(std::min(p.width,p.height)*.02)+.5;
            for(int ix=0;ix<=12;++ix)for(int iy=0;iy<=12;++iy)for(double z:{5./27.,.3,1.,10.,1e12}){
                double x=(eyes[1-eye].left+(eyes[1-eye].right-eyes[1-eye].left)*ix/12)*z;
                double y=(eyes[1-eye].down+(eyes[1-eye].up-eyes[1-eye].down)*iy/12)*z;
                double forward=-(m[8]*x-m[10]*z),tx=(m[0]*x-m[2]*z+m[3])/forward,ty=y/forward;
                double px=(tx-p.render.left)*dx,py=(p.render.up-ty)*dy;
                Check(px>=guard&&px<=p.width-guard&&py>=guard&&py<=p.height-guard,"compact plan loses protected ray");
                for(double scale:{.5,1.,std::sqrt(1.05),1.25}){
                    const uint32_t actualW=uint32_t(p.width*scale),actualH=uint32_t(p.height*scale);
                    const double ax=px*actualW/p.width,ay=py*actualH/p.height;
                    const double inset=std::ceil(std::min(actualW,actualH)*.02)+.5;
                    Check(ax>=inset&&ax<=actualW-inset&&ay>=inset&&ay<=actualH-inset,"scaled compact source loses guarded partner coverage");
                }
            }
            for(double scale:{.5,1.,std::sqrt(1.05),1.25}){Canvas actual;Fov display;
                Check(afw_source_canvas::ResolveSubmittedEye(fitted,eye,uint32_t(p.width*scale),uint32_t(p.height*scale),actual,display),"compact scaled game grid failed");
                Check(display.left<=eyes[eye].left+1e-12&&display.right>=eyes[eye].right-1e-12&&display.up>=eyes[eye].up-1e-12&&display.down<=eyes[eye].down+1e-12,"compact scaled crop clipped visible FOV");}
        }
        if(w>=2492&&ipd==.06146&&cant==0){
            Check(uint64_t(allocation.width)*allocation.height<uint64_t(legacy.width)*legacy.height,"measured headset has no allocation reduction");
            std::cout<<"COMPACT display="<<w<<" legacy="<<legacy.width<<"x"<<legacy.height<<" compact="<<allocation.width<<"x"<<allocation.height
                <<" sourcePixelsRemoved="<<1.-double(allocation.width)*allocation.height/(double(legacy.width)*legacy.height)<<" nearMetres="<<5./27.<<'\n';}
    }
    Check(!afw_source_canvas::ReserveCompact(0,3000,{eyes[0],eyes[1]},invalidTransforms,bad),"compact zero grid accepted");
    Check(!afw_source_canvas::ReserveCompact(8000,8000,{eyes[0],eyes[1]},invalidTransforms,bad),"compact unsupported allocation accepted");
    Check(bad.width==0&&!bad.ready,"rejected compact plan retains state");
    Check(!afw_source_canvas::Reserve(6000,3000,bad),"packed texture overflow accepted");
    Check(!afw_source_canvas::Reserve(0,3000,bad),"zero display accepted");
    // Exact crash geometry from 2026-09-28: 2492 display -> 3738x2692
    // recommendation; Skyrim's 1.05 pixel-count multiplier -> 3830x2758.
    afw_source_canvas::State crash;Check(afw_source_canvas::Reserve(2492,2492,crash),"crash setup failed");
    Check(crash.width==3738&&crash.height==2692,"crash recommendation changed");
    crash.ready=true;
    crash.eyes[0]={{-1.589832672,1.898469559,1.050345995,-1.427330175},3738,2692,176,102,2492,2492,1.620385};
    crash.eyes[1]={{-1.918896350,1.562379656,1.054597955,-1.433106761},3738,2692,1073,99,2492,2492,1.620385};
    Canvas submitted;Fov submittedFov;
    for(unsigned eye=0;eye<2;++eye){
        Check(afw_source_canvas::ResolveSubmittedEye(crash,eye,3830,2758,submitted,submittedFov),"live crash dimensions rejected");
        Check(submitted.width*2==7660&&submitted.height==2758,"live packed depth/MV grid mismatch");
        std::cout<<"CRASH-REGRESSION eye="<<eye<<" actual="<<submitted.width<<"x"<<submitted.height<<" crop="<<submitted.realLeft<<","<<submitted.realTop<<","<<submitted.realWidth<<","<<submitted.realHeight<<'\n';
    }
    Check(!afw_source_canvas::ResolveSubmittedEye(crash,2,3830,2758,submitted,submittedFov),"invalid eye accepted");
    Check(!afw_source_canvas::ResolveSubmittedEye(crash,0,0,2758,submitted,submittedFov),"zero actual width accepted");
    Check(!afw_source_canvas::ResolveSubmittedEye(crash,0,9000,2758,submitted,submittedFov),"oversized packed actual width accepted");
    crash.ready=false;
    Check(!afw_source_canvas::ResolveSubmittedEye(crash,0,3830,2758,submitted,submittedFov),"uninitialized projection accepted");
    Check(submitted.width==0&&submittedFov.left==0,"failed mapping retains stale output");
    std::cout<<"PASS checks="<<checks<<" deployed=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
