#include "AFWCompactFeatureFixture.h"
#include <d3d11_4.h>
#include <nlohmann/json.hpp>
#include "../src/AFWReplayQueryGuard.h"
using JSON=nlohmann::json;
static JSON Entries(ID3D11DeviceContext* c){
    auto table=*reinterpret_cast<uintptr_t**>(c);auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(L"d3d11.dll"));
    return JSON::array({table[27]-base,table[28]-base});
}
int main(int argc,char** argv)try{
    Check(argc==3||argc==4,"hardware|warp output [guarded-action-list]");JSON result=JSON::array();
    const bool guarded=argc==4;const std::string actions=guarded?","+std::string(argv[3])+",":"";
    Includes includes;
    auto vsCode=Compile(includes,"float4 main(uint i:SV_VertexID):SV_POSITION{float2 uv=float2((i<<1)&2,i&2);return float4(uv*float2(2,-2)+float2(-1,1),0,1);}",-1,{},"vs_5_0");
    auto psCode=Compile(includes,"float4 main():SV_TARGET{return 1;}",-1,{},"ps_5_0");
    auto csCode=Compile(includes,"RWTexture2D<float4> dst:register(u0);[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){dst[p.xy]=1;}",-1,{},"cs_5_0");
    for(const std::string action:{"enter_leave","get_predication","get_shader","get_state","get_viewports","zero_binding","clear_state","flush","map","get_data","get_data_no_flush","bindings","draw","dispatch","clear_rtv","clear_uav","copy","update","swap_state","execute_list","draw_stress"}){
        if(guarded&&actions.find(","+action+",")==std::string::npos)continue;
        Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
        HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
        if(guarded)Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"early guard");
        JSON steps=JSON::array();auto snap=[&](const char* name){JSON row={{"step",name},{"entries",Entries(c.Get())}};
            if(guarded){auto state=afw_native_mirror::QueryGuard::Inspect(c.Get());row["queryState"]=afw_native_mirror::QueryGuard::Describe(state);Check(!state.Blocked(),name);}
            steps.push_back(row);};
        snap("device");Ptr<ID3D11Multithread> mt;HR(c.As(&mt),"multithread");mt->SetMultithreadProtected(TRUE);snap("protected");
        auto image=Tex(d.Get(),64,64,1),copy=Tex(d.Get(),64,64,1);Ptr<ID3D11RenderTargetView> rtv;HR(d->CreateRenderTargetView(image.texture.Get(),nullptr,&rtv),"rtv");
        Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;Ptr<ID3D11ComputeShader> cs;
        HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"vs");
        HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"ps");
        HR(d->CreateComputeShader(csCode->GetBufferPointer(),csCode->GetBufferSize(),nullptr,&cs),"cs");
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=256;bd.Usage=D3D11_USAGE_DYNAMIC;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        Ptr<ID3D11Buffer> buffer;HR(d->CreateBuffer(&bd,nullptr,&buffer),"buffer");
        D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT,0};Ptr<ID3D11Query> event;HR(d->CreateQuery(&qd,&event),"event");snap("resources");
        const float clear[4]{.25,.5,.75,1};
        auto bind=[&]{auto target=rtv.Get();D3D11_VIEWPORT vp{0,0,64,64,0,1};c->OMSetRenderTargets(1,&target,nullptr);c->RSSetViewports(1,&vp);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);};
        if(action=="enter_leave"){mt->Enter();snap("enter");mt->Leave();}
        if(action=="get_predication"){Ptr<ID3D11Predicate> p;BOOL enabled=FALSE;c->GetPredication(&p,&enabled);}
        if(action=="get_shader"){Ptr<ID3D11VertexShader> shader;c->VSGetShader(&shader,nullptr,nullptr);}
        if(action=="get_state"){Ptr<ID3D11RasterizerState> raster;c->RSGetState(&raster);}
        if(action=="get_viewports"){UINT count=0;c->RSGetViewports(&count,nullptr);}
        if(action=="zero_binding")c->VSSetConstantBuffers(0,0,nullptr);
        if(action=="clear_state")c->ClearState();
        if(action=="flush")c->Flush();
        if(action=="map"){D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m),"map");snap("mapped");memset(m.pData,0,256);c->Unmap(buffer.Get(),0);}
        if(action=="get_data"||action=="get_data_no_flush"){c->End(event.Get());snap("ended");BOOL ready=FALSE;c->GetData(event.Get(),&ready,sizeof(ready),action=="get_data"?0:D3D11_ASYNC_GETDATA_DONOTFLUSH);}
        if(action=="bindings")bind();
        if(action=="draw"||action=="draw_stress"){bind();snap("bound");for(unsigned n=0;n<(action=="draw"?1u:10000u);++n)c->Draw(3,0);}
        if(action=="dispatch"){auto out=image.uavs[0].Get();c->CSSetShader(cs.Get(),nullptr,0);c->CSSetUnorderedAccessViews(0,1,&out,nullptr);snap("compute_bound");c->Dispatch(8,8,1);}
        if(action=="clear_rtv")c->ClearRenderTargetView(rtv.Get(),clear);
        if(action=="clear_uav")c->ClearUnorderedAccessViewFloat(image.uavs[0].Get(),clear);
        if(action=="copy")c->CopyResource(copy.texture.Get(),image.texture.Get());
        if(action=="update"){std::vector<F4> data(4096,F4{1,1,1,1});c->UpdateSubresource(image.texture.Get(),0,nullptr,data.data(),64*sizeof(F4),0);}
        if(action=="swap_state"){Ptr<ID3D11Device1>d1;Ptr<ID3D11DeviceContext1>c1;HR(d.As(&d1),"d1");HR(c.As(&c1),"c1");auto level=d->GetFeatureLevel();Ptr<ID3DDeviceContextState> state,old;HR(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),nullptr,&state),"state");snap("state_created");c1->SwapDeviceContextState(state.Get(),&old);snap("state_swapped");c1->SwapDeviceContextState(old.Get(),nullptr);}
        if(action=="execute_list"){Ptr<ID3D11DeviceContext> deferred;HR(d->CreateDeferredContext(0,&deferred),"deferred");deferred->ClearRenderTargetView(rtv.Get(),clear);Ptr<ID3D11CommandList> list;HR(deferred->FinishCommandList(FALSE,&list),"finish");snap("list_finished");c->ExecuteCommandList(list.Get(),TRUE);}
        snap("after");result.push_back({{"action",action},{"guarded",guarded},{"steps",steps}});
    }
    std::ofstream(argv[2])<<result.dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
