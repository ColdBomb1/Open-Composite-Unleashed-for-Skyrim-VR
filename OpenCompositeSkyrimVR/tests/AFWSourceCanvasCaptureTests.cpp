#define NOMINMAX
#include "../OpenOVR/Compositor/AFWSourceCanvasCapture.h"
#include "../OpenOVR/Compositor/AFWDepthExtract.h"
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include <thread>
using namespace afw_source_canvas;
static unsigned checks=0;
void Check(bool b,const char* why){++checks;if(!b)throw std::runtime_error(why);}
void HR(HRESULT h){Check(SUCCEEDED(h),"D3D operation failed");}
int main(int argc,char** argv)try{
    Check(argc==2,"output path required");std::filesystem::path root=argv[1];
    Check(!std::filesystem::exists(root),"test output already exists");std::filesystem::create_directories(root);
    constexpr UINT w=20,h=12;
    for(auto driver:{D3D_DRIVER_TYPE_HARDWARE,D3D_DRIVER_TYPE_WARP})for(unsigned burstLimit:{2u,3u}){
        const auto dir=root/((driver==D3D_DRIVER_TYPE_WARP?std::string("warp"):std::string("hardware"))+"-"+std::to_string(burstLimit));std::filesystem::create_directories(dir);
        ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
        HR(D3D11CreateDevice(nullptr,driver,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
        ComPtr<ID3D11InfoQueue> messages;HR(dev.As(&messages));
        ComPtr<ID3D11Texture2D> input[6],rawDepth;
        const DXGI_FORMAT formats[]={DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8_UINT};
        for(unsigned i=0;i<6;++i){D3D11_TEXTURE2D_DESC d{};d.Width=w*2;d.Height=h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=formats[i];d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|(i==1?D3D11_BIND_UNORDERED_ACCESS:0);
            HR(dev->CreateTexture2D(&d,nullptr,&input[i]));}
        D3D11_TEXTURE2D_DESC d{};input[1]->GetDesc(&d);d.Format=DXGI_FORMAT_R32_TYPELESS;d.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        HR(dev->CreateTexture2D(&d,nullptr,&rawDepth));
        ComPtr<ID3D11DepthStencilView> dsv;D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_D32_FLOAT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        HR(dev->CreateDepthStencilView(rawDepth.Get(),&vd,&dsv));
        ctx->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.75f,0);ctx->OMSetRenderTargets(0,nullptr,dsv.Get());
        Capture recorder(dir,{0,0,0},burstLimit);
        for(unsigned burst=0;burst<burstLimit;++burst){
            for(unsigned frame=0;frame<4;++frame){
                std::vector<uint32_t> pixels(w*2*h);
                for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w*2;++x)pixels[y*w*2+x]=0xff000000u|(burst<<20)|(frame<<16)|(y<<8)|x;
                ctx->UpdateSubresource(input[0].Get(),0,nullptr,pixels.data(),w*8,0);
                ctx->UpdateSubresource(input[2].Get(),0,nullptr,pixels.data(),w*8,0);
                ctx->UpdateSubresource(input[3].Get(),0,nullptr,pixels.data(),w*8,0);
                ctx->UpdateSubresource(input[4].Get(),0,nullptr,pixels.data(),w*8,0);
                std::vector<unsigned char> mask(w*2*h);for(unsigned i=0;i<mask.size();++i)mask[i]=(i+frame)%7?0:255;
                ctx->UpdateSubresource(input[5].Get(),0,nullptr,mask.data(),w*2,0);
                for(unsigned eye=0;eye<2;++eye){
                    Check(recorder.Wants(eye,true,10,100+burst),"capture not scheduled");
                    auto* copy=recorder.CopyDepth(dev.Get(),ctx.Get(),rawDepth.Get());Check(copy!=nullptr,"depth clone failed");
                    ComPtr<ID3D11ShaderResourceView> srv;D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=DXGI_FORMAT_R32_FLOAT;
                    sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MipLevels=1;HR(dev->CreateShaderResourceView(copy,&sd,&srv));
                    ComPtr<ID3D11UnorderedAccessView> uav;HR(dev->CreateUnorderedAccessView(input[1].Get(),nullptr,&uav));
                    ComPtr<ID3DBlob> code,errors;HR(D3DCompile(afw_depth_extract::Shader,sizeof(afw_depth_extract::Shader)-1,nullptr,nullptr,nullptr,
                        "CS_DepthExtract","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&code,&errors));
                    ComPtr<ID3D11ComputeShader> shader;HR(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));
                    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.Usage=D3D11_USAGE_DEFAULT;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
                    ComPtr<ID3D11Buffer> cb;HR(dev->CreateBuffer(&bd,nullptr,&cb));
                    Check(afw_depth_extract::Run(ctx.Get(),shader.Get(),srv.Get(),uav.Get(),cb.Get(),{eye*w,0,w,h}),"depth extraction failed");
                    ComPtr<ID3D11DepthStencilView> after;ctx->OMGetRenderTargets(0,nullptr,&after);Check(after.Get()==dsv.Get(),"application depth binding changed");
                    const D3D11_BOX box{eye*w,0,0,(eye+1)*w,h,1};
                    Check(recorder.Add(dev.Get(),ctx.Get(),eye,input[0].Get(),box,input[1].Get(),input[2].Get(),box,"{}\n",
                        burst?input[3].Get():nullptr,burst?input[4].Get():nullptr,burst==1?input[5].Get():nullptr),"capture add failed");
                }
            }
            ctx->Flush(); // Test harness only; production recorder never flushes.
            const auto deadline=GetTickCount64()+10000;
            const auto marker=dir/("burst-"+std::to_string(burst))/"complete.json";
            while(!std::filesystem::exists(marker)&&!recorder.Stopped()&&GetTickCount64()<deadline){recorder.Poll(ctx.Get());std::this_thread::sleep_for(std::chrono::milliseconds(1));}
            Check(std::filesystem::exists(marker),"capture did not finish");
            // Ensure async future is retired before the next scheduled burst.
            for(unsigned i=0;i<10;++i){recorder.Poll(ctx.Get());std::this_thread::sleep_for(std::chrono::milliseconds(1));}
            std::vector<std::string> names{"color","depth","motion"};if(burst){names.push_back("world");names.push_back("ui");}if(burst==1)names.push_back("player-mask");
            for(unsigned f=0;f<8;++f)for(const auto& name:names){
                std::ifstream file(dir/("burst-"+std::to_string(burst))/("frame-"+std::to_string(f))/(std::string(name)+".afw"),std::ios::binary);
                std::vector<char> bytes((std::istreambuf_iterator<char>(file)),{});
                const unsigned bpp=name=="player-mask"?1:4;Check(bytes.size()==36+w*h*bpp,"wrong AFWTEX size");
                for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
                    uint32_t actual=0;memcpy(&actual,bytes.data()+36+(y*w+x)*bpp,bpp);
                    const uint32_t expected=name=="player-mask"?((y*w*2+x+(f%2)*w+f/2)%7?0:255):
                        name=="depth"?0x3f400000u:0xff000000u|(burst<<20)|((f/2)<<16)|(y<<8)|(x+(f%2)*w);
                    Check(actual==expected,"readback lost eye/frame/depth identity");
                }
            }
        }
        Check(recorder.Complete(),"recorder not complete");
        Check(recorder.Bursts()==burstLimit&&!recorder.NeedsBoundary(1000)&&!recorder.Wants(0,true,10,1000),"completed recorder requested another burst");
        Capture boundary(dir/"boundary",{0,0,0});Check(!boundary.Wants(0,true,1,100,false),"missing boundary selected");
        Check(boundary.NeedsBoundary(101),"boundary readiness deadlocked");Check(boundary.Wants(0,true,1,101,true),"ready boundary not selected");
        Capture interrupted(dir/"interrupted",{0,0,0});Check(interrupted.Wants(0,true,1,100),"interruption setup failed");
        Check(!interrupted.Wants(1,true,2,100)&&interrupted.Stopped(),"generation discontinuity accepted");
        Check(std::filesystem::exists(dir/"interrupted/failure.txt"),"source failure receipt missing");
        const auto failureTime=std::filesystem::last_write_time(dir/"interrupted/failure.txt");interrupted.Abort("later failure");
        Check(std::filesystem::last_write_time(dir/"interrupted/failure.txt")==failureTime&&interrupted.Error()=="resource generation or source boundary changed during burst","source first failure overwritten");
        for(unsigned invalid:{0u,4u}){bool rejected=false;try{Capture bad(dir/"invalid",{0,0,0},invalid);}catch(const std::invalid_argument&){rejected=true;}
            Check(rejected,"invalid burst count accepted");}
        Capture timeout(dir/"timeout");Check(!timeout.Wants(0,true,1,100),"capture delay ignored");
        Check(!timeout.Wants(0,true,1,120101)&&timeout.Stopped(),"deadline ignored");
        for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;messages->GetMessage(i,nullptr,&n);std::vector<char>b(n);
            auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());HR(messages->GetMessage(i,m,&n));
            Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    }
    std::cout<<"PASS checks="<<checks<<" hardware+WARP capture/depth/state/readback; no D3D warnings\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
