// An analytic grazing plane with independently shifted history sampling.
// Distinct source colors expose erroneous switches to the other eye. Neither
// expected depth nor expected color is derived from the reconstruction shader.
static JSON PlanarHistoryCases(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& manifest){
    namespace fw=afw_finished_world;constexpr UINT W=97,H=53,N=W*H;
    auto scatter=Load(manifest.at("historySecondaryWorld").at(0)),gather=Load(manifest.at("historySecondaryWorld").at(1));
    auto hs=Load(manifest.at("historyPrimaryWorld").at(0)),hg=Load(manifest.at("historyPrimaryWorld").at(1));
    auto resolve=Load(manifest.at("historyPrimaryResolve"));
    fw::Programs programs{{scatter.data(),scatter.size()},{gather.data(),gather.size()},{resolve.data(),resolve.size()},
        {hs.data(),hs.size()},{hg.data(),hg.size()},{resolve.data(),resolve.size()}};
    programs.cacheUsability=manifest.value("cacheUsability",false);
    fw::World world;Check(world.Prepare(d,programs,W,H),"sloped plane prepare");
    std::vector<uint32_t> red(N,0xff000080u),blue(N,0xff800000u),wet(N,0x00ff0000u);
    std::vector<float> nowZ(N),oldZ(N),motion(N*2),zero(N*2);std::vector<uint8_t> mask(N);
    auto now=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,red.data()),old=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,blue.data());
    auto depth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,nowZ.data()),oldDepth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,oldZ.data());
    auto mv=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,motion.data(),8),camera=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,zero.data(),8);
    auto player=Make(d,W,H,DXGI_FORMAT_R8_UINT,mask.data(),1),water=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,wet.data());
    fw::Parameters p;p.width=p.sourceWidth=W;p.height=p.sourceHeight=H;p.border=2;
    for(UINT i=0;i<4;++i)p.transform[i*4+i]=1;auto hp=p;hp.historical=1;
    fw::Images real{depth.view.Get(),now.view.Get(),player.view.Get()},history{oldDepth.view.Get(),old.view.Get(),player.view.Get(),camera.view.Get(),camera.view.Get()};
    fw::PrimaryEvidence evidence;evidence.historyFirst=true;evidence.motion=mv.view.Get();evidence.player=player.view.Get();evidence.water=water.view.Get();
    for(UINT i=0;i<4;++i)evidence.cameraToPrevious[i*4+i]=1;
    UINT cases=0,checked=0;float maxDepthError=0;
    for(float direction:{-1.f,1.f})for(float shift:{.2f,.4f,.6f,.8f})for(UINT mode=0;mode<4;++mode){
        const float dx=.35f,dy=shift,slopeX=direction*.000013f,slopeY=direction*.000070f;
        hp.transform[3]=2*dx/W;hp.transform[7]=-2*dy/H;
        auto plane=[&](float x,float y){return .9975f+slopeX*(x-W*.5f)+slopeY*(y-H*.5f);};
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){
            oldZ[y*W+x]=plane(x,y);nowZ[y*W+x]=plane(x-dx,y-dy)+(mode==2?.0007f:mode==3?-.0007f:0);
        }
        std::fill(motion.begin(),motion.end(),mode==1?.1f:0);
        c->UpdateSubresource(depth.texture.Get(),0,nullptr,nowZ.data(),W*4,0);
        c->UpdateSubresource(oldDepth.texture.Get(),0,nullptr,oldZ.data(),W*4,0);
        c->UpdateSubresource(mv.texture.Get(),0,nullptr,motion.data(),W*8,0);
        Check(world.Execute(p,real,&hp,&history,nullptr,nullptr,&evidence),"sloped plane execute");
        auto pixels=Pixels(d,c,world.Color()->texture.Get()),z=Pixels(d,c,world.Depth()->texture.Get());
        const uint32_t expected=mode?red[0]:blue[0];
        for(UINT y=12;y<H-12;++y)for(UINT x=12;x<W-12;++x){
            const auto i=y*W+x;Check(memcmp(pixels.data()+i*4,&expected,3)==0,"sloping plane must not switch eye color; moving/displaced surfaces must use current");
            float actual;memcpy(&actual,z.data()+i*4,4);const float error=std::abs(actual-nowZ[i]);
            maxDepthError=std::max(maxDepthError,error);Check(error<8*std::numeric_limits<float>::epsilon(),"sloping plane depth is unbiased");++checked;
        }
        ++cases;
    }
    c->ClearState();return {{"passed",true},{"cases",cases},{"pixels",checked},{"maxDepthError",maxDepthError},
        {"movingAndDisplacedSurfacesRejected",true},{"nativeTargetInputs",0}};
}
