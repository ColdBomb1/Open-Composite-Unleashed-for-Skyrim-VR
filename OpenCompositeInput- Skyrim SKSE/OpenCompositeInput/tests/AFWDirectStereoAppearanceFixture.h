#pragma once
// Exercises the opaque extension independently of water, then retains all
// existing water regressions. Invalid/moving evidence must preserve current.
static JSON AppearanceCases(ID3D11Device* d,ID3D11DeviceContext* c,const std::vector<uint8_t>& code){
    constexpr UINT W=129,H=65,N=W*H;
    std::vector<uint32_t> current(N,0xff403020u),prior(N,0xffa08060u),dry(N),wet(N,0x00ff0000u);
    std::vector<float> depths(N,.8f),motion(N*2);std::vector<uint8_t> masks(N);
    auto now=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,current.data()),old=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,prior.data());
    auto water=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,dry.data()),oldWater=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,dry.data());
    auto depth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,depths.data()),oldDepth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,depths.data());
    auto mv=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,motion.data(),8),oldMv=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,motion.data(),8);
    auto camera=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,motion.data(),8);
    auto mask=Make(d,W,H,DXGI_FORMAT_R8_UINT,masks.data(),1),oldMask=Make(d,W,H,DXGI_FORMAT_R8_UINT,masks.data(),1);
    afw_finished_water::History history;history.parameters.enabled=1;
    afw_finished_water::Appearance appearance;appearance.parameters.enabled=1;
    for(UINT i=0;i<4;++i)history.parameters.transform[i*4+i]=history.parameters.inverse[i*4+i]=appearance.parameters.cameraMotion[i*4+i]=1;
    history.color=old.view.Get();history.depth=oldDepth.view.Get();history.water=oldWater.view.Get();
    history.motion=oldMv.view.Get();history.cameraMotion=camera.view.Get();history.player=oldMask.view.Get();
    appearance.motion=mv.view.Get();appearance.player=mask.view.Get();
    Images images{depth.view.Get(),now.view.Get(),water.view.Get(),depth.view.Get(),now.view.Get(),depth.view.Get()};
    afw_finished_water::Detail pass;Check(pass.Prepare(d,code.data(),code.size(),W,H),"appearance prepare");auto p=Params(W,H);p.model=3;
    auto run=[&](bool active){Check(pass.Execute(p,images,&history,active?&appearance:nullptr),"appearance execute");return Pixels(d,c,pass.Texture());};
    const auto reference=run(false);const auto accepted=run(true);UINT changed=0;
    for(UINT y=8;y<H-8;++y)for(UINT x=8;x<W-8;++x){const auto at=(y*W+x)*4;
        Check(memcmp(accepted.data()+at,&prior[y*W+x],4)==0,"static opaque appearance uses same-eye native history");++changed;}
    Check(changed>100,"opaque footprint exercised");UINT cases=1;
    for(UINT bad=0;bad<10;++bad){
        if(bad<=1){std::fill(motion.begin(),motion.end(),.1f);c->UpdateSubresource(bad?oldMv.texture.Get():mv.texture.Get(),0,nullptr,motion.data(),W*8,0);}
        if(bad==2||bad==3){std::fill(masks.begin(),masks.end(),1);c->UpdateSubresource(bad==2?mask.texture.Get():oldMask.texture.Get(),0,nullptr,masks.data(),W,0);}
        if(bad==4){std::fill(depths.begin(),depths.end(),.4f);c->UpdateSubresource(oldDepth.texture.Get(),0,nullptr,depths.data(),W*4,0);}
        if(bad==5)c->UpdateSubresource(oldWater.texture.Get(),0,nullptr,wet.data(),W*4,0);
        if(bad==6)history.parameters.confidence=0;
        if(bad==7){std::fill(depths.begin(),depths.end(),1.f);c->UpdateSubresource(depth.texture.Get(),0,nullptr,depths.data(),W*4,0);}
        if(bad==8){std::fill(current.begin(),current.end(),0x80403020u);c->UpdateSubresource(now.texture.Get(),0,nullptr,current.data(),W*4,0);}
        if(bad==9){std::fill(motion.begin(),motion.end(),std::numeric_limits<float>::quiet_NaN());c->UpdateSubresource(mv.texture.Get(),0,nullptr,motion.data(),W*8,0);}
        Check(run(true)==run(false),"moving player wet stale sky edge or invalid samples keep current exactly");++cases;
        std::fill(motion.begin(),motion.end(),0);c->UpdateSubresource(mv.texture.Get(),0,nullptr,motion.data(),W*8,0);c->UpdateSubresource(oldMv.texture.Get(),0,nullptr,motion.data(),W*8,0);
        std::fill(masks.begin(),masks.end(),0);c->UpdateSubresource(mask.texture.Get(),0,nullptr,masks.data(),W,0);c->UpdateSubresource(oldMask.texture.Get(),0,nullptr,masks.data(),W,0);
        std::fill(depths.begin(),depths.end(),.8f);c->UpdateSubresource(depth.texture.Get(),0,nullptr,depths.data(),W*4,0);c->UpdateSubresource(oldDepth.texture.Get(),0,nullptr,depths.data(),W*4,0);
        c->UpdateSubresource(oldWater.texture.Get(),0,nullptr,dry.data(),W*4,0);history.parameters.confidence=1;
        std::fill(current.begin(),current.end(),0xff403020u);c->UpdateSubresource(now.texture.Get(),0,nullptr,current.data(),W*4,0);
    }
    c->UpdateSubresource(water.texture.Get(),0,nullptr,wet.data(),W*4,0);c->UpdateSubresource(oldWater.texture.Get(),0,nullptr,wet.data(),W*4,0);
    Check(run(true)==run(false),"established water behavior byte exact");++cases;
    auto invalid=appearance;invalid.player=now.view.Get();Check(!pass.Execute(p,images,&history,&invalid)&&!pass.Color(),"appearance wrong format fails closed");++cases;
    invalid=appearance;invalid.parameters.cameraMotion[0]=std::numeric_limits<float>::quiet_NaN();
    Check(!pass.Execute(p,images,&history,&invalid)&&!pass.Color(),"appearance nonfinite matrix fails closed");++cases;
    Check(!pass.Execute(p,images,nullptr,&appearance)&&!pass.Color(),"appearance requires validated history");++cases;
    c->ClearState();return {{"passed",true},{"cases",cases},{"staticPixels",changed},{"waterExact",true},{"dynamicFallbackExact",true}};
}

// A translated textured surface has a known native answer. Current backward
// motion must move OLD color to today's position, never extrapolate old motion.
static JSON HistoryPrimaryCases(ID3D11Device* d,ID3D11DeviceContext* c,const std::vector<uint8_t>& code){
    constexpr UINT W=129,H=65,N=W*H;
    std::vector<uint32_t> now(N,0xff403020u),old(N),dry(N),wet(N,0x00ff0000u);
    for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x)old[y*W+x]=0xff000000u|(x*2)|((y*3)<<8)|(80u<<16);
    std::vector<float> z(N,.8f),mv(N*2),oldmv(N*2);std::vector<uint8_t> mask(N);
    auto current=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,now.data()),historyColor=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,old.data());
    auto water=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,dry.data()),oldWater=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,dry.data());
    auto depth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,z.data()),historyDepth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,z.data());
    auto motion=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,mv.data(),8),oldMotion=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,oldmv.data(),8);
    auto currentMask=Make(d,W,H,DXGI_FORMAT_R8_UINT,mask.data(),1),oldMask=Make(d,W,H,DXGI_FORMAT_R8_UINT,mask.data(),1);
    afw_finished_water::History h;h.parameters.enabled=1;
    afw_finished_water::Appearance a;a.parameters.enabled=2;
    for(UINT i=0;i<4;++i){h.parameters.transform[i*4+i]=h.parameters.inverse[i*4+i]=a.parameters.cameraMotion[i*4+i]=1;
        a.parameters.previousSourceToHistory[i*4+i]=a.parameters.historyToPreviousSource[i*4+i]=1;}
    h.color=historyColor.view.Get();h.depth=historyDepth.view.Get();h.water=oldWater.view.Get();
    h.motion=oldMotion.view.Get();h.cameraMotion=oldMotion.view.Get();h.player=oldMask.view.Get();
    a.motion=motion.view.Get();a.player=currentMask.view.Get();
    Images images{depth.view.Get(),current.view.Get(),water.view.Get(),depth.view.Get(),current.view.Get(),depth.view.Get()};
    afw_finished_water::Detail pass;Check(pass.Prepare(d,code.data(),code.size(),W,H),"history primary prepare");auto p=Params(W,H);p.model=3;
    auto run=[&](bool enabled=true){Check(pass.Execute(p,images,&h,enabled?&a:nullptr),"history primary execute");return Pixels(d,c,pass.Texture());};
    auto checkInterior=[&](const auto& pixels,int shift){for(UINT y=12;y<H-12;++y)for(UINT x=16;x<W-16;++x){
        const UINT at=(y*W+x)*4,expected=old[y*W+x+shift];
        for(UINT channel=0;channel<4;++channel)Check(std::abs(int(pixels[at+channel])-int((expected>>(channel*8))&255))<=1,"primary native correspondence");}};
    UINT cases=0;
    checkInterior(run(),0);++cases;
    for(int shift:{-4,4}){
        for(UINT i=0;i<N;++i)mv[i*2]=float(shift)/W;
        c->UpdateSubresource(motion.texture.Get(),0,nullptr,mv.data(),W*8,0);
        // An old vector in the opposite direction must not change today's mapping.
        std::fill(oldmv.begin(),oldmv.end(),.2f);c->UpdateSubresource(oldMotion.texture.Get(),0,nullptr,oldmv.data(),W*8,0);
        checkInterior(run(),shift);++cases;
    }
    std::fill(mv.begin(),mv.end(),0);c->UpdateSubresource(motion.texture.Get(),0,nullptr,mv.data(),W*8,0);
    // Bridge from previous real-eye coordinates to previous target-eye coords.
    a.parameters.previousSourceToHistory[3]=4.f/W;a.parameters.historyToPreviousSource[3]=-4.f/W;
    checkInterior(run(),2);++cases;a.parameters.previousSourceToHistory[3]=a.parameters.historyToPreviousSource[3]=0;
    for(UINT bad=0;bad<8;++bad){
        if(bad<2){std::fill(mask.begin(),mask.end(),1);c->UpdateSubresource(bad?oldMask.texture.Get():currentMask.texture.Get(),0,nullptr,mask.data(),W,0);}
        if(bad==2){std::fill(z.begin(),z.end(),.4f);c->UpdateSubresource(historyDepth.texture.Get(),0,nullptr,z.data(),W*4,0);}
        if(bad==3)c->UpdateSubresource(oldWater.texture.Get(),0,nullptr,wet.data(),W*4,0);
        if(bad==4)h.parameters.confidence=0;
        if(bad==5){std::fill(mv.begin(),mv.end(),std::numeric_limits<float>::quiet_NaN());c->UpdateSubresource(motion.texture.Get(),0,nullptr,mv.data(),W*8,0);}
        if(bad==6){for(UINT i=0;i<N;++i)mv[i*2]=(i%2)?.1f:-.1f;c->UpdateSubresource(motion.texture.Get(),0,nullptr,mv.data(),W*8,0);}
        if(bad==7){std::fill(now.begin(),now.end(),0x80403020u);c->UpdateSubresource(current.texture.Get(),0,nullptr,now.data(),W*4,0);}
        Check(run()==run(false),"disoccluded ambiguous player stale edge samples fall back to current");++cases;
        std::fill(mask.begin(),mask.end(),0);c->UpdateSubresource(currentMask.texture.Get(),0,nullptr,mask.data(),W,0);c->UpdateSubresource(oldMask.texture.Get(),0,nullptr,mask.data(),W,0);
        std::fill(z.begin(),z.end(),.8f);c->UpdateSubresource(historyDepth.texture.Get(),0,nullptr,z.data(),W*4,0);c->UpdateSubresource(oldWater.texture.Get(),0,nullptr,dry.data(),W*4,0);
        std::fill(mv.begin(),mv.end(),0);c->UpdateSubresource(motion.texture.Get(),0,nullptr,mv.data(),W*8,0);h.parameters.confidence=1;
        std::fill(now.begin(),now.end(),0xff403020u);c->UpdateSubresource(current.texture.Get(),0,nullptr,now.data(),W*4,0);
    }
    std::fill(z.begin(),z.end(),1.f);c->UpdateSubresource(depth.texture.Get(),0,nullptr,z.data(),W*4,0);c->UpdateSubresource(historyDepth.texture.Get(),0,nullptr,z.data(),W*4,0);
    checkInterior(run(),0);++cases;
    std::fill(z.begin(),z.end(),.8f);c->UpdateSubresource(depth.texture.Get(),0,nullptr,z.data(),W*4,0);c->UpdateSubresource(historyDepth.texture.Get(),0,nullptr,z.data(),W*4,0);
    c->UpdateSubresource(water.texture.Get(),0,nullptr,wet.data(),W*4,0);c->UpdateSubresource(oldWater.texture.Get(),0,nullptr,wet.data(),W*4,0);
    Check(run()==run(false),"primary path preserves established water");++cases;
    auto invalid=a;invalid.parameters.historyToPreviousSource[0]=std::numeric_limits<float>::quiet_NaN();
    Check(!pass.Execute(p,images,&h,&invalid)&&!pass.Color(),"invalid bridge fails closed");++cases;
    c->ClearState();return {{"passed",true},{"cases",cases},{"backwardMotionVerified",true},{"waterExact",true}};
}

static JSON HistoryPrimaryWorldCases(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& manifest){
    namespace fw=afw_finished_world;constexpr UINT W=97,H=53,N=W*H;
    auto scatter=Load(manifest.at("world").at(0)),gather=Load(manifest.at("world").at(1)),resolve=Load(manifest.at("historyPrimaryResolve"));
    scatter=Load(manifest.at("historySecondaryWorld").at(0));gather=Load(manifest.at("historySecondaryWorld").at(1));
    auto hs=Load(manifest.at("historyPrimaryWorld").at(0)),hg=Load(manifest.at("historyPrimaryWorld").at(1));
    fw::Programs programs{{scatter.data(),scatter.size()},{gather.data(),gather.size()},{resolve.data(),resolve.size()},
        {hs.data(),hs.size()},{hg.data(),hg.size()},{resolve.data(),resolve.size()}};
    programs.cacheUsability=manifest.value("cacheUsability",false);
    fw::World world;Check(world.Prepare(d,programs,W,H),"primary world prepare");
    std::vector<uint32_t> red(N,0xff000080u),blue(N,0xff800000u),dry(N),wet(N,0x00ff0000u);
    std::vector<float> depths(N,.8f),mv(N*2),zeros(N*2);std::vector<uint8_t> mask(N);
    auto now=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,red.data()),old=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,blue.data());
    auto depth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,depths.data()),oldDepth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,depths.data());
    auto motion=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,mv.data(),8),oldMotion=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,zeros.data(),8);
    auto player=Make(d,W,H,DXGI_FORMAT_R8_UINT,mask.data(),1),water=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,dry.data());
    fw::Parameters p;p.width=p.sourceWidth=W;p.height=p.sourceHeight=H;p.border=2;
    for(UINT i=0;i<4;++i)p.transform[i*4+i]=1;auto hp=p;hp.historical=1;
    fw::Images real{depth.view.Get(),now.view.Get(),player.view.Get()},history{oldDepth.view.Get(),old.view.Get(),player.view.Get(),oldMotion.view.Get(),oldMotion.view.Get()};
    fw::PrimaryEvidence primary;primary.historyFirst=true;for(UINT i=0;i<4;++i)primary.cameraToPrevious[i*4+i]=1;
    primary.motion=motion.view.Get();primary.player=player.view.Get();primary.water=water.view.Get();
    auto run=[&](bool previous=true,const fw::PrimaryEvidence* evidence=nullptr){
        Check(world.Execute(p,real,previous?&hp:nullptr,previous?&history:nullptr,nullptr,nullptr,evidence?evidence:&primary),"primary world execute");
        return Pixels(d,c,world.Color()->texture.Get());};
    auto check=[&](const auto& pixels,uint32_t value){for(UINT y=10;y<H-10;++y)for(UINT x=10;x<W-10;++x)
        Check(memcmp(pixels.data()+(y*W+x)*4,&value,3)==0,"primary world expected ownership color");};
    UINT cases=0;
    check(run(),blue[0]);++cases;
    auto secondary=Pixels(d,c,world.CurrentColor()->texture.Get());UINT skipped=0;
    for(UINT y=10;y<H-10;++y)for(UINT x=10;x<W-10;++x){Check(secondary[(y*W+x)*4+3]==0,"validated history skips secondary color work");++skipped;}
    check(run(false),red[0]);++cases;
    for(UINT test=0;test<6;++test){
        if(test==0||test==1){std::fill(mv.begin(),mv.end(),test?.001f:.1f);c->UpdateSubresource(motion.texture.Get(),0,nullptr,mv.data(),W*8,0);}
        if(test==2)c->UpdateSubresource(water.texture.Get(),0,nullptr,wet.data(),W*4,0);
        if(test==3){std::fill(depths.begin(),depths.end(),.4f);c->UpdateSubresource(oldDepth.texture.Get(),0,nullptr,depths.data(),W*4,0);}
        if(test==4){std::fill(depths.begin(),depths.end(),.4f);c->UpdateSubresource(depth.texture.Get(),0,nullptr,depths.data(),W*4,0);}
        if(test==5){std::fill(mv.begin(),mv.end(),std::numeric_limits<float>::quiet_NaN());c->UpdateSubresource(motion.texture.Get(),0,nullptr,mv.data(),W*8,0);}
        check(run(),test==1||test==2?blue[0]:red[0]);++cases;
        std::fill(depths.begin(),depths.end(),.8f);c->UpdateSubresource(oldDepth.texture.Get(),0,nullptr,depths.data(),W*4,0);c->UpdateSubresource(depth.texture.Get(),0,nullptr,depths.data(),W*4,0);
        std::fill(mv.begin(),mv.end(),0);c->UpdateSubresource(motion.texture.Get(),0,nullptr,mv.data(),W*8,0);c->UpdateSubresource(water.texture.Get(),0,nullptr,dry.data(),W*4,0);
    }
    std::fill(depths.begin(),depths.end(),1);c->UpdateSubresource(oldDepth.texture.Get(),0,nullptr,depths.data(),W*4,0);c->UpdateSubresource(depth.texture.Get(),0,nullptr,depths.data(),W*4,0);
    check(run(),blue[0]);++cases;
    std::fill(depths.begin(),depths.end(),.8f);c->UpdateSubresource(oldDepth.texture.Get(),0,nullptr,depths.data(),W*4,0);c->UpdateSubresource(depth.texture.Get(),0,nullptr,depths.data(),W*4,0);
    // A quarter-pixel footprint at either real-eye frustum boundary still has
    // valid historical target coverage. Missing taps must not draw a seam.
    const float distance=p.nearZ*p.farZ/(p.farZ-.8f*(p.farZ-p.nearZ));
    for(float direction:{-1.f,1.f}){p.transform[3]=direction*2*distance*25.25f/W;check(run(),blue[0]);++cases;}
    p.transform[3]=0;
    auto bad=primary;bad.motion=water.view.Get();Check(!world.Execute(p,real,&hp,&history,nullptr,nullptr,&bad)&&!world.Color(),"invalid primary evidence fails closed");++cases;
    c->ClearState();return {{"passed",true},{"cases",cases},{"nativeHistoryPrimary",true},{"secondaryPixelsSkipped",skipped},{"currentMotionRejectsStaleGeometry",true}};
}
