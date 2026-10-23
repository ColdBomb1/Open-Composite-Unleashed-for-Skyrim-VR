#include "AFWCompactFeatureFixture.h"
#include "AFWExecutionFixtureRecords.h"
#include "../src/AFWNativeExecutionCapture.h"
#include <nlohmann/json.hpp>
#include <map>

using JSON=nlohmann::json;
static afw_native_execution::Capture capture{64*1024,4};
static afw_native_execution::Frame frame{0,0,afw_native_execution::Phase::World,false};
static void Observe(ID3D11DeviceContext* c,const afw_native_resource::Operation& op){capture.ResourceOperation(c,frame,op);}
static Ptr<ID3DBlob> Code(const char* source,const char* profile){
    Ptr<ID3DBlob> code,error;HR(D3DCompile(source,strlen(source),"resource-census",nullptr,nullptr,"main",profile,0,0,&code,&error),"compile");return code;
}
static std::string Hash(std::span<const uint8_t> bytes){afw_compact_shader::Digest d{};Check(afw_compact_shader::Hash(bytes,d),"hash");return afw_compact_shader::Hex(d);}
int main(int argc,char** argv)try{
    Check(argc==4,"usage: hardware|warp freshScratch result.json");
    const bool warp=std::string(argv[1])=="warp";Check(warp||std::string(argv[1])=="hardware","device");
    const auto root=std::filesystem::absolute(argv[2]);Check(!std::filesystem::exists(root),"fresh scratch");
    std::filesystem::create_directories(root);std::ofstream(root/afw_native_execution::Request)<<"resource fixture\n";
    Check(capture.Initialize(root),"initialize");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11DeviceContext1> c1;HR(c.As(&c1),"range context");Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    Check(capture.Attach(c.Get())&&afw_native_resource::Observer::Attach(c.Get(),Observe),"public resource observer");
    Check(capture.Start(true,true,{{"resources",afw_native_resource::Observer::ActiveFor(c.Get(),Observe)}}),"activate attached resource census");
    auto originalCS=Code("cbuffer K:register(b2){float4 v;}Texture2D<float4> input:register(t1);RWTexture2D<float4> output:register(u0);"
        "[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){uint w,h;output.GetDimensions(w,h);if(p.x<w&&p.y<h)output[p.xy]=v+input.Load(int3(p.xy,0));}","cs_5_0");
    Ptr<ID3DBlob> stripped;HR(D3DStripShader(originalCS->GetBufferPointer(),originalCS->GetBufferSize(),D3DCOMPILER_STRIP_REFLECTION_DATA,&stripped),"strip engine reflection");
    Ptr<ID3D11ComputeShader> cs;HR(d->CreateComputeShader(stripped->GetBufferPointer(),stripped->GetBufferSize(),nullptr,&cs),"CS");
    capture.Shader(cs.Get(),stripped->GetBufferPointer(),stripped->GetBufferSize(),2);
    auto vsCode=Code("float4 main(uint id:SV_VertexID):SV_Position{return float4(id==1?3:-1,id==2?3:-1,0,1);}","vs_5_0");
    auto psCode=Code("cbuffer P:register(b1){float4 v;}float4 main():SV_Target{return v;}","ps_5_0");
    auto gsCode=Code("cbuffer G:register(b4){float4 delta;}struct V{float4 p:SV_Position;};"
        "[maxvertexcount(3)]void main(triangle V v[3],inout TriangleStream<V> s){for(int i=0;i<3;i++){v[i].p.xyz+=delta.xyz;s.Append(v[i]);}}","gs_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;Ptr<ID3D11GeometryShader> gs;
    HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"VS");
    HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"PS");
    HR(d->CreateGeometryShader(gsCode->GetBufferPointer(),gsCode->GetBufferSize(),nullptr,&gs),"GS");
    capture.Shader(vs.Get(),vsCode->GetBufferPointer(),vsCode->GetBufferSize(),0);
    capture.Shader(ps.Get(),psCode->GetBufferPointer(),psCode->GetBufferSize(),1);
    capture.Shader(gs.Get(),gsCode->GetBufferPointer(),gsCode->GetBufferSize(),3);
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=1024;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.Usage=D3D11_USAGE_DYNAMIC;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"dynamic ranged CB");
    std::array<float,256> values{};values[64]=.25f;values[65]=.5f;values[66]=.75f;values[67]=1;
    const auto payload=std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(values.data()),sizeof(values));
    const auto initialHash=Hash(payload);
    auto upload=[&]{D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(cb.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"native write map");
        memcpy(mapped.pData,values.data(),sizeof(values));c->Unmap(cb.Get(),0);};
    upload();frame.engine=16;frame.control=116;upload();
    auto input=Tex(d.Get(),17,13,1),output=Tex(d.Get(),35,27,2);const float zero[4]{};
    c->ClearUnorderedAccessViewFloat(input.uavs[0].Get(),zero);c->ClearUnorderedAccessViewFloat(output.uavs[1].Get(),zero);
    auto source=input.srv.Get();auto target=output.uavs[1].Get();auto buffer=cb.Get();UINT first=16,count=16;
    c->CSSetShader(cs.Get(),nullptr,0);c->CSSetShaderResources(1,1,&source);c1->CSSetConstantBuffers1(2,1,&buffer,&first,&count);
    c->CSSetUnorderedAccessViews(0,1,&target,nullptr);
    auto bindCompute=[&]{c->CSSetShader(cs.Get(),nullptr,0);c->CSSetShaderResources(1,1,&source);
        auto buffer=cb.Get();c1->CSSetConstantBuffers1(2,1,&buffer,&first,&count);c->CSSetUnorderedAccessViews(0,1,&target,nullptr);};
    c->Dispatch(3,2,1);const auto native=Readback(d.Get(),c.Get(),output,1);
    bindCompute();
    capture.Dispatch(c.Get(),frame,false,3,2,1);c->Dispatch(3,2,1);const auto observed=Readback(d.Get(),c.Get(),output,1);
    size_t pixels=0;for(size_t i=0;i<native.size();++i){Near(native[i].x,.25f,"native writes");Near(observed[i].x,native[i].x,"stripped capture preserves native output");++pixels;}
    // CPU-written indirect arguments are separate from the dispatch request.
    // Capture their exact data if observed; never infer GPU-written arguments.
    bd={};bd.ByteWidth=12;bd.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS|D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;bd.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    std::array<UINT,3> groups{3,2,1};D3D11_SUBRESOURCE_DATA initial{groups.data()};Ptr<ID3D11Buffer> arguments;
    HR(d->CreateBuffer(&bd,&initial,&arguments),"arguments");capture.InitialBuffer(arguments.Get(),&initial);
    bindCompute();capture.Dispatch(c.Get(),frame,true,0,0,0,arguments.Get());c->DispatchIndirect(arguments.Get(),0);
    auto argsCode=Code("RWByteAddressBuffer output:register(u0);[numthreads(1,1,1)]void main(){output.Store(0,3);output.Store(4,2);output.Store(8,1);}","cs_5_0");
    Ptr<ID3D11ComputeShader> argsCS;HR(d->CreateComputeShader(argsCode->GetBufferPointer(),argsCode->GetBufferSize(),nullptr,&argsCS),"GPU argument writer");
    capture.Shader(argsCS.Get(),argsCode->GetBufferPointer(),argsCode->GetBufferSize(),2);
    D3D11_UNORDERED_ACCESS_VIEW_DESC argsVD{};argsVD.Format=DXGI_FORMAT_R32_TYPELESS;argsVD.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
    argsVD.Buffer.NumElements=3;argsVD.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;Ptr<ID3D11UnorderedAccessView> argsView;
    HR(d->CreateUnorderedAccessView(arguments.Get(),&argsVD,&argsView),"argument UAV");auto argsOutput=argsView.Get();
    c->CSSetShader(argsCS.Get(),nullptr,0);c->CSSetUnorderedAccessViews(0,1,&argsOutput,nullptr);
    capture.Dispatch(c.Get(),frame,false,1,1,1);c->Dispatch(1,1,1);
    bindCompute();capture.Dispatch(c.Get(),frame,true,0,0,0,arguments.Get());c->DispatchIndirect(arguments.Get(),0);
    c->ClearState();
    // Exercise public transfers and distinguish a GPU copy from a CPU upload.
    auto copy=Tex(d.Get(),17,13,1);c->CopySubresourceRegion(copy.texture.Get(),0,0,0,0,output.texture.Get(),1,nullptr);
    auto copied=Tex(d.Get(),17,13,1);c->CopyResource(copied.texture.Get(),copy.texture.Get());
    const auto moved=Readback(d.Get(),c.Get(),copied,0);for(const auto& p:moved){Near(p.x,.25f,"exact original copy");++pixels;}
    bd={};bd.ByteWidth=1024;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;initial.pSysMem=values.data();Ptr<ID3D11Buffer> defaultCB,copyCB;
    HR(d->CreateBuffer(&bd,&initial,&defaultCB),"default CB");capture.InitialBuffer(defaultCB.Get(),&initial);
    HR(d->CreateBuffer(&bd,&initial,&copyCB),"copied CB");capture.InitialBuffer(copyCB.Get(),&initial);
    values[64]=.625f;c->UpdateSubresource(defaultCB.Get(),0,nullptr,values.data(),0,0);c->CopyResource(copyCB.Get(),defaultCB.Get());
    D3D11_RENDER_TARGET_VIEW_DESC rd{};rd.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;rd.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;rd.Texture2D.MipSlice=1;
    Ptr<ID3D11RenderTargetView> rtv;HR(d->CreateRenderTargetView(output.texture.Get(),&rd,&rtv),"RTV mip");
    D3D11_RASTERIZER_DESC raster{};raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_NONE;raster.DepthClipEnable=true;
    Ptr<ID3D11RasterizerState> state;HR(d->CreateRasterizerState(&raster,&state),"rasterizer");c->RSSetState(state.Get());
    c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->GSSetShader(gs.Get(),nullptr,0);
    buffer=cb.Get();c->GSSetConstantBuffers(4,1,&buffer);buffer=copyCB.Get();c1->PSSetConstantBuffers1(1,1,&buffer,&first,&count);
    auto render=rtv.Get();c->OMSetRenderTargets(1,&render,nullptr);D3D11_VIEWPORT viewport{0,0,17,13,0,1};c->RSSetViewports(1,&viewport);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->ClearRenderTargetView(rtv.Get(),zero);
    capture.Draw(c.Get(),frame,{{"kind",1},{"count",3},{"instances",0}},"GS_fixture");c->Draw(3,0);
    const auto drawn=Readback(d.Get(),c.Get(),output,1);for(const auto& p:drawn){Near(p.x,.625f,"native GS and GPU-copied CB remain intact");++pixels;}
    auto rareCode=Code("cbuffer G:register(b4){float4 delta;}struct V{float4 p:SV_Position;};"
        "[maxvertexcount(3)]void main(triangle V v[3],inout TriangleStream<V> s){for(int i=0;i<3;i++){v[i].p.xyz+=delta.xyz*.5;s.Append(v[i]);}}","gs_5_0");
    Ptr<ID3D11GeometryShader> rareGS;HR(d->CreateGeometryShader(rareCode->GetBufferPointer(),rareCode->GetBufferSize(),nullptr,&rareGS),"rare GS");
    capture.Shader(rareGS.Get(),rareCode->GetBufferPointer(),rareCode->GetBufferSize(),3);
    for(unsigned i=0;i<8;++i){const auto source="float4 main(uint id:SV_VertexID):SV_Position{return float4(id==1?3:-1,id==2?3:-1,"+std::to_string(i)+",1);}";
        auto code=Code(source.c_str(),"vs_5_0");Ptr<ID3D11VertexShader> unused;
        HR(d->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&unused),"startup churn VS");
        capture.Shader(unused.Get(),code->GetBufferPointer(),code->GetBufferSize(),0);}
    c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->GSSetShader(rareGS.Get(),nullptr,0);
    buffer=cb.Get();c->GSSetConstantBuffers(4,1,&buffer);buffer=copyCB.Get();c1->PSSetConstantBuffers1(1,1,&buffer,&first,&count);
    c->OMSetRenderTargets(1,&render,nullptr);c->RSSetState(state.Get());c->RSSetViewports(1,&viewport);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    capture.Draw(c.Get(),frame,{{"kind",1},{"count",3},{"instances",0}},"rare_GS_after_churn");c->Draw(3,0);
    for(const auto& p:Readback(d.Get(),c.Get(),output,1)){Near(p.x,.625f,"rare GS native output survives metadata churn");++pixels;}
    c->ClearState();
    // Remaining texture operations use native calls and unchanged pixels.
    D3D11_TEXTURE2D_DESC desc{};desc.Width=desc.Height=8;desc.MipLevels=4;desc.ArraySize=1;desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
    desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;desc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
    Ptr<ID3D11Texture2D> mipTexture;HR(d->CreateTexture2D(&desc,nullptr,&mipTexture),"mip chain");Ptr<ID3D11ShaderResourceView> mipView;
    HR(d->CreateShaderResourceView(mipTexture.Get(),nullptr,&mipView),"mip SRV");Ptr<ID3D11RenderTargetView> mipRTV;
    HR(d->CreateRenderTargetView(mipTexture.Get(),nullptr,&mipRTV),"mip RTV");const float color[4]{.25f,.5f,.75f,1};
    c->ClearRenderTargetView(mipRTV.Get(),color);c->GenerateMips(mipView.Get());
    desc={};desc.Width=desc.Height=8;desc.MipLevels=1;desc.ArraySize=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=2;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    Ptr<ID3D11Texture2D> multi,single;HR(d->CreateTexture2D(&desc,nullptr,&multi),"MSAA source");desc.SampleDesc.Count=1;HR(d->CreateTexture2D(&desc,nullptr,&single),"resolve destination");
    Ptr<ID3D11RenderTargetView> multiRTV;HR(d->CreateRenderTargetView(multi.Get(),nullptr,&multiRTV),"MSAA RTV");c->ClearRenderTargetView(multiRTV.Get(),color);
    c->ResolveSubresource(single.Get(),0,multi.Get(),0,DXGI_FORMAT_R8G8B8A8_UNORM);
    desc={};desc.Width=desc.Height=8;desc.MipLevels=1;desc.ArraySize=1;desc.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> depth;HR(d->CreateTexture2D(&desc,nullptr,&depth),"depth");Ptr<ID3D11DepthStencilView> depthView;
    HR(d->CreateDepthStencilView(depth.Get(),nullptr,&depthView),"DSV");c->ClearDepthStencilView(depthView.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,.75f,23);
    desc.Format=DXGI_FORMAT_R32_UINT;desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;Ptr<ID3D11Texture2D> integer;
    HR(d->CreateTexture2D(&desc,nullptr,&integer),"integer UAV resource");Ptr<ID3D11UnorderedAccessView> integerView;
    HR(d->CreateUnorderedAccessView(integer.Get(),nullptr,&integerView),"integer UAV");const UINT clear[4]{7,0,0,0};c->ClearUnorderedAccessViewUint(integerView.Get(),clear);
    Ptr<ID3D11DeviceContext> deferred;HR(d->CreateDeferredContext(0,&deferred),"deferred context");Ptr<ID3D11RenderTargetView> copiedView;
    HR(d->CreateRenderTargetView(copied.texture.Get(),nullptr,&copiedView),"command-list RTV");const float listColor[4]{.375f,.625f,.875f,1};
    deferred->ClearRenderTargetView(copiedView.Get(),listColor);Ptr<ID3D11CommandList> list;HR(deferred->FinishCommandList(FALSE,&list),"original command list");
    c->ExecuteCommandList(list.Get(),TRUE);const auto listPixels=Readback(d.Get(),c.Get(),copied,0);
    for(const auto& p:listPixels){Near(p.x,.375f,"command list forwards once with original output");++pixels;}
    // Context1 slots forward their exact flags, rectangles and native work.
    // Discarded contents are undefined; restore them before checking pixels.
    c1->DiscardResource(copied.texture.Get());c1->DiscardView(copiedView.Get());
    const D3D11_RECT rectangle{2,3,7,9};c1->DiscardView1(copiedView.Get(),&rectangle,1);
    c1->CopySubresourceRegion1(copied.texture.Get(),0,0,0,0,copy.texture.Get(),0,nullptr,0);
    const float rectColor[4]{.875f,.5f,.25f,1};c1->ClearView(copiedView.Get(),rectColor,&rectangle,1);
    const auto rectPixels=Readback(d.Get(),c.Get(),copied,0);
    for(UINT y=0;y<13;++y)for(UINT x=0;x<17;++x){const bool inside=x>=2&&x<7&&y>=3&&y<9;
        Near(rectPixels[y*17+x].x,inside?.875f:.25f,"context1 original rectangle clear/copy");++pixels;}
    values[64]=.875f;c1->UpdateSubresource1(defaultCB.Get(),0,nullptr,values.data(),0,0,0);
    const auto context1Hash=Hash({reinterpret_cast<const uint8_t*>(values.data()),sizeof(values)});
    bindCompute();buffer=defaultCB.Get();c1->CSSetConstantBuffers1(2,1,&buffer,&first,&count);
    capture.Dispatch(c.Get(),frame,false,3,2,1);c->Dispatch(3,2,1);
    const auto c1Pixels=Readback(d.Get(),c.Get(),output,1);for(const auto& p:c1Pixels){Near(p.x,.875f,"context1 native CB upload");++pixels;}
    // Large/instanced world draws were outside the original small-raster CB
    // scope. Capture the reflected global names there, including both
    // native camera entries and the entire shared allocation. Slot numbers or
    // stripped declarations alone cannot widen the CPU observation scope.
    Check(afw_ui_capture::LayoutHooks::Attach(d.Get()),"public input layout creation observer");
    auto globalCode=Code("cbuffer VRValues:register(b13){float AlphaTestRefRS;float StereoEnabled;float2 EyeOffsetScale;float4 EyeClipEdge[2];}"
        "cbuffer VS_PerFrame:register(b12){float4 CameraSelect[2];}cbuffer PerGeometry:register(b2){float4 tint;}"
        "cbuffer OtherDrawData:register(b4){float4 unrelated;}"
        "cbuffer PerMaterial:register(b1){float4 material;}cbuffer BonesBuffer:register(b10){float4 bones[4];}"
        "float4 main(float2 vertex:POSITION,float instance:TEXCOORD0,uint id:SV_VertexID,uint inst:SV_InstanceID):SV_Position{uint eye=(uint)StereoEnabled*(inst&1);"
        "float4 p=float4(id==1?3:-1,id==2?3:-1,0,1);p.x=p.x*.5+eye-.5+CameraSelect[eye].x+EyeOffsetScale.x+AlphaTestRefRS;"
        "p.y+=tint.x+vertex.x*.00001+instance*.00001+unrelated.y+material.x+bones[0].x;return p;}","vs_5_0");
    auto aliasCode=Code("cbuffer OtherLayout:register(b13){float4 data;}"
        "float4 main(uint id:SV_VertexID):SV_Position{return float4((id%3)==1?3:-1,(id%3)==2?3:-1,data.x,1);}","vs_5_0");
    Ptr<ID3D11VertexShader> globalVS,aliasVS;
    HR(d->CreateVertexShader(globalCode->GetBufferPointer(),globalCode->GetBufferSize(),nullptr,&globalVS),"global camera VS");
    HR(d->CreateVertexShader(aliasCode->GetBufferPointer(),aliasCode->GetBufferSize(),nullptr,&aliasVS),"same-slot unrelated VS");
    capture.Shader(globalVS.Get(),globalCode->GetBufferPointer(),globalCode->GetBufferSize(),0);
    capture.Shader(aliasVS.Get(),aliasCode->GetBufferPointer(),aliasCode->GetBufferSize(),0);
    const D3D11_INPUT_ELEMENT_DESC layoutElements[]={
        {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32_FLOAT,3,4,D3D11_INPUT_PER_INSTANCE_DATA,2}};
    Ptr<ID3D11InputLayout> nativeLayout;
    HR(d->CreateInputLayout(layoutElements,2,globalCode->GetBufferPointer(),globalCode->GetBufferSize(),&nativeLayout),"native input layout");
    std::array<float,16> vertexValues{};bd={};bd.ByteWidth=sizeof(vertexValues);bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;initial.pSysMem=vertexValues.data();
    Ptr<ID3D11Buffer> vertices;HR(d->CreateBuffer(&bd,&initial,&vertices),"native IA buffer");
    std::array<float,12> cameraValues{0,1,0,0, -1,0,0,1, 1,0,0,1};std::array<float,352> perFrame{};
    perFrame[0]=-.03125f;perFrame[4]=.0625f;perFrame[351]=.8125f;
    bd={};bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.ByteWidth=sizeof(cameraValues);initial.pSysMem=cameraValues.data();
    Ptr<ID3D11Buffer> cameraCB,frameCB;HR(d->CreateBuffer(&bd,&initial,&cameraCB),"48 byte VR globals");capture.InitialBuffer(cameraCB.Get(),&initial);
    bd.ByteWidth=sizeof(perFrame);initial.pSysMem=perFrame.data();HR(d->CreateBuffer(&bd,&initial,&frameCB),"1408 byte shared per-frame");capture.InitialBuffer(frameCB.Get(),&initial);
    const auto frameHash=Hash({reinterpret_cast<const uint8_t*>(perFrame.data()),sizeof(perFrame)});
    std::array<float,16> boneValues{};boneValues[0]=.03125f;const F4 materialValue{-.03125f,0,0,0};
    Ptr<ID3D11Buffer> boneCB,materialCB;bd.ByteWidth=sizeof(boneValues);initial.pSysMem=boneValues.data();
    HR(d->CreateBuffer(&bd,&initial,&boneCB),"named bone constants");capture.InitialBuffer(boneCB.Get(),&initial);
    bd.ByteWidth=sizeof(materialValue);initial.pSysMem=&materialValue;
    HR(d->CreateBuffer(&bd,&initial,&materialCB),"named material constants");capture.InitialBuffer(materialCB.Get(),&initial);
    const auto boneHash=Hash({reinterpret_cast<const uint8_t*>(boneValues.data()),sizeof(boneValues)});
    const auto materialHash=Hash({reinterpret_cast<const uint8_t*>(&materialValue),sizeof(materialValue)});
    upload(); // Earlier GPU copies deliberately invalidated this CPU shadow.
    const auto geometryHash=Hash({reinterpret_cast<const uint8_t*>(values.data()),sizeof(values)});
    std::set<std::string> cameraHashes;
    auto bindGlobals=[&]{
        c->ClearState();c->RSSetState(state.Get());c->RSSetViewports(1,&viewport);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(globalVS.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->OMSetRenderTargets(1,&render,nullptr);
        auto raw=cameraCB.Get();c->VSSetConstantBuffers(13,1,&raw);raw=frameCB.Get();c->VSSetConstantBuffers(12,1,&raw);
        raw=cb.Get();c->VSSetConstantBuffers(2,1,&raw);raw=defaultCB.Get();c1->PSSetConstantBuffers1(1,1,&raw,&first,&count);
        raw=cb.Get();c->VSSetConstantBuffers(4,1,&raw);c->IASetInputLayout(nativeLayout.Get());
        raw=boneCB.Get();c->VSSetConstantBuffers(10,1,&raw);raw=materialCB.Get();c->VSSetConstantBuffers(1,1,&raw);
        auto vertexBuffer=vertices.Get();UINT stride=8,offset=0;c->IASetVertexBuffers(0,1,&vertexBuffer,&stride,&offset);
        offset=8;c->IASetVertexBuffers(3,1,&vertexBuffer,&stride,&offset);
    };
    for(UINT stereo:{1u,0u}){
        cameraValues[1]=float(stereo);c->UpdateSubresource(cameraCB.Get(),0,nullptr,cameraValues.data(),0,0);
        cameraHashes.insert(Hash({reinterpret_cast<const uint8_t*>(cameraValues.data()),sizeof(cameraValues)}));
        bindGlobals();c->ClearRenderTargetView(rtv.Get(),zero);c->DrawInstanced(3,2,0,1);const auto original=Readback(d.Get(),c.Get(),output,1);
        bindGlobals();
        c->ClearRenderTargetView(rtv.Get(),zero);
        capture.Draw(c.Get(),frame,{{"kind",3},{"count",3},{"instances",2},{"firstInstance",1}},"large_world_globals");c->DrawInstanced(3,2,0,1);
        const auto captured=Readback(d.Get(),c.Get(),output,1);
        for(size_t i=0;i<original.size();++i){Near(captured[i].x,original[i].x,"named-global observation preserves both native cameras");++pixels;}
    }
    bindGlobals();HR(nativeLayout->SetPrivateData(afw_ui_capture::Layout,0,nullptr),"simulate missed layout creation");
    capture.Draw(c.Get(),frame,{{"kind",3},{"count",3},{"instances",2},{"firstInstance",1}},"missing_layout_metadata");c->DrawInstanced(3,2,0,1);
    bindGlobals();c->IASetInputLayout(nullptr);c->VSSetShader(aliasVS.Get(),nullptr,0);
    capture.Draw(c.Get(),frame,{{"kind",1},{"count",9},{"instances",0}},"same_slot_not_global");c->Draw(9,0);
    capture.Health(true,true,{{"resources",afw_native_resource::Observer::ActiveFor(c.Get(),Observe)}});capture.Finish();
    c->ClearState();c->Flush();
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T bytes=0;queue->GetMessage(i,nullptr,&bytes);std::vector<char> data(bytes);
        auto message=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(queue->GetMessage(i,message,&bytes),"message");
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<message->pDescription<<'\n';throw std::runtime_error("D3D debug warning");}}
    std::ifstream log(capture.Directory()/"execution.jsonl");std::string line;std::map<std::string,unsigned> operations;
    bool strippedBindings=false,cpuExact=false,copyInvalidated=false,geometry=false,indirect=false,gpuArguments=false,listExplicit=false,
        context1CPU=false,rectanglesExact=false,rareStage=false,namedGlobalExact=false,perDrawExcluded=false,aliasExcluded=false;
    std::set<std::string> capturedCameraHashes;bool fullFrameExact=false,perGeometryExact=false,iaExact=false,iaMissing=false,bonesExact=false,materialExact=false;JSON summary;
    std::vector<JSON> recorded;while(std::getline(log,line))recorded.push_back(JSON::parse(line));
    for(const auto& row:CommandStates(recorded)){
        if(row["event"]=="resource_operation"){++operations[row["operation"].get<std::string>()];
            if(row["operation"]=="ClearView")rectanglesExact=row["rectangles"]==JSON::array({{2,3,7,9}})&&row["values"][0]==.875f;
            if(row["operation"]=="ExecuteCommandList")listExplicit=!row["commandListBodyObserved"].get<bool>();}
        if(row["event"]=="state"){
            if(row.value("boundary",JSON(nullptr))=="large_world_globals"){
                const auto& ia=row["inputAssembler"];
                iaExact|=ia["layoutBound"]==true&&ia["layoutAvailable"]==true&&ia["elements"].size()==2&&
                    ia["elements"][1]["semantic"]=="TEXCOORD"&&ia["elements"][1]["slot"]==3&&ia["elements"][1]["step"]==2&&
                    ia["elements"][1]["classification"]==1&&ia["vertexBuffers"].size()==2&&ia["vertexBuffers"][1]["stride"]==8&&
                    ia["vertexBuffers"][1]["offset"]==8&&ia["indexBuffer"]["resource"]==0;
            }
            if(row.value("boundary",JSON(nullptr))=="missing_layout_metadata")iaMissing|=
                row["inputAssembler"]["layoutBound"]==true&&row["inputAssembler"]["layoutAvailable"]==false&&
                row["inputAssembler"]["reason"]=="creation_descriptor_not_observed";
            if(row.contains("vs")&&!row["vs"].is_null()){
                const auto shader=row["vs"].value("sha256",std::string{});
                for(const auto& b:row["vs"].value("bindings",JSON::array())){
                    const auto content=b.value("cpuContents",JSON::object());
                    if(shader==Hash(Bytes(globalCode.Get()))){
                        if(b["slot"]==13&&content.value("available",false)){
                            Check(b["cpuSnapshotScope"]=="reflected_global"&&content["bytes"]==48,"named VR observation scope");
                            const auto hash=content["sha256"].get<std::string>();const auto data=Read(capture.Directory()/"cpu-constants"/(hash+".bin"));
                            Check(Hash({reinterpret_cast<const uint8_t*>(data.data()),data.size()})==hash,"exact global CPU receipt");capturedCameraHashes.insert(hash);
                        }
                        if(b["slot"]==12)fullFrameExact|=content.value("available",false)&&content.value("sha256",std::string{})==frameHash&&content["bytes"]==1408;
                        if(b["slot"]==2)perGeometryExact|=content.value("available",false)&&content.value("sha256",std::string{})==geometryHash&&
                            b["cpuSnapshotScope"]=="reflected_instanced_geometry"&&content["bytes"]==1024;
                        if(b["slot"]==4)perDrawExcluded|=!content.value("available",false)&&content.value("reason",std::string{})=="not_sampled_for_this_draw";
                        if(b["slot"]==10)bonesExact|=content.value("available",false)&&content.value("sha256",std::string{})==boneHash&&b["cpuSnapshotScope"]=="reflected_instanced_parameters";
                        if(b["slot"]==1)materialExact|=content.value("available",false)&&content.value("sha256",std::string{})==materialHash&&b["cpuSnapshotScope"]=="reflected_instanced_parameters";
                    }
                    if(shader==Hash(Bytes(aliasCode.Get()))&&b["slot"]==13)aliasExcluded|=
                        !content.value("available",false)&&content.value("reason",std::string{})=="not_sampled_for_this_draw"&&!b.contains("cpuSnapshotScope");
                }
            }
            if(row.contains("cs")&&!row["cs"].is_null()){
                const auto& bindings=row["cs"]["bindings"];strippedBindings|=bindings.size()==3;
                for(const auto& b:bindings)if(b.contains("cpuContents")&&b["cpuContents"]["available"].get<bool>()){
                    const auto hash=b["cpuContents"]["sha256"].get<std::string>();const auto data=Read(capture.Directory()/"cpu-constants"/(hash+".bin"));
                    cpuExact|=hash==initialHash&&Hash({reinterpret_cast<const uint8_t*>(data.data()),data.size()})==hash&&
                        b["firstConstant"]==16&&b["constantCount"]==16;
                    context1CPU|=hash==context1Hash&&b["cpuContents"]["provenance"]["source"]=="UpdateSubresource1"&&
                        Hash({reinterpret_cast<const uint8_t*>(data.data()),data.size()})==hash;
                }
            }
            if(row.contains("gs")&&!row["gs"].is_null()){
                rareStage|=row["gs"].value("sha256",std::string{})==Hash(Bytes(rareCode.Get()))&&
                    !row["gs"].value("metadataUnavailable",false)&&row["gs"].contains("bindings");
                geometry|=row["gs"]["sha256"]==Hash(Bytes(gsCode.Get()))&&!row["unobservedExtraStages"][0].get<bool>();
                for(const auto& b:row["ps"]["bindings"])if(b.contains("cpuContents"))copyInvalidated|=!b["cpuContents"]["available"].get<bool>();
            }
        }
        if(row["event"]=="command"&&row.value("cpuArguments",JSON::object()).value("available",false))indirect=true;
        if(row["event"]=="command"&&row.contains("cpuArguments")&&!row["cpuArguments"].value("available",false))gpuArguments=true;
        if(row["event"]=="summary")summary=row;
    }
    for(const auto name:{"Map","Unmap","CopySubresourceRegion","CopyResource","UpdateSubresource","ResolveSubresource","GenerateMips",
        "ClearRenderTargetView","ClearUnorderedAccessViewUint","ClearUnorderedAccessViewFloat","ClearDepthStencilView","ExecuteCommandList",
        "CopySubresourceRegion1","UpdateSubresource1","DiscardResource","DiscardView","ClearView","DiscardView1"})Check(operations[name]>0,"all 18 resource APIs observed");
    Check(strippedBindings&&cpuExact&&copyInvalidated&&geometry&&indirect&&gpuArguments&&listExplicit&&context1CPU&&rectanglesExact&&rareStage,"declaration/CPU/GS/indirect/context1 capture qualification");
    Check(summary["failed"]==false&&summary["declarationRecoveredPrograms"]==1&&summary["declarationRecoveredSlots"]==3,"exact stripped metadata repair");
    namedGlobalExact=capturedCameraHashes==cameraHashes&&fullFrameExact;
    Check(namedGlobalExact&&perDrawExcluded&&aliasExcluded&&summary["namedGlobalSnapshots"]==6&&summary["namedGlobalMissing"]==0,
        "large draw scope uses reflected global identity and preserves complete native uploads");
    Check(perGeometryExact&&summary["geometrySnapshots"]==3&&summary["geometryMissing"]==0,"bounded reflected instanced geometry uploads");
    Check(iaExact&&iaMissing&&summary["layoutSnapshots"]==2&&summary["layoutMissing"]==1,"IA creation descriptors or explicit unknown");
    Check(bonesExact&&materialExact&&summary["instanceParameterSnapshots"]==6&&summary["instanceParameterMissing"]==0,"named instanced bone/material uploads exact");
    JSON result={{"passed",true},{"device",warp?"warp":"hardware"},{"pixelsUnchanged",pixels},{"strippedBindingsRecovered",true},
        {"instancedBoneAndMaterialUploadsExact",true},{"perCommandConstantSamples",true},
        {"cpuSnapshotsExactWithRanges",cpuExact},{"gpuCopyInvalidatesCPUShadow",copyInvalidated},{"geometryStageObserved",geometry},
        {"cpuIndirectArgumentsObserved",indirect},{"gpuWrittenArgumentsExplicit",gpuArguments},{"commandListBodyExplicitlyUnobserved",listExplicit},
        {"context1CPUUploadObserved",context1CPU},{"context1RectanglesPreserved",rectanglesExact},
        {"rareStageCodeSurvivesCreationChurn",rareStage},
        {"namedGlobalUploadsOnLargeDraws",namedGlobalExact},{"perDrawUploadsRemainExcluded",perDrawExcluded},
        {"instancedGeometryUploadsExact",perGeometryExact},{"inputAssemblerBindingsExact",iaExact},{"missedLayoutCreationExplicit",iaMissing},
        {"sameSlotUnrelatedLayoutExcluded",aliasExcluded},
        {"resourceOperations",operations},{"debugWarnings",0},{"capture",capture.Directory().string()},
        {"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<result.dump(2)<<'\n';std::cout<<result.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
