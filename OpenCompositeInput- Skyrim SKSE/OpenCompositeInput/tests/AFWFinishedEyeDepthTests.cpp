#define AFW_DEPTH_SHADER_HELPERS_ONLY
#include "AFWDepthShaderTests.cpp"
#include <d3d11sdklayers.h>
#include <memory>

// Exercise original white Utility MRT output, ranged b7 restoration and
// fail-closed target/shader/state guards through the live prepass router.
static void DepthGuards(ID3D11Device* device){
    Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);Ptr<ID3D11DeviceContext1> c1;Check(SUCCEEDED(c.As(&c1)),"context1");
    auto hr=[](HRESULT h){Check(SUCCEEDED(h),"depth guard D3D failure");};
    const char shader[]=R"(
cbuffer AFWDepthUtilityEyeV1:register(b7){uint4 Control;};
struct V{float4 p:SV_POSITION;uint eye:TEXCOORD0;};
V vs(uint vertex:SV_VertexID,uint instance:SV_InstanceID){V o;uint eye=Control.x==0x41465736&&Control.w?Control.z:instance;
float2 p=float2(vertex==1?.8:-.8,vertex==2?.8:-.8);o.p=float4(p.x*.5+(eye?.5:-.5),p.y,.4,1);o.eye=eye;return o;}
float4 ps(V v):SV_TARGET{if(Control.x==0x41465736&&Control.w&&Control.z!=v.eye)discard;return 1;}
)";
    Ptr<ID3DBlob> vb,pb,error;hr(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"vs","vs_5_0",0,0,&vb,&error));hr(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"ps","ps_5_0",0,0,&pb,&error));
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;hr(device->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs));hr(device->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps));
    Check(afw_engine::TagDepthEye(vs.Get(),vb->GetBufferPointer(),vb->GetBufferSize())&&afw_engine::TagDepthEye(ps.Get(),pb->GetBufferPointer(),pb->GetBufferSize()),"depth shader tags");
    auto buffer=[&](UINT bytes,UINT flags){D3D11_BUFFER_DESC d{};d.ByteWidth=bytes;d.BindFlags=flags;Ptr<ID3D11Buffer> b;hr(device->CreateBuffer(&d,nullptr,&b));return b;};
    auto sentinel=buffer(512,D3D11_BIND_CONSTANT_BUFFER);const UINT disabled[128]{};c->UpdateSubresource(sentinel.Get(),0,nullptr,disabled,0,0);
    D3D11_TEXTURE2D_DESC td{};td.Width=64;td.Height=48;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> depth,shadow;hr(device->CreateTexture2D(&td,nullptr,&depth));hr(device->CreateTexture2D(&td,nullptr,&shadow));
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    Ptr<ID3D11DepthStencilView> dsv,shadowDSV;hr(device->CreateDepthStencilView(depth.Get(),&vd,&dsv));hr(device->CreateDepthStencilView(shadow.Get(),&vd,&shadowDSV));
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;Ptr<ID3D11Texture2D> color,read;
    Ptr<ID3D11RenderTargetView> rtv;hr(device->CreateTexture2D(&td,nullptr,&color));hr(device->CreateRenderTargetView(color.Get(),nullptr,&rtv));
    td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;td.BindFlags=0;hr(device->CreateTexture2D(&td,nullptr,&read));
    auto pixels=[&](){c->CopyResource(read.Get(),color.Get());D3D11_MAPPED_SUBRESOURCE m{};hr(c->Map(read.Get(),0,D3D11_MAP_READ,0,&m));std::vector<uint32_t> p(64*48);
        for(UINT y=0;y<48;++y)std::memcpy(p.data()+y*64,static_cast<const char*>(m.pData)+y*m.RowPitch,64*4);c->Unmap(read.Get(),0);return p;};
    D3D11_DEPTH_STENCIL_DESC sd{};sd.DepthEnable=TRUE;sd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;sd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
    Ptr<ID3D11DepthStencilState> ds;hr(device->CreateDepthStencilState(&sd,&ds));
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> rs;hr(device->CreateRasterizerState(&rd,&rs));
    auto bind=[&](){c->OMSetRenderTargets(1,rtv.GetAddressOf(),dsv.Get());c->OMSetDepthStencilState(ds.Get(),0);c->RSSetState(rs.Get());D3D11_VIEWPORT vp{0,0,64,48,0,1};c->RSSetViewports(1,&vp);
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetInputLayout(nullptr);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        UINT first=16,length=16;c1->VSSetConstantBuffers1(7,1,sentinel.GetAddressOf(),&first,&length);c1->PSSetConstantBuffers1(7,1,sentinel.GetAddressOf(),&first,&length);
        const float clear[]{.125f,.25f,.5f,1};c->ClearRenderTargetView(rtv.Get(),clear);c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,1,0);};
    bind();const auto background=pixels();c->DrawInstanced(3,2,0,0);const auto reference=pixels();
    Check(std::count(reference.begin(),reference.end(),0xffffffffu)>100,"empty white prepass fixture");
    afw_probe::FinishedEyeGeometry collector;afw_finished_geometry::RequestV1 request;request.context=c.Get();request.mainDepth=depth.Get();request.sequence=20;
    afw_finished_geometry::ResultV1 result;auto arm=[&](UINT eye){bind();request.sourceEye=eye;request.operation=afw_finished_geometry::Operation::BeginSelectedEyeDepth;hr(collector.Control(request,result));};
    afw_probe::ObservedDraw draw;draw.kind=afw_probe::ObservedDraw::Kind::Instanced;draw.count=3;draw.instances=2;
    unsigned issues=0;static unsigned* issued=nullptr;issued=&issues;
    draw.original=reinterpret_cast<uintptr_t>(+[](ID3D11DeviceContext* ctx,UINT count,UINT instances,UINT start,UINT first){++*issued;ctx->DrawInstanced(count,instances,start,first);});
    auto observe=[&](bool player=true){collector.ObserveDepth(c.Get(),request.sequence-1u,reinterpret_cast<uint64_t>(depth.Get()),player,draw);};
    auto restored=[&](){Ptr<ID3D11Buffer> b;UINT first=0,length=0;c1->VSGetConstantBuffers1(7,1,&b,&first,&length);Check(b==sentinel&&first==16&&length==16,"VS b7 range changed");
        b.Reset();c1->PSGetConstantBuffers1(7,1,&b,&first,&length);Check(b==sentinel&&first==16&&length==16,"PS b7 range changed");};
    for(UINT kind=0;kind<2;++kind){Ptr<ID3D11Buffer> indices;
        if(kind){const UINT values[]{0,1,2};D3D11_BUFFER_DESC d{};d.ByteWidth=sizeof(values);d.BindFlags=D3D11_BIND_INDEX_BUFFER;D3D11_SUBRESOURCE_DATA data{values,0,0};hr(device->CreateBuffer(&d,&data,&indices));c->IASetIndexBuffer(indices.Get(),DXGI_FORMAT_R32_UINT,0);
            draw.kind=afw_probe::ObservedDraw::Kind::IndexedInstanced;draw.original=reinterpret_cast<uintptr_t>(+[](ID3D11DeviceContext* ctx,UINT count,UINT instances,UINT start,INT base,UINT first){++*issued;ctx->DrawIndexedInstanced(count,instances,start,base,first);});}
        for(UINT eye=0;eye<2;++eye){arm(eye);Check(collector.Restored(c.Get()),"armed idle collector not restored");observe();Check(collector.DepthLease(),"matching MRT prepass not selected");Check(!collector.Restored(c.Get()),"active collector lease reported restored");Check(collector.IssueSelected(c.Get(),draw),"depth dispatch");collector.AfterDraw(c.Get());restored();Check(collector.Restored(c.Get()),"ended collector lease not restored");
        const auto actual=pixels();for(size_t i=0;i<actual.size();++i)Check(actual[i]==(((i%64>=32)==bool(eye))?reference[i]:background[i]),"white Utility MRT source changed or partner rendered");}
    }
    Check(issues==4,"original depth draw issued more than once");
    c->IASetIndexBuffer(nullptr,DXGI_FORMAT_R32_UINT,0);draw.kind=afw_probe::ObservedDraw::Kind::Instanced;
    draw.original=reinterpret_cast<uintptr_t>(+[](ID3D11DeviceContext* ctx,UINT count,UINT instances,UINT start,UINT first){++*issued;ctx->DrawInstanced(count,instances,start,first);});
    for(UINT eye=0;eye<2;++eye){arm(eye);
        UINT selectedEye=2,selectedSequence=0;
        Check(collector.ReadFrame(c.Get(),request.sequence-1,selectedEye,selectedSequence)&&selectedEye==eye&&selectedSequence==request.sequence,"upcoming pipeline identity");
        Check(collector.ReadFrame(c.Get(),request.sequence,selectedEye,selectedSequence),"published pipeline identity");
        Check(!collector.ReadFrame(c.Get(),request.sequence-2,selectedEye,selectedSequence)&&!collector.ReadFrame(c.Get(),request.sequence+1,selectedEye,selectedSequence),"unrelated pipeline frame accepted");
        c->PSSetShader(nullptr,nullptr,0);observe();Check(collector.DepthLease(),"null PS Utility contract rejected");Check(collector.IssueSelected(c.Get(),draw),"null PS depth dispatch");collector.AfterDraw(c.Get());restored();}
    auto rejected=[&](auto change){arm(0);change();observe();Check(!collector.DepthLease()&&collector.IssuedInstances(c.Get(),2)==2,"unsafe depth reduction");restored();};
    rejected([&]{c->OMSetRenderTargets(1,rtv.GetAddressOf(),shadowDSV.Get());});
    rejected([&]{c->OMSetDepthStencilState(nullptr,0);});
    rejected([&]{auto d=sd;d.StencilEnable=TRUE;d.StencilReadMask=d.StencilWriteMask=255;d.FrontFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_COMPARISON_ALWAYS};d.BackFace=d.FrontFace;
        Ptr<ID3D11DepthStencilState> s;hr(device->CreateDepthStencilState(&d,&s));c->OMSetDepthStencilState(s.Get(),0);});
    rejected([&]{auto d=rd;d.ScissorEnable=TRUE;Ptr<ID3D11RasterizerState> s;hr(device->CreateRasterizerState(&d,&s));c->RSSetState(s.Get());});
    rejected([&]{D3D11_VIEWPORT vp{0,0,32,48,0,1};c->RSSetViewports(1,&vp);});
    rejected([&]{draw.instances=1;});draw.instances=2;
    rejected([&]{draw.firstInstance=1;});draw.firstInstance=0;
    arm(0);observe();draw.original=0;Check(!collector.IssueSelected(c.Get(),draw),"missing original pointer accepted");restored();
    request.operation=afw_finished_geometry::Operation::GetDepth;Check(FAILED(collector.Control(request,result)),"failed dispatch receipt accepted");
    arm(1);observe(false);Check(!collector.DepthLease(),"unrelated Utility ancestry selected");
    arm(1);observe();Check(collector.DepthLease(),"cancel fixture not armed");
    request.operation=afw_finished_geometry::Operation::Cancel;hr(collector.Control(request,result));Check(!collector.WantsDepth(c.Get()),"cancel kept depth mode");
    UINT eye=2,sequence=0;Check(!collector.ReadFrame(c.Get(),request.sequence,eye,sequence),"cancel kept pipeline identity");
    restored();Check(!collector.DepthLease(),"cancel left selected eye bound");
    c->ClearState();std::cout<<"PASS original white Utility MRT source exact; partner empty; null PS; ranged CB restoration; single original issuance; reset and target/state/draw guards\n";
}

int main(int argc,char** argv)try{
    Check(argc==4,"usage: installedShaders V54ArtifactRoot hardware|warp");Includes native,patched;native.installed=patched.installed=argv[1];
    native.overlay=std::filesystem::path(argv[2])/"native";patched.overlay=argv[1];
    Ptr<ID3D11Device> device;Check(SUCCEEDED(D3D11CreateDevice(nullptr,std::string(argv[3])=="hardware"?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,nullptr)),"device");
    auto collector=std::make_unique<afw_probe::FinishedEyeGeometry>();DepthPixels(device.Get(),native,patched,collector.get());DepthGuards(device.Get());
    Ptr<ID3D11InfoQueue> messages;Check(SUCCEEDED(device.As(&messages)),"info queue");
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());messages->GetMessage(i,m,&size);Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"FINISHED DEPTH PASS realInstalledShaders=1 physicalEyes=2 packedGrid=64x48 beforeWorldSequence=1 afterWorldSequence=1 sourceDepthExact=1 sourceMRTExact=1 partnerEmpty=1 cbRangesRestored=1 noD3DWarnings=1\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
