#define NOMINMAX
#include <Windows.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include <thread>
#include "../src/AFWHandGeometryCapture.h"
using Microsoft::WRL::ComPtr;
unsigned checks=0;
void Check(bool x,const char* message){++checks;if(!x)throw std::runtime_error(message);}
void HR(HRESULT h){Check(SUCCEEDED(h),"D3D failure");}
std::vector<char> Read(const std::filesystem::path& p){std::ifstream f(p,std::ios::binary);Check(bool(f),"missing output");return {std::istreambuf_iterator<char>(f),{}};}
int main(int argc,char** argv)try{
    Check(argc==3,"usage: output hardware|warp");const std::filesystem::path out=argv[1];Check(!std::filesystem::exists(out),"output exists");
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[2])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,
        nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;HR(dev.As(&messages));
    D3D11_TEXTURE2D_DESC td{};td.Width=128;td.Height=64;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R32_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> depth;HR(dev->CreateTexture2D(&td,nullptr,&depth));
    D3D11_DEPTH_STENCIL_VIEW_DESC dz{};dz.Format=DXGI_FORMAT_D32_FLOAT;dz.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11DepthStencilView> dsv;HR(dev->CreateDepthStencilView(depth.Get(),&dz,&dsv));
    const char vsCode[]="cbuffer C:register(b3){float4 shift;}StructuredBuffer<float4> deformation:register(t5);"
        "Texture2D<float4> offsets:register(t6);SamplerState pointSampler:register(s2);"
        "float4 main(float4 p:POSITION):SV_Position{return p+shift+deformation[0]+offsets.SampleLevel(pointSampler,float2(.5,.5),0);}";
    const char psCode[]="float4 main():SV_Target{return float4(1,0,0,1);}";
    ComPtr<ID3DBlob> vsBytes,psBytes,error;HR(D3DCompile(vsCode,sizeof(vsCode)-1,nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&vsBytes,&error));
    HR(D3DCompile(psCode,sizeof(psCode)-1,nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&psBytes,&error));
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    HR(dev->CreateVertexShader(vsBytes->GetBufferPointer(),vsBytes->GetBufferSize(),nullptr,&vs));
    HR(dev->CreatePixelShader(psBytes->GetBufferPointer(),psBytes->GetBufferSize(),nullptr,&ps));
    Check(afw_ui_capture::Store(vs.Get(),afw_ui_capture::Bytecode,vsBytes->GetBufferPointer(),UINT(vsBytes->GetBufferSize())),"VS metadata");
    Check(afw_ui_capture::Store(ps.Get(),afw_ui_capture::Bytecode,psBytes->GetBufferPointer(),UINT(psBytes->GetBufferSize())),"PS metadata");
    D3D11_INPUT_ELEMENT_DESC e{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,3,0,D3D11_INPUT_PER_VERTEX_DATA,0};
    ComPtr<ID3D11InputLayout> layout;HR(dev->CreateInputLayout(&e,1,vsBytes->GetBufferPointer(),vsBytes->GetBufferSize(),&layout));
    Check(afw_ui_capture::DescribeLayout(layout.Get(),&e,1),"layout metadata");
    const std::array<float,16> vertex{0,0,0,0,-.5f,-.5f,.5f,1,.5f,-.5f,.5f,1,0,.5f,.5f,1};
    const std::array<uint16_t,3> index{0,1,2};const std::array<float,4> constants{.01f,0,0,0};
    auto buffer=[&](const void* p,UINT size,UINT bind){D3D11_BUFFER_DESC d{};d.ByteWidth=size;d.BindFlags=bind;
        D3D11_SUBRESOURCE_DATA init{p,0,0};ComPtr<ID3D11Buffer> b;HR(dev->CreateBuffer(&d,&init,&b));return b;};
    auto vb=buffer(vertex.data(),sizeof(vertex),D3D11_BIND_VERTEX_BUFFER),ib=buffer(index.data(),sizeof(index),D3D11_BIND_INDEX_BUFFER),cb=buffer(constants.data(),sizeof(constants),D3D11_BIND_CONSTANT_BUFFER);
    D3D11_BUFFER_DESC structured{};structured.ByteWidth=sizeof(vertex);structured.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    structured.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;structured.StructureByteStride=16;
    D3D11_SUBRESOURCE_DATA structuredInit{vertex.data(),0,0};ComPtr<ID3D11Buffer> deformation;
    HR(dev->CreateBuffer(&structured,&structuredInit,&deformation));ComPtr<ID3D11ShaderResourceView> deformationView;
    HR(dev->CreateShaderResourceView(deformation.Get(),nullptr,&deformationView));
    auto offsetDesc=td;offsetDesc.Width=offsetDesc.Height=2;offsetDesc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;offsetDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA offsetInit{vertex.data(),32,0};ComPtr<ID3D11Texture2D> offsets;
    HR(dev->CreateTexture2D(&offsetDesc,&offsetInit,&offsets));ComPtr<ID3D11ShaderResourceView> offsetView;
    HR(dev->CreateShaderResourceView(offsets.Get(),nullptr,&offsetView));
    D3D11_SAMPLER_DESC samplerDesc{};samplerDesc.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
    samplerDesc.AddressU=samplerDesc.AddressV=samplerDesc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.ComparisonFunc=D3D11_COMPARISON_NEVER;samplerDesc.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;HR(dev->CreateSamplerState(&samplerDesc,&sampler));
    auto bind=[&]{c->OMSetRenderTargets(0,nullptr,dsv.Get());c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
        ID3D11ShaderResourceView* resources[]{deformationView.Get(),offsetView.Get()};c->VSSetShaderResources(5,2,resources);c->VSSetSamplers(2,1,sampler.GetAddressOf());
        c->VSSetConstantBuffers(3,1,cb.GetAddressOf());c->IASetInputLayout(layout.Get());UINT stride=16,offset=16;
        c->IASetVertexBuffers(3,1,vb.GetAddressOf(),&stride,&offset);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);D3D11_VIEWPORT vp{0,0,128,64,0,1};c->RSSetViewports(1,&vp);};
    bind();afw_probe::ObservedDraw draw;draw.kind=afw_probe::ObservedDraw::Kind::Indexed;draw.count=3;
    using Op=afw_hand_geometry::Operation;
    afw_hand_geometry::ControlV1 control;control.context=c.Get();control.mainDepth=depth.Get();control.sequence=100;
    afw_probe::HandGeometryCapture capture;capture.ArmDirectory(out/"positive");
    control.operation=Op::Poll;HR(capture.Control(control));control.operation=Op::Ready;Check(capture.Control(control)==S_FALSE,"unarmed ready");
    control.operation=Op::Arm;HR(capture.Control(control));
    // Foreign worker gets no immediate-context state queries from Observe.
    std::thread worker([&]{capture.Observe(c.Get(),100,reinterpret_cast<uint64_t>(depth.Get()),true,123,draw);});worker.join();
    capture.Observe(c.Get(),99,reinterpret_cast<uint64_t>(depth.Get()),true,123,draw);
    capture.Observe(c.Get(),100,reinterpret_cast<uint64_t>(depth.Get()),false,123,draw);
    // More than 48 planes verifies the dedicated geometry budget, independent
    // of the material oracle's much smaller default frame limit.
    for(unsigned i=0;i<6;++i)capture.Observe(c.Get(),100,reinterpret_cast<uint64_t>(depth.Get()),true,123,draw);
    Check(capture.Failure().empty(),capture.Failure().c_str());
    ComPtr<ID3D11VertexShader> unchangedVS;ComPtr<ID3D11DepthStencilView> unchangedDepth;
    c->VSGetShader(&unchangedVS,nullptr,nullptr);c->OMGetRenderTargets(0,nullptr,&unchangedDepth);
    Check(unchangedVS==vs&&unchangedDepth==dsv,"observer changed state");
    ComPtr<ID3D11ShaderResourceView> unchangedResource;ComPtr<ID3D11SamplerState> unchangedSampler;
    c->VSGetShaderResources(5,1,&unchangedResource);c->VSGetSamplers(2,1,&unchangedSampler);
    Check(unchangedResource==deformationView&&unchangedSampler==sampler,"observer changed vertex resources");
    const std::array<float,16> changedVertex{};const std::array<float,4> changedCB{};
    c->UpdateSubresource(vb.Get(),0,nullptr,changedVertex.data(),0,0);c->UpdateSubresource(cb.Get(),0,nullptr,changedCB.data(),0,0);
    c->UpdateSubresource(deformation.Get(),0,nullptr,changedVertex.data(),0,0);c->UpdateSubresource(offsets.Get(),0,nullptr,changedVertex.data(),32,0);
    control.operation=Op::Ready;HR(capture.Control(control));control.operation=Op::Commit;HR(capture.Control(control));c->Flush();
    control.operation=Op::Poll;
    for(unsigned i=0;i<1000&&!capture.Saved();++i){HR(capture.Control(control));std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    Check(capture.Saved()==1,"capture did not drain");
    auto bytes=Read(out/"positive/sample-1-draw1-vb3.bin");Check(bytes.size()==sizeof(vertex)&&!memcmp(bytes.data(),vertex.data(),sizeof(vertex)),"VB wasn't frozen before mutation");
    bytes=Read(out/"positive/sample-1-draw1-vs-b3.bin");Check(bytes.size()==sizeof(constants)&&!memcmp(bytes.data(),constants.data(),sizeof(constants)),"CB wasn't frozen");
    bytes=Read(out/"positive/sample-1-draw1-vs-t5.bin");Check(bytes.size()==sizeof(vertex)&&!memcmp(bytes.data(),vertex.data(),sizeof(vertex)),"structured vertex input wasn't frozen");
    bytes=Read(out/"positive/sample-1-draw1-vs-t6.bin");Check(bytes.size()==sizeof(vertex)&&!memcmp(bytes.data(),vertex.data(),sizeof(vertex)),"vertex texture wasn't frozen");
    bytes=Read(out/"positive/sample-1.txt");std::string meta(bytes.begin(),bytes.end());meta.erase(std::remove(meta.begin(),meta.end(),'\r'),meta.end());
    Check(meta.find("draws=6\n")!=std::string::npos,"unqualified draws captured");
    Check(meta.find("draw1_vs_sampler2=")!=std::string::npos,"vertex sampler missing");
    Check(meta.find("draw1-vb3_binding=16,16")!=std::string::npos,"nonzero stream/offset lost");
    Check(!std::filesystem::exists(out/"positive/sample-1-draw1-vb0.bin"),"unused vertex stream captured");
    // A native Submit handoff is legal between completed samples.
    HRESULT handoff=E_FAIL;std::thread nextOwner([&]{handoff=capture.Control(control);});nextOwner.join();HR(handoff);HR(capture.Control(control));
    // Reproduce the live pixel-permutation quota: optional PS bytecode is
    // rejected, while exact vertex data and a small shader identity survive.
    const char largePoolPS[]="float4 main():SV_Target{return float4(0,1,0,1);}";
    ComPtr<ID3DBlob> omittedBytes;HR(D3DCompile(largePoolPS,sizeof(largePoolPS)-1,nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&omittedBytes,&error));
    ComPtr<ID3D11PixelShader> omittedPS;HR(dev->CreatePixelShader(omittedBytes->GetBufferPointer(),omittedBytes->GetBufferSize(),nullptr,&omittedPS));
    const auto previousPool=afw_ui_capture::stored.load();afw_ui_capture::stored=128ull*1024*1024;
    Check(!afw_ui_capture::Store(omittedPS.Get(),afw_ui_capture::Bytecode,omittedBytes->GetBufferPointer(),UINT(omittedBytes->GetBufferSize())),"pixel pool exhaustion not reproduced");
    afw_ui_capture::stored=previousPool;
    UINT missingSize=0;Check(FAILED(omittedPS->GetPrivateData(afw_ui_capture::Bytecode,&missingSize,nullptr)),"optional PS unexpectedly captured");
    afw_ui_capture::ShaderIdentity identity;UINT identitySize=sizeof(identity);
    HR(omittedPS->GetPrivateData(afw_ui_capture::Identity,&identitySize,&identity));
    Check(identity.size==omittedBytes->GetBufferSize()&&!memcmp(identity.dxbc.data(),static_cast<char*>(omittedBytes->GetBufferPointer())+4,16),"omitted PS identity lost");
    afw_probe::HandGeometryCapture batch;batch.ArmDirectory(out/"batch");
    // Two four-frame bursts may have four GPU readbacks in flight. Each record
    // keeps its own constants and sequence; completion is published only once.
    for(unsigned burst=0;burst<2;++burst){
        for(unsigned f=0;f<4;++f){bind();control.sequence=200+burst*4+f;control.operation=Op::Arm;HR(batch.Control(control));
            if(f%2)c->PSSetShader(omittedPS.Get(),nullptr,0);
            batch.Observe(c.Get(),control.sequence,reinterpret_cast<uint64_t>(depth.Get()),true,123,draw);
            control.operation=Op::Ready;HR(batch.Control(control));control.operation=Op::Commit;HR(batch.Control(control));}
        c->Flush();control.operation=Op::Poll;
        for(unsigned i=0;i<2000&&batch.Saved()<(burst+1)*4;++i){HR(batch.Control(control));std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        Check(batch.Saved()==(burst+1)*4,"burst readbacks did not complete");
    }
    Check(std::filesystem::exists(out/"batch/complete.txt"),"eight-frame receipt missing");
    bytes=Read(out/"batch/sample-2.txt");meta.assign(bytes.begin(),bytes.end());
    Check(meta.find("draw1_ps_metadata_available=0")!=std::string::npos&&meta.find("optional_classification_only")!=std::string::npos,"optional PS omission not explicit");
    Check(!std::filesystem::exists(out/"batch/sample-2-draw1-ps-bytecode.bin"),"missing PS bytecode fabricated");
    bytes=Read(out/"batch/sample-2-draw1-ps-identity.bin");Check(bytes.size()==sizeof(identity)&&!memcmp(bytes.data(),&identity,sizeof(identity)),"PS identity not frozen");
    const auto receiptTime=std::filesystem::last_write_time(out/"batch/complete.txt");HR(batch.Control(control));
    Check(std::filesystem::last_write_time(out/"batch/complete.txt")==receiptTime,"completion receipt rewritten every frame");
    // V102 attaches stream output around an original draw, then detaches before
    // observer/mask replays. The normal frame fence owns diagnostic readback.
    const char streamVSCode[]="cbuffer C:register(b3){float4 shift;}"
        "struct V{float4 screen:SV_POSITION;float4 current:POSITION1;float4 previous:POSITION2;};"
        "V main(float4 p:POSITION){V v;v.current=p+shift;v.previous=p;v.screen=v.current;return v;}";
    ComPtr<ID3DBlob> streamBytes;HR(D3DCompile(streamVSCode,sizeof(streamVSCode)-1,nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&streamBytes,&error));
    ComPtr<ID3D11VertexShader> streamVS;HR(dev->CreateVertexShader(streamBytes->GetBufferPointer(),streamBytes->GetBufferSize(),nullptr,&streamVS));
    Check(afw_ui_capture::Store(streamVS.Get(),afw_ui_capture::Bytecode,streamBytes->GetBufferPointer(),UINT(streamBytes->GetBufferSize())),"stream VS metadata");
    c->UpdateSubresource(vb.Get(),0,nullptr,vertex.data(),0,0);c->UpdateSubresource(cb.Get(),0,nullptr,constants.data(),0,0);
    afw_probe::HandGeometryCapture streamed;streamed.ArmDirectory(out/"streamed",true);bind();c->VSSetShader(streamVS.Get(),nullptr,0);c->PSSetShader(nullptr,nullptr,0);
    control.sequence=300;control.operation=Op::Arm;HR(streamed.Control(control));
    streamed.Observe(c.Get(),300,reinterpret_cast<uint64_t>(depth.Get()),true,123,draw);
    Check(streamed.Failure().empty(),streamed.Failure().c_str());
    c->DrawIndexed(3,0,0);streamed.AfterDraw(c.Get());
    ComPtr<ID3D11GeometryShader> restoredGS;ComPtr<ID3D11Buffer> restoredSO;c->GSGetShader(&restoredGS,nullptr,nullptr);c->SOGetTargets(1,&restoredSO);
    Check(!restoredGS&&!restoredSO,"stream recorder left modified state");
    control.operation=Op::Ready;HR(streamed.Control(control));control.operation=Op::Commit;HR(streamed.Control(control));c->Flush();control.operation=Op::Poll;
    for(unsigned i=0;i<1000&&!streamed.Saved();++i){HR(streamed.Control(control));std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    Check(streamed.Saved()==1,"streamed capture did not drain");bytes=Read(out/"streamed/sample-1-stream-vertices.bin");
    Check(bytes.size()==16*1024*1024,"stream arena not captured");const auto* streamedVertex=reinterpret_cast<const float*>(bytes.data());
    for(unsigned i=0;i<3;++i)for(unsigned axis=0;axis<4;++axis){
        Check(abs(streamedVertex[i*8+axis]-(vertex[(i+1)*4+axis]+constants[axis]))<1e-6,"current streamed position");
        Check(abs(streamedVertex[i*8+4+axis]-vertex[(i+1)*4+axis])<1e-6,"previous streamed position");}
    bytes=Read(out/"streamed/sample-1.txt");meta.assign(bytes.begin(),bytes.end());
    Check(meta.find("hand_geometry_version=102")!=std::string::npos&&meta.find("draw1_stream=0,3,1")!=std::string::npos,"stream identity/range absent");
    Check(meta.find("stream_gpu_vertices=3")!=std::string::npos&&meta.find("stream_gpu_overflow=0")!=std::string::npos,"GPU count certificate absent");
    // Reproduce a public entry forwarding into the fixed hook after our GS
    // changes the pipeline. Both see the same original draw. The inner entry
    // must issue only, without recapturing or ending the outer stream lease.
    afw_probe::HandGeometryCapture nested;nested.ArmDirectory(out/"streamed-forwarded",true);
    bind();c->VSSetShader(streamVS.Get(),nullptr,0);c->PSSetShader(nullptr,nullptr,0);
    control.sequence=303;control.operation=Op::Arm;HR(nested.Control(control));
    unsigned observed=0,issued=0;
    auto driver=[&](ID3D11DeviceContext* context,UINT count,UINT start,INT base){++issued;context->DrawIndexed(count,start,base);};
    auto inlineEntry=[&](ID3D11DeviceContext* context,UINT count,UINT start,INT base){
        if(afw_draw_detail::ForwardNested<0>(driver,context,count,start,base))return;
        ++observed;nested.Observe(context,303,reinterpret_cast<uint64_t>(depth.Get()),true,123,draw);
        afw_draw_detail::Issue<0>(driver,context,count,start,base);nested.AfterDraw(context);
    };
    ++observed;nested.Observe(c.Get(),303,reinterpret_cast<uint64_t>(depth.Get()),true,123,draw);
    afw_draw_detail::Issue<0>(inlineEntry,c.Get(),3u,0u,0);
    Check(nested.Failure().empty(),nested.Failure().c_str());
    c->GSGetShader(&restoredGS,nullptr,nullptr);Check(bool(restoredGS),"forwarded hook ended outer stream early");
    nested.AfterDraw(c.Get());Check(observed==1&&issued==1&&!afw_probe::drawObserverDepth,"forwarded draw observed or issued twice");
    control.operation=Op::Ready;HR(nested.Control(control));control.operation=Op::Commit;HR(nested.Control(control));c->Flush();control.operation=Op::Poll;
    for(unsigned i=0;i<1000&&!nested.Saved();++i){HR(nested.Control(control));std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    Check(nested.Saved()==1,"forwarded stream capture did not drain");
    bytes=Read(out/"streamed-forwarded/sample-1.txt");meta.assign(bytes.begin(),bytes.end());
    Check(meta.find("draws=1")!=std::string::npos&&meta.find("stream_gpu_vertices=3")!=std::string::npos,"forwarded stream count mismatch");
    afw_probe::HandGeometryCapture noDraw;noDraw.ArmDirectory(out/"streamed-missing-draw",true);bind();c->VSSetShader(streamVS.Get(),nullptr,0);c->PSSetShader(nullptr,nullptr,0);
    control.sequence=301;control.operation=Op::Arm;HR(noDraw.Control(control));
    noDraw.Observe(c.Get(),301,reinterpret_cast<uint64_t>(depth.Get()),true,123,draw);noDraw.AfterDraw(c.Get());
    control.operation=Op::Ready;HR(noDraw.Control(control));control.operation=Op::Commit;HR(noDraw.Control(control));c->Flush();control.operation=Op::Poll;
    for(unsigned i=0;i<1000&&noDraw.Failure().empty();++i){noDraw.Control(control);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    Check(noDraw.Failure()=="hand_geometry_stream_gpu_count"&&noDraw.Saved()==0,"missing original draw certified as stream output");
    afw_probe::HandGeometryCapture cancelled;cancelled.ArmDirectory(out/"streamed-cancel",true);bind();c->VSSetShader(streamVS.Get(),nullptr,0);c->PSSetShader(nullptr,nullptr,0);
    control.sequence=302;control.operation=Op::Arm;HR(cancelled.Control(control));
    cancelled.Observe(c.Get(),302,reinterpret_cast<uint64_t>(depth.Get()),true,123,draw);control.operation=Op::Cancel;HR(cancelled.Control(control));
    c->GSGetShader(&restoredGS,nullptr,nullptr);c->SOGetTargets(1,&restoredSO);Check(!restoredGS&&!restoredSO,"cancel left stream bindings");
    // Genuine game GS/predication remain unsupported; fixing dispatch must
    // not silently certify partial or conditionally missing geometry.
    const char gameGSCode[]="struct V{float4 p:SV_POSITION;};[maxvertexcount(3)]void main(triangle V p[3],inout TriangleStream<V> o){o.Append(p[0]);o.Append(p[1]);o.Append(p[2]);}";
    ComPtr<ID3DBlob> gameGSBytes;HR(D3DCompile(gameGSCode,sizeof(gameGSCode)-1,nullptr,nullptr,nullptr,"main","gs_5_0",0,0,&gameGSBytes,&error));
    ComPtr<ID3D11GeometryShader> gameGS;HR(dev->CreateGeometryShader(gameGSBytes->GetBufferPointer(),gameGSBytes->GetBufferSize(),nullptr,&gameGS));
    D3D11_QUERY_DESC predDesc{D3D11_QUERY_OCCLUSION_PREDICATE,0};ComPtr<ID3D11Predicate> gamePredicate;HR(dev->CreatePredicate(&predDesc,&gamePredicate));
    c->Begin(gamePredicate.Get());c->End(gamePredicate.Get());
    for(unsigned stage=0;stage<2;++stage){
        afw_probe::HandGeometryCapture unsupported;const auto path=out/(stage?"game-predication":"game-gs");unsupported.ArmDirectory(path,true);
        bind();c->VSSetShader(streamVS.Get(),nullptr,0);control.sequence=310+stage;control.operation=Op::Arm;HR(unsupported.Control(control));
        if(stage)c->SetPredication(gamePredicate.Get(),FALSE);else c->GSSetShader(gameGS.Get(),nullptr,0);
        unsupported.Observe(c.Get(),control.sequence,reinterpret_cast<uint64_t>(depth.Get()),true,123,draw);
        Check(unsupported.Failure()=="hand_geometry_unsupported_stage_or_predication","unsupported original stage accepted");
        c->GSGetShader(&restoredGS,nullptr,nullptr);ComPtr<ID3D11Predicate> actualPredicate;BOOL actualValue=TRUE;c->GetPredication(&actualPredicate,&actualValue);
        Check(stage?(actualPredicate==gamePredicate&&actualValue==FALSE):restoredGS==gameGS,"failure changed original game state");
        bytes=Read(path/"failure-state.txt");meta.assign(bytes.begin(),bytes.end());
        Check(meta.find(stage?"rejected_stages=0,0,0,1":"rejected_stages=1,0,0,0")!=std::string::npos&&meta.find("rejected_stream_bound=0")!=std::string::npos,"rejected original state not identified");
        c->GSSetShader(nullptr,nullptr,0);c->SetPredication(nullptr,FALSE);
    }
    control.sequence=100;
    for(unsigned failure=0;failure<7;++failure){
        afw_probe::HandGeometryCapture bad;bad.ArmDirectory(out/("negative-"+std::to_string(failure)));bind();control.operation=Op::Arm;HR(bad.Control(control));
        auto candidate=draw;
        if(failure==0){candidate.kind=afw_probe::ObservedDraw::Kind::IndexedIndirect;bad.Observe(c.Get(),100,reinterpret_cast<uint64_t>(depth.Get()),true,123,candidate);}
        if(failure==1){control.sequence=101;control.operation=Op::Ready;Check(FAILED(bad.Control(control)),"wrong frame ready");control.sequence=100;}
        if(failure==2){control.operation=Op::Ready;Check(FAILED(bad.Control(control)),"empty player frame accepted");}
        if(failure==3){bad.Observe(c.Get(),100,reinterpret_cast<uint64_t>(depth.Get())+1,true,123,candidate);}
        if(failure==4){ID3D11ShaderResourceView* empty=nullptr;c->VSSetShaderResources(5,1,&empty);
            bad.Observe(c.Get(),100,reinterpret_cast<uint64_t>(depth.Get()),true,123,candidate);}
        if(failure==5){for(unsigned n=0;n<49;++n)bad.Observe(c.Get(),100,reinterpret_cast<uint64_t>(depth.Get()),true,123,candidate);}
        if(failure==6){HR(vs->SetPrivateData(afw_ui_capture::Bytecode,0,nullptr));
            bad.Observe(c.Get(),100,reinterpret_cast<uint64_t>(depth.Get()),true,123,candidate);
            Check(bad.Failure().find("draw1-vs-bytecode")!=std::string::npos,"required VS absence not named");}
        Check(!bad.Failure().empty(),"unsupported capture was certified");
        Check(std::filesystem::exists(out/("negative-"+std::to_string(failure))/"failure-state.txt"),"failure evidence lost");
    }
    c->ClearState();c->Flush();
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;HR(messages->GetMessage(i,nullptr,&size));std::vector<char> storage(size);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(messages->GetMessage(i,m,&size));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS checks="<<checks<<" originalDrawsOnly=1 statePreserved=1\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
