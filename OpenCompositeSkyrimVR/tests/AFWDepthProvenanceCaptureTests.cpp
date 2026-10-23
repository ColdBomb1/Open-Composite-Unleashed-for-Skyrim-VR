#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <iostream>
#include <thread>
#include <iterator>
#include <iomanip>
#include "../OpenOVR/Compositor/AFWDepthProvenanceCapture.h"

using Microsoft::WRL::ComPtr;
using afw_depth_provenance::Capture;
namespace {
unsigned checks=0;
uint64_t fakeTime=0;
uint64_t Now() noexcept {return fakeTime;}
void Check(bool v,const char* why) {++checks;if(!v)throw std::runtime_error(why);}
void HR(HRESULT hr) {if(FAILED(hr))throw std::runtime_error("D3D failure "+std::to_string(uint32_t(hr)));}
std::string ReadText(const std::filesystem::path& p) {
    std::ifstream f(p,std::ios::binary);Check(bool(f),"text file missing");
    return {std::istreambuf_iterator<char>(f),{}};
}
std::vector<uint8_t> ReadBytes(const std::filesystem::path& p) {
    std::ifstream f(p,std::ios::binary);Check(bool(f),"binary file missing");
    return {std::istreambuf_iterator<char>(f),{}};
}
void Contains(const std::string& s,const std::string& part) {Check(s.find(part)!=std::string::npos,("missing field "+part).c_str());}
uint64_t Number(const std::string& s,const std::string& key) {
    const auto p=s.find(key+"=");Check(p!=std::string::npos,"numeric field missing");return std::stoull(s.substr(p+key.size()+1));
}
std::filesystem::path Fixture(const std::filesystem::path& root,const char* name,bool marker=true) {
    auto p=root/name;std::filesystem::create_directories(p);
    if(marker){std::ofstream o(p/"NativeDepthProvenance.request");o<<"passive test request\n";Check(bool(o),"marker write");}
    return p;
}
ComPtr<ID3DBlob> Compile(const char* source,const char* entry,const char* profile) {
    ComPtr<ID3DBlob> b,e;const auto hr=D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,entry,profile,D3DCOMPILE_ENABLE_STRICTNESS,0,&b,&e);
    if(FAILED(hr)&&e)std::cerr<<static_cast<const char*>(e->GetBufferPointer());HR(hr);return b;
}
struct GPU {
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;ComPtr<ID3D11InfoQueue> queue;
    ComPtr<ID3D11Texture2D> main,other,depth,color;ComPtr<ID3D11DepthStencilView> ds,otherDS;
    ComPtr<ID3D11RenderTargetView> rt;ComPtr<ID3D11Buffer> cb;
    ComPtr<ID3D11DepthStencilState> write,noWrite;ComPtr<ID3D11RasterizerState> effective,original;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    std::vector<float> constants=std::vector<float>(16384,0.f),z=std::vector<float>(600*400);
    std::array<D3D11_VIEWPORT,2> vp{{{0,0,300,400,.125f,.987654328f},{300,0,300,400,.25f,.875f}}};
    std::array<D3D11_RECT,2> sc{{{0,0,300,400},{300,1,599,399}}};
    explicit GPU(bool hardware,bool debug) {
        HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,debug?D3D11_CREATE_DEVICE_DEBUG:0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
        if(debug)HR(d.As(&queue));
        D3D11_TEXTURE2D_DESC t{};t.Width=600;t.Height=400;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
        t.Format=DXGI_FORMAT_D32_FLOAT;t.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        HR(d->CreateTexture2D(&t,nullptr,&main));HR(d->CreateDepthStencilView(main.Get(),nullptr,&ds));
        HR(d->CreateTexture2D(&t,nullptr,&other));HR(d->CreateDepthStencilView(other.Get(),nullptr,&otherDS));
        t.Format=DXGI_FORMAT_R8G8B8A8_UNORM;t.BindFlags=D3D11_BIND_RENDER_TARGET;
        HR(d->CreateTexture2D(&t,nullptr,&color));HR(d->CreateRenderTargetView(color.Get(),nullptr,&rt));
        for(unsigned y=0;y<400;++y)for(unsigned x=0;x<600;++x)z[y*600+x]=float(y*1000+x);
        t.Format=DXGI_FORMAT_R32_FLOAT;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{z.data(),600*4,0};HR(d->CreateTexture2D(&t,&init,&depth));
        D3D11_BUFFER_DESC b{};b.ByteWidth=65536;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;b.Usage=D3D11_USAGE_DEFAULT;
        HR(d->CreateBuffer(&b,nullptr,&cb));
        D3D11_DEPTH_STENCIL_DESC state{};state.DepthEnable=TRUE;state.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;state.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        HR(d->CreateDepthStencilState(&state,&write));state.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;state.DepthFunc=D3D11_COMPARISON_EQUAL;HR(d->CreateDepthStencilState(&state,&noWrite));
        D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;r.DepthClipEnable=TRUE;
        r.DepthBias=3;r.DepthBiasClamp=.25f;r.SlopeScaledDepthBias=.5f;HR(d->CreateRasterizerState(&r,&original));
        r.ScissorEnable=TRUE;r.DepthBias=7;r.DepthBiasClamp=.75f;r.SlopeScaledDepthBias=1.5f;HR(d->CreateRasterizerState(&r,&effective));
        const char* shader=R"(
cbuffer Frame:register(b12) { float4 data[4096]; };
float4 VS(uint v:SV_VertexID):SV_Position {float2 p[3]={float2(-.5,-.5),float2(.5,-.5),float2(0,.5)};return float4(p[v],data[0].x,1);}
float4 PS():SV_Target {return float4(1,.25,.5,1);}
)";
        auto vb=Compile(shader,"VS","vs_5_0"),pb=Compile(shader,"PS","ps_5_0");
        HR(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs));HR(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps));
        Reset();
    }
    void Reset() {
        c->SetPredication(nullptr,FALSE);auto* r=rt.Get();c->OMSetRenderTargets(1,&r,ds.Get());c->OMSetDepthStencilState(write.Get(),37);
        c->RSSetState(effective.Get());c->RSSetViewports(UINT(vp.size()),vp.data());c->RSSetScissorRects(UINT(sc.size()),sc.data());
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);auto* b=cb.Get();c->VSSetConstantBuffers(12,1,&b);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);Update(.5f);
    }
    void Update(float value) {constants[0]=.5f;constants[66]=value;constants[70]=value+1;constants.back()=value+2;c->UpdateSubresource(cb.Get(),0,nullptr,constants.data(),0,0);}
    void Preserved() {
        ComPtr<ID3D11RasterizerState> r;c->RSGetState(&r);Check(r.Get()==effective.Get(),"raster mutated");
        std::array<D3D11_VIEWPORT,16> v{};UINT n=16;c->RSGetViewports(&n,v.data());Check(n==2&&!memcmp(v.data(),vp.data(),sizeof(vp)),"viewport/depth mapping mutated");
        std::array<D3D11_RECT,16> s{};n=16;c->RSGetScissorRects(&n,s.data());Check(n==2&&!memcmp(s.data(),sc.data(),sizeof(sc)),"scissors mutated");
        ComPtr<ID3D11DepthStencilState> st;UINT ref{};c->OMGetDepthStencilState(&st,&ref);Check(st.Get()==write.Get()&&ref==37,"depth state mutated");
        ComPtr<ID3D11DepthStencilView> dv;ComPtr<ID3D11RenderTargetView> rv;c->OMGetRenderTargets(1,&rv,&dv);Check(dv.Get()==ds.Get()&&rv.Get()==rt.Get(),"targets mutated");
        ComPtr<ID3D11Buffer> b;c->VSGetConstantBuffers(12,1,&b);Check(b.Get()==cb.Get(),"VS b12 mutated");
        ComPtr<ID3D11VertexShader> sv;ComPtr<ID3D11PixelShader> sp;c->VSGetShader(&sv,nullptr,nullptr);c->PSGetShader(&sp,nullptr,nullptr);
        Check(sv.Get()==vs.Get()&&sp.Get()==ps.Get(),"shader mutated");
        ComPtr<ID3D11Predicate> p;BOOL val{};c->GetPredication(&p,&val);Check(!p,"predication mutated");
    }
    void DebugClean() {
        if(!queue)return;
        for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size{};HR(queue->GetMessage(i,nullptr,&size));std::vector<uint8_t> b(size);auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());HR(queue->GetMessage(i,m,&size));
            if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(std::string("D3D debug: ")+m->pDescription);}
        Check(true,"debug layer clean");queue->ClearStoredMessages();
    }
};
unsigned Pump(Capture& cap,GPU& g,unsigned wanted,bool finished=false) {
    // The real application submits its own GPU work. The harness flushes only
    // here, outside Capture; Capture itself never flushes or waits on the GPU.
    g.c->Flush();unsigned polls=0;const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    while((cap.Completed()<wanted || (finished&&cap.NeedsControl())) && std::chrono::steady_clock::now()<deadline) {
        cap.Poll(g.c.Get());++polls;std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if(!cap.Failure().empty()&&!cap.Busy())break;
    }
    Check(cap.Completed()==wanted,"readback/write completion count");
    if(finished)Check(!cap.NeedsControl()&&!cap.Busy(),"completed capture retained control work");
    return polls;
}
void Start(Capture& cap,GPU& g,const std::filesystem::path& root,uint64_t epoch=0) {
    fakeTime=epoch;cap.BeginFrame(g.c.Get(),true,1,0,g.main.Get(),root);
    Check(!cap.Active()&&cap.Selected()==0,"warmup selected early");
    fakeTime=epoch+10000;cap.BeginFrame(g.c.Get(),true,2,0,g.main.Get(),root);
    Check(cap.Active()&&cap.Selected()==1,"first eligible sample not selected");
}
void FinalBoth(Capture& cap,GPU& g) {
    cap.FinalDepth(g.c.Get(),0,g.depth.Get(),"rss_eye=0\nprojection_m22=1.00003672\nprojection_m32=-13.00048\n");
    cap.FinalDepth(g.c.Get(),1,g.depth.Get(),"rss_eye=1\nprojection_m22=1.00003672\nprojection_m32=-13.00048\n");
}
void Close(Capture& cap,GPU& g,const std::filesystem::path& root,unsigned seq=3,unsigned eye=1) {
    cap.BeginFrame(g.c.Get(),true,seq,eye,g.main.Get(),root);Check(!cap.Active(),"next frame did not close capture");
}
std::filesystem::path Sample(const Capture& c,unsigned sample) {return c.Directory()/("sample-"+std::to_string(sample)+"-world-eye-"+std::to_string(sample));}
void VerifyCB(const std::filesystem::path& path,float value) {
    const auto b=ReadBytes(path);Check(b.size()==65536,"full constant buffer was not recorded");
    float actual{};memcpy(&actual,b.data()+66*4,4);Check(actual==value,"same CB pointer update was deduplicated/stale");
    memcpy(&actual,b.data()+65532,4);Check(actual==value+2,"constant-buffer tail missing");
}
void VerifyDepth(const std::filesystem::path& path,unsigned eye) {
    const auto b=ReadBytes(path);Check(b.size()==36+256*256*4,"depth crop file length");
    afw_depth_provenance::TextureHeader h{};memcpy(&h,b.data(),sizeof(h));
    Check(!memcmp(h.magic,"AFWTEX1",7)&&h.width==256&&h.height==256&&h.rowBytes==1024&&h.format==41,"AFW crop header invalid");
    const unsigned x=22+eye*300,y=132;
    for(unsigned yy=0;yy<256;++yy)for(unsigned xx=0;xx<256;++xx){float v{};memcpy(&v,b.data()+36+(yy*256+xx)*4,4);Check(v==float((yy+y)*1000+xx+x),"wrong eye/crop/layout or corrupted depth");}
}
void ScheduleAndSnapshots(GPU& g,const std::filesystem::path& tests) {
    auto root=Fixture(tests,"schedule");Capture cap(Now);Check(cap.NeedsControl(),"initial discovery disabled");
    fakeTime=0;cap.BeginFrame(g.c.Get(),false,1,0,g.main.Get(),root);Check(cap.NeedsControl()&&!cap.Active(),"request didn't arm inertly");
    Check(!std::filesystem::exists(root/"NativeDepthProvenance.request"),"marker not consumed");
    Check(std::filesystem::exists(cap.Directory()/"request-consumed.txt"),"request receipt absent");
    fakeTime=5000;cap.BeginFrame(g.c.Get(),true,2,0,g.main.Get(),root);
    fakeTime=14999;cap.BeginFrame(g.c.Get(),true,3,0,g.main.Get(),root);Check(!cap.Active(),"not-relative-to-first-eligible timer");
    fakeTime=15000;cap.BeginFrame(g.c.Get(),true,4,1,g.main.Get(),root);Check(!cap.Active(),"first sample wrong world eye");
    fakeTime=15001;cap.BeginFrame(g.c.Get(),true,5,0,g.main.Get(),root);Check(cap.Active(),"eligible parity sample missed");
    g.Update(8);cap.ObserveDraw(g.c.Get(),true,"DrawIndexedInstanced",g.original.Get());
    g.Update(13);cap.ObserveDraw(g.c.Get(),false,"DrawIndexed",g.original.Get());
    // Ignore another target; record non-writing main-depth work separately,
    // since its lighting projection is useful but it is not a depth producer.
    auto* r=g.rt.Get();g.c->OMSetRenderTargets(1,&r,g.otherDS.Get());cap.ObserveDraw(g.c.Get(),true,"not-main",g.original.Get());
    g.c->OMSetRenderTargets(1,&r,g.ds.Get());g.c->OMSetDepthStencilState(g.noWrite.Get(),0);cap.ObserveDraw(g.c.Get(),false,"not-writing",g.original.Get());
    g.c->OMSetDepthStencilState(g.write.Get(),37);
    FinalBoth(cap,g);g.Preserved();Close(cap,g,root,6,1);
    Check(Pump(cap,g,1)>=5,"more than one staging plane may have mapped per Poll");g.Preserved();
    VerifyCB(Sample(cap,0)/"retained-1-vs-b12.bin",8);VerifyCB(Sample(cap,0)/"ordinary-1-vs-b12.bin",13);
    VerifyDepth(Sample(cap,0)/"final-depth-eye-0.afw",0);VerifyDepth(Sample(cap,0)/"final-depth-eye-1.afw",1);
    const auto m=ReadText(Sample(cap,0)/"manifest.txt"),d=ReadText(Sample(cap,0)/"metadata.txt");
    Contains(m,"retained_writers_seen=1\n");Contains(m,"ordinary_writers_seen=1\n");Contains(m,"sampling_truncated=0\n");
    Contains(m,"observer_records_may_repeat_original_draw=1\n");Contains(m,"counters=observer_invocations_not_unique_gpu_draws\n");
    Contains(m,"depth_tested_nonwriter_draws_seen=1\n");Contains(d,"depth-tested-nonwriter-1_depth_writer=0\n");
    VerifyCB(Sample(cap,0)/"depth-tested-nonwriter-1-vs-b12.bin",13);
    Contains(m,"x=22 y=132 width=256 height=256 full_width=600 full_height=400");Contains(m,"x=322 y=132");
    Contains(d,"0.987654328");Contains(d,"_viewports=2;");Contains(d,"_scissors=2;");Contains(d,"_vs_b12_range=0,4096");
    Contains(d,"_original_game_raster=");Contains(d,",3,0.25,0.5,1,0,");Contains(d,",7,0.75,1.5,1,1,");Contains(d,"rss_eye=1");
    fakeTime=16999;cap.BeginFrame(g.c.Get(),true,7,1,g.main.Get(),root);Check(!cap.Active(),"second sample before12seconds");
    fakeTime=17000;cap.BeginFrame(g.c.Get(),true,8,0,g.main.Get(),root);Check(!cap.Active(),"second sample wrong parity");
    fakeTime=17001;cap.BeginFrame(g.c.Get(),true,9,1,g.main.Get(),root);Check(cap.Active()&&cap.Selected()==2,"second sample missing");
    g.Update(21);cap.ObserveDraw(g.c.Get(),true,"Draw",nullptr);FinalBoth(cap,g);Close(cap,g,root,10,0);Pump(cap,g,2,true);
    VerifyCB(Sample(cap,1)/"retained-1-vs-b12.bin",21);VerifyDepth(Sample(cap,1)/"final-depth-eye-0.afw",0);VerifyDepth(Sample(cap,1)/"final-depth-eye-1.afw",1);
    Contains(ReadText(cap.Directory()/"schedule.txt"),"selected=2\ncompleted=2\nexpected=2\n");
    g.DebugClean();
}
void InertAndTimeout(GPU& g,const std::filesystem::path& tests) {
    auto root=Fixture(tests,"unarmed",false);Capture cap(Now);fakeTime=0;
    cap.BeginFrame(nullptr,false,0,9,nullptr,root);Check(!cap.NeedsControl()&&!cap.Active()&&!cap.Busy(),"unarmed path not inert");
    {std::ofstream marker(root/"NativeDepthProvenance.request");marker<<"late marker";}
    fakeTime=100000;cap.BeginFrame(g.c.Get(),true,1,0,g.main.Get(),root);cap.ObserveDraw(g.c.Get(),true,"Draw",nullptr);FinalBoth(cap,g);cap.Poll(g.c.Get());
    Check(std::filesystem::exists(root/"NativeDepthProvenance.request")&&!std::filesystem::exists(root/"AFWCaptures"),"late marker incorrectly armed");g.Preserved();
    auto timeoutRoot=Fixture(tests,"timeout");Capture deadline(Now);fakeTime=100;deadline.BeginFrame(g.c.Get(),true,1,1,g.main.Get(),timeoutRoot);
    fakeTime=65100;deadline.BeginFrame(g.c.Get(),true,2,0,g.main.Get(),timeoutRoot);Pump(deadline,g,0,true);
    Contains(ReadText(deadline.Directory()/"schedule.txt"),"deadline_reached=1");Check(deadline.Selected()==0,"deadline armed late sample");
    g.DebugClean();
}
void StartupOwnershipAndDeadline(GPU& g,const std::filesystem::path& tests) {
    const auto root=Fixture(tests,"startup-thread-handoff");Capture cap(Now);fakeTime=0;
    // Draw/Submit/Poll callbacks must not claim an owner before frame control.
    cap.ObserveDraw(g.c.Get(),true,"premature",nullptr);FinalBoth(cap,g);cap.Poll(g.c.Get());
    Check(cap.OwnerThreadId()==0&&cap.DiscoveryThreadId()==0&&cap.NeedsControl(),"GPU callback claimed/discovered startup ownership");
    Check(std::filesystem::exists(root/"NativeDepthProvenance.request"),"GPU callback consumed request");
    DWORD startupThread=0;bool startupOwner=true;
    std::thread startup([&]{startupThread=GetCurrentThreadId();cap.BeginFrame(nullptr,false,0,0,nullptr,root);startupOwner=cap.OnOwnerThread();});startup.join();
    Check(!startupOwner&&cap.OwnerThreadId()==0,"ineligible startup caller claimed GPU ownership");
    Check(cap.DiscoveryThreadId()==startupThread&&cap.NeedsControl(),"render thread cannot continue armed discovery");
    Contains(ReadText(cap.Directory()/"startup.txt"),"state=waiting\n");
    fakeTime=1;cap.BeginFrame(g.c.Get(),true,1,0,g.main.Get(),root);
    Check(cap.OwnerThreadId()==GetCurrentThreadId()&&cap.OwnerThreadId()!=startupThread,"eligible render thread did not own capture");
    Contains(ReadText(cap.Directory()/"startup.txt"),"state=owner_claimed\n");
    Contains(ReadText(cap.Directory()/"startup.txt"),"first_eligible_tick=1\n");
    fakeTime=10001;cap.BeginFrame(g.c.Get(),true,2,0,g.main.Get(),root);Check(cap.Active(),"handoff first sample missing");
    g.Update(13);cap.ObserveDraw(g.c.Get(),true,"after-handoff",g.original.Get());FinalBoth(cap,g);Close(cap,g,root,3,1);Pump(cap,g,1);
    fakeTime=12001;cap.BeginFrame(g.c.Get(),true,4,1,g.main.Get(),root);Check(cap.Active(),"handoff second sample missing");
    FinalBoth(cap,g);Close(cap,g,root,5,0);Pump(cap,g,2,true);
    Contains(ReadText(cap.Directory()/"schedule.txt"),"selected=2\ncompleted=2\nexpected=2\n");
    VerifyCB(Sample(cap,0)/"retained-1-vs-b12.bin",13);

    const auto absentRoot=Fixture(tests,"startup-absent-other-thread",false);Capture absent(Now);fakeTime=0;
    std::thread discoverAbsent([&]{absent.BeginFrame(nullptr,false,0,0,nullptr,absentRoot);});discoverAbsent.join();
    Check(absent.OwnerThreadId()==0&&!absent.NeedsControl(),"absent request left cross-thread work enabled");
    {std::ofstream marker(absentRoot/"NativeDepthProvenance.request");marker<<"late marker";}
    fakeTime=500000;absent.BeginFrame(g.c.Get(),true,1,0,g.main.Get(),absentRoot);
    Check(absent.OwnerThreadId()==0&&!absent.NeedsControl()&&absent.StartupChecks()==0,"absent request repeated startup work on another thread");
    Check(std::filesystem::exists(absentRoot/"NativeDepthProvenance.request")&&!std::filesystem::exists(absentRoot/"AFWCaptures"),"cross-thread late marker incorrectly consumed");

    const auto timeoutRoot=Fixture(tests,"startup-timeout");Capture timeout(Now);fakeTime=100;
    std::thread discoverTimeout([&]{timeout.BeginFrame(nullptr,false,0,0,nullptr,timeoutRoot);});discoverTimeout.join();
    fakeTime=180099;timeout.BeginFrame(nullptr,true,1,0,nullptr,timeoutRoot);
    Check(timeout.OwnerThreadId()==0&&timeout.StartupReasonCode()==2&&timeout.NeedsControl(),"invalid startup context acquired owner or lost reason");
    Contains(ReadText(timeout.Directory()/"startup.txt"),"state=domain_rejected\n");
    Contains(ReadText(timeout.Directory()/"startup.txt"),"last_reason=null_context\n");
    Contains(ReadText(timeout.Directory()/"startup.txt"),"startup_context_type=-1\n");
    fakeTime=180100;timeout.BeginFrame(g.c.Get(),true,2,0,g.main.Get(),timeoutRoot);
    Check(timeout.OwnerThreadId()==0&&!timeout.NeedsControl()&&!timeout.Busy(),"startup deadline claimed late owner or retained work");
    Contains(ReadText(timeout.Directory()/"startup.txt"),"state=timed_out\n");
    Contains(ReadText(timeout.Directory()/"startup.txt"),"last_reason=null_context\n");
    Contains(ReadText(timeout.Directory()/"schedule.txt"),"selected=0\ncompleted=0\nexpected=2\ndeadline_reached=1\n");
    Contains(ReadText(timeout.Directory()/"schedule.txt"),"startup_timeout=1\n");
    Contains(ReadText(timeout.Directory()/"failure.txt"),"180 second startup deadline");
    Check(!std::filesystem::exists(Sample(timeout,0)),"startup failure emitted unobserved sample");
    g.Preserved();g.DebugClean();
}
void SamplingBudgetAndPredication(GPU& g,const std::filesystem::path& tests) {
    auto root=Fixture(tests,"sampling");Capture cap(Now);Start(cap,g,root);g.Update(13);
    for(unsigned i=0;i<2048;++i)cap.ObserveDraw(g.c.Get(),true,"DepthRetained",g.original.Get());
    for(unsigned i=0;i<2048;++i)cap.ObserveDraw(g.c.Get(),false,"Ordinary",g.original.Get());
    g.c->OMSetDepthStencilState(g.noWrite.Get(),0);for(unsigned i=0;i<1024;++i)cap.ObserveDraw(g.c.Get(),false,"LightingEqual",g.original.Get());g.c->OMSetDepthStencilState(g.write.Get(),37);
    FinalBoth(cap,g);Close(cap,g,root);Pump(cap,g,1);
    auto m=ReadText(Sample(cap,0)/"manifest.txt");Contains(m,"retained_sampled=32\n");Contains(m,"ordinary_sampled=32\n");Contains(m,"sampling_truncated=1\n");
    Check(Number(m,"payload_bytes")<16*1024*1024,"hard payload bound violated");Check(Number(m,"retained_not_sampled")==2048-32,"sampling omission accounting");
    Contains(m,"depth_tested_nonwriter_sampled=8\n");Contains(m,"depth_tested_nonwriter_not_sampled=1016\n");
    VerifyCB(Sample(cap,0)/"retained-1536-vs-b12.bin",13);Check(!std::filesystem::exists(Sample(cap,0)/"retained-1600-vs-b12.bin"),"sample limit exceeded");
    fakeTime=65000;cap.BeginFrame(g.c.Get(),true,4,1,g.main.Get(),root);Pump(cap,g,1,true);g.Preserved();

    auto pr=Fixture(tests,"predicate");Capture pred(Now);Start(pred,g,pr);ComPtr<ID3D11Predicate> query;D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE,0};HR(g.d->CreatePredicate(&q,&query));
    g.c->Begin(query.Get());g.c->End(query.Get());g.c->SetPredication(query.Get(),FALSE);
    pred.ObserveDraw(g.c.Get(),true,"predicated",g.original.Get());
    ComPtr<ID3D11Predicate> actual;BOOL val=TRUE;g.c->GetPredication(&actual,&val);Check(actual.Get()==query.Get()&&!val,"predicate changed by observer");
    g.c->SetPredication(nullptr,FALSE);g.Update(9);pred.ObserveDraw(g.c.Get(),true,"unpredicated",g.original.Get());
    FinalBoth(pred,g);Close(pred,g,pr);Pump(pred,g,1);
    auto pm=ReadText(Sample(pred,0)/"manifest.txt");Contains(pm,"retained_writers_seen=2");Contains(pm,"retained_predicate_omissions=1");Contains(pm,"retained_sampled=1");VerifyCB(Sample(pred,0)/"retained-2-vs-b12.bin",9);
    g.Preserved();g.DebugClean();
}
void FailureAndContext(GPU& g,const std::filesystem::path& tests) {
    auto gpuTimeoutRoot=Fixture(tests,"gpu-deadline");Capture gpuTimeout(Now);Start(gpuTimeout,g,gpuTimeoutRoot);
    g.Update(13);gpuTimeout.ObserveDraw(g.c.Get(),true,"Draw",g.original.Get());FinalBoth(gpuTimeout,g);Close(gpuTimeout,g,gpuTimeoutRoot);
    // Do not rely on the driver's completion latency. Even an already-signaled
    // event must expire before mapping when the request lease is exhausted.
    fakeTime=65000;gpuTimeout.Poll(g.c.Get());Pump(gpuTimeout,g,0,true);
    Contains(ReadText(gpuTimeout.Directory()/"schedule.txt"),"deadline_reached=1\n");Contains(ReadText(gpuTimeout.Directory()/"failure.txt"),"65 second GPU capture deadline");
    Check(!std::filesystem::exists(Sample(gpuTimeout,0)/"final-depth-eye-0.afw"),"deadline emitted unverified depth data");
    auto oversizedRoot=Fixture(tests,"camera-budget");Capture over(Now);Start(over,g,oversizedRoot);
    over.FinalDepth(g.c.Get(),0,g.depth.Get(),std::string(65537,'x'));Check(over.Failure()=="camera metadata budget","oversized metadata accepted");
    Close(over,g,oversizedRoot);Pump(over,g,0,true);Contains(ReadText(Sample(over,0)/"manifest.txt"),"status=failed");
    Check(!std::filesystem::exists(Sample(over,0)/"final-depth-eye-0.afw"),"budget failure wrote bogus data");
    auto missingRoot=Fixture(tests,"missing-eye");Capture missing(Now);Start(missing,g,missingRoot);missing.FinalDepth(g.c.Get(),0,g.depth.Get(),"");Close(missing,g,missingRoot);Pump(missing,g,0,true);
    Contains(ReadText(missing.Directory()/"failure.txt"),"missing final eye depth");
    auto wrongRoot=Fixture(tests,"wrong-depth-domain");Capture wrong(Now);Start(wrong,g,wrongRoot);wrong.FinalDepth(g.c.Get(),0,g.main.Get(),"");Close(wrong,g,wrongRoot);Pump(wrong,g,0,true);
    Contains(ReadText(wrong.Directory()/"failure.txt"),"unsupported final R32 depth domain");
    auto deferredRoot=Fixture(tests,"deferred-inert");Capture deferred(Now);ComPtr<ID3D11DeviceContext> dc;HR(g.d->CreateDeferredContext(0,&dc));
    fakeTime=0;deferred.BeginFrame(dc.Get(),true,1,0,g.main.Get(),deferredRoot);fakeTime=12000;deferred.BeginFrame(dc.Get(),true,2,0,g.main.Get(),deferredRoot);Check(!deferred.Active(),"deferred context accepted");
    auto threadRoot=Fixture(tests,"foreign-thread");Capture foreign(Now);Start(foreign,g,threadRoot);
    bool threadActive=true,threadControl=true,threadOwner=true;
    std::thread other([&]{threadActive=foreign.Active();threadControl=foreign.NeedsControl();threadOwner=foreign.OnOwnerThread();foreign.ObserveDraw(g.c.Get(),true,"foreign",g.original.Get());foreign.FinalDepth(g.c.Get(),0,g.depth.Get(),"foreign metadata");foreign.Poll(g.c.Get());});other.join();
    Check(!threadActive&&!threadControl&&!threadOwner,"foreign thread can access active control state");
    FinalBoth(foreign,g);Close(foreign,g,threadRoot);Pump(foreign,g,1);
    Contains(ReadText(Sample(foreign,0)/"manifest.txt"),"retained_writers_seen=0");Check(ReadText(Sample(foreign,0)/"metadata.txt").find("foreign metadata")==std::string::npos,"foreign context work observed");
    g.Preserved();g.DebugClean();
}
void RangeAndUnbound(GPU& g,const std::filesystem::path& tests) {
    auto root=Fixture(tests,"constant-range");Capture cap(Now);Start(cap,g,root);ComPtr<ID3D11DeviceContext1> c1;HR(g.c.As(&c1));
    UINT first=16,count=256;auto* b=g.cb.Get();c1->VSSetConstantBuffers1(12,1,&b,&first,&count);g.Update(42);cap.ObserveDraw(g.c.Get(),true,"ranged",g.original.Get());
    ComPtr<ID3D11Buffer> actual;UINT f=0,n=0;c1->VSGetConstantBuffers1(12,1,&actual,&f,&n);Check(actual.Get()==b&&f==first&&n==count,"Context1 range mutated");
    ID3D11Buffer* none=nullptr;g.c->VSSetConstantBuffers(12,1,&none);cap.ObserveDraw(g.c.Get(),false,"unbound",g.original.Get());
    g.c->VSSetConstantBuffers(12,1,&b);FinalBoth(cap,g);Close(cap,g,root);Pump(cap,g,1);
    Contains(ReadText(Sample(cap,0)/"metadata.txt"),"retained-1_vs_b12_range=16,256");Contains(ReadText(Sample(cap,0)/"metadata.txt"),"ordinary-1_vs_b12_omission=unbound");
    VerifyCB(Sample(cap,0)/"retained-1-vs-b12.bin",42);g.Preserved();g.DebugClean();
}
}

int main(int argc,char** argv) try {
    bool hardware=false,debug=false;for(int i=1;i<argc;++i){hardware|=std::string(argv[i])=="--hardware";debug|=std::string(argv[i])=="--debug";}
    auto root=std::filesystem::temp_directory_path()/("AFWDepthProvenanceTests-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));std::filesystem::create_directories(root);
    std::cout<<"Artifacts: "<<root.string()<<'\n';GPU g(hardware,debug);
    InertAndTimeout(g,root);StartupOwnershipAndDeadline(g,root);ScheduleAndSnapshots(g,root);SamplingBudgetAndPredication(g,root);FailureAndContext(g,root);RangeAndUnbound(g,root);
    g.DebugClean();std::cout<<"PASS "<<checks<<" checks ("<<(hardware?"hardware":"WARP")<<(debug?" + debug":"")<<")\n";return 0;
} catch(const std::exception& e){std::cerr<<"FAIL after "<<checks<<" checks: "<<e.what()<<'\n';return 1;}
