// Exact production shader: clear-sky rotation, current-eye sky, and the
// first fallback sample at a history viewport boundary.
#define main AFWReplayUnusedMain
#include "AFWRuntimeReplay.cpp"
#undef main
#include <d3d11sdklayers.h>
#include "../DrvOpenXR/AFWProjectionDepth.h"
#include <limits>
int main(int argc,char** argv)try{
    if(argc<2)throw std::runtime_error("provider.cpp [--hardware|--warp] [--native-entry]");
    const bool hw=argc>2&&std::string(argv[2])=="--hardware";
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,hw?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;Check(dev.As(&messages));
    auto source=Embedded(Read(argv[1]),"s_warpShaderHLSL");
    auto warp=Compile(dev.Get(),source,(argc>3&&std::string(argv[3])=="--native-entry")?"CSNativeWorld":"CSMain"),hands=Compile(dev.Get(),source,"CSNativeHands");
    constexpr unsigned W=64,H=32;unsigned checks=0;
    auto require=[&](bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);};
    {
        std::array<float,16> vp{};const float a=350000.f/(350000.f-13);
        vp[0]=vp[5]=1;vp[10]=a;vp[11]=1;vp[14]=-13*a;float recovered=0;
        require(afw_projection::InfiniteDepth(vp.data(),recovered)&&recovered==a,"actual near/far projection coefficient lost");
        vp[2]=.6f*a;vp[3]=.6f;vp[10]=.8f*a;vp[11]=.8f;
        require(afw_projection::InfiniteDepth(vp.data(),recovered)&&std::abs(recovered-a)<1e-7,"rotated projection changed infinite depth");
        vp[14]=1234;vp[15]=1234/a;
        require(afw_projection::InfiniteDepth(vp.data(),recovered)&&std::abs(recovered-a)<1e-7,"camera translation changed infinite depth");
        vp[6]=.1f;require(!afw_projection::InfiniteDepth(vp.data(),recovered),"oblique clip plane accepted");vp[6]=0;
        vp[3]=vp[11]=0;require(!afw_projection::InfiniteDepth(vp.data(),recovered),"orthographic camera accepted");
        vp[11]=1;vp[2]=0;vp[10]=-0.001f;require(!afw_projection::InfiniteDepth(vp.data(),recovered),"reverse Z accepted");
        vp[0]=std::numeric_limits<float>::quiet_NaN();require(!afw_projection::InfiniteDepth(vp.data(),recovered),"nonfinite camera accepted");
    }
    auto input=[&](DXGI_FORMAT f,unsigned bpp,const void* bytes){Dump d{{"AFWTEX1",1,36,W,H,unsigned(f),bpp,W*bpp},{}};
        d.bytes.resize(W*H*bpp);memcpy(d.bytes.data(),bytes,d.bytes.size());return Make(dev.Get(),W,H,f,&d);};
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;Check(dev->CreateSamplerState(&sd,&sampler));
    for(int direction:{-1,1})for(int scenario=0;scenario<17;++scenario){
        const bool borderScenario=scenario>=11;
        const bool sky=scenario<4||(scenario>=8&&scenario<=10)||scenario==13;const float d=sky?1.f:.8f;
        std::vector<std::array<float,4>> old(W*H),current(W*H,{{.8f,.7f,.6f,0}}),native(W*H,{{1,0,1,1}});
        std::vector<float> z(W*H,d),otherZ=z;std::vector<uint8_t> masks(W*H),otherMask=masks;
        std::vector<std::array<float,2>> mv(W*H,{{0,0}});
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x)old[y*W+x]={.1f+.5f*x/W,.2f+.5f*y/H,.7f,1};
        std::array<float,128> cb{};for(int i:{0,5,10,15,52,57,62,67,84,89,94,99})cb[i]=1;
        cb[16]=W;cb[17]=H;cb[18]=5;cb[19]=100000;cb[28]=1;cb[32]=W;cb[33]=H;
        cb[20]=cb[23]=cb[116]=cb[119]=-1;cb[21]=cb[22]=cb[117]=cb[118]=1;
        cb[39]=cb[124]=cb[125]=cb[126]=cb[127]=1;
        const float angle=direction*.09f,a=scenario>=9?350000.f/(350000.f-13):cb[19]/(cb[19]-cb[18]);
        if(scenario>=9){cb[40]=cb[41]=a;cb[47]=-1;}
        if(scenario==0||(scenario>=9&&scenario<=10)){ // actual projection differs from XR near/far defaults
            cb[52]=std::cos(angle);cb[54]=-a*std::sin(angle);cb[55]=-std::sin(angle);
            cb[64]=std::sin(angle);cb[66]=a*(std::cos(angle)-1);cb[67]=std::cos(angle);
        }else{
            cb[64]=direction*.3f; // displaced history at horizontal viewport edge
            if(scenario==7){cb[64]=0;cb[65]=direction*.3f;} // vertical edge
        }
        if(scenario==8){const float b=cb[18]*a,t=direction*20.f;
            cb[60]=-t/b;cb[64]=t*a/b;} // physical camera translation cancels at infinity
        if(scenario==10){ // current and previous projection can have different far depths
            const float previous=400000.f/(400000.f-13);cb[41]=previous;
            cb[54]=previous/a*cb[54];cb[66]=previous*std::cos(angle)-a;
        }
        if(scenario==1||scenario==2||scenario==3){cb[122]=1;cb[87]=100; // eye translation must NOT move sky
            if(scenario==2)std::fill(otherZ.begin(),otherZ.end(),.7f); // foreground cannot be sky
            if(scenario==3)std::fill(otherMask.begin(),otherMask.end(),255);}
        if(scenario==5||scenario==6)for(unsigned y=0;y<H;++y){const auto i=y*W+(direction<0?0:W-1);
            old[i]={1,0,0,1};if(scenario==5)z[i]=.4f;else masks[i]=255;} // no red foreground/hand edge fallback
        if(borderScenario){
            cb[40]=cb[41]=a;cb[42]=4;cb[47]=-2;
            if(scenario==12){cb[64]=0;cb[65]=direction*.3f;}
            if(scenario==14)cb[122]=1; // fresh depth-validated color before spatial fill
            for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x)
                if(x<4||x>=W-4||y<4||y>=H-4)old[y*W+x]={1,0,0,1};
            // Excluding a glow must not weaken the existing hand/depth filters
            // at the first surviving source column.
            if(scenario==15||scenario==16)for(unsigned y=0;y<H;++y){auto i=y*W+(direction<0?4:W-5);
                old[i]={1,0,0,1};if(scenario==15)z[i]=.4f;else masks[i]=255;}
        }
        auto history=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,old.data()),other=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,current.data());
        auto nativeColor=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,native.data());
        auto hz=input(DXGI_FORMAT_R32_FLOAT,4,z.data()),oz=input(DXGI_FORMAT_R32_FLOAT,4,otherZ.data());
        std::vector<float> tzData(W*H,d);auto tz=input(DXGI_FORMAT_R32_FLOAT,4,tzData.data());
        auto hm=input(DXGI_FORMAT_R8_UINT,1,masks.data()),om=input(DXGI_FORMAT_R8_UINT,1,otherMask.data());
        std::vector<uint8_t> emptyMask(W*H);
        const unsigned nativeEdge=(H/2)*W+(direction<0?0:W-1);
        if(borderScenario&&!sky)emptyMask[nativeEdge]=255;
        auto nm=input(DXGI_FORMAT_R8_UINT,1,emptyMask.data());
        auto motion=input(DXGI_FORMAT_R32G32_FLOAT,8,mv.data());
        auto color=Make(dev.Get(),W,H,DXGI_FORMAT_R32G32B32A32_FLOAT),outZ=Make(dev.Get(),W,H,DXGI_FORMAT_R32_FLOAT),outMV=Make(dev.Get(),W,H,DXGI_FORMAT_R32G32_FLOAT);
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(cb);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init{cb.data(),0,0};ComPtr<ID3D11Buffer> buffer;Check(dev->CreateBuffer(&bd,&init,&buffer));
        ID3D11ShaderResourceView* srvs[13]{history.srv.Get(),nullptr,hz.srv.Get(),nativeColor.srv.Get(),nullptr,nullptr,other.srv.Get(),oz.srv.Get(),hm.srv.Get(),om.srv.Get(),nm.srv.Get(),tz.srv.Get(),motion.srv.Get()};
        ID3D11UnorderedAccessView* uavs[4]{color.uav.Get(),nullptr,outMV.uav.Get(),outZ.uav.Get()};
        auto dispatch=[&](ID3D11ComputeShader* shader){auto* b=buffer.Get();auto* s=sampler.Get();ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetSamplers(0,1,&s);
            ctx->CSSetShaderResources(0,13,srvs);ctx->CSSetUnorderedAccessViews(0,4,uavs,nullptr);ctx->CSSetShader(shader,nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);ctx->ClearState();};
        dispatch(warp.Get());auto pre=Readback(dev.Get(),ctx.Get(),color,16);
        dispatch(hands.Get());auto post=Readback(dev.Get(),ctx.Get(),color,16);
        for(unsigned y=4;y<H-4;++y)for(unsigned x=4;x<W-4;++x){
            const float nx=2.f*(x+.5f)/W-1,ny=1-2.f*(y+.5f)/H;
            float hx=x+direction*.15f*W,hy=float(y);
            if(scenario==0||(scenario>=9&&scenario<=10)){const float w=-std::sin(angle)*nx+std::cos(angle);
                hx=((std::cos(angle)*nx+std::sin(angle))/w*.5f+.5f)*W-.5f;
                hy=(.5f-ny/w*.5f)*H-.5f;}
            if(scenario==7||scenario==12){hx=float(x);hy=y-direction*.15f*H;}
            if(scenario==8){hx=float(x);hy=float(y);}
            bool in=hx>=0&&hx<=W-1&&hy>=0&&hy<=H-1;
            float before[4],after[4];memcpy(before,pre.bytes.data()+(y*W+x)*16,16);memcpy(after,post.bytes.data()+(y*W+x)*16,16);
            if((scenario==0||(scenario>=8&&scenario<=10))&&in){require(before[3]==1,"rotated clear sky rejected as finite far geometry");
                require(std::abs(before[0]-(.1f+.5f*hx/W))<.00005f&&std::abs(before[1]-(.2f+.5f*hy/H))<.00005f,"sky ray rotation changed correspondence");}
            if(!in&&scenario==1)require(std::abs(before[0]-.8f)<.00005f&&before[3]==1,"available current-eye sky not gathered / translated like geometry");
            if(!in&&(scenario==2||scenario==3))require(before[3]==0,"current foreground/hand accepted as sky");
            if(!in&&(scenario==4||scenario==7)){const float ex=std::clamp(hx,0.f,float(W-1)),ey=std::clamp(hy,0.f,float(H-1));
                require(std::abs(after[0]-(.1f+.5f*ex/W))<.00005f&&std::abs(after[1]-(.2f+.5f*ey/H))<.00005f,"edge fallback skipped nearest valid sample and created a seam");}
            if(scenario<4)require(after[3]==1&&after[2]>.5f,"sky border became black / borrowed foreground");
            if(!in&&(scenario==5||scenario==6))require(after[0]<.8f&&after[2]>.5f,"border fallback resurrected foreground or historical hand");
            if(in&&before[3]==1)require(!memcmp(before,after,16),"valid history overwritten by fallback");
            if(borderScenario){
                require(after[3]==1&&after[2]>.5f,"excluded historical glow returned / created a black hole");
                if(scenario<14){const float ex=std::clamp(hx,4.f,float(W-5)),ey=std::clamp(hy,4.f,float(H-5));
                    require(std::abs(after[0]-(.1f+.5f*ex/W))<.00005f&&std::abs(after[1]-(.2f+.5f*ey/H))<.00005f,"inset donor shifted the interior or created a boundary jump");}
                if(scenario==14&&(hx<3.5f||hx>W-4.5f))
                    require(std::abs(before[0]-.8f)<.00005f&&std::abs(after[0]-.8f)<.00005f,"excluded history did not prefer valid current-eye color");
            }
        }
        if(borderScenario&&!sky){float edge[4];memcpy(edge,post.bytes.data()+nativeEdge*16,16);
            require(edge[0]==1&&edge[1]==0&&edge[2]==1&&edge[3]==1,"history border exclusion cropped native hands");}
    }
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;messages->GetMessage(i,nullptr,&n);std::vector<uint8_t> bytes(n);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());Check(messages->GetMessage(i,m,&n));if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);}
    std::cout<<"PASS view edges "<<checks<<" checks, "<<(hw?"hardware":"WARP")<<" debug\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
