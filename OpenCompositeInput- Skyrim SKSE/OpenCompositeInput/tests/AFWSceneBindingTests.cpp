#define NOMINMAX
#include <Windows.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include "../src/AFWSceneBindings.h"
#include "../src/AFWSceneEye.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWRenderBindingReadiness.h"
using Microsoft::WRL::ComPtr;
static constexpr std::array<size_t,5> slots{11,9,23,33,34};
static auto Entries(ID3D11DeviceContext* c){
    std::array<uintptr_t,5> r{};auto t=*reinterpret_cast<uintptr_t**>(c);
    for(size_t i=0;i<slots.size();++i)r[i]=t[slots[i]];return r;
}
static int checks=0,calls=0;
static bool stereo=true;static uint8_t cached=1;static uint32_t dirty=0;
static afw_engine::SceneEye scene;
static void Check(bool b,const char* message){++checks;if(!b)throw std::runtime_error(message);}
static void Before(ID3D11DeviceContext* c){
    ++calls;
    if(scene.Release()){
        Check(stereo&&(dirty&0x400),"mono lease not restored before binding");cached=1;
        // Native refresh may itself bind shaders. It must not notify recursively.
        c->GSSetShader(nullptr,nullptr,0);
    }
}
int main(int argc,char** argv)try{
    const bool hardware=argc>1&&std::string(argv[1])=="hardware";
    const bool noBackend=argc>2&&std::string(argv[2])=="native-reference";
    using namespace afw_binding_readiness;
    Check(!HooksRequested(false,true,false,true),"native reference requested legacy hooks");
    Check(!HooksRequested(true,false,false,false),"AFW without render skip requested hooks");
    Check(!HooksRequested(false,false,true,false),"legacy ASW requested experimental hooks");
    Check(HooksRequested(true,true,false,false),"AFW skip missed hook requirement");
    Check(HooksRequested(false,false,true,true),"experimental ASW missed hook requirement");
    Check(Ready(true,false,false,false,false),"native-reference V110 readiness deadlock reproduced");
    Check(!Ready(true,true,false,false,false),"pending required backend hook accepted");
    Check(!Ready(true,false,true,true,false),"partial installed backend hook accepted");
    Check(!Ready(true,true,true,false,true),"foreign backend context accepted");
    Check(!Ready(false,false,false,false,false),"deferred context accepted");
    Check(Ready(true,true,true,true,true),"completed backend hooks rejected");
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;ComPtr<ID3D11Multithread> mt;
    if(FAILED(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c))||FAILED(c.As(&mt)))throw std::runtime_error("device");
    using Bindings=afw_engine::SceneBindings;
    const auto initial=Entries(c.Get());Check(Bindings::Attach(c.Get(),Before,true),"deferred attach");
    Check(Bindings::Entries()==0,"deferred attach changed public entries before backend ready");
    unsigned(*foreignCalls)()=nullptr;
    if(!noBackend){
        auto library=LoadLibraryW(L"OCUAFWForeignBindings.dll");Check(library!=nullptr,"foreign MinHook fixture DLL");
        auto install=reinterpret_cast<bool(*)(ID3D11DeviceContext*)>(GetProcAddress(library,"InstallForeign"));
        foreignCalls=reinterpret_cast<unsigned(*)()>(GetProcAddress(library,"ForeignCalls"));
        Check(install&&foreignCalls&&install(c.Get()),"late backend hook");
    }
    Check(Bindings::Ensure(c.Get()),"attach after backend readiness");
    const auto foreignBefore=foreignCalls?foreignCalls():0;const auto sceneBefore=calls;
    c->OMSetRenderTargets(0,nullptr,nullptr);
    Check((!foreignCalls||foreignCalls()==foreignBefore+1)&&calls==sceneBefore+1,"backend/scene hook chain not preserved");
    const auto initialCount=Bindings::Entries();Check(initialCount==5,"initial entry count");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.Usage=D3D11_USAGE_DEFAULT;
    ComPtr<ID3D11Buffer> selected,saved;Check(SUCCEEDED(d->CreateBuffer(&bd,nullptr,&selected)),"eye buffer");Check(SUCCEEDED(d->CreateBuffer(&bd,nullptr,&saved)),"saved buffer");
    ComPtr<ID3D11DeviceContext> deferred;Check(SUCCEEDED(d->CreateDeferredContext(0,&deferred)),"deferred context");
    const auto compile=[](const char* source,const char* stage){
        ComPtr<ID3DBlob> blob,error;Check(SUCCEEDED(D3DCompile(source,std::strlen(source),nullptr,nullptr,nullptr,"main",stage,0,0,&blob,&error)),"compile fixture shader");return blob;
    };
    const auto vb=compile("float4 main(uint i:SV_VertexID):SV_Position{return float4(0,0,0,1);}","vs_5_0");
    const auto pb=compile("float4 main():SV_Target{return float4(1,0,0,1);}","ps_5_0");
    const auto gb=compile("struct V{float4 p:SV_Position;};[maxvertexcount(1)]void main(point V v[1],inout PointStream<V> s){s.Append(v[0]);}","gs_5_0");
    ComPtr<ID3D11VertexShader> vertex;ComPtr<ID3D11PixelShader> pixel;ComPtr<ID3D11GeometryShader> geometry;
    Check(SUCCEEDED(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vertex)),"vertex shader");
    Check(SUCCEEDED(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&pixel)),"pixel shader");
    Check(SUCCEEDED(d->CreateGeometryShader(gb->GetBufferPointer(),gb->GetBufferSize(),nullptr,&geometry)),"geometry shader");
    D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=2;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,storage;ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11UnorderedAccessView> uav;
    Check(SUCCEEDED(d->CreateTexture2D(&td,nullptr,&target)),"target texture");Check(SUCCEEDED(d->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"target view");
    td.BindFlags=D3D11_BIND_UNORDERED_ACCESS;Check(SUCCEEDED(d->CreateTexture2D(&td,nullptr,&storage)),"storage texture");Check(SUCCEEDED(d->CreateUnorderedAccessView(storage.Get(),nullptr,&uav)),"storage view");
    size_t stableCount=0;
    for(int mode=0;mode<12;++mode){
        mt->SetMultithreadProtected(mode%2?FALSE:TRUE);
        if(mode==0){const auto changed=Entries(c.Get());for(size_t i=0;i<slots.size();++i)Check(initial[i]!=changed[i],"fixture did not reproduce old immutable-entry failure");}
        Check(Bindings::Ensure(c.Get()),"replacement entry discovery failed");
        Check(Bindings::Ensure(c.Get()),"known entry rejected");
        if(mode==2)stableCount=Bindings::Entries();
        if(mode>2)Check(Bindings::Entries()==stableCount,"reused entry accumulated hooks");
        for(int slot=0;slot<5;++slot){
            auto raw=saved.Get();c->VSSetConstantBuffers(7,1,&raw);c->PSSetConstantBuffers(7,1,&raw);
            Check(scene.Begin(c.Get(),&stereo,&cached,&dirty,selected.Get(),true),"scene begin");
            Check(scene.AfterFlush(true),"mono state change");cached=0;
            Check(Bindings::Ensure(c.Get()),"entry change after constant binding");
            const auto before=calls;
            auto rawRtv=rtv.Get();auto rawUav=uav.Get();
            switch(slot){
            case 0:c->VSSetShader(vertex.Get(),nullptr,0);break;
            case 1:c->PSSetShader(pixel.Get(),nullptr,0);break;
            case 2:c->GSSetShader(geometry.Get(),nullptr,0);break;
            case 3:c->OMSetRenderTargets(1,&rawRtv,nullptr);break;
            case 4:c->OMSetRenderTargetsAndUnorderedAccessViews(1,&rawRtv,nullptr,1,1,&rawUav,nullptr);break;
            }
            if(calls!=before+1)std::cerr<<"mode="<<mode<<" slot="<<slot<<" before="<<before<<" after="<<calls<<" entries="<<Bindings::Entries()<<"\n";
            Check(calls==before+1,"binding missed or recursive callback");
            Check(!scene.Mono()&&stereo&&cached==1,"binding kept stale mono state");
            ComPtr<ID3D11Buffer> vs,ps;c->VSGetConstantBuffers(7,1,&vs);c->PSGetConstantBuffers(7,1,&ps);
            Check(vs==saved&&ps==saved,"eye constants leaked after binding");scene.End();
            switch(slot){
            case 0:{ComPtr<ID3D11VertexShader> got;c->VSGetShader(&got,nullptr,nullptr);Check(got==vertex,"VS original not forwarded");break;}
            case 1:{ComPtr<ID3D11PixelShader> got;c->PSGetShader(&got,nullptr,nullptr);Check(got==pixel,"PS original not forwarded");break;}
            case 2:{ComPtr<ID3D11GeometryShader> got;c->GSGetShader(&got,nullptr,nullptr);Check(got==geometry,"GS original not forwarded");break;}
            case 3:{ComPtr<ID3D11RenderTargetView> got;c->OMGetRenderTargets(1,&got,nullptr);Check(got==rtv,"RT original not forwarded");break;}
            case 4:{ComPtr<ID3D11RenderTargetView> got;ComPtr<ID3D11UnorderedAccessView> gotUav;c->OMGetRenderTargetsAndUnorderedAccessViews(1,&got,nullptr,1,1,&gotUav);Check(got==rtv&&gotUav==uav,"RTU original not forwarded");break;}
            }
        }
        const auto before=calls;deferred->VSSetShader(nullptr,nullptr,0);Check(calls==before,"foreign context observed");
    }
    // A genuinely lost hook must still fail closed; discovery is not bypassing
    // the old health check. Use MinHook's own removal, never edit a vtable.
    const auto current=Entries(c.Get());Check(MH_DisableHook(reinterpret_cast<void*>(current[0]))==MH_OK,"disable fixture");
    Check(!Bindings::Ensure(c.Get()),"missing hook accepted");
    const auto failure=Bindings::LastFailure();Check(std::string(failure.reason)=="patch_changed"&&failure.slot==11,"wrong failure diagnostic");
    Check(!Bindings::Ensure(c.Get()),"failed observer re-enabled itself");
    std::cout<<"PASS driver="<<(hardware?"hardware":"warp")<<" checks="<<checks<<" callbacks="<<calls<<" discovered="<<Bindings::Entries()<<" old_guard_reproduced=1 lost_hook_rejected=1 late_backend_chain="<<!noBackend<<" native_reference_bindings="<<noBackend<<" readiness_config_aware=1\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
