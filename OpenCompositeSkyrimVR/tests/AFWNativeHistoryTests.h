#pragma once
#include <limits>
// Textured background + disjoint per-eye hand silhouettes. Unlike the original
// flat-blue hand fixture, dispatch BOTH real world scatter passes between the
// backward warp and native composition. No algorithm substitutions in HLSL.
static unsigned TestNativeHistoryGeometry(ID3D11Device* dev, ID3D11DeviceContext* ctx,
    const std::string& shader);
static unsigned TestNativeHistoryClearDepth(ID3D11Device* dev, ID3D11DeviceContext* ctx,
    const std::string& shader);
static unsigned TestNativeHistoryPriority(ID3D11Device* dev, ID3D11DeviceContext* ctx,
    const std::string& shader, const std::string& stereoShader) {
    const auto warp=Compile(dev,shader,"CSMain"),hands=Compile(dev,shader,"CSNativeHands");
    const auto scatterDepth=Compile(dev,stereoShader,"CSDepth"),scatterColor=Compile(dev,stereoShader,"CSColor");
    constexpr UINT W=37,H=23;unsigned checks=0;
    auto require=[&](bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);};
    auto input=[&](DXGI_FORMAT fmt,unsigned bpp,const void* bytes){
        Dump d{{"AFWTEX1",1,36,W,H,unsigned(fmt),bpp,W*bpp},{}};
        d.bytes.resize(W*H*bpp);memcpy(d.bytes.data(),bytes,d.bytes.size());return Make(dev,W,H,fmt,&d);};
    auto close=[](const float* a,const std::array<float,4>& b){
        for(int c=0;c<4;++c)if(std::abs(a[c]-b[c])>0.00005f)return false;return true;};
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;Check(dev->CreateSamplerState(&sd,&sampler));
    // Stationary and both signs of camera reprojection; both eye parities.
    for(int eye=0;eye<2;++eye)for(int cameraShift:{0,-2,2})for(float sourceAlpha:{0.f,.25f,.5f,1.f}) {
        std::vector<std::array<float,4>> old(W*H),native(W*H),other(W*H);
        std::vector<float> oldZ(W*H,.98f),nativeZ(W*H,.98f),otherZ(W*H,.98f);
        std::vector<uint8_t> oldMask(W*H),nativeMask(W*H),otherMask(W*H);
        std::vector<std::array<float,2>> mv(W*H,{{0,0}});
        const int stereoShift=eye?-4:4;
        for(int y=0;y<int(H);++y)for(int x=0;x<int(W);++x){const int i=y*W+x;
            old[i]={float(x%5)/5.f,float(y%7)/7.f,.2f+float((x+y)%3)/10.f,1};
            const bool historicalHand=x>=13&&x<20&&y>=6&&y<16;
            if(historicalHand){oldMask[i]=255;oldZ[i]=.3f;old[i]={1,0,0,1};}
            const bool currentHand=x>=(eye?29:2)&&x<(eye?35:8)&&y>=4&&y<19;
            nativeMask[i]=currentHand?255:0;nativeZ[i]=currentHand?.3f:.98f;
            // A newly visible solid surface MUST reject the old background.
            if(x>=22&&x<25&&y>=7&&y<14&&!currentHand)nativeZ[i]=.94f;
            native[i]=currentHand?std::array<float,4>{0,.6f,float(y)/H,1}:std::array<float,4>{1,1,0,1};
            otherMask[i]=(x>=(eye?22:8)&&x<(eye?25:11)&&y>=4&&y<19)?255:0;
            other[i]=otherMask[i]?std::array<float,4>{1,0,1,sourceAlpha}:std::array<float,4>{.1f,float(x)/W,.8f,sourceAlpha};
        }
        for(int y=0;y<int(H);++y)for(int x=0;x<int(W);++x){const int tx=x+stereoShift;
            if(tx>=0&&tx<int(W))otherZ[y*W+x]=nativeZ[y*W+tx];}
        auto history=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,old.data());
        auto target=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,native.data());
        auto otherColor=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,other.data());
        auto historyDepth=input(DXGI_FORMAT_R32_FLOAT,4,oldZ.data()),currentDepth=input(DXGI_FORMAT_R32_FLOAT,4,nativeZ.data());
        auto otherDepth=input(DXGI_FORMAT_R32_FLOAT,4,otherZ.data());
        auto hm=input(DXGI_FORMAT_R8_UINT,1,oldMask.data()),nm=input(DXGI_FORMAT_R8_UINT,1,nativeMask.data()),om=input(DXGI_FORMAT_R8_UINT,1,otherMask.data());
        auto motion=input(DXGI_FORMAT_R32G32_FLOAT,8,mv.data());
        auto color=Make(dev,W,H,DXGI_FORMAT_R32G32B32A32_FLOAT),outZ=Make(dev,W,H,DXGI_FORMAT_R32_FLOAT);
        auto outMV=Make(dev,W,H,DXGI_FORMAT_R32G32_FLOAT),atomicDepth=Make(dev,W,H,DXGI_FORMAT_R32_UINT);
        auto ownership=Make(dev,W,H,DXGI_FORMAT_R32_UINT);
        std::array<float,128> cb{};for(int i:{0,5,10,15,52,57,62,67})cb[i]=1;
        cb[16]=W;cb[17]=H;cb[18]=.1f;cb[19]=100;
        cb[20]=cb[23]=cb[24]=cb[27]=-1;cb[21]=cb[22]=cb[25]=cb[26]=1;
        cb[28]=1;cb[29]=8;cb[32]=W;cb[33]=H;cb[39]=1;cb[124]=cb[125]=cb[126]=cb[127]=1;
        cb[64]=2.f*cameraShift/W; // column-major current -> history projection
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(cb);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init{cb.data(),0,0};ComPtr<ID3D11Buffer> buffer;Check(dev->CreateBuffer(&bd,&init,&buffer));
        ID3D11ShaderResourceView* srvs[13]{history.srv.Get(),nullptr,historyDepth.srv.Get(),target.srv.Get(),nullptr,nullptr,
            otherColor.srv.Get(),otherDepth.srv.Get(),hm.srv.Get(),om.srv.Get(),nm.srv.Get(),currentDepth.srv.Get(),motion.srv.Get()};
        ID3D11UnorderedAccessView* uavs[4]{color.uav.Get(),nullptr,outMV.uav.Get(),outZ.uav.Get()};
        auto* s=sampler.Get();auto* b=buffer.Get();
        auto bindWarp=[&]{ctx->CSSetSamplers(0,1,&s);ctx->CSSetConstantBuffers(0,1,&b);
            ctx->CSSetShaderResources(0,13,srvs);ctx->CSSetUnorderedAccessViews(0,4,uavs,nullptr);};
        bindWarp();ctx->CSSetShader(warp.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);ctx->ClearState();
        const auto before=Readback(dev,ctx,color,16);
        auto scb=cb;scb[24]+=2.f*stereoShift/W;scb[25]+=2.f*stereoShift/W;
        scb[29]=0;scb[30]=1;scb[31]=1;scb[38]=scb[39]=2;
        ctx->UpdateSubresource(buffer.Get(),0,nullptr,scb.data(),0,0);
        UINT empty[4]{UINT_MAX,UINT_MAX,UINT_MAX,UINT_MAX};ctx->ClearUnorderedAccessViewUint(atomicDepth.uav.Get(),empty);
        ID3D11ShaderResourceView* stereoSRVs[10]{otherColor.srv.Get(),otherDepth.srv.Get(),outZ.srv.Get(),nullptr,nullptr,nullptr,nullptr,
            historyDepth.srv.Get(),om.srv.Get(),hm.srv.Get()};
        ID3D11UnorderedAccessView* stereoUAVs[3]{color.uav.Get(),atomicDepth.uav.Get(),ownership.uav.Get()};
        ctx->CSSetShaderResources(0,10,stereoSRVs);ctx->CSSetUnorderedAccessViews(0,3,stereoUAVs,nullptr);
        ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetSamplers(0,1,&s);
        ctx->CSSetShader(scatterDepth.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);
        ctx->CSSetShader(scatterColor.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);ctx->ClearState();
        const auto after=Readback(dev,ctx,color,16);
        unsigned protectedCount=0,filledCount=0,occludedCount=0;
        for(int y=1;y<int(H)-1;++y)for(int x=1;x<int(W)-1;++x){int i=y*W+x;
            if(nativeMask[i])continue;
            float pre[4],post[4];memcpy(pre,before.bytes.data()+i*16,16);memcpy(post,after.bytes.data()+i*16,16);
            const int hx=x+cameraShift,sx=x-stereoShift;
            const bool visibleHistory=hx>=0&&hx<int(W)&&!oldMask[y*W+hx]&&nativeZ[i]==oldZ[y*W+hx];
            if(visibleHistory){++protectedCount;require(close(pre,old[y*W+hx]),"same-eye world lookup/depth validation wrong");
                require(close(post,old[y*W+hx]),"opposite eye overwrote valid same-eye textured history");}
            else {++occludedCount;require(pre[3]==0,"occluded/OOB history incorrectly marked valid");
                if(sx>=0&&sx<int(W)&&!otherMask[y*W+sx]){++filledCount;
                    auto expected=other[y*W+sx];expected[3]=1;
                    require(close(post,expected),"stereo fill did not establish opaque internal ownership independently of game alpha");}}
        }
        require(protectedCount>400&&filledCount>20&&occludedCount>30,"fixture did not exercise all ownership routes");
        ctx->UpdateSubresource(buffer.Get(),0,nullptr,cb.data(),0,0);bindWarp();
        ctx->CSSetShader(hands.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);ctx->ClearState();
        const auto composed=Readback(dev,ctx,color,16);
        for(unsigned i=0;i<W*H;++i)if(nativeMask[i]){float c[4];memcpy(c,composed.bytes.data()+i*16,16);
            require(close(c,native[i]),"history priority moved/filtered the current native hand");}
        // A filled world hole is no longer unknown. Final native composition
        // must not replace its RGB with spatial history merely because the
        // original game's color alpha was zero or fractional.
        for(int y=1;y<int(H)-1;++y)for(int x=1;x<int(W)-1;++x){const int i=y*W+x,sx=x-stereoShift;
            float pre[4],c[4];memcpy(pre,before.bytes.data()+i*16,16);memcpy(c,composed.bytes.data()+i*16,16);
            if(!nativeMask[i]&&pre[3]==0&&sx>=0&&sx<int(W)&&!otherMask[y*W+sx]){
                auto expected=other[y*W+sx];expected[3]=1;
                require(close(c,expected),"native composition overwrote a successful stereo fill using source alpha as coverage");}}

        // Non-native legacy stereo must retain the original source alpha.
        // Reuse exactly the same valid geometry, but disable history ownership.
        scb[31]=0;ctx->UpdateSubresource(buffer.Get(),0,nullptr,scb.data(),0,0);
        ctx->ClearUnorderedAccessViewUint(atomicDepth.uav.Get(),empty);
        ctx->CSSetShaderResources(0,10,stereoSRVs);ctx->CSSetUnorderedAccessViews(0,3,stereoUAVs,nullptr);
        ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetSamplers(0,1,&s);
        ctx->CSSetShader(scatterDepth.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);
        ctx->CSSetShader(scatterColor.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);ctx->ClearState();
        const auto legacy=Readback(dev,ctx,color,16);
        for(int y=1;y<int(H)-1;++y)for(int x=1;x<int(W)-1;++x){const int i=y*W+x,sx=x-stereoShift;
            if(sx<0||sx>=int(W)||otherMask[y*W+sx]||otherZ[y*W+sx]<.87f)continue;
            float c[4];memcpy(c,legacy.bytes.data()+i*16,16);
            require(close(c,other[y*W+sx]),"native ownership fix changed legacy stereo RGB or alpha");}
    }
    return checks+TestNativeHistoryGeometry(dev,ctx,shader)+TestNativeHistoryClearDepth(dev,ctx,shader);
}

// Independent CPU projective/bilinear reference, including a real yaw
// homography with varying homogeneous W and fractional-pixel sampling.
static unsigned TestNativeHistoryGeometry(ID3D11Device* dev, ID3D11DeviceContext* ctx,
    const std::string& shader) {
    auto warp=Compile(dev,shader,"CSMain");constexpr UINT W=37,H=23;unsigned checks=0;
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;Check(dev->CreateSamplerState(&sd,&sampler));
    auto require=[&](bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);};
    auto input=[&](DXGI_FORMAT fmt,unsigned bpp,const void* bytes){
        Dump d{{"AFWTEX1",1,36,W,H,unsigned(fmt),bpp,W*bpp},{}};
        d.bytes.resize(W*H*bpp);memcpy(d.bytes.data(),bytes,d.bytes.size());return Make(dev,W,H,fmt,&d);};
    for(int scenario=0;scenario<6;++scenario){
        std::array<float,128> cb{};for(int i:{0,5,10,15,52,57,62,67})cb[i]=1;
        cb[16]=W;cb[17]=H;cb[18]=.1f;cb[19]=100;cb[32]=W;cb[33]=H;
        cb[39]=cb[124]=cb[126]=cb[127]=1;
        auto* matrix=cb.data()+52;
        if(scenario==0)matrix[12]=.37f*2/W;
        const float a=100.f/99.9f;
        if(scenario==1||scenario==2){float angle=scenario==1?.025f:-.025f;
            matrix[0]=std::cos(angle);matrix[2]=-a*std::sin(angle);matrix[3]=-std::sin(angle);
            matrix[12]=std::sin(angle);matrix[14]=a*(std::cos(angle)-1);matrix[15]=std::cos(angle);}
        if(scenario==3)matrix[15]=0;
        if(scenario==4)matrix[15]=-1;
        if(scenario==5)matrix[0]=std::numeric_limits<float>::quiet_NaN();
        std::vector<std::array<float,4>> colors(W*H);std::vector<float> depth(W*H,.98f),targetZ(W*H,.98f);
        std::vector<uint8_t> oldMask(W*H),targetMask(W*H);
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){auto i=y*W+x;
            colors[i]={float(x%5)/5,float(y%7)/7,float((x+y)%3)/3,1};
            oldMask[i]=(x==17&&y>5&&y<18)?255:0;
            if(x==18&&y>5&&y<18)depth[i]=.3f; // reject mismatched-depth interpolation taps
            if((scenario==1||scenario==2)){float tz=matrix[3]*(2.f*(x+.5f)/W-1)+matrix[15];
                targetZ[i]=.98f*tz-a*(tz-1);}
        }
        targetZ[W+1]=std::numeric_limits<float>::quiet_NaN();targetZ[W+2]=-1;targetZ[W+3]=2;
        targetMask[W*8+8]=255;
        auto history=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,colors.data());
        auto z=input(DXGI_FORMAT_R32_FLOAT,4,depth.data()),tz=input(DXGI_FORMAT_R32_FLOAT,4,targetZ.data());
        auto hm=input(DXGI_FORMAT_R8_UINT,1,oldMask.data()),nm=input(DXGI_FORMAT_R8_UINT,1,targetMask.data());
        auto out=Make(dev,W,H,DXGI_FORMAT_R32G32B32A32_FLOAT),outZ=Make(dev,W,H,DXGI_FORMAT_R32_FLOAT),outMV=Make(dev,W,H,DXGI_FORMAT_R32G32_FLOAT);
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(cb);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init{cb.data(),0,0};ComPtr<ID3D11Buffer> buffer;Check(dev->CreateBuffer(&bd,&init,&buffer));
        ID3D11ShaderResourceView* srvs[13]{history.srv.Get(),nullptr,z.srv.Get(),nullptr,nullptr,nullptr,nullptr,nullptr,hm.srv.Get(),nullptr,nm.srv.Get(),tz.srv.Get(),nullptr};
        ID3D11UnorderedAccessView* uavs[4]{out.uav.Get(),nullptr,outMV.uav.Get(),outZ.uav.Get()};
        auto* b=buffer.Get();auto* s=sampler.Get();ctx->CSSetSamplers(0,1,&s);
        ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetShaderResources(0,13,srvs);ctx->CSSetUnorderedAccessViews(0,4,uavs,nullptr);
        ctx->CSSetShader(warp.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);ctx->ClearState();
        auto result=Readback(dev,ctx,out,16),motion=Readback(dev,ctx,outMV,8);
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){auto i=y*W+x;float actual[4],actualMV[2];
            memcpy(actual,result.bytes.data()+i*16,16);memcpy(actualMV,motion.bytes.data()+i*8,8);
            bool valid=scenario<3&&std::isfinite(targetZ[i])&&targetZ[i]>=0&&targetZ[i]<=1&&!targetMask[i];
            float clip[4]{},uv[2]{},expected[4]{},weight=0;
            if(valid){float in[4]{2.f*(x+.5f)/W-1,1-2.f*(y+.5f)/H,targetZ[i],1};
                for(int row=0;row<4;++row)for(int col=0;col<4;++col)clip[row]+=matrix[col*4+row]*in[col];
                uv[0]=clip[0]/clip[3]*.5f+.5f;uv[1]=.5f-clip[1]/clip[3]*.5f;
                float expectedZ=clip[2]/clip[3];valid=uv[0]>=0&&uv[0]<1&&uv[1]>=0&&uv[1]<1&&expectedZ>=0&&expectedZ<=1;
                if(valid){float px=uv[0]*W-.5f,py=uv[1]*H-.5f;int bx=int(std::floor(px)),by=int(std::floor(py));
                    float fx=px-bx,fy=py-by;
                    for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx){int qx=bx+dx,qy=by+dy;
                        if(qx<0||qx>=int(W)||qy<0||qy>=int(H))continue;int qi=qy*W+qx;
                        if(oldMask[qi]||std::abs(depth[qi]-expectedZ)>1.1920928955078125e-7f+.01f*(1-expectedZ))continue;
                        float w=(dx?fx:1-fx)*(dy?fy:1-fy);weight+=w;for(int c=0;c<4;++c)expected[c]+=w*colors[qi][c];}
                    valid=weight>=.5f;}}
            if(valid){for(int c=0;c<4;++c)require(std::abs(actual[c]-expected[c]/weight)<.00005f,"projective history disagrees with CPU reference");
                require(std::abs(actualMV[0]-(uv[0]-(x+.5f)/W))<.00001f&&std::abs(actualMV[1]-(uv[1]-(y+.5f)/H))<.00001f,"history color and UV motion endpoints differ");}
            else require(actual[3]==0,"invalid camera/depth/mask footprint accepted as history");
        }
    }
    return checks;
}

// Clear depth is an exact sentinel, not merely distant geometry. Exercise the
// embedded production CSMain with representable values on BOTH sides of one.
// Powers-of-two grids make the 50% bilinear support cases exact, independent of
// an approximate CPU/GPU division at a non-power-of-two texture boundary.
static unsigned TestNativeHistoryClearDepth(ID3D11Device* dev, ID3D11DeviceContext* ctx,
    const std::string& shader) {
    const auto warp=Compile(dev,shader,"CSMain");constexpr UINT W=32,H=16;unsigned checks=0;
    const float eps=std::numeric_limits<float>::epsilon();
    const float below=std::nextafter(1.f,0.f),nan=std::numeric_limits<float>::quiet_NaN();
    const float inf=std::numeric_limits<float>::infinity();
    enum class Variant { Plain,TargetNaN,TargetInf,HistoryNaN,HistoryInf,ColorNaN,ColorInf,
        AlphaNaN,ClipNaN,ClipInf,NegativeW,ZeroW,OutOfBounds,TargetMask,HistoryMask,
        Support75,Support50,Support25,Support2D50,Support2D25,Support2DMask25,Support2DNaN25 };
    struct Case {
        std::string name;float projected=1,target=1,history=1;bool accepted=true;Variant variant=Variant::Plain;
    };
    std::vector<Case> cases{{"exact clear depth",1,1,1,true}};
    for(int n=1;n<=4;++n)cases.push_back({"clear above one +"+std::to_string(n)+" eps",1+n*eps,1,1,true});
    for(int n=1;n<=8;++n)cases.push_back({"clear below one -"+std::to_string(n)+" half-eps",1-n*.5f*eps,1,1,true});
    cases.push_back({"clear beyond upper bound",1+5*eps,1,1,false});
    cases.push_back({"clear beyond lower bound",1-4.5f*eps,1,1,false});
    cases.push_back({"clear gross projected depth",2,1,1,false});
    cases.push_back({"clear negative projected depth",-1,1,1,false});
    cases.push_back({"clear sentinel cannot become matching far geometry",.98f,1,.98f,false});
    cases.push_back({"clear sentinel cannot become matching near geometry",0,1,0,false});
    cases.push_back({"clear cannot borrow next-below foreground",1,1,below,false});
    cases.push_back({"roundoff clear cannot borrow next-below foreground",1+eps,1,below,false});
    cases.push_back({"target next-below remains geometry",below,below,below,true});
    cases.push_back({"geometry retains prior clear-tap tolerance",below,below,1,true});
    cases.push_back({"geometry retains strict projected upper bound",1+eps,below,1,false});
    cases.push_back({"geometry retains original small tolerance",1-2*eps,below,1,false});
    cases.push_back({"geometry retains inclusive projected far endpoint",1,below,1,true});
    cases.push_back({"geometry retains inclusive projected near endpoint",0,below,0,true});
    cases.push_back({"negative target depth",1,-1,1,false});
    cases.push_back({"out-of-range target depth",1,2,1,false});
    cases.push_back({"negative history depth",1,1,-1,false});
    cases.push_back({"out-of-range history depth",1,1,2,false});
    for(auto variant:{Variant::TargetNaN,Variant::TargetInf,Variant::HistoryNaN,Variant::HistoryInf,
        Variant::ColorNaN,Variant::ColorInf,Variant::AlphaNaN,Variant::ClipNaN,Variant::ClipInf,
        Variant::NegativeW,Variant::ZeroW,Variant::OutOfBounds,Variant::TargetMask,Variant::HistoryMask})
        cases.push_back({"clear guard "+std::to_string(unsigned(variant)),1+eps,1,1,false,variant});
    cases.push_back({"clear 75 percent footprint",1+eps,1,1,true,Variant::Support75});
    cases.push_back({"clear exactly 50 percent footprint",1+eps,1,1,true,Variant::Support50});
    cases.push_back({"clear below 50 percent footprint",1+eps,1,1,false,Variant::Support25});
    cases.push_back({"clear 2D exactly 50 percent footprint",1+eps,1,1,true,Variant::Support2D50});
    cases.push_back({"clear 2D 25 percent footprint",1+eps,1,1,false,Variant::Support2D25});
    cases.push_back({"clear mask reduces support to 25 percent",1+eps,1,1,false,Variant::Support2DMask25});
    cases.push_back({"clear nonfinite color reduces support to 25 percent",1+eps,1,1,false,Variant::Support2DNaN25});
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;Check(dev->CreateSamplerState(&sd,&sampler));
    auto input=[&](DXGI_FORMAT fmt,unsigned bpp,const void* bytes){
        Dump d{{"AFWTEX1",1,36,W,H,unsigned(fmt),bpp,W*bpp},{}};
        d.bytes.resize(W*H*bpp);memcpy(d.bytes.data(),bytes,d.bytes.size());return Make(dev,W,H,fmt,&d);};
    for(unsigned eye=0;eye<2;++eye)for(const auto& test:cases){
        const UINT tx=eye?20:11,ty=8;const float direction=eye?-1.f:1.f;
        const UINT selected=ty*W+tx;
        auto require=[&](bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(
            "clear-depth eye="+std::to_string(eye)+" "+test.name+": "+why);};
        std::vector<std::array<float,4>> colors(W*H);
        std::vector<float> depth(W*H,test.history),targetZ(W*H,test.target);
        std::vector<uint8_t> historyMask(W*H),targetMask(W*H),eligible(W*H,1);
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x)colors[y*W+x]={.125f+float(x)/64,float(y)/32,.75f,1};
        float shiftX=0,shiftY=0;
        if(test.variant>=Variant::Support75){
            shiftX=direction*(test.variant==Variant::Support75?.25f:test.variant==Variant::Support25?.75f:.5f);
            if(test.variant>=Variant::Support2D50)shiftY=.5f;
            for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){const UINT i=y*W+x;
                // The only usable clear-depth column is the target column.
                // Its neighbor is finite, almost-clear geometry and MUST NOT
                // contribute even though it is within the old depth tolerance.
                eligible[i]=x==tx;depth[i]=eligible[i]?1.f:below;
            }
            if(test.variant==Variant::Support2D25){depth[(ty+1)*W+tx]=below;eligible[(ty+1)*W+tx]=0;}
            if(test.variant==Variant::Support2DMask25){historyMask[(ty+1)*W+tx]=255;eligible[(ty+1)*W+tx]=0;}
            if(test.variant==Variant::Support2DNaN25){colors[(ty+1)*W+tx][0]=nan;eligible[(ty+1)*W+tx]=0;}
        }
        std::array<float,128> cb{};for(int i:{0,5,10,15,52,57,67})cb[i]=1;
        cb[16]=W;cb[17]=H;cb[18]=.1f;cb[19]=100;cb[32]=W;cb[33]=H;
        cb[39]=cb[124]=cb[126]=cb[127]=1;
        // Hold homogeneous Z exactly at the case value, without deriving the
        // rounding perturbation from an unrelated matrix multiply on the CPU.
        cb[62]=0;cb[66]=test.projected;cb[64]=2*shiftX/W;cb[65]=-2*shiftY/H;
        switch(test.variant){
        case Variant::TargetNaN:targetZ[selected]=nan;break;
        case Variant::TargetInf:targetZ[selected]=inf;break;
        case Variant::HistoryNaN:std::fill(depth.begin(),depth.end(),nan);break;
        case Variant::HistoryInf:std::fill(depth.begin(),depth.end(),inf);break;
        case Variant::ColorNaN:for(auto& c:colors)c[0]=nan;break;
        case Variant::ColorInf:for(auto& c:colors)c[1]=inf;break;
        case Variant::AlphaNaN:for(auto& c:colors)c[3]=nan;break;
        case Variant::ClipNaN:cb[52]=nan;break;
        case Variant::ClipInf:cb[52]=inf;break;
        case Variant::NegativeW:cb[67]=-1;break;
        case Variant::ZeroW:cb[67]=0;break;
        case Variant::OutOfBounds:cb[64]=direction*3;break;
        case Variant::TargetMask:targetMask[selected]=255;break;
        case Variant::HistoryMask:std::fill(historyMask.begin(),historyMask.end(),255);break;
        default:break;
        }
        auto history=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,colors.data());
        auto z=input(DXGI_FORMAT_R32_FLOAT,4,depth.data()),tz=input(DXGI_FORMAT_R32_FLOAT,4,targetZ.data());
        auto hm=input(DXGI_FORMAT_R8_UINT,1,historyMask.data()),nm=input(DXGI_FORMAT_R8_UINT,1,targetMask.data());
        auto out=Make(dev,W,H,DXGI_FORMAT_R32G32B32A32_FLOAT),outZ=Make(dev,W,H,DXGI_FORMAT_R32_FLOAT);
        auto outMV=Make(dev,W,H,DXGI_FORMAT_R32G32_FLOAT);
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(cb);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init{cb.data(),0,0};ComPtr<ID3D11Buffer> buffer;Check(dev->CreateBuffer(&bd,&init,&buffer));
        ID3D11ShaderResourceView* srvs[13]{history.srv.Get(),nullptr,z.srv.Get(),nullptr,nullptr,nullptr,nullptr,nullptr,
            hm.srv.Get(),nullptr,nm.srv.Get(),tz.srv.Get(),nullptr};
        ID3D11UnorderedAccessView* uavs[4]{out.uav.Get(),nullptr,outMV.uav.Get(),outZ.uav.Get()};
        auto* b=buffer.Get();auto* s=sampler.Get();ctx->CSSetSamplers(0,1,&s);ctx->CSSetConstantBuffers(0,1,&b);
        ctx->CSSetShaderResources(0,13,srvs);ctx->CSSetUnorderedAccessViews(0,4,uavs,nullptr);
        ctx->CSSetShader(warp.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);ctx->ClearState();
        const auto result=Readback(dev,ctx,out,16),motion=Readback(dev,ctx,outMV,8);
        float actual[4]{},actualMV[2]{};memcpy(actual,result.bytes.data()+selected*16,16);
        memcpy(actualMV,motion.bytes.data()+selected*8,8);
        require(actual[3]==(test.accepted?1.f:0.f),"history ownership differs");
        if(test.accepted){
            const float px=tx+shiftX,py=ty+shiftY;const int bx=int(std::floor(px)),by=int(std::floor(py));
            const float fx=px-bx,fy=py-by;float weight=0;std::array<float,3> expected{};
            for(int y=0;y<2;++y)for(int x=0;x<2;++x){const int q=(by+y)*W+bx+x;
                if(!eligible[q]||historyMask[q])continue;
                const float w=(x?fx:1-fx)*(y?fy:1-fy);weight+=w;
                for(int c=0;c<3;++c)expected[c]+=w*colors[q][c];}
            require(weight>=.5f,"accepted fixture has insufficient literal support");
            for(int c=0;c<3;++c)require(std::abs(actual[c]-expected[c]/weight)<.00001f,"validated clear taps changed color");
            require(std::abs(actualMV[0]-shiftX/W)<.000001f&&std::abs(actualMV[1]-shiftY/H)<.000001f,
                "clear-depth allowance changed reprojection endpoint");
        }else for(int c=0;c<3;++c)require(actual[c]==0,"rejected clear footprint leaked RGB");
    }
    return checks;
}
