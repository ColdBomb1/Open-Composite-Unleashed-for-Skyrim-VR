#include "../OpenOVR/Compositor/TemporalCapture.h"
#include <d3d11sdklayers.h>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace temporal_capture;
static void Require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
static ComPtr<ID3D11Texture2D> Texture(ID3D11Device* dev,DXGI_FORMAT format,const void* data,UINT pitch,UINT w=10,UINT h=3) {
    D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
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
        // Strict request syntax; old full-frame requests remain valid.
        uint32_t count=0;double warmup=0;Crop crop;
        std::istringstream fullRequest("32 15\n");
        Require(ParseRequest(fullRequest,count,warmup,crop)&&!crop.enabled&&count==32&&warmup==15,"Full request regression");
        std::istringstream roiRequest("32 15 roi 1 1 2 2 0 0 2 2");
        Require(ParseRequest(roiRequest,count,warmup,crop)&&crop.enabled,"ROI request rejected");
        for(const auto* invalid:{"", "32", "32 15 junk", "7 15", "32 nan", "32 15 roi 1 1 0 2 0 0 2 2",
            "32 15 roi -1 1 2 2 0 0 2 2", "32 15 roi 16384 0 2 2 0 0 2 2", "32 15 roi 1 1 2 2 0 0 2 2 junk"}) {
            std::istringstream input(invalid);Crop bad;
            Require(!ParseRequest(input,count,warmup,bad),"Malformed capture request accepted");
        }
        std::array<uint32_t,35> outputPixels{};
        for(unsigned i=0;i<35;++i)outputPixels[i]=0xff000000|i;
        auto output=Texture(dev.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,outputPixels.data(),28,7,5);
        Recorder roi;roi.Arm(root/"roi",2,0,1ull<<30,true);
        roi.Record(ctx.Get(),99,1,"dlss",true,{},"{}");
        for(unsigned frame=0;frame<2;++frame)for(int e:{1,0}) {
            D3D11_BOX eyeBox{UINT(e*5),0,0,UINT(e*5+5),3,1};
            Sources source{{{color.Get(),&eyeBox},{depth.Get(),&eyeBox},{motion.Get(),&eyeBox},
                {motion.Get(),&eyeBox},{},{output.Get(),nullptr}}};
            Sources selected;std::array<D3D11_BOX,6> regions{};Region out;
            Require(CropSources(source,crop.eye[e],5,3,7,5,regions,selected,out),"ROI source crop failed");
            Require(out.w==unsigned(e?3:4)&&out.h==4,"Output floor/ceil mapping wrong");
            std::ostringstream metadata;const auto& in=crop.eye[e];
            metadata<<"{\"reset\":false,\"captureRegions\":{\"input\":["<<in.x<<','<<in.y<<','<<in.w<<','<<in.h
                <<"],\"output\":["<<out.x<<','<<out.y<<','<<out.w<<','<<out.h<<"]}}";
            roi.Record(ctx.Get(),100+frame,e,"dlss",true,selected,metadata.str());
            Require(!CropSources(source,{4,0,2,1},5,3,7,5,regions,selected,out),"Out-of-eye ROI accepted");
            Require(!CropSources(source,{1,0,1,1},6,3,7,5,regions,selected,out),"Wrong source dimensions accepted");
        }
        for(unsigned retry=0;retry<500 && roi.state==Recorder::State::Waiting;++retry){roi.Poll(ctx.Get());std::this_thread::sleep_for(std::chrono::milliseconds(2));}
        Require(roi.state==Recorder::State::Complete,"ROI sequence failed with asymmetric rounded dimensions");
        for(unsigned frame=0;frame<2;++frame)for(unsigned e=0;e<2;++e) {
            const auto folder=root/"roi"/(frame?"frame-001":"frame-000");
            const auto prefix="eye-"+std::to_string(e);const auto& region=crop.eye[e];
            const auto c=Read(folder/(prefix+"-color.afwtex"));
            Require(c.size()==36+2*2*4,"ROI input payload size");
            for(unsigned y=0;y<2;++y)for(unsigned x=0;x<2;++x) {
                uint32_t v=0;memcpy(&v,c.data()+36+(y*2+x)*4,4);
                Require(v==colors[(region.y+y)*10+e*5+region.x+x],"ROI lost eye origin or top offset");
            }
            const auto d=Read(folder/(prefix+"-depth.afwtex"));
            for(unsigned i=0;i<4;++i){float v=0;memcpy(&v,d.data()+36+i*4,4);Require(v==(e?.75f:.25f),"ROI D32 crop");}
            const auto o=Read(folder/(prefix+"-output.afwtex"));const unsigned width=e?3:4;
            Require(o.size()==36+width*4*4,"ROI output payload size");
            for(unsigned y=0;y<4;++y)for(unsigned x=0;x<width;++x) {
                uint32_t v=0;memcpy(&v,o.data()+36+(y*width+x)*4,4);
                Require(v==outputPixels[(y+(e?0:1))*7+x+(e?0:1)],"ROI output pixels scaled or shifted");
            }
        }
        const auto manifest=Read(root/"roi"/"sequence_manifest.json");const std::string manifestText(manifest.begin(),manifest.end());
        Require(manifestText.find("ocu-native-temporal-roi")!=std::string::npos
            &&manifestText.find("\"fullFrameReplaySupported\":false")!=std::string::npos,"ROI mislabeled as full capture");
        // High-motion capture crops the SDK-facing motion like the output, while
        // preserving raw game motion on the input grid. Copies must survive the
        // scratch texture being reused for the next eye/frame.
        auto highMotion=Texture(dev.Get(),DXGI_FORMAT_R16G16_FLOAT,outputPixels.data(),28,7,5);
        Recorder high;high.Arm(root/"high-motion-roi",2,0,1ull<<30,true);
        high.Record(ctx.Get(),199,0,"dlss",true,{},"{}");
        for(unsigned frame=0;frame<2;++frame)for(unsigned e=0;e<2;++e) {
            D3D11_BOX eyeBox{e*5,0,0,e*5+5,3,1};
            Sources source{{{color.Get(),&eyeBox},{depth.Get(),&eyeBox},{highMotion.Get(),nullptr},
                {motion.Get(),&eyeBox},{},{output.Get(),nullptr}}};
            Sources selected;std::array<D3D11_BOX,6> regions{};Region out;
            Require(!CropSources(source,crop.eye[e],5,3,7,5,regions,selected,out),"High motion accepted as render grid");
            Require(CropSources(source,crop.eye[e],5,3,7,5,regions,selected,out,true),"High-motion ROI rejected");
            Require(regions[2].left==regions[5].left&&regions[2].right==regions[5].right,"High motion misaligned with output");
            high.Record(ctx.Get(),200+frame,e,"dlss",true,selected,"{\"motionAtOutputResolution\":true,\"motionSize\":[7,5]}");
        }
        std::array<uint32_t,35> cleared{};ctx->UpdateSubresource(highMotion.Get(),0,nullptr,cleared.data(),28,0);
        for(unsigned retry=0;retry<500&&high.state==Recorder::State::Waiting;++retry){high.Poll(ctx.Get());std::this_thread::sleep_for(std::chrono::milliseconds(2));}
        Require(high.state==Recorder::State::Complete,"High-motion capture incomplete");
        for(unsigned frame=0;frame<2;++frame)for(unsigned e=0;e<2;++e) {
            const auto folder=root/"high-motion-roi"/(frame?"frame-001":"frame-000");
            const auto prefix="eye-"+std::to_string(e);const unsigned width=e?3:4;
            const auto highBytes=Read(folder/(prefix+"-motion.afwtex"));
            const auto rawBytes=Read(folder/(prefix+"-raw_motion.afwtex"));
            Require(highBytes.size()==36+width*4*4&&rawBytes.size()==36+2*2*4,"Capture mixed motion grid dimensions");
            for(unsigned y=0;y<4;++y)for(unsigned x=0;x<width;++x){uint32_t v=0;
                memcpy(&v,highBytes.data()+36+(y*width+x)*4,4);
                Require(v==outputPixels[(y+(e?0:1))*7+x+(e?0:1)],"High-motion snapshot changed after scratch reuse");}
        }
        ComPtr<ID3D11InfoQueue> q;Require(SUCCEEDED(dev.As(&q)),"Debug queue");
        for(UINT64 i=0;i<q->GetNumStoredMessages();++i){SIZE_T n=0;q->GetMessage(i,nullptr,&n);std::vector<char> b(n);
            auto* message=reinterpret_cast<D3D11_MESSAGE*>(b.data());q->GetMessage(i,message,&n);
            Require(message->Severity!=D3D11_MESSAGE_SEVERITY_ERROR && message->Severity!=D3D11_MESSAGE_SEVERITY_CORRUPTION,message->pDescription);}
        std::cout<<"PASS: native stereo capture, snapshot lifetime, cropped D32, packed rows, missing/duplicate eyes, memory bound, idle, ROI syntax/eye offsets/asymmetric rounding/payload; zero D3D11 errors\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
