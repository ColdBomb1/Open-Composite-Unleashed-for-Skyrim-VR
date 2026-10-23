#define NOMINMAX
#include <Windows.h>
#include <d3d11sdklayers.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <string>
#include <cstring>
#include <cmath>
#include <stdexcept>
#include <source_location>
#include "../src/AFWBurleyEye.h"
#include "../src/AFWComputeReadObserver.h"
using afw_deferred::Ptr;
static uint64_t checks=0;
static void Check(bool value,const char* reason){++checks;if(!value)throw std::runtime_error(reason);}
static void HR(HRESULT hr,std::source_location site=std::source_location::current()){
    if(FAILED(hr))throw std::runtime_error("HRESULT "+std::to_string(uint32_t(hr))+" line "+std::to_string(site.line()));
}
struct Includes:ID3DInclude {
    std::filesystem::path installed,overlay;
    HRESULT Open(D3D_INCLUDE_TYPE,LPCSTR name,LPCVOID,LPCVOID* data,UINT* bytes)override{
        auto path=overlay/name;if(!std::filesystem::exists(path))path=installed/name;
        std::ifstream file(path,std::ios::binary);if(!file)return E_FAIL;
        std::string text((std::istreambuf_iterator<char>(file)),{});
        auto copy=new char[text.size()];std::memcpy(copy,text.data(),text.size());*data=copy;*bytes=UINT(text.size());return S_OK;
    }
    HRESULT Close(LPCVOID data)override{delete[] static_cast<const char*>(data);return S_OK;}
};
static Ptr<ID3DBlob> Compile(Includes& includes,const char* feature="BURLEY"){
    D3D_SHADER_MACRO defines[]={{"VR","1"},{"COMPUTESHADER","1"},{feature,"1"},{nullptr,nullptr}};
    Ptr<ID3DBlob> code,error;
    auto path=includes.overlay/"SubsurfaceScattering/SeparableSSSCS.hlsl";
    auto hr=D3DCompileFromFile(path.c_str(),defines,&includes,"main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr);return code;
}
struct Constants {
    Ptr<ID3D11Buffer> buffer;
    ID3D11ShaderReflectionConstantBuffer* reflection=nullptr;
    std::vector<float> data;
    void Init(ID3D11Device* device,ID3D11ShaderReflection* shader,UINT slot){
        D3D11_SHADER_DESC desc{};HR(shader->GetDesc(&desc));
        for(UINT i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};HR(shader->GetResourceBindingDesc(i,&b));
            if(b.Type==D3D_SIT_CBUFFER&&b.BindPoint==slot)reflection=shader->GetConstantBufferByName(b.Name);}
        Check(reflection!=nullptr,"constant buffer missing");D3D11_SHADER_BUFFER_DESC b{};HR(reflection->GetDesc(&b));data.resize(b.Size/4);
        D3D11_BUFFER_DESC cb{};cb.ByteWidth=b.Size;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;HR(device->CreateBuffer(&cb,nullptr,&buffer));
    }
    UINT Offset(const char* name){
        D3D11_SHADER_BUFFER_DESC b{};HR(reflection->GetDesc(&b));
        for(UINT i=0;i<b.Variables;++i){D3D11_SHADER_VARIABLE_DESC v{};HR(reflection->GetVariableByIndex(i)->GetDesc(&v));
            if(std::string(v.Name).ends_with(name))return v.StartOffset/4;}
        throw std::runtime_error(std::string("missing variable ")+name);
    }
    void Set(const char* name,std::initializer_list<float> values){auto offset=Offset(name);for(auto f:values)data.at(offset++)=f;}
    void UInt(const char* name,uint32_t value){std::memcpy(&data.at(Offset(name)),&value,4);}
    void Bind(ID3D11DeviceContext* c,UINT slot){c->UpdateSubresource(buffer.Get(),0,nullptr,data.data(),0,0);auto raw=buffer.Get();c->CSSetConstantBuffers(slot,1,&raw);}
};
static afw_burley::Router router;
static ID3D11Resource* mainTarget=nullptr;
static uint32_t eye=0,begins=0,ends=0,observed=0;
static bool candidate=false,allowed=true;
static bool Before(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch&,UINT& x,UINT& y,UINT& z){
    ++begins;return allowed&&router.Begin(c,x,y,z,eye,candidate,mainTarget);
}
static void After(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){router.End();++ends;}
static void Observe(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++observed;}
static void ObservedAfter(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){}
int main(int argc,char** argv)try{
    Check(argc==3||argc==4,"usage: BurleyEyeTests installedShaderRoot artifactRoot [hardware]");
    auto root=std::filesystem::path(argv[2]);
    Includes includes;includes.installed=argv[1];
    Ptr<ID3D11Device> device;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,argc==4?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&c));
    Ptr<ID3D11InfoQueue> messages;HR(device.As(&messages));
    std::array<Ptr<ID3D11ComputeShader>,3> shaders;Ptr<ID3DBlob> patched;
    UINT index=0;
    for(const auto* version:{"native","reference","overlay"}){
        includes.overlay=root/version;auto code=Compile(includes);
        HR(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shaders[index]));
        Check(afw_burley::TagShader(shaders[index].Get(),code->GetBufferPointer(),code->GetBufferSize())==(index==2),"wrong Burley qualification");
        if(index==2)patched=code;++index;
    }
    for(const char* feature:{"HORIZONTAL","VERTICAL"}){
        auto code=Compile(includes,feature);Ptr<ID3D11ComputeShader> shader;HR(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));
        Check(!afw_burley::TagShader(shader.Get(),code->GetBufferPointer(),code->GetBufferSize()),"separable variant qualified");
    }
    Ptr<ID3D11ShaderReflection> reflection;HR(D3DReflect(patched->GetBufferPointer(),patched->GetBufferSize(),IID_PPV_ARGS(&reflection)));
    Constants shared,sss,frame;shared.Init(device.Get(),reflection.Get(),5);sss.Init(device.Get(),reflection.Get(),1);frame.Init(device.Get(),reflection.Get(),12);
    Check(shared.Offset("BufferDim")==124,"shared layout changed");
    shared.Set("CameraData",{1,0,0,10});shared.UInt("FrameCount",23);
    for(const char* name:{"SSSHumanMaleIntensity","SSSHumanMaleBrightness","SSSHumanMaleBaseSaturation","SSSHumanMaleSaturation", "SSSHumanFemaleIntensity","SSSHumanFemaleBrightness","SSSHumanFemaleBaseSaturation","SSSHumanFemaleSaturation"})shared.Set(name,{1});
    sss.Set("SSSS_FOVY",{90});sss.UInt("BurleySamples",16);
    sss.Set("MeanFreePathBase",{.56f,.44f,.32f,80});sss.Set("MeanFreePathHuman",{1,.37f,.3f,80});sss.Bind(c.Get(),1);
    for(UINT matrix=0;matrix<20;++matrix)for(UINT axis=0;axis<4;++axis)frame.data.at(matrix*16+axis*5)=1;
    frame.Set("DynamicResolutionParams2",{1,1,1,1});frame.Bind(c.Get(),12);
    afw_deferred::Constants sentinel;Ptr<ID3D11Buffer> prior;
    D3D11_BUFFER_DESC cb{};cb.ByteWidth=32;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA initCB{&sentinel,0,0};
    HR(device->CreateBuffer(&cb,&initCB,&prior));auto raw=prior.Get();c->CSSetConstantBuffers(7,1,&raw);
    using Observer=afw_probe::ComputeReadObserver;
    Check(Observer::AttachPolicy(c.Get(),Before,After),"attach failed");Check(Observer::AttachProfiler(c.Get(),Observe,ObservedAfter),"profiler attach failed");
    Observer::Pause();Observer::PauseObserver();Check(Observer::PolicyActiveFor(c.Get(),Before,After),"policy paused by unrelated owner");
    uint64_t components=0,correctedPixels=0;bool activeDiffusion=false,detectedOldLeak=false;
    for(UINT width:{32u,34u,66u,5156u}){
        constexpr UINT height=9;
        const size_t floats=size_t(width)*height*4;
        struct Texture{Ptr<ID3D11Texture2D> texture;Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11UnorderedAccessView> uav;std::vector<float> original;};
        const auto makeTexture=[&](UINT flags){Texture t;D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;d.BindFlags=flags;
            HR(device->CreateTexture2D(&d,nullptr,&t.texture));if(flags&D3D11_BIND_SHADER_RESOURCE)HR(device->CreateShaderResourceView(t.texture.Get(),nullptr,&t.srv));
            if(flags&D3D11_BIND_UNORDERED_ACCESS)HR(device->CreateUnorderedAccessView(t.texture.Get(),nullptr,&t.uav));return t;};
        std::array<Texture,5> input;
        for(UINT slot=0;slot<5;++slot){input[slot]=makeTexture(D3D11_BIND_SHADER_RESOURCE);auto& values=input[slot].original;values.resize(floats);
            for(UINT p=0;p<width*height;++p){const bool right=p%width>=width/2;
                for(UINT k=0;k<4;++k){
                    float value=.06f+float((p*11+k*19)%67)/100.f;
                    if(slot==0)value=right?.75f+value*.2f:value*.5f;
                    if(slot==1)value=.5f;
                    if(slot==2)value=k==0?(p%6?1.f:0.f):k==1?float(p%3):0.f;
                    if(slot==3)value=k==3?.8f:.55f;
                    if(slot==4)value=k<2?.5f:.8f;
                    values[p*4+k]=value;
                }
            }
        }
        auto temp=makeTexture(D3D11_BIND_UNORDERED_ACCESS);
        mainTarget=input[0].texture.Get();Ptr<ID3D11Texture2D> staging;D3D11_TEXTURE2D_DESC sd{};temp.texture->GetDesc(&sd);sd.BindFlags=0;sd.Usage=D3D11_USAGE_STAGING;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;HR(device->CreateTexture2D(&sd,nullptr,&staging));
        const auto reset=[&](){
            ID3D11UnorderedAccessView* none=nullptr;c->CSSetUnorderedAccessViews(0,1,&none,nullptr);
            for(auto& t:input)c->UpdateSubresource(t.texture.Get(),0,nullptr,t.original.data(),width*16,0);
            const float poison[4]{17,23,29,31};c->ClearUnorderedAccessViewFloat(temp.uav.Get(),poison);router.ResetCounts();
        };
        const auto read=[&](){c->CopyResource(staging.Get(),input[0].texture.Get());D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));std::vector<float> result(floats);
            for(UINT y=0;y<height;++y)memcpy(result.data()+size_t(y)*width*4,static_cast<const char*>(map.pData)+y*map.RowPitch,width*16);c->Unmap(staging.Get(),0);return result;};
        const auto dispatch=[&](ID3D11ComputeShader* shader,UINT gx=0){
            ID3D11ShaderResourceView* views[5];for(UINT i=0;i<5;++i)views[i]=input[i].srv.Get();c->CSSetShaderResources(0,5,views);
            auto uav=temp.uav.Get();c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);c->CSSetShader(shader,nullptr,0);
            const auto before=begins,oldObserved=observed;
            c->Dispatch(gx?gx:(width+7)/8,(height+7)/8,1);
            Check(begins==before+1&&observed==oldObserved+1,"duplicated dispatch policy/observer");
            uav=nullptr;c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
            // Exercise the actual consumer: the existing full CopyResource.
            c->CopyResource(input[0].texture.Get(),temp.texture.Get());
            Ptr<ID3D11Buffer> restored;c->CSGetConstantBuffers(7,1,&restored);Check(restored.Get()==prior.Get(),"b7 restoration failed");
        };
        for(UINT scenario=0;scenario<3;++scenario){
            const auto bufferWidth=scenario==2?width-2:width;
            shared.Set("BufferDim",{float(bufferWidth),height,1.f/bufferWidth,1.f/height});shared.Bind(c.Get(),5);
            frame.Set("DynamicResolutionParams2",{scenario==1?1.002f:1.f,1,1,1});frame.Bind(c.Get(),12);
            candidate=false;reset();dispatch(shaders[1].Get());auto reference=read();
            reset();dispatch(shaders[2].Get());Check(read()==reference,"disabled optimization changed corrected native baseline");
            if(scenario==0&&width==34){
                sss.UInt("BurleySamples",0);sss.Bind(c.Get(),1);reset();dispatch(shaders[1].Get());activeDiffusion=read()!=reference;
                sss.UInt("BurleySamples",16);sss.Bind(c.Get(),1);
            }
            for(eye=0;eye<2;++eye){
                candidate=true;reset();Ptr<ID3D11Query> stats;D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};HR(device->CreateQuery(&q,&stats));
                c->Begin(stats.Get());dispatch(shaders[2].Get());c->End(stats.Get());auto output=read();
                D3D11_QUERY_DATA_PIPELINE_STATISTICS data{};HR(c->GetData(stats.Get(),&data,sizeof(data),0));
                Check(data.CSInvocations==uint64_t(((width+7)/8+1)/2)*((height+7)/8)*64,"GPU invocation count not reduced");
                Check(router.counts.qualified==1&&router.counts.reduced==1&&router.counts.rejected==0,"missing Burley receipt");
                for(size_t p=0;p<width*height;++p)for(UINT k=0;k<4;++k){
                    const size_t i=p*4+k;const bool selected=scenario!=0||((p%width>=width/2)==bool(eye));
                    const auto expected=selected?reference[i]:input[0].original[i];
                    Check(std::isfinite(output[i]),"nonfinite Burley output");
                    Check(memcmp(&output[i],&expected,4)==0,"selected eye / passthrough / copy-back / padding mismatch");++components;
                }
            }
            if(scenario==0&&width==34){
                // Mutate every input in the other eye, including its seam pixel.
                // Corrected native output in the selected eye must be identical.
                candidate=false;
                reset();dispatch(shaders[0].Get());auto oldReference=read();
                for(eye=0;eye<2;++eye){
                    const auto mutate=[&](){
                        for(UINT slot=0;slot<5;++slot){auto v=input[slot].original;
                            for(UINT p=0;p<width*height;++p)if((p%width>=width/2)!=bool(eye))for(UINT k=0;k<4;++k)
                                v[p*4+k]=slot==2?(k==0?1.f:0.f):slot==3?.8f:slot==4?.25f:slot==1?.7f:.93f;
                            c->UpdateSubresource(input[slot].texture.Get(),0,nullptr,v.data(),width*16,0);
                        }
                    };
                    reset();mutate();dispatch(shaders[1].Get());auto changed=read();
                    reset();mutate();dispatch(shaders[0].Get());auto oldChanged=read();
                    for(UINT p=0;p<width*height;++p)if((p%width>=width/2)==bool(eye))for(UINT k=0;k<4;++k){
                        const auto i=p*4+k;Check(changed[i]==reference[i],"neighbor eye leaked into fixed Burley");
                        detectedOldLeak|=oldChanged[i]!=oldReference[i];correctedPixels+=oldReference[i]!=reference[i];
                    }
                }
            }
        }
        eye=0;candidate=true;shared.Set("BufferDim",{float(width),height,1.f/width,1.f/height});shared.Bind(c.Get(),5);
        reset();auto main=mainTarget;mainTarget=input[1].texture.Get();dispatch(shaders[2].Get());Check(router.counts.rejected==1&&!router.counts.reduced,"wrong main accepted");mainTarget=main;
        reset();dispatch(shaders[2].Get(),1);Check(!router.counts.reduced,"partial dispatch reduced");
        reset();allowed=false;dispatch(shaders[2].Get());Check(!router.counts.reduced,"inactive policy altered dispatch");allowed=true;
        ID3D11ShaderResourceView* nulls[5]{};c->CSSetShaderResources(0,5,nulls);
    }
    Check(activeDiffusion,"test never exercised active diffusion");Check(detectedOldLeak&&correctedPixels>0,"boundary test did not detect the original defect");
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<char> storage(size);auto m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(messages->GetMessage(i,m,&size));
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);}
    Check(ends>0,"no restored policy scopes");Observer::PausePolicy();Observer::PauseProfiler();
    std::cout<<"BurleyEye: "<<checks<<" checks, "<<components<<" exact components; active diffusion, both eyes, original seam defect + fixed independence, temp poison/full copy-back, resolution fallback, GPU invocation count and state restoration passed ("<<(argc==4?"hardware":"WARP")<<").\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<'\n';return 1;}
