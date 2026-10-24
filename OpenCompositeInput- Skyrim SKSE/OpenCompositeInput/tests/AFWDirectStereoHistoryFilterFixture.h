#pragma once
// Analytic scenes supply independent ground truth. Native target colors never
// enter the renderer. Compare the same geometry/visibility pipeline with only
// the historical color reconstruction kernel changed.
static JSON HistoryFilterCases(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& manifest,const JSON& control){
    namespace fw=afw_finished_world;constexpr UINT W=129,H=97,N=W*H;
    auto scatter=Load(manifest.at("historySecondaryWorld").at(0)),gather=Load(manifest.at("historySecondaryWorld").at(1));
    auto resolve=Load(manifest.at("historyPrimaryResolve")),hs=Load(manifest.at("historyPrimaryWorld").at(0));
    auto hg=Load(manifest.at("historyPrimaryWorld").at(1)),baseline=Load(control);
    fw::Programs programs{{scatter.data(),scatter.size()},{gather.data(),gather.size()},{resolve.data(),resolve.size()},
        {hs.data(),hs.size()},{hg.data(),hg.size()},{resolve.data(),resolve.size()}};
    programs.cacheUsability=manifest.value("cacheUsability",false);
    fw::World candidate,reference;Check(candidate.Prepare(d,programs,W,H),"history filter prepare");
    programs.historyGather={baseline.data(),baseline.size()};Check(reference.Prepare(d,programs,W,H),"history filter reference prepare");
    std::vector<uint32_t> colors(N),current(N,0xff403020u),dry(N);
    std::vector<float> depths(N,.8f),mv(N*2),camera(N*2);std::vector<uint8_t> masks(N);
    auto signal=[](double x,double y){return 128.+38.*std::sin(x*6.283185307179586/6.)+27.*std::cos(y*6.283185307179586/9.)+18.*std::sin((x+y)*6.283185307179586/13.);};
    for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){UINT v=UINT(std::round(signal(x,y)));colors[y*W+x]=0xff000000u|v|(v<<8)|(v<<16);}
    auto now=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,current.data()),old=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,colors.data());
    auto depth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,depths.data()),oldDepth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,depths.data());
    auto motion=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,mv.data(),8),oldMotion=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,mv.data(),8);
    auto cameraMotion=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,camera.data(),8);
    auto mask=Make(d,W,H,DXGI_FORMAT_R8_UINT,masks.data(),1),oldMask=Make(d,W,H,DXGI_FORMAT_R8_UINT,masks.data(),1);
    auto water=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,dry.data());
    fw::Parameters p;p.width=p.sourceWidth=W;p.height=p.sourceHeight=H;p.border=2;
    for(UINT i=0;i<4;++i)p.transform[i*4+i]=1;auto hp=p;hp.historical=1;
    fw::Images real{depth.view.Get(),now.view.Get(),mask.view.Get()},history{oldDepth.view.Get(),old.view.Get(),oldMask.view.Get(),oldMotion.view.Get(),cameraMotion.view.Get()};
    fw::PrimaryEvidence primary;primary.historyFirst=true;for(UINT i=0;i<4;++i)primary.cameraToPrevious[i*4+i]=1;
    primary.motion=motion.view.Get();primary.player=mask.view.Get();primary.water=water.view.Get();
    auto run=[&](fw::World& world){Check(world.Execute(p,real,&hp,&history,nullptr,nullptr,&primary),"history filter execute");return Pixels(d,c,world.Color()->texture.Get());};
    auto compare=[&](){auto a=run(reference),b=run(candidate);
        Check(Pixels(d,c,reference.Depth()->texture.Get())==Pixels(d,c,candidate.Depth()->texture.Get()),"history filter geometry depth byte exact");
        for(UINT i=0;i<N;++i)Check(a[i*4+3]==b[i*4+3],"history filter provenance byte exact");return std::pair{a,b};};
    auto identity=compare();UINT checks=0;
    for(UINT y=12;y<H-12;++y)for(UINT x=12;x<W-12;++x){
        Check(std::abs(int(identity.second[(y*W+x)*4])-int(colors[y*W+x]&255))<=1,"history filter identity native samples");++checks;}
    double oldError=0,newError=0;UINT samples=0;JSON phases=JSON::array();
    for(float dx:{-.75f,-.5f,-.25f,.25f,.5f,.75f}){
        const float dy=dx*.7f;hp.transform[3]=-2*dx/W;hp.transform[7]=2*dy/H;auto [a,b]=compare();double ae=0,be=0;UINT count=0;
        for(UINT y=16;y<H-16;++y)for(UINT x=16;x<W-16;++x){
            double expected=signal(x+dx,y+dy);double da=a[(y*W+x)*4]-expected,db=b[(y*W+x)*4]-expected;ae+=da*da;be+=db*db;++count;
            const int bx=int(std::floor(x+dx)),by=int(std::floor(y+dy));UINT lo=255,hi=0;
            for(int j=0;j<2;++j)for(int i=0;i<2;++i){UINT v=colors[(by+j)*W+bx+i]&255;lo=std::min(lo,v);hi=std::max(hi,v);}
            Check(b[(y*W+x)*4]>=lo&&b[(y*W+x)*4]<=hi,"history filter bounded by local color range");
        }
        oldError+=ae;newError+=be;samples+=count;phases.push_back({{"dx",dx},{"dy",dy},{"baselineRMSE",std::sqrt(ae/count)},{"candidateRMSE",std::sqrt(be/count)}});
    }
    Check(newError<oldError*.64,"history filter improves analytic subpixel reconstruction RMS by at least 20 percent");
    hp.transform[3]=-.5f/W;hp.transform[7]=.5f/H;UINT guards=0;
    for(UINT bad=0;bad<4;++bad){
        UINT x=32,y=40;
        if(bad==0){depths[y*W+x-1]=.4f;c->UpdateSubresource(oldDepth.texture.Get(),0,nullptr,depths.data(),W*4,0);}
        if(bad==1){masks[y*W+x-1]=1;c->UpdateSubresource(oldMask.texture.Get(),0,nullptr,masks.data(),W,0);}
        if(bad==2){mv[(y*W+x)*2]=.1f;c->UpdateSubresource(oldMotion.texture.Get(),0,nullptr,mv.data(),W*8,0);}
        if(bad==3){hp.border=16;x=16;}
        auto [a,b]=compare();Check(memcmp(a.data()+(y*W+x)*4,b.data()+(y*W+x)*4,4)==0,"history filter unsafe footprint retains bilinear exactly");++guards;
        std::fill(depths.begin(),depths.end(),.8f);c->UpdateSubresource(oldDepth.texture.Get(),0,nullptr,depths.data(),W*4,0);
        std::fill(masks.begin(),masks.end(),0);c->UpdateSubresource(oldMask.texture.Get(),0,nullptr,masks.data(),W,0);
        std::fill(mv.begin(),mv.end(),0.f);c->UpdateSubresource(oldMotion.texture.Get(),0,nullptr,mv.data(),W*8,0);hp.border=2;
    }
    Check(Pixels(d,c,old.texture.Get())==std::vector<uint8_t>(reinterpret_cast<uint8_t*>(colors.data()),reinterpret_cast<uint8_t*>(colors.data()+colors.size())),"history filter source immutable");
    for(UINT ramp=0;ramp<2;++ramp){
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){UINT v=ramp?x+y:128;colors[y*W+x]=0xff000000u|v|(v<<8)|(v<<16);}
        c->UpdateSubresource(old.texture.Get(),0,nullptr,colors.data(),W*4,0);auto [a,b]=compare();
        for(UINT y=16;y<H-16;++y)for(UINT x=16;x<W-16;++x){
            double expected=ramp?x+y+.5:128.;
            Check(std::abs(b[(y*W+x)*4]-expected)<=1,"history filter constant and affine ramp preserve brightness and registration");
        }
    }
    c->ClearState();return {{"passed",true},{"identityPixels",checks},{"guardCases",guards},{"phases",phases},{"baselineRMSE",std::sqrt(oldError/samples)},
        {"candidateRMSE",std::sqrt(newError/samples)},{"depthExact",true},{"provenanceExact",true},{"colorRangeBounded",true},{"flatAndRampCases",2},{"nativeTargetInputs",0}};
}
