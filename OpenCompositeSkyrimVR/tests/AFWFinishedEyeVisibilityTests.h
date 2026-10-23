// Analytic visibility cases with independent real/history grids and no native
// target texture. Historical motion deliberately looks static: current-real
// evidence must still reject a foreground surface that is no longer there.
void SyntheticFinishedEyeVisibility(ID3D11Device* dev,ID3D11DeviceContext* ctx,const std::string& code) {
    const unsigned w=43,h=37,sw=71,sh=53;
    FinishedEyeWarp warp(dev,ctx,w,h,code,sw,sh);
    MeshParams real;real.width=w;real.height=h;real.sourceWidth=sw;real.sourceHeight=sh;
    real.nearZ=.5f;real.farZ=10000;
    real.sourceInfinity=real.targetInfinity=real.farZ/(real.farZ-real.nearZ);
    real.source[0]=-1.5f;real.source[1]=1.7f;real.source[2]=1.3f;real.source[3]=-1.4f;
    for(int i=0;i<4;++i)real.transform[i*4+i]=1;
    real.transform[3]=.3f;real.transform[7]=-.2f;
    auto old=real;old.sourceWidth=w;old.sourceHeight=h;old.historical=1;
    old.transform={};for(int i=0;i<4;++i)old.transform[i*4+i]=1;
    auto raw=[&](float distance){return (real.farZ-real.nearZ*real.farZ/distance)/(real.farZ-real.nearZ);};
    const float zero[4]{};ctx->ClearUnorderedAccessViewFloat(warp.computedCurrent.uav.Get(),zero);
    for(bool sky:{false,true})for(unsigned flips=0;flips<4;++flips)for(int test=0;test<9;++test) {
        real.flip[0]=(flips&1)?1.f:0.f;real.flip[1]=(flips&2)?1.f:0.f;
        real.transform[3]=test==4?100.f:.3f;
        real.transform[11]=test==8?-100.f:0.f;
        auto depth=MeshImage(w,h,DXGI_FORMAT_R32_FLOAT,4),color=MeshImage(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,4);
        auto mask=MeshImage(w,h,DXGI_FORMAT_R8_UINT,1),motion=MeshImage(w,h,DXGI_FORMAT_R32G32_FLOAT,8),camera=motion;
        for(size_t i=0;i<size_t(w)*h;++i){float z=sky?1:raw(5);memcpy(depth.bytes.data()+i*4,&z,4);
            color.bytes[i*4]=71;color.bytes[i*4+1]=112;color.bytes[i*4+2]=char(191);color.bytes[i*4+3]=char(255);
            if(test==5)mask.bytes[i]=char(255);
            if(test==6){float mv=.1f;memcpy(motion.bytes.data()+i*8,&mv,4);}}
        auto historical=Upload(dev,depth,color,mask,motion,camera);
        auto realDepth=MeshImage(sw,sh,DXGI_FORMAT_R32_FLOAT,4);
        for(unsigned y=0;y<sh;++y)for(unsigned x=0;x<sw;++x){
            float v=(y+.5f)/sh;if(real.flip[1])v=1-v;
            const float worldY=(real.source[2]+(real.source[3]-real.source[2])*v)*5;
            float z=test==1?raw(8):test==2?raw(2):test==3?std::numeric_limits<float>::quiet_NaN():sky?1:raw(5);
            // A mixed foreground/background boundary exercises UV mapping,
            // orientation and the weighted footprint (away from the boundary).
            if(test==7)z=worldY>0?raw(8):raw(2);
            memcpy(realDepth.bytes.data()+(size_t(y)*sw+x)*4,&z,4);
        }
        auto input=Make(dev,sw,sh,DXGI_FORMAT_R32_FLOAT,&realDepth);
        warp.Compute(old,historical,warp.computedHistory,warp.computedHistoryDepth,&real,&input);
        auto output=Readback(dev,ctx,warp.computedHistory,4);
        for(unsigned y=3;y<h-3;++y)for(unsigned x=3;x<w-3;++x){
            const float worldY=(1-2*(y+.5f)/h)*(sky?1:5)-(sky?0:real.transform[7]);
            if(test==7&&std::abs(worldY)<.5f)continue;
            // Case 4 is outside the real-eye frustum, where only history has
            // evidence. Case 8 is behind its camera, an invalid projection.
            const bool accepted=test!=3&&test!=5&&test!=6&&(sky||(test!=1&&test!=8&&(test!=7||worldY<0)));
            const size_t i=size_t(y)*w+x;
            Check((output.bytes[i*4+3]!=0)==accepted,"current-real history visibility differs from analytic scene");
            if(accepted)for(int c=0;c<3;++c)Check(output.bytes[i*4+c]==color.bytes[i*4+c],"visibility changed accepted history color");
        }
        // Toggle on/off in one device to expose leaked CB/SRV state. The old
        // control may accept stale geometry, but mask/motion rejection stays.
        warp.Compute(old,historical,warp.computedHistory,warp.computedHistoryDepth);
        auto control=Readback(dev,ctx,warp.computedHistory,4);
        for(unsigned y=3;y<h-3;++y)for(unsigned x=3;x<w-3;++x)
            Check((control.bytes[(size_t(y)*w+x)*4+3]!=0)==(test!=5&&test!=6),"disabled visibility retained stale state");
    }
    std::cout<<"HISTORY VISIBILITY GPU PASS checks="<<checks<<"\n";
}
