#include "../OpenOVR/Compositor/TemporalCapture.h"
#include <d3d11sdklayers.h>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace temporal_capture;
static void Require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
static ComPtr<ID3D11Texture2D> Texture(ID3D11Device* dev,DXGI_FORMAT format,const void* data,UINT pitch) {
    D3D11_TEXTURE2D_DESC d{};d.Width=10;d.Height=3;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
    d.Format=format;d.Usage=D3D11_USAGE_DEFAULT;
    d.BindFlags=format==DXGI_FORMAT_D32_FLOAT?D3D11_BIND_DEPTH_STENCIL:D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{data,pitch,0};ComPtr<ID3D11Texture2D> out;
    Require(SUCCEEDED(dev->CreateTexture2D(&d,&init,&out)),"CreateTexture2D");return out;
}
static std::vector<uint8_t> Read(const std::filesystem::path& p){
    std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};
}
int main(int argc,char** argv) {
    try {
        const auto root=argc>1?std::filesystem::path(argv[1]):std::filesystem::temp_directory_path()/
            ("ocu-capture-test-"+std::to_string(GetTickCount64()));
        ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;D3D_FEATURE_LEVEL level{};
        Require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,
            nullptr,0,D3D11_SDK_VERSION,&dev,&level,&ctx)),"WARP debug device");
        std::array<uint32_t,30> colors{},motions{};std::array<float,30> depths{};
        for(unsigned y=0;y<3;++y)for(unsigned x=0;x<10;++x){colors[y*10+x]=0xff000000|x|(y<<8);motions[y*10+x]=0x3c003800+x;depths[y*10+x]=x<5?.25f:.75f;}
        auto color=Texture(dev.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,colors.data(),40);
        auto depth=Texture(dev.Get(),DXGI_FORMAT_D32_FLOAT,depths.data(),40);
        auto motion=Texture(dev.Get(),DXGI_FORMAT_R16G16_FLOAT,motions.data(),40);
        Recorder r;r.Arm(root/"valid",2,0,1ull<<30);
        r.Record(ctx.Get(),99,1,"dlss",true,{},"{}");
        for(unsigned frame=0;frame<2;++frame) {
            for(auto& value:colors)value+=0x00010000;ctx->UpdateSubresource(color.Get(),0,nullptr,colors.data(),40,0);
            for(int e:{1,0}) {
                D3D11_BOX box{UINT(e*5),0,0,UINT(e*5+5),3,1};
                Sources sources{{{color.Get(),&box},{depth.Get(),&box},{motion.Get(),&box},
                    {motion.Get(),&box},{},{color.Get(),nullptr}}};
                r.Record(ctx.Get(),100+frame,e,"dlss",true,sources,"{\"reset\":false}");
            }
        }
        for(unsigned retry=0;retry<500 && r.state==Recorder::State::Waiting;++retry){r.Poll(ctx.Get());std::this_thread::sleep_for(std::chrono::milliseconds(2));}
        Require(r.state==Recorder::State::Complete,"Capture did not complete");
        for(unsigned frame=0;frame<2;++frame)for(unsigned e=0;e<2;++e) {
            const auto folder=root/"valid"/(frame?"frame-001":"frame-000");
            const auto prefix="eye-"+std::to_string(e);
            const auto c=Read(folder/(prefix+"-color.afwtex"));
            Require(c.size()==36+5*3*4,"Packed row size");
            for(unsigned y=0;y<3;++y)for(unsigned x=0;x<5;++x) {
                uint32_t v=0;memcpy(&v,c.data()+36+(y*5+x)*4,4);
                Require(v==(0xff000000|(e*5+x)|(y<<8)|((frame+1)<<16)),"Captured color was cropped wrong or overwritten by a later frame");
            }
            const auto d=Read(folder/(prefix+"-depth.afwtex"));
            uint32_t format=0;memcpy(&format,d.data()+24,4);Require(format==DXGI_FORMAT_R32_FLOAT,"D32 not normalized");
            for(unsigned i=0;i<15;++i){float v=0;memcpy(&v,d.data()+36+i*4,4);Require(v==(e?.75f:.25f),"D32 crop pixels");}
        }
        // Reject discontinuities rather than silently presenting them as a sequence.
        D3D11_BOX box{0,0,0,5,3,1};Sources s{{{color.Get(),&box},{depth.Get(),&box},{motion.Get(),&box},{motion.Get(),&box},{},{color.Get(),nullptr}}};
        Recorder gap;gap.Arm(root/"gap",2,0,1ull<<30);
        gap.Record(ctx.Get(),4,1,"fsr",true,s,"{}");
        gap.Record(ctx.Get(),5,0,"fsr",true,s,"{}");gap.Record(ctx.Get(),6,0,"fsr",true,s,"{}");
        Require(gap.state==Recorder::State::Failed,"Missing eye accepted");
        Recorder duplicate;duplicate.Arm(root/"duplicate",2,0,1ull<<30);
        duplicate.Record(ctx.Get(),4,0,"dlss",true,s,"{}");
        duplicate.Record(ctx.Get(),5,1,"dlss",true,s,"{}");duplicate.Record(ctx.Get(),5,1,"dlss",true,s,"{}");
        Require(duplicate.state==Recorder::State::Failed,"Duplicate eye accepted");
        Recorder budget;budget.Arm(root/"budget",32,0,1);
        budget.Record(ctx.Get(),4,0,"dlss",true,s,"{}");
        budget.Record(ctx.Get(),5,0,"dlss",true,s,"{}");Require(budget.state==Recorder::State::Failed,"Tiny memory budget accepted");
        Recorder idle;idle.Record(ctx.Get(),5,0,"dlss",true,s,"{}");Require(idle.state==Recorder::State::Idle,"Unrequested capture");
        ComPtr<ID3D11InfoQueue> q;Require(SUCCEEDED(dev.As(&q)),"Debug queue");
        for(UINT64 i=0;i<q->GetNumStoredMessages();++i){SIZE_T n=0;q->GetMessage(i,nullptr,&n);std::vector<char> b(n);
            auto* message=reinterpret_cast<D3D11_MESSAGE*>(b.data());q->GetMessage(i,message,&n);
            Require(message->Severity!=D3D11_MESSAGE_SEVERITY_ERROR && message->Severity!=D3D11_MESSAGE_SEVERITY_CORRUPTION,message->pDescription);}
        std::cout<<"PASS: native stereo capture, snapshot lifetime, cropped D32, packed rows, missing/duplicate eyes, memory bound, idle; zero D3D11 errors\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
