#define NOMINMAX
#include <Windows.h>
#include <d3d11sdklayers.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <string>
#include <cstring>
#include <stdexcept>
#include <source_location>
#include "../src/AFWDeferredEye.h"
#include "../src/AFWComputeReadObserver.h"
using afw_deferred::Ptr;
static uint64_t checks=0;
static void Check(bool value,const char* reason){++checks;if(!value)throw std::runtime_error(reason);}
static void HR(HRESULT hr,std::source_location site=std::source_location::current()){
    if(FAILED(hr))throw std::runtime_error("HRESULT "+std::to_string(uint32_t(hr))+" line "+std::to_string(site.line()));
}
struct Includes:ID3DInclude {
    std::filesystem::path installed;
    HRESULT Open(D3D_INCLUDE_TYPE,LPCSTR name,LPCVOID,LPCVOID* data,UINT* bytes)override{
        std::ifstream file(installed/name,std::ios::binary);if(!file)return E_FAIL;
        std::string text((std::istreambuf_iterator<char>(file)),{});
        auto copy=new char[text.size()];std::memcpy(copy,text.data(),text.size());*data=copy;*bytes=UINT(text.size());return S_OK;
    }
    HRESULT Close(LPCVOID data)override{delete[] static_cast<const char*>(data);return S_OK;}
};
static Ptr<ID3DBlob> Compile(const std::filesystem::path& path,Includes& includes,const std::vector<const char*>& features={}){
    std::vector<D3D_SHADER_MACRO> defines{{"VR","1"},{"FRAMEBUFFER","1"},{"COMPUTESHADER","1"},{"WINPC","1"},{"DX11","1"}};
    for(auto name:features)defines.push_back({name,"1"});defines.push_back({nullptr,nullptr});
    Ptr<ID3DBlob> code,error;
    auto hr=D3DCompileFromFile(path.c_str(),defines.data(),&includes,"main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr);return code;
}
static afw_deferred::Router router;
static ID3D11Resource* mainTarget=nullptr;
static ID3D11Resource* motionTarget=nullptr;
static uint32_t selectedEye=0;
static bool candidate=false,allowPolicy=true;
static uint32_t policyBefore=0,policyAfter=0,observedBefore=0,observedAfter=0;
static UINT observedX=0;
static bool Before(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch&,UINT& x,UINT& y,UINT& z){
    ++policyBefore;
    return allowPolicy&&router.Begin(c,x,y,z,selectedEye,candidate,mainTarget,motionTarget);
}
static void After(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++policyAfter;router.End();}
static void Observe(ID3D11DeviceContext*,const afw_probe::ObservedDispatch& d){++observedBefore;observedX=d.x;}
static void ObserveAfter(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++observedAfter;}
int main(int argc,char** argv)try {
    Check(argc==3||argc==4,"usage: DeferredEyeTests installedShaderRoot overlayShaderRoot [hardware]");
    Includes includes;includes.installed=argv[1];
    const auto patched=std::filesystem::path(argv[2])/"DeferredCompositeCS.hlsl";
    auto native=patched.parent_path().parent_path()/"native"/"DeferredCompositeCS.hlsl";
    if(!std::filesystem::exists(native))native=includes.installed/"DeferredCompositeCS.hlsl";
    Ptr<ID3D11Device> device;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,argc==4?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&c));
    Ptr<ID3D11InfoQueue> messages;HR(device.As(&messages));
    auto original=Compile(native,includes),modified=Compile(patched,includes);
    Ptr<ID3D11ComputeShader> originalCS,modifiedCS;
    HR(device->CreateComputeShader(original->GetBufferPointer(),original->GetBufferSize(),nullptr,&originalCS));
    HR(device->CreateComputeShader(modified->GetBufferPointer(),modified->GetBufferSize(),nullptr,&modifiedCS));
    Check(!afw_deferred::TagShader(originalCS.Get(),original->GetBufferPointer(),original->GetBufferSize()),"native shader qualified");
    Check(afw_deferred::TagShader(modifiedCS.Get(),modified->GetBufferPointer(),modified->GetBufferSize()),"patched shader contract missing");
    // Compile the optional feature paths against the installed includes as well.
    std::vector<std::vector<const char*>> variants{
        {"TERRAIN_BLENDING"},{"SSGI"},{"SSGI","SSGI_AO_ONLY"},{"DYNAMIC_CUBEMAPS"},
        {"DYNAMIC_CUBEMAPS","INTERIOR"},{"DYNAMIC_CUBEMAPS","SKYLIGHTING"},
        {"DYNAMIC_CUBEMAPS","IBL","INTERIOR","SSGI"},
        {"DYNAMIC_CUBEMAPS","IBL","SKYLIGHTING","SSGI"},
        {"DYNAMIC_CUBEMAPS","IBL","SKYLIGHTING","SSGI","TERRAIN_BLENDING"},
        {"DYNAMIC_CUBEMAPS","IBL","INTERIOR","SSGI","SSGI_AO_ONLY","TERRAIN_BLENDING"}};
    for(const auto& variant:variants){
        auto blob=Compile(patched,includes,variant);Ptr<ID3D11ComputeShader> shader;
        HR(device->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
        Check(afw_deferred::TagShader(shader.Get(),blob->GetBufferPointer(),blob->GetBufferSize()),"feature variant lost contract");
    }
    Ptr<ID3D11ShaderReflection> reflection;HR(D3DReflect(modified->GetBufferPointer(),modified->GetBufferSize(),IID_PPV_ARGS(&reflection)));
    D3D11_SHADER_DESC shaderDesc{};HR(reflection->GetDesc(&shaderDesc));
    ID3D11ShaderReflectionConstantBuffer* sharedReflection=nullptr;
    for(UINT i=0;i<shaderDesc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};HR(reflection->GetResourceBindingDesc(i,&b));
        if(b.Type==D3D_SIT_CBUFFER&&b.BindPoint==5)sharedReflection=reflection->GetConstantBufferByName(b.Name);}
    Check(sharedReflection!=nullptr,"shared constants missing");
    D3D11_SHADER_BUFFER_DESC sharedDesc{};HR(sharedReflection->GetDesc(&sharedDesc));
    D3D11_SHADER_VARIABLE_DESC bufferDim{};
    for(UINT i=0;i<sharedDesc.Variables;++i){D3D11_SHADER_VARIABLE_DESC v{};HR(sharedReflection->GetVariableByIndex(i)->GetDesc(&v));
        if(std::string(v.Name).find("BufferDim")!=std::string::npos)bufferDim=v;}
    Check(bufferDim.StartOffset==496,"SharedData BufferDim changed");
    const auto buffer=[&](const void* data,UINT bytes,UINT misc=0){
        Ptr<ID3D11Buffer> result;D3D11_BUFFER_DESC d{};d.ByteWidth=bytes;d.BindFlags=misc?0:D3D11_BIND_CONSTANT_BUFFER;d.MiscFlags=misc;
        D3D11_SUBRESOURCE_DATA init{data,0,0};HR(device->CreateBuffer(&d,&init,&result));return result;
    };
    std::array<float,87*4> frame{};
    for(UINT matrix=0;matrix<20;++matrix)for(UINT axis=0;axis<4;++axis)frame[matrix*16+axis*5]=1;
    // Nonidentical eye transforms make wrong-eye coordinate selection visible.
    frame[68*4+3]=.23f;frame[60*4+3]=.13f;frame[36*4+3]=.07f;
    frame[86*4]=frame[86*4+1]=1;
    auto fb=buffer(frame.data(),sizeof(frame));auto raw=fb.Get();c->CSSetConstantBuffers(12,1,&raw);
    std::array<float,12> stereo{0,1,-.5f,.5f};auto vr=buffer(stereo.data(),sizeof(stereo));raw=vr.Get();c->CSSetConstantBuffers(13,1,&raw);
    afw_deferred::Constants old;auto prior=buffer(&old,sizeof(old));raw=prior.Get();c->CSSetConstantBuffers(7,1,&raw);
    using Observer=afw_probe::ComputeReadObserver;
    Check(Observer::AttachPolicy(c.Get(),Before,After),"policy attach failed");
    Check(Observer::AttachProfiler(c.Get(),Observe,ObserveAfter),"profiler attach failed");
    Observer::Pause();Observer::PauseObserver();
    Check(Observer::PolicyActiveFor(c.Get(),Before,After),"native/menu pause disabled policy");
    uint64_t pixels=0;
    for(UINT width:{32u,34u,5156u}){
        constexpr UINT height=9;
        std::vector<float> shared((sharedDesc.Size+3)/4,0);
        auto dim=shared.data()+bufferDim.StartOffset/4;dim[0]=float(width);dim[1]=float(height);dim[2]=1.f/width;dim[3]=1.f/height;
        auto sb=buffer(shared.data(),UINT(shared.size()*4));raw=sb.Get();c->CSSetConstantBuffers(5,1,&raw);
        struct Tex {Ptr<ID3D11Texture2D> texture,staging;Ptr<ID3D11UnorderedAccessView> uav;Ptr<ID3D11ShaderResourceView> srv;UINT channels;std::vector<float> initial;};
        const auto texture=[&](UINT channels,UINT bind,UINT index){
            Tex t;t.channels=channels;t.initial.resize(size_t(width)*height*channels);
            for(UINT p=0;p<width*height;++p)for(UINT k=0;k<channels;++k)
                t.initial[p*channels+k]=index==4?((p%7==0)?1.f:.5f):.05f+float((p*3+k*17+index*29)%73)/100.f;
            D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=channels==4?DXGI_FORMAT_R32G32B32A32_FLOAT:channels==2?DXGI_FORMAT_R32G32_FLOAT:DXGI_FORMAT_R32_FLOAT;d.BindFlags=bind;
            std::vector<uint8_t> unorm8;std::vector<uint16_t> unorm16;
            D3D11_SUBRESOURCE_DATA init{t.initial.data(),width*channels*4,0};
            if(index==1||index==2){
                d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
                for(auto f:t.initial)unorm8.push_back(uint8_t(f*255));
                init.pSysMem=unorm8.data();init.SysMemPitch=width*4;
            }else if(index==4){
                d.Format=DXGI_FORMAT_R16_UNORM;
                for(auto f:t.initial)unorm16.push_back(uint16_t(f*65535));
                init.pSysMem=unorm16.data();init.SysMemPitch=width*2;
            }
            HR(device->CreateTexture2D(&d,&init,&t.texture));
            if(bind&D3D11_BIND_UNORDERED_ACCESS)HR(device->CreateUnorderedAccessView(t.texture.Get(),nullptr,&t.uav));
            if(bind&D3D11_BIND_SHADER_RESOURCE)HR(device->CreateShaderResourceView(t.texture.Get(),nullptr,&t.srv));
            d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;HR(device->CreateTexture2D(&d,nullptr,&t.staging));return t;
        };
        std::array<Tex,5> input;
        for(UINT i=0;i<5;++i)input[i]=texture(i==4?1:4,D3D11_BIND_SHADER_RESOURCE,i);
        std::array<Tex,3> output{texture(4,D3D11_BIND_UNORDERED_ACCESS,5),texture(4,D3D11_BIND_UNORDERED_ACCESS,6),texture(2,D3D11_BIND_UNORDERED_ACCESS,7)};
        mainTarget=output[0].texture.Get();motionTarget=output[2].texture.Get();
        ID3D11ShaderResourceView* srvs[5];for(UINT i=0;i<5;++i)srvs[i]=input[i].srv.Get();c->CSSetShaderResources(0,5,srvs);
        ID3D11UnorderedAccessView* uavs[3];for(UINT i=0;i<3;++i)uavs[i]=output[i].uav.Get();c->CSSetUnorderedAccessViews(0,3,uavs,nullptr);
        const auto reset=[&](){for(auto& t:output)c->UpdateSubresource(t.texture.Get(),0,nullptr,t.initial.data(),width*t.channels*4,0);router.ResetCounts();};
        const auto snapshot=[&](){
            std::array<std::vector<float>,3> values;
            for(UINT i=0;i<3;++i){auto& t=output[i];c->CopyResource(t.staging.Get(),t.texture.Get());D3D11_MAPPED_SUBRESOURCE map{};
                HR(c->Map(t.staging.Get(),0,D3D11_MAP_READ,0,&map));values[i].resize(t.initial.size());
                for(UINT y=0;y<height;++y)std::memcpy(values[i].data()+size_t(y)*width*t.channels,static_cast<const char*>(map.pData)+y*map.RowPitch,width*t.channels*4);
                c->Unmap(t.staging.Get(),0);
            }return values;
        };
        const auto invoke=[&](UINT gx,UINT gy,UINT gz){
            const auto before=policyBefore,after=observedAfter;
            c->Dispatch(gx,gy,gz);
            Check(policyBefore==before+1&&observedAfter==after+1,"dispatch hooked more than once");
            Check(observedX==gx,"observer saw transformed request");
            Ptr<ID3D11Buffer> restored;c->CSGetConstantBuffers(7,1,&restored);
            Check(restored.Get()==prior.Get(),"compute b7 not restored");
        };
        for(UINT scenario=0;scenario<3;++scenario){
            frame[86*4]=scenario==1?1.002f:1.f;c->UpdateSubresource(fb.Get(),0,nullptr,frame.data(),0,0);
            // Same dispatched dimensions can hide a different shader domain.
            dim[0]=scenario==2?float(width-2):float(width);dim[2]=1.f/dim[0];c->UpdateSubresource(sb.Get(),0,nullptr,shared.data(),0,0);
            reset();c->CSSetShader(originalCS.Get(),nullptr,0);candidate=false;invoke((width+7)/8,(height+7)/8,1);auto reference=snapshot();
            reset();c->CSSetShader(modifiedCS.Get(),nullptr,0);invoke((width+7)/8,(height+7)/8,1);
            Check(snapshot()==reference,"patched native stereo differs from original shader");
            for(selectedEye=0;selectedEye<2;++selectedEye){
                reset();candidate=true;
                Ptr<ID3D11Query> stats;D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};HR(device->CreateQuery(&q,&stats));
                c->Begin(stats.Get());invoke((width+7)/8,(height+7)/8,1);c->End(stats.Get());auto actual=snapshot();
                D3D11_QUERY_DATA_PIPELINE_STATISTICS data{};HR(c->GetData(stats.Get(),&data,sizeof(data),0));
                Check(data.CSInvocations==uint64_t(((width+7)/8+1)/2)*((height+7)/8)*64,"GPU did not receive reduced dispatch");
                Check(router.counts.reduced==1&&router.counts.qualified==1&&router.counts.rejected==0,"qualified dispatch receipt wrong");
                for(UINT i=0;i<3;++i)for(size_t p=0;p<width*height;++p)for(UINT k=0;k<output[i].channels;++k){
                    auto index=p*output[i].channels+k;
                    const bool selected=scenario!=0||((p%width>=width/2)==bool(selectedEye));
                    const float expected=selected?reference[i][index]:output[i].initial[index];
                    Check(std::memcmp(&actual[i][index],&expected,4)==0,"selected eye differs / partner changed / padding crossed seam");++pixels;
                }
            }
        }
        frame[86*4]=1;c->UpdateSubresource(fb.Get(),0,nullptr,frame.data(),0,0);selectedEye=0;candidate=true;
        reset();auto saved=mainTarget;mainTarget=input[0].texture.Get();invoke((width+7)/8,(height+7)/8,1);
        Check(router.counts.rejected==1&&router.counts.reduced==0,"wrong main output accepted");mainTarget=saved;
        reset();invoke(1,(height+7)/8,1);Check(router.counts.reduced==0,"partial dispatch reduced");
        reset();invoke((width+7)/8,(height+7)/8,2);Check(router.counts.reduced==0,"z dispatch reduced");
        reset();allowPolicy=false;invoke((width+7)/8,(height+7)/8,1);Check(!router.counts.reduced,"inactive/menu policy reduced work");allowPolicy=true;
        // Indirect Dispatch must bypass the policy entirely.
        UINT args[4]{(width+7)/8,(height+7)/8,1,0};auto indirect=buffer(args,sizeof(args),D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
        const auto before=policyBefore;c->DispatchIndirect(indirect.Get(),0);Check(policyBefore==before,"indirect command transformed");
        ID3D11UnorderedAccessView* noUavs[3]{};c->CSSetUnorderedAccessViews(0,3,noUavs,nullptr);
        ID3D11ShaderResourceView* noSrvs[5]{};c->CSSetShaderResources(0,5,noSrvs);
    }
    const char* noop="[numthreads(1,1,1)] void main(uint3 id:SV_DispatchThreadID){}";
    Ptr<ID3DBlob> noopCode;HR(D3DCompile(noop,strlen(noop),nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&noopCode,nullptr));
    Ptr<ID3D11ComputeShader> noopShader;HR(device->CreateComputeShader(noopCode->GetBufferPointer(),noopCode->GetBufferSize(),nullptr,&noopShader));
    Ptr<ID3D11DeviceContext> deferred;HR(device->CreateDeferredContext(0,&deferred));
    deferred->CSSetShader(noopShader.Get(),nullptr,0);auto before=policyBefore;deferred->Dispatch(1,1,1);
    Check(policyBefore==before,"foreign/deferred context policy called");
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T bytes=0;messages->GetMessage(i,nullptr,&bytes);std::vector<char> storage(bytes);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(messages->GetMessage(i,m,&bytes));
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);
    }
    Check(policyAfter>0&&observedBefore==observedAfter,"unbalanced dispatch scope");
    Observer::PausePolicy();Check(!Observer::PolicyActiveFor(c.Get(),Before,After),"policy pause failed");
    Observer::PauseProfiler();
    std::cout<<"DeferredEye: "<<checks<<" checks, "<<pixels<<" exact output components, 11 shader variants; both eyes, padding, resolution fallback, real hook dispatch counts, state restoration ("<<(argc==4?"hardware":"WARP")<<") passed.\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<'\n';return 1;}
