#define AFW_DEPTH_SHADER_HELPERS_ONLY
#include "AFWDepthShaderTests.cpp"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWRenderOnly.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePipelineContract.h"
#include <d3d11sdklayers.h>
#include <memory>

static void Schedules(){
    using namespace afw_render_only;Schedule s;UINT seq=1;
    for(UINT i=0;i<Schedule::Block*Schedule::Phases;++i){
        Check(s.Phase()==i/Schedule::Block&&s.Current()==Schedule::At(i/Schedule::Block),"phase policy mismatch");
        s.Source(seq,0,false);Check(!s.Upload(seq,0)&&!s.Output(seq,0,true)&&s.Frames()==i,"ineligible pair counted");++seq;
        s.Source(seq,0,true);Check(!s.Upload(seq,1),"reversed upload accepted");
        Check(s.Upload(seq,0)&&!s.Upload(seq,0)&&!s.Output(seq,1,true),"duplicate/reversed pair accepted");
        Check(!s.Output(seq,0,true),"half pair counted");s.Source(seq,1,true);
        Check(s.Upload(seq,1)&&s.Output(seq,1,true)&&s.Frames()==i+1,"complete pair rejected");
        Check(!s.Output(seq,1,true),"duplicate pair counted");++seq;
    }
    Check(s.Complete()&&s.Current()==Mode::Native,"completed experiment did not restore native");
    s.Source(seq,0,true);Check(!s.Upload(seq,0),"completed budget still sampled");
    std::cout<<"RENDER SCHEDULE PASS balancedPhases=6 completePairs=3072 pause=1 uploadOrder=1 duplicateRejected=1 nativeAfterCompletion=1\n";
    using namespace afw_finished_pipeline;ReceiptV2 r;r.frame.complete=r.frame.restored=r.frame.depthCalls=r.frame.worldCalls=1;
    r.depthClosed=r.depthObserverReady=1;
    Check(DepthCertified(r),"empty observed prepass rejected");
    r.depthScopes=1;r.depthQualified=r.depthMono=r.frame.depthConfirmed=12;Check(DepthCertified(r),"selected depth rejected");
    for(UINT i=0;i<9;++i){auto bad=r;
        if(i==0)bad.depthClosed=0;if(i==1)bad.depthObserverReady=0;if(i==2)bad.depthScopes=0;
        if(i==3)--bad.depthMono;if(i==4)bad.depthRejected=1;if(i==5)bad.depthFailures=1;
        if(i==6)bad.frame.depthConfirmed=0;if(i==7)bad.frame.restored=0;if(i==8)bad.frame.failures=1;
        Check(!DepthCertified(bad),"bad depth observation certified");}
    std::cout<<"DEPTH RECEIPT PASS emptyEligiblePrepass=1 missingObserverRejected=1 missedSelectedDrawRejected=1 restorationRequired=1\n";
}
static std::vector<uint32_t> Pixels(ID3D11DeviceContext* c,ID3D11Texture2D* texture){
    Ptr<ID3D11Device> d;c->GetDevice(&d);D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);
    td.Usage=D3D11_USAGE_STAGING;td.BindFlags=0;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;Check(SUCCEEDED(d->CreateTexture2D(&td,nullptr,&staging)),"staging");
    c->CopyResource(staging.Get(),texture);D3D11_MAPPED_SUBRESOURCE m{};
    Check(SUCCEEDED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)),"readback");
    std::vector<uint32_t> pixels(td.Width*td.Height);
    for(UINT y=0;y<td.Height;++y)std::memcpy(pixels.data()+y*td.Width,static_cast<char*>(m.pData)+y*m.RowPitch,td.Width*4);
    c->Unmap(staging.Get(),0);return pixels;
}
static void PartnerOutput(ID3D11Device* device){
    using namespace afw_render_only;Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);Partner partner;
    for(auto declaration:{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB}){
        D3D11_TEXTURE2D_DESC td{};td.Width=37;td.Height=29;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_R8G8B8A8_TYPELESS;td.BindFlags=D3D11_BIND_RENDER_TARGET;
        Ptr<ID3D11Texture2D> dst;Check(SUCCEEDED(device->CreateTexture2D(&td,nullptr,&dst)),"destination");
        D3D11_RENDER_TARGET_VIEW_DESC vd{};vd.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;vd.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        Ptr<ID3D11RenderTargetView> sentinel;Check(SUCCEEDED(device->CreateRenderTargetView(dst.Get(),&vd,&sentinel)),"sentinel");
        c->OMSetRenderTargets(1,sentinel.GetAddressOf(),nullptr);D3D11_VIEWPORT vp{3,2,20,18,0,1};c->RSSetViewports(1,&vp);
        const float blue[]{0,.25f,.5f,1};c->ClearRenderTargetView(sentinel.Get(),blue);const auto original=Pixels(c.Get(),dst.Get());
        Check(partner.Write(c.Get(),dst.Get(),declaration,1,Mode::Blank),"blank write");
        auto pixels=Pixels(c.Get(),dst.Get());Check(pixels[0]==0xff000000u,"blank texel uninitialized");
        for(size_t i=1;i<pixels.size();++i)Check(pixels[i]==original[i],"blank touched full partner image");
        UINT allocations=partner.Allocations();for(UINT i=0;i<10;++i)Check(partner.Write(c.Get(),dst.Get(),declaration,1,Mode::Blank),"blank reuse");
        Check(allocations==partner.Allocations(),"blank allocation every frame");
        Check(partner.Write(c.Get(),dst.Get(),declaration,1,Mode::Solid),"solid write");pixels=Pixels(c.Get(),dst.Get());
        Check(pixels.front()!=0xff000000u&&pixels.front()!=original.front(),"solid empty");
        for(auto pixel:pixels)Check(pixel==pixels.front(),"solid didn't initialize full native image");
        allocations=partner.Allocations();for(UINT i=0;i<10;++i)Check(partner.Write(c.Get(),dst.Get(),declaration,1,Mode::Solid),"solid reuse");
        Check(allocations==partner.Allocations(),"RTV allocation every frame");
        Ptr<ID3D11RenderTargetView> bound;c->OMGetRenderTargets(1,&bound,nullptr);UINT n=1;D3D11_VIEWPORT actual{};c->RSGetViewports(&n,&actual);
        Check(bound==sentinel&&n==1&&actual.TopLeftX==3&&actual.Width==20,"partner altered rendering bindings");
        Check(!partner.Write(c.Get(),dst.Get(),declaration,1,Mode::Native)&&!partner.Write(c.Get(),dst.Get(),DXGI_FORMAT_R32_FLOAT,1,Mode::Solid),"bad partner mode/format accepted");
        c->ClearState();
    }
    std::cout<<"PARTNER OUTPUT PASS blankTexelOnly=1 guardPixelsExact=1 solidNativeGrid=1 cachedAllocations=1 unchangedBindings=1 UNORMAndSRGB=1\n";
}
static void PlayerColor(ID3D11Device* device){
    Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);Ptr<ID3D11DeviceContext1> c1;Check(SUCCEEDED(c.As(&c1)),"context1");
    const char shader[]=R"(
cbuffer AFWEngineEyeV1:register(b7){uint4 Control;};
struct V{float4 p:SV_POSITION;uint eye:TEXCOORD0;};
V vs(uint vertex:SV_VertexID,uint instance:SV_InstanceID){V o;uint eye=Control.x==0x41465736&&Control.w?Control.z:instance;
float2 p=float2(vertex==1?.8:-.8,vertex==2?.8:-.8);o.p=float4(p.x*.5+(eye?.5:-.5),p.y,.4,1);o.eye=eye;return o;}
float4 ps(V v):SV_TARGET{if(Control.x==0x41465736&&Control.w&&Control.z!=v.eye)discard;return v.eye?float4(0,1,0,1):float4(1,0,0,1);}
)";
    Ptr<ID3DBlob> vb,pb,error;Check(SUCCEEDED(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"vs","vs_5_0",0,0,&vb,&error))&&
        SUCCEEDED(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"ps","ps_5_0",0,0,&pb,&error)),"fixture compile");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    Check(SUCCEEDED(device->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs))&&SUCCEEDED(device->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps)),"fixture shaders");
    afw_engine::TagShader(vs.Get(),vb->GetBufferPointer(),vb->GetBufferSize());afw_engine::TagShader(ps.Get(),pb->GetBufferPointer(),pb->GetBufferSize());
    // Deliberately omit vertex bytecode/SO metadata: the render-only path must
    // select original material shaders without asking for capture metadata.
    D3D11_TEXTURE2D_DESC td{};td.Width=64;td.Height=48;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.BindFlags=D3D11_BIND_RENDER_TARGET;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    Ptr<ID3D11Texture2D> color,depth;Ptr<ID3D11RenderTargetView> rtv;Ptr<ID3D11DepthStencilView> dsv;
    Check(SUCCEEDED(device->CreateTexture2D(&td,nullptr,&color))&&SUCCEEDED(device->CreateRenderTargetView(color.Get(),nullptr,&rtv)),"color");
    td.BindFlags=D3D11_BIND_DEPTH_STENCIL;td.Format=DXGI_FORMAT_R24G8_TYPELESS;Check(SUCCEEDED(device->CreateTexture2D(&td,nullptr,&depth)),"depth");
    D3D11_DEPTH_STENCIL_VIEW_DESC dd{};dd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    Check(SUCCEEDED(device->CreateDepthStencilView(depth.Get(),&dd,&dsv)),"depth view");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> rs;Check(SUCCEEDED(device->CreateRasterizerState(&rd,&rs)),"raster");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=512;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;const UINT disabled[128]{};D3D11_SUBRESOURCE_DATA initial{disabled,0,0};
    Ptr<ID3D11Buffer> sentinel,indices;Check(SUCCEEDED(device->CreateBuffer(&bd,&initial,&sentinel)),"sentinel constants");
    const UINT values[]{0,1,2};bd.ByteWidth=sizeof(values);bd.BindFlags=D3D11_BIND_INDEX_BUFFER;initial={values,0,0};Check(SUCCEEDED(device->CreateBuffer(&bd,&initial,&indices)),"indices");
    auto bind=[&]{c->OMSetRenderTargets(1,rtv.GetAddressOf(),dsv.Get());c->RSSetState(rs.Get());D3D11_VIEWPORT v{0,0,64,48,0,1};c->RSSetViewports(1,&v);
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->IASetIndexBuffer(indices.Get(),DXGI_FORMAT_R32_UINT,0);
        UINT first=16,length=16;c1->VSSetConstantBuffers1(7,1,sentinel.GetAddressOf(),&first,&length);c1->PSSetConstantBuffers1(7,1,sentinel.GetAddressOf(),&first,&length);
        const float blue[]{0,0,1,1};c->ClearRenderTargetView(rtv.Get(),blue);c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,1,0);};
    bind();const auto background=Pixels(c.Get(),color.Get());c->DrawIndexedInstanced(3,2,0,0,0);const auto native=Pixels(c.Get(),color.Get());
    auto collector=std::make_unique<afw_probe::FinishedEyeGeometry>();afw_finished_geometry::RequestV1 q;q.context=c.Get();q.mainDepth=depth.Get();q.sequence=40;
    afw_finished_geometry::ResultV1 result;afw_probe::ObservedDraw draw;draw.kind=afw_probe::ObservedDraw::Kind::IndexedInstanced;draw.count=3;draw.instances=2;
    static UINT issued=0;issued=0;draw.original=reinterpret_cast<uintptr_t>(+[](ID3D11DeviceContext* ctx,UINT n,UINT instances,UINT first,INT base,UINT start){++issued;ctx->DrawIndexedInstanced(n,instances,first,base,start);});
    for(UINT eye=0;eye<2;++eye){bind();q.sourceEye=eye;q.operation=afw_finished_geometry::Operation::BeginSelectedEyeRenderOnly;
        Check(collector->Control(q,result)==S_OK,"arm player render only");
        collector->Observe(c.Get(),40,reinterpret_cast<uint64_t>(depth.Get()),true,123,draw);
        Check(!collector->Failed()&&collector->IssueSelected(c.Get(),draw),"original player selection");collector->AfterDraw(c.Get());collector->FinishDraw(c.Get());
        q.operation=afw_finished_geometry::Operation::Get;Check(collector->Control(q,result)==S_OK&&result.count==1&&!result.vertices&&!result.draws,"geometry retention in render only");
        const auto actual=Pixels(c.Get(),color.Get());for(size_t i=0;i<actual.size();++i)Check(actual[i]==(((i%64>=32)==bool(eye))?native[i]:background[i]),"player real-eye colors changed or partner rendered");
        Ptr<ID3D11Buffer> saved;UINT first=0,length=0;c1->VSGetConstantBuffers1(7,1,&saved,&first,&length);Check(saved==sentinel&&first==16&&length==16&&collector->Restored(c.Get()),"selected CB range not restored");
        std::array<ID3D11Buffer*,4> outputs{};c->SOGetTargets(4,outputs.data());for(auto* buffer:outputs){Check(!buffer,"stream output bound");if(buffer)buffer->Release();}
        Check(!afw_geometry::Stream::Cached(vs.Get()),"SO shader compiled");
        q.operation=afw_finished_geometry::Operation::Cancel;Check(collector->Control(q,result)==S_OK,"cancel");
    }
    Check(issued==2,"player draw issued more than once");c->ClearState();
    std::cout<<"RENDER PLAYER PASS physicalEyes=2 sourcePixelsExact=1 partnerEmpty=1 originalShader=1 noGeometryRetention=1 noSOBytecode=1 singleIssuance=1 rangedCBRestored=1\n";
}
int main(int argc,char** argv)try{
    Check(argc==2,"usage: hardware|warp");Schedules();Ptr<ID3D11Device> device;
    Check(SUCCEEDED(D3D11CreateDevice(nullptr,std::string(argv[1])=="hardware"?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,nullptr)),"debug device");
    PartnerOutput(device.Get());PlayerColor(device.Get());Ptr<ID3D11InfoQueue> messages;Check(SUCCEEDED(device.As(&messages)),"info queue");
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());messages->GetMessage(i,m,&size);Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"RENDER ONLY PASS noD3DWarnings=1\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
