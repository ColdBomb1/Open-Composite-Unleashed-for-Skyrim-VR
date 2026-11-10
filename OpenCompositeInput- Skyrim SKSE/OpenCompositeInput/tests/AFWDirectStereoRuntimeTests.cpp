#include "AFWCompactFeatureFixture.h"
#include "../src/AFWDirectStereoRuntime.h"
#include "AFWDirectStereoSourceEvidenceFixture.h"
#include "AFWDirectWaterMaterialEvidenceFixture.h"
using JSON=nlohmann::json;
static afw_direct::Constants constants;
static afw_direct::Runtime* activeRuntime=nullptr;
static void Resource(ID3D11DeviceContext* c,const afw_native_resource::Operation& op){constants.Observe(op);if(activeRuntime)activeRuntime->Resource(c,op);}
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp direct-programs.json report.json");bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug info");
    Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"early query observation");
    Check(afw_native_resource::Observer::Attach(c.Get(),Resource),"upload observation");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=48;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    std::array<float,12> data{};data[1]=1;data[2]=-.5f;data[3]=.5f;
    Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"CB");c->VSSetConstantBuffers(13,1,cb.GetAddressOf());
    Check(!constants.Stereo(c.Get()),"unobserved CB rejected");
    c->UpdateSubresource(cb.Get(),0,nullptr,data.data(),0,0);Check(constants.Stereo(c.Get()),"actual current upload accepted");
    data[1]=0;c->UpdateSubresource(cb.Get(),0,nullptr,data.data(),0,0);Check(!constants.Stereo(c.Get()),"mono state not stereo");
    data[1]=1;c->UpdateSubresource(cb.Get(),0,nullptr,data.data(),0,0);
    Ptr<ID3D11Buffer> other;HR(d->CreateBuffer(&bd,nullptr,&other),"other CB");c->CopyResource(cb.Get(),other.Get());
    Check(!constants.Stereo(c.Get()),"GPU replacement invalidates CPU witness");
    bd.Usage=D3D11_USAGE_DYNAMIC;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    Ptr<ID3D11Buffer> dynamic;HR(d->CreateBuffer(&bd,nullptr,&dynamic),"dynamic CB");
    c->VSSetConstantBuffers(13,1,dynamic.GetAddressOf());D3D11_MAPPED_SUBRESOURCE mapped{};
    HR(c->Map(dynamic.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"map upload");memcpy(mapped.pData,data.data(),sizeof(data));
    Check(!constants.Stereo(c.Get()),"mapped bytes not prematurely accepted");c->Unmap(dynamic.Get(),0);
    Check(constants.Stereo(c.Get()),"actual unmap commits current data");
    std::array<uint32_t,12> control{};control[0]=0x41465741u;control[1]=1;control[2]=0;control[3]=1;
    c->CSSetConstantBuffers(7,1,cb.GetAddressOf());c->UpdateSubresource(cb.Get(),0,nullptr,control.data(),0,0);
    Check(!constants.LegacyInactive(c.Get(),true,7,0x41465741u),"active deferred control rejected");
    Check(constants.LegacyInactive(c.Get(),true,7,0x41465742u),"different legacy magic inactive");
    ID3D11Buffer* nullCB=nullptr;c->CSSetConstantBuffers(7,1,&nullCB);Check(constants.LegacyInactive(c.Get(),true,7),"unbound legacy control inactive");
    unsigned constantCases=8;

    // Exercise the same UI publisher/read side used by Main.cpp with capture
    // disabled. All flag combinations preserve loading/main/menu precedence.
    using afw_native_execution::Phase;
    Check(afw_native_execution::menuPhase.load()==Phase::Unknown,"no guessed gameplay before UI observation");
    const std::array<Phase,8> expected{Phase::World,Phase::MainMenu,Phase::Loading,Phase::Loading,
        Phase::Menu,Phase::MainMenu,Phase::Loading,Phase::Loading};
    for(unsigned flags=0;flags<8;++flags){
        afw_native_execution::PublishMenus(flags&1,flags&2,flags&4);
        Check(afw_native_execution::menuPhase.load(std::memory_order_acquire)==expected[flags],"UI state independent of capture marker");
    }

    const std::array<float,8> actualFov{-1.425533056f,.900001705f,-1.337008953f,.956590235f,
        -.919533253f,1.401317477f,-1.339647651f,.963235021f};
    auto jittered=[](const std::array<float,8>& base,unsigned width,unsigned height,double x,double y){
        auto out=base;for(unsigned axis=0;axis<4;++axis){const auto i=axis*2;
            const double shift=(double(base[i+1])-base[i])*(axis%2?y/height:x/(width/2));
            out[i]=float(base[i]+shift);out[i+1]=float(base[i+1]+shift);}
        return out;
    };
    unsigned projectionCases=0;
    for(unsigned size:{2114u,3560u}){
        afw_direct::ProjectionWitness witness;
        witness.Observe(jittered(actualFov,size*2,size,-.49,-.49));
        Check(witness.Check(size*2,size,false),"initial jittered projection accepted");
        for(unsigned i=0;i<200;++i){witness.Observe(jittered(actualFov,size*2,size,(i%17)/17.0-.49,(i%19)/19.0-.49));
            Check(witness.Check(size*2,size,true),"temporal jitter preserves comparison");++projectionCases;}
        Check(witness.Rebases()==1,"bounded jitter never moves reference");
        auto wider=actualFov;wider[1]+=.01f;witness.Observe(wider);
        Check(!witness.Check(size*2,size,true)&&!witness.Stable(),"real FOV change rejected");++projectionCases;
        witness.Observe(actualFov);Check(!witness.Check(size*2,size,true),"measured FOV failure remains rejected");++projectionCases;
    }
    auto rejectProjection=[&](const std::array<float,8>& f,unsigned width,const char* reason){
        afw_direct::ProjectionWitness w;w.Observe(actualFov);Check(w.Check(4228,2114,false),"reference");
        w.Observe(f);Check(!w.Check(width,2114,true)&&std::string(w.Failure())==reason,"specific domain change rejected");++projectionCases;
    };
    rejectProjection(jittered(actualFov,4228,2114,1.1,0),4228,"projection_center_shift_exceeds_one_pixel");
    rejectProjection(actualFov,4230,"render_allocation_changed");
    auto nonfinite=actualFov;nonfinite[0]=std::numeric_limits<float>::quiet_NaN();
    rejectProjection(nonfinite,4228,"invalid_projection_or_extent");
    afw_direct::ProjectionWitness startup;startup.Observe(nonfinite);Check(!startup.Check(4228,2114,false),"invalid startup excluded");
    startup.Observe(actualFov);Check(startup.Check(4228,2114,false),"valid startup recovers");
    auto changed=actualFov;changed[1]+=.05f;startup.Observe(changed);
    Check(startup.Check(4228,2114,false)&&startup.Rebases()==2,"unmeasured startup changes rebase");++projectionCases;

    afw_direct::DirectSchedule schedule;uint64_t now=100000;
    for(unsigned i=0;i<200;++i){now+=20;schedule.Tick(3,now,true);}Check(!schedule.Armed(),"load alone does not arm");
    schedule.Tick(4,now+1,true);schedule.Tick(3,now+2,false);
    for(unsigned i=0;i<120;++i){now+=20;schedule.Tick(3,now,true);}
    Check(schedule.Phase()==0&&!schedule.Reduced()&&schedule.Eye()==0,"explicit menu arms native-left");
    std::array<unsigned,4> modes{0,1,1,0},eyes{0,0,1,1};unsigned settleCases=0;
    for(unsigned phase=0;phase<4;++phase){
        Check(schedule.Phase()==phase&&schedule.Reduced()==bool(modes[phase])&&schedule.Eye()==eyes[phase],"balanced phases");
        Check(!schedule.Settled(now),"transition excluded");
        for(unsigned i=0;i<750;++i){now+=20;schedule.Tick(3,now,true);if(i==200){Check(schedule.Settled(now),"settled samples eligible");++settleCases;}}
    }
    Check(schedule.Phase()==4&&!schedule.Armed(),"bounded completion");

    afw_direct::DirectSchedule gameplay;gameplay.Continuous();now=100000;gameplay.Preparation(now);
    for(unsigned i=0;i<119;++i){now+=30;gameplay.Tick(3,now,true);Check(!gameplay.Armed(),"gameplay startup stays native");}
    now+=30;gameplay.Tick(3,now,true);
    Check(gameplay.Armed()&&gameplay.Warp()&&gameplay.Reduced()&&gameplay.Phase()==2,"gameplay activates without menu trigger");
    const auto firstEpoch=gameplay.Epoch();
    for(unsigned i=0;i<20000;++i){now+=30;gameplay.Tick(3,now,true);
        Check(gameplay.Armed()&&gameplay.Warp()&&gameplay.Reduced()&&gameplay.Epoch()==firstEpoch,"gameplay never cycles into blank/native benchmark phases");}
    for(unsigned reason=0;reason<5;++reason){
        gameplay.Tick(reason==4?3:reason==3?4:reason,++now,reason!=4);
        Check(!gameplay.Armed()&&!gameplay.Warp(),"unknown/loading/menu/unprepared immediately retains native pair");
        for(unsigned i=0;i<120;++i){now+=30;gameplay.Tick(3,now,true);}
        Check(gameplay.Armed()&&gameplay.Warp()&&gameplay.Epoch()==firstEpoch+reason+1,"gameplay requalifies after interruption");
    }

    // Load the real 43 VS / 2 CS receipt and create every pair on the selected
    // D3D device. Wrong hashes fail before any program can enter the cache.
    auto raw=afw_direct::File(argv[2]);afw_compact_shader::Digest digest{};Check(afw_compact_shader::Hash(raw,digest),"pack hash");
    JSON receipt{{"path",argv[2]},{"sha256",afw_compact_shader::Hex(digest)}};
    auto pack=afw_direct::ProgramPack::Load(receipt);Check(pack.vertices.size()==43&&pack.computes.size()==2,"reproduced program set");
    auto corrupted=receipt;corrupted["sha256"]=std::string(64,'0');bool rejected=false;
    try{afw_direct::ProgramPack::Load(corrupted);}catch(...){rejected=true;}Check(rejected,"wrong receipt rejected");
    unsigned installed=0;afw_compact_shader::Bank bank(d.Get());
    for(const auto* list:{&pack.vertices,&pack.computes})for(const auto& p:*list){
        Ptr<ID3D11DeviceChild> object;
        if(p.cameras[0].key.stage==afw_compact_shader::Stage::Vertex){Ptr<ID3D11VertexShader> s;HR(d->CreateVertexShader(p.native.data(),p.native.size(),nullptr,&s),"native VS");object=s;}
        else {Ptr<ID3D11ComputeShader> s;HR(d->CreateComputeShader(p.native.data(),p.native.size(),nullptr,&s),"native CS");object=s;}
        Check(afw_compact_shader::NoteCreation(object.Get(),p.cameras[0].key.stage,p.native),"native witness");
        Check(bank.Install(object.Get(),p.native,p.cameras[0],p.cameras[1]),"both native coordinate variants created");++installed;
    }

    afw_direct::DirectTimer timer;Check(timer.Init(c.Get()),"timer pool");unsigned resolved=0,bad=0;
    c->ClearState();for(unsigned i=0;i<20;++i){
        timer.Begin({.frame=i,.settled=true});timer.BeforeSubmit();afw_direct::FrameCounts timingCounts;
        if(i&1){for(unsigned stage=0;stage<7;++stage)timer.WarpStage(stage);timingCounts.warpCompleted=1;}
        timer.Finish(timingCounts,true);
        // Only this standalone test flushes to finish bounded verification.
        c->Flush();auto deadline=GetTickCount64()+10000;const auto before=resolved;
        while(resolved==before){timer.Poll([&](const auto& r){Check(r.valid&&r.gpuToSubmit<=r.gpuWithSubmit&&r.cpuToSubmit<=r.cpuWithSubmit,"timing order");
            Check(r.timestampMask==7&&r.frequency&&r.ticks[0]<=r.ticks[1]&&r.ticks[1]<=r.ticks[2],"raw timestamps retained");
            Check(r.warpTimestampMask==((i&1)?127u:0u),"optional stage markers retained");
            double total=0;for(auto ms:r.warpMs){Check(ms>=0,"negative stage interval");total+=ms;}
            Check(total<=r.gpuWithSubmit-r.gpuToSubmit+1e-6,"stage intervals exceed Submit interval");++resolved;});
            Check(GetTickCount64()<deadline,"timestamp resolution");SwitchToThread();}
    }
    timer.Begin({.frame=21});timer.Cancel();c->Flush();auto deadline=GetTickCount64()+10000;
    while(!bad){timer.Poll([&](const auto& r){Check(!r.valid&&r.error,"abandoned frame invalid");++bad;});Check(GetTickCount64()<deadline,"cancel resolution");SwitchToThread();}
    timer.Begin({.frame=22});timer.Finish({},true);c->Flush();unsigned missing=0;deadline=GetTickCount64()+10000;
    while(!missing){timer.Poll([&](const auto& r){Check(!r.valid&&(r.error&8)&&r.timestampMask==5&&r.ticks[0]<=r.ticks[2],"missing submit marker rejected with evidence retained");++missing;});
        Check(GetTickCount64()<deadline,"missing marker resolution");SwitchToThread();}
    unsigned malformedStages=0;
    for(unsigned mode=0;mode<2;++mode){
        timer.Begin({.frame=23+mode});timer.BeforeSubmit();
        for(unsigned stage=0;stage<(mode?7u:6u);++stage){timer.WarpStage(stage);if(mode&&stage==3)timer.WarpStage(stage);}
        afw_direct::FrameCounts counts;counts.warpCompleted=1;timer.Finish(counts,true);c->Flush();deadline=GetTickCount64()+10000;
        while(malformedStages<=mode){timer.Poll([&](const auto& r){Check(!r.valid&&(r.error&32),"partial or repeated stage markers rejected");++malformedStages;});
            Check(GetTickCount64()<deadline,"stage marker resolution");SwitchToThread();}
    }
    // Exercise the complete Runtime admission -> original-or-reduced issuance
    // -> submit/timing path with real D3D bindings and a verified target table.
    const auto folder=std::filesystem::absolute(std::filesystem::path(argv[3]).replace_extension(".fixture"));
    std::filesystem::create_directories(folder);Includes inc;
    const char* vsource=R"(
struct V{float4 p:SV_Position;float4 c:COLOR0;};
V main(uint vertex:SV_VertexID,uint instance:SV_InstanceID,float2 unused:POSITION){
#ifdef AFW_COMPACT_EYE
uint eye=AFW_COMPACT_EYE;
#else
uint eye=instance&1;
#endif
float2 p=float2((vertex==1)?1:-1,(vertex==2)?1:-1);
V o;o.p=float4(p.x*.5+eye-.5,p.y,0,1);o.c=float4(eye,1,0,1);return o;})";
    // Keep POSITION in the native/variant signature so the actual layout
    // descriptor witness is exercised (the arithmetic also consumes it).
    std::string vcode=vsource;vcode.replace(vcode.find("p.y,0,1"),7,"p.y+unused.y,0,1");
    auto v=Compile(inc,vcode.c_str(),-1,{},"vs_5_0");
    auto p=Compile(inc,"float4 main(float4 p:SV_Position,float4 c:COLOR0):SV_Target{return c;}",-1,{},"ps_5_0");
    auto artifact=[&](const std::string& name,ID3DBlob* blob){auto bytes=Bytes(blob);afw_compact_shader::Digest hash{};
        Check(afw_compact_shader::Hash(bytes,hash),"fixture hash");const auto path=folder/name;
        std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());f.close();
        return JSON{{"path",path.string()},{"sha256",afw_compact_shader::Hex(hash)}};};
    JSON program{{"original",artifact("native.bin",v.Get())},{"stage",0},{"recipe",{{"path","fixture.hlsl"},{"entry","main"},{"profile","vs_5_0"},{"flags",0},{"macros",JSON::array()}}}};
    program["cameras"]=JSON::array();for(unsigned eye=0;eye<2;++eye){auto a=Compile(inc,vcode.c_str(),eye,{},"vs_5_0");program["cameras"].push_back(artifact("eye"+std::to_string(eye)+".bin",a.Get()));}
    JSON manifest{{"schema",1},{"kind","native_coordinate_direct_selectors"},{"passed",true},{"constantBuffersUnchanged",true},
        {"pixelShadersUnchanged",true},{"textureStorageUnchanged",true},{"compiler",{{"sha256",afw_compact_shader::Hex(digest)}}},{"programs",JSON::array({program})}};
    const auto mp=folder/"programs.json";std::ofstream(mp)<<manifest.dump();auto mb=afw_direct::File(mp);afw_compact_shader::Digest mh{};Check(afw_compact_shader::Hash(mb,mh),"fixture manifest");
    afw_direct::Runtime runtime;Check(runtime.Initialize(c.Get(),{{"kind","render_only_abba"},{"output",folder.string()},
        {"programs",{{"path",mp.string()},{"sha256",afw_compact_shader::Hex(mh)}}}}),"runtime startup");activeRuntime=&runtime;
    Check(afw_ui_capture::LayoutHooks::Attach(d.Get()),"IA observation");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;Ptr<ID3D11InputLayout> layout;
    HR(d->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs),"runtime VS");
    Check(afw_ui_capture::Store(vs.Get(),afw_ui_capture::Bytecode,v->GetBufferPointer(),UINT(v->GetBufferSize())),"runtime VS metadata");
    HR(d->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps),"runtime PS");
    D3D11_INPUT_ELEMENT_DESC input{"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
    HR(d->CreateInputLayout(&input,1,v->GetBufferPointer(),v->GetBufferSize(),&layout),"runtime IA");
    const float vertexData[6]{};D3D11_BUFFER_DESC vbdesc{};vbdesc.ByteWidth=sizeof(vertexData);vbdesc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vi{vertexData};Ptr<ID3D11Buffer> vb;HR(d->CreateBuffer(&vbdesc,&vi,&vb),"runtime vertices");
    auto color=Tex(d.Get(),346,109,1);Ptr<ID3D11RenderTargetView> rt;HR(d->CreateRenderTargetView(color.texture.Get(),nullptr,&rt),"runtime color");
    D3D11_TEXTURE2D_DESC dd{};dd.Width=346;dd.Height=109;dd.MipLevels=dd.ArraySize=dd.SampleDesc.Count=1;dd.Format=DXGI_FORMAT_D32_FLOAT;dd.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> depth;Ptr<ID3D11DepthStencilView> ds;HR(d->CreateTexture2D(&dd,nullptr,&depth),"runtime depth");HR(d->CreateDepthStencilView(depth.Get(),nullptr,&ds),"runtime DSV");
    std::array<uint8_t,0x4000> renderer{};auto* colorPtr=color.texture.Get();auto* depthPtr=depth.Get();
    memcpy(renderer.data()+0xa60+0x30,&colorPtr,sizeof(colorPtr));memcpy(renderer.data()+0x21d0,&depthPtr,sizeof(depthPtr));
    const uint64_t origin=GetTickCount64();uint64_t replacements=0;unsigned frame=0;
    auto waiting=[&](unsigned phase,bool hooks,const char* expected){
        runtime.Begin(0,phase,renderer.data(),hooks,true,origin);runtime.PlayerEnd();runtime.Save();
        auto report=JSON::parse(afw_direct::File(folder/"runtime.json"));
        Check(report.at("activation").at("waitingFor")==expected,"explicit readiness blocker");
        Check(report.at("samples").empty(),"unready state produces no timings");
    };
    waiting(0,true,"gameplay_state_unknown");waiting(1,true,"main_menu");waiting(2,true,"loading");
    waiting(3,false,"hook_coverage");waiting(3,true,"projection_observation");
    runtime.Projection({-1,1,-1,1,-1,1,-1,1});runtime.Hooks(31);
    for(;frame<3400;++frame){
        // Reproduce V304's failure mode throughout the complete A/B/B/A run.
        // Old exact-array comparison disarmed permanently on frame one.
        runtime.Projection(jittered({-1,1,-1,1,-1,1,-1,1},346,109,
            (frame%17)/17.0-.49,(frame%19)/19.0-.49));
        afw_native_execution::PublishMenus(false,false,frame==200);
        const unsigned menu=unsigned(afw_native_execution::menuPhase.load(std::memory_order_acquire));
        runtime.Begin(frame,menu,renderer.data(),true,true,origin+uint64_t(frame)*20);
        c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetInputLayout(layout.Get());
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);UINT stride=8,offset=0;c->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);
        c->VSSetConstantBuffers(13,1,cb.GetAddressOf());c->UpdateSubresource(cb.Get(),0,nullptr,data.data(),0,0);
        D3D11_VIEWPORT vp{0,0,346,109,0,1};c->RSSetViewports(1,&vp);c->OMSetRenderTargets(1,rt.GetAddressOf(),ds.Get());c->ClearDepthStencilView(ds.Get(),D3D11_CLEAR_DEPTH,1,0);
        afw_probe::ObservedDraw draw{.kind=afw_probe::ObservedDraw::Kind::Instanced,.original=(*reinterpret_cast<uintptr_t**>(c.Get()))[21],.count=3,.instances=2};
        for(unsigned i=0;i<12;++i){if(runtime.Draw(c.Get(),draw))++replacements;else draw.Replay(c.Get());}
        // Test both real integration orderings. Skyrim's Submit can occur
        // inside the outer player-view hook, before PlayerEnd is called.
        const bool nested=(frame%4)==2;
        if(!nested)runtime.PlayerEnd();
        for(unsigned eye=0;eye<2;++eye){runtime.Submission(color.texture.Get(),frame,eye,true);
            Check(!runtime.Draw(c.Get(),draw),"compositor work outside native reduction scope");runtime.Submitted(frame,eye,true);}
        if(nested)runtime.PlayerEnd();
        if(frame%60==0)c->Flush(); // Test completion only; runtime has no flush.
    }
    runtime.Save();activeRuntime=nullptr;auto runtimeResult=JSON::parse(afw_direct::File(folder/"runtime.json"));
    Check(runtimeResult.at("phase")==4&&replacements>10000,"runtime reaches ABBA with actual draw replacement");
    Check(runtimeResult.at("activation").at("waitingFor")=="complete"&&runtimeResult.at("activation").at("hookMask")==31,"completed readiness reported");
    std::array<unsigned,4> accepted{},nestedAccepted{},externalAccepted{};
    for(const auto& sample:runtimeResult.at("samples"))if(sample.at("valid")==true&&sample.at("settled")==true){
        const auto phase=sample.at("phase").get<unsigned>();if(phase<4){++accepted[phase];
            if(sample.at("submitBeforePlayerReturn")==true)++nestedAccepted[phase];else ++externalAccepted[phase];}}
    for(auto n:accepted)Check(n>20,"actual settled timestamps in every runtime phase");
    for(auto n:nestedAccepted)Check(n>10,"nested submits timed in every phase");
    for(auto n:externalAccepted)Check(n>10,"external submits timed in every phase");
    const auto sourceEvidence=SourceEvidenceFixture(d.Get(),c.Get(),constants,folder);
    const auto materialEvidence=WaterMaterialEvidenceFixture(d.Get(),c.Get(),constants);
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(info->GetMessage(i,m,&size),"debug message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON result{{"passed",true},{"device",argv[1]},{"constantCases",constantCases},{"settledPhases",settleCases},
        {"programsInstalled",installed},{"timedFrames",resolved},{"cancelledFrames",bad},{"debugWarnings",0},{"gameRun",false},
        {"runtimeReplacements",replacements},{"runtimeAcceptedSamples",accepted},{"menuPhaseCases",8},{"readinessCases",6},
        {"projectionCases",projectionCases},{"jitteredRuntimeCompleted",true}};
    result["nestedSubmitAccepted"]=nestedAccepted;result["externalSubmitAccepted"]=externalAccepted;result["missingMarkerRejected"]=missing;
    result["continuousScheduleFrames"]=20720;
    result["malformedWarpStagesRejected"]=malformedStages;
    result["sourceEvidence"]=sourceEvidence;
    result["materialEvidence"]=materialEvidence;
    std::ofstream(argv[3])<<result.dump(2);std::cout<<result.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
