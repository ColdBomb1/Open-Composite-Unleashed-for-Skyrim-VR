#include "AFWCompactFeatureFixture.h"
#include "../src/AFWFinishedFrameGeometry.h"
using afw_compact_trial::PlayerGeometryScope;
using afw_compact_trial::FinishedFrameGeometry;
using JSON=nlohmann::json;

int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp output");
    struct Node {Node* parent=nullptr;};Node root,third,child{&root},npc,grandchild{&child};
    PlayerGeometryScope scope;scope.Enter(&grandchild,&root,&third);Check(scope.Player(),"live player ancestor");
    child.parent=&npc;scope.Enter(&grandchild,&root,&third);Check(!scope.Player(),"reparented geometry is not cached player");
    scope.Enter(&third,&root,&third);Check(scope.Player(),"third-person player root");scope.Reset();Check(!scope.Player(),"scope reset");
    scope.Enter(static_cast<Node*>(nullptr),&root,&third);Check(!scope.Player(),"null geometry");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");Includes include;
    const auto vertex=Compile(include,R"(
cbuffer Values:register(b0){float4 shift;};
struct Output{float4 clip:SV_POSITION;float4 current:POSITION1;float4 previous:POSITION2;};
Output main(uint id:SV_VertexID){const float2 p[3]={float2(-.75,-.5),float2(.75,-.5),float2(0,.75)};
Output o;o.current=float4(p[id],.25,1);o.previous=o.current+shift;o.clip=o.current;return o;})",-1,{},"vs_5_0");
    const auto pixel=Compile(include,R"(
float4 main(float4 clip:SV_POSITION,float4 current:POSITION1,float4 previous:POSITION2):SV_TARGET{
return float4(current.xy*.25+.5,previous.z*.125,1);})",-1,{},"ps_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    HR(d->CreateVertexShader(vertex->GetBufferPointer(),vertex->GetBufferSize(),nullptr,&vs),"vertex");
    HR(d->CreatePixelShader(pixel->GetBufferPointer(),pixel->GetBufferSize(),nullptr,&ps),"pixel");
    const auto code=Bytes(vertex.Get());afw_compact_shader::Bytes retainedCode(code.begin(),code.end());
    auto color=Tex(d.Get(),32,32,1);Ptr<ID3D11RenderTargetView> rtv;HR(d->CreateRenderTargetView(color.texture.Get(),nullptr,&rtv),"target");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;Ptr<ID3D11Buffer> constants;
    HR(d->CreateBuffer(&bd,nullptr,&constants),"constants");D3D11_VIEWPORT viewport{0,0,32,32,0,1};
    FinishedFrameGeometry capture;
    for(UINT frame=0;frame<2;++frame){
        const F4 shift{float(frame+1),2,3,0};
        const auto bind=[&]{c->ClearState();const float zero[4]{};c->ClearRenderTargetView(rtv.Get(),zero);
            c->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);c->RSSetState(raster.Get());c->RSSetViewports(1,&viewport);
            c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
            c->UpdateSubresource(constants.Get(),0,nullptr,&shift,0,0);c->VSSetConstantBuffers(0,1,constants.GetAddressOf());};
        bind();c->Draw(3,0);auto expected=Readback(d.Get(),c.Get(),color);
        bind();capture.Begin(c.Get(),100+frame,1,frame,32,32);
        {FinishedFrameGeometry::Lease noPlayer(&capture,c.Get(),frame,false,retainedCode,3,1,viewport,raster.Get());}
        {FinishedFrameGeometry::Lease retained(&capture,c.Get(),frame,true,retainedCode,3,1,viewport,raster.Get());c->Draw(3,0);}
        Ptr<ID3D11GeometryShader> gs;c->GSGetShader(&gs,nullptr,nullptr);Check(!gs,"GS restored");
        Ptr<ID3D11Buffer> so;c->SOGetTargets(1,&so);Check(!so,"SO restored");
        auto actual=Readback(d.Get(),c.Get(),color);Check(!memcmp(expected.data(),actual.data(),actual.size()*sizeof(F4)),"retention changed rendered color");
        auto result=capture.Finish(true);Check(result["vertices"]==3&&result["draws"].size()==1,"only player draw retained");
    }
    // Saving after a second Begin/Draw verifies immutable, per-frame snapshots.
    const std::filesystem::path output=argv[2];auto events=capture.SavePending(c.Get(),output,101);
    Check(events.size()==2,"two deferred geometry snapshots");
    for(UINT frame=0;frame<2;++frame){
        const auto& event=events[frame];auto data=Read(output/event["file"].get<std::string>());
        Check(data.size()==3*32&&event["bytes"]==data.size(),"exact retained byte count");
        const float xy[3][2]{{-.75f,-.5f},{.75f,-.5f},{0,.75f}};
        for(UINT i=0;i<3;++i){float values[8];memcpy(values,data.data()+i*32,32);
            Near(values[0],xy[i][0],"current x");Near(values[1],xy[i][1],"current y");Near(values[2],.25f,"current z");Near(values[3],1,"current w");
            Near(values[4],xy[i][0]+frame+1,"previous x per frame");Near(values[5],xy[i][1]+2,"previous y");Near(values[6],3.25f,"previous z");Near(values[7],1,"previous w");}
    }
    Check(capture.SavePending(c.Get(),output,101).empty(),"snapshots consumed once");
    capture.Cancel();c->ClearState();UINT warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto* message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,message,&size);
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<message->pDescription<<'\n';}}
    Check(!warnings,"geometry D3D warnings");
    std::ofstream(output/"result.json")<<JSON({{"passed",true},{"debugWarnings",warnings},{"deferredSnapshots",true},
        {"renderedColorUnchanged",true},{"liveAncestry",true},{"frames",events}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
