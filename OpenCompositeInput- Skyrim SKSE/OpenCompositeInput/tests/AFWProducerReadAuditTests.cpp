#include "AFWCompactFeatureFixture.h"
#include "../src/AFWProducerReadAudit.h"
#include "../src/AFWComputeReadObserver.h"
using Audit=afw_compact_trial::ProducerReadAudit;
using JSON=nlohmann::json;
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp result.json");Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Check(afw_native_resource::Observer::Attach(c.Get(),+[](ID3D11DeviceContext*,const afw_native_resource::Operation&){}),"resource hooks");
    Check(afw_probe::ComputeReadObserver::Attach(c.Get(),+[](ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){}),"compute hooks");
    Includes inc;auto code=Compile(inc,"Texture2D<float4> input:register(t3);RWTexture2D<float4> output:register(u0);[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){output[p.xy]=input.Load(int3(p.xy,0))*2;}",-1,{});
    Ptr<ID3DBlob> stripped;HR(D3DStripShader(code->GetBufferPointer(),code->GetBufferSize(),D3DCOMPILER_STRIP_REFLECTION_DATA,&stripped),"stripped DXBC");
    Ptr<ID3D11ComputeShader> cs;HR(d->CreateComputeShader(stripped->GetBufferPointer(),stripped->GetBufferSize(),nullptr,&cs),"CS");
    std::vector<F4> pixels(256,F4{.1f,.2f,.3f,1});auto native=Tex(d.Get(),16,16,1,&pixels),privateInput=Tex(d.Get(),16,16,1,&pixels),output=Tex(d.Get(),16,16,1),nativeOutput=Tex(d.Get(),16,16,1);
    Audit audit;audit.Enable(true);audit.NativeResource(native.texture.Get());audit.NativeResource(nativeOutput.texture.Get());
    audit.Created(cs.Get(),stripped->GetBufferPointer(),stripped->GetBufferSize(),2);
    auto id=[&](ID3D11Resource* r){return r==native.texture.Get()?1:r==nativeOutput.texture.Get()?2:3;};
    auto bind=[&](Texture& input,Texture& out){c->ClearState();c->CSSetShader(cs.Get(),nullptr,0);c->CSSetShaderResources(3,1,input.srv.GetAddressOf());
        c->CSSetShaderResources(7,1,native.srv.GetAddressOf());c->CSSetUnorderedAccessViews(0,1,out.uavs[0].GetAddressOf(),nullptr);};
    auto dispatch=[&](bool producer=true){Audit::Scope scope(audit,c.Get());afw_gpu_replay::producer=producer;c->Dispatch(2,2,1);afw_gpu_replay::producer=false;};
    bind(native,output);dispatch();auto leak=audit.Report(id);std::cout<<leak.dump()<<'\n';
    Check(leak["complete"]==true&&leak["dispatches"]==1&&leak["nativeReads"].size()==1&&leak["nativeReads"][0]["resource"]==1,"actual native read detected with stripped shader");
    bind(privateInput,output);dispatch();auto clean=audit.Report(id);
    Check(clean["complete"]==true&&clean["nativeReads"].empty()&&clean["nativeWrites"].empty(),"unused native slot ignored after actual remap");
    const auto result=Readback(d.Get(),c.Get(),output);for(const auto& p:result){Near(p.x,.2f,"unchanged x");Near(p.y,.4f,"unchanged y");Near(p.z,.6f,"unchanged z");}
    bind(privateInput,nativeOutput);dispatch();auto shared=audit.Report(id);
    Check(shared["nativeWrites"].size()==1&&shared["nativeWrites"][0]["resource"]==2,"native output publication observed");
    dispatch(false);Check(audit.Report(id)["dispatches"]==0,"outer native dispatch excluded");c->ClearState();
    {Audit::Scope scope(audit,c.Get());afw_gpu_replay::producer=true;c->CopyResource(output.texture.Get(),native.texture.Get());afw_gpu_replay::producer=false;}
    auto copy=audit.Report(id);Check(copy["operations"]==1&&copy["nativeReads"].size()==1,"actual native import observed");
    {Audit::Scope scope(audit,c.Get());afw_gpu_replay::producer=true;c->CopyResource(nativeOutput.texture.Get(),privateInput.texture.Get());afw_gpu_replay::producer=false;}
    auto publication=audit.Report(id);Check(publication["nativeReads"].empty()&&publication["nativeWrites"].size()==1,"private to native copy publication");
    D3D11_TEXTURE2D_DESC td{};native.texture->GetDesc(&td);td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"staging");
    {Audit::Scope scope(audit,c.Get());afw_gpu_replay::producer=true;c->CopyResource(staging.Get(),native.texture.Get());afw_gpu_replay::producer=false;}
    Check(audit.Report(id)["diagnosticReadbackCopies"]==1&&audit.Report(id)["nativeReads"].empty(),"readback separated from renderer input");
    {Audit::Scope scope(audit,c.Get());afw_gpu_replay::producer=true;
        D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"read only map");c->Unmap(staging.Get(),0);afw_gpu_replay::producer=false;}
    Check(audit.Report(id)["complete"]==true&&audit.Report(id)["readOnlyStagingUnmaps"]==1,"read only staging cannot upload pixels");
    {Audit::Scope scope(audit,c.Get());afw_gpu_replay::producer=true;
        {afw_gpu_replay::DiagnosticScope diagnostic;c->CopyResource(output.texture.Get(),native.texture.Get());}
        c->CopyResource(output.texture.Get(),native.texture.Get());afw_gpu_replay::producer=false;}
    Check(audit.Report(id)["diagnosticNativeReads"].size()==1&&audit.Report(id)["nativeReads"].size()==1&&
        audit.Report(id)["nativeReads"][0]["count"]==1,"explicit comparison scope and restoration");
    td.Usage=D3D11_USAGE_DYNAMIC;td.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    Ptr<ID3D11Texture2D> upload;HR(d->CreateTexture2D(&td,nullptr,&upload),"image upload");
    {Audit::Scope scope(audit,c.Get());afw_gpu_replay::producer=true;D3D11_MAPPED_SUBRESOURCE m{};
        HR(c->Map(upload.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m),"image write map");c->Unmap(upload.Get(),0);afw_gpu_replay::producer=false;}
    Check(audit.Report(id)["complete"]==false,"writable image map still rejects coverage");
    auto vsCode=Compile(inc,"float4 main(uint v:SV_VertexID):SV_Position{return float4((v==2?3:-1),(v==1?3:-1),.5,1);}",-1,{},"vs_5_0");
    auto psCode=Compile(inc,"Texture2D<float4> input:register(t3);float4 main(float4 p:SV_Position):SV_Target{return input.Load(int3(p.xy,0));}",-1,{},"ps_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"VS");HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"PS");
    audit.Created(vs.Get(),vsCode->GetBufferPointer(),vsCode->GetBufferSize(),0);audit.Created(ps.Get(),psCode->GetBufferPointer(),psCode->GetBufferSize(),1);
    D3D11_TEXTURE2D_DESC depthDesc{};depthDesc.Width=depthDesc.Height=16;depthDesc.MipLevels=depthDesc.ArraySize=depthDesc.SampleDesc.Count=1;depthDesc.Format=DXGI_FORMAT_R24G8_TYPELESS;depthDesc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> depth;HR(d->CreateTexture2D(&depthDesc,nullptr,&depth),"depth");audit.NativeResource(depth.Get());
    D3D11_DEPTH_STENCIL_VIEW_DESC viewDesc{};viewDesc.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;viewDesc.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    Ptr<ID3D11DepthStencilView> writable,readonly;HR(d->CreateDepthStencilView(depth.Get(),&viewDesc,&writable),"writable depth");c->ClearDepthStencilView(writable.Get(),D3D11_CLEAR_DEPTH,1,0);
    viewDesc.Flags=D3D11_DSV_READ_ONLY_DEPTH;HR(d->CreateDepthStencilView(depth.Get(),&viewDesc,&readonly),"readonly depth");
    D3D11_DEPTH_STENCIL_DESC depthState{};depthState.DepthEnable=TRUE;depthState.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;depthState.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    Ptr<ID3D11DepthStencilState> ds;HR(d->CreateDepthStencilState(&depthState,&ds),"depth state");
    Ptr<ID3D11RenderTargetView> rt;HR(d->CreateRenderTargetView(nativeOutput.texture.Get(),nullptr,&rt),"raster target");
    c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->PSSetShaderResources(3,1,native.srv.GetAddressOf());
    c->OMSetRenderTargets(1,rt.GetAddressOf(),readonly.Get());c->OMSetDepthStencilState(ds.Get(),0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_VIEWPORT viewport{0,0,16,16,0,1};c->RSSetViewports(1,&viewport);
    {Audit::Scope scope(audit,c.Get());afw_gpu_replay::producer=true;{afw_gpu_replay::DrawScope issued(c.Get(),{0,3,1});c->Draw(3,0);}afw_gpu_replay::producer=false;}
    auto raster=audit.Report(id);Check(raster["complete"]==true&&raster["draws"]==1&&raster["nativeReads"].size()==3&&raster["nativeWrites"].size()==1,"raster includes PS, target preservation and readonly DSV");
    c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=256;bd.BindFlags=D3D11_BIND_STREAM_OUTPUT;
    Ptr<ID3D11Buffer> stream;HR(d->CreateBuffer(&bd,nullptr,&stream),"private stream buffer");
    const D3D11_SO_DECLARATION_ENTRY so[]{ {0,"SV_Position",0,0,4,0} };const UINT stride=16,offset=0;
    Ptr<ID3D11GeometryShader> gs;HR(d->CreateGeometryShaderWithStreamOutput(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),so,1,&stride,1,D3D11_SO_NO_RASTERIZED_STREAM,nullptr,&gs),"stream shader");
    audit.Created(gs.Get(),vsCode->GetBufferPointer(),vsCode->GetBufferSize(),3);c->GSSetShader(gs.Get(),nullptr,0);
    auto streamDraw=[&](bool known){Audit::Scope scope(audit,c.Get());afw_gpu_replay::producer=true;
        c->SOSetTargets(1,stream.GetAddressOf(),&offset);if(known)afw_gpu_replay::KnownStreamTargets(c.Get(),1,stream.GetAddressOf(),&offset);
        {afw_gpu_replay::DrawScope issued(c.Get(),{0,3,1});c->Draw(3,0);}c->SOSetTargets(0,nullptr,nullptr);afw_gpu_replay::producer=false;};
    streamDraw(false);Check(audit.Report(id)["complete"]==false,"untracked SO rejected");
    streamDraw(true);Check(audit.Report(id)["complete"]==true&&audit.Report(id)["qualifiedPrivateStreamDraws"]==1,"private explicit SO captured");
    audit.NativeResource(stream.Get());streamDraw(true);Check(audit.Report(id)["complete"]==false,"native SO destination rejected even with known offsets");
    Ptr<ID3D11ComputeShader> unknown;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&unknown),"unknown shader");
    bind(privateInput,output);c->CSSetShader(unknown.Get(),nullptr,0);dispatch();
    Check(audit.Report(id)["complete"]==false&&audit.Report(id)["unknownStages"]==1,"missing shader metadata rejects proof");
    bind(privateInput,output);dispatch();Check(audit.Report(id)["complete"]==true,"next scope cannot inherit previous edges");
    {Audit::Scope outer(audit,c.Get());Audit::Scope conflicting(audit,c.Get());}
    dispatch();Check(audit.Report(id)["complete"]==false&&afw_gpu_replay::active==nullptr,"observer conflict sticky and owner restored");
    audit.Reset();audit.Enable(true);audit.Created(cs.Get(),"bad",3,2);audit.Created(cs.Get(),code->GetBufferPointer(),code->GetBufferSize(),2);
    dispatch();Check(audit.Report(id)["complete"]==false,"bad creation metadata failure survives scopes");
    audit.Reset();c->ClearState();Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"queue");UINT warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"debug clean");JSON report={{"passed",true},{"debugWarnings",warnings},{"cases",18},{"hookedDispatchAndCopy",true},{"pixelsUnchanged",true},{"nativeRead",leak},{"remappedRead",clean},{"copy",copy},{"raster",raster}};
    std::ofstream(argv[2])<<report.dump(2);std::cout<<report.dump();return 0;
}catch(const std::exception& e){afw_gpu_replay::active=nullptr;std::cerr<<e.what()<<'\n';return 1;}
