#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <iostream>
#include <vector>
#include <stdexcept>
namespace SKSE::log {template<class... T>void info(const char*,T&&...){}template<class... T>void error(const char*,T&&...){}}
#include "../src/AFWTargetAllocationAudit.h"
using Microsoft::WRL::ComPtr;
static void Check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
static void HR(HRESULT hr,const char* why){Check(SUCCEEDED(hr),why);}
static ID3D11Device* device=nullptr;
static afw_target_audit::Kind kind{};
static std::array<uint8_t,40> expected{};
static const void* incoming=nullptr;
static void* incomingNames=nullptr;
static void* incomingRenderer=nullptr;
static unsigned calls=0;
static ComPtr<ID3D11Texture2D> allocated;
static afw_target_audit::Worker trampoline=nullptr;
static afw_target_audit::Record hookedRecord{};
static unsigned hooks=0;
static void __declspec(noinline) Hook(void* renderer,uint32_t id,void* names,const void* props){++hooks;hookedRecord=afw_target_audit::Invoke(trampoline,kind,renderer,id,names,props,0x1325d10);}
static void __declspec(noinline) Worker(void* renderer,uint32_t id,void* names,const void* props){
    ++calls;Check(props==incoming&&names==incomingNames&&renderer==incomingRenderer,"original argument pointers changed");
    Check(memcmp(props,expected.data(),kind==afw_target_audit::Kind::Color?40:28)==0,"opaque VR tail changed");
    D3D11_TEXTURE2D_DESC td{};memcpy(&td.Width,props,4);memcpy(&td.Height,static_cast<const char*>(props)+4,4);
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    allocated.Reset();HR(device->CreateTexture2D(&td,nullptr,&allocated),"original allocation");
    auto offset=kind==afw_target_audit::Kind::Color?0xa60+id*0x30:0x21d0+id*0x98;
    auto ptr=allocated.Get();memcpy(static_cast<char*>(renderer)+offset,&ptr,sizeof(ptr));
}
int main(int argc,char** argv)try{
    Check(argc==2,"usage: TargetAllocationAuditTests hardware|warp");bool hardware=std::string(argv[1])=="hardware";Check(hardware||std::string(argv[1])=="warp","device selection");
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"debug device");device=d.Get();ComPtr<ID3D11InfoQueue> q;HR(d.As(&q),"debug queue");
    std::vector<uint8_t> renderer(0x21d0+21*0x98);incomingRenderer=renderer.data();int names=42;incomingNames=&names;
    unsigned cases=0;
    for(auto k:{afw_target_audit::Kind::Color,afw_target_audit::Kind::Depth})for(uint32_t id:{1u,10u,20u}){
        kind=k;for(unsigned i=0;i<expected.size();++i)expected[i]=uint8_t(0xa0+i);uint32_t w=97,h=53;memcpy(expected.data(),&w,4);memcpy(expected.data()+4,&h,4);incoming=expected.data();auto before=expected;
        auto prior=calls;auto r=afw_target_audit::Invoke(&Worker,k,renderer.data(),id,&names,expected.data(),0x1325d10);
        Check(calls==prior+1,"original not invoked exactly once");Check(expected==before&&r.afterUnchanged,"property memory changed");Check(r.propertyBytes==(k==afw_target_audit::Kind::Color?40u:28u),"truncated VR property record");
        Check(r.descriptorValid&&r.texture==reinterpret_cast<uintptr_t>(allocated.Get()),"wrong native renderer texture offset");Check(r.desc.Width==97&&r.desc.Height==53&&r.desc.MipLevels==1,"actual GPU descriptor differs");Check(r.properties[27]==0xbb,"depth tail lost");if(k==afw_target_audit::Kind::Color)Check(r.properties[39]==0xc7,"color tail lost");++cases;
    }
    // Exercise a real x64 MinHook trampoline with the four native ABI arguments,
    // an actual GPU allocation and no double invocation of the original worker.
    HR(MH_Initialize()==MH_OK?S_OK:E_FAIL,"MinHook initialize");
    Check(MH_CreateHook(reinterpret_cast<void*>(&Worker),reinterpret_cast<void*>(&Hook),reinterpret_cast<void**>(&trampoline))==MH_OK,"create allocator ABI hook");
    Check(MH_EnableHook(reinterpret_cast<void*>(&Worker))==MH_OK,"enable allocator ABI hook");
    afw_target_audit::Worker volatile call=&Worker;auto prior=calls;call(renderer.data(),10,&names,expected.data());
    Check(hooks==1&&calls==prior+1&&hookedRecord.afterUnchanged&&hookedRecord.descriptorValid,"allocator trampoline changed original work");
    Check(MH_DisableHook(reinterpret_cast<void*>(&Worker))==MH_OK&&MH_RemoveHook(reinterpret_cast<void*>(&Worker))==MH_OK,"restore allocator ABI hook");Check(MH_Uninitialize()==MH_OK,"MinHook uninitialize");
    uintptr_t identity=0;D3D11_TEXTURE2D_DESC desc{};Check(!afw_target_audit::ReadDescriptor(renderer.data(),afw_target_audit::Kind::Depth,21,identity,desc),"depth index accepted out of range");Check(!afw_target_audit::ReadDescriptor(renderer.data(),afw_target_audit::Kind::Color,125,identity,desc),"color index accepted out of range");
    auto memory=VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);Check(memory!=nullptr,"allocate memory guard fixture");Check(afw_target_audit::Readable(memory,40),"readable property rejected");DWORD old=0;Check(VirtualProtect(memory,4096,PAGE_NOACCESS,&old),"protect fixture");Check(!afw_target_audit::Readable(memory,40),"no-access memory accepted");Check(VirtualProtect(memory,4096,PAGE_READWRITE|PAGE_GUARD,&old),"guard fixture");Check(!afw_target_audit::Readable(memory,40),"guard memory accepted");Check(VirtualFree(memory,0,MEM_RELEASE),"free fixture");Check(!afw_target_audit::Readable(nullptr,40),"null properties accepted");
    allocated.Reset();c->ClearState();c->Flush();for(UINT64 i=0;i<q->GetNumStoredMessages();++i){SIZE_T bytes=0;q->GetMessage(i,nullptr,&bytes);std::vector<char> msg(bytes);auto m=reinterpret_cast<D3D11_MESSAGE*>(msg.data());HR(q->GetMessage(i,m,&bytes),"debug message");if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<"\n";throw std::runtime_error("D3D warning");}}
    std::cout<<"TARGET ALLOCATION PASS device="<<argv[1]<<" cases="<<cases<<" originalArgumentsExact=1 originalOnce=1 opaqueVRTails=1 actualDescriptors=1 x64Trampoline=1 noD3DWarnings=1 allocationMutation=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
