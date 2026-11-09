#pragma once
static void FsrMotionAuditTests(ID3D11Device* dev,ID3D11DeviceContext* ctx) {
    constexpr unsigned w=64,h=64;
    fsr_motion_audit::Probe probe;
    unsigned results=0;
    for(unsigned variant=0;variant<4;++variant){
        for(unsigned eye=0;eye<2;++eye){
            const float cx=eye?-.03f:.02f,cy=eye?-.015f:.01f,jx=.001f,jy=-.002f;
            const auto packed=[](float x,float y){return uint32_t(MotionHalf(x))|(uint32_t(MotionHalf(y))<<16);};
            std::vector<uint32_t> raw(w*2*h,packed(.9f,.9f));
            std::vector<uint32_t> prepared(w*h,packed(cx,cy)),sdk(w*h,packed(cx,cy));
            std::vector<float> depth(w*h,.9f);
            const uint32_t native=variant==1?0:variant==3?0x7E007E00u:packed(cx+jx,cy+jy);
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)raw[y*w*2+eye*w+x]=native;
            if(variant==1){prepared.assign(w*h,packed(-jx,-jy));sdk=prepared;}
            if(variant==2)sdk.assign(w*h,0);
            auto a=Texture(dev,w*2,h,DXGI_FORMAT_R16G16_FLOAT,raw.data(),w*8);
            auto b=Texture(dev,w,h,DXGI_FORMAT_R16G16_FLOAT,prepared.data(),w*4);
            auto c=Texture(dev,w,h,DXGI_FORMAT_R16G16_FLOAT,sdk.data(),w*4);
            auto z=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,depth.data(),w*4);
            fsr_motion_audit::Metadata m{};m.eye=eye;m.width=w;m.height=h;m.frame=variant;
            m.normalized=m.cameraValid=m.nativeUsed=true;m.jitterDelta[0]=jx;m.jitterDelta[1]=jy;
            for(unsigned i=0;i<4;++i)m.transform[i*5]=1;
            m.transform[12]=2*(cx+jx);m.transform[13]=-2*(cy+jy);
            Require(probe.Enqueue(ctx,{a.Get(),b.Get(),c.Get(),z.Get(),eye*w,0,0,0},m),"Audit enqueue failed");
        }
        // Explicit flush/wait belong ONLY to the offline harness, never Probe.
        ctx->Flush();
        for(unsigned poll=0;probe.Pending()&&poll<5000;++poll){
            probe.Poll(ctx,[&](const fsr_motion_audit::Result& r){
                ++results;Require(r.pixels==576&&r.depthValid==576,"Audit sampling footprint/depth invalid");
                Require(r.copyMismatch==(variant==2?576u:0u),"Audit missed transport corruption");
                Require(r.zero[0]==(variant==1?576u:0u),"Audit raw zero detection failed");
                Require(r.zero[2]==(variant==2?576u:0u),"Audit SDK zero detection failed");
                Require(r.nonfinite[0]==(variant==3?576u:0u),"Audit nonfinite detection failed");
                Require(r.normalizationErrorMax<.003,"Audit normalization/eye offset incorrect");
                if(variant==0||variant==3)Require(r.cameraErrorP90<.003,"Audit camera comparison incorrect");
                else Require(r.cameraErrorMedian>.5,"Audit missed missing camera motion");
                if(variant!=2)Require(r.hash[1]==r.hash[2],"Audit equal-buffer hashes differ");
            });
            if(probe.Pending())Sleep(1);
        }
        Require(!probe.Pending()&&!probe.Failed(),"Audit readback did not finish");
    }
    Require(results==8,"Audit skipped test result");
    std::cout<<"FSR MV pixel audit: 8 stereo cases passed (populated, zero-native, zero-SDK, NaN-native)\n";
}
