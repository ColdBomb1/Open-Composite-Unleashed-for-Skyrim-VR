#include "AFWCompactFeatureFixture.h"
#include "../src/AFWGpuWorkReplay.h"
#include "../src/AFWNativeResourceObserver.h"
#include "../src/AFWDrawObserver.h"
#include "../src/AFWComputeReadObserver.h"
using JSON=nlohmann::json;
using afw_gpu_replay::Recorder; using afw_gpu_replay::DrawScope; using afw_gpu_replay::ResourceScope; using afw_gpu_replay::active; using afw_gpu_replay::producer;
static void Observe(ID3D11DeviceContext* c,const afw_native_resource::Operation& op){ResourceScope s(c,op);}
static void CheckOpaqueList(ID3D11Device* d,ID3D11DeviceContext* c,bool sameDomain){
    Ptr<ID3D11DeviceContext> deferred;HR(d->CreateDeferredContext(0,&deferred),"opaque context");
    Ptr<ID3D11CommandList> list;HR(deferred->FinishCommandList(FALSE,&list),"opaque list");
    Recorder recorder;Check(recorder.Begin(c,true),"opaque begin");active=&recorder;producer=sameDomain;
    c->ExecuteCommandList(list.Get(),TRUE);active=nullptr;
    auto result=recorder.Finish({});
    Check(!result["complete"].get<bool>()&&result["failure"]=="nested_command_list"&&!result.contains("gpuMs"),"opaque list rejected in either domain");
}
static JSON Run(ID3D11Device* d,ID3D11DeviceContext* c,bool role,bool blend=false,bool mismatch=false,uint64_t budget=64*1024*1024,bool manual=true,unsigned streamMode=0){
    Includes inc;const std::string vsSource="float4 main(uint i:SV_VertexID):SV_Position { return float4(i==2?3:-1,i==1?3:-1,0,1); }";
    const std::string psSource="cbuffer P:register(b0){float4 color;};float4 main():SV_Target{return color;}";
    auto vc=Compile(inc,vsSource,-1,{},"vs_5_0"),pc=Compile(inc,psSource,-1,{},"ps_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;HR(d->CreateVertexShader(vc->GetBufferPointer(),vc->GetBufferSize(),nullptr,&vs),"VS");HR(d->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&ps),"PS");
    D3D11_TEXTURE2D_DESC td{};td.Width=64;td.Height=32;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint8_t> seed(64*32*4,51);D3D11_SUBRESOURCE_DATA initial{seed.data(),64*4,0};
    Ptr<ID3D11Texture2D> target;HR(d->CreateTexture2D(&td,blend?&initial:nullptr,&target),"target");Ptr<ID3D11RenderTargetView> view;HR(d->CreateRenderTargetView(target.Get(),nullptr,&view),"target view");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.Usage=D3D11_USAGE_DYNAMIC;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"CB");
    c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->PSSetConstantBuffers(0,1,cb.GetAddressOf());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->OMSetRenderTargets(1,view.GetAddressOf(),nullptr);
    D3D11_VIEWPORT vp{0,0,64,32,0,1};c->RSSetViewports(1,&vp);
    Check(afw_probe::DrawObserver::Attach(c,+[](ID3D11DeviceContext*,const afw_probe::ObservedDraw&){}),"draw hooks");
    Ptr<ID3D11BlendState> blendState;
    if(blend){D3D11_BLEND_DESC desc{};auto& r=desc.RenderTarget[0];r.BlendEnable=TRUE;r.SrcBlend=D3D11_BLEND_SRC_ALPHA;r.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;r.BlendOp=D3D11_BLEND_OP_ADD;
        r.SrcBlendAlpha=D3D11_BLEND_ONE;r.DestBlendAlpha=D3D11_BLEND_ZERO;r.BlendOpAlpha=D3D11_BLEND_OP_ADD;r.RenderTargetWriteMask=15;HR(d->CreateBlendState(&desc,&blendState),"blend");c->OMSetBlendState(blendState.Get(),nullptr,~0u);}
    Recorder recorder;Check(recorder.Begin(c,role,budget),"begin");active=&recorder;producer=role;
    Ptr<ID3D11Buffer> streamBuffer;Ptr<ID3D11ShaderResourceView> streamSRV;Ptr<ID3D11GeometryShader> streamShader;
    if(streamMode){const D3D11_SO_DECLARATION_ENTRY declaration{0,"SV_Position",0,0,4,0};const UINT stride=16;
        HR(d->CreateGeometryShaderWithStreamOutput(vc->GetBufferPointer(),vc->GetBufferSize(),&declaration,1,&stride,1,0,nullptr,&streamShader),"SO shader");
        std::array<float,64> seed{};D3D11_BUFFER_DESC desc{};desc.ByteWidth=sizeof(seed);desc.BindFlags=D3D11_BIND_STREAM_OUTPUT|D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{seed.data()};HR(d->CreateBuffer(&desc,&init,&streamBuffer),"SO buffer");
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};view.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;view.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;view.Buffer.NumElements=16;
        HR(d->CreateShaderResourceView(streamBuffer.Get(),&view,&streamSRV),"SO read view");c->GSSetShader(streamShader.Get(),nullptr,0);
    }
    const float zero[4]{};afw_native_resource::Operation clear{afw_native_resource::Kind::ClearColor};clear.view=view.Get();clear.data=zero;
    if(!blend){if(manual){ResourceScope s(c,clear);c->ClearRenderTargetView(view.Get(),zero);}else c->ClearRenderTargetView(view.Get(),zero);}
    for(unsigned i=0;i<3;++i){
        if(streamMode){const UINT offset=(1+i*3)*16;c->SOSetTargets(1,streamBuffer.GetAddressOf(),&offset);
            if(streamMode==1)afw_gpu_replay::KnownStreamTargets(c,1,streamBuffer.GetAddressOf(),&offset);}
        D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(cb.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m),"map");const float color[4]{float(i)/3,.5f,.25f,blend?.25f:1.f};memcpy(m.pData,color,16);
        afw_native_resource::Operation unmap{afw_native_resource::Kind::Unmap};unmap.destination=cb.Get();if(manual)Observe(c,unmap);c->Unmap(cb.Get(),0);
        if(manual){DrawScope s(c,{.kind=1,.count=3});c->Draw(3,0);}else c->Draw(3,0);
    }
    c->SOSetTargets(0,nullptr,nullptr);c->GSSetShader(nullptr,nullptr,0);afw_gpu_replay::KnownStreamTargets(c,0,nullptr,nullptr);
    c->OMSetRenderTargets(0,nullptr,nullptr);
    std::string csSource="Texture2D<float4> source:register(t0);Buffer<float4> geometry:register(t1);RWTexture2D<float4> target:register(u0);[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){target[id.xy]=source.Load(int3(id.xy,0))*float4(.75,1,1,1)";
    csSource+=streamMode?"+geometry[1+id.x%9]*.1;}":";}";
    const auto csCode=Compile(inc,csSource,-1,{});
    Ptr<ID3D11ComputeShader> cs;HR(d->CreateComputeShader(csCode->GetBufferPointer(),csCode->GetBufferSize(),nullptr,&cs),"CS");
    auto postDesc=td;postDesc.BindFlags=D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE;Ptr<ID3D11Texture2D> post;
    HR(d->CreateTexture2D(&postDesc,nullptr,&post),"post");Ptr<ID3D11UnorderedAccessView> uav;HR(d->CreateUnorderedAccessView(post.Get(),nullptr,&uav),"UAV");
    Ptr<ID3D11ShaderResourceView> srv;HR(d->CreateShaderResourceView(target.Get(),nullptr,&srv),"SRV");c->CSSetShader(cs.Get(),nullptr,0);c->CSSetShaderResources(0,1,srv.GetAddressOf());c->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);
    if(streamMode)c->CSSetShaderResources(1,1,streamSRV.GetAddressOf());
    if(manual){afw_gpu_replay::DispatchScope s(c,8,4,1);c->Dispatch(8,4,1);}else c->Dispatch(8,4,1);c->ClearState();
    const uint8_t patch[4]{7,13,23,255};D3D11_BOX box{3,2,0,4,3,1};afw_native_resource::Operation update{afw_native_resource::Kind::Update};update.destination=post.Get();update.data=patch;update.box=&box;update.rowPitch=4;update.depthPitch=4;
    if(manual){ResourceScope s(c,update);c->UpdateSubresource(post.Get(),0,&box,patch,4,4);}else c->UpdateSubresource(post.Get(),0,&box,patch,4,4);
    Ptr<ID3D11Texture2D> final;HR(d->CreateTexture2D(&td,nullptr,&final),"final");afw_native_resource::Operation copy{afw_native_resource::Kind::Copy};copy.source=post.Get();copy.destination=final.Get();
    if(manual){ResourceScope s(c,copy);c->CopyResource(final.Get(),post.Get());}else c->CopyResource(final.Get(),post.Get());
    active=nullptr;if(mismatch)c->CopyResource(final.Get(),target.Get());
    auto r=recorder.Finish({target.Get(),final.Get()},3);
    if(mismatch||budget<8192||streamMode==2){Check(!r["complete"].get<bool>()&&!r.contains("gpuMs"),"invalid workload has no timing claim");return r;}
    Check(r["complete"]==true,"exact GPU replay and timing");Check(r["draws"]==3&&r["dispatches"]==1,"complete workload count");
    Check(r["gpuMs"].size()==3&&r["medianGpuMs"].get<double>()>0,"timestamps present");return r;
}
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp report");Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Check(afw_native_resource::Observer::Attach(c.Get(),+[](ID3D11DeviceContext*,const afw_native_resource::Operation&){}),"resource hooks");
    Check(afw_probe::ComputeReadObserver::Attach(c.Get(),+[](ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){}),"compute hooks");
    {DrawScope draw(c.Get(),{});afw_gpu_replay::DispatchScope dispatch(c.Get(),1,1,1);
        afw_native_resource::Operation op{afw_native_resource::Kind::CommandList};ResourceScope resource(c.Get(),op);
        Check(!afw_gpu_replay::issueDepth,"inactive probe has no nesting work");}
    Ptr<ID3D11InfoQueue> info;d.As(&info);auto native=Run(d.Get(),c.Get(),false),owned=Run(d.Get(),c.Get(),true);
    auto blended=Run(d.Get(),c.Get(),true,true);auto rejected=Run(d.Get(),c.Get(),true,false,true);auto limited=Run(d.Get(),c.Get(),true,false,false,128);
    auto hooked=Run(d.Get(),c.Get(),true,false,false,64*1024*1024,false);
    auto stream=Run(d.Get(),c.Get(),true,false,false,64*1024*1024,false,1);
    Check(stream["streamDraws"]==3,"every SO draw retained");
    auto unknownStream=Run(d.Get(),c.Get(),true,false,false,64*1024*1024,false,2);
    Check(unknownStream["failure"]=="stream_output_untracked","unknown SO offsets reject timing");
    {Recorder recorder;Check(recorder.Begin(c.Get(),true),"automatic budget");auto budget=recorder.Finish({});
        Check(budget["automaticResourceBudget"]==true&&budget["resourceLimit"].get<uint64_t>()>0&&budget["resourceLimit"].get<uint64_t>()<=10ull*1024*1024*1024,"bounded automatic budget");}
    CheckOpaqueList(d.Get(),c.Get(),true);CheckOpaqueList(d.Get(),c.Get(),false);
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&size);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"debug warnings");std::ofstream(argv[2])<<JSON({{"passed",true},{"native",native},{"producer",owned},{"blended",blended},
        {"hooked",hooked},{"stream",stream},{"unknownStreamRejected",true},{"automaticBudgetTested",true},{"opaqueListsRejected",true},{"badPixelsRejected",!rejected["complete"].get<bool>()},{"budgetRejected",!limited["complete"].get<bool>()},{"debugWarnings",warnings}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}

