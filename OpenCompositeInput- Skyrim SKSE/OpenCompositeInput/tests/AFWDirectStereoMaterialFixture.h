#pragma once
#include <DirectXPackedVector.h>
static JSON MaterialMotionCases(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& program,const JSON& manifest,bool planarGeometry=false,const JSON* reference=nullptr){
    constexpr UINT W=257,H=193,N=W*H,FW=(W+15)/16,FH=(H+15)/16;
    std::vector<uint32_t> old(N),now(N),wet(N,0x00ff0000u),dry(N);
    std::vector<uint8_t> mask(N);std::vector<float> depth(N,.8f),wrong(N,.4f);
    auto signal=[](double x,double y){return 120+27*std::sin(x*.39+y*.17)+21*std::cos(y*.51-x*.13)+19*std::sin(x*.23-y*.37);};
    auto fill=[&](std::vector<uint32_t>& a,float dx,float dy,float light){for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){
        UINT q=UINT(std::round(signal(x+dx,y+dy)+light));a[y*W+x]=0xff000000u|q|(q<<8)|(q<<16);}};
    fill(old,0,0,0);fill(now,0,0,0);
    auto prior=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,old.data()),current=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,now.data());
    auto oldZ=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,depth.data()),nowZ=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,depth.data());
    auto oldMask=Make(d,W,H,DXGI_FORMAT_R8_UINT,mask.data(),1),nowMask=Make(d,W,H,DXGI_FORMAT_R8_UINT,mask.data(),1);
    auto oldWater=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,wet.data()),nowWater=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,wet.data());
    afw_finished_material::Inputs inputs{oldZ.view.Get(),prior.view.Get(),oldMask.view.Get(),oldWater.view.Get(),
        nowZ.view.Get(),current.view.Get(),nowMask.view.Get(),nowWater.view.Get()};
    auto code=Load(program);afw_finished_material::Motion pass,referencePass;
    Check(pass.Prepare(d,{code.data(),code.size()},W,H,manifest.value("cooperativeMaterial",false)),"material prepare");
    if(reference){auto old=Load(*reference);Check(referencePass.Prepare(d,{old.data(),old.size()},W,H),"reference material prepare");}
    double maxReferenceFlow=0,maxReferenceConfidence=0;UINT fieldComparisons=0,changedFieldValues=0,changedAcceptance=0;
    std::array<float,16> identity{};for(UINT i=0;i<4;++i)identity[i*4+i]=1;
    auto transform=identity;
    auto run=[&](){c->PSSetShaderResources(5,1,current.view.GetAddressOf());Check(pass.Execute(transform,inputs),"material execute");
        Ptr<ID3D11ShaderResourceView> restored;c->PSGetShaderResources(5,1,&restored);Check(restored==current.view,"material restores outer state");
        auto bytes=Pixels(d,c,pass.Texture());Check(bytes.size()==FW*FH*8,"material half readback size");std::vector<float> field(FW*FH*4);
        if(reference){
            Check(referencePass.Execute(transform,inputs),"reference material execute");auto original=Pixels(d,c,referencePass.Texture());
            for(size_t i=0;i<bytes.size()/2;++i){uint16_t a,b;memcpy(&a,bytes.data()+i*2,2);memcpy(&b,original.data()+i*2,2);
                const double va=DirectX::PackedVector::XMConvertHalfToFloat(a),vb=DirectX::PackedVector::XMConvertHalfToFloat(b),delta=std::abs(va-vb);
                changedFieldValues+=a!=b;
                if(i%4<2)maxReferenceFlow=std::max(maxReferenceFlow,delta);
                if(i%4==2){maxReferenceConfidence=std::max(maxReferenceConfidence,delta);changedAcceptance+=(va>0)!=(vb>0);}
            }++fieldComparisons;
        }
        for(size_t i=0;i<field.size();++i){uint16_t half;memcpy(&half,bytes.data()+i*2,2);field[i]=DirectX::PackedVector::XMConvertHalfToFloat(half);}return field;};
    auto noMotion=[&](){auto field=run();for(UINT i=0;i<FW*FH;++i)Check(field[i*4+2]==0,"unsupported material motion never admitted");};
    noMotion();JSON phases=JSON::array();
    for(const auto& delta:std::array<std::array<float,2>,8>{{{-2.5f,.5f},{1.5f,-1.f},{3.f,1.5f},{-1.f,-2.f},
        {-.25f,.25f},{.75f,-1.25f},{2.25f,1.75f},{-3.25f,-.75f}}}){
        fill(now,delta[0],delta[1],10);c->UpdateSubresource(current.texture.Get(),0,nullptr,now.data(),W*4,0);auto field=run();
        double error=0;UINT accepted=0,total=0;
        for(UINT y=2;y<FH-2;++y)for(UINT x=2;x<FW-2;++x){++total;auto i=(y*FW+x)*4;
            if(field[i+2]>.9f){double dx=field[i]-delta[0],dy=field[i+1]-delta[1];error+=dx*dx+dy*dy;++accepted;}}
        std::cout<<"material phase "<<delta[0]<<","<<delta[1]<<" accepted "<<accepted<<"/"<<total<<" RMSE "<<std::sqrt(error/std::max(accepted,1u))<<std::endl;
        Check(accepted>total*.8,"material motion accepted on coherent translated texture");
        Check(std::sqrt(error/accepted)<.15,"material motion recovers independent animated texture within subpixel precision");
        phases.push_back({{"dx",delta[0]},{"dy",delta[1]},{"accepted",accepted},{"total",total},{"flowRMSE",std::sqrt(error/accepted)}});
    }
    // Consecutive known motion: catch snapping/branch changes that a handful of
    // isolated stills cannot reveal. This is synthetic temporal evidence only.
    double maxFlowError=0,maxStepError=0;std::vector<float> preceding;
    for(UINT frame=0;frame<33;++frame){
        const float dx=-2.5f+float(frame)*.125f,dy=.75f;
        fill(now,dx,dy,0);c->UpdateSubresource(current.texture.Get(),0,nullptr,now.data(),W*4,0);auto field=run();
        for(UINT y=2;y<FH-2;++y)for(UINT x=2;x<FW-2;++x){const UINT i=(y*FW+x)*4;
            Check(field[i+2]>.9f,"continuous material correspondence remains supported");
            maxFlowError=std::max(maxFlowError,std::hypot(double(field[i]-dx),double(field[i+1]-dy)));
            if(!preceding.empty())maxStepError=std::max(maxStepError,std::hypot(double(field[i]-preceding[i]-.125f),double(field[i+1]-preceding[i+1])));
        }
        preceding=std::move(field);
    }
    Check(maxFlowError<.15&&maxStepError<.15,"continuous material motion avoids quantized steps");
    // Far grazing water: the depth change across ONE texel exceeds the old
    // constant-depth footprint tolerance. A half-pixel node and subpixel camera
    // shift must still recover the independently known appearance motion.
    JSON distantPlanes=JSON::array();
    for(float cameraX:{0.f,.35f,-.65f}){
        const float cameraY=cameraX*.7f,dx=2.25f,dy=-.75f;
        transform=identity;transform[3]=2*cameraX/W;transform[7]=-2*cameraY/H;
        std::vector<float> sloped(N),projected(N);
        auto plane=[](float x,float y){return .9997f+x*.0000005f-y*.000025f;};
        auto d24=[](float z){return std::round(double(z)*16777215.0)/16777215.0;};
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){
            sloped[y*W+x]=float(d24(plane(float(x),float(y))));
            projected[y*W+x]=float(d24(plane(x-cameraX,y-cameraY)));
        }
        c->UpdateSubresource(oldZ.texture.Get(),0,nullptr,sloped.data(),W*4,0);
        c->UpdateSubresource(nowZ.texture.Get(),0,nullptr,projected.data(),W*4,0);
        fill(now,dx-cameraX,dy-cameraY,0);c->UpdateSubresource(current.texture.Get(),0,nullptr,now.data(),W*4,0);
        auto field=run();UINT total=0,accepted=0;double error=0;
        for(UINT y=2;y<FH-2;++y)for(UINT x=2;x<FW-2;++x){++total;UINT i=(y*FW+x)*4;
            if(field[i+2]>.8f){++accepted;error+=std::pow(field[i]-dx,2)+std::pow(field[i+1]-dy,2);}}
        Check(accepted>total*.8,"distant sloping water remains supported across camera shifts");
        Check(std::sqrt(error/accepted)<.15,"distant sloping water recovers subpixel motion");
        distantPlanes.push_back({{"cameraX",cameraX},{"accepted",accepted},{"total",total},{"flowRMSE",std::sqrt(error/accepted)}});
        // A parallel surface at a different depth must not be accepted merely
        // because the source and destination are both marked as water.
        for(auto& z:projected)z-=.001f;
        c->UpdateSubresource(nowZ.texture.Get(),0,nullptr,projected.data(),W*4,0);noMotion();
    }
    transform=identity;
    c->UpdateSubresource(oldZ.texture.Get(),0,nullptr,depth.data(),W*4,0);
    c->UpdateSubresource(nowZ.texture.Get(),0,nullptr,depth.data(),W*4,0);
    // Constant illumination changes are explicitly not motion.
    fill(now,0,0,20);c->UpdateSubresource(current.texture.Get(),0,nullptr,now.data(),W*4,0);noMotion();
    fill(now,2,1,0);c->UpdateSubresource(current.texture.Get(),0,nullptr,now.data(),W*4,0);
    for(UINT guard=0;guard<4;++guard){
        if(guard==0)c->UpdateSubresource(nowWater.texture.Get(),0,nullptr,dry.data(),W*4,0);
        if(guard==1)c->UpdateSubresource(oldWater.texture.Get(),0,nullptr,dry.data(),W*4,0);
        if(guard==2)c->UpdateSubresource(nowZ.texture.Get(),0,nullptr,wrong.data(),W*4,0);
        if(guard==3){std::fill(mask.begin(),mask.end(),1);c->UpdateSubresource(nowMask.texture.Get(),0,nullptr,mask.data(),W,0);}
        noMotion();c->UpdateSubresource(nowWater.texture.Get(),0,nullptr,wet.data(),W*4,0);c->UpdateSubresource(oldWater.texture.Get(),0,nullptr,wet.data(),W*4,0);
        c->UpdateSubresource(nowZ.texture.Get(),0,nullptr,depth.data(),W*4,0);std::fill(mask.begin(),mask.end(),0);c->UpdateSubresource(nowMask.texture.Get(),0,nullptr,mask.data(),W,0);
    }
    std::fill(now.begin(),now.end(),0xff808080u);c->UpdateSubresource(current.texture.Get(),0,nullptr,now.data(),W*4,0);noMotion();
    Check(Pixels(d,c,prior.texture.Get())==std::vector<uint8_t>(reinterpret_cast<uint8_t*>(old.data()),reinterpret_cast<uint8_t*>(old.data()+old.size())),"material historical source immutable");
    auto bad=inputs;bad.nowColor=oldZ.view.Get();Check(!pass.Execute(identity,bad)&&!pass.View(),"material incompatible input fails closed");
    // Exercise the consumer too. The withheld target is the independently
    // evaluated signal; history color must advance while depth/coverage remain
    // exactly the same as an otherwise identical uncorrected world pass.
    namespace fw=afw_finished_world;
    auto scatter=Load(manifest.at("historySecondaryWorld").at(0)),gather=Load(manifest.at("historySecondaryWorld").at(1));
    auto resolve=Load(manifest.at("historyPrimaryResolve")),hs=Load(manifest.at("historyPrimaryWorld").at(0)),hg=Load(manifest.at("historyPrimaryWorld").at(1));
    fw::Programs programs{{scatter.data(),scatter.size()},{gather.data(),gather.size()},{resolve.data(),resolve.size()},
        {hs.data(),hs.size()},{hg.data(),hg.size()},{resolve.data(),resolve.size()}};
    programs.cacheUsability=manifest.value("cacheUsability",false);
    fw::World world;Check(world.Prepare(d,programs,W,H),"material world prepare");
    std::vector<float> zeros(N*2);auto motion=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,zeros.data(),8);
    fw::Parameters parameters;parameters.width=parameters.sourceWidth=W;parameters.height=parameters.sourceHeight=H;parameters.border=6;parameters.transform=identity;
    auto hp=parameters;hp.historical=1;
    fw::Images real{nowZ.view.Get(),current.view.Get(),nowMask.view.Get()};
    fw::Images history{oldZ.view.Get(),prior.view.Get(),oldMask.view.Get(),motion.view.Get(),motion.view.Get()};
    fw::PrimaryEvidence evidence;evidence.historyFirst=true;evidence.cameraToPrevious=identity;
    evidence.motion=motion.view.Get();evidence.player=nowMask.view.Get();evidence.water=nowWater.view.Get();
    double beforeError=0,afterError=0;UINT pixelCount=0;
    for(float dx:{-2.25f,1.75f}){
        fill(now,dx,.75f,0);c->UpdateSubresource(current.texture.Get(),0,nullptr,now.data(),W*4,0);
        evidence.historyWater=evidence.materialMotion=nullptr;
        Check(world.Execute(parameters,real,&hp,&history,nullptr,nullptr,&evidence),"material world control");
        auto before=Pixels(d,c,world.Color()->texture.Get()),referenceDepth=Pixels(d,c,world.Depth()->texture.Get());
        Check(pass.Execute(identity,inputs),"material consumer field");evidence.historyWater=oldWater.view.Get();evidence.materialMotion=pass.View();
        Check(world.Execute(parameters,real,&hp,&history,nullptr,nullptr,&evidence),"material world corrected");
        auto after=Pixels(d,c,world.Color()->texture.Get());Check(referenceDepth==Pixels(d,c,world.Depth()->texture.Get()),"material consumer depth exact");
        for(UINT i=0;i<N;++i)Check(before[i*4+3]==after[i*4+3],"material consumer coverage exact");
        for(UINT y=40;y<H-40;++y)for(UINT x=40;x<W-40;++x){UINT i=y*W+x;double expected=now[i]&255;
            beforeError+=std::pow(before[i*4]-expected,2);afterError+=std::pow(after[i*4]-expected,2);++pixelCount;}
    }
    Check(afterError<beforeError*.04,"material consumer removes at least 80 percent motion RMSE");
    // Color sampling on the same far plane must not collapse to whichever
    // bilinear depth tap happens to pass a constant-depth test this frame.
    // Use an explicitly zero motion field to isolate footprint reconstruction.
    std::vector<uint64_t> zeroField(FW*FH);
    auto emptyField=Make(d,FW,FH,DXGI_FORMAT_R16G16B16A16_FLOAT,zeroField.data(),8);
    double partialError=0,completeError=0,partialStepError=0,completeStepError=0;UINT footprintPixels=0,stepPixels=0;
    std::vector<double> precedingPartial,precedingComplete;
    for(UINT frame=0;frame<9;++frame){
    const float shiftX=.35f+frame*.075f,shiftY=.1f+frame*.1f;
    for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){
        depth[y*W+x]=.9997f+x*.0000005f-y*.000025f;
        wrong[y*W+x]=.9997f+(x-shiftX)*.0000005f-(y-shiftY)*.000025f;
    }
    c->UpdateSubresource(oldZ.texture.Get(),0,nullptr,depth.data(),W*4,0);
    c->UpdateSubresource(nowZ.texture.Get(),0,nullptr,wrong.data(),W*4,0);
    fill(now,-shiftX,-shiftY,0);c->UpdateSubresource(current.texture.Get(),0,nullptr,now.data(),W*4,0);
    hp.transform=identity;hp.transform[3]=2*shiftX/W;hp.transform[7]=-2*shiftY/H;
    evidence.historyWater=evidence.materialMotion=nullptr;
    Check(world.Execute(parameters,real,&hp,&history,nullptr,nullptr,&evidence),"distant footprint control");
    auto partial=Pixels(d,c,world.Color()->texture.Get()),partialDepth=Pixels(d,c,world.Depth()->texture.Get());
    evidence.historyWater=oldWater.view.Get();evidence.materialMotion=emptyField.view.Get();
    Check(world.Execute(parameters,real,&hp,&history,nullptr,nullptr,&evidence),"distant footprint plane");
    auto complete=Pixels(d,c,world.Color()->texture.Get());
    Check(partialDepth==Pixels(d,c,world.Depth()->texture.Get()),"distant footprint depth exact");
    for(UINT i=0;i<N;++i)Check(partial[i*4+3]==complete[i*4+3],"distant footprint coverage exact");
    std::vector<double> partialResidual,completeResidual;
    for(UINT y=32;y<80;++y)for(UINT x=32;x<W-32;++x){UINT i=y*W+x;double expected=now[i]&255;
        double a=partial[i*4]-expected,b=complete[i*4]-expected;
        partialError+=a*a;completeError+=b*b;++footprintPixels;
        partialResidual.push_back(a);completeResidual.push_back(b);
        if(frame){UINT j=UINT(partialResidual.size()-1);partialStepError+=std::pow(a-precedingPartial[j],2);
            completeStepError+=std::pow(b-precedingComplete[j],2);++stepPixels;}
    }
    precedingPartial=std::move(partialResidual);precedingComplete=std::move(completeResidual);
    }
    std::cout<<"distant footprint RMSE "<<std::sqrt(partialError/footprintPixels)<<" -> "<<std::sqrt(completeError/footprintPixels)<<std::endl;
    if(planarGeometry){
        // The geometry gather now repairs the control's partial footprint too.
        // Compare to analytic truth in UNORM8 code values; requiring the old
        // percentage gain would require deliberately retaining broken depth.
        Check(completeError<partialError&&completeError<footprintPixels*.25,"continuous geometry retains sub-half-code color accuracy");
        Check(completeStepError<partialStepError&&completeStepError<stepPixels,"continuous geometry retains sub-code temporal accuracy");
    }else{
        Check(completeError<partialError*.16,"plane color footprint removes at least 60 percent distant sampling RMSE");
        Check(completeStepError<partialStepError*.25,"plane color footprint reduces camera-phase temporal error");
    }
    if(reference)Check(fieldComparisons==54&&changedFieldValues==0,"parallel material search matches every reference field value");
    c->ClearState();return {{"passed",true},{"phases",phases},{"geometryPlayerWaterGuards",4},{"constantIlluminationRejected",true},{"flatSignalRejected",true},
        {"sourceUnmodified",true},{"nativeTargetInputs",0},
        {"referenceComparison",{{"fields",fieldComparisons},{"changedValues",changedFieldValues},{"changedAcceptance",changedAcceptance},
            {"maximumFlowDifferencePixels",maxReferenceFlow},{"maximumConfidenceDifference",maxReferenceConfidence}}},
        {"syntheticTemporal",{{"frames",33},{"maximumFlowErrorPixels",maxFlowError},{"maximumStepErrorPixels",maxStepError}}},
        {"distantPlanes",distantPlanes},{"distantWrongSurfaceRejected",true},
        {"distantFootprint",{{"pixels",footprintPixels},{"baselineRMSE",std::sqrt(partialError/footprintPixels)},
            {"candidateRMSE",std::sqrt(completeError/footprintPixels)},{"depthExact",true},{"coverageExact",true},{"cameraPhases",9},
            {"baselineTemporalRMSE",std::sqrt(partialStepError/stepPixels)},{"candidateTemporalRMSE",std::sqrt(completeStepError/stepPixels)}}},
        {"worldConsumer",{{"pixels",pixelCount},{"baselineRMSE",std::sqrt(beforeError/pixelCount)},{"candidateRMSE",std::sqrt(afterError/pixelCount)},
            {"depthExact",true},{"coverageExact",true}}}};
}
