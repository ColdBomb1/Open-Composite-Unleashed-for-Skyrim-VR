// Included by AFWRuntimeReplay.cpp: exercises the actual embedded shaders.
// Synthetic ownership/depth has an analytic stereo projection. No native
// target, segmentation estimate, or game screenshot is an input to these tests.
int SyntheticPlayerRoutingTest(const fs::path& provider) {
    const auto cpp = Read(provider);
    const auto stereo = Embedded(cpp, "s_stereoScatterShaderHLSL");
    const auto warp = Embedded(cpp, "s_warpShaderHLSL");
    ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    auto bodyDepthCS=Compile(dev.Get(),stereo,"CSBodyDepth");
    auto bodyColorCS=Compile(dev.Get(),stereo,"CSBodyResolve");
    auto worldDepthCS=Compile(dev.Get(),stereo,"CSDepth");
    auto worldColorCS=Compile(dev.Get(),stereo,"CSColor");
    auto baseCS=Compile(dev.Get(),warp,"CSMain");
    constexpr uint32_t w=64,h=32;
    auto dump = [&](uint32_t format,uint32_t bpp) {
        return Dump{{"AFWTEX1",1,36,w,h,format,bpp,w*bpp},std::vector<char>(w*h*bpp)};
    };
    auto colors=dump(28,4), depths=dump(41,4), mask=dump(62,1), motions=dump(16,8), guide=dump(16,8);
    const float nearZ=.1f,farZ=100,bodyZ=2,worldZ=10;
    auto raw = [&](float z) { return (farZ-nearZ*farZ/z)/(farZ-nearZ); };
    for(uint32_t y=0;y<h;y++)for(uint32_t x=0;x<w;x++) {
        const size_t p=y*w+x; const bool body=x>=24&&x<32&&y>=7&&y<23;
        mask.bytes[p]=body?1:0;
        colors.bytes[p*4+(body?0:2)]=char(255);colors.bytes[p*4+3]=char(255);
        float z=raw(body?bodyZ:worldZ);memcpy(depths.bytes.data()+4*p,&z,4);
        float mv=body?0:3.0f/w;memcpy(motions.bytes.data()+8*p,&mv,4);
        mv=3.0f/w;memcpy(guide.bytes.data()+8*p,&mv,4);
    }
    auto source=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,&colors);
    auto depth=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT,&depths);
    auto fp=Make(dev.Get(),w,h,DXGI_FORMAT_R8_UINT,&mask);
    auto game=Make(dev.Get(),w,h,DXGI_FORMAT_R32G32_FLOAT,&motions);
    auto otherMV=Make(dev.Get(),w,h,DXGI_FORMAT_R32G32_FLOAT,&guide);
    auto color=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM);
    auto zbuffer=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT);
    auto owner=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT);
    auto motionOut=Make(dev.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT);
    auto depthOut=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT);
    std::array<float,128> c{};
    c[0]=c[5]=c[10]=c[15]=1;c[16]=w;c[17]=h;c[18]=nearZ;c[19]=farZ;
    c[20]=c[24]=-1;c[21]=c[25]=1;c[22]=c[26]=1;c[23]=c[27]=-1;
    c[28]=1;c[29]=1;c[32]=w;c[33]=h;c[38]=2;
    ComPtr<ID3D11Buffer> cb;D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth=sizeof(c);cbd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    Check(dev->CreateBuffer(&cbd,nullptr,&cb));auto* cp=cb.Get();ctx->CSSetConstantBuffers(0,1,&cp);
    ComPtr<ID3D11SamplerState> sampler;D3D11_SAMPLER_DESC sd{};
    sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD=D3D11_FLOAT32_MAX;Check(dev->CreateSamplerState(&sd,&sampler));auto* sp=sampler.Get();
    ctx->CSSetSamplers(0,1,&sp);
    auto dispatch=[&](ID3D11ComputeShader* cs){ctx->UpdateSubresource(cb.Get(),0,nullptr,c.data(),0,0);
        ctx->CSSetShader(cs,nullptr,0);ctx->Dispatch(w/8,h/8,1);};
    auto unbind=[&](){ID3D11ShaderResourceView* s[10]{};ID3D11UnorderedAccessView* u[4]{};
        ctx->CSSetShaderResources(0,10,s);ctx->CSSetUnorderedAccessViews(0,4,u,nullptr);};
    int failures=0;
    // Both eye directions, reversed-V source, joystick idle/active, and empty
    // masks. A fractional shift also puts bilinear color across the silhouette.
    for(int direction:{-1,1})for(int flip:{0,1})for(int moving:{0,1})for(int emptyMask:{0,1}) {
        auto currentMask=mask;if(emptyMask)std::fill(currentMask.bytes.begin(),currentMask.bytes.end(),0);
        ctx->UpdateSubresource(fp.tex.Get(),0,nullptr,currentMask.bytes.data(),w,0);
        const float pixelShift=direction*6.25f, fovOffset=direction*.25f;
        c[3]=pixelShift*2*bodyZ/w;c[20]=-1+fovOffset;c[21]=1+fovOffset;
        c[30]=float(moving);c[35]=float(flip);c[38]=2;
        const UINT noDepth[4]={~0u,~0u,~0u,~0u},zero[4]{};const float green[4]={0,1,0,1};
        ctx->ClearUnorderedAccessViewUint(zbuffer.uav.Get(),noDepth);
        ctx->ClearUnorderedAccessViewUint(owner.uav.Get(),zero);
        ctx->ClearUnorderedAccessViewFloat(color.uav.Get(),green);
        ID3D11ShaderResourceView* srvs[]={source.srv.Get(),depth.srv.Get(),depth.srv.Get(),nullptr,nullptr,nullptr,nullptr,nullptr,fp.srv.Get(),nullptr};
        ID3D11UnorderedAccessView* uavs[]={color.uav.Get(),zbuffer.uav.Get(),owner.uav.Get()};
        ctx->CSSetShaderResources(0,10,srvs);ctx->CSSetUnorderedAccessViews(0,3,uavs,nullptr);
        dispatch(bodyDepthCS.Get());c[3]=-c[3];dispatch(bodyColorCS.Get());unbind();
        auto coverage=Readback(dev.Get(),ctx.Get(),zbuffer,4),result=Readback(dev.Get(),ctx.Get(),color,4);
        std::vector<bool> expected(w*h,false);
        if(!emptyMask)for(int y=7;y<23;y++)for(int x=24;x<32;x++) {
            int tx=int(std::floor(x+.5f+pixelShift-fovOffset*w/2));
            int ty=flip?int(h)-1-y:y;expected[ty*w+tx]=true;
        }
        int extra=0,missing=0,contaminated=0;
        for(size_t p=0;p<w*h;p++) {
            uint32_t packed;memcpy(&packed,coverage.bytes.data()+4*p,4);
            const bool covered=packed!=~0u;
            extra+=covered&&!expected[p];missing+=!covered&&expected[p];
            if(expected[p])contaminated+=uint8_t(result.bytes[p*4])!=255
                ||uint8_t(result.bytes[p*4+1])!=0||uint8_t(result.bytes[p*4+2])!=0;
        }
        std::cout<<"Player stereo direction="<<direction<<" flip="<<flip<<" inputMotion="<<moving
            <<" empty="<<emptyMask<<" extra="<<extra<<" missing="<<missing<<" contaminated="<<contaminated<<"\n";
        failures+=(extra||missing||contaminated)?1:0;
        if(!emptyMask) {
            c[3]=-c[3]; // Restore the source -> target transform for world passes.
            ctx->ClearUnorderedAccessViewUint(zbuffer.uav.Get(),noDepth);
            ctx->ClearUnorderedAccessViewFloat(color.uav.Get(),green);
            ctx->CSSetShaderResources(0,10,srvs);ctx->CSSetUnorderedAccessViews(0,3,uavs,nullptr);
            dispatch(worldDepthCS.Get());dispatch(worldColorCS.Get());unbind();
            const auto world=Readback(dev.Get(),ctx.Get(),color,4);int playerLeak=0;
            for(size_t p=0;p<w*h;p++)playerLeak+=uint8_t(world.bytes[p*4])!=0;
            std::cout<<"World stage player-color leaks: "<<playerLeak<<"\n";
            failures+=playerLeak?1:0;
        }
    }
    ctx->UpdateSubresource(fp.tex.Get(),0,nullptr,mask.bytes.data(),w,0);
    c.fill(0);c[0]=c[5]=c[10]=c[15]=1;c[16]=w;c[17]=h;c[18]=nearZ;c[19]=farZ;
    c[20]=c[24]=c[40]=-1;c[21]=c[25]=c[41]=1;c[22]=c[26]=c[42]=1;c[23]=c[27]=c[43]=-1;
    c[28]=1;c[29]=3;c[32]=w;c[33]=h;c[38]=1;c[39]=1;c[46]=1;c[47]=1;c[124]=1;
    ID3D11ShaderResourceView* bs[]={source.srv.Get(),otherMV.srv.Get(),depth.srv.Get(),nullptr,game.srv.Get(),nullptr,nullptr,nullptr,fp.srv.Get(),nullptr};
    ID3D11UnorderedAccessView* bu[]={color.uav.Get(),nullptr,motionOut.uav.Get(),depthOut.uav.Get()};
    ctx->CSSetShaderResources(0,10,bs);ctx->CSSetUnorderedAccessViews(0,4,bu,nullptr);
    dispatch(baseCS.Get());unbind();auto result=Readback(dev.Get(),ctx.Get(),color,4);
    const auto hand=(15*w+30)*4,ghost=(15*w+22)*4;
    const bool handOK=uint8_t(result.bytes[hand])==255&&uint8_t(result.bytes[hand+2])==0;
    const bool ghostOK=uint8_t(result.bytes[ghost])==0&&uint8_t(result.bytes[ghost+2])==255;
    std::cout<<"Base history player uses raw hand MV: "<<handOK<<"; displaced world-MV hand rejected: "<<ghostOK<<"\n";
    failures+=!handOK;failures+=!ghostOK;
    // Deliberately mark every current-other-eye texel as player: not a game
    // scene, but it proves the initial world gather cannot steal that layer.
    // Source depth discontinuities activate the gather; output must exactly
    // match the same dispatch with stereo disabled (native target stays null).
    Dump fullMask=mask;std::fill(fullMask.bytes.begin(),fullMask.bytes.end(),1);
    ctx->UpdateSubresource(fp.tex.Get(),0,nullptr,fullMask.bytes.data(),w,0);
    c[124]=0;c[125]=1;c[122]=1;c[123]=.87f;
    c[84]=c[89]=c[94]=c[99]=1;c[100]=c[105]=c[110]=c[115]=1;
    c[116]=-1;c[117]=1;c[118]=1;c[119]=-1;
    bs[6]=source.srv.Get();bs[7]=depth.srv.Get();bs[8]=nullptr;bs[9]=fp.srv.Get();
    // Compare with these identical motion/mask flags; only stereoMode changes.
    c[122]=0;ctx->CSSetShaderResources(0,10,bs);ctx->CSSetUnorderedAccessViews(0,4,bu,nullptr);
    dispatch(baseCS.Get());unbind();const auto noStereo=Readback(dev.Get(),ctx.Get(),color,4);
    c[122]=1;ctx->CSSetShaderResources(0,10,bs);ctx->CSSetUnorderedAccessViews(0,4,bu,nullptr);
    dispatch(baseCS.Get());unbind();const auto noPlayerGather=Readback(dev.Get(),ctx.Get(),color,4);
    const double gatherDelta=RGBMAE(noStereo,noPlayerGather);
    std::cout<<"Initial world gather delta with all source pixels player-owned: "<<gatherDelta<<"\n";
    failures+=gatherDelta!=0;
    if(failures)throw std::runtime_error("Player routing regressions: "+std::to_string(failures));
    std::cout<<"PASS: analytic player ownership, rest/motion, empty coverage, both stereo directions and V flip\n";
    return 0;
}
