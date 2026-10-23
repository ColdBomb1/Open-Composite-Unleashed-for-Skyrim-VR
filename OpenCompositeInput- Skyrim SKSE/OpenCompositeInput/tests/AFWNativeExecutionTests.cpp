#include "AFWCompactFeatureFixture.h"
#include "AFWExecutionFixtureRecords.h"
#ifdef AFW_NATIVE_EXECUTION_HEADER
#include AFW_NATIVE_EXECUTION_HEADER
#else
#include "../src/AFWNativeExecutionCapture.h"
#endif
#include "../src/AFWComputeReadObserver.h"
#include "../src/AFWDrawObserver.h"
#include <thread>
#include "../src/AFWSubmitSlotHook.h"

using JSON=nlohmann::json;
using Frame=afw_native_execution::Frame;
using Phase=afw_native_execution::Phase;
static afw_native_execution::Capture fixture(64*1024*1024,3);
static afw_native_execution::Capture* activeFixture=&fixture;
static Frame frame{0,0,Phase::World,false};
static bool record=true;
static bool startupRefresh=false;
static unsigned beforeCompute=0,afterCompute=0,beforeDraw=0,afterDraw=0;
static void ComputeBefore(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch& d){
    ++beforeCompute;if(record)activeFixture->Dispatch(c,frame,d.indirect,d.x,d.y,d.z,reinterpret_cast<ID3D11Buffer*>(d.arguments),d.offset,"test_compute");
}
static void ComputeAfter(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++afterCompute;}
static bool DrawBefore(ID3D11DeviceContext* c,const afw_probe::ObservedDraw& d){
    // Reproduce Main's early native draw path: health refresh is legal only
    // after the complete observer set has been published, not Initialize.
    if(startupRefresh&&activeFixture->Active())activeFixture->Health(false,true,{{"earlyDraw",true}});
    ++beforeDraw;if(record)activeFixture->Draw(c,frame,{{"kind",uint32_t(d.kind)},{"count",d.count},{"instances",d.instances}},"test_raster",d.arguments);return false;
}
static void DrawAfter(ID3D11DeviceContext*,const afw_probe::ObservedDraw&){++afterDraw;}
static void Activate(afw_native_execution::Capture& capture,ID3D11DeviceContext* context){
#ifndef AFW_NATIVE_EXECUTION_HEADER
    Check(capture.Start(afw_probe::ComputeReadObserver::ProfilerActiveFor(context,ComputeBefore,ComputeAfter),
        afw_probe::DrawObserver::FailureCount()==0,{{"test",true}}),"publish complete observer set");
#endif
}
static Ptr<ID3DBlob> Code(const char* source,const char* profile){
    Ptr<ID3DBlob> b,error;HR(D3DCompile(source,strlen(source),"native-execution",nullptr,nullptr,"main",profile,0,0,&b,&error),"fixture compile");return b;
}
static std::string Hash(ID3DBlob* code){afw_compact_shader::Digest d{};Check(afw_compact_shader::Hash(Bytes(code),d),"code hash");return afw_compact_shader::Hex(d);}
static afw_native_submission::SubmitSlotHook submitHook;
static unsigned submitCalls=0;
static int NativeSubmitFixture(void*,unsigned eye,const void* image,const void* bounds,unsigned flags){
    ++submitCalls;Check(eye==1&&image==reinterpret_cast<void*>(17)&&bounds==reinterpret_cast<void*>(23)&&flags==41,"submission arguments changed");return -57;
}
static int WrappedSubmitFixture(void* self,unsigned eye,const void* image,const void* bounds,unsigned flags){
    using Fn=int(*)(void*,unsigned,const void*,const void*,unsigned);
    return reinterpret_cast<Fn>(submitHook.Original())(self,eye,image,bounds,flags);
}
static void SamplerTest(){
    std::array<uintptr_t,6> table{};table[5]=reinterpret_cast<uintptr_t>(&NativeSubmitFixture);
    struct Object{uintptr_t* table;} object{table.data()};
    Check(submitHook.Install(&object,reinterpret_cast<uintptr_t>(&WrappedSubmitFixture)),"install native submission observer");
    Check(submitHook.Install(&object,reinterpret_cast<uintptr_t>(&WrappedSubmitFixture)),"submission observer idempotent");
    using SubmitFn=int(*)(void*,unsigned,const void*,const void*,unsigned);
    Check(reinterpret_cast<SubmitFn>(table[5])(&object,1,reinterpret_cast<void*>(17),reinterpret_cast<void*>(23),41)==-57&&submitCalls==1,"submission result and exactly-once forwarding");
    table[5]=reinterpret_cast<uintptr_t>(&NativeSubmitFixture);
    Check(!submitHook.Install(&object,reinterpret_cast<uintptr_t>(&WrappedSubmitFixture))&&!submitHook.Restore(),"changed proxy is not overwritten");
    table[5]=reinterpret_cast<uintptr_t>(&WrappedSubmitFixture);Check(submitHook.Restore(),"restore owned observer");
    Check(table[5]==reinterpret_cast<uintptr_t>(&NativeSubmitFixture),"native proxy preserved");
#ifndef AFW_NATIVE_EXECUTION_HEADER
    afw_compact_trial::FinishedBoundary boundary;
    Check(boundary.Begin(true,UINT32_MAX),"completion boundary starts independently of frame parity");
    Check(boundary.Ready(UINT32_MAX,"ISCopyDynamicFetchDisabled",false,1)&&!boundary.Finished(),"readiness check does not consume completion");
    Check(!boundary.Finish(UINT32_MAX,"ISCopyDynamicFetchDisabled",true,1),"entry is not completion");
    Check(!boundary.Finish(UINT32_MAX,"ISCopy",false,1),"unrelated copy is not completion");
    Check(!boundary.Finish(UINT32_MAX,"ISCopyDynamicFetchDisabled",false,0),"UI producer must be observed");
    Check(!boundary.Finish(0,"ISCopyDynamicFetchDisabled",false,1,0),"wrong native frame rejected");
    Check(!boundary.Begin(true,0),"unclosed frame cannot be replaced");
    Check(boundary.Finish(UINT32_MAX,"ISCopyDynamicFetchDisabled",false,1,UINT32_MAX),"UI return completes same frame");
    Check(boundary.Control()==UINT32_MAX,"completion owns observed control counter");
    Check(!boundary.Finish(UINT32_MAX,"ISCopyDynamicFetchDisabled",false,1,0),"completion is idempotent");
    Check(boundary.Control()==UINT32_MAX,"duplicate completion cannot replace its identity");
    Check(boundary.Tail(false,false)&&boundary.Tail(false,true),"later readers remain allowed");
    Check(boundary.Commands()==1&&boundary.Operations()==1&&boundary.Writes()==0&&boundary.Close(),"tail confirms no final-image writers");
    Check(boundary.Begin(true,0)&&boundary.Finish(0,"ISCopyDynamicFetchDisabled",false,1,0),"native frame wrap supported");
    Check(boundary.Control()==0,"completion counter wrap retains exact observation");
    Check(!boundary.Tail(true,false)&&!boundary.Close(),"late draw invalidates boundary");
    boundary.Reset();Check(boundary.Begin(true,1)&&boundary.Finish(1,"ISCopyDynamicFetchDisabled",false,1),"reset removes invalid frame");
    Check(!boundary.Tail(true,true)&&!boundary.Close(),"late resource write invalidates boundary");
    boundary.Reset();Check(boundary.Begin(false,2)&&!boundary.Finish(2,"ISCopyDynamicFetchDisabled",false,1),"unrequested boundary stays inactive");
    using afw_native_execution::PhaseFromMenus;
    Check(PhaseFromMenus(false,false,false)==Phase::World,"native world phase has no AFW readiness dependency");
    Check(PhaseFromMenus(true,false,false)==Phase::MainMenu&&PhaseFromMenus(false,true,true)==Phase::Loading&&
          PhaseFromMenus(false,false,true)==Phase::Menu,"native UI lifecycle classifies each render phase");
    afw_native_execution::menuPhase.store(Phase::Menu,std::memory_order_release);
    std::atomic<bool> published=false;
    {std::thread worker([&]{published=afw_native_execution::menuPhase.load(std::memory_order_acquire)==Phase::Menu;});worker.join();}
    Check(published,"native phase publication reaches original render threads");
#endif
    afw_native_execution::Sampler s;
    const UINT base=UINT32_MAX-80;
    unsigned sampled=0;
    for(UINT age=0;age<1200;++age){
        const Frame f{base+age,0,Phase::World,false};
        const bool selected=s.Update(f);sampled+=selected;Check(s.Update(f)==selected,"same frame is idempotent");
    }
    Check(sampled==6,"bounded adjacent pairs across counter wrap");
    Check(s.Counts()[unsigned(Phase::World)]==6&&!s.Enough(),"independent phase budget");
    for(UINT age=0;age<138;++age)s.Update({age,0,Phase::Menu,false});
    Check(s.Enough()&&s.Counts()[unsigned(Phase::Menu)]==4,"world and menu capture criterion");
#ifndef AFW_NATIVE_EXECUTION_HEADER
    afw_native_execution::Sampler gated;Check(gated.PairsOnly(),"pair sampler");gated.RequireVisible();
    for(UINT f=0;f<1500;++f)Check(!gated.Update({f,0,Phase::World,false}),"waiting never consumes a blank frame budget");
    Check(gated.Counts()[3]==0,"no blank frame counted");gated.Visible(Phase::World);
    Check(gated.Update({1500,0,Phase::World,false})&&gated.Update({1501,0,Phase::World,false}),"late visible scene still supplies adjacent pair");
    Check(!gated.Update({1502,0,Phase::World,false})&&!gated.Enough(),"world quota bounded independently");
    Check(!gated.Update({1600,0,Phase::Menu,false}),"menu needs its own visible exports");gated.Visible(Phase::Menu);
    Check(!gated.Update({1601,0,Phase::World,false}),"completed world quota preserved");
    Check(!gated.Update({1616,0,Phase::Menu,false}),"phase reentry invalidates stale readiness");
    afw_native_execution::Sampler triggered;Check(triggered.PairsOnly()&&triggered.RequireMenuCycle(),"explicit menu trigger");
    triggered.RequireVisible();
    for(UINT f=0;f<3000;++f){
        const auto phase=f<50?Phase::MainMenu:f<100?Phase::Menu:f<150?Phase::Loading:Phase::World;
        Check(!triggered.Update({f,0,phase,false}),"time and nonblack load frames cannot arm capture");
        Check(!triggered.NeedsVisible(phase),"no synchronous image probe before deliberate trigger");
    }
    Check(!triggered.RequireMenuCycle(),"cannot change trigger policy after sampling begins");
    Check(!triggered.Update({3000,0,Phase::Menu,false})&&triggered.NeedsVisible(Phase::Menu),"world menu admits menu probe");
    triggered.Visible(Phase::Menu);
    Check(triggered.Update({3016,0,Phase::Menu,false})&&triggered.Update({3016,0,Phase::Menu,false})&&
          triggered.Update({3017,0,Phase::Menu,false}),"menu pair is idempotent");
    Check(!triggered.Update({3020,0,Phase::World,false})&&triggered.TriggerState()==3,"closing world menu releases world");
    Check(triggered.NeedsVisible(Phase::World),"world still needs its own post-menu image probe");
    Check(!triggered.Update({3036,0,Phase::World,false}),"trigger alone does not permit a black world");
    triggered.Visible(Phase::World);
    Check(triggered.Update({3037,0,Phase::World,false})&&triggered.Update({3038,0,Phase::World,false})&&
          triggered.Enough(),"same menu cycle completes both pairs");
    for(auto reset:{Phase::Unknown,Phase::MainMenu,Phase::Loading}){
        afw_native_execution::Sampler s;s.PairsOnly();s.RequireMenuCycle();s.RequireVisible();
        s.Update({UINT32_MAX-2,0,Phase::World,false});s.Update({UINT32_MAX-1,0,Phase::Menu,false});
        s.Visible(Phase::Menu);s.Update({UINT32_MAX,0,reset,false});s.Update({0,0,Phase::World,false});
        Check(s.TriggerState()==1&&!s.Admitted(Phase::World)&&!s.NeedsVisible(Phase::World),"load cancels stale trigger across frame wrap");
        s.Update({1,0,Phase::Menu,false});Check(s.NeedsVisible(Phase::Menu),"new cycle discards stale visible result");
    }
    afw_native_execution::Sampler sequence;
    Check(!sequence.PairsOnly(0)&&!sequence.PairsOnly(3)&&!sequence.PairsOnly(5),"unsupported sequence bounds rejected");
    Check(sequence.PairsOnly(4)&&sequence.RequireMenuCycle(),"four-frame history sequence configured");sequence.RequireVisible();
    sequence.Update({UINT32_MAX-100,0,Phase::World,false});sequence.Update({UINT32_MAX-80,0,Phase::Menu,false});
    sequence.Visible(Phase::Menu);
    Check(sequence.Update({UINT32_MAX-64,0,Phase::Menu,false})&&sequence.Update({UINT32_MAX-63,0,Phase::Menu,false}),"sequence retains two menu frames");
    sequence.Update({UINT32_MAX-40,0,Phase::World,false});
    for(UINT f=0;f<100;++f)Check(!sequence.Update({f,0,Phase::World,false}),"sequence waits for actual visible output");
    sequence.Visible(Phase::World);
    for(UINT f=100;f<104;++f){Check(sequence.Update({f,0,Phase::World,false})&&sequence.Update({f,0,Phase::World,false}),"four adjacent idempotent samples");
        Check(sequence.Enough()==(f==103),"both quotas required before completion");}
    Check(!sequence.Update({104,0,Phase::World,false})&&sequence.Counts()[3]==4&&sequence.Counts()[4]==2,"sequence terminates at bounded quota");
    Check(!sequence.PairsOnly(2),"active sequence cannot be reconfigured");
    afw_native_execution::Sampler menuSequence;
    Check(!menuSequence.PairsOnly(2,0)&&!menuSequence.PairsOnly(2,3)&&!menuSequence.PairsOnly(2,5),"invalid menu sequence rejected");
    Check(menuSequence.PairsOnly(2,4)&&menuSequence.RequireMenuCycle(),"four menu frames configured independently");
    Check(menuSequence.WorldQuota()==2&&menuSequence.MenuQuota()==4&&menuSequence.MaximumQuota()==4,"menu quota owns its budget");
    menuSequence.RequireVisible();
    menuSequence.Update({UINT32_MAX-20,0,Phase::World,false});menuSequence.Update({UINT32_MAX-19,0,Phase::Menu,false});
    for(UINT i=0;i<20;++i)Check(!menuSequence.Update({UINT32_MAX-18+i,0,Phase::Menu,false}),"menu waits for visible data across frame wrap");
    menuSequence.Visible(Phase::Menu);
    for(UINT i=2;i<6;++i)Check(menuSequence.Update({i,0,Phase::Menu,false})&&menuSequence.Update({i,0,Phase::Menu,false}),"menu supplies four adjacent frames once");
    Check(!menuSequence.Enough()&&!menuSequence.Update({6,0,Phase::Menu,false}),"menu quota cannot consume world quota");
    menuSequence.Update({10,0,Phase::World,false});menuSequence.Visible(Phase::World);
    Check(menuSequence.Update({26,0,Phase::World,false})&&menuSequence.Update({27,0,Phase::World,false})&&menuSequence.Enough(),"menu cycle finishes with exactly two world frames");
    Check(menuSequence.Counts()[3]==2&&menuSequence.Counts()[4]==4,"menu capture stays within six-frame budget");
    afw_compact_trial::ProducerContinuation live;
    Check(!live.Configure(31)&&!live.Configure(33)&&live.Configure(32),"bounded producer continuation policy");
    Check(live.Pending()&&!live.Begin(7,3)&&!live.End(7),"continuation requires a completed capture anchor");
    Check(live.Arm(UINT32_MAX-8)&&!live.Arm(0)&&!live.Configure(0),"capture anchor cannot be replaced");
    Check(!live.Begin(UINT32_MAX-6,3)&&!live.Begin(UINT32_MAX-7,4),"continuation rejects gaps and menu transitions");
    for(UINT i=0;i<32;++i){const UINT frame=UINT32_MAX-7+i;
        Check(live.Begin(frame,3)&&!live.Begin(frame,3),"each producer frame starts once across wrap");
        Check(!live.End(frame+1)&&live.End(frame)&&!live.End(frame),"only matching completion advances continuation");
        Check(live.Completed()==i+1&&live.Pending()==(i!=31),"continuation has exact finite completion");
    }
    Check(!live.Begin(25,3),"completed continuation cannot grow or restart");
    afw_compact_trial::ProducerContinuation disabled;
    Check(disabled.Configure(0)&&!disabled.Pending()&&!disabled.Arm(7)&&!disabled.Begin(8,3),"legacy capture has no continuation");
#endif
}
static void StartupWindowTest(){
    afw_native_execution::BytecodeWindow window(64,8);
    const std::array<uint8_t,8> bytes{};
    for(unsigned i=0;i<8193;++i){
        Check(window.Remember(std::to_string(i),bytes),"startup creations never exhaust issued-work budget");
        Check(window.ResidentBytes()<=64&&window.Entries()<=8,"startup memory stays bounded");
    }
    Check(window.Evictions()==8185&&!window.Find("0")&&window.Find("8192"),"unused startup code is evictable");
    Check(window.Find("8185")!=nullptr,"touch oldest");
    Check(window.Remember("8193",bytes)&&window.Find("8185")&&!window.Find("8186"),"recently bound code survives LRU churn");
    const std::array<uint8_t,65> tooLarge{};
    Check(!window.Remember("oversize",tooLarge)&&window.ResidentBytes()==64,"oversize new code cannot defeat memory bound");
}
static void DebugClean(ID3D11InfoQueue* queue){
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&size),"debug message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D debug warning");}
    }
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage: hardware|warp scratchGameDirectory resultJSON");SamplerTest();StartupWindowTest();
    const bool warp=std::string(argv[1])=="warp";Check(warp||std::string(argv[1])=="hardware","device");
    const std::filesystem::path root=std::filesystem::absolute(argv[2]);Check(!std::filesystem::exists(root),"fresh scratch directory required");
    std::filesystem::create_directories(root);std::ofstream(root/afw_native_execution::Request)<<"test\n";
    auto csCode=Code("cbuffer K:register(b2){float4 v;} Texture2D<float4> input:register(t1); RWTexture2D<float4> output:register(u0);"
        "[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){uint w,h;output.GetDimensions(w,h);if(p.x<w&&p.y<h)output[p.xy]+=input.Load(int3(p.xy,0))+v;}","cs_5_0");
    auto vsCode=Code("float4 main(uint id:SV_VertexID):SV_Position{return float4(id==1?3:-1,id==2?3:-1,0,1);}","vs_5_0");
    auto psCode=Code("cbuffer P:register(b1){float4 v;} Texture2D<float4> input:register(t1);float4 main(float4 p:SV_Position):SV_Target{return v+input.Load(int3(p.xy,0));}","ps_5_0");
    const auto archivedCS=root/"archived-native-compute.dxbc";
    {std::ofstream out(archivedCS,std::ios::binary);out.write(static_cast<const char*>(csCode->GetBufferPointer()),csCode->GetBufferSize());}
    std::ofstream(root/"NativePipelineCapture.known.json")<<JSON({{"schema",2},
        {"knownPrograms",{{Hash(csCode.Get()),{{"path","known_compute"}}}}},
        {"bytecodeFiles",{{Hash(csCode.Get()),archivedCS.string()}}}}).dump();
    Check(fixture.Initialize(root),"capture initialization");
    Ptr<ID3D11Device> device;Ptr<ID3D11DeviceContext> context;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&device,&level,&context),"device");
    Ptr<ID3D11DeviceContext1> c1;HR(context.As(&c1),"constant range context");
    Ptr<ID3D11InfoQueue> queue;HR(device.As(&queue),"debug queue");
    // Actual unused native creations churn the deliberately tiny pending window.
    // They must emit neither shader metadata nor unknown-code artifacts.
    for(unsigned i=0;i<32;++i){
        const auto source="RWTexture2D<float4> o:register(u0);[numthreads(1,1,1)]void main(uint3 p:SV_DispatchThreadID){o[p.xy]="+std::to_string(i)+".0;}";
        auto code=Code(source.c_str(),"cs_5_0");Ptr<ID3D11ComputeShader> unused;
        HR(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&unused),"unused startup shader");
        fixture.Shader(unused.Get(),code->GetBufferPointer(),code->GetBufferSize(),2);
#ifndef AFW_NATIVE_EXECUTION_HEADER
        Check(fixture.Requested()&&!fixture.Active(),"startup creation retention does not publish incomplete observers");
#else
        Check(fixture.Active(),"unused shader churn cannot stop execution capture");
#endif
    }
    Ptr<ID3D11ComputeShader> cs;Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    HR(device->CreateComputeShader(csCode->GetBufferPointer(),csCode->GetBufferSize(),nullptr,&cs),"CS");
    HR(device->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"VS");
    HR(device->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"PS");
    fixture.Shader(cs.Get(),csCode->GetBufferPointer(),csCode->GetBufferSize(),2);
    fixture.Shader(vs.Get(),vsCode->GetBufferPointer(),vsCode->GetBufferSize(),0);
    fixture.Shader(ps.Get(),psCode->GetBufferPointer(),psCode->GetBufferSize(),1);
    Check(fixture.Attach(context.Get()),"capture attach");
    Check(afw_probe::ComputeReadObserver::AttachProfiler(context.Get(),ComputeBefore,ComputeAfter),"shared compute observer");
    Check(afw_probe::DrawObserver::Attach(context.Get(),DrawAfter),"shared draw observer");afw_probe::DrawObserver::SetBeforeCallback(DrawBefore);
    auto out=Tex(device.Get(),35,27,2),input=Tex(device.Get(),17,13,1);
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=1024;bd.Usage=D3D11_USAGE_DEFAULT;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    std::array<float,256> values{};values[64]=.1f;values[65]=.2f;values[66]=.3f;values[67]=1;
    D3D11_SUBRESOURCE_DATA initial{values.data()};Ptr<ID3D11Buffer> cb;HR(device->CreateBuffer(&bd,&initial,&cb),"ranged constants");
#ifndef AFW_NATIVE_EXECUTION_HEADER
    fixture.InitialBuffer(cb.Get(),&initial); // Retain startup data before activation.
#endif
    bd={};bd.ByteWidth=12;bd.Usage=D3D11_USAGE_DEFAULT;bd.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
    std::array<UINT,3> groups{3,2,1};initial.pSysMem=groups.data();Ptr<ID3D11Buffer> args;HR(device->CreateBuffer(&bd,&initial,&args),"dispatch arguments");
    D3D11_RENDER_TARGET_VIEW_DESC rv{};rv.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;rv.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;rv.Texture2D.MipSlice=1;
    Ptr<ID3D11RenderTargetView> rtv;HR(device->CreateRenderTargetView(out.texture.Get(),&rv,&rtv),"mip RTV");
    D3D11_BLEND_DESC blend{};auto& b=blend.RenderTarget[0];b.BlendEnable=true;b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;
    b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_ONE;b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    Ptr<ID3D11BlendState> bs;HR(device->CreateBlendState(&blend,&bs),"additive draw detects duplicate issuance");
    D3D11_RASTERIZER_DESC rasterizer{};rasterizer.FillMode=D3D11_FILL_SOLID;rasterizer.CullMode=D3D11_CULL_NONE;rasterizer.DepthClipEnable=true;
    Ptr<ID3D11RasterizerState> rs;HR(device->CreateRasterizerState(&rasterizer,&rs),"full screen raster");
    const float zero[4]{};UINT first=16,count=16;
    auto run=[&](bool observed,bool raster,bool indirect){
        record=observed;context->ClearState();context->ClearUnorderedAccessViewFloat(input.uavs[0].Get(),zero);
        context->ClearUnorderedAccessViewFloat(out.uavs[1].Get(),zero);
        auto source=input.srv.Get();auto buffer=cb.Get();
        if(raster){
            context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);
            context->PSSetShaderResources(1,1,&source);c1->PSSetConstantBuffers1(1,1,&buffer,&first,&count);
            auto target=rtv.Get();context->OMSetRenderTargets(1,&target,nullptr);context->OMSetBlendState(bs.Get(),nullptr,UINT_MAX);
            context->RSSetState(rs.Get());
            D3D11_VIEWPORT viewport{0,0,17,13,0,1};D3D11_RECT rect{0,0,17,13};context->RSSetViewports(1,&viewport);context->RSSetScissorRects(1,&rect);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            Check(afw_probe::DrawObserver::Attach(context.Get(),DrawAfter),"learn bound draw entry");context->Draw(3,0);
            Ptr<ID3D11PixelShader> bound;context->PSGetShader(&bound,nullptr,nullptr);Check(bound==ps,"capture preserves bound shader");
            UINT actualFirst=0,actualCount=0;Ptr<ID3D11Buffer> actual;c1->PSGetConstantBuffers1(1,1,&actual,&actualFirst,&actualCount);
            Check(actual==cb&&actualFirst==16&&actualCount==16,"capture preserves bound CB range");
        }else{
            context->CSSetShader(cs.Get(),nullptr,0);context->CSSetShaderResources(1,1,&source);c1->CSSetConstantBuffers1(2,1,&buffer,&first,&count);
            auto target=out.uavs[1].Get();context->CSSetUnorderedAccessViews(0,1,&target,nullptr);
            if(indirect)context->DispatchIndirect(args.Get(),0);else context->Dispatch(3,2,1);
        }
        return Readback(device.Get(),context.Get(),out,1);
    };
#ifndef AFW_NATIVE_EXECUTION_HEADER
    Check(!fixture.Active(),"attaching context alone cannot activate observer refresh");
    startupRefresh=true;
    const auto startupImage=run(true,true,false);
    for(const auto& pixel:startupImage)Near(pixel.x,.1f,"early native draw forwards unchanged before diagnostic activation");
    startupRefresh=false;
    Check(!fixture.Active(),"early draw cannot publish or reject incomplete observer set");
#endif
    Activate(fixture,context.Get());
    // Establish the phase entry on an unsampled original command.
    run(true,false,false);frame.engine=16;frame.control=116;
    size_t pixels=0;
    for(bool raster:{false,true})for(bool indirect:{false,true}){
        if(raster&&indirect)continue;
        const auto native=run(false,raster,indirect),captured=run(true,raster,indirect);
        Check(native.size()==17*13&&captured.size()==native.size(),"actual mip extent");
        for(size_t i=0;i<native.size();++i){Near(native[i].x,.1f,"native output once");Near(native[i].y,.2f,"native output once");
            Near(captured[i].x,native[i].x,"capture leaves original pixels intact");Near(captured[i].y,native[i].y,"capture leaves original pixels intact");++pixels;}
    }
    auto savedPS=ps;Ptr<ID3D11PixelShader> unseenPS;
    HR(device->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&unseenPS),"shader created before observation");
    ps=unseenPS;const auto unknown=run(true,true,false);ps=savedPS;
    for(const auto& pixel:unknown)Near(pixel.x,.1f,"unknown shader still renders natively");
    Check(beforeCompute==afterCompute&&beforeDraw==afterDraw,"balanced original forwarding");
    fixture.Health(afw_probe::ComputeReadObserver::ProfilerActiveFor(context.Get(),ComputeBefore,ComputeAfter),
        afw_probe::DrawObserver::FailureCount()==0,{{"test",true}});
    fixture.Finish();context->ClearState();context->Flush();DebugClean(queue.Get());
    std::ifstream file(fixture.Directory()/"execution.jsonl");std::vector<JSON> rows;std::string line;while(std::getline(file,line))rows.push_back(JSON::parse(line));
    rows=CommandStates(rows);
    unsigned shaders=0,commands=0;bool ranges=false,mip=false,direct=false,indirect=false,raster=false;
    for(const auto& row:rows){
        if(row["event"]=="shader")++shaders;
        if(row["event"]=="command"){++commands;direct|=row["kind"]=="Dispatch";indirect|=row["kind"]=="DispatchIndirect";raster|=row["kind"].is_number();}
        if(row["event"]=="state")for(const char* stage:{"cs","ps"})if(row.contains(stage)&&row[stage].contains("bindings"))
            for(const auto& binding:row[stage]["bindings"]){
                ranges|=binding.value("firstConstant",0)==16&&binding.value("constantCount",0)==16;
                if(binding.contains("view")&&!binding["view"].is_null()&&binding["type"]==D3D_SIT_UAV_RWTYPED)
                    mip|=binding["view"]["descriptor"][2]==1;
            }
    }
    Check(shaders==3&&commands==4&&ranges&&mip&&direct&&indirect&&raster,"complete bounded metadata and indirect ownership");
    Check(rows.back()["event"]=="summary"&&rows.back()["failed"]==false,"valid capture summary");
    Check(rows.back()["unknownBoundStages"]==1,"unobserved creation stays explicitly unknown");
    Check(rows.back()["shaderCreations"]==35&&rows.back()["programs"]==3&&
        rows.back()["archivedCodeLoads"]==1&&rows.back()["pendingCodeEvictions"].get<unsigned>()>=31&&
        rows.back()["unavailableBoundMetadata"]==0,"only issued shaders consume metadata; archived code survives startup churn");
    unsigned newCodeFiles=0;for(const auto& path:std::filesystem::directory_iterator(fixture.Directory()/"unknown-dxbc"))
        if(path.is_regular_file())++newCodeFiles;
    Check(newCodeFiles==2,"only bound unknown VS/PS bytecode is saved");
#ifndef AFW_NATIVE_EXECUTION_HEADER
    Check(rows.back()["commandAttempts"]==5,"pre-activation work does not spend sampling or command budgets");
    bool initialRetained=false;
    for(const auto& row:rows)if(row["event"]=="state")for(const char* stage:{"ps","cs"})
        if(row.contains(stage)&&row[stage].contains("bindings"))for(const auto& binding:row[stage]["bindings"])
            if(binding.contains("cpuContents")&&binding["cpuContents"].is_object())
                initialRetained|=binding["cpuContents"].value("available",false)&&
                    binding["cpuContents"]["provenance"].value("source","")=="CreateBuffer";
    Check(initialRetained,"initial constant uploads retained while observers are pending");
    for(unsigned failure=0;failure<3;++failure){
        const auto failedRoot=root/("failed-install-"+std::to_string(failure));std::filesystem::create_directories(failedRoot);
        std::ofstream(failedRoot/afw_native_execution::Request)<<"test\n";
        afw_native_execution::Capture failed;Check(failed.Initialize(failedRoot),"failed-install initialization");
        if(failure)Check(failed.Attach(context.Get()),"failed-install context");
        Check(!failed.Start(failure!=1,true,{{"resources",failure!=2}})&&!failed.Active(),
            "missing context, compute observer or resource observer cannot activate capture");
        Check(!failed.Start(true,true,{{"resources",true}}),"failed evidence cannot reactivate");
    }
#endif

    // Missing/changed archived code is explicitly incomplete evidence, never a
    // shader substitution, early render return, or assertion about readiness.
    const auto missingRoot=root/"missing-code";std::filesystem::create_directories(missingRoot);
    std::ofstream(missingRoot/afw_native_execution::Request)<<"test\n";
    const auto wrongCode=missingRoot/"changed-archive.dxbc";
    {std::ofstream out(wrongCode,std::ios::binary);out.write(static_cast<const char*>(vsCode->GetBufferPointer()),vsCode->GetBufferSize());}
    std::ofstream(missingRoot/"NativePipelineCapture.known.json")<<JSON({{"schema",2},{"knownPrograms",JSON::object()},
        {"bytecodeFiles",{{Hash(csCode.Get()),wrongCode.string()}}}}).dump();
    afw_native_execution::Capture missing(0,0);
    Check(missing.Initialize(missingRoot)&&missing.Attach(context.Get()),"missing code fixture");
    Activate(missing,context.Get());
    missing.Shader(cs.Get(),csCode->GetBufferPointer(),csCode->GetBufferSize(),2);
    context->CSSetShader(cs.Get(),nullptr,0);
    missing.Dispatch(context.Get(),{0,0,Phase::World,false},false,3,2,1);
    missing.Dispatch(context.Get(),{16,0,Phase::World,false},false,3,2,1);missing.Finish();
    Ptr<ID3D11ComputeShader> unchangedCS;context->CSGetShader(&unchangedCS,nullptr,nullptr);
    Check(unchangedCS==cs,"missing metadata leaves original shader bound");
    const auto stillNative=run(false,false,false);
    for(const auto& pixel:stillNative)Near(pixel.x,.1f,"missing metadata preserves native shader output");
    {std::ifstream input(missing.Directory()/"execution.jsonl");std::string line;bool explicitMissing=false;JSON summary;
     while(std::getline(input,line)){const auto row=JSON::parse(line);
         if(row["event"]=="state")explicitMissing=row["cs"].value("metadataUnavailable",false)&&row["cs"]["sha256"]==Hash(csCode.Get());
         if(row["event"]=="summary")summary=row;}
     Check(explicitMissing&&summary["unavailableBoundMetadata"]==1&&summary["archivedCodeRejected"]==1&&
           summary["commands"]==1&&summary["programs"]==0,"changed archive cannot masquerade as matching native shader");}
    const auto rejectedRoot=root/"rejected-policy";std::filesystem::create_directories(rejectedRoot);
    std::ofstream(rejectedRoot/afw_native_execution::Request)<<"test\n";
    afw_native_execution::Capture rejected;Check(rejected.Initialize(rejectedRoot)&&rejected.Attach(context.Get()),"rejection fixture");
    Activate(rejected,context.Get());
    rejected.Dispatch(context.Get(),{0,0,Phase::World,true},false,3,2,1);
    Check(!rejected.Active(),"mixed reduction policy cannot produce native coverage evidence");
    for(const auto& pixel:run(false,false,false))Near(pixel.x,.1f,"capture rejection preserves native execution");

    // Reproduce a loading-thread -> gameplay-thread -> menu-thread lifecycle.
    // Only one thread accesses the immediate context at a time (join between
    // phases). A first-caller affinity guard wrongly loses every world sample.
    const auto handoffRoot=root/"thread-handoff";std::filesystem::create_directories(handoffRoot);
    std::ofstream(handoffRoot/afw_native_execution::Request)<<"test\n";
    afw_native_execution::Capture handoff;Check(handoff.Initialize(handoffRoot)&&handoff.Attach(context.Get()),"handoff capture");
    Activate(handoff,context.Get());
    handoff.Shader(cs.Get(),csCode->GetBufferPointer(),csCode->GetBufferSize(),2);
    activeFixture=&handoff;unsigned handoffPixels=0;std::exception_ptr failure;
    auto phaseRun=[&](Phase phase,UINT entry,std::initializer_list<UINT> ages){
        for(UINT age:ages){frame={entry+age,entry+age,phase,false};const auto image=run(true,false,false);
            for(const auto& pixel:image){Near(pixel.x,.1f,"render-thread handoff preserves original output");++handoffPixels;}}
    };
    {std::thread loading([&]{try{phaseRun(Phase::Loading,0,{0,16,17});}catch(...){failure=std::current_exception();}});loading.join();}
    if(failure)std::rethrow_exception(failure);
    phaseRun(Phase::World,100,{0,16,17,256,257,1024,1025});
    {std::thread menu([&]{try{phaseRun(Phase::Menu,1200,{0,16,17,136,137,138});}catch(...){failure=std::current_exception();}});menu.join();}
    if(failure)std::rethrow_exception(failure);
    handoff.Finish();activeFixture=&fixture;
    JSON handoffSummary;std::set<DWORD> handoffThreads;
    {std::ifstream input(handoff.Directory()/"execution.jsonl");std::string line;
     while(std::getline(input,line)){const auto row=JSON::parse(line);
         if(row["event"]=="frame_begin")handoffThreads.insert(row["thread"].get<DWORD>());
         if(row["event"]=="summary")handoffSummary=row;}}
    Check(handoffSummary["phaseFrames"][3]==6&&handoffSummary["phaseFrames"][4]==4,
          "loading/main-thread handoff must retain all gameplay and menu samples");
    Check(handoffSummary["reason"]=="complete"&&!handoffSummary["failed"].get<bool>()&&handoffThreads.size()>=2,
          "changing original render threads complete native capture automatically");
    Check(beforeCompute==afterCompute&&beforeDraw==afterDraw,"handoff still forwards each original once");
#ifndef AFW_NATIVE_EXECUTION_HEADER
    // Exercise the on-disk trigger configuration through the actual capture,
    // not just its sampler. Native draws continue while capture is waiting.
    const auto triggerRoot=root/"menu-trigger";std::filesystem::create_directories(triggerRoot);
    std::ofstream(triggerRoot/afw_native_execution::Request,std::ios::binary)<<"test\r\nworld-menu-cycle-v1\r\n";
    afw_native_execution::Capture trigger;Check(trigger.Initialize(triggerRoot)&&trigger.Attach(context.Get()),"trigger request accepted");
    Activate(trigger,context.Get());trigger.Shader(cs.Get(),csCode->GetBufferPointer(),csCode->GetBufferSize(),2);
    activeFixture=&trigger;
    phaseRun(Phase::World,0,{0,16,17,256,257,1024,1025});
    phaseRun(Phase::Menu,1100,{0,16,17,136,137});
    phaseRun(Phase::World,1400,{0,16,17,256,257,1024,1025,1026});
    trigger.Finish();activeFixture=&fixture;
    bool triggerHeader=false,released=false;unsigned triggerCommands=0;
    {std::ifstream input(trigger.Directory()/"execution.jsonl");std::string line;
     while(std::getline(input,line)){const auto row=JSON::parse(line);
         if(row["event"]=="header")triggerHeader=row["captureTrigger"]=="world-menu-cycle-v1";
         if(row["event"]=="capture_trigger"&&row["state"]==3)released=true;
         if(row["event"]=="command"){Check(row["frame"].get<UINT>()>=1100,"no capture commands during initial fade");++triggerCommands;}
     }}
    Check(triggerHeader&&released&&triggerCommands==10,"trigger records four menu and six post-menu world commands");
#endif
    context->ClearState();context->Flush();DebugClean(queue.Get());
    JSON result={{"passed",true},{"device",warp?"warp":"hardware"},{"pixelsUnchanged",pixels},{"commands",commands},
        {"constantRangesPreserved",ranges},{"mipOutputRecorded",mip},{"directAndIndirectObserved",direct&&indirect},
        {"unknownCreationExplicit",true},{"nonNativePolicyRejectedWithoutChangingPixels",true},
        {"startupCreations",35},{"startupWindowUniqueCodes",8193},{"startupBudgetBounded",true},
        {"unusedCreationsNotRecorded",true},{"archivedCodeVerifiedWhenBound",true},{"missingCodeExplicit",true},
        {"renderThreadHandoffPreserved",true},{"handoffPixelsUnchanged",handoffPixels},
        {"nativePhaseIndependentOfAFWReadiness",true},
#ifndef AFW_NATIVE_EXECUTION_HEADER
        {"observerActivationRaceCovered",true},{"startupConstantUploadsRetained",initialRetained},{"terminalCompletionStateTested",true},{"nativeSubmitForwardingTested",true},
        {"menuCycleTriggerTested",true},{"noImageProbeBeforeTrigger",true},
        {"producerContinuationScheduleTested",true},
        {"earlyDrawPixelsUnchanged",startupImage.size()},{"failedInstallRejected",3},
#endif
        {"handoffWorldFrames",handoffSummary["phaseFrames"][3]},{"handoffMenuFrames",handoffSummary["phaseFrames"][4]},
        {"balancedComputeCallbacks",beforeCompute},{"balancedDrawCallbacks",beforeDraw},{"debugWarnings",0},
        {"capture",fixture.Directory().string()},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<result.dump(2)<<'\n';std::cout<<result.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<"Native execution capture: "<<e.what()<<'\n';return 1;}
