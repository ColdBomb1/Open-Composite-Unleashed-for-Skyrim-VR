#include "AFWCompactFeatureFixture.h"
#include <d3d11_4.h>
#include "../src/AFWNativeExecutionCapture.h"
#include "../src/AFWComputeReadObserver.h"
#include "../src/AFWDrawObserver.h"
using JSON=nlohmann::json;
static afw_native_execution::Capture capture;
static afw_native_execution::Frame frame{};
static unsigned commandListCallbacks=0;
static std::array<uint8_t,0x3000> renderer{};
static void* Renderer(){return renderer.data();}
static void Slot(UINT id,ID3D11Texture2D* t){memcpy(renderer.data()+0xa60+id*0x30,&t,sizeof(t));}
static void Resource(ID3D11DeviceContext* c,const afw_native_resource::Operation& o){
    if(o.kind==afw_native_resource::Kind::CommandList)++commandListCallbacks;
    capture.ResourceOperation(c,frame,o);
}
static bool Draw(ID3D11DeviceContext* c,const afw_probe::ObservedDraw& d){
    capture.Draw(c,frame,{{"kind",unsigned(d.kind)},{"count",d.count},{"instances",d.instances},{"start",d.start},
        {"base",d.base},{"firstInstance",d.firstInstance},{"offset",d.offset}},"mirror_fixture",d.arguments);return false;
}
static void DrawAfter(ID3D11DeviceContext*,const afw_probe::ObservedDraw&){}
static void Compute(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch& d){
    capture.Dispatch(c,frame,d.indirect,d.x,d.y,d.z,reinterpret_cast<ID3D11Buffer*>(d.arguments),d.offset,"mirror_fixture");
}
static void ComputeAfter(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){}
static Ptr<ID3DBlob> Code(const char* source,const char* entry,const char* profile){
    Ptr<ID3DBlob> b,e;HR(D3DCompile(source,strlen(source),"mirror",nullptr,nullptr,entry,profile,0,0,&b,&e),"shader");return b;
}
static const char* Source=R"(
Texture2D<float4> input:register(t1);RWTexture2D<float4> output:register(u0);
cbuffer Constants:register(b2){float4 values;};
float4 vs(uint id:SV_VertexID):SV_Position{return float4(id==1?3:-1,id==2?-3:1,0,1);}
float4 scene(float4 p:SV_Position):SV_Target{return float4(p.xy/128,values.x,1);}
[numthreads(8,8,1)]void post(uint3 p:SV_DispatchThreadID){uint w,h;output.GetDimensions(w,h);if(p.x<w&&p.y<h)output[p.xy]=input.Load(int3(p.xy,0))+values;}
float4 final(float4 p:SV_Position):SV_Target{return input.Load(int3(p.xy,0));}
)";
static std::vector<JSON> Rows(const std::filesystem::path& p){std::vector<JSON> r;std::ifstream f(p);std::string s;while(std::getline(f,s))r.push_back(JSON::parse(s));return r;}
static void ComparisonTest(ID3D11Device* d,ID3D11DeviceContext* c){
    auto a=Tex(d,8,4,1,nullptr,DXGI_FORMAT_R8G8B8A8_UNORM),b=Tex(d,8,4,1,nullptr,DXGI_FORMAT_R8G8B8A8_UNORM);
    std::array<uint8_t,8*4*4> input{};input.fill(64);c->UpdateSubresource(a.texture.Get(),0,nullptr,input.data(),32,0);
    input[(1*8+1)*4]=71;input[(3*8+7)*4+2]=108;c->UpdateSubresource(b.texture.Get(),0,nullptr,input.data(),32,0);
    auto r=afw_native_mirror::ImageComparison::Compare(c,a.texture.Get(),b.texture.Get());
    Check(r["available"]&&r["changedPixels"]==2&&r["changedBytes"]==2&&r["maxByteDifference"]==44,"localized byte differences");
    Check(r["differenceBounds"]==JSON::array({1,1,7,3})&&r["examples"].size()==2,"difference coordinates");
    Check(afw_native_mirror::ImageComparison::Compare(c,a.texture.Get(),a.texture.Get())["changedBytes"]==0,"comparison preserves source");
    auto black=Tex(d,40,16,1,nullptr,DXGI_FORMAT_R8G8B8A8_UNORM);
    const float zero[4]{0,0,0,1};c->ClearUnorderedAccessViewFloat(black.uavs[0].Get(),zero);
    Check(afw_native_mirror::ImageComparison::VisibleProbe(c,black.texture.Get())["visible"]==false,"blank export is not scene readiness");
    auto blank=afw_native_mirror::ImageComparison::Compare(c,black.texture.Get(),black.texture.Get());
    Check(blank["changedBytes"]==0&&blank["nativeContent"]["visible"]==false,"matching black images never prove visible rendering");
    std::vector<uint8_t> pattern(40*16*4,255);for(UINT y=0;y<16;++y)for(UINT x=0;x<40;++x)pattern[(y*40+x)*4+1]=pattern[(y*40+x)*4+2]=pattern[(y*40+x)*4]=uint8_t(x*5);
    c->UpdateSubresource(black.texture.Get(),0,nullptr,pattern.data(),40*4,0);
    Check(afw_native_mirror::ImageComparison::VisibleProbe(c,black.texture.Get())["visible"]==true,"visible export admits capture");
    std::vector<F4> colors(12,F4{.25f,.5f,.75f,1});auto x=Tex(d,4,3,1,&colors);
    colors.back().x=.5f;auto y=Tex(d,4,3,1,&colors);r=afw_native_mirror::ImageComparison::Compare(c,x.texture.Get(),y.texture.Get());
    Check(r["available"]&&r["bytesPerPixel"]==16&&r["changedPixels"]==1&&r["differenceBounds"]==JSON::array({3,2,3,2}),"HDR storage differences");
}
static void CoveragePolicyTest(){
    using Coverage=afw_native_mirror::QueryCoverage;
    const std::array<uintptr_t,2> original{10,20},covered{11,21},late{12,22},unknown{13,23};
    auto installed=[](unsigned kind,uintptr_t address)->uint64_t{
        if(address==10+10*kind)return 1;
        if(address==11+10*kind)return 2;
        if(address==12+10*kind)return 3;
        return 0;
    };
    Coverage safe;safe.entries=original;safe.coverageSerial=2;
    safe.Observe(covered,3,installed,"covered switch");
    Check(!safe.uncertain&&safe.entries==covered&&safe.coveredEntryChanges==1,"already-monitored entries remain covered");
    safe.Observe(late,3,installed,"subsequent switch");
    Check(!safe.uncertain&&safe.entries==late,"installation before latest checkpoint covers subsequent switch");
    Coverage gap;gap.entries=original;gap.coverageSerial=2;gap.begins=7;gap.ends=5;
    gap.Observe(late,3,installed,"late hook");
    Check(gap.uncertain&&gap.entries==original&&gap.coverageSerial==2,"late installation cannot repair earlier interval");
    gap.Observe(covered,4,installed,"covered after gap");
    Check(gap.uncertain&&gap.firstExpected==original&&gap.firstObserved==late&&gap.firstBegins==7&&gap.firstEnds==5,
        "later covered calls preserve uncertainty and first failure evidence");
    Coverage mixed;mixed.entries=original;mixed.coverageSerial=2;
    mixed.Observe({covered[0],late[1]},3,installed,"end not covered");
    Check(mixed.uncertain,"both query entry points require prior coverage");
    Coverage missing;missing.entries=original;missing.coverageSerial=2;
    missing.Observe(unknown,3,installed,"unhooked entry");
    Check(missing.uncertain,"unhooked entry stays unsafe");
}
static void QueryTransitionTest(ID3D11Device* d,ID3D11DeviceContext* c){
    using Guard=afw_native_mirror::QueryGuard;
    Ptr<ID3D11Multithread> protection;HR(c->QueryInterface(IID_PPV_ARGS(&protection)),"stress protection");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=256;bd.Usage=D3D11_USAGE_DYNAMIC;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;Ptr<ID3D11Buffer> buffer;HR(d->CreateBuffer(&bd,nullptr,&buffer),"stress buffer");
    Ptr<ID3D11Query> nested,disjoint,event;D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION,0};
    HR(d->CreateQuery(&qd,&nested),"nested query");qd.Query=D3D11_QUERY_TIMESTAMP_DISJOINT;
    HR(d->CreateQuery(&qd,&disjoint),"timing query");qd.Query=D3D11_QUERY_EVENT;HR(d->CreateQuery(&qd,&event),"event query");
    for(unsigned i=0;i<12;++i){
        auto known=[&](const char* boundary){const auto state=Guard::Inspect(c);
            if(!state.tracked||!state.entriesKnown||state.failed||state.uncertain){
                std::cerr<<JSON({{"boundary",boundary},{"round",i},{"creationFlags",d->GetCreationFlags()},
                    {"queryState",Guard::Describe(state)}}).dump(2)<<'\n';throw std::runtime_error("query transition coverage");}
        };
        c->Begin(disjoint.Get());c->Begin(nested.Get());
        known("begin");
        protection->SetMultithreadProtected(i%2?TRUE:FALSE);
        known("protection");
        D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"stress map");
        known("map");memset(mapped.pData,0,256);c->Unmap(buffer.Get(),0);known("unmap");c->Flush();known("flush");
        auto active=Guard::Inspect(c);
        if(!Guard::Known(c)||active.active!=2||!active.Blocked())
            std::cerr<<JSON({{"round",i},{"creationFlags",d->GetCreationFlags()},{"queryState",Guard::Describe(active)}}).dump(2)<<'\n';
        Check(Guard::Known(c)&&active.active==2&&active.Blocked(),"two visibility queries survive map/flush/protection");
        auto evidence=Guard::Describe(active);
        Check(evidence["activeQueryTypes"]==JSON::array({D3D11_QUERY_OCCLUSION,D3D11_QUERY_OCCLUSION}),"active query evidence excludes timing query");
        c->End(nested.Get());c->End(disjoint.Get());c->End(event.Get());
        BOOL done=FALSE;while(c->GetData(event.Get(),&done,sizeof(done),0)==S_FALSE)Sleep(1);
        UINT64 pixels=0;Check(c->GetData(nested.Get(),&pixels,sizeof(pixels),0)==S_OK,"nested query data ready");
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT timing{};
        Check(c->GetData(disjoint.Get(),&timing,sizeof(timing),0)==S_OK,"timing query data ready");
        Check(pixels==0&&Guard::Known(c)&&Guard::Inspect(c).active==1,"only ended query removed after GetData");
    }
    Ptr<ID3D11InfoQueue> queue;
    if(SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&queue)))){
        for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);
            auto message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());queue->GetMessage(i,message,&n);
            if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)std::cerr<<message->pDescription<<'\n';
            Check(message->Severity>D3D11_MESSAGE_SEVERITY_WARNING,"helper query stress has no debug warnings");
        }
    }
}
int main(int argc,char** argv)try{
    CoveragePolicyTest();
    Check(argc==4,"usage: hardware|warp freshScratch report");bool warp=std::string(argv[1])=="warp";
    auto scratch=std::filesystem::absolute(argv[2]);Check(!std::filesystem::exists(scratch),"fresh scratch");std::filesystem::create_directories(scratch);
    std::ofstream(scratch/afw_native_execution::Request)<<"native-allocation-ownership-v2\n";
    std::ofstream(scratch/"NativePipelineReplay.request")<<"native-size-routing-control-v1\n";
    Check(capture.Initialize(scratch),"capture initialization");
    // Reproduce helper devices created before Skyrim's renderer. Keep an
    // occlusion query active on each helper throughout the real replay. Shared
    // detour addresses must neither reject the second device nor merge queries.
    std::array<Ptr<ID3D11Device>,2> helpers;
    std::array<Ptr<ID3D11DeviceContext>,2> helperContexts;
    std::array<Ptr<ID3D11Query>,2> helperQueries;
    for(unsigned i=0;i<2;++i){D3D_FEATURE_LEVEL helperLevel{};
        HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,i?0:D3D11_CREATE_DEVICE_DEBUG,
            nullptr,0,D3D11_SDK_VERSION,&helpers[i],&helperLevel,&helperContexts[i]),"helper device");
        Check(!afw_native_mirror::QueryGuard::Known(helperContexts[i].Get()),"unregistered context refused");
        Check(afw_native_mirror::QueryGuard::AttachEarly(helperContexts[i].Get()),"helper query hooks");
        Check(afw_native_mirror::QueryGuard::AttachEarly(helperContexts[i].Get()),"idempotent context registration");
        D3D11_QUERY_DESC desc{D3D11_QUERY_OCCLUSION,0};HR(helpers[i]->CreateQuery(&desc,&helperQueries[i]),"helper query");
        helperContexts[i]->Begin(helperQueries[i].Get());
        Check(afw_native_mirror::QueryGuard::Blocked(helperContexts[i].Get()),"helper query tracked");
        Ptr<ID3D11Multithread> helperProtection;HR(helperContexts[i].As(&helperProtection),"helper protection interface");
        for(BOOL mode:{TRUE,FALSE,TRUE,FALSE}){
            helperProtection->SetMultithreadProtected(mode);
            Check(afw_native_mirror::QueryGuard::Known(helperContexts[i].Get()),"query observation survives helper protection changes");
            Check(afw_native_mirror::QueryGuard::Inspect(helperContexts[i].Get()).active==1,"open query survives helper protection changes");
        }
        QueryTransitionTest(helpers[i].Get(),helperContexts[i].Get());
    }
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"early query hooks");
    Check(!afw_native_mirror::QueryGuard::Blocked(c.Get()),"helper queries do not block renderer");
    Check(afw_native_mirror::QueryGuard::Inspect(c.Get()).contexts==3,"all startup contexts tracked");
    // The runtime also changes public entry points when protection is toggled.
    Ptr<ID3D11Multithread> protection;HR(c.As(&protection),"multithread interface");
    protection->SetMultithreadProtected(TRUE);
    Check(afw_native_mirror::QueryGuard::Known(c.Get()),"query coverage survives protected mode");
    Check(afw_resource_creation::Hooks::Attach(d.Get()),"allocation observers");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug layer");
    auto a=Tex(d.Get(),49,27,1),b=Tex(d.Get(),49,27,1),copy0=Tex(d.Get(),49,27,1),copy1=Tex(d.Get(),49,27,1);
    auto out=Tex(d.Get(),49,27,1,nullptr,DXGI_FORMAT_R8G8B8A8_UNORM),exported=Tex(d.Get(),49,27,1,nullptr,DXGI_FORMAT_R8G8B8A8_UNORM);
    Slot(1,a.texture.Get());Slot(114,out.texture.Get());
    Ptr<ID3D11RenderTargetView> art,ort;HR(d->CreateRenderTargetView(a.texture.Get(),nullptr,&art),"scene RTV");HR(d->CreateRenderTargetView(out.texture.Get(),nullptr,&ort),"final RTV");
    auto vc=Code(Source,"vs","vs_5_0"),sc=Code(Source,"scene","ps_5_0"),pc=Code(Source,"post","cs_5_0"),fc=Code(Source,"final","ps_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> scene,final;Ptr<ID3D11ComputeShader> post;
    HR(d->CreateVertexShader(vc->GetBufferPointer(),vc->GetBufferSize(),nullptr,&vs),"VS");
    HR(d->CreatePixelShader(sc->GetBufferPointer(),sc->GetBufferSize(),nullptr,&scene),"scene PS");
    HR(d->CreatePixelShader(fc->GetBufferPointer(),fc->GetBufferSize(),nullptr,&final),"final PS");
    HR(d->CreateComputeShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&post),"post CS");
    capture.Shader(vs.Get(),vc->GetBufferPointer(),vc->GetBufferSize(),0);capture.Shader(scene.Get(),sc->GetBufferPointer(),sc->GetBufferSize(),1);
    capture.Shader(final.Get(),fc->GetBufferPointer(),fc->GetBufferSize(),1);capture.Shader(post.Get(),pc->GetBufferPointer(),pc->GetBufferSize(),2);
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.Usage=D3D11_USAGE_DEFAULT;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"constants");
    Check(capture.SetRendererProvider(Renderer)&&capture.Attach(c.Get()),"capture attachment");
    Check(afw_native_resource::Observer::Attach(c.Get(),Resource),"resource observer");
    Check(afw_probe::DrawObserver::Attach(c.Get(),DrawAfter),"draw observer");afw_probe::DrawObserver::SetBeforeCallback(Draw);
    Check(afw_probe::ComputeReadObserver::AttachProfiler(c.Get(),Compute,ComputeAfter),"compute observer");
    Check(capture.Start(true,true,{{"fixture",true}}),"capture start");
    auto render=[&](UINT f,afw_native_execution::Phase phase){
        auto& copy=(f&1)?copy1:copy0;
        frame={f,f,phase,false};c->ClearState();
        float values[4]{float(f%8)/32,.125f,.0625f,0};c->UpdateSubresource(cb.Get(),0,nullptr,values,0,0);
        auto cbp=cb.Get();c->PSSetConstantBuffers(2,1,&cbp);c->CSSetConstantBuffers(2,1,&cbp);
        D3D11_VIEWPORT viewport{0,0,49,27,0,1};c->RSSetViewports(1,&viewport);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(scene.Get(),nullptr,0);auto target=art.Get();c->OMSetRenderTargets(1,&target,nullptr);
        Check(afw_probe::DrawObserver::Attach(c.Get(),DrawAfter),"learn actual draw entry");
        c->Draw(3,0);
        Ptr<ID3D11RenderTargetView> after;c->OMGetRenderTargets(1,&after,nullptr);Check(after==art,"native scene target restored");
        c->OMSetRenderTargets(0,nullptr,nullptr);auto srv=a.srv.Get();auto uav=b.uavs[0].Get();
        c->CSSetShader(post.Get(),nullptr,0);c->CSSetShaderResources(1,1,&srv);c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);c->Dispatch(7,4,1);
        ID3D11UnorderedAccessView* nu=nullptr;ID3D11ShaderResourceView* ns=nullptr;c->CSSetUnorderedAccessViews(0,1,&nu,nullptr);c->CSSetShaderResources(1,1,&ns);
        // Borrowed source and same-size boxed copy are control-only contracts.
        D3D11_BOX box{0,0,0,49,27,1};c->CopySubresourceRegion(copy.texture.Get(),0,0,0,0,b.texture.Get(),0,&box);
        auto ft=ort.Get();c->OMSetRenderTargets(1,&ft,nullptr);srv=copy.srv.Get();c->PSSetShaderResources(1,1,&srv);c->PSSetShader(final.Get(),nullptr,0);c->Draw(3,0);
        // UI-style partial clear verifies native coordinates and output boundary.
        Ptr<ID3D11DeviceContext1> c1;HR(c.As(&c1),"context1");D3D11_RECT rect{3,4,7,9};float color[4]{.1f,.2f,.3f,1};c1->ClearView(ort.Get(),color,&rect,1);
        if(f%100==99){const float fade[4]{0,0,0,1};c->ClearRenderTargetView(ort.Get(),fade);}
        c->CopyResource(exported.texture.Get(),out.texture.Get());
        Ptr<ID3D11Buffer> saved;c->PSGetConstantBuffers(2,1,&saved);Check(saved==cb,"constant buffer restored");
        Ptr<ID3D11PixelShader> savedPS;c->PSGetShader(&savedPS,nullptr,nullptr);Check(savedPS==final,"shader unchanged");
        UINT n=1;D3D11_VIEWPORT v{};c->RSGetViewports(&n,&v);Check(!memcmp(&v,&viewport,sizeof(v)),"viewport unchanged");
    };
    using P=afw_native_execution::Phase;
    for(auto [first,phase]:{std::pair{100u,P::World},std::pair{200u,P::Menu}}){
        render(first-1,phase);render(first,phase);render(first+1,phase);
        render(first+10,phase);render(first+11,phase);
        render(first+16,phase);render(first+17,phase);render(first+18,phase);}
    Check(!capture.Active(),"paired replay capture completed");
    auto rows=Rows(capture.Directory()/"routing-control.jsonl");unsigned comparisons=0;
    unsigned checkpoints=0;
    for(auto& r:rows)if(r["event"]=="checkpoint"){
        ++checkpoints;Check(r["image"]["available"]&&r["image"]["changedBytes"]==0,"intermediate checkpoint follows original draw");
    }
    for(auto& r:rows)if(r["event"]=="comparison"){
        std::cout<<"frame="<<r["frame"]<<" exact="<<(r["image"]["changedChannels"]==0)<<" checkpoints="<<r["checkpoints"]<<'\n';
        Check(r["failures"].empty(),"no replay failures");Check(r["image"]["available"]==true&&r["image"]["changedChannels"]==0,"native-size exact pixels");
        Check(r["image"]["nativeContent"]["visible"]==true,"native-size comparison contains a visible scene");
        Check(r["mirroredCommands"]==3&&r["finalExportObserved"]==true,"whole three-pass chain and final export");++comparisons;
        Check(r["lateAllocations"]==1,"new ping-pong destination is cloned before its first write");
        Check(r["replayComplete"]==true&&r["queryState"]["contexts"]==3&&r["firstQueryBlock"].is_null(),"complete replay with independent contexts");
    }
    Check(comparisons==2,"world and menu independently replayed");
    Check(checkpoints==6,"all three local pass boundaries compared in both phases");
    // Independent CPU oracle for the visible result, not merely two matching
    // GPU images. The last frame is 218, with constants (2/32,1/8,1/16,0).
    D3D11_TEXTURE2D_DESC td{};out.texture->GetDesc(&td);td.BindFlags=td.MiscFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"oracle staging");c->CopyResource(staging.Get(),out.texture.Get());
    D3D11_MAPPED_SUBRESOURCE pixels{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&pixels),"oracle read");
    for(UINT y=0;y<27;++y)for(UINT x=0;x<49;++x){auto p=static_cast<const uint8_t*>(pixels.pData)+y*pixels.RowPitch+x*4;
        bool ui=x>=3&&x<7&&y>=4&&y<9;float expect[4]{ui?.1f:(x+.5f)/128+2.f/32,ui?.2f:(y+.5f)/128+.125f,ui?.3f:4.f/32,1};
        for(UINT k=0;k<4;++k)Check(std::abs(int(p[k])-int(std::round(expect[k]*255)))<=1,"visible CPU pixel oracle");}
    c->Unmap(staging.Get(),0);
    auto execution=Rows(capture.Directory()/"execution.jsonl");auto summary=execution.back();Check(summary["failed"]==false&&summary["commands"]==12,"no recursive capture commands");
    Check(std::count_if(execution.begin(),execution.end(),[](const auto& r){return r.at("event")=="visible_capture_ready";})==2,"both phase captures gated on final content");
    // Query interception is armed before Begin, including queries open before
    // replay collection. Timestamp/event queries are not visibility counters.
    c->ClearState();D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION,0};Ptr<ID3D11Query> query;HR(d->CreateQuery(&qd,&query),"occlusion query");
    Check(!afw_native_mirror::QueryGuard::Blocked(c.Get()),"idle query guard");c->Begin(query.Get());Check(afw_native_mirror::QueryGuard::Blocked(c.Get()),"open query blocked");
    c->End(query.Get());Check(!afw_native_mirror::QueryGuard::Blocked(c.Get()),"closed query released");
    UINT64 unused=0;while(c->GetData(query.Get(),&unused,sizeof(unused),0)==S_FALSE)Sleep(1);
    // An actual mirror attempt inside a native visibility query is refused;
    // the caller's original draw still contributes exactly one screen of pixels.
    afw_native_mirror::Replay blocked;auto blockedReport=scratch/"query-control.jsonl";
    Check(blocked.Initialize(scratch/"NativePipelineReplay.request",blockedReport),"query control");
    auto rt=ort.Get();c->OMSetRenderTargets(1,&rt,nullptr);c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(scene.Get(),nullptr,0);
    auto cbp=cb.Get();c->PSSetConstantBuffers(2,1,&cbp);D3D11_VIEWPORT vp{0,0,49,27,0,1};c->RSSetViewports(1,&vp);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    JSON state={{"kind","raster"},{"vs",{{"bindings",JSON::array()}}},{"ps",{{"bindings",JSON::array()}}}};
    JSON draw={{"kind",1},{"count",3},{"start",0}};
    blocked.Begin(c.Get(),1,3,out.texture.Get());blocked.Command(c.Get(),state,draw);c->Draw(3,0);blocked.End(c.Get());
    blocked.Begin(c.Get(),2,3,out.texture.Get());c->Begin(query.Get());blocked.Command(c.Get(),state,draw);c->Draw(3,0);c->End(query.Get());blocked.End(c.Get());
    UINT64 visible=0;while(c->GetData(query.Get(),&visible,sizeof(visible),0)==S_FALSE)Sleep(1);
    Check(visible==49*27,"native occlusion result contains one original draw");
    auto blockedRows=Rows(blockedReport);Check(blockedRows.back()["mirroredCommands"]==0&&blockedRows.back()["failures"]["native_query_active_or_unobserved"]==1,"query forbids extra GPU commands");
    Check(blockedRows.back()["replayComplete"]==false&&blockedRows.back()["firstQueryBlock"]["activeQueries"]==1&&
        blockedRows.back()["firstQueryBlock"]["tracked"]==true,"actual rejection reason retained");
    // Same draw and same native query, with color writes disabled: its sole
    // effect is the original query result, so no duplicate is necessary.
    D3D11_BLEND_DESC bdNoWrite{};Ptr<ID3D11BlendState> noWrite;HR(d->CreateBlendState(&bdNoWrite,&noWrite),"color write mask");
    afw_native_mirror::Replay readOnly;auto readOnlyReport=scratch/"query-only-control.jsonl";
    Check(readOnly.Initialize(scratch/"NativePipelineReplay.request",readOnlyReport),"read-only query control");
    readOnly.Begin(c.Get(),1,3,out.texture.Get());readOnly.Command(c.Get(),state,draw);c->Draw(3,0);readOnly.End(c.Get());
    readOnly.Begin(c.Get(),2,3,out.texture.Get());c->OMSetBlendState(noWrite.Get(),nullptr,UINT(-1));
    c->Begin(query.Get());readOnly.Command(c.Get(),state,draw);c->Draw(3,0);c->End(query.Get());
    c->OMSetBlendState(nullptr,nullptr,UINT(-1));readOnly.Command(c.Get(),state,draw);c->Draw(3,0);
    afw_native_resource::Operation exportOp{};exportOp.kind=afw_native_resource::Kind::Copy;exportOp.source=out.texture.Get();exportOp.destination=exported.texture.Get();
    readOnly.Operation(c.Get(),exportOp);readOnly.End(c.Get());
    visible=0;while(c->GetData(query.Get(),&visible,sizeof(visible),0)==S_FALSE)Sleep(1);
    auto readOnlyRows=Rows(readOnlyReport);const auto& qr=readOnlyRows.back();
    Check(visible==49*27&&qr["nativeQueryOnlyCommands"]==1&&qr["mirroredCommands"]==1&&qr["replayComplete"],"query-only draw counted once with complete rendering");
    Check(qr["failures"].empty()&&qr["image"]["changedBytes"]==0,"query-only draw does not change image comparison");
    // Every additional graphics write channel must defeat that classification.
    c->OMSetBlendState(noWrite.Get(),nullptr,UINT(-1));
    Check(!afw_native_mirror::QueryDrawEffects::Inspect(c.Get()).Writes(),"disabled color writes alone");
    D3D11_TEXTURE2D_DESC zd{};zd.Width=49;zd.Height=27;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;zd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> z;Ptr<ID3D11DepthStencilView> zv;HR(d->CreateTexture2D(&zd,nullptr,&z),"query test depth");HR(d->CreateDepthStencilView(z.Get(),nullptr,&zv),"query depth view");
    c->OMSetRenderTargets(1,&rt,zv.Get());Check(afw_native_mirror::QueryDrawEffects::Inspect(c.Get()).depth,"default depth write still rejected");
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthFunc=D3D11_COMPARISON_ALWAYS;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.FrontFace=dd.BackFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_COMPARISON_ALWAYS};
    Ptr<ID3D11DepthStencilState> depthRead;HR(d->CreateDepthStencilState(&dd,&depthRead),"read-only depth state");c->OMSetDepthStencilState(depthRead.Get(),0);
    Check(!afw_native_mirror::QueryDrawEffects::Inspect(c.Get()).Writes(),"read-only depth accepted");
    dd.StencilEnable=TRUE;dd.StencilWriteMask=255;dd.FrontFace.StencilPassOp=D3D11_STENCIL_OP_REPLACE;
    Ptr<ID3D11DepthStencilState> stencilWrite;HR(d->CreateDepthStencilState(&dd,&stencilWrite),"stencil write state");c->OMSetDepthStencilState(stencilWrite.Get(),0);
    Check(afw_native_mirror::QueryDrawEffects::Inspect(c.Get()).stencil,"stencil write rejected");
    c->OMSetRenderTargets(0,nullptr,nullptr);auto u=b.uavs[0].Get();UINT keep=UINT(-1);c->OMSetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,1,&u,&keep);
    Check(afw_native_mirror::QueryDrawEffects::Inspect(c.Get()).uav,"pixel UAV rejected");
    c->ClearState();D3D11_BUFFER_DESC sd{};sd.ByteWidth=64;sd.BindFlags=D3D11_BIND_STREAM_OUTPUT;
    Ptr<ID3D11Buffer> so;HR(d->CreateBuffer(&sd,nullptr,&so),"SO buffer");auto sp=so.Get();UINT offset=0;c->SOSetTargets(1,&sp,&offset);
    Check(afw_native_mirror::QueryDrawEffects::Inspect(c.Get()).streamOutput,"stream output rejected");
    c->ClearState();ComparisonTest(d.Get(),c.Get());
    // Query tracking and resource capture share command-list interception.
    // Both see one call; the original list still clears the actual target.
    Ptr<ID3D11DeviceContext> deferred;HR(d->CreateDeferredContext(0,&deferred),"shared command context");
    const float listColor[4]{.25f,.5f,.75f,1};deferred->ClearRenderTargetView(ort.Get(),listColor);
    Ptr<ID3D11CommandList> list;HR(deferred->FinishCommandList(FALSE,&list),"shared command list");
    for(BOOL restore:{TRUE,FALSE}){
        auto before=afw_native_mirror::QueryGuard::Inspect(c.Get());const auto calls=commandListCallbacks;
        c->Begin(query.Get());c->ExecuteCommandList(list.Get(),restore);
        auto active=afw_native_mirror::QueryGuard::Inspect(c.Get());
        Check(active.tracked&&active.entriesKnown&&!active.uncertain&&!active.failed&&active.active==1&&active.Blocked(),"shared observer preserves active query");
        Check(active.commandLists==before.commandLists+1&&commandListCallbacks==calls+1,"both shared observers see exactly one list");
        c->End(query.Get());UINT64 samples=1;while(c->GetData(query.Get(),&samples,sizeof(samples),0)==S_FALSE)Sleep(1);
        Check(samples==0&&!afw_native_mirror::QueryGuard::Blocked(c.Get()),"clear list leaves query accounting intact");
        c->CopyResource(staging.Get(),out.texture.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
        HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"shared list pixels");
        for(UINT y=0;y<27;++y)for(UINT x=0;x<49;++x){auto pixel=static_cast<const uint8_t*>(mapped.pData)+y*mapped.RowPitch+4*x;
            for(unsigned channel=0;channel<4;++channel)Check(std::abs(int(pixel[channel])-int(std::round(listColor[channel]*255)))<=1,"shared list clear forwarded");}
        c->Unmap(staging.Get(),0);
    }
    uint64_t queryBoundaryEntryChanges=0;JSON helperQueryStates=JSON::array();
    for(unsigned i=0;i<2;++i){
        Check(afw_native_mirror::QueryGuard::Inspect(helperContexts[i].Get()).active==1,"helper query lifetime independent");
        Check(afw_native_mirror::QueryGuard::Known(helperContexts[i].Get()),"query entries known before End");
        helperContexts[i]->End(helperQueries[i].Get());UINT64 result=0;
        Check(afw_native_mirror::QueryGuard::Known(helperContexts[i].Get()),"query entries known after End");
        while(helperContexts[i]->GetData(helperQueries[i].Get(),&result,sizeof(result),0)==S_FALSE)Sleep(1);
        auto status=afw_native_mirror::QueryGuard::Inspect(helperContexts[i].Get());
        helperQueryStates.push_back(afw_native_mirror::QueryGuard::Describe(status));
        queryBoundaryEntryChanges+=status.queryEntryChanges;
        if(result!=0||status.Blocked())std::cerr<<"helper="<<i<<" pixels="<<result<<" active="<<status.active<<" begins="<<status.begins<<" ends="<<status.ends<<" known="<<status.entriesKnown<<" uncertain="<<status.uncertain<<'\n';
        Check(result==0&&!afw_native_mirror::QueryGuard::Blocked(helperContexts[i].Get()),"helper query preserved");
    }
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());queue->GetMessage(i,m,&n);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D debug warning");}}
    JSON result={{"passed",true},{"device",warp?"warp":"hardware"},{"comparisons",comparisons},{"pixelsPerComparison",49*27},
        {"exactPixels",true},{"recursiveCommandsExcluded",true},{"nativeStatePreserved",true},{"earlyQueryGuard",true},
        {"boxedCopyAndClear",true},{"debugWarnings",0},{"wholePipelineReady",false},{"performanceMeasured",false},{"capture",capture.Directory().string()}};
    result["startupDevices"]=3;result["deviceQueriesIndependent"]=true;result["threadProtectionChangesCovered"]=33;
    result["queryCoveragePolicyTested"]=true;result["nestedQueryTransitionsTested"]=24;
    result["queryState"]=afw_native_mirror::QueryGuard::Describe(afw_native_mirror::QueryGuard::Inspect(c.Get()));
    result["helperQueryStates"]=helperQueryStates;
    result["queryBoundaryEntryChanges"]=queryBoundaryEntryChanges;
    result["readOnlyQueriesPreserved"]=true;result["imageDifferencesLocalized"]=true;result["postCheckpoints"]=checkpoints;
    result["commandListCoverage"]=true;result["commandListCallbacks"]=commandListCallbacks;
    result["visibleCaptureAdmission"]=true;result["blankFramesExcluded"]=true;
    std::ofstream(argv[3])<<result.dump(2)<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
