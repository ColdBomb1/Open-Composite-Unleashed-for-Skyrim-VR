// An analytic visibility-change probe, not a Skyrim quality oracle. Included
// after the real-SDK test helpers. Every color/depth/MV sample shares one surface.
#include "TemporalRectificationProbe.h"
#include "DirectDlssProbe.h"
static void DisocclusionProbe(ID3D11Device* dev,ID3D11DeviceContext* ctx,const char* prefix,bool linearHDR=false,bool brightForeground=false,bool highMotion=false,int scene=0,bool directSDK=false,bool useFSR=false,float jitterScale=1.f,bool dilateLowMotion=false)
{
    constexpr unsigned w=742,h=418,ow=1280,oh=720;
    Require(!useFSR||(!linearHDR&&!highMotion&&!directSDK),"Unsupported FSR probe combination");
    Require(!directSDK||(!linearHDR&&!highMotion),"Direct probe requires LDR and low-resolution motion");
    Require(!highMotion||scene==0,"Oracle high-resolution motion supports the base scene only");
    Require(!dilateLowMotion||!highMotion,"Cannot apply low-resolution dilation to high-resolution vectors");
    Require(std::isfinite(jitterScale)&&jitterScale>0&&jitterScale<=1,"Invalid jitter-scale experiment");
    std::cout<<"Probe provider="<<(useFSR?"FSR":"DLSS K")<<" scene="<<scene
        <<" bright="<<brightForeground<<" linearHDR="<<linearHDR<<" highMV="<<highMotion<<" jitterScale="<<jitterScale
        <<" dilateLow5="<<dilateLowMotion<<"\n";
    oovr_global_configuration.quality=1;oovr_global_configuration.model=11;
    oovr_global_configuration.outputResolutionMotion=highMotion;
    DlssUpscaler nv;Fsr3Upscaler amd;
    if(useFSR)Require(amd.Initialize(dev),"Disocclusion FSR init");else Require(nv.Initialize(dev),"Disocclusion DLSS init");
    DirectDlssProbe direct;if(directSDK)direct.Create(dev,ctx,w,h,ow,oh);
    const bool mirror=scene==1,stationary=scene==2||scene==5,detail=scene==3,thin=scene==4||scene==5;
    const double speed=stationary?0.:1.,fx=detail?2.1:.09,bx=detail?1.7:.07,fy=detail?1.3:.07,by=detail?1.9:.11;
    auto canonical=[&](double x){return mirror?ow-x:x;};
    auto edge=[&](double y,int frame){return 900.-6.*frame*speed+.05*(y-360.);};
    auto foreground=[&](double x,double y,int frame){const double d=canonical(x)-edge(y,frame);
        return d<0||(thin&&d>0&&d<140.&&std::fmod(d,3.1)<1.25);};
    auto signal=[&](double x,double y,int frame){
        const bool front=foreground(x,y,frame);x=canonical(x);const double u=x+frame*speed*(front?6.:3.);
        const double value=front?65.+18.*std::sin(u*fx)+12.*std::cos(y*fy):175.+25.*std::sin(u*bx)+15.*std::cos(y*by);
        return brightForeground?255.-value:value;
    };
    auto code=[](double x){return uint8_t(std::clamp(std::lround(x),0l,255l));};
    std::vector<uint8_t> pixels(size_t(w)*h*4),truth(size_t(ow)*oh*4,255);
    std::vector<float> viewDepth(size_t(w)*h),previousViewDepth,motionPixels(size_t(w)*h);float pjx=0,pjy=0;
    std::vector<float> depths(size_t(w)*h),reversedDepths(size_t(w)*h);std::vector<uint32_t> vectors(highMotion?size_t(ow)*oh:size_t(w)*h);
    auto color=Texture(dev,w,h,linearHDR?DXGI_FORMAT_R16G16B16A16_FLOAT:DXGI_FORMAT_R8G8B8A8_UNORM,nullptr,0);
    auto depth=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,nullptr,0);
    auto reversedDepth=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,nullptr,0);
    auto motion=Texture(dev,highMotion?ow:w,highMotion?oh:h,DXGI_FORMAT_R16G16_FLOAT,nullptr,0);
    std::ofstream csv(std::filesystem::u8path(std::string(prefix)+".csv"));Require(csv.good(),"Probe CSV");
    csv<<"frame,variant,newly_visible_r_mae,wake_r_mae,persistent_r_mae\n";
    const int variants=directSDK?6:5;double totals[6][3]{};uint64_t directDifferences=0;uint64_t selectedTotal=0,changedTotal=0,measuredChanges=0,worseChanges=0;double changedErrorBefore=0,changedErrorAfter=0;
    for(int frame=0;frame<72;++frame) {
        float jx=0,jy=0;DlssUpscaler::GetJitterOffset(&jx,&jy,frame,DlssUpscaler::GetJitterPhaseCount(w,ow));
        jx*=jitterScale;jy*=jitterScale;
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
            const double px=(x+.5-jx)*ow/w,py=(y+.5-jy)*oh/h;const bool front=foreground(px,py,frame);
            const size_t n=size_t(y)*w+x;const auto c=code(signal(px,py,frame));
            pixels[n*4]=pixels[n*4+1]=pixels[n*4+2]=c;pixels[n*4+3]=255;
            const double z=front?1300.:2400.;viewDepth[n]=float(z);motionPixels[n]=float((mirror?-1.:1.)*speed*(front?6.:3.));depths[n]=float(350000./(350000.-13.)-350000.*13./((350000.-13.)*z));
            reversedDepths[n]=1.f-depths[n];
            if(!highMotion)vectors[n]=MotionHalf(motionPixels[n]/ow); // RG16: y is zero, unjittered current->previous.
        }
        if(dilateLowMotion){
            // Isolate the former application's low-resolution 5x5 pass. Depth
            // stays standard and unchanged; DLSS still declares MVLowRes.
            const auto undilated=vectors;
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
                float best=1.f;size_t chosen=size_t(y)*w+x;
                for(int dy=-2;dy<=2;++dy)for(int dx=-2;dx<=2;++dx){
                    const auto xx=std::clamp(int(x)+dx,0,int(w)-1),yy=std::clamp(int(y)+dy,0,int(h)-1);
                    const size_t n=size_t(yy)*w+xx;
                    if(depths[n]<best){best=depths[n];chosen=n;}
                }
                vectors[size_t(y)*w+x]=undilated[chosen];
            }
        }
        if(highMotion)for(unsigned y=0;y<oh;++y)for(unsigned x=0;x<ow;++x){
            // Exact output-grid geometry, nearest-depth dilation over 3x3 output
            // samples. This is an oracle, not information available from Skyrim's
            // low-resolution capture. Both grid and color carry the same jitter.
            const double px=x+.5-jx*ow/w,py=y+.5-jy*oh/h;
            const bool front=px-1.<edge(py+1.,frame);
            vectors[size_t(y)*ow+x]=MotionHalf(float((front?6.:3.)/ow));
        }
        // Analytically average the same 4x4 sample pattern on uniform-surface
        // pixels; only pixels crossed by the edge need sixteen signal calls.
        auto factor=[](double frequency){return (std::cos(frequency*.125)+std::cos(frequency*.375))*.5;};
        std::array<double,ow> sxFront{},sxBack{};std::array<double,oh> cyFront{},cyBack{};
        for(unsigned x=0;x<ow;++x){sxFront[x]=18.*std::sin((canonical(x+.5)+frame*speed*6.)*fx)*factor(fx);sxBack[x]=25.*std::sin((canonical(x+.5)+frame*speed*3.)*bx)*factor(bx);}
        for(unsigned y=0;y<oh;++y){cyFront[y]=12.*std::cos((y+.5)*fy)*factor(fy);cyBack[y]=15.*std::cos((y+.5)*by)*factor(by);}
        for(unsigned y=0;y<oh;++y)for(unsigned x=0;x<ow;++x){
            const double distance=canonical(x+.5)-edge(y+.5,frame);double s=0;
            if(std::abs(distance)<1.||(thin&&distance>0&&distance<141.)){for(unsigned sy=0;sy<4;++sy)for(unsigned sx=0;sx<4;++sx)s+=signal(x+(sx+.5)/4.,y+(sy+.5)/4.,frame);s/=16.;}
            else {s=distance<0?65.+sxFront[x]+cyFront[y]:175.+sxBack[x]+cyBack[y];if(brightForeground)s=255.-s;}
            const size_t n=(size_t(y)*ow+x)*4;truth[n]=truth[n+1]=truth[n+2]=code(s);
        }
        if(linearHDR){auto linear=ProbeLinearPixels(pixels);ctx->UpdateSubresource(color.Get(),0,nullptr,linear.data(),w*8,0);}
        else ctx->UpdateSubresource(color.Get(),0,nullptr,pixels.data(),w*4,0);
        ctx->UpdateSubresource(depth.Get(),0,nullptr,depths.data(),w*4,0);
        ctx->UpdateSubresource(reversedDepth.Get(),0,nullptr,reversedDepths.data(),w*4,0);
        ctx->UpdateSubresource(motion.Get(),0,nullptr,vectors.data(),(highMotion?ow:w)*4,0);
        std::vector<uint8_t> normalOutput;
        for(int variant=0;variant<variants;++variant){
            DlssUpscaler::DispatchParams p{};p.color=color.Get();p.depth=variant==3?reversedDepth.Get():depth.Get();p.motionVectors=motion.Get();p.depthInverted=variant==3;
            p.highDynamicRange=linearHDR;
            p.renderWidth=w;p.renderHeight=h;p.outputWidth=ow;p.outputHeight=oh;p.cameraNear=13;p.cameraFar=350000;
            p.jitterX=jx;p.jitterY=jy;p.mvScaleX=(variant==2?-1.f:1.f)*(highMotion?ow:w);p.mvScaleY=highMotion?oh:h;p.deltaTimeMs=13.889f;p.reset=variant==1;
            std::vector<uint8_t> output;
            if(variant<4){
                if(useFSR){
                    Fsr3Upscaler::DispatchParams fp{};fp.color=color.Get();fp.depth=p.depth;fp.motionVectors=motion.Get();
                    fp.renderWidth=w;fp.renderHeight=h;fp.outputWidth=ow;fp.outputHeight=oh;
                    fp.cameraNear=13;fp.cameraFar=350000;fp.cameraFovY=1.3f;fp.viewToMeters=.01428f;
                    fp.jitterX=jx;fp.jitterY=jy;fp.deltaTimeMs=13.889f;fp.reset=variant==1;
                    fp.mvScale=variant==2?-1.f:1.f;fp.depthInverted=variant==3;
                    Require(variant<2?amd.Dispatch(variant,ctx,fp):amd.DispatchWarp(variant-2,ctx,fp),"Disocclusion FSR dispatch");
                    output=Readback(dev,ctx,variant<2?amd.GetOutputDX11(variant):amd.GetWarpOutputDX11(variant-2));
                }else {Require(nv.Dispatch(variant,ctx,p),"Disocclusion dispatch");output=linearHDR?ProbeReadbackSRGB(dev,ctx,nv.GetOutputDX11(variant)):Readback(dev,ctx,nv.GetOutputDX11(variant));}
                if(variant==0)normalOutput=output;
            }
            else if(variant==4) {uint64_t selected=0,changed=0;output=ProbeRectify(normalOutput,pixels,viewDepth,previousViewDepth,motionPixels,w,h,ow,oh,jx,jy,pjx,pjy,selected,changed);selectedTotal+=selected;changedTotal+=changed;}
            else {output=Readback(dev,ctx,direct.Evaluate(ctx,color.Get(),depth.Get(),motion.Get(),w,h,jx,jy,frame==0));
                for(size_t n=0;n<output.size();++n)directDifferences+=output[n]!=normalOutput[n];}
            if(variant==4&&frame>=16)for(size_t n=0;n<output.size();n+=4)if(output[n]!=normalOutput[n]){
                const auto before=std::abs(int(normalOutput[n])-int(truth[n])),after=std::abs(int(output[n])-int(truth[n]));
                ++measuredChanges;worseChanges+=after>before;changedErrorBefore+=before;changedErrorAfter+=after;
            }
            double error[3]{},count[3]{};
            for(unsigned y=32;y<oh-32;++y)for(unsigned x=32;x<ow-32;++x){
                const double distance=canonical(x+.5)-edge(y+.5,frame);int band=-1;
                // Wall-only moving scenes: band 0 was hidden in the previous frame.
                // Thin/static scenes reuse these spatial bands; they are not a
                // claim that every measured sample has become newly visible.
                if(distance>1.&&distance<2.5)band=0;
                else if(distance>=3.&&distance<16.)band=1;
                else if(distance>32.&&distance<200.)band=2;
                if(band<0)continue;const size_t n=(size_t(y)*ow+x)*4;
                error[band]+=std::abs(int(output[n])-int(truth[n]));++count[band];
            }
            csv<<frame<<','<<variant;
            for(int band=0;band<3;++band){Require(count[band]>0,"Empty probe band");const double mae=error[band]/count[band];csv<<','<<mae;if(frame>=16)totals[variant][band]+=mae/56.;}
            csv<<'\n';
            if(frame==40)WriteAFW(std::string(prefix)+"-variant"+std::to_string(variant)+".afwtex",ow,oh,output);
        }
        if(frame==40)WriteAFW(std::string(prefix)+"-truth.afwtex",ow,oh,truth);
        previousViewDepth=viewDepth;pjx=jx;pjy=jy;
    }
    for(int variant=0;variant<variants;++variant)std::cout<<"Disocclusion variant="<<variant<<" newly_visible="<<totals[variant][0]<<" wake="<<totals[variant][1]<<" persistent="<<totals[variant][2]<<" 8-bit R codes\n";
    std::cout<<"Rectification selected="<<selectedTotal<<" changed="<<changedTotal<<" pixels across 72 frames\n";
    if(measuredChanges)std::cout<<"Rectification changed-pixel R MAE before="<<changedErrorBefore/measuredChanges<<" after="<<changedErrorAfter/measuredChanges<<" worsened="<<worseChanges<<" of "<<measuredChanges<<" (frames 16..71)\n";
    if(directSDK)std::cout<<"Direct SDK versus wrapper differing bytes="<<directDifferences<<" across 72 frames\n";
    if(stationary&&!thin)Require(changedTotal==0,"Rectifier modified a stationary scene");
    else if(!stationary)Require(totals[0][2]<totals[2][2],"Correct motion did not beat reversed motion on known persistent signal");
    std::cout<<"Disocclusion probe complete: 0=history, 1=reset, 2=reversed motion, 3=equivalent reverse-Z, 4=CPU rectification, 5=direct SDK when requested; no zero-ghosting claim\n";
}
