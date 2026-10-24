// An analytic visibility-change probe, not a Skyrim quality oracle. Included
// after the real-SDK test helpers. Every color/depth/MV sample shares one surface.
static void DisocclusionProbe(ID3D11Device* dev,ID3D11DeviceContext* ctx,const char* prefix)
{
    constexpr unsigned w=742,h=418,ow=1280,oh=720;
    oovr_global_configuration.quality=1;oovr_global_configuration.model=11;
    DlssUpscaler nv;Require(nv.Initialize(dev),"Disocclusion DLSS init");
    auto edge=[](double y,int frame){return 900.-6.*frame+.05*(y-360.);};
    auto signal=[&](double x,double y,int frame){
        const bool front=x<edge(y,frame);const double u=x+frame*(front?6.:3.);
        return front?65.+18.*std::sin(u*.09)+12.*std::cos(y*.07):175.+25.*std::sin(u*.07)+15.*std::cos(y*.11);
    };
    auto code=[](double x){return uint8_t(std::clamp(std::lround(x),0l,255l));};
    std::vector<uint8_t> pixels(size_t(w)*h*4),truth(size_t(ow)*oh*4,255);
    std::vector<float> depths(size_t(w)*h),reversedDepths(size_t(w)*h);std::vector<uint32_t> vectors(size_t(w)*h);
    auto color=Texture(dev,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr,0);
    auto depth=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,nullptr,0);
    auto reversedDepth=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,nullptr,0);
    auto motion=Texture(dev,w,h,DXGI_FORMAT_R16G16_FLOAT,nullptr,0);
    std::ofstream csv(std::filesystem::u8path(std::string(prefix)+".csv"));Require(csv.good(),"Probe CSV");
    csv<<"frame,variant,newly_visible_r_mae,wake_r_mae,persistent_r_mae\n";
    double totals[4][3]{};
    for(int frame=0;frame<72;++frame) {
        float jx=0,jy=0;DlssUpscaler::GetJitterOffset(&jx,&jy,frame,DlssUpscaler::GetJitterPhaseCount(w,ow));
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
            const double px=(x+.5-jx)*ow/w,py=(y+.5-jy)*oh/h;const bool front=px<edge(py,frame);
            const size_t n=size_t(y)*w+x;const auto c=code(signal(px,py,frame));
            pixels[n*4]=pixels[n*4+1]=pixels[n*4+2]=c;pixels[n*4+3]=255;
            const double z=front?1300.:2400.;depths[n]=float(350000./(350000.-13.)-350000.*13./((350000.-13.)*z));
            reversedDepths[n]=1.f-depths[n];
            vectors[n]=MotionHalf(float((front?6.:3.)/ow)); // RG16: y is zero, unjittered current->previous.
        }
        for(unsigned y=0;y<oh;++y)for(unsigned x=0;x<ow;++x){
            double s=0;for(unsigned sy=0;sy<4;++sy)for(unsigned sx=0;sx<4;++sx)s+=signal(x+(sx+.5)/4.,y+(sy+.5)/4.,frame);
            const size_t n=(size_t(y)*ow+x)*4;truth[n]=truth[n+1]=truth[n+2]=code(s/16.);
        }
        ctx->UpdateSubresource(color.Get(),0,nullptr,pixels.data(),w*4,0);
        ctx->UpdateSubresource(depth.Get(),0,nullptr,depths.data(),w*4,0);
        ctx->UpdateSubresource(reversedDepth.Get(),0,nullptr,reversedDepths.data(),w*4,0);
        ctx->UpdateSubresource(motion.Get(),0,nullptr,vectors.data(),w*4,0);
        for(int variant=0;variant<4;++variant){
            DlssUpscaler::DispatchParams p{};p.color=color.Get();p.depth=variant==3?reversedDepth.Get():depth.Get();p.motionVectors=motion.Get();p.depthInverted=variant==3;
            p.renderWidth=w;p.renderHeight=h;p.outputWidth=ow;p.outputHeight=oh;p.cameraNear=13;p.cameraFar=350000;
            p.jitterX=jx;p.jitterY=jy;p.mvScaleX=(variant==2?-1.f:1.f)*w;p.mvScaleY=h;p.deltaTimeMs=13.889f;p.reset=variant==1;
            Require(nv.Dispatch(variant,ctx,p),"Disocclusion dispatch");auto output=Readback(dev,ctx,nv.GetOutputDX11(variant));
            double error[3]{},count[3]{};
            for(unsigned y=32;y<oh-32;++y)for(unsigned x=32;x<ow-32;++x){
                const double distance=x+.5-edge(y+.5,frame);int band=-1;
                if(distance>1.&&distance<2.5)band=0; // Visible now, covered by foreground in preceding frame.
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
    }
    for(int variant=0;variant<4;++variant)std::cout<<"Disocclusion variant="<<variant<<" newly_visible="<<totals[variant][0]<<" wake="<<totals[variant][1]<<" persistent="<<totals[variant][2]<<" 8-bit R codes\n";
    Require(totals[0][2]<totals[2][2],"Correct motion did not beat reversed motion on known persistent signal");
    std::cout<<"Disocclusion probe complete: 0=history, 1=reset, 2=reversed motion, 3=equivalent reverse-Z; no zero-ghosting claim\n";
}
