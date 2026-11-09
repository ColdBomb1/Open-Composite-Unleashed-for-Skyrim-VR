#pragma once
#include "../OpenOVR/Compositor/TemporalFrameAlignment.h"
static void TemporalFrameAlignmentTests() {
    using namespace temporal_alignment;
    using namespace temporal_projection;
    auto frame=[](unsigned n,const Frame* previous) {
        Frame f;f.width=f.height=2151;f.generation=1;
        const double angle=n*.004,c=cos(angle),s=sin(angle);
        Matrix v{};v[0]=v[10]=c;v[2]=-s;v[8]=s;v[5]=v[15]=1;
        f.jitter={float((int(n%7)-3)/7.)/f.width,float((int(n%5)-2)/5.)/f.height};
        Matrix p{};p[0]=.86;p[5]=.87;p[2]=.15+2*f.jitter.x;p[6]=-.07-2*f.jitter.y;
        p[10]=100./99;p[11]=-100./99;p[14]=1;
        const auto vp=Multiply(p,v);
        for(unsigned r=0;r<4;++r)for(unsigned k=0;k<4;++k){f.view[k*4+r]=float(v[r*4+k]);f.currentVP[k*4+r]=float(vp[r*4+k]);}
        f.origin={float(1000.+n*.2),-200,10};f.orientation={0,float(sin(angle*.5)),0,float(cos(angle*.5))};
        f.previousVP=previous?previous->currentVP:f.currentVP;f.previousOrigin=previous?previous->origin:f.origin;
        return f;
    };
    Monitor monitor;Frame previous{};double maxJitter=0;
    for(unsigned n=0;n<80;++n) {
        const auto f=frame(n,n?&previous:nullptr);const auto r=monitor.Observe(f,true,n==0);
        Require(r.valid&&r.compared==(n!=0),"Alignment failed valid continuity");
        if(n){Require(r.previousVPError==0&&r.previousOriginError==0,"Alignment falsely rejected coherent history");
            Require(r.jitterCompared&&r.jitterErrorPixels<.001,"Alignment falsely rejected jittered rotation");
            Require(std::abs(r.engineRotationDegrees-r.submittedRotationDegrees)<.005,"Alignment rotation comparison failed");
            maxJitter=std::max(maxJitter,r.jitterErrorPixels);}
        previous=f;
    }
    const auto seed=frame(80,&previous),next=frame(81,&seed);
    auto check=[&](Frame changed){Monitor m;m.Observe(seed,true,true);return m.Observe(changed,true,false);};
    auto stale=next;stale.previousVP=previous.currentVP;
    Require(check(stale).previousVPError>1e-4,"Alignment missed stale previous matrix");
    stale=next;stale.previousOrigin[0]-=1;
    Require(check(stale).previousOriginError>.9,"Alignment missed stale origin");
    stale=next;stale.jitter.x+=.25f/stale.width;
    Require(check(stale).jitterErrorPixels>.24,"Alignment missed phase-mismatched jitter");
    stale=next;for(auto& x:stale.orientation)x=-x;
    Require(std::abs(check(stale).engineRotationDegrees-check(stale).submittedRotationDegrees)<.005,"Quaternion sign changed angular step");
    stale=next;stale.generation=2;Require(!check(stale).compared,"Alignment crossed generation");
    stale=next;++stale.width;Require(!check(stale).compared,"Alignment crossed resize");
    Monitor failed;failed.Observe(seed,true,true);Require(!failed.Observe(next,false,false).valid,"Failed dispatch retained witness");
    Require(!failed.Observe(next,true,false).compared,"Alignment crossed failed dispatch");
    Monitor reset;reset.Observe(seed,true,true);Require(!reset.Observe(next,true,true).compared,"Alignment crossed reset");
    stale=next;stale.currentVP[0]=std::numeric_limits<float>::quiet_NaN();Require(!check(stale).valid,"Alignment accepted NaN");
    std::cout<<"Frame alignment: coherent rotation/jitter and stale-matrix/origin/phase controls passed; max jitter residual px="<<maxJitter<<'\n';
}
