// Exercise the production CPU yaw gate, current-eye copy, and fallback shader.
// Headset turning cannot be reproduced end-to-end here; this verifies that
// actor yaw (including the existing release filter's residue) never changes
// either AFW eye's global transform, while legacy ASW keeps its correction.
#define main AFWUnusedRuntimeReplayMain
#include "AFWRuntimeReplay.cpp"
#undef main
#include "../DrvOpenXR/AFWCurrentEyeCopy.h"
#include "../DrvOpenXR/ASWPoseCorrection.h"
#include <d3d11sdklayers.h>

int main(int argc, char** argv) try {
    if (argc < 2) throw std::runtime_error("provider.cpp [--warp|--hardware]");
    const bool hardware = argc > 2 && std::string(argv[2]) == "--hardware";
    unsigned checks = 0;
    auto require = [&](bool ok, const char* why) { ++checks; if (!ok) throw std::runtime_error(why); };
    auto identity = [] { std::array<float,16> m{}; for (int i=0;i<16;i+=5) m[i]=1; return m; };
    const std::array<float,4> fov{-1.3f,.65f,1.05f,-1.1f};
    constexpr unsigned W=129, H=73;
    unsigned sequenceFrames=0;
    for (float scale : {0.f, .5f, 1.f, 2.f}) for (float sign : {-1.f, 1.f}) {
        float residue=0;
        for (unsigned frame=0;frame<360;++frame) {
            // Recorded producer rules, intentionally retained as a failing-state
            // fixture: idle -> stick -> release with head yaw -> rest -> head only.
            const bool stick=frame>=30 && frame<60;
            const float delta=sign*(stick ? .03f : ((frame>=60&&frame<240)||frame>=300) ? .006f : 0.f);
            if(stick) residue=delta;
            else if(std::abs(delta)>.001f && std::abs(residue)>.0001f) residue=delta*.3f+residue*.7f;
            else { residue*=.3f; if(std::abs(residue)<1e-5f) residue=0; }
            if(frame==239) require(std::abs(residue)>.005f,"fixture must reproduce sustained post-stick residue");
            if(frame==359) require(residue==0,"head movement after rest must not reactivate fixture");
            for (bool temporal : {false,true}) {
                auto matrix=identity();
                asw_pose::ApplySyntheticYaw(matrix.data(),true,temporal,scale,residue);
                require(matrix==identity(),"AFW received legacy actor-yaw rotation");
                require(afw_current_eye::Identity(matrix.data(),fov,fov,false,false,0,W,H,W,H),
                    "turning disabled authoritative-eye identity copy");
            }
            auto legacy=identity();
            asw_pose::ApplySyntheticYaw(legacy.data(),false,false,scale,residue);
            require(std::abs(legacy[0]-std::cos(scale*residue))<1e-7f &&
                    std::abs(legacy[2]-std::sin(scale*residue))<1e-7f &&
                    legacy[8]==-legacy[2] && legacy[10]==legacy[0],"legacy ASW yaw changed");
            ++sequenceFrames;
        }
    }
    // The gate must not destroy a pre-existing translation/projection transform.
    for(bool temporal:{false,true}) {
        auto original=identity();original[3]=.1f;original[7]=-.2f;original[11]=.3f;
        auto matrix=original;asw_pose::ApplySyntheticYaw(matrix.data(),true,temporal,1,.03f);
        require(matrix==original,"AFW gate overwrote unrelated transform");
    }
    auto defensive=identity();asw_pose::ApplySyntheticYaw(defensive.data(),false,true,1,.03f);
    require(defensive==identity(),"temporal AFW lost its independent yaw exclusion");

    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;Check(dev.As(&messages));
    auto shader=Compile(dev.Get(),Embedded(Read(argv[1]),"s_warpShaderHLSL"),"CSMain");
    Dump pixels{{"AFWTEX1",1,36,W,H,unsigned(DXGI_FORMAT_R8G8B8A8_UNORM),4,W*4},{}};
    pixels.bytes.resize(W*H*4);Dump depths=pixels;depths.h.format=DXGI_FORMAT_R32_FLOAT;
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x) {
        const unsigned p=(y*W+x)*4;
        pixels.bytes[p]=char((x*17+y*3)%256);pixels.bytes[p+1]=char((y*19+x*5)%256);
        pixels.bytes[p+2]=char(((x/3+y/5)%2)*255);pixels.bytes[p+3]=char(255);
        const float z=.995f;memcpy(depths.bytes.data()+p,&z,4);
    }
    auto color=Make(dev.Get(),W,H,DXGI_FORMAT_R8G8B8A8_UNORM,&pixels);
    auto depth=Make(dev.Get(),W,H,DXGI_FORMAT_R32_FLOAT,&depths);
    auto output=Make(dev.Get(),W,H,DXGI_FORMAT_R8G8B8A8_UNORM);
    auto oz=Make(dev.Get(),W,H,DXGI_FORMAT_R32_FLOAT),om=Make(dev.Get(),W,H,DXGI_FORMAT_R16G16_FLOAT);
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=512;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> buffer;Check(dev->CreateBuffer(&bd,nullptr,&buffer));
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;Check(dev->CreateSamplerState(&sd,&sampler));
    auto draw=[&](float yaw,bool afw) {
        std::array<float,128> cb{};auto matrix=identity();
        asw_pose::ApplySyntheticYaw(matrix.data(),afw,false,1,yaw);
        std::copy(matrix.begin(),matrix.end(),cb.begin());
        cb[16]=W;cb[17]=H;cb[18]=5;cb[19]=283840;
        for(unsigned i=0;i<4;++i)cb[20+i]=cb[24+i]=fov[i];
        cb[28]=1;cb[29]=.1f;cb[30]=72;cb[32]=W;cb[33]=H;
        ctx->UpdateSubresource(buffer.Get(),0,nullptr,cb.data(),0,0);
        auto* b=buffer.Get();auto* s=sampler.Get();
        ID3D11ShaderResourceView* srvs[]{color.srv.Get(),nullptr,depth.srv.Get(),color.srv.Get()};
        ID3D11UnorderedAccessView* uavs[]{output.uav.Get(),nullptr,om.uav.Get(),oz.uav.Get()};
        ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetSamplers(0,1,&s);
        ctx->CSSetShaderResources(0,4,srvs);ctx->CSSetUnorderedAccessViews(0,4,uavs,nullptr);
        ctx->CSSetShader(shader.Get(),nullptr,0);ctx->Dispatch((W+7)/8,(H+7)/8,1);ctx->ClearState();
        return Readback(dev.Get(),ctx.Get(),output,4).bytes;
    };
    unsigned gpuCases=0;uint64_t oldChangedPixels=0;
    for(float yaw:{0.f,-.006f,.006f,-.01f,.01f,-.03f,.03f,-.06f,.06f}) {
        // Covers layouts that cannot take identity-copy as well as the fast path.
        require(draw(yaw,true)==pixels.bytes,"AFW fallback shader displaced current-eye pixels");
        afw_current_eye::Copy(ctx.Get(),color.tex.Get(),depth.tex.Get(),output.tex.Get(),oz.tex.Get(),om.uav.Get());
        require(Readback(dev.Get(),ctx.Get(),output,4).bytes==pixels.bytes,"current-eye copy changed color");
        require(Readback(dev.Get(),ctx.Get(),oz,4).bytes==depths.bytes,"current-eye copy changed depth");
        const auto motion=Readback(dev.Get(),ctx.Get(),om,4).bytes;
        require(std::all_of(motion.begin(),motion.end(),[](char c){return c==0;}),"current-eye copy retained motion");
        const auto old=draw(yaw,false); // pre-fix AFW current eye used precisely this legacy rotation
        unsigned changed=0;
        for(unsigned i=0;i<W*H;++i)if(memcmp(old.data()+i*4,pixels.bytes.data()+i*4,4)!=0)++changed;
        require(yaw==0 ? changed==0 : changed>W*H/2,"old-path negative control did not reproduce displacement");
        oldChangedPixels+=changed;++gpuCases;
    }
    unsigned knownWarnings=0;
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i) {
        SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());Check(messages->GetMessage(i,m,&size));
        const std::string text=m->pDescription;
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING && text.find("(FLOAT)")!=std::string::npos &&
           text.find("(UNORM)")!=std::string::npos && text.find("slot 0")!=std::string::npos){++knownWarnings;continue;}
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(text);
    }
    std::cout<<"PASS AFW turn regression device="<<(hardware?"hardware":"warp")<<" checks="<<checks
        <<" sequenceFrames="<<sequenceFrames<<" gpuCases="<<gpuCases<<" oldChangedPixels="<<oldChangedPixels
        <<" currentColorDepthExact=1 currentMotionZero=1 legacyYawPreserved=1 knownWarnings="<<knownWarnings<<'\n';
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
