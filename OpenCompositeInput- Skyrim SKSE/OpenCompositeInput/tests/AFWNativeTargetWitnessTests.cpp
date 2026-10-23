#include "AFWCompactFeatureFixture.h"
#include "../src/AFWNativeExecutionCapture.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static std::array<uint8_t,0x3000> renderer{};
static void* Renderer(){return renderer.data();}
static void Slot(afw_native_targets::Kind kind,UINT id,ID3D11Texture2D* texture){
    const size_t offset=kind==afw_native_targets::Kind::Color?0xa60+id*0x30:0x21d0+id*0x98;
    Check(offset+sizeof(texture)<=renderer.size(),"fixture VR slot bounds");memcpy(renderer.data()+offset,&texture,sizeof(texture));
}
static Ptr<ID3DBlob> Shader(const char* source,const char* profile){Ptr<ID3DBlob> code,error;
    HR(D3DCompile(source,strlen(source),"target-witness",nullptr,nullptr,"main",profile,0,0,&code,&error),"fixture shader");return code;}
int main(int argc,char** argv)try{
    Check(argc==4||argc==5,"usage hardware|warp freshScratch report [allocations]");const bool warp=std::string(argv[1])=="warp";
    const bool allocations=argc==5;Check(!allocations||std::string(argv[4])=="allocations","witness mode");
    Check(warp||std::string(argv[1])=="hardware","device");auto scratch=std::filesystem::absolute(argv[2]);
    Check(!std::filesystem::exists(scratch),"fresh scratch");std::filesystem::create_directories(scratch);
    std::ofstream(scratch/afw_native_execution::Request)<<(allocations?"native-allocation-ownership-v2\n":"native-target-ownership-v1\n");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    afw_native_execution::Capture capture;Check(capture.Initialize(scratch),"initialize before resource creation");
    if(allocations){Check(MH_Initialize()==MH_OK&&afw_resource_creation::Hooks::Attach(d.Get()),"actual allocation observers");}
    auto main=Tex(d.Get(),97,53,1),sameSizeIndependent=Tex(d.Get(),97,53,1),replacement=Tex(d.Get(),97,53,1);
    Slot(afw_native_targets::Kind::Color,1,main.texture.Get());Slot(afw_native_targets::Kind::Color,2,main.texture.Get());
    Slot(afw_native_targets::Kind::Color,16,sameSizeIndependent.texture.Get());Slot(afw_native_targets::Kind::Color,112,replacement.texture.Get());
    afw_native_targets::Snapshot snapshot;Check(snapshot.Refresh(c.Get(),Renderer())&&snapshot.Generation()==1,"verified slot snapshot");
    auto aliases=snapshot.Find(main.texture.Get());Check(aliases.size()==2&&aliases[0]->id==1&&aliases[1]->id==2,"shared resource retains both target IDs");
    Check(snapshot.Find(sameSizeIndependent.texture.Get()).size()==1&&snapshot.Find(sameSizeIndependent.texture.Get())[0]->id==16,"same dimensions do not imply same ownership");
    Check(snapshot.Refresh(c.Get(),Renderer())&&snapshot.Generation()==1,"unchanged root epoch stable");
    Slot(afw_native_targets::Kind::Color,1,replacement.texture.Get());Check(snapshot.Refresh(c.Get(),Renderer())&&snapshot.Generation()==2,"same size new root revokes old epoch");
    Slot(afw_native_targets::Kind::Color,1,main.texture.Get());Check(snapshot.Refresh(c.Get(),Renderer())&&snapshot.Generation()==3,"new native creation identity");
    Slot(afw_native_targets::Kind::Color,3,reinterpret_cast<ID3D11Texture2D*>(1));
    Check(!snapshot.Refresh(c.Get(),Renderer())&&!snapshot.Valid()&&snapshot.Find(main.texture.Get()).empty(),"bad native slot rejects witness");
    Slot(afw_native_targets::Kind::Color,3,nullptr);
    auto vsCode=Shader("float4 main(uint i:SV_VertexID):SV_Position{return float4(i==1?3:-1,i==2?-3:1,0,1);}","vs_5_0");
    auto psCode=Shader("float4 main():SV_Target{return float4(.25,.5,.75,1);}","ps_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"VS");
    HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"PS");
    Check(capture.SetRendererProvider(Renderer)&&capture.Attach(c.Get()),"ownership capture configure");
    Check(capture.Start(true,true,{{"fixture",true}}),"ownership capture activation");
    capture.Shader(vs.Get(),vsCode->GetBufferPointer(),vsCode->GetBufferSize(),0);capture.Shader(ps.Get(),psCode->GetBufferPointer(),psCode->GetBufferSize(),1);
    Ptr<ID3D11RenderTargetView> rtv;HR(d->CreateRenderTargetView(main.texture.Get(),nullptr,&rtv),"native RTV");auto raw=rtv.Get();c->OMSetRenderTargets(1,&raw,nullptr);
    c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_VIEWPORT viewport{0,0,97,53,0,1};c->RSSetViewports(1,&viewport);
    const float independent[4]{.2,.4,.6,1};c->ClearUnorderedAccessViewFloat(sameSizeIndependent.uavs[0].Get(),independent);
    using Phase=afw_native_execution::Phase;auto draw=[&](UINT frame,Phase phase){
        capture.Draw(c.Get(),{frame,frame,phase,false},{{"kind",1},{"count",3}},"ownership_fixture");c->Draw(3,0);};
    // Target slots can be empty during startup/loading. The ownership policy
    // must not spend its budget or fail before actual scene/menu rendering.
    Slot(afw_native_targets::Kind::Color,1,nullptr);
    draw(0,Phase::MainMenu);draw(16,Phase::MainMenu);draw(17,Phase::MainMenu);
    draw(100,Phase::Loading);draw(116,Phase::Loading);draw(117,Phase::Loading);
    Check(capture.Active(),"startup/loading do not require target witness");
    Slot(afw_native_targets::Kind::Color,1,main.texture.Get());
    draw(200,Phase::World);draw(216,Phase::World);draw(217,Phase::World);draw(218,Phase::World);
    draw(300,Phase::Menu);draw(316,Phase::Menu);draw(317,Phase::Menu);draw(318,Phase::Menu);
    Check(!capture.Active(),"short paired capture closes after world/menu pairs");
    auto pixels=Readback(d.Get(),c.Get(),main),untouched=Readback(d.Get(),c.Get(),sameSizeIndependent);
    for(size_t i=0;i<pixels.size();++i){Near(pixels[i].x,.25f,"native red");Near(pixels[i].y,.5f,"native green");Near(pixels[i].z,.75f,"native blue");
        Near(untouched[i].x,.2f,"independent red");Near(untouched[i].y,.4f,"independent green");Near(untouched[i].z,.6f,"independent blue");}
    std::ifstream file(capture.Directory()/"execution.jsonl");std::string line;unsigned owners=0,commands=0,origins=0;JSON summary,header;
    while(std::getline(file,line)){auto r=JSON::parse(line);if(r["event"]=="header")header=r;
        if(allocations&&r["event"]=="resource"&&r["kind"]==3){Check(r["creation"]["available"].get<bool>(),"bound resource joins to actual creation");++origins;}
        if(r["event"]=="native_targets"){Check(r["slots"].size()==4&&r["slots"][0]["resource"]==r["slots"][1]["resource"]&&r["slots"][2]["resource"]!=r["slots"][0]["resource"],"capture alias ownership and same-size separation");
            Check(!r["storageDomainInferred"].get<bool>()&&!r["compactAuthorized"].get<bool>(),"ownership cannot authorize compact storage");++owners;}
        if(r["event"]=="command")++commands;if(r["event"]=="summary")summary=r;}
    Check(header["nativeTargetOwnership"]==true&&header["shortPhasePairs"]==true&&owners==4&&commands==4,"short joined execution witness");
    Check(header["allocationCreationWitness"]==allocations&&(!allocations||origins==3),"creation provenance retained in closed capture");
    Check(!summary["failed"].get<bool>()&&summary["reason"]=="complete"&&summary["phaseFrames"][1]==0&&summary["phaseFrames"][2]==0&&summary["phaseFrames"][3]==2&&summary["phaseFrames"][4]==2,"complete short census");
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&n),"debug message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"commands",commands},{"targetSnapshots",owners},{"pixelsUnchanged",pixels.size()+untouched.size()},
        {"sameSizeResourcesDistinguished",true},{"aliasIDsPreserved",true},{"rootReplacementInvalidatesEpoch",true},{"badSlotRejected",true},{"debugWarnings",0},
        {"startupLoadingExcluded",true},{"allocationOrigins",origins},
        {"wholePipelineReady",false},{"performanceMeasured",false},{"capture",capture.Directory().string()}};
    std::ofstream(argv[3])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
