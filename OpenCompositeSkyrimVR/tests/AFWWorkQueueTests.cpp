// Whole reconstruction-chain comparison against the accepted source file.
// Synthetic fixtures; exact per-device output and GPU timing, not game FPS.
#define AFW_GATHER_HELPERS_ONLY
#include "AFWStereoGatherReplay.cpp"

// Frozen V90 scheduling contract for the benchmark control. Shader code comes
// from the supplied accepted ASWProvider.cpp, not the candidate implementation.
struct LegacyQueue {
    ComPtr<ID3D11Texture2D> demand;
    ComPtr<ID3D11Buffer> items,args;
    ComPtr<ID3D11ShaderResourceView> ds,qs;
    ComPtr<ID3D11UnorderedAccessView> du,qu;
    unsigned count=0;
    void Init(ID3D11Device* d,unsigned w,unsigned h){
        count=((w+7)/8)*((h+15)/16);if(count>65535){count=0;return;}
        auto texture=Make(d,(w+7)/8,(h+15)/16,DXGI_FORMAT_R32_UINT);
        demand=texture.tex;ds=texture.srv;du=texture.uav;
        D3D11_BUFFER_DESC b{};b.ByteWidth=count*4;b.StructureByteStride=4;
        b.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        HR(d->CreateBuffer(&b,nullptr,&items));HR(d->CreateShaderResourceView(items.Get(),nullptr,&qs));
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements=count;u.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_APPEND;HR(d->CreateUnorderedAccessView(items.Get(),&u,&qu));
        b={};b.ByteWidth=12;b.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
        const UINT init[]{0,1,1};D3D11_SUBRESOURCE_DATA data{init,0,0};HR(d->CreateBuffer(&b,&data,&args));
    }
    void Run(ID3D11DeviceContext* c,ID3D11ComputeShader* build,ID3D11ComputeShader* depth){
        auto* s=ds.Get();auto* u=qu.Get();const UINT zero=0;
        c->CSSetShaderResources(10,1,&s);c->CSSetUnorderedAccessViews(4,1,&u,&zero);
        c->CSSetShader(build,nullptr,0);c->Dispatch((count+63)/64,1,1);
        ID3D11UnorderedAccessView* empty=nullptr;c->CSSetUnorderedAccessViews(4,1,&empty,nullptr);
        c->CopyStructureCount(args.Get(),0,u);s=qs.Get();c->CSSetShaderResources(11,1,&s);
        c->CSSetShader(depth,nullptr,0);c->DispatchIndirect(args.Get(),0);
        ID3D11ShaderResourceView* clear[2]{};c->CSSetShaderResources(10,2,clear);
    }
};

int main(int argc,char** argv)try{
    Check(argc>=4,"baseline.cpp candidate.cpp hardware|warp [--bench]");
    const bool hw=std::string(argv[3])=="hardware",bench=argc>4&&std::string(argv[4])=="--bench";
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    HR(D3D11CreateDevice(nullptr,hw?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;HR(dev.As(&messages));
    const auto oldWarp=Embedded(Read(argv[1]),"s_warpShaderHLSL"),oldStereo=Embedded(Read(argv[1]),"s_stereoScatterShaderHLSL");
    const auto warp=Embedded(Read(argv[2]),"s_warpShaderHLSL"),stereo=Embedded(Read(argv[2]),"s_stereoScatterShaderHLSL");
    auto oldWorld=Build(dev.Get(),oldWarp,"CSNativeWorld"),oldDemand=Build(dev.Get(),oldWarp,"CSNativeWorldDemand");
    auto oldDepth=Build(dev.Get(),oldStereo,"CSDepth"),oldColor=Build(dev.Get(),oldStereo,"CSColor"),oldHands=Build(dev.Get(),oldWarp,"CSNativeHands");
    auto oldBuild=Build(dev.Get(),oldStereo,"CSBuildRepairQueue"),oldQueueDepth=Build(dev.Get(),oldStereo,"CSQueuedDepth");
    auto world=Build(dev.Get(),warp,"CSNativeWorldDemand"),build=Build(dev.Get(),stereo,"CSBuildRepairQueue");
    auto legacyWorld=Build(dev.Get(),warp,"CSNativeWorldLegacyDemand"),legacyDepth=Build(dev.Get(),stereo,"CSQueuedDepthLegacy");
    auto arguments=Build(dev.Get(),stereo,"CSBuildQueueArgs"),targetBuild=Build(dev.Get(),stereo,"CSBuildTargetQueue");
    auto depth=Build(dev.Get(),stereo,"CSQueuedDepth"),color=Build(dev.Get(),stereo,"CSQueuedColor"),hands=Build(dev.Get(),warp,"CSNativeHands");
    auto denseColor=Build(dev.Get(),stereo,"CSColor");
    ComPtr<ID3D11Buffer> buffer;D3D11_BUFFER_DESC bd{};bd.ByteWidth=512;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;HR(dev->CreateBuffer(&bd,nullptr,&buffer));
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;HR(dev->CreateSamplerState(&sd,&sampler));
    std::vector<std::array<unsigned,2>> sizes{{1,1},{7,15},{65,37},{129,67}};
    if(bench)sizes={{2578,2578},{3560,3560},{3647,3647}};
    unsigned cases=0;uint64_t exactPixels=0;
    for(auto size:sizes){const unsigned w=size[0],h=size[1];
        afw_repair::Queue sourceQueue,targetQueue;Check(sourceQueue.Prepare(dev.Get(),w,h)&&targetQueue.Prepare(dev.Get(),w,h),"queue allocation");
        LegacyQueue oldQueue;oldQueue.Init(dev.Get(),w,h);
        auto input=[&](DXGI_FORMAT f,unsigned bpp,const void* data){Dump d{{"AFWTEX1",1,36,w,h,unsigned(f),bpp,w*bpp},{}};
            d.bytes.resize(w*h*bpp);memcpy(d.bytes.data(),data,d.bytes.size());return Make(dev.Get(),w,h,f,&d);};
        // Exercise both routes on the same queue objects, including transition
        // back from 2-D/dense arguments to the original 1-D argument buffer.
        // Benchmarks use only the route the production grid would select.
        for(unsigned scenario=0;scenario<(bench?4u:8u);++scenario)for(unsigned eye=0;eye<(bench?1u:2u);++eye)
        for(unsigned route=0;route<(bench?1u:2u);++route){
            const bool smallGrid=oldQueue.count!=0&&route==0;
            std::vector<uint32_t> hc(w*h),oc(w*h),tc(w*h);std::vector<float> hz(w*h),oz(w*h),tz(w*h);
            std::vector<uint8_t> hm(w*h),om(w*h),nm(w*h);
            std::vector<std::array<float,2>> mv(w*h,{{0,0}}),cm=mv,nmv=mv;
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){unsigned i=y*w+x;
                hc[i]=0xff000000u|((x*13+y*7)&255)|(((x*3+y*17)&255)<<8)|(((x^y)&255)<<16);
                oc[i]=hc[i]^0x00304880u;tc[i]=0xff2468acu;hz[i]=oz[i]=tz[i]=y<h/3?1.f:.98f;
                if(scenario!=0){
                    const bool gap=x>=w/2&&x<w/2+std::max(1u,w/100);
                    if(gap)hm[i]=om[i]=255;
                    const bool hand=x>=w/5&&x<w/3&&y>=h*3/4;
                    if(hand){nm[i]=255;tz[i]=.8f;nmv[i]={.03f,-.02f};}
                }
                if(scenario==2){if((x%31)<3&&y>h/3){hz[i]=.975f;oz[i]=.96f;}mv[i]={.01f,0};}
                if(scenario==3){nm[i]=255;tz[i]=.8f;} // every target tile, including >65535 at high resolution
                if(scenario==4 && i%11==0){nm[i]=255;tz[i]=std::numeric_limits<float>::quiet_NaN();nmv[i][0]=NAN;}
                if(scenario==5){hm[i]=255;om[i]=255;} // no available background, bounded fill remains identical
                if(scenario==6){nm[i]=i%3==0?1:0;hm[i]=i%7==0?255:0;}
                if(scenario==7&&i%5==0){tz[i]=.96f;om[i]=255;}
            }
            auto history=input(DXGI_FORMAT_R8G8B8A8_UNORM,4,hc.data()),other=input(DXGI_FORMAT_R8G8B8A8_UNORM,4,oc.data());
            auto target=input(DXGI_FORMAT_R8G8B8A8_UNORM,4,tc.data());
            auto historyZ=input(DXGI_FORMAT_R32_FLOAT,4,hz.data()),otherZ=input(DXGI_FORMAT_R32_FLOAT,4,oz.data()),targetZ=input(DXGI_FORMAT_R32_FLOAT,4,tz.data());
            auto historyMask=input(DXGI_FORMAT_R8_UINT,1,hm.data()),otherMask=input(DXGI_FORMAT_R8_UINT,1,om.data()),targetMask=input(DXGI_FORMAT_R8_UINT,1,nm.data());
            auto motion=input(DXGI_FORMAT_R32G32_FLOAT,8,mv.data()),camera=input(DXGI_FORMAT_R32G32_FLOAT,8,cm.data()),nativeMotion=input(DXGI_FORMAT_R32G32_FLOAT,8,nmv.data());
            auto out=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM),outZ=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT);
            auto outMV=Make(dev.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT),atomic=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT);
            std::array<float,128> wc{},sc{};for(int i:{0,5,10,15,52,57,62,67,84,89,94,99})wc[i]=1;
            wc[16]=w;wc[17]=h;wc[18]=5;wc[19]=100000;wc[28]=1;wc[32]=w;wc[33]=h;
            wc[20]=wc[23]=wc[116]=wc[119]=-1;wc[21]=wc[22]=wc[117]=wc[118]=1;
            wc[38]=wc[39]=wc[122]=wc[124]=wc[125]=wc[126]=wc[127]=1;wc[51]=2;
            const float stereoX=eye?-1.7f:1.7f;wc[87]=stereoX;wc[103]=-stereoX;
            if(scenario==2)wc[55]=eye?-.02f:.02f;
            if(scenario==7){wc[42]=2;wc[43]=1;wc[47]=-3;wc[40]=wc[41]=wc[19]/(wc[19]-wc[18]);}
            sc[0]=sc[5]=sc[10]=sc[15]=1;sc[3]=-stereoX;sc[16]=w;sc[17]=h;sc[18]=wc[18];sc[19]=wc[19];
            sc[20]=sc[23]=sc[24]=sc[27]=-1;sc[21]=sc[22]=sc[25]=sc[26]=1;
            sc[28]=sc[30]=sc[31]=1;sc[32]=w;sc[33]=h;sc[38]=sc[39]=2;if(scenario==7)sc[40]=2;
            ID3D11ShaderResourceView* ws[13]{history.srv.Get(),nullptr,historyZ.srv.Get(),target.srv.Get(),motion.srv.Get(),camera.srv.Get(),
                other.srv.Get(),otherZ.srv.Get(),historyMask.srv.Get(),otherMask.srv.Get(),targetMask.srv.Get(),targetZ.srv.Get(),nativeMotion.srv.Get()};
            ID3D11ShaderResourceView* ss[10]{other.srv.Get(),otherZ.srv.Get(),outZ.srv.Get(),motion.srv.Get(),camera.srv.Get(),
                motion.srv.Get(),camera.srv.Get(),historyZ.srv.Get(),otherMask.srv.Get(),historyMask.srv.Get()};
            ID3D11UnorderedAccessView* wu[5]{out.uav.Get(),nullptr,outMV.uav.Get(),outZ.uav.Get(),nullptr};
            ID3D11UnorderedAccessView* su[3]{out.uav.Get(),atomic.uav.Get(),nullptr};
            auto bind=[&](const auto& constants,ID3D11ShaderResourceView** srvs,unsigned ns,ID3D11UnorderedAccessView** uavs,unsigned nu){
                ctx->UpdateSubresource(buffer.Get(),0,nullptr,constants.data(),0,0);auto* b=buffer.Get();auto* s=sampler.Get();
                ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetSamplers(0,1,&s);ctx->CSSetShaderResources(0,ns,srvs);ctx->CSSetUnorderedAccessViews(0,nu,uavs,nullptr);};
            auto dispatch=[&](const Kernel& k){ctx->CSSetShader(k.cs.Get(),nullptr,0);ctx->Dispatch((w+7)/8,(h+15)/16,1);};
            auto finishedHand=[&](unsigned i){return nm[i]==255&&std::isfinite(tz[i])&&tz[i]>=0&&tz[i]<1&&
                std::isfinite(nmv[i][0])&&std::isfinite(nmv[i][1]);};
            std::array<Dump,4> stageReference;
            auto stage=[&](unsigned index,auto& texture,bool candidate){if(bench)return;
                auto data=Readback(dev.Get(),ctx.Get(),texture,4);
                if(!candidate)stageReference[index]=data;
                else for(unsigned i=0;i<w*h;++i)if(!finishedHand(i)&&memcmp(stageReference[index].bytes.data()+i*4,data.bytes.data()+i*4,4)){
                    std::cerr<<"first differing world stage="<<index<<" grid="<<w<<'x'<<h<<" scenario="<<scenario<<'\n';
                    Check(false,"intermediate world mismatch");}};
            auto chain=[&](bool candidate){
                wc[50]=0;
                wu[4]=candidate?sourceQueue.DemandUAV():oldQueue.count?oldQueue.du.Get():nullptr;
                bind(wc,ws,13,wu,5);dispatch(candidate?(smallGrid?legacyWorld:world):oldQueue.count?oldDemand:oldWorld);ctx->ClearState();wu[4]=nullptr;
                stage(0,out,candidate);stage(1,outMV,candidate);stage(2,outZ,candidate);
                const UINT clear[]{~0u,~0u,~0u,~0u};ctx->ClearUnorderedAccessViewUint(atomic.uav.Get(),clear);
                bind(sc,ss,10,su,3);
                if(candidate){sourceQueue.Dispatch(ctx.Get(),build.cs.Get(),smallGrid?nullptr:arguments.cs.Get(),smallGrid?legacyDepth.cs.Get():depth.cs.Get());
                    if(!smallGrid){targetQueue.Build(ctx.Get(),targetBuild.cs.Get(),arguments.cs.Get(),sourceQueue.DemandSRV());targetQueue.Run(ctx.Get(),color.cs.Get());}
                    else dispatch(denseColor);}
                else {if(oldQueue.count)oldQueue.Run(ctx.Get(),oldBuild.cs.Get(),oldQueueDepth.cs.Get());else dispatch(oldDepth);dispatch(oldColor);}
                ctx->ClearState();stage(3,out,candidate);wc[50]=candidate&&!smallGrid?-1.f:0.f;bind(wc,ws,13,wu,4);
                if(candidate){if(smallGrid)dispatch(hands);else targetQueue.Run(ctx.Get(),hands.cs.Get());}
                else dispatch(oldHands);ctx->ClearState();
            };
            chain(false);auto expected=Readback(dev.Get(),ctx.Get(),out,4),expectedZ=Readback(dev.Get(),ctx.Get(),outZ,4);
            auto expectedMV=Readback(dev.Get(),ctx.Get(),outMV,4),expectedWinners=Readback(dev.Get(),ctx.Get(),atomic,4);
            chain(true);
            auto compare=[&](auto& tex,const Dump& expected,const char* what){const auto actual=Readback(dev.Get(),ctx.Get(),tex,4);
                if(actual.bytes!=expected.bytes){std::cerr<<"grid="<<w<<'x'<<h<<" scenario="<<scenario<<" eye="<<eye<<" plane="<<what<<'\n';
                    unsigned printed=0;for(unsigned i=0;i<w*h && printed<12;++i)if(memcmp(actual.bytes.data()+i*4,expected.bytes.data()+i*4,4)){
                        uint32_t a,b;memcpy(&a,actual.bytes.data()+i*4,4);memcpy(&b,expected.bytes.data()+i*4,4);
                        std::cerr<<"pixel "<<i%w<<','<<i/w<<" got="<<std::hex<<a<<" expected="<<b<<std::dec<<'\n';++printed;}}
                Check(actual.bytes==expected.bytes,what);};
            compare(out,expected,"color");compare(outZ,expectedZ,"depth");compare(outMV,expectedMV,"motion");
            auto winners=Readback(dev.Get(),ctx.Get(),atomic,4);
            for(unsigned i=0;i<w*h;++i)if(!finishedHand(i))Check(!memcmp(winners.bytes.data()+i*4,expectedWinners.bytes.data()+i*4,4),"world depth winners");
            if(scenario==3)Check(expected.bytes==std::vector<char>(reinterpret_cast<char*>(tc.data()),reinterpret_cast<char*>(tc.data())+tc.size()*4),"dense native hands were not exercised");
            ++cases;exactPixels+=uint64_t(w)*h;
            if(bench){const auto label=std::to_string(w)+"x"+std::to_string(h)+"-case"+std::to_string(scenario);
                BandwidthBenchmark(dev.Get(),ctx.Get(),label.c_str(),chain,true);}
        }
    }
    unsigned knownWarnings=0;
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;HR(messages->GetMessage(i,nullptr,&n));std::vector<char> data(n);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(messages->GetMessage(i,m,&n));const std::string description=m->pDescription;
        // Same typed-color declaration notice admitted by AFWStereoGatherReplay.
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING&&description.find("(FLOAT)")!=std::string::npos&&
           description.find("(UNORM)")!=std::string::npos&&description.find("slot 0")!=std::string::npos){++knownWarnings;continue;}
        Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS whole AFW chain cases="<<cases<<" exactPixels="<<exactPixels<<" finalColorDepthMotionExact=1 worldDepthWinnersExact=1 knownTypedColorWarnings="<<knownWarnings<<" checks="<<checks<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
