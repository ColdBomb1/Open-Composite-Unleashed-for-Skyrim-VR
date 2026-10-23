#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <array>
#include <stdexcept>
#include <cstring>
#include <algorithm>
#include "../src/AFWVolumetricBlur.h"
#include "../src/AFWComputeReadObserver.h"
using Microsoft::WRL::ComPtr;
static void HR(HRESULT h){if(FAILED(h))throw std::runtime_error("D3D failure "+std::to_string(h));}
static uint64_t checks=0;
static void Check(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
static afw_blur::FrameRouter* frameRouter=nullptr;
static ID3D11Resource* frameMain=nullptr;
static ID3D11ComputeShader* expectedShader=nullptr;
static bool frameValid=true,frameCandidate=true,insideWorld=false;
static uint32_t frameSequence=40,frameEye=0,beforeCalls=0,afterCalls=0,restoreCalls=0;
static bool Policy(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch&,UINT& x,UINT& y,UINT& z){
    return frameRouter->Begin(c,x,y,z,frameMain,frameValid,frameSequence,frameEye,frameCandidate,insideWorld);
}
static void Restore(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++restoreCalls;frameRouter->End();}
static void Before(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch&){
    ++beforeCalls;ComPtr<ID3D11ComputeShader> s;c->CSGetShader(&s,nullptr,nullptr);Check(s.Get()==expectedShader,"profiler did not see original shader before policy");
}
static void After(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch&){
    ++afterCalls;ComPtr<ID3D11ComputeShader> s;c->CSGetShader(&s,nullptr,nullptr);Check(s.Get()==expectedShader&&!frameRouter->router.Open(),"profiler ran before restoration");
}
static std::vector<char> Read(const std::filesystem::path& f){std::ifstream s(f,std::ios::binary);if(!s)throw std::runtime_error("missing shader");return {(std::istreambuf_iterator<char>(s)),{}};}
int main(int argc,char**argv)try{
    if(argc!=5)throw std::runtime_error("usage: test native-shader-dir replacement.hlsl output-dir hardware|warp");
    const bool hardware=std::string(argv[4])=="hardware";
    ComPtr<ID3D11Device>d;ComPtr<ID3D11DeviceContext>c;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    std::array<ComPtr<ID3D11ComputeShader>,4> shaders;
    const std::array<std::string,2> ids{"5802724819210256739","17888290037557654665"};
    std::filesystem::create_directories(argv[3]);
    for(int axis=0;axis<2;++axis){
        auto bytes=Read(std::filesystem::path(argv[1])/(ids[axis]+".dxbc"));HR(d->CreateComputeShader(bytes.data(),bytes.size(),nullptr,&shaders[axis*2]));
        const auto create=[](ID3D11Device* dev,const void* p,SIZE_T n,ID3D11ClassLinkage* link,ID3D11ComputeShader** out){return dev->CreateComputeShader(p,n,link,out);};
        Check(afw_blur::Tag(d.Get(),shaders[axis*2].Get(),bytes.data(),bytes.size(),create,[](auto...){ }),"exact native kernel rejected");
        bytes.back()^=1;Check(afw_blur::Identify(bytes.data(),bytes.size())==2,"modified bytecode accepted");
        D3D_SHADER_MACRO defs[]={{"BLUR_HORIZONTAL",axis==0?"1":"0"},{nullptr,nullptr}};
        ComPtr<ID3DBlob> code,error;
        auto path=std::filesystem::path(argv[2]);
        auto h=D3DCompileFromFile(path.c_str(),defs,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
        if(FAILED(h)){if(error)std::cerr<<static_cast<char*>(error->GetBufferPointer());HR(h);}
        HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shaders[axis*2+1]));
        const auto embedded=axis?std::span<const uint8_t>(afw_blur::bytecode::TiledV):std::span<const uint8_t>(afw_blur::bytecode::TiledH);
        Check(embedded.size()==code->GetBufferSize()&&!memcmp(embedded.data(),code->GetBufferPointer(),embedded.size()),"build bytecode stale");
        std::ofstream out(std::filesystem::path(argv[3])/(axis==0?"blur-h.cso":"blur-v.cso"),std::ios::binary);out.write(static_cast<char*>(code->GetBufferPointer()),code->GetBufferSize());
    }
    uint64_t pixels=0;
    const std::vector<std::pair<UINT,UINT>> sizes=hardware?std::vector<std::pair<UINT,UINT>>{{1,1},{31,29},{234,237},{514,255},{5156,2578}}:std::vector<std::pair<UINT,UINT>>{{1,1},{31,29},{234,237},{514,255}};
    for(auto format:{DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R16_FLOAT})for(auto [w,h]:sizes){
        const UINT pixelBytes=format==DXGI_FORMAT_R32_FLOAT?4:2;
        std::vector<float> values(size_t(w)*h),depths(values.size());
        D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R32_FLOAT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> input,depth;ComPtr<ID3D11ShaderResourceView> iv,dv;
        HR(d->CreateTexture2D(&td,nullptr,&input));HR(d->CreateTexture2D(&td,nullptr,&depth));HR(d->CreateShaderResourceView(input.Get(),nullptr,&iv));HR(d->CreateShaderResourceView(depth.Get(),nullptr,&dv));
        td.Format=format;td.BindFlags=D3D11_BIND_UNORDERED_ACCESS;ComPtr<ID3D11Texture2D> output;ComPtr<ID3D11UnorderedAccessView> ov;HR(d->CreateTexture2D(&td,nullptr,&output));HR(d->CreateUnorderedAccessView(output.Get(),nullptr,&ov));
        td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;ComPtr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging));
        // CS pads its 16-byte VLData payload to a 64-byte GPU allocation.
        // Keep both exact and padded allocation fixtures; padding is opaque.
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=format==DXGI_FORMAT_R16_FLOAT?64:16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;ComPtr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb));
        auto rawCB=cb.Get();c->CSSetConstantBuffers(1,1,&rawCB);ID3D11ShaderResourceView* srvs[]={iv.Get(),dv.Get()};c->CSSetShaderResources(0,2,srvs);auto rawUAV=ov.Get();c->CSSetUnorderedAccessViews(0,1,&rawUAV,nullptr);
        const auto dispatch=[&](int s){c->CSSetShader(shaders[s].Get(),nullptr,0);if(s%2)c->Dispatch((w+15)/16,(h+15)/16,1);else if(s==0)c->Dispatch((w+231)/232,h,1);else c->Dispatch(w,(h+231)/232,1);};
        const auto read=[&](){c->CopyResource(staging.Get(),output.Get());D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m));std::vector<uint8_t> r(size_t(w)*h*pixelBytes);for(UINT y=0;y<h;++y)memcpy(r.data()+size_t(y)*w*pixelBytes,static_cast<char*>(m.pData)+y*m.RowPitch,w*pixelBytes);c->Unmap(staging.Get(),0);return r;};
        afw_blur::Router router;
        for(int fixture=0;fixture<4;++fixture){
            for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const auto p=size_t(y)*w+x;
                values[p]=float((x*71+y*113+fixture*19)%997)/997.f;
                depths[p]=fixture==0?.5f:fixture==1?float((x/19+y/17)%5)*.1f:fixture==2?.5f+float((x+y)%3)*.0004f:float((x*347+y*37)%101)/101.f;
            }
            c->UpdateSubresource(input.Get(),0,nullptr,values.data(),w*4,0);c->UpdateSubresource(depth.Get(),0,nullptr,depths.data(),w*4,0);
            int dims[16];std::fill(std::begin(dims),std::end(dims),0x13572468);
            dims[0]=int(w);dims[1]=int(h);dims[2]=int(w)-1;dims[3]=int(h)-1;
            if(fixture==3){dims[2]/=2;dims[3]/=2;}c->UpdateSubresource(cb.Get(),0,nullptr,dims,0,0);
            for(int axis=0;axis<2;++axis){
                dispatch(axis*2);const auto ref=read();
                for(bool candidate:{false,true}){
                    c->CSSetShader(shaders[axis*2].Get(),nullptr,0);UINT x=axis?w:(w+231)/232,y=axis?(h+231)/232:h;
                    Check(router.Begin(c.Get(),x,y,1,candidate,input.Get())==(candidate&&axis==1),"router qualification");
                    c->Dispatch(x,y,1);router.End();const auto got=read();
                    Check(ref==got,"routed pixels differ from native reference");pixels+=size_t(w)*h;
                    ComPtr<ID3D11ComputeShader> saved;c->CSGetShader(&saved,nullptr,nullptr);Check(saved==shaders[axis*2]&&!router.Open(),"shader not restored");
                    ComPtr<ID3D11Buffer> savedCB;c->CSGetConstantBuffers(1,1,&savedCB);ComPtr<ID3D11ShaderResourceView> savedSRV;c->CSGetShaderResources(0,1,&savedSRV);ComPtr<ID3D11UnorderedAccessView> savedUAV;c->CSGetUnorderedAccessViews(0,1,&savedUAV);
                    Check(savedCB==cb&&savedSRV==iv&&savedUAV==ov,"caller resource bindings changed");
                }
                UINT x=axis?w:(w+231)/232,y=axis?(h+231)/232:h;const auto ox=x,oy=y;
                Check(!router.Begin(c.Get(),x,y,2,true,input.Get())&&x==ox&&y==oy&&!router.Open(),"wrong z changed dispatch");
                ++x;const auto badX=x;Check(!router.Begin(c.Get(),x,y,1,true,input.Get())&&x==badX&&!router.Open(),"wrong dimensions changed dispatch");
                x=ox;Check(!router.Begin(c.Get(),x,y,1,true,nullptr)&&!router.Open(),"missing main accepted");
            }
            if(fixture==0&&w==31&&format==DXGI_FORMAT_R32_FLOAT){
                // Real D3D public-entry hook, including shader rebinding while
                // the hook is active. This catches the V57 integration gap that
                // direct Router::Begin pixel tests did not exercise.
                using Observer=afw_probe::BasicComputeReadObserver<struct BlurTestObserver>;
                afw_blur::FrameRouter owned;frameRouter=&owned;frameMain=input.Get();
                dispatch(2);const auto ref=read();expectedShader=shaders[2].Get();
                Check(Observer::AttachPolicy(c.Get(),Policy,Restore),"attach real dispatch policy");
                Check(Observer::AttachProfiler(c.Get(),Before,After),"attach profiler ordering check");
                for(int scenario=0;scenario<13;++scenario){
                    owned.BeginPlayer();frameValid=true;frameSequence=40;frameEye=0;frameCandidate=true;insideWorld=false;
                    const bool candidate=scenario!=1;frameCandidate=candidate;
                    const bool enabled=candidate&&scenario!=2;
                    if(scenario!=8)Check(owned.BindWorld(c.Get(),40,0,candidate,enabled),"frame world bind");
                    if(scenario==3)frameSequence=41;
                    if(scenario==4)frameEye=1;
                    if(scenario==5)frameCandidate=false;
                    if(scenario==6)frameValid=false; // menu/loading/query invalid
                    if(scenario==7)owned.EndPlayer();
                    if(scenario==9)owned.BeginPlayer(); // next entry, backend still old seq
                    if(scenario==10)insideWorld=true;
                    if(scenario==11)frameMain=nullptr;
                    if(scenario==12)Check(!owned.BindWorld(c.Get(),40,0,candidate,enabled),"duplicate world bind accepted");
                    const bool replaced=scenario==0||scenario==10;
                    const auto previousRestores=restoreCalls,previousBefore=beforeCalls,previousAfter=afterCalls;
                    c->CSSetShader(shaders[2].Get(),nullptr,0);c->Dispatch(w,(h+231)/232,1);
                    Check(beforeCalls==previousBefore+1&&afterCalls==previousAfter+1,"hook observation not exactly once");
                    Check(restoreCalls==previousRestores+uint32_t(replaced),"wrong scoped restoration count");
                    Check(owned.router.counts[1].replaced==uint64_t(replaced),"frame policy replacement mismatch");
                    Check(ref==read(),"hooked frame pixels differ from native");pixels+=size_t(w)*h;
                    if(scenario==0)Check(owned.observations[1].afterWorld==1&&owned.observations[1].world==0,"post-world routing missing");
                    if(scenario==10)Check(owned.observations[1].world==1,"in-world routing missing");
                    if(scenario==8||scenario==9||scenario==12)Check(owned.observations[1].beforeWorld==1,"unbound frame was not classified");
                    if(scenario>=3&&scenario<=6)Check(owned.observations[1].identityRejected==1,"identity failure not classified");
                    owned.EndPlayer();Check(!owned.Bound()&&!owned.router.Open(),"player lease survived return");frameMain=input.Get();
                }
                Observer::PausePolicy();Observer::PauseProfiler();frameRouter=nullptr;
            }
        }
        if(hardware&&w==5156){
            D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT,0};ComPtr<ID3D11Query>disjoint;HR(d->CreateQuery(&qd,&disjoint));qd.Query=D3D11_QUERY_TIMESTAMP;
            std::array<ComPtr<ID3D11Query>,5> stamps;for(auto& q:stamps)HR(d->CreateQuery(&qd,&q));
            int dims[16]={int(w),int(h),int(w)-1,int(h)-1};c->UpdateSubresource(cb.Get(),0,nullptr,dims,0,0);
            for(int repeat=0;repeat<4;++repeat){
                c->Begin(disjoint.Get());c->End(stamps[0].Get());
                for(int j=0;j<4;++j){int s=repeat%2?3-j:j;for(int i=0;i<24;++i)dispatch(s);c->End(stamps[j+1].Get());}c->End(disjoint.Get());
                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT timing{};while(c->GetData(disjoint.Get(),&timing,sizeof(timing),0)==S_FALSE)Sleep(1);
                if(timing.Disjoint)throw std::runtime_error("disjoint timing");std::array<uint64_t,5> t{};for(int j=0;j<5;++j)HR(c->GetData(stamps[j].Get(),&t[j],sizeof(t[j]),0));
                for(int j=0;j<4;++j){int s=repeat%2?3-j:j;std::cout<<"timing format="<<format<<" repeat="<<repeat<<" shader="<<s<<" ms="<<(t[j+1]-t[j])*1000.0/timing.Frequency/24<<"\n";}
            }
        }
        c->ClearState();
    }
    std::cout<<"Exact blur pixels passed="<<pixels<<" checks="<<checks<<" device="<<(hardware?"hardware":"WARP")<<"\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}
