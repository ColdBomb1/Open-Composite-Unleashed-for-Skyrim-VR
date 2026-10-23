// Offline experiment: preserve an actual same-eye player sample only when
// the current eye supports it or cannot see it. No target oracle is consumed.
// Tolerances are provisional; do not ship without transition/animation tests.
static void HistoryPlayerExperiment(std::string& warp, std::string& stereo, bool unknownOnly = false) {
    // Embedded source files may be CRLF; recorded HLSL is LF.
    warp.erase(std::remove(warp.begin(),warp.end(),'\r'),warp.end());
    stereo.erase(std::remove(stereo.begin(),stereo.end(),'\r'),stereo.end());
    warp = "RWTexture2D<float4> baseSurfaceTest : register(u5);\n" + warp;
    ReplaceOne(warp, "    output[tid.xy] = color;", R"(
    float2 selectedHistoryUV = temporalSampleValid || warpConfidence >= 0.999
        ? parallaxUV : fallbackSourceUV;
    bool unambiguousHistory = temporalSampleValid || warpConfidence >= 0.999
        || warpConfidence <= 0.001;
    bool playerHistory = temporalMode > 0.5 && !stereoSampleUsed
        && unambiguousHistory && IsHistoryPlayer(selectedHistoryUV);
    baseSurfaceTest[tid.xy] = float4(selectedHistoryUV, warpedDepthOutput[tid.xy], playerHistory ? 1.0 : 0.0);
    output[tid.xy] = color;
)");
    stereo = "Texture2D<float4> baseSurfaceTest : register(t10);\n" + stereo;
    const std::string helper = R"(
bool KeepHistoryPlayerTest(int2 targetPixel, float candidateWorldDepth) {
    float4 surface = baseSurfaceTest[targetPixel];
    if (surface.w < 0.5 || sourceBodyMvAvailable < 1.5) return false;
    float targetDepth = LinearizeDepth(surface.z) * depthScale;
    if (!isfinite(targetDepth) || targetDepth <= 0.001
        || candidateWorldDepth < targetDepth * 0.98) return false;
    float2 uv = (float2(targetPixel) + 0.5) / resolution;
    float3 targetPosition = float3(
        lerp(targetFovTanLeft, targetFovTanRight, uv.x) * targetDepth,
        lerp(targetFovTanUp, targetFovTanDown, uv.y) * targetDepth, -targetDepth);
    // This pass's matrix is source->target. Invert its rigid pose, not its FOV.
    float3 sourcePosition = mul(transpose((float3x3)poseDeltaMatrix), targetPosition
        - float3(poseDeltaMatrix[0][3], poseDeltaMatrix[1][3], poseDeltaMatrix[2][3]));
    float expectedDepth = -sourcePosition.z;
    if (expectedDepth <= 0.001) return true;
    float2 sourceUV = float2(
        (sourcePosition.x / expectedDepth - sourceFovTanLeft) / (sourceFovTanRight - sourceFovTanLeft),
        (sourcePosition.y / expectedDepth - sourceFovTanUp) / (sourceFovTanDown - sourceFovTanUp));
    // No source-eye evidence can erase an eye-exclusive temporal hand.
    if (any(sourceUV < 0.0) || any(sourceUV >= 1.0)) return true;
    float2 textureUV = lerp(sourceUV, 1.0-sourceUV, sourceFlip);
    int2 p = clamp(int2(textureUV*depthResolution), int2(0,0), int2(depthResolution)-1);
    float observedDepth = LinearizeDepth(sourceDepth[p]) * depthScale;
    if (!isfinite(observedDepth)) return false;
    float tolerance = expectedDepth * 0.05;
    if (observedDepth < expectedDepth-tolerance) return true; // occluded in source, unknown
    return sourceFirstPersonMask[p] != 0 && abs(observedDepth-expectedDepth) <= tolerance;
}

)";
    ReplaceOne(stereo, "bool ProjectSource(", helper + "bool ProjectSource(");
    if (unknownOnly) ReplaceOne(stereo,
        "return sourceFirstPersonMask[p] != 0 && abs(observedDepth-expectedDepth) <= tolerance;",
        "return false; // Visible current player coverage is owned by the current body pass.");
    ReplaceOne(stereo, "    return true;\n}\n\nbool ProjectBodySource", R"(
    if (KeepHistoryPlayerTest(targetPixel, targetDepth)) return false;
    return true;
}

bool ProjectBodySource)");
}

static int SyntheticHistoryPlayerTest(const fs::path& provider) {
    auto warp=Embedded(Read(provider),"s_warpShaderHLSL");
    auto stereo=Embedded(Read(provider),"s_stereoScatterShaderHLSL");
    HistoryPlayerExperiment(warp,stereo);
    stereo+=R"(
[numthreads(8,8,1)] void CSTest(uint3 tid:SV_DispatchThreadID) {
    if (any(tid.xy >= uint2(resolution))) return;
    output[tid.xy]=float4(KeepHistoryPlayerTest(int2(tid.xy),debugMode)?1:0,0,0,1);
})";
    ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    auto cs=Compile(dev.Get(),stereo,"CSTest");
    auto unknownStereo=stereo;
    ReplaceOne(unknownStereo,
        "return sourceFirstPersonMask[p] != 0 && abs(observedDepth-expectedDepth) <= tolerance;",
        "return false;");
    auto unknownCS=Compile(dev.Get(),unknownStereo,"CSTest");
    constexpr uint32_t w=64,h=32;
    auto blank=[&](uint32_t fmt,uint32_t bpp){return Dump{{"AFWTEX1",1,36,w,h,fmt,bpp,w*bpp},std::vector<char>(w*h*bpp)};};
    auto depths=blank(41,4),masks=blank(62,1),surfaces=blank(2,16);
    auto z=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT),mask=Make(dev.Get(),w,h,DXGI_FORMAT_R8_UINT);
    auto surface=Make(dev.Get(),w,h,DXGI_FORMAT_R32G32B32A32_FLOAT);
    auto result=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM);
    std::array<float,128> c{};c[0]=c[5]=c[10]=c[15]=1;c[16]=w;c[17]=h;c[18]=.1f;c[19]=100;
    c[22]=c[26]=1;c[23]=c[27]=-1;c[24]=-1;c[25]=1;c[28]=1;c[32]=w;c[33]=h;
    auto raw=[&](float linear){return (c[19]-c[18]*c[19]/linear)/(c[19]-c[18]);};
    ComPtr<ID3D11Buffer> cb;D3D11_BUFFER_DESC desc{};desc.ByteWidth=512;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    Check(dev->CreateBuffer(&desc,nullptr,&cb));auto* cp=cb.Get();ctx->CSSetConstantBuffers(0,1,&cp);
    int checks=0;
    for(bool unknownOnly:{false,true})for(int direction:{-1,1})for(int flip:{0,1})for(int scenario=0;scenario<8;++scenario) {
        const char* labels[]={"supported hand","revealed background","source occluded","different hand depth",
            "nearer world","eye exclusive","no temporal ownership","no current mask contract"};
        c[3]=direction*.125f;c[20]=-1+direction*.125f;c[21]=1+direction*.125f;
        c[35]=float(flip);c[38]=scenario==7?0:2;c[31]=scenario==4?1:10;
        int tx=scenario==5?(direction>0?63:0):24,ty=7;
        int sx=tx+direction*2,sy=flip?int(h)-1-ty:ty;
        const float observed=scenario==1||scenario==3?10:(scenario==2?1:2);
        const float d=raw(observed);const float record[4]={.5f,.5f,raw(2),scenario==6?0.0f:1.0f};
        std::fill(masks.bytes.begin(),masks.bytes.end(),0);
        if(sx>=0&&sx<int(w)&&scenario!=1&&scenario!=2)masks.bytes[sy*w+sx]=1;
        for(size_t p=0;p<w*h;++p){memcpy(depths.bytes.data()+p*4,&d,4);memcpy(surfaces.bytes.data()+p*16,record,16);}
        ctx->UpdateSubresource(z.tex.Get(),0,nullptr,depths.bytes.data(),w*4,0);
        ctx->UpdateSubresource(mask.tex.Get(),0,nullptr,masks.bytes.data(),w,0);
        ctx->UpdateSubresource(surface.tex.Get(),0,nullptr,surfaces.bytes.data(),w*16,0);
        ctx->UpdateSubresource(cb.Get(),0,nullptr,c.data(),0,0);
        ID3D11ShaderResourceView* srvs[11]{};srvs[1]=z.srv.Get();srvs[8]=mask.srv.Get();srvs[10]=surface.srv.Get();
        auto* uav=result.uav.Get();ctx->CSSetShaderResources(0,11,srvs);ctx->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
        ctx->CSSetShader(unknownOnly?unknownCS.Get():cs.Get(),nullptr,0);ctx->Dispatch(w/8,h/8,1);
        ID3D11ShaderResourceView* ns[11]{};ID3D11UnorderedAccessView* nu[1]{};
        ctx->CSSetShaderResources(0,11,ns);ctx->CSSetUnorderedAccessViews(0,1,nu,nullptr);
        const auto got=Readback(dev.Get(),ctx.Get(),result,4);
        bool keep=uint8_t(got.bytes[(ty*w+tx)*4])>0;
        bool expected=(!unknownOnly&&scenario==0)||scenario==2||scenario==5;
        if(keep!=expected)throw std::runtime_error(std::string("History visibility failed: ")+labels[scenario]
            +" direction="+std::to_string(direction)+" flip="+std::to_string(flip)
            +" unknownOnly="+std::to_string(unknownOnly));
        ++checks;
    }
    std::cout<<"PASS: "<<checks<<" history-player visibility cases, both experiment policies and stereo directions/V flips; "
        <<"supported/removed/occluded/eye-exclusive surfaces, nearer world and missing ownership.\n";
    return 0;
}
