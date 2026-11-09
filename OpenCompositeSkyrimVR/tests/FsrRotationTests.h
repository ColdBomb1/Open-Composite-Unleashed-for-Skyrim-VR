#pragma once
static void FsrZeroMaskTests(ID3D11Device* dev,ID3D11DeviceContext* ctx,bool audit=false) {
    constexpr unsigned w=128,h=80,ow=224,oh=144;
    std::vector<uint8_t> rgba(w*h*4),mask(w*h);std::vector<uint32_t> mv(w*h);std::vector<float> z(w*h);
    auto color=Texture(dev,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr,0);
    auto depth=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,nullptr,0);
    auto motion=Texture(dev,w,h,DXGI_FORMAT_R16G16_FLOAT,mv.data(),w*4);
    auto zero=Texture(dev,w,h,DXGI_FORMAT_R8_UNORM,mask.data(),w);
    auto staging=[&]{D3D11_TEXTURE2D_DESC d{};d.Width=ow;d.Height=oh;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> t;Check(dev->CreateTexture2D(&d,nullptr,&t));return t;};
    auto left=staging(),right=staging();Fsr3Upscaler up;Require(up.Initialize(dev),"zero mask provider init");
    const unsigned frames=audit?160:24;
    for(unsigned frame=0;frame<frames;++frame) {
        float jx,jy;Fsr3Upscaler::GetJitterOffset(&jx,&jy,frame,Fsr3Upscaler::GetJitterPhaseCount(w,ow));
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){const auto i=y*w+x;
            const bool foreground=x>frame+15&&x<frame+35;
            rgba[i*4]=uint8_t(128+100*sin((x-jx)*.7+(y-jy)*.3+frame*.02));
            rgba[i*4+1]=foreground?220:40;rgba[i*4+2]=foreground?20:150;rgba[i*4+3]=255;z[i]=foreground?.4f:.9f;}
        ctx->UpdateSubresource(color.Get(),0,nullptr,rgba.data(),w*4,0);ctx->UpdateSubresource(depth.Get(),0,nullptr,z.data(),w*4,0);
        if(audit){
            mv.assign(w*h,uint32_t(MotionHalf(.001f*(frame+1)))|(uint32_t(MotionHalf(-.0005f*(frame+1)))<<16));
            ctx->UpdateSubresource(motion.Get(),0,nullptr,mv.data(),w*4,0);
        }
        Fsr3Upscaler::DispatchParams p{};p.color=color.Get();p.depth=depth.Get();p.motionVectors=motion.Get();
        p.renderWidth=w;p.renderHeight=h;p.outputWidth=ow;p.outputHeight=oh;p.jitterX=jx;p.jitterY=jy;
        p.cameraNear=1;p.cameraFar=100;p.cameraFovY=1.7f;p.viewToMeters=1;p.deltaTimeMs=1000.f/90;
        p.motionAudit=audit;p.auditRawMotion=motion.Get();p.auditRawRegion={0,0,0,w,h,1};
        p.auditMetadata.normalized=true;
        for(unsigned first=0;first<2;++first){const unsigned eye=first^(frame&1);p.reactiveMask=eye?nullptr:zero.Get();
            Require(up.Dispatch(eye,ctx,p),"zero/absent mask dispatch");Require(fsrTestRecorder.reset==(frame==0),"zero/absent mask reset history");}
        ctx->CopyResource(left.Get(),up.GetOutputDX11(0));ctx->CopyResource(right.Get(),up.GetOutputDX11(1));
        D3D11_MAPPED_SUBRESOURCE l{},r{};Check(ctx->Map(left.Get(),0,D3D11_MAP_READ,0,&l));Check(ctx->Map(right.Get(),0,D3D11_MAP_READ,0,&r));
        bool equal=true;for(unsigned y=0;y<oh;++y)for(unsigned x=0;x<ow;++x)
            equal&=memcmp(static_cast<const uint8_t*>(l.pData)+y*l.RowPitch+x*4,static_cast<const uint8_t*>(r.pData)+y*r.RowPitch+x*4,3)==0;
        ctx->Unmap(left.Get(),0);ctx->Unmap(right.Get(),0);Require(equal,"absent reactive mask differs from zero mask");
    }
    up.Shutdown();std::cout<<"FSR zero/absent reactive mask: exact RGB equality over "<<frames<<" stereo frames and both eye orders\n";
}
// Real provider experiment. Analytic plane, exact camera motion, no game capture.
// Compare identical input streams; do not confuse screen motion with flicker.
static void FsrRotationTests(ID3D11Device* dev,ID3D11DeviceContext* ctx,bool sdkJitter=false,bool legacyColor=false,bool rejectionTest=false) {
    const unsigned w=rejectionTest?640:320,h=rejectionTest?640:180;
    const unsigned ow=rejectionTest?1084:544,oh=rejectionTest?1084:306,frames=rejectionTest?64:48;
    constexpr double focal=.87,plane=20,nearZ=.18564,farZ=5060;
    const double a=farZ/(farZ-nearZ),b=-nearZ*a;
    struct Point {double x,y,z;};
    auto world=[&](double u,double v,double angle,double translation){
        const double x=(2*u-1-.15)/focal,y=(1-2*v)/focal;
        const double dx=cos(angle)*x+sin(angle),dz=-sin(angle)*x+cos(angle);
        return Point{translation+dx*plane/dz,y*plane/dz,plane/dz};
    };
    auto project=[&](double x,double y,double angle,double translation){
        const double dx=x-translation,z=sin(angle)*dx+cos(angle)*plane;
        return Point{(focal*(cos(angle)*dx-sin(angle)*plane)/z+.15+1)*.5,
            (1-focal*y/z)*.5,z};
    };
    auto signal=[&](double x,double y){
        // Keep the render-pixel spatial frequencies comparable when increasing resolution.
        if(rejectionTest){x*=2;y*=2;}
        return 127.5+44*sin(x*13.1+y*3.4)+32*sin(y*11.7-x*2.3)+24*sin(x*.9+y*.7);
    };
    std::vector<uint8_t> rgba(w*h*4);std::vector<float> z(w*h);std::vector<uint32_t> mv(w*h);
    auto color=Texture(dev,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr,0);
    auto depth=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,nullptr,0);
    auto motion=Texture(dev,w,h,DXGI_FORMAT_R16G16_FLOAT,nullptr,0);
    D3D11_TEXTURE2D_DESC staging{};staging.Width=ow;staging.Height=oh;
    staging.MipLevels=staging.ArraySize=staging.SampleDesc.Count=1;
    staging.Format=DXGI_FORMAT_R8G8B8A8_UNORM;staging.Usage=D3D11_USAGE_STAGING;staging.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> read;Check(dev->CreateTexture2D(&staging,nullptr,&read));
    struct Case {const char* name;float velocity,shading,accumulation,minimum;};
    std::vector<Case> cases;
    if(rejectionTest)cases={{"default",1,1,.333f,-.333f},{"velocity0",0,1,.333f,-.333f},
        {"shading0",1,0,.333f,-.333f},{"accumulation1",1,1,1,-.333f},
        {"minimum0",1,1,.333f,0}};
    else for(float factor:{1.f,.5f,.1f,.05f,.02f,0.f})cases.push_back({"velocity",factor,1,.333f,-.333f});
    const auto savedConfig=oovr_global_configuration;
    for(unsigned movement=0;movement<4;++movement)for(const auto& trial:cases) {
        const float factor=trial.velocity;
        if((sdkJitter||legacyColor)&&factor!=1.f)continue;
        oovr_global_configuration.fsrVelocityFactor=factor;
        oovr_global_configuration.fsrShadingChangeScale=trial.shading;
        oovr_global_configuration.fsrAccumulation=trial.accumulation;
        oovr_global_configuration.fsrMinDisocclusion=trial.minimum;
        Fsr3Upscaler up;Require(up.Initialize(dev),"rotation FSR init");
        double squaredError=0,temporalError=0,meanError=0;uint64_t samples=0;
        std::vector<double> previousError(64);double previousAngle=0,previousTranslation=0;
        float previousJitterX=0,previousJitterY=0;
        for(unsigned frame=0;frame<frames;++frame) {
            // Up to 1.57 degrees/frame, matching the completed headset run's range.
            // Translation matches rotation's central optical flow at the plane depth.
            const double sweep=rejectionTest?.11*sin(frame*.25):frame*.004;
            const double angle=movement==1?sweep:movement==3?.003*sin(frame*.19):0;
            const double translation=movement==2?(rejectionTest?plane*tan(sweep):frame*.10):0;
            float jx,jy;Fsr3Upscaler::GetJitterOffset(&jx,&jy,frame,Fsr3Upscaler::GetJitterPhaseCount(w,ow));
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
                const size_t i=y*w+x;const double u=(x+.5-jx)/w,v=(y+.5-jy)/h;
                const auto point=world(u,v,angle,translation);
                const auto old=project(point.x,point.y,previousAngle,previousTranslation);
                const auto value=uint8_t(std::clamp(std::lround(signal(point.x,point.y)),0l,255l));
                rgba[i*4]=rgba[i*4+1]=rgba[i*4+2]=value;rgba[i*4+3]=255;
                z[i]=float(a+b/point.z);
                const double jitterX=sdkJitter?(previousJitterX-jx)/w:0;
                const double jitterY=sdkJitter?(previousJitterY-jy)/h:0;
                mv[i]=uint32_t(MotionHalf(float(old.x-u+jitterX)))|(uint32_t(MotionHalf(float(old.y-v+jitterY)))<<16);
            }
            ctx->UpdateSubresource(color.Get(),0,nullptr,rgba.data(),w*4,0);
            ctx->UpdateSubresource(depth.Get(),0,nullptr,z.data(),w*4,0);
            ctx->UpdateSubresource(motion.Get(),0,nullptr,mv.data(),w*4,0);
            Fsr3Upscaler::DispatchParams p{};p.color=color.Get();p.depth=depth.Get();p.motionVectors=motion.Get();
            p.renderWidth=w;p.renderHeight=h;p.outputWidth=ow;p.outputHeight=oh;p.jitterX=jx;p.jitterY=jy;
            p.deltaTimeMs=1000.f/90;p.cameraNear=nearZ;p.cameraFar=farZ;p.cameraFovY=2*atan(1/focal);p.viewToMeters=1;
            p.jitterCancellation=sdkJitter;
            p.colorSRGB=!legacyColor;p.highDynamicRange=legacyColor;
            Require(up.Dispatch(0,ctx,p),"rotation FSR dispatch");
            Require(fsrTestRecorder.reset==(frame==0),"camera motion reset FSR history");
            Require(bool(fsrTestRecorder.contextFlags&4)==sdkJitter,"Wrong motion jitter contract");
            ctx->CopyResource(read.Get(),up.GetOutputDX11(0));D3D11_MAPPED_SUBRESOURCE map{};
            Check(ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&map));
            auto pixel=[&](int x,int y){return double(static_cast<const uint8_t*>(map.pData)[y*map.RowPitch+x*4]);};
            for(unsigned i=0;i<64;++i) {
                const double wx=-8.+(i%8)*2.,wy=-7.+(i/8)*2.;
                const auto screen=project(wx,wy,angle,translation);
                const double px=screen.x*ow-.5,py=screen.y*oh-.5;const int ix=int(floor(px)),iy=int(floor(py));
                Require(ix>=1&&ix+1<int(ow)-1&&iy>=1&&iy+1<int(oh)-1,"rotation sample escaped screen");
                const double fx=px-ix,fy=py-iy;
                const double value=(pixel(ix,iy)*(1-fx)+pixel(ix+1,iy)*fx)*(1-fy)+(pixel(ix,iy+1)*(1-fx)+pixel(ix+1,iy+1)*fx)*fy;
                // Use the same bilinear footprint on analytic output centers;
                // otherwise moving between output pixels biases this metric.
                auto expected=[&](int x,int y){auto q=world((x+.5)/ow,(y+.5)/oh,angle,translation);return signal(q.x,q.y);};
                const double truth=(expected(ix,iy)*(1-fx)+expected(ix+1,iy)*fx)*(1-fy)+(expected(ix,iy+1)*(1-fx)+expected(ix+1,iy+1)*fx)*fy;
                const double error=value-truth;
                if(frame>=16){squaredError+=error*error;temporalError+=pow(error-previousError[i],2);meanError+=error;++samples;}
                previousError[i]=error;
            }
            ctx->Unmap(read.Get(),0);previousAngle=angle;previousTranslation=translation;
            previousJitterX=jx;previousJitterY=jy;
        }
        up.Shutdown();
        std::cout<<"FSR_CAMERA scene="<<(movement==0?"stationary":movement==1?"rotation":movement==2?"translation":"micro_rotation")
            <<" velocityFactor="<<factor<<" sdkJitter="<<sdkJitter<<" legacyColor="<<legacyColor
            <<" rejectionTest="<<rejectionTest<<" trial="<<trial.name
            <<" MSE="<<squaredError/samples<<" frameDifferenceMSE="<<temporalError/samples<<" bias="<<meanError/samples<<'\n';
    }
    oovr_global_configuration=savedConfig;
}
