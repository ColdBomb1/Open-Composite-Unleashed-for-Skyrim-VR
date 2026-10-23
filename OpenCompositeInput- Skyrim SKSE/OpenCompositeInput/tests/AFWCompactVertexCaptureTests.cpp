#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactVertexCapture.h"
using JSON=nlohmann::json;
static const char* source=R"(
struct V {float4 p:SV_Position;float4 uv:TEXCOORD0;float4 color:COLOR0;float clip:SV_ClipDistance0;float cull:SV_CullDistance0;};
#ifdef VSHADER
V main(float2 p:POSITION,float4 color:COLOR0,uint inst:SV_InstanceID){
#ifdef AFW_COMPACT_EYE
uint eye=AFW_COMPACT_EYE;uint object=inst;
#else
uint eye=inst%2;uint object=inst/2;
#endif
V v;precise float x=p.x*.5+(eye==0?-.5:.5);
v.p=float4(x,p.y,.125+object*.03125,1);v.uv=float4(p.x,p.y,eye,object);v.color=color;
#ifdef BROKEN
v.uv.x+=.01;
#endif
v.clip=p.x+.8;v.cull=p.y+.7;return v;}
#else
float4 main(V v):SV_Target{return v.color;}
#endif
)";
static afw_compact_trial::Program Program(ID3D11Device* d,Ptr<ID3D11VertexShader>& native,bool broken=false){
    afw_compact_trial::Program p;p.nativeRasterCoordinates=true;Includes inc;
    auto code=Compile(inc,source,-1,{{"VSHADER","1"}},"vs_5_0");p.original.assign(Bytes(code.Get()).begin(),Bytes(code.Get()).end());
    HR(d->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&native),"native VS");
    afw_compact_shader::Key key;key.stage=afw_compact_shader::Stage::Vertex;
    Check(afw_compact_shader::Hash(p.original,key.nativeCode),"hash");key.compiler=key.sourceTree=key.recipe=key.nativeCode;
    for(UINT eye=0;eye<2;++eye){std::vector<D3D_SHADER_MACRO> defs{{"VSHADER","1"}};if(broken&&eye)defs.push_back({"BROKEN","1"});
        auto shader=Compile(inc,source,eye,defs,"vs_5_0");p.cameras[eye]={key,eye,{Bytes(shader.Get()).begin(),Bytes(shader.Get()).end()}};}
    return p;
}
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp report");bool warp=std::string(argv[1])=="warp";Check(warp||std::string(argv[1])=="hardware","device");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL feature;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&feature,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug queue");Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"query guard");
    Ptr<ID3D11VertexShader> native;auto program=Program(d.Get(),native);
    const std::array<D3D11_INPUT_ELEMENT_DESC,2> elements{{{"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,1,0,D3D11_INPUT_PER_INSTANCE_DATA,2}}};
    Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(elements.data(),2,program.original.data(),program.original.size(),&layout),"layout");
    std::array<afw_input_layout::Element,2> metadata{};
    for(UINT i=0;i<2;++i){strcpy_s(metadata[i].semantic,elements[i].SemanticName);metadata[i].format=elements[i].Format;metadata[i].slot=elements[i].InputSlot;
        metadata[i].classification=elements[i].InputSlotClass;metadata[i].step=elements[i].InstanceDataStepRate;}
    HR(layout->SetPrivateData(afw_input_layout::Layout,sizeof(metadata),metadata.data()),"layout metadata");
    auto buffer=[&](const void* bytes,UINT size,UINT flags){D3D11_BUFFER_DESC bd{};bd.ByteWidth=size;bd.BindFlags=flags;D3D11_SUBRESOURCE_DATA initial{bytes};
        Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&initial,&b),"buffer");return b;};
    const float positions[]{-.97f,-.82f,-.13f,.91f,.95f,-.77f};const uint16_t indices[]{2,0,1,1,0,2};
    const F4 colors[]{{.1f,.2f,.3f,1},{.4f,.5f,.6f,1},{.7f,.8f,.9f,1}};
    auto vb=buffer(positions,sizeof(positions),D3D11_BIND_VERTEX_BUFFER),ib=buffer(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER),
        colorsVB=buffer(colors,sizeof(colors),D3D11_BIND_VERTEX_BUFFER);
    Includes inc;auto pixelCode=Compile(inc,source,-1,{},"ps_5_0");Ptr<ID3D11PixelShader> pixel;
    HR(d->CreatePixelShader(pixelCode->GetBufferPointer(),pixelCode->GetBufferSize(),nullptr,&pixel),"pixel shader");
    auto target=Tex(d.Get(),32,16,1);Ptr<ID3D11RenderTargetView> rt;HR(d->CreateRenderTargetView(target.texture.Get(),nullptr,&rt),"render target");
    const float clear[]{.125f,.25f,.375f,1};c->ClearRenderTargetView(rt.Get(),clear);auto before=afw_compact_trial::Scratch(d.Get(),target.texture.Get());c->CopyResource(before.Get(),target.texture.Get());
    auto bind=[&](ID3D11VertexShader* shader){c->VSSetShader(shader,nullptr,0);c->PSSetShader(pixel.Get(),nullptr,0);c->IASetInputLayout(layout.Get());
        ID3D11Buffer* inputs[]{vb.Get(),colorsVB.Get()};UINT strides[]{8,16},offsets[]{0,0};c->IASetVertexBuffers(0,2,inputs,strides,offsets);
        c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        auto raw=rt.Get();c->OMSetRenderTargets(1,&raw,nullptr);D3D11_VIEWPORT vp{0,0,32,16,0,1};c->RSSetViewports(1,&vp);};
    auto restored=[&](ID3D11VertexShader* expected){Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11InputLayout> ia;
        c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);c->GSGetShader(&gs,nullptr,nullptr);c->IAGetInputLayout(&ia);
        Check(vs.Get()==expected&&ps==pixel&&!gs&&ia==layout,"native shader and layout bindings restored");
        std::array<ID3D11Buffer*,4> outputs{};c->SOGetTargets(4,outputs.data());for(auto b:outputs)Check(!b,"no stream output retained");
        Check(afw_native_mirror::ImageComparison::Compare(c.Get(),target.texture.Get(),before.Get())["changedBytes"]==0,"native image untouched");};
    const auto folder=std::filesystem::path(argv[2]).parent_path()/(std::filesystem::path(argv[2]).stem().string()+"-streams");
    JSON command{{"kind",2},{"count",6},{"instances",6},{"firstInstance",0},{"start",0},{"base",0}};
    bind(native.Get());JSON result;
    {afw_native_mirror::Guard guard;result=afw_compact_trial::VertexCapture::Run(c.Get(),program,command,5,folder/"indexed");}
    if(!result["available"].get<bool>())for(UINT64 i=0;i<info->GetNumStoredMessages();++i){
        SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> message(size);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(message.data());info->GetMessage(i,m,&size);std::cerr<<m->pDescription<<'\n';
    }
    Check(result["available"],result.dump().c_str());restored(native.Get());
    for(const auto& row:result["differences"])Check(row["changedComponents"]==0&&row["nonfiniteComponents"]==0,"actual vertex streams match");
    Check(result["files"][0]["vertices"]==36&&result["files"][1]["vertices"]==18,"complete native and compact indexed streams");
    // Equality alone could hide reading the wrong component of a packed output
    // register in all three streams. Check both packed scalar semantics against
    // the actual input values, including the nonsequential index order.
    UINT clipOffset=0,cullOffset=0;
    for(const auto& output:result["outputs"]){
        if(output["semantic"]=="SV_ClipDistance")clipOffset=output["wordOffset"].get<UINT>()*4;
        if(output["semantic"]=="SV_CullDistance")cullOffset=output["wordOffset"].get<UINT>()*4;
    }
    Check(clipOffset&&cullOffset,"clip/cull schema");
    for(const auto& file:result["files"]){
        std::ifstream stream(file["path"].get<std::string>(),std::ios::binary);
        std::vector<char> bytes((std::istreambuf_iterator<char>(stream)),{});
        Check(bytes.size()==file["bytes"].get<size_t>(),"stream payload size");
        for(UINT v=0;v<file["vertices"].get<UINT>();++v){
            const UINT input=indices[v%6];float clip,cull;
            memcpy(&clip,bytes.data()+v*result["recordStride"].get<UINT>()+clipOffset,4);
            memcpy(&cull,bytes.data()+v*result["recordStride"].get<UINT>()+cullOffset,4);
            Check(std::abs(clip-(positions[input*2]+.8f))<1e-6f&&std::abs(cull-(positions[input*2+1]+.7f))<1e-6f,"packed output component identity");
        }
    }
    bind(native.Get());auto direct=command;direct["kind"]=3;direct["count"]=3;
    JSON directResult;{afw_native_mirror::Guard guard;directResult=afw_compact_trial::VertexCapture::Run(c.Get(),program,direct,6,folder/"direct");}
    Check(directResult["available"],directResult.dump().c_str());restored(native.Get());
    for(const auto& row:directResult["differences"])Check(row["changedComponents"]==0,"direct streams match");
    Ptr<ID3D11VertexShader> brokenNative;auto broken=Program(d.Get(),brokenNative,true);bind(brokenNative.Get());JSON negative;
    {afw_native_mirror::Guard guard;negative=afw_compact_trial::VertexCapture::Run(c.Get(),broken,command,7,folder/"negative");}
    Check(negative["available"],negative.dump().c_str());restored(brokenNative.Get());
    uint64_t changed=0;for(const auto& row:negative["differences"]){if(row["eye"]==0)Check(row["changedComponents"]==0,"negative left remains exact");else changed+=row["changedComponents"].get<uint64_t>();}
    Check(changed>0,"wrong right vertex data detected");
    UINT rejected=0;
    for(const auto& field:{"count","instances","firstInstance"}){bind(native.Get());auto bad=command;bad[field]=field==std::string("count")?4:3;
        afw_native_mirror::Guard guard;Check(!afw_compact_trial::VertexCapture::Run(c.Get(),program,bad,8,folder/"invalid")["available"].get<bool>(),"invalid command rejected");++rejected;}
    bind(native.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    {afw_native_mirror::Guard guard;Check(!afw_compact_trial::VertexCapture::Run(c.Get(),program,command,9,folder/"strip")["available"].get<bool>(),"strip rejected");++rejected;}
    bind(native.Get());D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION};Ptr<ID3D11Query> active;HR(d->CreateQuery(&qd,&active),"active query");c->Begin(active.Get());
    {afw_native_mirror::Guard guard;Check(!afw_compact_trial::VertexCapture::Run(c.Get(),program,command,10,folder/"query")["available"].get<bool>(),"active app query rejected");++rejected;}c->End(active.Get());
    c->ClearState();c->Flush();
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> data(size);auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());info->GetMessage(i,m,&size);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report{{"passed",true},{"device",warp?"warp":"hardware"},{"debugWarnings",0},{"indexed",result},{"direct",directResult},
        {"negativeControlChangedComponents",changed},{"rejectedCommands",rejected},{"nativeOutputPreserved",true},{"bindingsRestored",true},{"packedOutputsVerified",true}};
    std::ofstream(argv[2])<<report.dump(2)<<'\n';std::cout<<"Vertex stream capture passed on "<<(warp?"WARP":"hardware")<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
