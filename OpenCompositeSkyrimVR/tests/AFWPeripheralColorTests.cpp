// Poison both source borders and exercise the production world/repair/hand chain.
#define AFW_GATHER_HELPERS_ONLY
#include "AFWStereoGatherReplay.cpp"

int main(int argc,char** argv)try{
    Check(argc==3,"usage: provider.cpp hardware|warp");
    const bool software=std::string(argv[2])=="warp";
    Check(software||std::string(argv[2])=="hardware","unknown device");
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    HR(D3D11CreateDevice(nullptr,software?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;HR(dev.As(&messages));
    auto source=Read(argv[1]),w=Embedded(source,"s_warpShaderHLSL"),s=Embedded(source,"s_stereoScatterShaderHLSL");
    auto world=Build(dev.Get(),w,"CSNativeWorld"),demand=Build(dev.Get(),w,"CSNativeWorldDemand"),hands=Build(dev.Get(),w,"CSNativeHands");
    auto depthCS=Build(dev.Get(),s,"CSDepth"),colorCS=Build(dev.Get(),s,"CSColor");
    auto buildQueue=Build(dev.Get(),s,"CSBuildRepairQueue"),queued=Build(dev.Get(),s,"CSQueuedDepth");
    constexpr unsigned W=128,H=64,B=4,F=8;
    auto make=[&](DXGI_FORMAT format,unsigned bpp,const void* data){
        Dump d{{"AFWTEX1",1,36,W,H,unsigned(format),bpp,W*bpp},{}};
        d.bytes.resize(W*H*bpp);memcpy(d.bytes.data(),data,d.bytes.size());return Make(dev.Get(),W,H,format,&d);};
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=512;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> cb;HR(dev->CreateBuffer(&bd,nullptr,&cb));
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.MaxLOD=D3D11_FLOAT32_MAX;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    ComPtr<ID3D11SamplerState> sampler;HR(dev->CreateSamplerState(&sd,&sampler));
    auto color=Make(dev.Get(),W,H,DXGI_FORMAT_R32G32B32A32_FLOAT),outZ=Make(dev.Get(),W,H,DXGI_FORMAT_R32_FLOAT);
    auto outMV=Make(dev.Get(),W,H,DXGI_FORMAT_R32G32_FLOAT),atomic=Make(dev.Get(),W,H,DXGI_FORMAT_R32_UINT);
    afw_repair::Queue queue;Check(queue.Prepare(dev.Get(),W,H),"queue allocation");
    auto dispatch=[&](const Kernel& k,const std::array<float,128>& c,ID3D11ShaderResourceView** srvs,unsigned ns,ID3D11UnorderedAccessView** uavs,unsigned nu){
        ctx->UpdateSubresource(cb.Get(),0,nullptr,c.data(),0,0);auto* b=cb.Get();auto* sam=sampler.Get();
        ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetSamplers(0,1,&sam);ctx->CSSetShaderResources(0,ns,srvs);
        ctx->CSSetUnorderedAccessViews(0,nu,uavs,nullptr);ctx->CSSetShader(k.cs.Get(),nullptr,0);
        ctx->Dispatch((W+k.x-1)/k.x,(H+k.y-1)/k.y,1);ctx->ClearState();};
    auto pixel=[](const Dump& d,unsigned i){std::array<float,4> c;memcpy(c.data(),d.bytes.data()+16*i,16);return c;};
    for(int direction:{-1,1})for(bool vertical:{false,true})for(int scenario=0;scenario<6;++scenario){
        const bool sky=scenario==1||scenario==5,moving=scenario==2;
        const float z=sky?1.f:.95f;
        std::vector<std::array<float,4>> old(W*H,{{.2f,.3f,.4f,1}}),current(W*H,{{.7f,.6f,.5f,1}}),native(W*H,{{0,1,1,1}});
        std::vector<float> hz(W*H,z),oz(W*H,scenario==3?.5f:z),tz(W*H,z);
        std::vector<uint8_t> hm(W*H),om(W*H,scenario==4?255:0),nm(W*H);
        std::vector<std::array<float,2>> mv(W*H,{{moving?.1f:0,0}}),camera(W*H);
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x)
            if(x<B||x>=W-B||y<B||y>=H-B)old[y*W+x]=current[y*W+x]={{1,0,1,1}};
        const unsigned hand=(H/2)*W;nm[hand]=255;tz[hand]=.8f;
        if(scenario==5){
            // One sky gap with clear history between the sparse probe radii.
            std::fill(hz.begin(),hz.end(),.5f);std::fill(oz.begin(),oz.end(),.5f);
            std::fill(nm.begin(),nm.end(),255);std::fill(tz.begin(),tz.end(),.8f);
            nm[(H/2)*W+W/2]=0;tz[(H/2)*W+W/2]=1;
            for(unsigned y=H/2-22;y<H/2-19;++y)for(unsigned x=W/2-22;x<W/2-19;++x)hz[y*W+x]=1;
        }
        auto hc=make(DXGI_FORMAT_R32G32B32A32_FLOAT,16,old.data()),oc=make(DXGI_FORMAT_R32G32B32A32_FLOAT,16,current.data()),tc=make(DXGI_FORMAT_R32G32B32A32_FLOAT,16,native.data());
        auto hd=make(DXGI_FORMAT_R32_FLOAT,4,hz.data()),od=make(DXGI_FORMAT_R32_FLOAT,4,oz.data()),td=make(DXGI_FORMAT_R32_FLOAT,4,tz.data());
        auto hmask=make(DXGI_FORMAT_R8_UINT,1,hm.data()),omask=make(DXGI_FORMAT_R8_UINT,1,om.data()),nmask=make(DXGI_FORMAT_R8_UINT,1,nm.data());
        auto motion=make(DXGI_FORMAT_R32G32_FLOAT,8,mv.data()),cam=make(DXGI_FORMAT_R32G32_FLOAT,8,camera.data());
        std::array<float,128> wc{};for(int i:{0,5,10,15,52,57,62,67,84,89,94,99})wc[i]=1;
        wc[16]=W;wc[17]=H;wc[18]=5;wc[19]=100000;wc[28]=1;wc[32]=W;wc[33]=H;
        wc[20]=wc[23]=wc[116]=wc[119]=-1;wc[21]=wc[22]=wc[117]=wc[118]=1;
        wc[38]=wc[39]=wc[122]=wc[124]=wc[125]=wc[126]=wc[127]=1;wc[51]=2;
        wc[40]=wc[41]=wc[19]/(wc[19]-wc[18]);wc[42]=B;wc[43]=F;wc[47]=-3;
        // Shift the historical boundary inward by 24 horizontal / 12 vertical pixels.
        wc[vertical?65:64]=direction*.375f;
        if(scenario==5)wc[64]=wc[65]=0;
        ID3D11ShaderResourceView* ws[]{hc.srv.Get(),motion.srv.Get(),hd.srv.Get(),tc.srv.Get(),motion.srv.Get(),cam.srv.Get(),oc.srv.Get(),od.srv.Get(),hmask.srv.Get(),omask.srv.Get(),nmask.srv.Get(),td.srv.Get(),motion.srv.Get()};
        ID3D11UnorderedAccessView* wu[]{color.uav.Get(),nullptr,outMV.uav.Get(),outZ.uav.Get(),queue.DemandUAV()};
        dispatch(world,wc,ws,13,wu,4);auto before=Readback(dev.Get(),ctx.Get(),color,16);
        dispatch(demand,wc,ws,13,wu,5);Check(Readback(dev.Get(),ctx.Get(),color,16).bytes==before.bytes,"queued history differs from ordinary history");
        dispatch(hands,wc,ws,13,wu,4);auto after=Readback(dev.Get(),ctx.Get(),color,16);
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){unsigned i=y*W+x;auto c=pixel(after,i),pre=pixel(before,i);
            Check(!(c[0]>.9f&&c[1]<.1f&&c[2]>.9f),"source-edge poison returned through world/fill");
            if(sky)Check(c[1]>.1f&&c[3]==1,"new black sky hole");
            if(i==hand){Check(c==native[i],"native edge hand cropped/feathered");continue;}
            if(scenario>=3&&pre[3]==1)Check(std::abs(pre[0]-.2f)<1e-5f,"feather borrowed wrong depth/hand color");
            bool interior=x>B+F&&x<W-B-F&&y>B+F&&y<H-B-F;
            if(moving&&interior)Check(std::abs(pre[0]-.7f)<1e-5f,"moving surface blended old color");
        }
        if(scenario==0){
            // Clean but differently lit sources must meet continuously at the
            // translated history cutoff; moving actors are tested separately.
            float previous=0;bool have=false;
            unsigned count=vertical?H:W;
            for(unsigned q=B+F+1;q<count-B-F-1;++q){
                unsigned x=vertical?W/2:q,y=vertical?q:H/2;
                auto c=pixel(before,y*W+x);
                if(have)Check(std::abs(c[0]-previous)<.11f,"hard color handoff seam");
                previous=c[0];have=true;
            }
        }
        // Force genuine gaps and independently verify both stereo repair
        // routes cannot reintroduce either source's rejected border.
        if(scenario==0&&!vertical){
            auto sc=wc;for(unsigned i=0;i<16;++i)sc[i]=i%5==0?1.f:0.f;
            sc[24]=sc[27]=-1;sc[25]=sc[26]=1;sc[29]=0;sc[30]=sc[31]=1;sc[38]=sc[39]=2;sc[40]=B;
            ID3D11ShaderResourceView* ss[]{oc.srv.Get(),od.srv.Get(),outZ.srv.Get(),nullptr,nullptr,motion.srv.Get(),cam.srv.Get(),hd.srv.Get(),omask.srv.Get(),hmask.srv.Get()};
            ID3D11UnorderedAccessView* su[]{color.uav.Get(),atomic.uav.Get(),nullptr};
            const float emptyColor[4]{};const UINT empty[]{~0u,~0u,~0u,~0u},ones[]{1,1,1,1};
            ctx->ClearUnorderedAccessViewFloat(color.uav.Get(),emptyColor);ctx->ClearUnorderedAccessViewUint(atomic.uav.Get(),empty);
            dispatch(depthCS,sc,ss,10,su,3);dispatch(colorCS,sc,ss,10,su,3);auto dense=Readback(dev.Get(),ctx.Get(),color,16);
            for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){auto c=pixel(dense,y*W+x);
                if(x<B||x>=W-B||y<B||y>=H-B)Check(c[3]==0,"stereo repair reused rejected border");
                else Check(std::abs(c[0]-.7f)<1e-5f&&c[3]==1,"stereo repair lost safe interior");}
            ctx->ClearUnorderedAccessViewFloat(color.uav.Get(),emptyColor);ctx->ClearUnorderedAccessViewUint(atomic.uav.Get(),empty);
            ctx->ClearUnorderedAccessViewUint(queue.DemandUAV(),ones);
            ctx->UpdateSubresource(cb.Get(),0,nullptr,sc.data(),0,0);auto* b=cb.Get();ctx->CSSetConstantBuffers(0,1,&b);
            ctx->CSSetShaderResources(0,10,ss);ctx->CSSetUnorderedAccessViews(0,3,su,nullptr);
            queue.Dispatch(ctx.Get(),buildQueue.cs.Get(),queued.cs.Get());ctx->ClearState();
            dispatch(colorCS,sc,ss,10,su,3);Check(Readback(dev.Get(),ctx.Get(),color,16).bytes==dense.bytes,"queued/dense guarded repair differ");
        }
    }
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;HR(messages->GetMessage(i,nullptr,&n));std::vector<char> b(n);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());HR(messages->GetMessage(i,m,&n));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS peripheral color "<<checks<<" checks "<<(software?"WARP":"hardware")<<" debug\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
