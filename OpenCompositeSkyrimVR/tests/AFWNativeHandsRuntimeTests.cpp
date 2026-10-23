// Executes the EXACT embedded runtime shaders, not a replacement algorithm.
#define main AFWReplayMain
#include "AFWRuntimeReplay.cpp"
#undef main
#include <d3d11sdklayers.h>
#include "AFWNativeHistoryTests.h"
int main(int argc,char**argv)try{
    if(argc<2)throw std::runtime_error("provider.cpp [--hardware]");
    const bool hw=argc>2&&std::string(argv[2])=="--hardware";
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,hw?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;Check(dev.As(&messages));
    auto text=Embedded(Read(argv[1]),"s_warpShaderHLSL");
    auto warp=Compile(dev.Get(),text,"CSMain"),hands=Compile(dev.Get(),text,"CSNativeHands");
    auto nativeWorld=Compile(dev.Get(),text,"CSNativeWorld");
    auto stereo=Embedded(Read(argv[1]),"s_stereoScatterShaderHLSL");
    for(auto entry:{"CSDepth","CSColor","CSBodyDepth","CSBodyResolve"})Compile(dev.Get(),stereo,entry);
    constexpr UINT W=37,H=23;unsigned checks=0;
    auto assertThat=[&](bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);};
    auto input=[&](DXGI_FORMAT fmt,unsigned bpp,const void* bytes){
        Dump d{{"AFWTEX1",1,36,W,H,unsigned(fmt),bpp,W*bpp},{}};
        d.bytes.resize(W*H*bpp);memcpy(d.bytes.data(),bytes,d.bytes.size());return Make(dev.Get(),W,H,fmt,&d);};
    for(unsigned eye=0;eye<2;++eye)for(unsigned motion=0;motion<2;++motion){
        std::vector<std::array<float,4>> old(W*H),native(W*H);
        std::vector<float> z(W*H,.5f),nz(W*H,.3f);
        std::vector<std::array<float,2>> mv(W*H,{{.01f,-.02f}});
        std::vector<uint8_t> previousMask(W*H),currentMask(W*H);
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){auto i=y*W+x;
            bool previous=x>=13&&x<23&&y>=3&&y<20;
            bool current=x>=(eye?24:2)&&x<(eye?34:12)&&y>=4&&y<19;
            previousMask[i]=previous?255:0;currentMask[i]=current?255:0;
            old[i]=previous?std::array<float,4>{1,0,0,1}:std::array<float,4>{0,0,.75f,1};
            native[i]=current?std::array<float,4>{0,float(x)/W,float(y)/H,1}:std::array<float,4>{1,1,0,1};
        }
        auto history=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,old.data());
        auto target=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,native.data());
        auto depth=input(DXGI_FORMAT_R32_FLOAT,4,z.data()),nativeDepth=input(DXGI_FORMAT_R32_FLOAT,4,nz.data());
        auto motionTex=input(DXGI_FORMAT_R32G32_FLOAT,8,mv.data());
        auto historyMask=input(DXGI_FORMAT_R8_UINT,1,previousMask.data()),nativeMask=input(DXGI_FORMAT_R8_UINT,1,currentMask.data());
        auto color=Make(dev.Get(),W,H,DXGI_FORMAT_R32G32B32A32_FLOAT);
        auto outZ=Make(dev.Get(),W,H,DXGI_FORMAT_R32_FLOAT),outMV=Make(dev.Get(),W,H,DXGI_FORMAT_R32G32_FLOAT);
        std::array<float,128> cb{};for(auto i:{0,5,10,15})cb[i]=1;
        cb[16]=W;cb[17]=H;cb[18]=.1f;cb[19]=100;
        cb[20]=cb[23]=cb[24]=cb[27]=-1;cb[21]=cb[22]=cb[25]=cb[26]=1;
        cb[28]=1;cb[29]=8;cb[32]=W;cb[33]=H;cb[39]=1;cb[124]=1;cb[126]=1;
        if(motion)cb[3]=.001f; // fractional history sampling must not blend red edges
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(cb);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init{cb.data(),0,0};ComPtr<ID3D11Buffer> buffer;Check(dev->CreateBuffer(&bd,&init,&buffer));
        ID3D11ShaderResourceView* srvs[13]{history.srv.Get(),nullptr,depth.srv.Get(),target.srv.Get(),nullptr,nullptr,nullptr,nullptr,
            historyMask.srv.Get(),nullptr,nativeMask.srv.Get(),nativeDepth.srv.Get(),motionTex.srv.Get()};
        ID3D11UnorderedAccessView* uavs[4]{color.uav.Get(),nullptr,outMV.uav.Get(),outZ.uav.Get()};
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD=D3D11_FLOAT32_MAX;ComPtr<ID3D11SamplerState> sampler;Check(dev->CreateSamplerState(&sd,&sampler));
        auto* s=sampler.Get();auto* b=buffer.Get();ctx->CSSetSamplers(0,1,&s);ctx->CSSetConstantBuffers(0,1,&b);
        ctx->CSSetShaderResources(0,13,srvs);ctx->CSSetUnorderedAccessViews(0,4,uavs,nullptr);
        ctx->CSSetShader(warp.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);
        ctx->CSSetShader(hands.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);ctx->ClearState();
        auto c=Readback(dev.Get(),ctx.Get(),color,16),d=Readback(dev.Get(),ctx.Get(),outZ,4),m=Readback(dev.Get(),ctx.Get(),outMV,8);
        for(unsigned i=0;i<W*H;++i){float rgb[4],dz,mvOut[2];memcpy(rgb,c.bytes.data()+i*16,16);memcpy(&dz,d.bytes.data()+i*4,4);memcpy(mvOut,m.bytes.data()+i*8,8);
            if(currentMask[i]){assertThat(!memcmp(rgb,native[i].data(),16),"native hand color shifted/filtered");
                assertThat(dz==nz[i]&&!memcmp(mvOut,mv[i].data(),8),"native tuple mismatch");}
            else assertThat(rgb[0]==0&&rgb[1]==0&&std::abs(rgb[2]-.75f)<1e-5&&rgb[3]==1,"historical hand or skipped native background leaked");
        }
        // V86 dependency test: late partner-color optimization may only omit
        // current target pixels that no temporal consumer reads. Poison every
        // non-hand target pixel, including alpha, while leaving history, current
        // opposite-eye donors, depth/motion and exact hand pixels unchanged.
        // Cover legacy temporal, camera-history and the specialized world entry.
        // This is not a claim about non-temporal/current-eye or debug-oracle use.
        for(unsigned mode=0;mode<4;++mode){
            auto constants=cb;
            const bool composeHands=mode!=2;
            constants[126]=composeHands?1.f:0.f;
            constants[127]=(mode==1||mode==3)?1.f:0.f;
            for(unsigned k:{0u,5u,10u,15u})constants[52+k]=1;
            constants[64]=motion?2.f/W:0.f;
            ctx->UpdateSubresource(buffer.Get(),0,nullptr,constants.data(),0,0);
            auto run=[&](const auto& colors){
                ctx->UpdateSubresource(target.tex.Get(),0,nullptr,colors.data(),W*16,0);
                ctx->CSSetSamplers(0,1,&s);ctx->CSSetConstantBuffers(0,1,&b);
                ctx->CSSetShaderResources(0,13,srvs);ctx->CSSetUnorderedAccessViews(0,4,uavs,nullptr);
                ctx->CSSetShader(mode==3?nativeWorld.Get():warp.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);
                if(composeHands){ctx->CSSetShader(hands.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);}
                ctx->ClearState();
                return std::array<Dump,3>{Readback(dev.Get(),ctx.Get(),color,16),Readback(dev.Get(),ctx.Get(),outZ,4),Readback(dev.Get(),ctx.Get(),outMV,8)};
            };
            const auto baseline=run(native);auto poisoned=native;
            for(unsigned i=0;i<W*H;++i)if(!currentMask[i])poisoned[i].fill(std::numeric_limits<float>::quiet_NaN());
            const auto reduced=run(poisoned);
            for(unsigned plane=0;plane<3;++plane)assertThat(baseline[plane].bytes==reduced[plane].bytes,
                "temporal output depends on current partner color outside native-hand coverage");
            if(composeHands){
                // Positive control: current hand color really is consumed.
                for(unsigned i=0;i<W*H;++i)if(currentMask[i])poisoned[i]={.9f,.1f,.8f,1};
                const auto changed=run(poisoned);
                assertThat(baseline[0].bytes!=changed[0].bytes,"hand-color dependency test was vacuous");
            }
        }
    }
    checks += TestNativeHistoryPriority(dev.Get(),ctx.Get(),text,stereo);
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;messages->GetMessage(i,nullptr,&n);std::vector<uint8_t> b(n);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());Check(messages->GetMessage(i,m,&n));
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);}
    std::cout<<"PASS native hand runtime "<<checks<<" pixel checks, "<<(hw?"hardware":"WARP")<<" debug\n";return 0;
}catch(const std::exception&e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
