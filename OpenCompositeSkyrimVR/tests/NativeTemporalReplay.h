// Included by TemporalGpuTests.cpp after its AFWTEX helpers. Real vendor SDKs,
// captured dimensions and jitter; fresh history, never an opaque-state replay.
#include "DirectDlssProbe.h"
static void NativeReplay(ID3D11Device* dev,ID3D11DeviceContext* ctx,const char* jobs,
    const char* output,bool fsr,int model,const std::string& variant,std::array<unsigned,4> crop={})
{
    const std::string optionalInput=variant=="direct-highmv-animated"?"animated":
        variant=="direct-highmv-disocclusion"?"disocclusion":variant=="direct-highmv-material"?"material":"";
    const bool unitProbe=variant=="direct-highmv-units";
    const unsigned skyRadius=variant=="runtime-highmv-sky12"?12:variant=="runtime-highmv-sky8"?8:4;
    Require(unitProbe||variant=="normal"||variant=="reset"||variant=="bias"||variant=="raw"||variant=="linearhdr"
        ||variant=="sharp20"||variant=="legacy-jitter"||variant=="raw-uncancelled"||variant=="legacy-native"||variant=="direct"||variant=="direct-highmv"||variant=="direct-highmv-quality"||variant=="runtime-highmv"||variant=="runtime-highmv-sky"||skyRadius>4||!optionalInput.empty(),"Unknown replay variant");
    const bool resolveMotion=variant=="runtime-highmv"||variant=="runtime-highmv-sky"||skyRadius>4;
    Require(!resolveMotion||(!fsr&&model==11),"Output-motion runtime probe requires DLSS K");
    const bool highMotion=variant=="direct-highmv"||variant=="direct-highmv-quality"||!optionalInput.empty()||unitProbe;
    const bool directSDK=variant=="direct"||highMotion;
    Require(!directSDK||(!fsr&&model==11),"Direct replay requires DLSS K");
    const bool oldJitter=variant=="legacy-jitter"||variant=="legacy-native";
    const bool oldRaw=variant=="raw-uncancelled"||variant=="legacy-native";
    Require(!fsr || !(oldJitter||oldRaw||variant=="sharp20"),"Legacy DLSS probes are DLSS-only");
    oovr_global_configuration.legacySharpness=variant=="sharp20"?20.f:-1.f;
    const bool hdr=variant=="linearhdr";Require(!hdr||!fsr,"Linear HDR experiment is DLSS-only");
    oovr_global_configuration.quality=0;oovr_global_configuration.model=model;
    Fsr3Upscaler amd;DlssUpscaler nv;
    if(fsr)Require(amd.Initialize(dev),"Native replay FSR init");
    else Require(nv.Initialize(dev),"Native replay DLSS init");
    std::ifstream input(std::filesystem::u8path(jobs));Require(input.good(),"Opening native replay jobs");
    // V1 jobs were Quality-only. V2 preserves the captured quality hint as well
    // as exact texture dimensions; Balanced must never silently become Quality.
    std::string header;input>>header;
    if(header=="OCU_NATIVE_REPLAY") {
        int version=0,preset=-1;input>>version>>preset;
        Require(input.good()&&version==2&&preset>=0&&preset<=5,"Invalid replay header");
        oovr_global_configuration.quality=preset;
    } else {input.clear();input.seekg(0);}
    Require(!directSDK||oovr_global_configuration.quality==1,"Direct replay requires Balanced");
    DirectDlssProbe direct[2];std::array<unsigned,4> directDimensions{};
    std::cout<<"Native replay captured quality preset="<<oovr_global_configuration.quality<<"\n";
    std::ofstream csv(std::filesystem::u8path(std::string(output)+".csv"));
    Require(csv.good(),"Opening replay CSV");
    csv<<"frame,eye,capture_mae,gpu_queue_interval_ms,feature_flags,model,reset\n";
    ComPtr<ID3D11Query> disjoint,start,end;D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
    Check(dev->CreateQuery(&q,&disjoint));q.Query=D3D11_QUERY_TIMESTAMP;
    Check(dev->CreateQuery(&q,&start));Check(dev->CreateQuery(&q,&end));
    int frame=0,eye=0,reset=0,jittered=0;unsigned w=0,h=0,ow=0,oh=0;
    float nearZ=0,farZ=0,fov=0,dt=0,jx=0,jy=0,mx=0,my=0;
    std::string colorFile,depthFile,motionFile,rawFile,capturedFile;
    std::vector<uint8_t> lastPixels[2];unsigned count=0,lastW=0,lastH=0;int lastFrame[2]{-1,-1};
    while(input>>frame>>eye>>w>>h>>ow>>oh>>nearZ>>farZ>>fov>>dt>>jx>>jy>>mx>>my>>reset>>jittered
        >>std::quoted(colorFile)>>std::quoted(depthFile)>>std::quoted(motionFile)>>std::quoted(rawFile)>>std::quoted(capturedFile)) {
        Require(eye>=0&&eye<2&&frame==lastFrame[eye]+1,"Replay missing/out-of-order eye");lastFrame[eye]=frame;
        Require(w&&h&&ow&&oh&&ow<=16384&&oh<=16384,"Invalid replay dimensions");
        Require(crop[0]<=ow&&crop[1]<=oh&&crop[2]<=ow-crop[0]&&crop[3]<=oh-crop[1],"Crop outside output");
        auto color=ReadAFW(dev,colorFile),depth=ReadAFW(dev,depthFile),motion=ReadAFW(dev,variant=="raw"||oldRaw?rawFile:motionFile);
        D3D11_TEXTURE2D_DESC motionDesc{};motion->GetDesc(&motionDesc);
        Require(motionDesc.Width==(highMotion?ow:w)&&motionDesc.Height==(highMotion?oh:h),"Replay motion grid disagrees with selected variant");
        // Original compositor submitted generator X, opposite to recorded raster X.
        // Keep actual captured color/jitter amplitude unchanged to isolate convention.
        if(oldJitter)jx=-jx;
        if(hdr)color=ProbeLinearTexture(dev,ctx,color.Get());
        ComPtr<ID3D11Texture2D> mask;
        if(variant=="bias") {std::vector<uint8_t> ones(size_t(w)*h,255);mask=Texture(dev,w,h,DXGI_FORMAT_R8_UNORM,ones.data(),w);}
        ID3D11Texture2D* result=nullptr;bool actualReset=false;uint32_t flags=0;
        ctx->Begin(disjoint.Get());ctx->End(start.Get());
        if(fsr) {
            Fsr3Upscaler::DispatchParams p{};p.color=color.Get();p.depth=depth.Get();p.motionVectors=motion.Get();p.reactiveMask=mask.Get();
            p.renderWidth=w;p.renderHeight=h;p.outputWidth=ow;p.outputHeight=oh;p.cameraNear=nearZ;p.cameraFar=farZ;p.cameraFovY=fov;
            p.viewToMeters=.01428f;p.deltaTimeMs=dt;p.jitterX=jx;p.jitterY=jy;p.mvScale=mx/w;
            Require(std::abs(p.mvScale-my/h)<1e-5,"Nonuniform FSR motion scale");
            p.jitterCancellation=variant=="raw"||jittered;p.reset=reset||variant=="reset";
            Require(amd.Dispatch(eye,ctx,p),"Native replay FSR dispatch");result=amd.GetOutputDX11(eye);
            actualReset=amd.LastDispatchReset(eye);flags=amd.LastFeatureFlags(eye);
        } else if(directSDK) {
            Require(!jittered&&((unitProbe&&std::isfinite(mx)&&std::isfinite(my)&&mx>0&&my>0)||
                (mx==float(highMotion?ow:w)&&my==float(highMotion?oh:h))),"Direct replay requires unjittered motion with explicit valid scales");
            const std::array<unsigned,4> dimensions{w,h,ow,oh};
            if(count==0)directDimensions=dimensions;
            Require(dimensions==directDimensions,"Direct replay dimensions changed");
            D3D11_TEXTURE2D_DESC md{};motion->GetDesc(&md);
            Require(md.Width==(highMotion?ow:w)&&md.Height==(highMotion?oh:h),"Direct motion dimensions mismatch");
            if(frame==0)direct[eye].Create(dev,ctx,w,h,ow,oh,highMotion,variant=="direct-highmv-quality",optionalInput);
            actualReset=reset||frame==0;
            result=direct[eye].Evaluate(ctx,color.Get(),depth.Get(),motion.Get(),w,h,jx,jy,actualReset,dt,mx,my);
            flags=(highMotion?0:NVSDK_NGX_DLSS_Feature_Flags_MVLowRes)|NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        } else {
            DlssUpscaler::DispatchParams p{};p.color=color.Get();p.depth=depth.Get();p.motionVectors=motion.Get();p.biasMask=mask.Get();
            p.highDynamicRange=hdr;
            p.renderWidth=w;p.renderHeight=h;p.outputWidth=ow;p.outputHeight=oh;p.cameraNear=nearZ;p.cameraFar=farZ;
            p.deltaTimeMs=dt;p.jitterX=jx;p.jitterY=jy;p.mvScaleX=mx;p.mvScaleY=my;
            p.motionVectorsJittered=variant=="raw"||jittered;p.reset=reset||variant=="reset";
            p.resolveMotionAtOutputResolution=resolveMotion;
            p.outputMotionSkyExtension=variant=="runtime-highmv-sky"||skyRadius>4;
            p.outputMotionSkyRadius=skyRadius;
            Require(nv.Dispatch(eye,ctx,p),"Native replay DLSS dispatch");result=nv.GetOutputDX11(eye);
            actualReset=nv.LastDispatchReset(eye);flags=nv.LastFeatureFlags(eye);
        }
        ctx->End(end.Get());ctx->End(disjoint.Get());
        auto pixels=hdr?ProbeReadbackSRGB(dev,ctx,result):Readback(dev,ctx,result);
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT timing{};UINT64 t0=0,t1=0;
        Require(ctx->GetData(disjoint.Get(),&timing,sizeof(timing),0)==S_OK&&!timing.Disjoint,"Disjoint replay timestamps");
        Require(ctx->GetData(start.Get(),&t0,sizeof(t0),0)==S_OK&&ctx->GetData(end.Get(),&t1,sizeof(t1),0)==S_OK,"Timestamp read");
        double ms=double(t1-t0)*1000/timing.Frequency;
        std::ifstream reference(std::filesystem::u8path(capturedFile),std::ios::binary);reference.seekg(36);
        std::vector<uint8_t> recorded(pixels.size());reference.read(reinterpret_cast<char*>(recorded.data()),recorded.size());
        Require(reference.good(),"Read recorded output");double sum=0;
        for(size_t n=0;n<pixels.size();++n)if(n%4!=3)sum+=std::abs(int(pixels[n])-int(recorded[n]));
        csv<<frame<<','<<eye<<','<<sum/(double(ow)*oh*3)<<','<<ms<<','<<flags<<','<<model<<','<<actualReset<<'\n';csv.flush();
        if(frame==9)WriteAFW(std::string(output)+"-frame009-eye"+std::to_string(eye)+".afwtex",ow,oh,pixels);
        if(crop[2]&&crop[3]) {
            std::vector<uint8_t> region(size_t(crop[2])*crop[3]*4);
            for(unsigned y=0;y<crop[3];++y)std::memcpy(region.data()+size_t(y)*crop[2]*4,
                pixels.data()+(size_t(y+crop[1])*ow+crop[0])*4,size_t(crop[2])*4);
            WriteAFW(std::string(output)+"-crop-frame"+std::to_string(frame)+"-eye"+std::to_string(eye)+".afwtex",crop[2],crop[3],region);
        }
        lastPixels[eye]=std::move(pixels);lastW=ow;lastH=oh;++count;
        std::cout<<"Native replay "<<frame<<" eye="<<eye<<" interval="<<ms<<"ms\n";
    }
    Require(input.eof()&&count>=16&&lastFrame[0]==lastFrame[1],"Incomplete native replay jobs");
    for(int e=0;e<2;++e)WriteAFW(std::string(output)+"-last-eye"+std::to_string(e)+".afwtex",lastW,lastH,lastPixels[e]);
    std::cout<<"Native replay complete: "<<count<<" evaluations; initial history reset, not original opaque SDK state\n";
}
