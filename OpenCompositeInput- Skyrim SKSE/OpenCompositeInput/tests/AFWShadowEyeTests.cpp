#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <string>
#include <cstring>
#include <stdexcept>
#include <algorithm>
#include <bitset>
#include <cmath>
#include <d3d11sdklayers.h>
#include <MinHook.h>
#include "../src/AFWShadowEye.h"
#include "vendor/bend_sss_cpu.h"
using Microsoft::WRL::ComPtr;
struct Includes:ID3DInclude {
    std::filesystem::path installed;
    HRESULT Open(D3D_INCLUDE_TYPE,LPCSTR name,LPCVOID,LPCVOID* data,UINT* bytes)override{
        std::ifstream file(installed/name,std::ios::binary);if(!file)return E_FAIL;
        std::string text((std::istreambuf_iterator<char>(file)),{});
        auto copy=new char[text.size()];std::memcpy(copy,text.data(),text.size());*data=copy;*bytes=UINT(text.size());return S_OK;
    }
    HRESULT Close(LPCVOID data)override{delete[] static_cast<const char*>(data);return S_OK;}
};
static ComPtr<ID3DBlob> Compile(Includes& includes,bool right,UINT flags){
    D3D_SHADER_MACRO defines[]={{"SAMPLE_COUNT","53"},{right?"RIGHT":"AFW_TEST_LEFT",""},{"VR",""},{"COMPUTESHADER",""},{"WINPC",""},{"DX11",""},{nullptr,nullptr}};
    ComPtr<ID3DBlob> code,error;
    auto path=includes.installed/"ScreenSpaceShadows/RaymarchCS.hlsl";
    auto hr=D3DCompileFromFile(path.c_str(),defines,&includes,"main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3|flags,0,&code,&error);
    if(FAILED(hr)){if(error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());throw std::runtime_error("compile failed");}return code;
}
static uint64_t checks=0,pixels=0,dispatches=0,ambiguous=0;
static void Check(bool value,const char* reason){++checks;if(!value)throw std::runtime_error(reason);}
static void HR(HRESULT hr){Check(SUCCEEDED(hr),"D3D operation failed");}
static void AuditDll(const std::filesystem::path& path){
    std::ifstream file(path,std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});
    Check(afw_shadow::Digest(bytes.data(),bytes.size())=="6be2086755ae69390fd956da1cc69719be481560294c8ce99885547a691a40c9","CS DLL changed");
    auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes.data());auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(bytes.data()+dos->e_lfanew);
    auto mapped=static_cast<uint8_t*>(VirtualAlloc(nullptr,nt->OptionalHeader.SizeOfImage,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));Check(mapped!=nullptr,"image allocation");
    memcpy(mapped,bytes.data(),nt->OptionalHeader.SizeOfHeaders);auto section=IMAGE_FIRST_SECTION(nt);
    for(UINT i=0;i<nt->FileHeader.NumberOfSections;++i)memcpy(mapped+section[i].VirtualAddress,bytes.data()+section[i].PointerToRawData,section[i].SizeOfRawData);
    Check(afw_shadow::AuditedImage(mapped),"installed image gate failed");
    mapped[0x34e9ed]^=1;Check(!afw_shadow::AuditedImage(mapped),"changed live sync check accepted");mapped[0x34e9ed]^=1;
    mapped[0x34fa80]^=1;Check(!afw_shadow::AuditedImage(mapped),"changed eye entry accepted");mapped[0x34fa80]^=1;
    const auto init=MH_Initialize();Check(init==MH_OK||init==MH_ERROR_ALREADY_INITIALIZED,"MinHook initialization");
    void* trampoline=nullptr;
    Check(MH_CreateHook(mapped+0x34fa80,reinterpret_cast<void*>(&AuditDll),&trampoline)==MH_OK,"audited entry cannot be detoured");
    Check(MH_EnableHook(mapped+0x34fa80)==MH_OK,"audited detour cannot be enabled");
    Check(!afw_shadow::AuditedImage(mapped),"existing detour accepted for double installation");
    Check(MH_DisableHook(mapped+0x34fa80)==MH_OK&&MH_RemoveHook(mapped+0x34fa80)==MH_OK,"detour cleanup failed");
    Check(afw_shadow::AuditedImage(mapped),"detour did not restore exact entry");VirtualFree(mapped,0,MEM_RELEASE);
    std::cout<<"Installed DLL audit and detour/trampoline creation PASS (game code never executed)\n";
}
static void GPU(const std::filesystem::path& root,bool hardware,bool scatterProbe){
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;HR(device.As(&messages));
    ComPtr<ID3D11ComputeShader> shaders[2];
    for(UINT eye=0;eye<2;++eye){
        std::ifstream file(root/("ray-"+std::to_string(eye)+"-2.cso"),std::ios::binary);
        std::vector<char> code((std::istreambuf_iterator<char>(file)),{});HR(device->CreateComputeShader(code.data(),code.size(),nullptr,&shaders[eye]));
        Check(afw_shadow::TagShader(shaders[eye].Get(),code.data(),code.size()),"known shader rejected");
        Check(afw_shadow::ShaderEye(shaders[eye].Get())==eye,"shader eye mismatch");
        code.back()^=1;Check(!afw_shadow::TagShader(shaders[eye].Get(),code.data(),code.size()),"changed shader accepted");
    }
    // Match the native ABI, including the actual live bool and per-eye shader fields.
    std::array<uint8_t,208> self{};constexpr uintptr_t vtable=0x123456780;
    memcpy(self.data(),&vtable,8);for(UINT e=0;e<2;++e){auto s=shaders[e].Get();memcpy(self.data()+136+e*8,&s,8);}
    const uint8_t foveation[32]{};float dynamic[2]{1,1};uint32_t samples=53,reads=2;
    auto rawContext=c.Get();int viewport[2];
    afw_shadow::EyeCall call{&rawContext,viewport,foveation,dynamic,&samples,&reads,self.data()};
    ComPtr<ID3D11Buffer> frame,shared,sentinel;
    D3D11_BUFFER_DESC b{};b.ByteWidth=128;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;HR(device->CreateBuffer(&b,nullptr,&frame));
    b.ByteWidth=704;HR(device->CreateBuffer(&b,nullptr,&shared));b.ByteWidth=32;HR(device->CreateBuffer(&b,nullptr,&sentinel));
    auto raw=sentinel.Get();c->CSSetConstantBuffers(7,1,&raw);
    D3D11_SAMPLER_DESC sampler{};sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_BORDER;
    sampler.BorderColor[0]=sampler.BorderColor[1]=sampler.BorderColor[2]=sampler.BorderColor[3]=1;sampler.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> ss;HR(device->CreateSamplerState(&sampler,&ss));auto sr=ss.Get();c->CSSetSamplers(0,1,&sr);
    uint64_t active=0,avoided=0;
    for(UINT width:{140u,512u,5156u}){
        const UINT height=width==5156?32:96;viewport[0]=width/2;viewport[1]=height;
        D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;ComPtr<ID3D11Texture2D> main;HR(device->CreateTexture2D(&d,nullptr,&main));
        d.Format=DXGI_FORMAT_R24G8_TYPELESS;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> depth;HR(device->CreateTexture2D(&d,nullptr,&depth));
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};view.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;view.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;view.Texture2D.MipLevels=1;
        ComPtr<ID3D11ShaderResourceView> depthView;HR(device->CreateShaderResourceView(depth.Get(),&view,&depthView));
        d.Format=DXGI_FORMAT_R8_UNORM;d.BindFlags=D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> output;HR(device->CreateTexture2D(&d,nullptr,&output));ComPtr<ID3D11UnorderedAccessView> uav;HR(device->CreateUnorderedAccessView(output.Get(),nullptr,&uav));
        d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.BindFlags=0;ComPtr<ID3D11Texture2D> staging;HR(device->CreateTexture2D(&d,nullptr,&staging));
        std::vector<uint32_t> depths(width*height);
        for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){UINT local=x%(width/2);float z=.7f;
            if((local>width/6&&local<width/4)||(local<5&&y>height/3))z=.4f;
            if(x>=width/2)z=.8f-(local%45<8?.2f:0);
            if(y<2)z=0;if(y>height-3)z=1;
            depths[y*width+x]=uint32_t(z*16777215.f);}
        c->UpdateSubresource(depth.Get(),0,nullptr,depths.data(),width*4,0);
        std::array<float,176> sharedData{};sharedData[120]=1;sharedData[123]=10;sharedData[124]=float(width);sharedData[125]=float(height);sharedData[126]=1.f/width;sharedData[127]=1.f/height;
        c->UpdateSubresource(shared.Get(),0,nullptr,sharedData.data(),0,0);raw=shared.Get();c->CSSetConstantBuffers(5,1,&raw);
        auto depthRaw=depthView.Get();c->CSSetShaderResources(0,1,&depthRaw);auto outRaw=uav.Get();c->CSSetUnorderedAccessViews(0,1,&outRaw,nullptr);
        const auto read=[&](){c->CopyResource(staging.Get(),output.Get());D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));std::vector<uint8_t> data(width*height);
            for(UINT y=0;y<height;++y)memcpy(data.data()+y*width,static_cast<uint8_t*>(mapped.pData)+y*mapped.RowPitch,width);c->Unmap(staging.Get(),0);return data;};
        auto projections=scatterProbe?std::array<std::array<float,4>,2>{{{.1f,.2f,.2f,1},{0,-2,.25f,1}}}:
            std::array<std::array<float,4>,2>{{{-2,.3f,.25f,1},{2,.3f,.25f,1}}};
        for(auto projection:projections){
            const auto draw=[&](uint32_t eye){
                int low[2]{0,0},high[2]{viewport[0],viewport[1]};
                const auto list=Bend::BuildDispatchList(projection.data(),viewport,low,high);
                c->CSSetShader(shaders[eye].Get(),nullptr,0);raw=frame.Get();c->CSSetConstantBuffers(1,1,&raw);
                for(int i=0;i<list.DispatchCount;++i){
                    std::array<uint8_t,128> data{};const auto put=[&](size_t off,const auto& v){memcpy(data.data()+off,&v,sizeof(v));};
                    memcpy(data.data(),list.LightCoordinate_Shader,16);memcpy(data.data()+16,list.Dispatch[i].WaveOffset_Shader,8);
                    put(24,1.f);put(28,0.f);put(32,1.f/viewport[0]);put(36,1.f/viewport[1]);put(40,dynamic[0]);put(44,dynamic[1]);put(48,samples);put(52,reads);
                    put(96,.01f);put(100,.02f);put(104,4.f);put(108,1u);put(112,1u);put(116,44.f);
                    c->UpdateSubresource(frame.Get(),0,nullptr,data.data(),0,0);
                    const auto& g=list.Dispatch[i].WaveCount;c->Dispatch(g[0],g[1],g[2]);++dispatches;
                }
            };
            const auto run=[&](uint32_t selected,bool candidate,bool bypass){
                const float white[4]{1,1,1,1};c->ClearUnorderedAccessViewFloat(uav.Get(),white);afw_shadow::Router router;
                const auto before=dispatches;
                for(UINT e=0;e<2;++e){
                    const bool skip=!bypass&&router.Skip(&call,shaders[e].Get(),e,1.f/viewport[0],1.f/viewport[1],c.Get(),main.Get(),selected,candidate,vtable);
                    if(skip){++avoided;ComPtr<ID3D11Buffer> previous;c->CSGetConstantBuffers(7,1,&previous);Check(previous==sentinel,"skip mutated context");}
                    else draw(e);
                }
                if(!bypass&&dynamic[0]==1.f&&!self[112]){Check(router.counts.qualified==2&&router.counts.rejected==0,"qualified calls missing");Check(router.counts.skipped==UINT(candidate),"wrong skipped eye count");}
                if(candidate&&!self[112]&&dynamic[0]==1.f&&!bypass)Check(dispatches-before>0,"selected eye not dispatched");
                return read();
            };
            // Establish permitted values using ONLY native stereo, before any
            // reduction. Native ray scatter has a few nondeterministic pixels;
            // candidate values must still have occurred at that exact pixel in
            // native runs. All stable native pixels require byte-exact equality.
            const auto reference=[&](){std::vector<std::bitset<256>> values(width*height);
                for(UINT repeat=0;repeat<64;++repeat){const auto data=run(0,false,true);for(size_t p=0;p<data.size();++p)values[p].set(data[p]);}
                size_t variable=0;for(const auto& v:values)variable+=v.count()>1;
                if(!scatterProbe)Check(variable==0,"deterministic fixture has native scatter instability");
                else std::cout<<"Native-only scatter probe width="<<width<<" light="<<projection[0]<<","<<projection[1]<<" variablePixels="<<variable<<" totalPixels="<<values.size()<<"\n";
                ambiguous+=variable;return values;};
            const auto native=run(0,false,true);const auto values=reference();
            if(scatterProbe)continue;
            const auto baseline=run(0,false,false);
            const auto equalsNative=[&](const auto& data,const auto& expected){for(size_t p=0;p<data.size();++p)Check(expected[p].test(data[p]),"pixel outside independent native reference");};
            equalsNative(baseline,values);
            for(auto b:native)active+=b<254;
            for(UINT selected:{0u,1u,0u,1u}){
                const auto candidate=run(selected,true,false);
                for(UINT p=0;p<width*height;++p){bool selectedPixel=(p%width>=width/2)==bool(selected);const bool ok=selectedPixel?values[p].test(candidate[p]):candidate[p]==255;
                    if(!ok)std::cerr<<"candidate mismatch width="<<width<<" x="<<p%width<<" y="<<p/width<<" eye="<<selected<<" byte="<<int(candidate[p])<<" native="<<int(native[p])<<" nativeValues="<<values[p].count()<<" light="<<projection[0]<<","<<projection[1]<<"\n";
                    Check(ok,"selected shadow changed or unused eye stale");++pixels;}
                self[112]=1;equalsNative(run(selected,true,false),values);self[112]=0;
                // Independently change the opposite eye's depth right up to the seam.
                auto poisoned=depths;for(UINT p=0;p<width*height;++p)if((p%width>=width/2)!=bool(selected))poisoned[p]=(p%2)?0:0xFFFFFF;
                c->UpdateSubresource(depth.Get(),0,nullptr,poisoned.data(),width*4,0);const auto poisonReference=reference();const auto independent=run(selected,true,false);
                for(UINT p=0;p<width*height;++p)if((p%width>=width/2)==bool(selected)){
                    if(!values[p].test(independent[p]))std::cerr<<"native seam read x="<<p%width<<" y="<<p/width<<" width="<<width<<" eye="<<selected<<"\n";
                    Check(poisonReference[p].test(independent[p]),"selected shadow changed with partner depth poison");}
                c->UpdateSubresource(depth.Get(),0,nullptr,depths.data(),width*4,0);
            }
            dynamic[0]=.75f;const auto drNative=reference();equalsNative(run(0,true,false),drNative);dynamic[0]=1;
        }
        afw_shadow::Router invalid;
        Check(!invalid.Skip(&call,shaders[1].Get(),0,1.f/viewport[0],1.f/viewport[1],c.Get(),main.Get(),0,true,vtable),"wrong shader eye accepted");
        Check(!invalid.Skip(&call,shaders[0].Get(),0,0,0,c.Get(),main.Get(),0,true,vtable),"bad reciprocal accepted");
        Check(!invalid.Skip(&call,shaders[0].Get(),0,1.f/viewport[0],1.f/viewport[1],c.Get(),main.Get(),0,true,vtable+8),"unknown object accepted");
        samples=54;Check(!invalid.Skip(&call,shaders[0].Get(),0,1.f/viewport[0],1.f/viewport[1],c.Get(),main.Get(),0,true,vtable),"unsupported samples accepted");samples=53;
        uint8_t activeFoveation[32]{};activeFoveation[1]=1;call.foveation=activeFoveation;
        Check(!invalid.Skip(&call,shaders[0].Get(),0,1.f/viewport[0],1.f/viewport[1],c.Get(),main.Get(),0,true,vtable),"foveated call accepted");call.foveation=foveation;
        ID3D11UnorderedAccessView* noUav=nullptr;c->CSSetUnorderedAccessViews(0,1,&noUav,nullptr);ID3D11ShaderResourceView* noSrv=nullptr;c->CSSetShaderResources(0,1,&noSrv);
    }
    if(scatterProbe){std::cout<<"Native-only diagnostic complete; no reduction or equality claim. Variable pixel total="<<ambiguous<<"\n";return;}
    Check(active>1000,"fixture has no meaningful shadows");Check(avoided>0,"nothing skipped");
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<uint8_t> data(size);auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());messages->GetMessage(i,m,&size);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<"\n";Check(false,"D3D debug warning");}}
    std::cout<<"GPU="<<(hardware?"hardware":"WARP")<<" checks="<<checks<<" pixels="<<pixels<<" nonwhite="<<active<<" nativeAmbiguousPixels="<<ambiguous<<" skipped="<<avoided<<" dispatches="<<dispatches<<" PASS\n";
}
int main(int argc,char** argv)try{
    if(argc<3)return 2;Includes includes;includes.installed=argv[1];
    AuditDll(includes.installed.parent_path()/"SKSE/Plugins/CommunityShaders.dll");
    for(UINT flags:{0u,UINT(D3DCOMPILE_SKIP_VALIDATION),UINT(D3DCOMPILE_PARTIAL_PRECISION),UINT(D3DCOMPILE_AVOID_FLOW_CONTROL),UINT(D3DCOMPILE_PARTIAL_PRECISION|D3DCOMPILE_AVOID_FLOW_CONTROL)})for(bool eye:{false,true}){
        auto code=Compile(includes,eye,flags);uint64_t hash=14695981039346656037ull;
        auto p=static_cast<const uint8_t*>(code->GetBufferPointer());for(size_t i=0;i<code->GetBufferSize();++i){hash^=p[i];hash*=1099511628211ull;}
        std::cout<<"eye="<<eye<<" flags="<<flags<<" bytes="<<code->GetBufferSize()<<" fingerprint="<<hash<<"\n";
        auto path=std::filesystem::path(argv[2])/("ray-"+std::to_string(eye)+"-"+std::to_string(flags)+".cso");
        std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<const char*>(p),code->GetBufferSize());
    }
    GPU(argv[2],argc>3,argc>4&&std::string(argv[4])=="probe");return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
