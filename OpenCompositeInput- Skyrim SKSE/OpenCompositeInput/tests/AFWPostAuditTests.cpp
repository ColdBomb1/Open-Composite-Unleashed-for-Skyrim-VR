#include <Windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <iostream>
#include <vector>
#include <stdexcept>
#include <string>
#include <cstring>
#include <memory>
#include "../src/AFWPostAuditTimer.h"
#include "../src/AFWDrawDetail.h"

using Microsoft::WRL::ComPtr;
static void Check(bool v,const char* what){if(!v)throw std::runtime_error(what);}
static std::vector<uint32_t> Read(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t){
    D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> s;Check(SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&s)),"staging");c->CopyResource(s.Get(),t);
    D3D11_MAPPED_SUBRESOURCE m{};Check(SUCCEEDED(c->Map(s.Get(),0,D3D11_MAP_READ,0,&m)),"readback");
    std::vector<uint32_t> out(desc.Width*desc.Height);
    for(UINT y=0;y<desc.Height;++y)std::memcpy(out.data()+y*desc.Width,static_cast<char*>(m.pData)+y*m.RowPitch,desc.Width*4);
    c->Unmap(s.Get(),0);return out;
}
int main(int argc,char** argv)try{
    using namespace afw_post_audit;
    const bool hardware=argc>1&&std::string(argv[1])=="--hardware";
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level;
    Check(SUCCEEDED(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c)),"debug device");
    unsigned wanted=0,even=0,odd=0;for(UINT n=1;n<=512;++n)if(Wants(n)){++wanted;(n%2?odd:even)++;Check(n>120,"settling frame selected");}
    Check(wanted==12&&even==6&&odd==6&&!Wants(0)&&!Wants(513),"unbalanced post sampling");
    D3D11_TEXTURE2D_DESC td{};td.Width=128;td.Height=64;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> source,output;Check(SUCCEEDED(d->CreateTexture2D(&td,nullptr,&source))&&SUCCEEDED(d->CreateTexture2D(&td,nullptr,&output)),"textures");
    ComPtr<ID3D11RenderTargetView> view;Check(SUCCEEDED(d->CreateRenderTargetView(source.Get(),nullptr,&view)),"RTV");
    const float color[]{.1f,.3f,.7f,1};c->ClearRenderTargetView(view.Get(),color);c->CopyResource(output.Get(),source.Get());
    const auto native=Read(d.Get(),c.Get(),output.Get());
    c->OMSetRenderTargets(1,view.GetAddressOf(),nullptr);D3D11_VIEWPORT vp{2,3,120,50,0,1};c->RSSetViewports(1,&vp);
    auto timer=std::make_unique<Timer>();Check(timer->Init(c.Get()),"timer init");
    State state;state.sequence=21;state.eye=1;state.phase=2;state.mode=2;state.ordinal=129;
    Check(!timer->Mark(c.Get(),1,1,true),"ordinary frame instrumented");auto bad=state;bad.ordinal=120;
    Check(!timer->Begin(c.Get(),bad),"settling frame accepted");
    for(UINT i=0;i<Timer::Ring;++i){state.sequence=21+i;state.eye=state.sequence&1;
        Check(timer->Begin(c.Get(),state),"ring begin");
        Check(!timer->Begin(c.Get(),state),"nested frame begin accepted");
        Check(timer->Mark(c.Get(),20,1,true),"method begin");
        Check(timer->Mark(c.Get(),21,2,true),"child begin");c->ClearRenderTargetView(view.Get(),color);
        Check(timer->Mark(c.Get(),21,2,false),"child end");
        Check(timer->Mark(c.Get(),22,3,true),"sibling begin");c->CopyResource(output.Get(),source.Get());
        Check(timer->Mark(c.Get(),22,3,false)&&timer->Mark(c.Get(),20,1,false),"nested restore");timer->End();
    }
    Check(!timer->Begin(c.Get(),state),"unread query slot overwritten");c->Flush();
    UINT results=0;auto poll=[&](const Timer::Result& r){++results;
        Check(r.valid&&!r.disjoint&&!r.reason&&r.events==3,"valid post interval rejected");
        Check(r.keys[1].parent==0&&r.keys[2].parent==0,"nested identity");
        Check(r.exclusiveMs[0]+r.inclusiveMs[1]+r.inclusiveMs[2]>=r.inclusiveMs[0]-.000001&&
            r.exclusiveMs[0]+r.inclusiveMs[1]+r.inclusiveMs[2]<=r.inclusiveMs[0]+.000001,"double-counted child cost");
        Check(r.total>0&&r.unattributed>=-.000001&&std::abs(r.total-r.exclusive-r.unattributed)<.000001,"partition");};
    for(UINT i=0;i<1000&&timer->Pending();++i){timer->Poll(poll);Sleep(1);}
    Check(results==Timer::Ring&&!timer->Pending(),"queries did not drain");
    Check(Read(d.Get(),c.Get(),output.Get())==native,"instrumentation changed pixels");
    ComPtr<ID3D11RenderTargetView> bound;c->OMGetRenderTargets(1,&bound,nullptr);UINT n=1;D3D11_VIEWPORT actual{};c->RSGetViewports(&n,&actual);
    Check(bound==view&&n==1&&!std::memcmp(&vp,&actual,sizeof(vp)),"instrumentation changed bindings");
    state.sequence=30;state.eye=0;state.ordinal=160;
    Check(timer->Begin(c.Get(),state),"bad frame begin");Check(timer->Mark(c.Get(),1,9,true),"bad marker begin");
    Check(!timer->Mark(c.Get(),1,10,false),"mismatched end accepted");timer->End();c->Flush();bool rejected=false;
    for(UINT i=0;i<1000&&timer->Pending();++i){timer->Poll([&](const Timer::Result& r){rejected=!r.valid&&r.reason;});Sleep(1);}
    Check(rejected&&!timer->Pending(),"unclosed frame not rejected/drained");
    Check(timer->Begin(c.Get(),state),"overflow begin");
    for(UINT i=0;i<Timer::Capacity;++i)Check(timer->Mark(c.Get(),1,i,true)&&timer->Mark(c.Get(),1,i,false),"capacity marker");
    Check(!timer->Mark(c.Get(),1,99,true),"event overflow accepted");timer->End();c->Flush();rejected=false;
    for(UINT i=0;i<1000&&timer->Pending();++i){timer->Poll([&](const Timer::Result& r){rejected=!r.valid&&r.reason;});Sleep(1);}
    Check(rejected&&!timer->Pending(),"overflow not rejected");
    ComPtr<ID3D11InfoQueue> info;d.As(&info);
    for(UINT64 i=0;i<info->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T bytes=0;info->GetMessage(i,nullptr,&bytes);std::string text(bytes,'\0');auto* m=reinterpret_cast<D3D11_MESSAGE*>(text.data());info->GetMessage(i,m,&bytes);
        Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"POST AUDIT PASS device="<<(hardware?"hardware":"warp")<<" balancedSourceEyes=1 samplePairsPerPhase=12 pixelExact=1 stateExact=1 nestedExclusiveCosts=1 partitionExact=1 unreadRingPreserved=1 malformedRejected=1 overflowRejected=1 ordinaryFramesInstrumented=0 noD3DWarnings=1\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
