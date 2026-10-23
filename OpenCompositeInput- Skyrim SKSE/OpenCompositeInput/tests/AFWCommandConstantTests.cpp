#include "AFWCompactFeatureFixture.h"
#include "../src/AFWNativeExecutionCapture.h"
#include "AFWExecutionFixtureRecords.h"
using JSON=nlohmann::json;
static void SelectedPixelConstants(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& root){
    Includes includes;
    auto vsCode=Compile(includes,"float4 main(uint id:SV_VertexID):SV_Position{return float4(id==2?3:-1,id==1?3:-1,0,1);}",-1,{},"vs_5_0");
    auto psCode=Compile(includes,"cbuffer Material:register(b3){float4 value;}float4 main():SV_Target{return value;}",-1,{},"ps_5_0");
    auto otherCode=Compile(includes,"cbuffer Material:register(b3){float4 value;}float4 main():SV_Target{return value*0.5;}",-1,{},"ps_5_0");
    afw_compact_shader::Digest digest{};Check(afw_compact_shader::Hash(Bytes(psCode.Get()),digest),"pixel identity");
    const auto hash=afw_compact_shader::Hex(digest);
    JSON policy={{"schema",2},{"knownPrograms",{{hash,JSON::array()}}},{"bytecodeFiles",JSON::object()},{"pixelConstantShaders",{hash}}};
    Check(afw_native_execution::PixelSnapshotPrograms(policy).size()==1,"selected pixel policy");
    for(const auto& selection:std::vector<JSON>{JSON::array({hash,hash}),JSON{"bad"},JSON{std::string(64,'0')},JSON(1),JSON(std::vector<std::string>(9,hash))}){
        auto bad=policy;bad["pixelConstantShaders"]=selection;bool rejected=false;
        try{afw_native_execution::PixelSnapshotPrograms(bad);}catch(const std::runtime_error&){rejected=true;}
        Check(rejected,"invalid pixel snapshot policy rejected");
    }
    std::filesystem::create_directories(root);std::ofstream(root/afw_native_execution::Request)<<"exact pixel constants\n";
    std::ofstream(root/"NativePipelineCapture.known.json")<<policy;
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps,other;
    HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"pixel fixture VS");
    HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"pixel fixture PS");
    HR(d->CreatePixelShader(otherCode->GetBufferPointer(),otherCode->GetBufferSize(),nullptr,&other),"other fixture PS");
    afw_native_execution::Capture capture;Check(capture.Initialize(root)&&capture.Attach(c)&&capture.Start(true,true,{{"resources",true}}),"pixel snapshot capture");
    capture.Shader(vs.Get(),vsCode->GetBufferPointer(),vsCode->GetBufferSize(),0);
    capture.Shader(ps.Get(),psCode->GetBufferPointer(),psCode->GetBufferSize(),1);
    capture.Shader(other.Get(),otherCode->GetBufferPointer(),otherCode->GetBufferSize(),1);
    F4 value{.25f,.5f,.75f,1};D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{&value};Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&initial,&cb),"pixel CB");capture.InitialBuffer(cb.Get(),&initial);
    auto output=Tex(d,4,4,1);Ptr<ID3D11RenderTargetView> view;HR(d->CreateRenderTargetView(output.texture.Get(),nullptr,&view),"pixel RTV");
    c->ClearState();auto rt=view.Get();auto raw=cb.Get();c->OMSetRenderTargets(1,&rt,nullptr);c->PSSetConstantBuffers(3,1,&raw);
    D3D11_VIEWPORT vp{0,0,4,4,0,1};c->RSSetViewports(1,&vp);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
    afw_native_execution::Frame frame{0,0,afw_native_execution::Phase::World,false};
    const JSON command={{"kind",3},{"count",3},{"instances",2},{"start",0},{"firstInstance",0}};
    capture.Draw(c,frame,command);frame.engine=16;
    for(unsigned n=0;n<3;++n){
        value.x=.25f*float(n+1);afw_native_resource::Operation op{};op.kind=afw_native_resource::Kind::Update;op.destination=cb.Get();op.data=&value;
        capture.ResourceOperation(c,frame,op);c->UpdateSubresource(cb.Get(),0,nullptr,&value,0,0);
        c->PSSetShader(n==2?other.Get():ps.Get(),nullptr,0);capture.Draw(c,frame,command);c->DrawInstanced(3,2,0,0);
    }
    capture.Finish();Near(Readback(d,c,output)[0].x,.375f,"original selected/unselected draws execute normally");
    std::ifstream input(capture.Directory()/"execution.jsonl");std::string line;unsigned sampled=0,unselected=0;
    while(std::getline(input,line)){const auto row=JSON::parse(line);
        if(row["event"]=="command")for(const auto& s:row["constantSamples"])if(s["stage"]=="ps"){
            if(sampled<2){Check(s["cpuContents"]["available"]==true&&s["cpuSnapshotScope"]=="selected_pixel_parameters","selected instanced pixel CB captured");
                const auto bytes=Read(capture.Directory()/"cpu-constants"/(s["cpuContents"]["sha256"].get<std::string>()+".bin"));F4 found{};
                memcpy(&found,bytes.data(),sizeof(found));Near(found.x,.25f*float(sampled+1),"current material upload, not stale binding");++sampled;
            }else{Check(s["cpuContents"]["reason"]=="not_sampled_for_this_draw","unselected shader not sampled");++unselected;}
        }
        if(row["event"]=="summary")Check(row["pixelParameterSnapshots"]==2&&row["pixelParameterMissing"]==0,"bounded material snapshot accounting");
    }
    Check(sampled==2&&unselected==1,"selected material snapshot coverage");c->ClearState();
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage hardware|warp freshRoot report");bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");auto root=std::filesystem::absolute(argv[2]);
    Check(!std::filesystem::exists(root),"fresh fixture root");std::filesystem::create_directories(root);
    std::ofstream(root/afw_native_execution::Request)<<"exact command constants\n";
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    SelectedPixelConstants(d.Get(),c.Get(),root/"pixel-selection");
    Includes includes;auto code=Compile(includes,"cbuffer Value:register(b0){float4 value;}RWTexture2D<float4> output:register(u0);"
        "[numthreads(1,1,1)]void main(uint3 id:SV_DispatchThreadID){output[id.xy]=value;}",-1,{},"cs_5_0");
    Ptr<ID3D11ComputeShader> cs;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&cs),"CS");
    afw_native_execution::Capture capture;Check(capture.Initialize(root)&&capture.Attach(c.Get())&&capture.Start(true,true,{{"resources",true}}),"ready observer fixture");
    capture.Shader(cs.Get(),code->GetBufferPointer(),code->GetBufferSize(),2);
    F4 value{};D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{&value};Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&initial,&cb),"CB");capture.InitialBuffer(cb.Get(),&initial);
    auto texture=Tex(d.Get(),1,1,1);auto buffer=cb.Get();auto uav=texture.uavs[0].Get();c->CSSetShader(cs.Get(),nullptr,0);
    c->CSSetConstantBuffers(0,1,&buffer);c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
    afw_native_execution::Frame frame{0,0,afw_native_execution::Phase::World,false};capture.Dispatch(c.Get(),frame,false,1,1,1);
    frame.engine=16;
    constexpr unsigned Count=12001;
    for(unsigned n=0;n<Count;++n){value={float(n),.25f,.5f,1};
        afw_native_resource::Operation op{};op.kind=afw_native_resource::Kind::Update;op.destination=cb.Get();op.data=&value;
        capture.ResourceOperation(c.Get(),frame,op);c->UpdateSubresource(cb.Get(),0,nullptr,&value,0,0);
        capture.Dispatch(c.Get(),frame,false,1,1,1);c->Dispatch(1,1,1);
    }
    capture.Finish();const auto pixels=Readback(d.Get(),c.Get(),texture);Near(pixels[0].x,float(Count-1),"last original dispatch output");
    std::ifstream input(capture.Directory()/"execution.jsonl");std::vector<JSON> rows;std::string line;
    while(std::getline(input,line))rows.push_back(JSON::parse(line));Check(rows.front()["schema"]==6,"command snapshot schema");
    const auto& summary=rows.back();Check(!summary["failed"].get<bool>()&&summary["states"]==1&&summary["commands"]==Count,"constant churn does not exhaust binding states");
    unsigned samples=0;std::set<std::string> hashes;std::set<uint64_t> writes;
    for(const auto& row:rows)if(row["event"]=="command"){
        Check(row["constantSamples"].size()==1,"one exact per-command CB");const auto& sample=row["constantSamples"][0];const auto& contents=sample["cpuContents"];
        Check(sample["stage"]=="cs"&&sample["slot"]==0&&sample["firstConstant"]==0&&sample["constantCount"]==4096,"exact binding identity and range");
        Check(contents["available"]==true&&contents["provenance"]["source"]=="UpdateSubresource","original CPU upload provenance");
        const auto hash=contents["sha256"].get<std::string>();const auto data=Read(capture.Directory()/"cpu-constants"/(hash+".bin"));
        afw_compact_shader::Digest actual{};Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(data.data()),data.size()},actual)&&afw_compact_shader::Hex(actual)==hash,"payload hash");
        F4 observed{};memcpy(&observed,data.data(),sizeof(observed));Near(observed.x,float(samples),"fresh contents at this command");
        hashes.insert(hash);writes.insert(contents["provenance"]["write"].get<uint64_t>());++samples;
    }
    Check(samples==Count&&hashes.size()==Count&&writes.size()==Count,"every payload and write remains distinct");
    Check(CommandStates(rows).size()==rows.size()-1+Count,"fixture projection retains each command's contents");
    c->ClearState();c->Flush();for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&size),"debug message");if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"capture",capture.Directory().string()},{"commands",Count},{"bindingStates",1},
        {"uniquePayloads",hashes.size()},{"uniqueCPUWrites",writes.size()},{"metadataBytes",summary["metadataBytes"]},{"pixelsUnchanged",1},
        {"exactCommandSnapshots",true},{"stateLimitUnchanged",12000},{"debugWarnings",0},{"wholePipelineReady",false},{"performanceMeasured",false}};
    report["selectedPixelConstantsTested"]=true;
    std::ofstream(argv[3])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
