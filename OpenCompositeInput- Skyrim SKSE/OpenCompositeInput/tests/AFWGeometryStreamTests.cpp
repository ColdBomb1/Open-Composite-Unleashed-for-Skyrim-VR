#define NOMINMAX
#include <Windows.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include <vector>
#include <cmath>
#include "../src/AFWGeometryStream.h"
#include "../src/AFWDrawObserver.h"
#include "../src/AFWFinishedEyeGeometry.h"
using Microsoft::WRL::ComPtr;
unsigned checks=0;
void Check(bool x,const char* why){++checks;if(!x)throw std::runtime_error(why);}
void HR(HRESULT h){Check(SUCCEEDED(h),"D3D failure");}
int main(int argc,char** argv)try{
    Check(argc==2,"usage: hardware|warp");ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;HR(d.As(&messages));
    const char source[]=R"(
cbuffer Animation:register(b0){float4 shift;};
cbuffer AFWEngineEyeV1:register(b7){uint magic,version,selectedEye,enabled;};
struct Vertex {float4 screen:SV_POSITION;float2 uv:TEXCOORD0;float4 current:POSITION1;float4 previous:POSITION2;
float clip:SV_ClipDistance0;float cull:SV_CullDistance0;};
Vertex VS(float4 p:POSITION,uint eye:SV_InstanceID){if(magic==0x41465736&&version==1&&enabled==1)eye=selectedEye;Vertex v;v.current=p+shift;v.current.x+=eye*.5;
v.previous=v.current-float4(.125,0,0,0);v.screen=v.current;v.uv=p.xy*.5+.5;v.clip=v.current.x+.25;v.cull=.4-eye;return v;}
float4 PS(Vertex v):SV_Target{return float4(v.uv,v.current.x*.25+.5+(magic==0x41465736&&enabled==1?selectedEye*.015625:0),1);}
)";
    auto compile=[&](const char* entry,const char* target){ComPtr<ID3DBlob> b,e;HR(D3DCompile(source,sizeof(source)-1,nullptr,nullptr,nullptr,entry,target,
        D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&b,&e));return b;};
    auto vsBytes=compile("VS","vs_5_0"),psBytes=compile("PS","ps_5_0");
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    HR(d->CreateVertexShader(vsBytes->GetBufferPointer(),vsBytes->GetBufferSize(),nullptr,&vs));
    HR(d->CreatePixelShader(psBytes->GetBufferPointer(),psBytes->GetBufferSize(),nullptr,&ps));
    const D3D11_INPUT_ELEMENT_DESC element{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
    ComPtr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(&element,1,vsBytes->GetBufferPointer(),vsBytes->GetBufferSize(),&layout));
    const float vertices[]{-.5f,-.5f,.4f,1,-.5f,.5f,.4f,1,.1f,-.5f,.4f,1};
    const uint16_t indices[]{2,2,2,0,1,2};
    auto buffer=[&](const void* data,UINT bytes,UINT bind){D3D11_BUFFER_DESC b{};b.ByteWidth=bytes;b.BindFlags=bind;
        D3D11_SUBRESOURCE_DATA init{data,0,0};ComPtr<ID3D11Buffer> out;HR(d->CreateBuffer(&b,data?&init:nullptr,&out));return out;};
    auto vb=buffer(vertices,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER),ib=buffer(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER),cb=buffer(nullptr,16,D3D11_BIND_CONSTANT_BUFFER);
    D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=64;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> image;HR(d->CreateTexture2D(&td,nullptr,&image));ComPtr<ID3D11RenderTargetView> rtv;HR(d->CreateRenderTargetView(image.Get(),nullptr,&rtv));
    td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging));
    auto pixels=[&]{c->CopyResource(staging.Get(),image.Get());D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m));
        std::vector<char> bytes(64*64*4);for(unsigned y=0;y<64;++y)memcpy(bytes.data()+y*256,static_cast<char*>(m.pData)+y*m.RowPitch,256);c->Unmap(staging.Get(),0);return bytes;};
    auto bind=[&](const std::array<float,4>& shift){c->ClearState();c->UpdateSubresource(cb.Get(),0,nullptr,shift.data(),0,0);
        c->IASetInputLayout(layout.Get());c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);const UINT stride=16,offset=0;
        c->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->VSSetConstantBuffers(0,1,cb.GetAddressOf());
        c->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);D3D11_VIEWPORT viewport{0,0,64,64,0,1};c->RSSetViewports(1,&viewport);
        const float clear[]{.125f,.25f,.5f,1};c->ClearRenderTargetView(rtv.Get(),clear);};
    afw_geometry::Stream stream;ID3D11Buffer* firstBuffer=nullptr;
    for(unsigned frame=0;frame<4;++frame){stream.Begin(c.Get(),64);
        if(!firstBuffer)firstBuffer=stream.Vertices();Check(stream.Vertices()==firstBuffer,"frame allocated a new arena");
        UINT expectedCount=0;std::vector<float> expected;
        for(UINT instances:{1u,2u}){
            const std::array<float,4> shift{frame*.015625f,instances*.0625f,0,0};bind(shift);auto empty=pixels();
            c->DrawIndexedInstanced(3,instances,3,0,0);auto original=pixels();Check(original!=empty,"reference triangle did not rasterize");bind(shift);
            using NativeDraw=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,UINT,INT,UINT);
            const auto nativeDraw=reinterpret_cast<NativeDraw>((*reinterpret_cast<void***>(c.Get()))[20]);
            const auto offset=stream.BeginDraw(vs.Get(),vsBytes->GetBufferPointer(),vsBytes->GetBufferSize(),3,instances);
            Check(offset==expectedCount,"incorrect arena append");Check(stream.Bound(),"stream didn't bind");
            D3D11_QUERY_DESC q{D3D11_QUERY_SO_STATISTICS,0};ComPtr<ID3D11Query> query;HR(d->CreateQuery(&q,&query));
            c->Begin(query.Get());nativeDraw(c.Get(),3,instances,3,0,0);c->End(query.Get());stream.EndDraw();
            Check(!stream.Bound(),"stream stayed bound");Check(pixels()==original,"stream changed original rasterized color");
            D3D11_QUERY_DATA_SO_STATISTICS stats{};HRESULT result;do{result=c->GetData(query.Get(),&stats,sizeof(stats),0);}while(result==S_FALSE);HR(result);
            Check(stats.NumPrimitivesWritten==instances&&stats.PrimitivesStorageNeeded==instances,"incomplete stream");
            ComPtr<ID3D11VertexShader> actualVS;ComPtr<ID3D11PixelShader> actualPS;ComPtr<ID3D11GeometryShader> actualGS;ComPtr<ID3D11Buffer> actualSO;
            c->VSGetShader(&actualVS,nullptr,nullptr);c->PSGetShader(&actualPS,nullptr,nullptr);c->GSGetShader(&actualGS,nullptr,nullptr);c->SOGetTargets(1,&actualSO);
            Check(actualVS==vs&&actualPS==ps&&!actualGS&&!actualSO,"stream did not preserve shaders/output binding");
            for(UINT eye=0;eye<instances;++eye)for(UINT v=0;v<3;++v)for(UINT time=0;time<2;++time)for(UINT axis=0;axis<4;++axis)
                expected.push_back(vertices[v*4+axis]+shift[axis]+(axis==0?eye*.5f-time*.125f:0));
            expectedCount+=3*instances;
        }
        Check(stream.Count()==expectedCount&&stream.Draws()==2&&stream.Shaders()==1,"stream counters/cache");
        // Mutating original animation constants cannot change retained vertices.
        const float changed[4]{10,10,10,0};c->UpdateSubresource(cb.Get(),0,nullptr,changed,0,0);
        D3D11_BUFFER_DESC bd{};stream.Vertices()->GetDesc(&bd);bd.BindFlags=0;bd.Usage=D3D11_USAGE_STAGING;bd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> read;HR(d->CreateBuffer(&bd,nullptr,&read));c->CopyResource(read.Get(),stream.Vertices());D3D11_MAPPED_SUBRESOURCE m{};
        HR(c->Map(read.Get(),0,D3D11_MAP_READ,0,&m));const float* data=static_cast<const float*>(m.pData);
        for(size_t i=0;i<expected.size();++i)Check(std::abs(data[i]-expected[i])<1e-7f,"retained deformation/instance identity changed");c->Unmap(read.Get(),0);
    }
    auto rejected=[&](auto work){bool threw=false;try{work();}catch(const std::runtime_error&){threw=true;}Check(threw&&!stream.Bound(),"unsupported draw accepted/bound");};
    bind({});stream.Begin(c.Get(),64);
    rejected([&]{stream.BeginDraw(vs.Get(),nullptr,0,0,1);});
    rejected([&]{stream.BeginDraw(vs.Get(),nullptr,0,3,0);});
    rejected([&]{stream.BeginDraw(vs.Get(),nullptr,0,66,2);});
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);rejected([&]{stream.BeginDraw(vs.Get(),nullptr,0,3,1);});bind({});
    auto existing=buffer(nullptr,64,D3D11_BIND_STREAM_OUTPUT);UINT offset=0;c->SOSetTargets(1,existing.GetAddressOf(),&offset);
    rejected([&]{stream.BeginDraw(vs.Get(),nullptr,0,3,1);});ComPtr<ID3D11Buffer> still;c->SOGetTargets(1,&still);Check(still==existing,"reject changed existing SO");c->SOSetTargets(0,nullptr,nullptr);
    D3D11_QUERY_DESC pd{D3D11_QUERY_OCCLUSION_PREDICATE,0};ComPtr<ID3D11Predicate> predicate;HR(d->CreatePredicate(&pd,&predicate));
    c->Begin(predicate.Get());c->End(predicate.Get());c->SetPredication(predicate.Get(),FALSE);rejected([&]{stream.BeginDraw(vs.Get(),nullptr,0,3,1);});c->SetPredication(nullptr,FALSE);
    const char bare[]="float4 main(float4 p:POSITION):SV_POSITION{return p;}";ComPtr<ID3DBlob> bareCode,error;
    HR(D3DCompile(bare,sizeof(bare)-1,nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&bareCode,&error));ComPtr<ID3D11VertexShader> bareVS;
    HR(d->CreateVertexShader(bareCode->GetBufferPointer(),bareCode->GetBufferSize(),nullptr,&bareVS));c->VSSetShader(bareVS.Get(),nullptr,0);
    rejected([&]{stream.BeginDraw(bareVS.Get(),bareCode->GetBufferPointer(),bareCode->GetBufferSize(),3,1);});
    // Exercise the live collector's full packed-eye contract, sequence scope,
    // original draw lease, borrowed ranges and reset without any game process.
    afw_probe::FinishedEyeGeometry collector;
    D3D11_TEXTURE2D_DESC depthDesc{};depthDesc.Width=depthDesc.Height=64;depthDesc.MipLevels=depthDesc.ArraySize=depthDesc.SampleDesc.Count=1;
    depthDesc.Format=DXGI_FORMAT_D32_FLOAT;depthDesc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> depth;ComPtr<ID3D11DepthStencilView> dsv;HR(d->CreateTexture2D(&depthDesc,nullptr,&depth));HR(d->CreateDepthStencilView(depth.Get(),nullptr,&dsv));
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster));
    auto bindCollector=[&]{bind({});c->OMSetRenderTargets(1,rtv.GetAddressOf(),dsv.Get());c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,1,0);c->RSSetState(raster.Get());};
    afw_finished_geometry::RequestV1 request;request.context=c.Get();request.mainDepth=depth.Get();
    afw_finished_geometry::ResultV1 result;
    afw_probe::ObservedDraw observed;observed.kind=afw_probe::ObservedDraw::Kind::IndexedInstanced;observed.count=3;observed.instances=2;observed.start=3;
    ID3D11Buffer* retained=nullptr;
    for(UINT eye=0;eye<2;++eye){request.operation=afw_finished_geometry::Operation::Begin;request.sequence=100+eye;request.sourceEye=eye;HR(collector.Control(request,result));
        bindCollector();c->DrawIndexedInstanced(3,2,3,0,0);auto reference=pixels();bindCollector();
        collector.Observe(c.Get(),request.sequence,reinterpret_cast<uint64_t>(depth.Get()),true,1,observed);
        request.operation=afw_finished_geometry::Operation::Get;
        Check(collector.Control(request,result)==E_FAIL,"unfinished original draw exposed stream");
        c->DrawIndexedInstanced(3,2,3,0,0);collector.AfterDraw(c.Get());HR(collector.Control(request,result));
        Check(pixels()==reference,"collector changed original color");
        Check(result.count==1&&result.vertices==6&&result.draws&&result.draws[0].offset==eye*3*32&&result.draws[0].count==3,"collector exposed wrong eye range");
        if(!retained)retained=result.draws[0].vertices;Check(retained==result.draws[0].vertices,"collector allocated per frame");
        D3D11_BUFFER_DESC desc{};retained->GetDesc(&desc);desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> read;HR(d->CreateBuffer(&desc,nullptr,&read));c->CopyResource(read.Get(),retained);D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped));
        const auto* positions=reinterpret_cast<const float*>(static_cast<const char*>(mapped.pData)+result.draws[0].offset);
        for(UINT vertex=0;vertex<3;++vertex)for(UINT time=0;time<2;++time)for(UINT axis=0;axis<4;++axis)
            Check(std::abs(positions[vertex*8+time*4+axis]-(vertices[vertex*4+axis]+(axis==0?eye*.5f-time*.125f:0)))<1e-7f,"collector retained wrong animated positions");
        c->Unmap(read.Get(),0);auto wrong=request;++wrong.sequence;Check(collector.Control(wrong,result)==S_FALSE,"wrong sequence exposed stream");
        request.operation=afw_finished_geometry::Operation::Cancel;HR(collector.Control(request,result));request.operation=afw_finished_geometry::Operation::Get;Check(collector.Control(request,result)==S_FALSE,"cancel exposed stream");
    }
    // The opt-in mode selects physical eye via the audited b7 contract, issues
    // ONE original instance, and retains only that eye. StartInstance remains 0.
    const GUID eyeContract{0x71596726,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x36}};const UINT tag=1;
    HR(vs->SetPrivateData(eyeContract,4,&tag));HR(ps->SetPrivateData(eyeContract,4,&tag));
    for(UINT eye=0;eye<2;++eye){request.operation=afw_finished_geometry::Operation::BeginSelectedEye;request.sourceEye=eye;request.sequence=200+eye;HR(collector.Control(request,result));
        const UINT values[]{0x41465736,1,eye,1};auto selected=buffer(values,16,D3D11_BIND_CONSTANT_BUFFER);
        bindCollector();c->VSSetConstantBuffers(7,1,selected.GetAddressOf());c->PSSetConstantBuffers(7,1,selected.GetAddressOf());c->DrawIndexedInstanced(3,1,3,0,0);const auto reference=pixels();
        bindCollector();auto sentinel=buffer(nullptr,512,D3D11_BIND_CONSTANT_BUFFER);ComPtr<ID3D11DeviceContext1> c1;HR(c.As(&c1));UINT start=16,num=16;
        c1->VSSetConstantBuffers1(7,1,sentinel.GetAddressOf(),&start,&num);c1->PSSetConstantBuffers1(7,1,sentinel.GetAddressOf(),&start,&num);
        collector.Observe(c.Get(),request.sequence,reinterpret_cast<uint64_t>(depth.Get()),true,1,observed);
        Check(collector.IssuedInstances(c.Get(),2)==1,"selected mode did not remove partner instance");
        c->DrawIndexedInstanced(3,1,3,0,0);collector.ConfirmIssued(c.Get(),1);collector.AfterDraw(c.Get());
        Check(pixels()==reference,"selected mode changed original source color");
        request.operation=afw_finished_geometry::Operation::Get;Check(collector.Control(request,result)==E_FAIL,"open selected CB lease exposed vertices");
        // The ownership-mask redraw runs after SO ends, while the explicit
        // physical-eye CB remains selected. Simulate it in a cleared target.
        const float background[4]{.125f,.25f,.5f,1};c->ClearRenderTargetView(rtv.Get(),background);
        c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,1,0);c->DrawIndexedInstanced(3,1,3,0,0);
        Check(pixels()==reference,"post-original ownership redraw lost selected eye");
        collector.FinishDraw(c.Get());HR(collector.Control(request,result));Check(result.count==1&&result.vertices==3&&result.draws[0].offset==0,"selected arena retained partner vertices");
        ComPtr<ID3D11Buffer> saved;UINT savedFirst=0,savedNum=0;c1->VSGetConstantBuffers1(7,1,&saved,&savedFirst,&savedNum);Check(saved==sentinel&&savedFirst==16&&savedNum==16,"selected VS CB range not restored");
        saved.Reset();c1->PSGetConstantBuffers1(7,1,&saved,&savedFirst,&savedNum);Check(saved==sentinel&&savedFirst==16&&savedNum==16,"selected PS CB range not restored");
        D3D11_BUFFER_DESC desc{};result.draws[0].vertices->GetDesc(&desc);desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> read;HR(d->CreateBuffer(&desc,nullptr,&read));c->CopyResource(read.Get(),result.draws[0].vertices);D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped));const auto* positions=static_cast<const float*>(mapped.pData);
        for(UINT vertex=0;vertex<3;++vertex)for(UINT time=0;time<2;++time)for(UINT axis=0;axis<4;++axis)
            Check(std::abs(positions[vertex*8+time*4+axis]-(vertices[vertex*4+axis]+(axis==0?eye*.5f-time*.125f:0)))<1e-7f,"single-eye animated positions differ");c->Unmap(read.Get(),0);
    }
    request.operation=afw_finished_geometry::Operation::BeginSelectedEye;HR(collector.Control(request,result));bindCollector();
    collector.Observe(c.Get(),request.sequence,reinterpret_cast<uint64_t>(depth.Get()),true,1,observed);collector.ConfirmIssued(c.Get(),2);
    request.operation=afw_finished_geometry::Operation::Get;Check(collector.Control(request,result)==E_FAIL,"stereo issuance accepted in selected mode");
    request.operation=afw_finished_geometry::Operation::BeginSelectedEye;HR(collector.Control(request,result));bindCollector();HR(ps->SetPrivateData(eyeContract,0,nullptr));
    collector.Observe(c.Get(),request.sequence,reinterpret_cast<uint64_t>(depth.Get()),true,1,observed);request.operation=afw_finished_geometry::Operation::Get;
    Check(collector.Control(request,result)==E_FAIL&&collector.IssuedInstances(c.Get(),2)==2,"untagged pixel shader granted mono draw");
    std::cout<<"SELECTED COLLECTOR PASS physicalEyes=2 originalInstances=1 retainedVertices=3 sourceColorExact=1 rangedCBRestored=1\n";
    request.operation=afw_finished_geometry::Operation::Begin;HR(collector.Control(request,result));bindCollector();observed.instances=1;
    collector.Observe(c.Get(),request.sequence,reinterpret_cast<uint64_t>(depth.Get()),true,1,observed);
    request.operation=afw_finished_geometry::Operation::Get;Check(collector.Control(request,result)==E_FAIL&&result.failure[0],"unsupported eye layout accepted");
    std::cout<<"LIVE COLLECTOR PASS stereoEyeRanges=2 lifecycle=1 originalColorByteIdentical=1\n";
    c->ClearState();c->Flush();
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;HR(messages->GetMessage(i,nullptr,&size));std::vector<char> bytes(size);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(messages->GetMessage(i,m,&size));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS checks="<<checks<<" originalColorByteIdentical=1 vertexIdentityVerified=1 noReadbackInProducer=1\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
