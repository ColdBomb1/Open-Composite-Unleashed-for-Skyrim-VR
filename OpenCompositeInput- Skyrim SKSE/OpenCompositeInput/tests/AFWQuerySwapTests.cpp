#include "AFWCompactFeatureFixture.h"
#include "../src/AFWReplayQueryGuard.h"
using JSON=nlohmann::json;
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp output");JSON results=JSON::array(),startup=JSON::array();
    for(UINT flags:{0u,UINT(D3D11_CREATE_DEVICE_DEBUG)}){
        Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
        HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,flags,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
        Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"attach");
        Ptr<ID3D11InfoQueue> queue;d.As(&queue);if(queue){queue->SetBreakOnSeverity(D3D11_MESSAGE_SEVERITY_CORRUPTION,FALSE);queue->SetBreakOnSeverity(D3D11_MESSAGE_SEVERITY_ERROR,FALSE);}
        Ptr<ID3D11Device1> d1;Ptr<ID3D11DeviceContext1> c1;HR(d.As(&d1),"device1");HR(c.As(&c1),"context1");
        auto level=d->GetFeatureLevel();Ptr<ID3DDeviceContextState> state,prior;
        HR(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&state),"state");
        Ptr<ID3D11Query> q;D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION,0};HR(d->CreateQuery(&qd,&q),"query");
        Ptr<ID3D11Query> nested;HR(d->CreateQuery(&qd,&nested),"nested query");
        Ptr<ID3D11Multithread> protection;HR(c.As(&protection),"protection");
        auto checkpoint=[&](const char* boundary){auto s=afw_native_mirror::QueryGuard::Inspect(c.Get());
            startup.push_back({{"boundary",boundary},{"flags",flags},{"state",afw_native_mirror::QueryGuard::Describe(s)}});
            if(s.Blocked())std::cerr<<JSON({{"boundary",boundary},{"flags",flags},{"state",afw_native_mirror::QueryGuard::Describe(s)}}).dump(2)<<'\n';
            Check(!s.Blocked(),boundary);};
        checkpoint("initial");
        protection->SetMultithreadProtected(TRUE);
        Ptr<ID3D11Predicate> predicate;BOOL predicateValue=TRUE;c->GetPredication(&predicate,&predicateValue);
        Check(!predicate&&predicateValue==FALSE,"read-only entry preparation preserves default predicate");checkpoint("protection true");
        protection->Enter();checkpoint("multithread enter");
        protection->Leave();checkpoint("multithread leave");
        Ptr<ID3D11DeviceContext> deferred;HR(d->CreateDeferredContext(0,&deferred),"deferred context");checkpoint("deferred creation");
        deferred->ClearState();Ptr<ID3D11CommandList> list;HR(deferred->FinishCommandList(FALSE,&list),"command list");
        c->ExecuteCommandList(list.Get(),TRUE);checkpoint("execute restore");
        c->ExecuteCommandList(list.Get(),FALSE);checkpoint("execute no restore");
        c->ClearState();checkpoint("clear state");
        Ptr<ID3DDeviceContextState> state1;
        HR(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),nullptr,&state1),"state1");checkpoint("state1 creation");
        c1->SwapDeviceContextState(state1.Get(),prior.ReleaseAndGetAddressOf());
        Ptr<ID3D11VertexShader> stateShader;c->VSGetShader(&stateShader,nullptr,nullptr);Check(!stateShader,"empty state shader remains empty");checkpoint("state1 swap");
        c1->SwapDeviceContextState(prior.Get(),nullptr);checkpoint("state1 restore");
        const auto startupSwaps=afw_native_mirror::QueryGuard::Inspect(c.Get()).stateSwaps;
        // A real draw makes duplicate command-list forwarding observable in
        // the two outer queries, even if the final image happens to match.
        Includes includes;
        auto vertex=Compile(includes,"float4 main(uint i:SV_VertexID):SV_POSITION{float2 uv=float2((i<<1)&2,i&2);return float4(uv*float2(2,-2)+float2(-1,1),0,1);}",-1,{},"vs_5_0");
        auto pixel=Compile(includes,"float4 main():SV_TARGET{return float4(.25,.5,.75,1);}",-1,{},"ps_5_0");
        Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
        HR(d->CreateVertexShader(vertex->GetBufferPointer(),vertex->GetBufferSize(),nullptr,&vs),"list VS");
        HR(d->CreatePixelShader(pixel->GetBufferPointer(),pixel->GetBufferSize(),nullptr,&ps),"list PS");
        auto target=Tex(d.Get(),64,64,1,nullptr,DXGI_FORMAT_R8G8B8A8_UNORM);
        Ptr<ID3D11RenderTargetView> targetView;HR(d->CreateRenderTargetView(target.texture.Get(),nullptr,&targetView),"list target");
        Ptr<ID3D11Query> listQuery;HR(d->CreateQuery(&qd,&listQuery),"list query");
        Ptr<ID3D11RasterizerState> raster;D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
        HR(d->CreateRasterizerState(&rd,&raster),"list rasterizer");
        deferred->ClearState();auto rawTarget=targetView.Get();D3D11_VIEWPORT viewport{0,0,64,64,0,1};
        deferred->OMSetRenderTargets(1,&rawTarget,nullptr);deferred->RSSetState(raster.Get());deferred->RSSetViewports(1,&viewport);
        deferred->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        deferred->VSSetShader(vs.Get(),nullptr,0);deferred->PSSetShader(ps.Get(),nullptr,0);
        deferred->Begin(listQuery.Get());deferred->Draw(3,0);deferred->End(listQuery.Get());
        list.Reset();HR(deferred->FinishCommandList(FALSE,&list),"query draw command list");
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=256;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.Usage=D3D11_USAGE_DYNAMIC;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        Ptr<ID3D11Buffer> buffer;HR(d->CreateBuffer(&bd,nullptr,&buffer),"dynamic buffer");
        for(UINT round=0;round<8;++round){
            auto markerBuffer=buffer.Get();c->VSSetConstantBuffers(5,1,&markerBuffer);c->VSSetShader(vs.Get(),nullptr,0);
            D3D11_VIEWPORT markerViewport{3,4,47,51,.25f,.75f};c->RSSetViewports(1,&markerViewport);
            c->Begin(q.Get());c->Begin(nested.Get());auto before=afw_native_mirror::QueryGuard::Inspect(c.Get());
            protection->SetMultithreadProtected(round%2);
            Ptr<ID3D11Buffer> savedBuffer;Ptr<ID3D11VertexShader> savedShader;D3D11_VIEWPORT savedViewport{};UINT viewportCount=1;
            c->VSGetConstantBuffers(5,1,&savedBuffer);c->VSGetShader(&savedShader,nullptr,nullptr);c->RSGetViewports(&viewportCount,&savedViewport);
            Check(savedBuffer==buffer&&savedShader==vs&&viewportCount==1&&!memcmp(&savedViewport,&markerViewport,sizeof(savedViewport)),"entry preparation preserves pipeline state");
            D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"map");memset(mapped.pData,0,256);c->Unmap(buffer.Get(),0);
            const auto beforeList=afw_native_mirror::QueryGuard::Inspect(c.Get());
            c->ExecuteCommandList(list.Get(),round%2);const auto afterList=afw_native_mirror::QueryGuard::Inspect(c.Get());
            Check(!afterList.uncertain&&!afterList.failed&&afterList.entriesKnown&&afterList.active==2&&afterList.Blocked(),"active queries survive command lists");
            Check(afterList.commandLists==beforeList.commandLists+1,"command list observed exactly once");
            c1->SwapDeviceContextState(state.Get(),prior.ReleaseAndGetAddressOf());auto inside=afw_native_mirror::QueryGuard::Inspect(c.Get());
            c1->SwapDeviceContextState(prior.Get(),nullptr);auto restored=afw_native_mirror::QueryGuard::Inspect(c.Get());
            c->End(nested.Get());c->End(q.Get());auto after=afw_native_mirror::QueryGuard::Inspect(c.Get());
            for(const auto& tracked:{before,inside,restored})Check(tracked.tracked&&tracked.entriesKnown&&!tracked.failed&&!tracked.uncertain&&tracked.active==2&&tracked.Blocked(),"open queries preserved across observed swaps");
            Check(!after.Blocked()&&after.active==0&&after.stateSwaps==startupSwaps+2*(round+1),"closed query accounting after swaps");
            Check(after.entryPreparations==1+after.protectionChanges+after.stateSwaps,"all lazy entry transitions prepared before returning");
            UINT64 count=123;HRESULT hr;do{hr=c->GetData(q.Get(),&count,sizeof(count),0);if(hr==S_FALSE)Sleep(1);}while(hr==S_FALSE);
            Check(hr==S_OK&&count==4096,"outer query counts command-list draw exactly once");
            do{hr=c->GetData(nested.Get(),&count,sizeof(count),0);if(hr==S_FALSE)Sleep(1);}while(hr==S_FALSE);
            Check(hr==S_OK&&count==4096,"nested query counts command-list draw exactly once");
            do{hr=c->GetData(listQuery.Get(),&count,sizeof(count),0);if(hr==S_FALSE)Sleep(1);}while(hr==S_FALSE);
            Check(hr==S_OK&&count==4096,"deferred query result preserved");
            if(queue)for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<uint8_t> data(size);auto* m=reinterpret_cast<D3D11_MESSAGE*>(data.data());queue->GetMessage(i,m,&size);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';Check(false,"no D3D warnings");}}
            results.push_back({{"flags",flags},{"round",round},{"before",afw_native_mirror::QueryGuard::Describe(before)},
                {"inside",afw_native_mirror::QueryGuard::Describe(inside)},{"restored",afw_native_mirror::QueryGuard::Describe(restored)},
                {"beforeList",afw_native_mirror::QueryGuard::Describe(beforeList)},{"afterList",afw_native_mirror::QueryGuard::Describe(afterList)},
                {"restoreContextState",round%2},{"after",afw_native_mirror::QueryGuard::Describe(after)},{"querySamples",count}});
        }
    }
    std::ofstream(argv[2])<<JSON({{"passed",true},{"startup",startup},{"cases",results}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
