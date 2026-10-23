// Offline hypothesis test, NOT a production visibility contract. In particular,
// stableTargetDepth is still the base pass's source depth, not proven current
// target-camera depth. A depth-only selector cannot recognize transparent HUD.
std::string WorldRepairExperiment(std::string shader) {
    const std::string helper = R"(
bool KeepSameSurfaceForRepairTest(int2 targetPixel, float targetDepth) {
    float raw = stableTargetDepth[targetPixel];
    if (!isfinite(raw) || raw < 0 || raw > 1) return false;
    float baseDepth = LinearizeDepth(raw) * depthScale;
    // Deliberately explicit experimental tolerance. Do not present this as
    // exact correspondence, or deploy it on aggregate RGB scores alone.
    return abs(baseDepth - targetDepth) <= 0.02 * max(baseDepth, targetDepth);
}
)", point = "output[targetPixel] = sourceColor[tid.xy];",
        filtered = "output[tid.xy] = weightSum > 0.00001 ? colorSum / weightSum : bestColor;";
    const auto anchor = shader.find("bool ProjectSource(");
    if (anchor == std::string::npos) throw std::runtime_error("Missing world projection");
    shader.insert(anchor, helper);
    if (shader.find(point) != std::string::npos)
        ReplaceOne(shader, point, "if (KeepSameSurfaceForRepairTest(targetPixel, targetDepth)) return;\n        " + point);
    else
        ReplaceOne(shader, filtered, "if (KeepSameSurfaceForRepairTest(int2(tid.xy), targetDepth)) return;\n    " + filtered);
    return shader;
}

int SyntheticCompositeRepairTest(const fs::path& provider) {
    const auto sourceText = Embedded(Read(provider), "s_stereoScatterShaderHLSL");
    ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &dev, nullptr, &ctx));
    constexpr uint32_t w = 64, h = 32;
    auto blank = [&](uint32_t fmt, uint32_t bpp) {
        return Dump{{"AFWTEX1",1,36,w,h,fmt,bpp,w*bpp},std::vector<char>(w*h*bpp)};
    };
    auto src = blank(28,4), base = blank(28,4), sd = blank(41,4), bd = blank(41,4), mask = blank(62,1);
    const float nearZ = .1f, farZ = 100, bodyZ = 2, worldZ = 10;
    auto raw = [&](float z) { return (farZ - nearZ*farZ/z)/(farZ-nearZ); };
    auto setDepth = [&](Dump& d, size_t p, float z) { z=raw(z); memcpy(d.bytes.data()+p*4,&z,4); };
    auto paint = [&](Dump& d, size_t p, int r, int g, int b) {
        d.bytes[p*4]=char(r); d.bytes[p*4+1]=char(g); d.bytes[p*4+2]=char(b); d.bytes[p*4+3]=char(255);
    };
    ComPtr<ID3D11Buffer> cb; D3D11_BUFFER_DESC desc{}; desc.ByteWidth=512; desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    Check(dev->CreateBuffer(&desc,nullptr,&cb)); auto* cp=cb.Get(); ctx->CSSetConstantBuffers(0,1,&cp);
    ComPtr<ID3D11SamplerState> sampler; D3D11_SAMPLER_DESC sdesc{};
    sdesc.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR; sdesc.AddressU=sdesc.AddressV=sdesc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sdesc.MaxLOD=D3D11_FLOAT32_MAX; Check(dev->CreateSamplerState(&sdesc,&sampler)); auto* sp=sampler.Get(); ctx->CSSetSamplers(0,1,&sp);
    int failures=0, baselineFailures=0, unavoidableHud=0;
    for (int direction : {-1,1}) for (int visibilityChange : {0,1}) {
        for (uint32_t y=0; y<h; ++y) for (uint32_t x=0; x<w; ++x) {
            const size_t p=y*w+x;
            bool body=x>=24&&x<32&&y>=9&&y<23;
            bool sourceHud=x>=40&&x<44&&y>=2&&y<5;
            bool targetHud=x>=12&&x<16&&y>=2&&y<5;
            bool staleHand=x>=44&&x<48&&y>=12&&y<18;
            mask.bytes[p]=body?1:0;
            paint(src,p,body?255:(sourceHud?160:0),0,body?0:230);
            paint(base,p,staleHand?255:0,targetHud?255:0,staleHand?0:200);
            setDepth(sd,p,body?bodyZ:worldZ);
            // Scenario 1: camera/depth changes behind transparent HUD. Even a
            // visibility-checked world repair has no way to identify those HUD
            // colors from a lighting-player mask and background depth alone.
            setDepth(bd,p,staleHand?bodyZ:(visibilityChange&&y<6?20:worldZ));
        }
        auto colorSource=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,&src);
        auto sourceDepth=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT,&sd);
        auto targetDepth=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT,&bd);
        auto player=Make(dev.Get(),w,h,DXGI_FORMAT_R8_UINT,&mask);
        auto output=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM);
        auto zs=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT);
        auto owner=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT);
        for (int repair : {0,1}) {
            const auto shader=repair?WorldRepairExperiment(sourceText):sourceText;
            auto worldDepthCS=Compile(dev.Get(),shader,"CSDepth"), worldColorCS=Compile(dev.Get(),shader,"CSColor");
            auto bodyDepthCS=Compile(dev.Get(),shader,"CSBodyDepth"), bodyColorCS=Compile(dev.Get(),shader,"CSBodyResolve");
            std::array<float,128> c{};
            c[0]=c[5]=c[10]=c[15]=1; c[3]=direction*.375f;
            c[16]=w;c[17]=h;c[18]=nearZ;c[19]=farZ;
            c[20]=-1+direction*.25f;c[21]=1+direction*.25f;c[22]=1;c[23]=-1;
            c[24]=-1;c[25]=1;c[26]=1;c[27]=-1;c[28]=1;c[29]=1;c[30]=1;c[32]=w;c[33]=h;c[38]=2;
            ctx->UpdateSubresource(output.tex.Get(),0,nullptr,base.bytes.data(),w*4,0);
            const UINT empty[4]={~0u,~0u,~0u,~0u},zero[4]{};
            ctx->ClearUnorderedAccessViewUint(zs.uav.Get(),empty);ctx->ClearUnorderedAccessViewUint(owner.uav.Get(),zero);
            ID3D11ShaderResourceView* srvs[]={colorSource.srv.Get(),sourceDepth.srv.Get(),targetDepth.srv.Get(),nullptr,nullptr,nullptr,nullptr,nullptr,player.srv.Get(),nullptr};
            ID3D11UnorderedAccessView* uavs[]={output.uav.Get(),zs.uav.Get(),owner.uav.Get()};
            ctx->CSSetShaderResources(0,10,srvs);ctx->CSSetUnorderedAccessViews(0,3,uavs,nullptr);
            auto dispatch=[&](ID3D11ComputeShader* cs){ctx->UpdateSubresource(cb.Get(),0,nullptr,c.data(),0,0);
                ctx->CSSetShader(cs,nullptr,0);ctx->Dispatch(w/8,h/8,1);};
            dispatch(worldDepthCS.Get());dispatch(worldColorCS.Get());
            ctx->ClearUnorderedAccessViewUint(zs.uav.Get(),empty);dispatch(bodyDepthCS.Get());c[3]=-c[3];dispatch(bodyColorCS.Get());
            ID3D11ShaderResourceView* ns[10]{};ID3D11UnorderedAccessView* nu[3]{};
            ctx->CSSetShaderResources(0,10,ns);ctx->CSSetUnorderedAccessViews(0,3,nu,nullptr);
            auto result=Readback(dev.Get(),ctx.Get(),output,4);
            int stableChanged=0, ghostUi=0, stale=0, bodyBad=0;
            for(uint32_t y=0;y<h;++y)for(uint32_t x=0;x<w;++x){
                const size_t p=y*w+x;
                if(y>=25&&uint8_t(result.bytes[p*4+2])!=200)++stableChanged;
                if(y<6&&uint8_t(result.bytes[p*4])>0)++ghostUi;
                if(x>=44&&x<48&&y>=12&&y<18&&uint8_t(result.bytes[p*4])>0)++stale;
                // Analytic projected player: 6px eye translation minus 8px
                // asymmetric-FOV offset = -2*direction pixels.
                if(x>=uint32_t(24-2*direction)&&x<uint32_t(32-2*direction)&&y>=9&&y<23)
                    bodyBad+=uint8_t(result.bytes[p*4])!=255||uint8_t(result.bytes[p*4+2])!=0;
            }
            std::cout<<"Composite direction="<<direction<<" visibilityChange="<<visibilityChange<<" repair="<<repair
                <<" stableChanged="<<stableChanged<<" ghostUI="<<ghostUi<<" staleHand="<<stale<<" bodyBad="<<bodyBad<<"\n";
            if(!repair)baselineFailures+=stableChanged>0&&ghostUi>0;
            else {failures+=stableChanged!=0||stale!=0||bodyBad!=0;
                if(!visibilityChange)failures+=ghostUi!=0;else unavoidableHud+=ghostUi>0;}
        }
    }
    if(baselineFailures!=4||unavoidableHud!=2||failures)
        throw std::runtime_error("Composite experiment expectations failed: "+std::to_string(failures));
    std::cout<<"PASS: repair preserves matching surfaces and current hands, clears supported old silhouettes.\n"
        <<"LIMITATION reproduced in BOTH eyes: depth-only repair still transports transparent HUD during visibility changes.\n";
    return 0;
}
