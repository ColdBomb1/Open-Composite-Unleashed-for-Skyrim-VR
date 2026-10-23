// Reproduce depth-consistent old NPC color overlapping a current silhouette.
// Run the exact embedded production kernels on a D3D debug device.
#define main AFWReplayUnusedMain
#include "AFWRuntimeReplay.cpp"
#undef main
#include <d3d11sdklayers.h>
#include <limits>

int main(int argc,char** argv)try{
    if(argc<2)throw std::runtime_error("provider.cpp [--hardware|--warp] [--native-entry]");
    const bool hardware=argc>2&&std::string(argv[2])=="--hardware";
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,
        nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;Check(dev.As(&messages));
    const auto shader=Embedded(Read(argv[1]),"s_warpShaderHLSL");
    auto warp=Compile(dev.Get(),shader,(argc>3&&std::string(argv[3])=="--native-entry")?"CSNativeWorld":"CSMain"),hands=Compile(dev.Get(),shader,"CSNativeHands");
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;Check(dev->CreateSamplerState(&sd,&sampler));
    constexpr unsigned W=40,H=24;unsigned checks=0;
    auto require=[&](bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);};
    auto input=[&](DXGI_FORMAT fmt,unsigned bpp,const void* bytes){
        Dump d{{"AFWTEX1",1,36,W,H,unsigned(fmt),bpp,W*bpp},{}};
        d.bytes.resize(W*H*bpp);memcpy(d.bytes.data(),bytes,d.bytes.size());return Make(dev.Get(),W,H,fmt,&d);};
    for(int eye=0;eye<2;++eye)for(int scenario=0;scenario<18;++scenario){
        const int move=eye?-2:2;
        const float shift=eye?-.35f:.35f;
        std::vector<std::array<float,4>> old(W*H,{{0,0,1,1}}),other=old,native(W*H,{{1,0,1,1}});
        std::vector<float> oldZ(W*H,.98f),targetZ=oldZ,otherZ=oldZ;
        std::vector<uint8_t> hm(W*H),nm(W*H),om(W*H);
        std::vector<std::array<float,2>> camera(W*H,{{.02f,-.03f}}),mv=camera;
        for(unsigned y=0;y<H;++y)for(int x=0;x<int(W);++x){
            const auto i=y*W+x;
            if(x>=12&&x<26){old[i]={float(x-12)/14,.4f,0,1};oldZ[i]=.8f;mv[i][0]+=float(move)/W;}
            if(x>=12+move&&x<26+move){other[i]={float(x-12-move)/14,.4f,0,1};targetZ[i]=otherZ[i]=.8f;}
            if(y<2)nm[i]=255; // target hands have unconditional final ownership
        }
        bool preferCurrent=scenario==0||scenario==13||scenario==15||scenario==17;
        if(scenario==1)mv=camera; // camera-only motion must retain history
        if(scenario==3)for(auto& v:mv)v[0]=std::numeric_limits<float>::quiet_NaN();
        if(scenario==4)for(auto& v:camera)v[1]=std::numeric_limits<float>::infinity();
        if(scenario==5)std::fill(otherZ.begin(),otherZ.end(),.4f); // hidden in current eye
        if(scenario==6)std::fill(om.begin(),om.end(),255); // current-eye player
        if(scenario==8)for(auto& c:other)c[0]=std::numeric_limits<float>::quiet_NaN();
        if(scenario==10){std::fill(targetZ.begin(),targetZ.end(),1.f);std::fill(oldZ.begin(),oldZ.end(),1.f);std::fill(otherZ.begin(),otherZ.end(),1.f);}
        if(scenario==11||scenario==13)for(unsigned i=0;i<W*H;++i)mv[i]={camera[i][0]+(scenario==11?.25f:.75f)/W,camera[i][1]};
        if(scenario==15){ // no camera movement, actor still moves
            for(unsigned i=0;i<W*H;++i){mv[i][0]-=camera[i][0];mv[i][1]-=camera[i][1];camera[i]={0,0};}
        }
        if(scenario>=16){ // bridge rounding under camera motion vs independent actor motion
            for(unsigned i=0;i<W*H;++i){camera[i]={30.f/W,0};mv[i]={camera[i][0]+(scenario==16?1.f:2.f)/W,0};}
        }
        for(unsigned i=0;i<2*W;++i)targetZ[i]=.6f;
        std::vector<std::array<float,2>> nativeMV(W*H,{{0,0}});
        auto history=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,old.data()),target=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,native.data());
        auto otherColor=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,other.data());
        auto hz=input(DXGI_FORMAT_R32_FLOAT,4,oldZ.data()),tz=input(DXGI_FORMAT_R32_FLOAT,4,targetZ.data()),oz=input(DXGI_FORMAT_R32_FLOAT,4,otherZ.data());
        auto historyMask=input(DXGI_FORMAT_R8_UINT,1,hm.data()),targetMask=input(DXGI_FORMAT_R8_UINT,1,nm.data()),otherMask=input(DXGI_FORMAT_R8_UINT,1,om.data());
        auto motion=input(DXGI_FORMAT_R32G32_FLOAT,8,mv.data()),cameraMotion=input(DXGI_FORMAT_R32G32_FLOAT,8,camera.data());
        auto nativeMotion=input(DXGI_FORMAT_R32G32_FLOAT,8,nativeMV.data());
        auto color=Make(dev.Get(),W,H,DXGI_FORMAT_R32G32B32A32_FLOAT),outZ=Make(dev.Get(),W,H,DXGI_FORMAT_R32_FLOAT),outMV=Make(dev.Get(),W,H,DXGI_FORMAT_R32G32_FLOAT);
        std::array<float,128> cb{};for(int i:{0,5,10,15,52,57,62,67,84,89,94,99})cb[i]=1;
        cb[16]=W;cb[17]=H;cb[18]=.1f;cb[19]=100;cb[28]=1;cb[32]=W;cb[33]=H;
        cb[20]=cb[23]=cb[116]=cb[119]=-1;cb[21]=cb[22]=cb[117]=cb[118]=1;
        cb[38]=cb[39]=cb[122]=cb[124]=cb[125]=cb[126]=cb[127]=1;cb[51]=2;
        const float z=.1f*100/(100-.8f*(100-.1f));cb[87]=shift*2*z/W;
        if(scenario==2)cb[51]=1; // camera present, game motion unavailable
        if(scenario==7)cb[87]=100; // offscreen correspondence
        if(scenario==9)cb[122]=0; // no current-eye contract
        if(scenario==12)cb[38]=0; // object-motion control disabled
        if(scenario==14)cb[51]=0; // camera motion unavailable
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(cb);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init{cb.data(),0,0};ComPtr<ID3D11Buffer> buffer;Check(dev->CreateBuffer(&bd,&init,&buffer));
        ID3D11ShaderResourceView* srvs[13]{history.srv.Get(),nullptr,hz.srv.Get(),target.srv.Get(),motion.srv.Get(),cameraMotion.srv.Get(),
            otherColor.srv.Get(),oz.srv.Get(),historyMask.srv.Get(),otherMask.srv.Get(),targetMask.srv.Get(),tz.srv.Get(),nativeMotion.srv.Get()};
        if(scenario==2)srvs[4]=nullptr;if(scenario==14)srvs[5]=nullptr;
        ID3D11UnorderedAccessView* uavs[4]{color.uav.Get(),nullptr,outMV.uav.Get(),outZ.uav.Get()};
        auto dispatch=[&](ID3D11ComputeShader* cs){auto* b=buffer.Get();auto* s=sampler.Get();
            ctx->CSSetSamplers(0,1,&s);ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetShaderResources(0,13,srvs);
            ctx->CSSetUnorderedAccessViews(0,4,uavs,nullptr);ctx->CSSetShader(cs,nullptr,0);ctx->Dispatch((W+7)/8,(H+15)/16,1);ctx->ClearState();};
        dispatch(warp.Get());const auto pre=Readback(dev.Get(),ctx.Get(),color,16);
        for(unsigned y=2;y<H;++y)for(unsigned x=16;x<22;++x){ // both old and current NPC: same depth, different texture
            float c[4];memcpy(c,pre.bytes.data()+(y*W+x)*16,16);
            const float expected=preferCurrent?(float(x)+shift-12-move)/14:old[y*W+x][0];
            if(std::abs(c[0]-expected)>.00005f)std::cerr<<"eye="<<eye<<" scenario="<<scenario<<" x="<<x<<" got="<<c[0]<<" expected="<<expected<<'\n';
            require(std::abs(c[0]-expected)<.00005f&&c[3]==1,"moving same-depth surface kept stale NPC color / unsafe current surface accepted");
        }
        dispatch(hands.Get());const auto post=Readback(dev.Get(),ctx.Get(),color,16);
        for(unsigned i=0;i<W*H;++i){float before[4],after[4];memcpy(before,pre.bytes.data()+i*16,16);memcpy(after,post.bytes.data()+i*16,16);
            if(nm[i])require(!memcmp(after,native[i].data(),16),"native hands lost final ownership");
            else if(before[3]==1)require(!memcmp(before,after,16),"validated world overwritten by final history fill");}
    }
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;messages->GetMessage(i,nullptr,&n);std::vector<uint8_t> b(n);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());Check(messages->GetMessage(i,m,&n));
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);}
    std::cout<<"PASS moving history "<<checks<<" checks, "<<(hardware?"hardware":"WARP")<<" debug\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
