// Exercise the exact production shader with a newly visible moving surface.
// The target eye has current depth but no world color. History has background.
#define main AFWReplayUnusedMain
#include "AFWRuntimeReplay.cpp"
#undef main
#include <d3d11sdklayers.h>
#include <limits>

int main(int argc,char**argv)try{
    if(argc<2)throw std::runtime_error("provider.cpp [--hardware]");
    bool hardware=argc>2&&std::string(argv[2])=="--hardware";
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,
        nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;Check(dev.As(&messages));
    const auto shader=Embedded(Read(argv[1]),"s_warpShaderHLSL");
    auto warp=Compile(dev.Get(),shader,"CSMain"),hands=Compile(dev.Get(),shader,"CSNativeHands");
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;Check(dev->CreateSamplerState(&sd,&sampler));
    constexpr unsigned W=40,H=24;unsigned checks=0;
    auto require=[&](bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);};
    auto input=[&](DXGI_FORMAT fmt,unsigned bpp,const void* bytes){
        Dump d{{"AFWTEX1",1,36,W,H,unsigned(fmt),bpp,W*bpp},{}};
        d.bytes.resize(W*H*bpp);memcpy(d.bytes.data(),bytes,d.bytes.size());return Make(dev.Get(),W,H,fmt,&d);};
    // Both stereo directions, enlargement that leaves holes in a point scatter,
    // fractional-pixel movement, reverse V, occlusion, hand masks and bad inputs.
    for(int eye=0;eye<2;++eye)for(int scenario=0;scenario<16;++scenario){
        std::vector<std::array<float,4>> old(W*H,{{0,0,1,1}}),other(W*H),native(W*H,{{1,0,1,1}});
        std::vector<float> oldZ(W*H,.98f),targetZ(W*H,.8f),otherZ(W*H,.8f);
        std::vector<uint8_t> hm(W*H),nm(W*H),om(W*H);
        std::vector<std::array<float,2>> mv(W*H,{{0,0}});
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x)other[y*W+x]={float(x)/W,float(y)/H,.2f,0};
        if(scenario==1)std::fill(otherZ.begin(),otherZ.end(),.4f); // occluder, no matching surface
        if(scenario==2)std::fill(om.begin(),om.end(),255); // other eye's hands
        if(scenario==3)std::fill(nm.begin(),nm.end(),255); // exact target hands remain last
        if(scenario==4)oldZ=targetZ; // valid history retains priority
        if(scenario==5)std::fill(targetZ.begin(),targetZ.end(),1.f); // sky is not finite geometry
        if(scenario==6)std::fill(otherZ.begin(),otherZ.end(),std::numeric_limits<float>::quiet_NaN());
        if(scenario==10)for(auto& c:other)c[0]=std::numeric_limits<float>::quiet_NaN();
        if(scenario==11)for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x)if(x<W/2){otherZ[y*W+x]=.4f;other[y*W+x]={1,0,0,1};}
        if(scenario>=12){
            // An old red NPC covered the center; the current target sees
            // background there, hidden in the other eye. The final spatial
            // fallback must not resurrect the rejected red silhouette.
            std::fill(otherZ.begin(),otherZ.end(),.4f);
            if(scenario==14){std::fill(targetZ.begin(),targetZ.end(),1.f);std::fill(oldZ.begin(),oldZ.end(),1.f);}
            for(unsigned y=0;y<H;++y)for(unsigned x=W/2-3;x<W/2+3;++x){old[y*W+x]={1,0,0,1};oldZ[y*W+x]=scenario==15?.83f:.6f;}
        }
        auto history=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,old.data());
        auto target=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,native.data());
        auto otherColor=input(DXGI_FORMAT_R32G32B32A32_FLOAT,16,other.data());
        auto hz=input(DXGI_FORMAT_R32_FLOAT,4,oldZ.data()),tz=input(DXGI_FORMAT_R32_FLOAT,4,targetZ.data()),oz=input(DXGI_FORMAT_R32_FLOAT,4,otherZ.data());
        auto historyMask=input(DXGI_FORMAT_R8_UINT,1,hm.data()),targetMask=input(DXGI_FORMAT_R8_UINT,1,nm.data()),otherMask=input(DXGI_FORMAT_R8_UINT,1,om.data());
        auto motion=input(DXGI_FORMAT_R32G32_FLOAT,8,mv.data());
        auto color=Make(dev.Get(),W,H,DXGI_FORMAT_R32G32B32A32_FLOAT),outZ=Make(dev.Get(),W,H,DXGI_FORMAT_R32_FLOAT),outMV=Make(dev.Get(),W,H,DXGI_FORMAT_R32G32_FLOAT);
        std::array<float,128> cb{};for(int i:{0,5,10,15,52,57,62,67,84,89,94,99})cb[i]=1;
        cb[16]=W;cb[17]=H;cb[18]=.1f;cb[19]=100;cb[28]=1;cb[32]=W;cb[33]=H;
        cb[20]=cb[23]=-.5f;cb[21]=cb[22]=.5f;
        cb[116]=cb[119]=-1;cb[117]=cb[118]=1;
        cb[39]=cb[122]=cb[124]=cb[125]=cb[126]=cb[127]=1;
        const float z=.1f*100/(100-.8f*(100-.1f));
        const float shift=eye?.65f:-.65f;
        cb[87]=shift*2*z/W; // target -> other row-major translation
        if(scenario==7)cb[122]=0; // absent current-eye contract
        if(scenario==8)cb[121]=1; // other-eye reversed V
        if(scenario==9)cb[87]=100; // offscreen correspondence
        if(scenario==13)cb[64]=(eye?.35f:-.35f)*2/W; // fractional strafe correspondence
        if(scenario==15)cb[66]=.06f; // expected history Z=.86, not current Z=.8
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(cb);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init{cb.data(),0,0};ComPtr<ID3D11Buffer> buffer;Check(dev->CreateBuffer(&bd,&init,&buffer));
        ID3D11ShaderResourceView* srvs[13]{history.srv.Get(),nullptr,hz.srv.Get(),target.srv.Get(),nullptr,nullptr,
            otherColor.srv.Get(),oz.srv.Get(),historyMask.srv.Get(),otherMask.srv.Get(),targetMask.srv.Get(),tz.srv.Get(),motion.srv.Get()};
        ID3D11UnorderedAccessView* uavs[4]{color.uav.Get(),nullptr,outMV.uav.Get(),outZ.uav.Get()};
        auto* b=buffer.Get();auto* s=sampler.Get();ctx->CSSetSamplers(0,1,&s);ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetShaderResources(0,13,srvs);ctx->CSSetUnorderedAccessViews(0,4,uavs,nullptr);
        ctx->CSSetShader(warp.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+7)/8,1);ctx->ClearState();
        const auto pre=Readback(dev.Get(),ctx.Get(),color,16);
        unsigned accepted=0,rejected=0;
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){
            float c[4];memcpy(c,pre.bytes.data()+(y*W+x)*16,16);
            float sx=(x+.5f)*.5f+W*.25f-.5f+shift;
            float sy=(y+.5f)*.5f+H*.25f-.5f;
            if(scenario==8)sy=H-1-sy;
            int ix=int(std::floor(sx)),iy=int(std::floor(sy));float fx=sx-ix,fy=sy-iy;
            float expected[3]{};float weight=0;
            for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx){
                int qx=ix+dx,qy=iy+dy;
                if(qx<0||qy<0||qx>=int(W)||qy>=int(H)||otherZ[qy*W+qx]!=.8f||om[qy*W+qx])continue;
                auto sample=other[qy*W+qx];if(!std::isfinite(sample[0]))continue;
                float w=(dx?fx:1-fx)*(dy?fy:1-fy);weight+=w;
                for(int channel=0;channel<3;++channel)expected[channel]+=sample[channel]*w;
            }
            bool valid=(scenario==0||scenario==8||scenario==11)&&weight>=.5f;
            if(scenario==14){require(c[0]==0,"old NPC survived original depth validation");}
            else if(scenario==4)require(c[0]==0&&c[1]==0&&c[2]==1&&c[3]==1,"valid same-eye history changed");
            else if(valid){++accepted;require(c[3]==1,"newly visible current surface left a hole");
                for(int channel=0;channel<3;++channel)require(std::abs(c[channel]-expected[channel]/weight)<.00005f,"current surface filtered across silhouette or shifted");}
            else {++rejected;require(c[3]==0,"unavailable/occluded/masked current surface accepted");}
        }
        if(scenario==0||scenario==8)require(accepted==W*H,"enlarged current surface has uncovered pixels");
        if(scenario==11)require(accepted>0&&rejected>0,"silhouette fixture lacks both visibility outcomes");
        ctx->CSSetSamplers(0,1,&s);ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetShaderResources(0,13,srvs);ctx->CSSetUnorderedAccessViews(0,4,uavs,nullptr);
        ctx->CSSetShader(hands.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+7)/8,1);ctx->ClearState();
        const auto post=Readback(dev.Get(),ctx.Get(),color,16);
        for(unsigned i=0;i<W*H;++i){float before[4],after[4];memcpy(before,pre.bytes.data()+i*16,16);memcpy(after,post.bytes.data()+i*16,16);
            if(scenario>=12)require(after[0]==0&&after[1]==0&&std::abs(after[2]-1)<.00005f&&after[3]==1,"spatial fallback resurrected an old NPC edge on current background");
            else if(scenario==3)require(!memcmp(after,native[i].data(),16),"current hand replaced by world");
            else if(before[3]==1)require(!memcmp(before,after,16),"gathered world overwritten by spatial history fill");}
    }
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;messages->GetMessage(i,nullptr,&n);std::vector<uint8_t> b(n);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());Check(messages->GetMessage(i,m,&n));
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);}
    std::cout<<"PASS current world gather "<<checks<<" checks, "<<(hardware?"hardware":"WARP")<<" debug\n";return 0;
}catch(const std::exception&e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
