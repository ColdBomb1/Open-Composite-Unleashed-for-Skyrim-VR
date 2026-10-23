// GPU coverage tests on independently generated analytic scenes. These are not
// captured Skyrim pixels, and are not a claim that overscan fixes occlusion.
void SyntheticFinishedEyeCanvas(ID3D11Device* dev,ID3D11DeviceContext* ctx,const std::string& code) {
    using namespace afw_finished_eye;
    const unsigned w=67,h=59;
    const Fov fovs[]={{-1.4,.9,.95,-1.3},{-.92,1.4,.97,-1.34}};
    for(unsigned eye=0;eye<2;++eye) {
        const double translation=eye?-.17:.17;
        const std::array<double,16> partnerToReal{1,0,0,translation,0,1,0,0,0,0,1,0,0,0,0,1};
        std::array<std::array<double,16>,2> transforms{};
        transforms[eye]=partnerToReal;transforms[1-eye]=partnerToReal;transforms[1-eye][3]=-translation;
        std::array<Canvas,2> plans;Check(PlanPair({fovs[0],fovs[1]},transforms,1,w,h,.02,16384,plans),"canvas planning failed");
        const auto& canvas=plans[eye];
        const unsigned sw=canvas.width,sh=canvas.height;
        FinishedEyeWarp warp(dev,ctx,w,h,code,sw,sh);
        MeshParams now;now.width=w;now.height=h;now.sourceWidth=sw;now.sourceHeight=sh;
        now.nearZ=.5f;now.farZ=10000;now.border=unsigned(std::ceil(std::min(sw,sh)*.02));
        now.sourceInfinity=now.targetInfinity=now.farZ/(now.farZ-now.nearZ);
        for(int i=0;i<4;++i)now.transform[i*4+i]=1;now.transform[3]=float(-translation);
        auto fov=[](float* p,const Fov& f){p[0]=float(f.left);p[1]=float(f.right);p[2]=float(f.up);p[3]=float(f.down);};
        fov(now.source,canvas.render);fov(now.target,fovs[1-eye]);
        auto old=now;old.sourceWidth=w;old.sourceHeight=h;old.border=0;
        old.transform[3]=0;
        auto noDepth=MeshImage(w,h,DXGI_FORMAT_R32_FLOAT,4),noColor=MeshImage(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,4);
        auto noMask=MeshImage(w,h,DXGI_FORMAT_R8_UINT,1),noMotion=MeshImage(w,h,DXGI_FORMAT_R32G32_FLOAT,8);
        for(size_t i=0;i<size_t(w)*h;++i){float nan=std::numeric_limits<float>::quiet_NaN();memcpy(noDepth.bytes.data()+i*4,&nan,4);}
        auto absent=Upload(dev,noDepth,noColor,noMask,noMotion,noMotion);
        // Linear world-space color has an independent closed-form oracle and
        // exercises asymmetric FOV, stereo translation and bilinear gathering.
        auto rgb=[](double x,double y){return std::array<uint8_t,3>{uint8_t(std::clamp(std::lround(120+x*8),0l,255l)),
            uint8_t(std::clamp(std::lround(110+y*7),0l,255l)),90};};
        for(bool sky:{false,true})for(bool flipY:{false,true})for(bool hands:{false,true}) {
            now.flip[1]=flipY?1.f:0.f;
            const double distance=sky?1.:3.;
            const float raw=sky?1.f:float((now.farZ-now.nearZ*now.farZ/distance)/(now.farZ-now.nearZ));
            auto depth=MeshImage(sw,sh,DXGI_FORMAT_R32_FLOAT,4),color=MeshImage(sw,sh,DXGI_FORMAT_R8G8B8A8_UNORM,4);
            auto mask=MeshImage(sw,sh,DXGI_FORMAT_R8_UINT,1),motion=MeshImage(sw,sh,DXGI_FORMAT_R32G32_FLOAT,8);
            for(unsigned y=0;y<sh;++y)for(unsigned x=0;x<sw;++x) {
                size_t i=size_t(y)*sw+x;double u=(x+.5)/sw,v=(y+.5)/sh;if(flipY)v=1-v;
                double tx=canvas.render.left+(canvas.render.right-canvas.render.left)*u;
                double ty=canvas.render.up+(canvas.render.down-canvas.render.up)*v;
                auto value=rgb(tx*distance,ty*distance);
                memcpy(depth.bytes.data()+i*4,&raw,4);for(int c=0;c<3;++c)color.bytes[i*4+c]=char(value[c]);color.bytes[i*4+3]=char(255);
                mask.bytes[i]=hands?char(255):0;
                // Deliberately bright poisoned source borders: these must not
                // be pulled inward into either display view.
                if(x<now.border||y<now.border||x>=sw-now.border||y>=sh-now.border){
                    color.bytes[i*4]=char(255);color.bytes[i*4+1]=0;color.bytes[i*4+2]=char(255);}
            }
            auto real=Upload(dev,depth,color,mask,motion,motion);
            for(bool compute:{false,true}) {
                warp.Run(now,old,real,absent,true,compute);
                auto result=Readback(dev,ctx,warp.output,4),resultDepth=Readback(dev,ctx,warp.outputDepth,4);
                for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
                    size_t i=size_t(y)*w+x;const Fov& target=fovs[1-eye];
                    double tx=target.left+(target.right-target.left)*(x+.5)/w;
                    double ty=target.up+(target.down-target.up)*(y+.5)/h;
                    auto expected=rgb(tx*distance+(sky?0:translation),ty*distance);
                    Check(uint8_t(result.bytes[i*4+3])==255,"expanded source left missing display pixels");
                    for(int c=0;c<3;++c)Check(abs(int(uint8_t(result.bytes[i*4+c]))-int(expected[c]))<=1,"expanded source color mapping differs");
                    float actual;memcpy(&actual,resultDepth.bytes.data()+i*4,4);Check(std::abs(actual-raw)<2e-6f,"expanded source depth mapping differs");
                }
            }
            // Different source grids in the SAME reconstruction: ordinary
            // current (invalid) plus expanded history. This also checks that
            // history's MV thresholds and border use its own pixel dimensions.
            auto emptyNow=old;auto wideHistory=now;wideHistory.transform={};
            const auto& target=fovs[1-eye];
            wideHistory.transform[0]=float((canvas.render.right-canvas.render.left)/(target.right-target.left));
            wideHistory.transform[3]=float((canvas.render.right+canvas.render.left-target.right-target.left-(sky?0:2*translation/distance))/(target.right-target.left));
            wideHistory.transform[5]=float((canvas.render.up-canvas.render.down)/(target.up-target.down))*(flipY?-1:1);
            wideHistory.transform[7]=float((canvas.render.up+canvas.render.down-target.up-target.down)/(target.up-target.down));
            wideHistory.transform[10]=wideHistory.transform[15]=1;
            warp.Run(emptyNow,wideHistory,absent,real,true,true);
            auto historical=Readback(dev,ctx,warp.output,4);
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
                size_t i=size_t(y)*w+x;
                if(hands){Check(historical.bytes[i*4+3]==0,"expanded historical hands reappeared");continue;}
                double tx=target.left+(target.right-target.left)*(x+.5)/w;
                double ty=target.up+(target.down-target.up)*(y+.5)/h;
                auto expected=rgb(tx*distance+(sky?0:translation),ty*distance);
                Check(uint8_t(historical.bytes[i*4+3])==128,"expanded history left missing pixels");
                for(int c=0;c<3;++c)Check(abs(int(uint8_t(historical.bytes[i*4+c]))-int(expected[c]))<=1,"expanded history color mapping differs");
            }
            // The finished real view is an exact integer crop, no second post
            // chain and no scaling pass. Flipped inputs require row orientation
            // handling in submission and are tested by reconstruction above.
            if(!flipY) {
                auto crop=Make(dev,w,h,DXGI_FORMAT_R8G8B8A8_UNORM);
                D3D11_BOX box{canvas.realLeft,canvas.realTop,0,canvas.realLeft+w,canvas.realTop+h,1};
                ctx->CopySubresourceRegion(crop.tex.Get(),0,0,0,0,real.color.tex.Get(),0,&box);
                auto pixels=Readback(dev,ctx,crop,4);
                for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)for(int c=0;c<4;++c)
                    Check(pixels.bytes[(size_t(y)*w+x)*4+c]==color.bytes[(size_t(y+canvas.realTop)*sw+x+canvas.realLeft)*4+c],"real view crop changed pixels");
            }
        }
        std::cout<<"CANVAS GPU eye="<<eye<<" source="<<sw<<"x"<<sh<<" display="<<w<<"x"<<h<<" partnerInputs=0\n";
    }
    // Camera-only parallax has a closed-form horizontal displacement. At
    // infinity translation has zero effect, even with a non-one infinity Z.
    FinishedEyeWarp cameraWarp(dev,ctx,w,h,code);
    auto cameraDepth=MeshImage(w,h,DXGI_FORMAT_R32_FLOAT,4);
    const float a=1.000037f,b=13.00048f,translation=3.7f,scale=.86f;
    std::array<float,20> matrix{};matrix[0]=matrix[5]=matrix[10]=matrix[15]=1;matrix[16]=a;
    matrix[2]=-translation*scale/b;matrix[3]=translation*scale*a/b;
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        float z=x<w/3?.98f:x<2*w/3?1.f:std::numeric_limits<float>::quiet_NaN();
        memcpy(cameraDepth.bytes.data()+(size_t(y)*w+x)*4,&z,4);
    }
    auto input=Make(dev,w,h,DXGI_FORMAT_R32_FLOAT,&cameraDepth),motion=Make(dev,w,h,DXGI_FORMAT_R16G16_FLOAT);
    cameraWarp.SourceMotion(input,matrix,motion);auto read=Readback(dev,ctx,motion,4);
    auto half=[](uint16_t bits){int exponent=(bits>>10)&31,mantissa=bits&1023;
        if(exponent==31)return std::numeric_limits<float>::quiet_NaN();
        float value=exponent?std::ldexp(float(1024+mantissa),exponent-25):std::ldexp(float(mantissa),-24);
        return bits&0x8000?-value:value;};
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){size_t i=size_t(y)*w+x;uint16_t bits[2];memcpy(bits,read.bytes.data()+i*4,4);
        const float dx=half(bits[0]),dy=half(bits[1]);
        if(x>=2*w/3){Check(!std::isfinite(dx)&&!std::isfinite(dy),"invalid depth created camera motion");continue;}
        float expected=x<w/3?translation*scale*(a-.98f)/(2*b):0;
        Check(std::abs(dx-expected)<2e-6f&&std::abs(dy)<2e-7f,"camera-only displacement/sign/sky wrong");
    }
    std::cout<<"CANVAS GPU PASS checks="<<checks<<"\n";
}
