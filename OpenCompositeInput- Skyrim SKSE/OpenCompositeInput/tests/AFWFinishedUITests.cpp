#include "AFWCompactFeatureFixture.h"
#include "../src/AFWFinishedFrameUI.h"
#include "../src/AFWFinishedFramePair.h"
#include "../src/AFWFinishedPairConsumer.h"
#include "../src/AFWFinishedPairRoute.h"
using JSON=nlohmann::json;
using BytesVector=std::vector<uint8_t>;
static BytesVector Load(const JSON& file){auto text=Read(file.at("path").get<std::string>());BytesVector bytes(text.begin(),text.end());afw_compact_shader::Digest hash{};
    Check(afw_compact_shader::Hash(bytes,hash)&&afw_compact_shader::Hex(hash)==file.at("sha256").get<std::string>(),"shader hash");return bytes;}
static void Save(const std::filesystem::path& file,std::span<const uint8_t> bytes){std::ofstream out(file,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());Check(bool(out),"write");}
static Ptr<ID3D11Texture2D> Image(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,const void* data,UINT bind= D3D11_BIND_SHADER_RESOURCE){
    D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.Format=format;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.BindFlags=bind;
    D3D11_SUBRESOURCE_DATA init{data,w*4};Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,data?&init:nullptr,&t),"texture");return t;}
static BytesVector Pixels(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t){D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> read;HR(d->CreateTexture2D(&td,nullptr,&read),"staging");c->CopyResource(read.Get(),t);D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(read.Get(),0,D3D11_MAP_READ,0,&m),"map");
    BytesVector bytes(size_t(td.Width)*td.Height*4);for(UINT y=0;y<td.Height;++y)memcpy(bytes.data()+size_t(y)*td.Width*4,static_cast<const char*>(m.pData)+size_t(y)*m.RowPitch,size_t(td.Width)*4);c->Unmap(read.Get(),0);return bytes;}
static Ptr<ID3D11Buffer> Buffer(ID3D11Device* d,const void* data,UINT size,UINT bind){D3D11_BUFFER_DESC bd{};bd.ByteWidth=size;bd.BindFlags=bind;D3D11_SUBRESOURCE_DATA init{data};Ptr<ID3D11Buffer>b;HR(d->CreateBuffer(&bd,data?&init:nullptr,&b),"buffer");return b;}
static afw_finished_world::Camera PairCamera(UINT eye,UINT frame,UINT width,UINT height){
    afw_finished_world::Camera c;c.eye=eye;c.sequence=frame;c.generation=7;c.sceneEpoch=3;c.displayTime=1000000+frame;
    c.sourceWidth=width;c.sourceHeight=height;c.crop={0,0,width,height};
    c.renderFov=c.displayFov={-1,1,1,-1};for(UINT i=0;i<4;++i)c.view[i*5]=1;
    c.vp[0]=c.vp[5]=1;c.vp[10]=100.f/99.8f;c.vp[14]=-20.f/99.8f;c.vp[11]=1;c.previousVP=c.vp;return c;
}
static const char* shader=R"(
cbuffer VRValues:register(b13){float AlphaTestRefRS;float StereoEnabled;float2 EyeOffsetScale;};
cbuffer Tint:register(b1){float4 tint;};Texture2D<float4> Texture:register(t0);SamplerState Sampler:register(s0);
struct V{float4 position:SV_POSITION;float2 uv:TEXCOORD0;float eye:TEXCOORD1;};
#ifdef VSHADER
V main(float2 p:POSITION,float2 uv:TEXCOORD0,uint inst:SV_InstanceID){
#ifdef AFW_COMPACT_EYE
uint eye=AFW_COMPACT_EYE;
#else
uint eye=inst%2;
#endif
V v;v.position=float4(p.x*(2-StereoEnabled)*.5+EyeOffsetScale[eye],p.y,.5,1);v.uv=uv;v.eye=eye;return v;}
#else
float4 main(V v):SV_TARGET {return float4(Texture.Sample(Sampler,v.uv).rgb*tint.rgb+float3(v.eye*.1,0,0),tint.a);}
#endif
)";
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp shader-job output");auto job=JSON::parse(Read(argv[2]));const std::filesystem::path folder=argv[3];std::filesystem::create_directories(folder);
    if(job.contains("compileSource")){
        auto root=std::filesystem::path(job.at("compileSource").get<std::string>());JSON rows=JSON::array();
        for(auto triple:{std::array<const char*,3>{"ui-depth.hlsl","Vertex","vs_5_0"},{"ui-depth.hlsl","Pixel","ps_5_0"},{"ui-compose.hlsl","Main","cs_5_0"}}){
            auto text=Read(root/triple[0]);Ptr<ID3DBlob> code,error;HR(D3DCompile(text.data(),text.size(),triple[0],nullptr,nullptr,triple[1],triple[2],D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error),"UI compile");
            auto bytes=Bytes(code.Get());auto path=std::filesystem::absolute(folder/(std::string(triple[1])+".dxbc"));Save(path,bytes);afw_compact_shader::Digest hash{};Check(afw_compact_shader::Hash(bytes,hash),"hash");
            rows.push_back({{"entry",triple[1]},{"path",path.string()},{"sha256",afw_compact_shader::Hex(hash)}});
        }std::ofstream(folder/"programs.json")<<rows.dump(2);return 0;
    }
    Ptr<ID3D11Device>d;Ptr<ID3D11DeviceContext>c;HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> debug;HR(d.As(&debug),"debug");Includes includes;
    auto vc=Compile(includes,shader,-1,{{"VSHADER","1"}},"vs_5_0"),pc=Compile(includes,shader,-1,{},"ps_5_0");
    afw_compact_trial::Program program;program.original={Bytes(vc.Get()).begin(),Bytes(vc.Get()).end()};program.nativeRasterCoordinates=true;
    afw_compact_shader::Key key;key.stage=afw_compact_shader::Stage::Vertex;Check(afw_compact_shader::Hash(program.original,key.nativeCode),"vertex hash");key.sourceTree=key.recipe=key.compiler=key.nativeCode;
    for(UINT eye=0;eye<2;++eye){auto variant=Compile(includes,shader,eye,{{"VSHADER","1"}},"vs_5_0");program.cameras[eye]={key,eye,{Bytes(variant.Get()).begin(),Bytes(variant.Get()).end()}};}
    Ptr<ID3D11VertexShader>vs;Ptr<ID3D11PixelShader>ps;HR(d->CreateVertexShader(vc->GetBufferPointer(),vc->GetBufferSize(),nullptr,&vs),"vertex shader");HR(d->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&ps),"pixel shader");
    Check(afw_compact_shader::NoteCreation(vs.Get(),afw_compact_shader::Stage::Vertex,program.original),"vertex identity");
    const D3D11_INPUT_ELEMENT_DESC elements[]{{"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},{"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,8,D3D11_INPUT_PER_VERTEX_DATA,0}};
    Ptr<ID3D11InputLayout>layout;HR(d->CreateInputLayout(elements,2,vc->GetBufferPointer(),vc->GetBufferSize(),&layout),"layout");std::array<afw_input_layout::Element,2> metadata{};
    for(UINT i=0;i<2;++i){strcpy_s(metadata[i].semantic,elements[i].SemanticName);metadata[i].format=elements[i].Format;metadata[i].offset=elements[i].AlignedByteOffset;}layout->SetPrivateData(afw_input_layout::Layout,sizeof(metadata),metadata.data());
    {auto a=Reflect(vc.Get());for(UINT eye=0;eye<2;++eye){Ptr<ID3D11ShaderReflection>b;Check(afw_compact_shader::Reflection(program.cameras[eye].bytes,afw_compact_shader::Stage::Vertex,b),"camera reflection");Check(afw_compact_shader::Compatible(a.Get(),b.Get()),"camera ABI");}
     Check(afw_input_layout::Matches(layout.Get(),elements),"creation layout metadata");afw_compact_shader::Bank bank(d.Get());Check(bank.Install(vs.Get(),program.original,program.cameras[0],program.cameras[1]),"test bank install");
     std::array<ID3D11VertexShader*,2> cameras{};for(UINT eye=0;eye<2;++eye)cameras[eye]=static_cast<ID3D11VertexShader*>(bank.Prepared(vs.Get(),eye));afw_compact_instances::Layouts layouts;
     if(!layouts.Prepare(d.Get(),layout.Get(),elements,program.original,program.cameras[0],program.cameras[1],cameras,1))throw std::runtime_error("test layouts: "+layouts.Failure());}
    const float vertices[]{-.8f,-.8f,0,1, -.8f,.8f,0,0, .8f,.8f,1,0, .8f,-.8f,1,1};const uint16_t indices[]{0,1,2,0,2,3};
    auto vb=Buffer(d.Get(),vertices,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER),ib=Buffer(d.Get(),indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER);
    const float vr[]{0,1,-.5f,.5f},tint[]{.5f,.3f,.2f,.6f};auto vrb=Buffer(d.Get(),vr,16,D3D11_BIND_CONSTANT_BUFFER),tintb=Buffer(d.Get(),tint,16,D3D11_BIND_CONSTANT_BUFFER);
    Ptr<ID3D11SamplerState>sampler;D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=FLT_MAX;HR(d->CreateSamplerState(&sd,&sampler),"sampler");
    Ptr<ID3D11RasterizerState>raster;D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;HR(d->CreateRasterizerState(&rd,&raster),"raster");
    Ptr<ID3D11DepthStencilState>depthState;D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;dd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;HR(d->CreateDepthStencilState(&dd,&depthState),"depth state");
    Ptr<ID3D11BlendState>blend;D3D11_BLEND_DESC bd{};auto& blend0=bd.RenderTarget[0];blend0.BlendEnable=TRUE;blend0.SrcBlend=D3D11_BLEND_ONE;blend0.DestBlend=D3D11_BLEND_SRC_ALPHA;blend0.BlendOp=D3D11_BLEND_OP_ADD;
    blend0.SrcBlendAlpha=D3D11_BLEND_ZERO;blend0.DestBlendAlpha=D3D11_BLEND_SRC_ALPHA;blend0.BlendOpAlpha=D3D11_BLEND_OP_ADD;blend0.RenderTargetWriteMask=15;HR(d->CreateBlendState(&bd,&blend),"blend");
    UINT copylessFrames=0;
    JSON results=JSON::array();std::array<BytesVector,3> programs;for(UINT i=0;i<3;++i)programs[i]=Load(job.at("programs").at(i));
    for(UINT test=0;test<4;++test){const UINT realEye=test%2,w=test>=2?3647:63,h=test>=2?71:35;UINT frame=101+test;
        // The full-width cases exercise the actual native pixel origin and
        // interpolation precision, with visible UI in both physical eyes.
        BytesVector nativeDepthBytes(w*2*h*4);for(UINT y=0;y<h;++y)for(UINT x=0;x<w*2;++x){uint32_t z=test>=2||x>=w?0xbfffff:0x3fffff;memcpy(nativeDepthBytes.data()+(y*w*2+x)*4,&z,4);}
        auto nativeDepth=Image(d.Get(),w*2,h,DXGI_FORMAT_R24G8_TYPELESS,nativeDepthBytes.data(),D3D11_BIND_DEPTH_STENCIL);
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;Ptr<ID3D11DepthStencilView>dsv;HR(d->CreateDepthStencilView(nativeDepth.Get(),&dv,&dsv),"native depth");
        auto nativeUI=Image(d.Get(),w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr,D3D11_BIND_RENDER_TARGET);Ptr<ID3D11RenderTargetView>rtv;HR(d->CreateRenderTargetView(nativeUI.Get(),nullptr,&rtv),"native UI");
        const uint32_t texels[]{0xff204080,0xffa06020,0xff306090,0xffe0a060};auto texture=Image(d.Get(),2,2,DXGI_FORMAT_R8G8B8A8_UNORM,texels);Ptr<ID3D11ShaderResourceView>textureView;HR(d->CreateShaderResourceView(texture.Get(),nullptr,&textureView),"UI texture");
        c->ClearState();c->UpdateSubresource(vb.Get(),0,nullptr,vertices,0,0);c->UpdateSubresource(vrb.Get(),0,nullptr,vr,0,0);c->UpdateSubresource(tintb.Get(),0,nullptr,tint,0,0);
        const float clear[]{0,0,0,1};c->ClearRenderTargetView(rtv.Get(),clear);c->OMSetRenderTargets(1,rtv.GetAddressOf(),dsv.Get());c->OMSetBlendState(blend.Get(),nullptr,UINT_MAX);c->OMSetDepthStencilState(depthState.Get(),0);c->RSSetState(raster.Get());
        rd.ScissorEnable=test>=2;HR(d->CreateRasterizerState(&rd,&raster),"scissor raster");c->RSSetState(raster.Get());D3D11_RECT scissor{10,4,LONG(w*2-7),LONG(h-3)};c->RSSetScissorRects(1,&scissor);
        D3D11_VIEWPORT vp{0,0,float(w*2),float(h),0,1};c->RSSetViewports(1,&vp);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->IASetInputLayout(layout.Get());UINT stride=16,offset=0;c->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->VSSetConstantBuffers(13,1,vrb.GetAddressOf());c->PSSetConstantBuffers(1,1,tintb.GetAddressOf());c->PSSetShaderResources(0,1,textureView.GetAddressOf());c->PSSetSamplers(0,1,sampler.GetAddressOf());
        afw_compact_trial::FinishedFrameUI ui;ui.Enable(programs);Check(ui.Prepare(c.Get(),w,h),"UI prepare");D3D11_TEXTURE2D_DESC td{};nativeUI->GetDesc(&td);
        std::array<afw_native_targets::Slot,1>slots{{{afw_native_targets::Kind::Color,14,nativeUI,td}}};ui.Begin(slots,frame,frame,realEye);
        afw_native_resource::Operation clearOp{afw_native_resource::Kind::ClearColor};clearOp.view=rtv.Get();clearOp.data=clear;ui.Operation(clearOp);
        JSON state={{"inputAssembler",{{"elements",JSON::array({{{"semantic","POSITION"},{"index",0},{"format",16},{"slot",0},{"offset",0},{"classification",0},{"step",0}},{{"semantic","TEXCOORD"},{"index",0},{"format",16},{"slot",0},{"offset",8},{"classification",0},{"step",0}}})}}}};
        JSON command={{"kind",2},{"count",6},{"instances",2},{"firstInstance",0},{"start",0},{"base",0}};
        afw_compact_trial::Bytes vrBytes(reinterpret_cast<const uint8_t*>(vr),reinterpret_cast<const uint8_t*>(vr)+sizeof(vr)),tintBytes(reinterpret_cast<const uint8_t*>(tint),reinterpret_cast<const uint8_t*>(tint)+sizeof(tint));
        auto reader=[&](ID3D11Buffer* b)->const afw_compact_trial::Bytes*{return b==vrb.Get()?&vrBytes:b==tintb.Get()?&tintBytes:nullptr;};
        ui.Capture(c.Get(),program,{Bytes(pc.Get()).begin(),Bytes(pc.Get()).end()},state,command,reader);c->DrawIndexedInstanced(6,2,0,0,0);
        auto oracle=Pixels(d.Get(),c.Get(),nativeUI.Get());Save(folder/(std::to_string(realEye)+"-oracle.bin"),oracle);
        // Original inputs are now invalid for replay. Only owned snapshots can
        // reproduce the UI emitted before these mutations.
        const float bad[16]{};c->UpdateSubresource(vb.Get(),0,nullptr,bad,0,0);c->UpdateSubresource(tintb.Get(),0,nullptr,bad,0,0);const uint32_t black[4]{};c->UpdateSubresource(texture.Get(),0,nullptr,black,8,0);
        BytesVector depthBytes(w*h*4);for(UINT p=0;p<w*h;++p){uint32_t z=test>=2||realEye?0xbfffff:0x3fffff;memcpy(depthBytes.data()+p*4,&z,4);}auto sourceDepth=Image(d.Get(),w,h,DXGI_FORMAT_R24G8_TYPELESS,depthBytes.data());
        std::vector<float> targetDepth(w*h,test>=2||!realEye?.75f:.25f);auto generatedDepth=Image(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT,targetDepth.data());Ptr<ID3D11ShaderResourceView>generatedDepthView;HR(d->CreateShaderResourceView(generatedDepth.Get(),nullptr,&generatedDepthView),"generated depth view");
        std::vector<uint32_t> worldBytes(w*h,0xff302010);auto world=Image(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,worldBytes.data());Ptr<ID3D11ShaderResourceView>worldView;HR(d->CreateShaderResourceView(world.Get(),nullptr,&worldView),"world view");
        auto sourceUI=Image(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr);D3D11_BOX box{realEye*w,0,0,(realEye+1)*w,h,1};c->CopySubresourceRegion(sourceUI.Get(),0,0,0,0,nativeUI.Get(),0,&box);
        auto motion=Image(d.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT,worldBytes.data());afw_compact_trial::FinishedFrameOutput output;
        Check(output.Begin(c.Get(),frame,frame,realEye,w,h)&&output.Post(c.Get(),"tonemap",nullptr,nullptr,0)&&output.Post(c.Get(),"fullscreen_vr",nativeUI.Get(),world.Get(),1)&&output.Post(c.Get(),"ui_composite",nativeUI.Get(),world.Get(),2)&&output.Seal(c.Get(),nativeUI.Get(),world.Get(),2,nativeDepth.Get(),sourceDepth.Get(),nativeUI.Get(),motion.Get(),nativeUI.Get(),sourceUI.Get()),"source output");
        auto result=ui.Complete(c.Get(),output,worldView.Get(),generatedDepthView.Get(),true);auto records=ui.SavePending(c.Get(),folder/std::to_string(test),frame);
        Check(result.at("nativeRasterCoordinates")==true&&result.at("rasterWidth")==w*2&&result.at("shadedEyesPerReplay")==1,"native UI coordinates and selected-eye scissor");
        afw_compact_trial::FinishedFramePair pair;const std::array cameras{PairCamera(0,frame,w,h),PairCamera(1,frame,w,h)};
        auto rejected=[&](auto operation){bool failed=false;try{operation();}catch(const std::exception&){failed=true;}Check(failed,"invalid pair accepted");};
        rejected([&]{pair.Publish(c.Get(),output,cameras,ui,1-realEye,false);});
        auto stale=cameras;stale[realEye].sequence++;
        rejected([&]{pair.Publish(c.Get(),output,stale,ui,realEye,false);});
        afw_compact_trial::FinishedFrameUI missingUI;
        rejected([&]{pair.Publish(c.Get(),output,cameras,missingUI,realEye,false);});
        D3D11_QUERY_DESC qd{D3D11_QUERY_PIPELINE_STATISTICS,0};Ptr<ID3D11Query> query;HR(d->CreateQuery(&qd,&query),"pair query");
        c->Begin(query.Get());auto pairResult=pair.Publish(c.Get(),output,cameras,ui,realEye,true);c->End(query.Get());
        Check(pairResult["readyEyeMask"]==3&&pair.View(c.Get(),0)&&pair.View(c.Get(),1),"complete physical pair");
        rejected([&]{pair.Publish(c.Get(),output,cameras,ui,realEye,false);});
        D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);HRESULT queryStatus;
        while((queryStatus=c->GetData(query.Get(),&stats,sizeof(stats),0))==S_FALSE){Check(std::chrono::steady_clock::now()<deadline,"pair query timeout");SwitchToThread();}
        HR(queryStatus,"pair statistics");Check(!stats.IAVertices&&!stats.VSInvocations&&!stats.PSInvocations&&!stats.CSInvocations&&!stats.GSInvocations&&!stats.HSInvocations&&!stats.DSInvocations,"pair publication ran shaders");
        auto pairFolder=folder/std::to_string(test)/"pair";auto pairFiles=pair.SavePending(c.Get(),pairFolder,frame);
        for(UINT eye=0;eye<2;++eye){const auto published=Read(pairFolder/pairFiles[0]["planes"][eye]["file"].get<std::string>());
            const auto expected=eye==realEye?Pixels(d.Get(),c.Get(),world.Get()):BytesVector{};
            if(eye==realEye)Check(published.size()==expected.size()&&!memcmp(published.data(),expected.data(),expected.size()),"published real eye changed");
            else Check(published==Read(folder/std::to_string(test)/records[0]["planes"][2]["file"].get<std::string>()),"published target eye changed");
        }
        afw_compact_trial::FinishedPairConsumer consumer;
        auto boundarySource=Image(d.Get(),w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,oracle.data());
        Check(!consumer.Arm(c.Get(),frame,501,realEye,pair.View(c.Get(),0),pair.View(c.Get(),1),true,world.Get()),"reference requires complete native stereo boundary");
        auto arm=[&]{return consumer.Arm(c.Get(),frame,501,realEye,pair.View(c.Get(),0),pair.View(c.Get(),1),true,boundarySource.Get(),pair.Pin());};
        Check(arm(),"submission consumer arm");
        const UINT changed=0;const D3D11_BOX pixel{0,0,0,1,1,1};
        c->UpdateSubresource(boundarySource.Get(),0,&pixel,&changed,4,0); // A lazy reference copy would now be wrong.

        Check(!arm(),"incomplete consumer cannot be replaced");
        const D3D11_BOX left{0,0,0,w,h,1},right{w,0,0,w*2,h,1};
        Check(!consumer.Before(c.Get(),frame,501,1,nativeUI.Get(),right,false),"right-before-left rejected");
        Check(!consumer.Before(c.Get(),frame+1,501,0,nativeUI.Get(),left,false),"old consumer frame rejected");
        Check(!consumer.Before(c.Get(),frame,502,0,nativeUI.Get(),left,false),"old control sequence rejected");
        Check(!consumer.Before(c.Get(),frame,501,0,nativeUI.Get(),left,true),"unhandled vertical flip rejected");
        auto wrongBox=left;wrongBox.right--;Check(!consumer.Before(c.Get(),frame,501,0,nativeUI.Get(),wrongBox,false),"reduced eye rejected");
        wrongBox=right;Check(!consumer.Before(c.Get(),frame,501,0,nativeUI.Get(),wrongBox,false),"opposite physical crop rejected");
        Check(!consumer.After(c.Get(),frame,501,0,0),"ack without copy rejected");
        deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        c->Begin(query.Get());
        Check(consumer.Before(c.Get(),frame,501,0,nativeUI.Get(),left,false),"left copy before native Submit");
        Check(!consumer.Before(c.Get(),frame,501,0,nativeUI.Get(),left,false),"duplicate pending copy rejected");
        Check(!consumer.After(c.Get(),frame,501,0,1)&&!consumer.Complete(),"failed native Submit cannot complete pair");
        Check(consumer.After(c.Get(),frame,501,0,0),"left native Submit result");
        Check(!consumer.After(c.Get(),frame,501,0,0),"duplicate native result rejected");
        Check(consumer.Before(c.Get(),frame,501,1,nativeUI.Get(),right,false)&&consumer.After(c.Get(),frame,501,1,0),"right native Submit result");
        c->End(query.Get());
        Check(consumer.Complete(),"both submissions completed");
        while((queryStatus=c->GetData(query.Get(),&stats,sizeof(stats),0))==S_FALSE){Check(std::chrono::steady_clock::now()<deadline,"submission statistics timeout");SwitchToThread();}
        HR(queryStatus,"submission statistics");Check(!stats.IAVertices&&!stats.VSInvocations&&!stats.PSInvocations&&!stats.CSInvocations,"submission consumer ran shaders");
        for(UINT eye=0;eye<2;++eye){
            Check(Pixels(d.Get(),c.Get(),consumer.Copy(eye))==Pixels(d.Get(),c.Get(),pair.View(c.Get(),eye)),"consumer pair bytes exact");
            auto nativeBytes=Pixels(d.Get(),c.Get(),consumer.Native(eye));
            Check(Pixels(d.Get(),c.Get(),consumer.Boundary(eye))==nativeBytes,"same native image unchanged across submission boundary");
            for(UINT y=0;y<h;++y)Check(!memcmp(nativeBytes.data()+size_t(y)*w*4,oracle.data()+(size_t(y)*w*2+eye*w)*4,w*4),"native crop bytes exact");
        }
        consumer.Close();Check(!consumer.Copy(0),"closed consumer has no active view");
        auto consumed=consumer.SavePending(c.Get(),folder/std::to_string(test)/"submission",frame);
        Check(consumed.size()==1&&consumed[0]["planes"].size()==6,"deferred submission images retained");
        for(const auto& plane:consumed[0]["planes"]){
            const auto bytes=Read(folder/std::to_string(test)/"submission"/plane["file"].get<std::string>());
            Check(bytes.size()==size_t(w)*h*4,"deferred consumer file extent");
        }
        // Separate-eye sources and a second control generation reuse the API.
        Check(consumer.Arm(c.Get(),frame+1,502,realEye,pair.View(c.Get(),0),pair.View(c.Get(),1),false),"next consumer generation");
        for(UINT eye=0;eye<2;++eye)Check(consumer.Before(c.Get(),frame+1,502,eye,world.Get(),left,false)&&consumer.After(c.Get(),frame+1,502,eye,0),"separate native eye texture");
        consumer.Close();consumer.Reset();
        afw_compact_trial::FinishedPairRoute route;
        afw_compact_trial::FinishedPairHistory readiness;
        Check(!readiness.Ready(frame),"unobserved frame cannot be displayed");
        readiness.Observe(frame,false,false);Check(!readiness.Ready(frame),"cold frame is only a history primer");
        readiness.Observe(frame,true,false);Check(!readiness.Ready(frame),"world history alone is insufficient");
        readiness.Observe(frame,false,true);Check(!readiness.Ready(frame),"player history alone is insufficient");
        readiness.Observe(frame,true,true);Check(readiness.Ready(frame)&&!readiness.Ready(frame+1),"readiness belongs to its completed frame");
        readiness.Reset();Check(!readiness.Ready(frame),"frame reset revokes display readiness");
        const afw_compact_trial::FinishedPairRoute::Fovs expectedFov{{{-1.4f,.9f,.95f,-1.3f},{-.9f,1.4f,.96f,-1.34f}}};
        {
            afw_compact_trial::FinishedPairConsumer direct;
            afw_compact_trial::FinishedPairRoute live;
            auto hold=pair.Pin();const auto initialRefs=hold.use_count();
            const auto firstPixels=Pixels(d.Get(),c.Get(),pair.View(c.Get(),0));
            const auto secondPixels=Pixels(d.Get(),c.Get(),pair.View(c.Get(),1));
            Check(!direct.Arm(c.Get(),frame,501,realEye,pair.View(c.Get(),0),pair.View(c.Get(),1),true,boundarySource.Get(),hold,false),"saving requires an explicit observation");
            c->Begin(query.Get());
            for(UINT i=0;i<64;++i){
                const auto f=frame+2+i,control=600+i;
                Check(direct.Arm(c.Get(),f,control,realEye,pair.View(c.Get(),0),pair.View(c.Get(),1),false,boundarySource.Get(),hold,false),"observation-free submission arm");
                Check(live.Arm(c.Get(),f,control,w,h,pair.View(c.Get(),0),pair.View(c.Get(),1),expectedFov,expectedFov,0,0,hold),"direct route with observation disabled");
                Check(hold.use_count()==initialRefs+2,"validator and route independently retain the whole pair");
                Check(!direct.Before(c.Get(),f,control,1,nativeUI.Get(),right,false)&&
                    !direct.Before(c.Get(),f+1,control,0,nativeUI.Get(),left,false),"copyless mode retains ordering and identity guards");
                for(UINT eye=0;eye<2;++eye){
                    Check(direct.Before(c.Get(),f,control,eye,nativeUI.Get(),eye?right:left,false),"copyless submission validated");
                    Check(live.Next(c.Get(),f,control,eye)==pair.View(c.Get(),eye)&&live.Submitted(eye,0),"original completed image forwarded directly");
                    Check(direct.After(c.Get(),f,control,eye,0,true),"copyless runtime result recorded");
                }
                Check(direct.Complete()&&live.Succeeded()&&!direct.Copy(0)&&!direct.Native(0)&&!direct.Boundary(0),"copyless mode has no diagnostic images");
                const auto observation=direct.Observation();Check(!observation["enabled"].get<bool>()&&
                    observation["textureAllocations"]==0&&observation["copyCommands"]==0,"copyless submission allocates and copies nothing");
                direct.Close();Check(hold.use_count()==initialRefs,"completed direct pair releases both leases");++copylessFrames;
            }
            c->End(query.Get());deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
            while((queryStatus=c->GetData(query.Get(),&stats,sizeof(stats),0))==S_FALSE){Check(std::chrono::steady_clock::now()<deadline,"copyless statistics timeout");SwitchToThread();}
            HR(queryStatus,"copyless statistics");Check(!stats.IAVertices&&!stats.VSInvocations&&!stats.PSInvocations&&!stats.CSInvocations,"copyless validation runs no shader stages");
            Check(Pixels(d.Get(),c.Get(),pair.View(c.Get(),0))==firstPixels&&Pixels(d.Get(),c.Get(),pair.View(c.Get(),1))==secondPixels,"copyless submission preserves both encoded images");
            Check(direct.SavePending(c.Get(),folder/std::to_string(test)/"copyless",frame+100).empty(),"no hidden deferred capture in copyless mode");
        }
        Check(afw_compact_trial::FinishedPairRoute::FromOpenVR(-1.4f,.9f,-1.3f,.95f)==expectedFov[0],"asymmetric OpenVR top/bottom map to XR up/down without sign changes");
        auto observedFov=expectedFov;
        auto* leftImage=pair.View(c.Get(),0);auto* rightImage=pair.View(c.Get(),1);
        auto retained=pair.Pin();const auto beforeRoute=retained.use_count();
        auto armRoute=[&](unsigned flags=0,int color=0){return route.Arm(c.Get(),frame,501,w,h,leftImage,rightImage,expectedFov,observedFov,color,flags,pair.Pin());};
        observedFov[1][0]+=.01f;Check(!armRoute(),"both physical-eye projections validated before the first Submit");
        observedFov=expectedFov;std::swap(observedFov[0],observedFov[1]);Check(!armRoute(),"swapped eye projections rejected");
        observedFov=expectedFov;observedFov[1][2]=NAN;Check(!armRoute(),"nonfinite projection rejected");
        observedFov=expectedFov;observedFov[0][1]+=.000002f;
        Check(!armRoute(1)&&!armRoute(0,2),"extended submit protocols and linear interpretation rejected");
        Check(!route.Arm(c.Get(),frame,501,w+1,h,leftImage,rightImage,expectedFov,observedFov,0,0),"hidden resolution change rejected");
        c->Begin(query.Get());Check(armRoute(),"route pins complete pair with float reconstruction tolerance");
        Check(retained.use_count()==beforeRoute+1,"route retains storage lease independently");
        Check(!armRoute()&&!route.Next(c.Get(),frame,501,1),"active route cannot be replaced or start with right eye");
        Check(!route.Next(c.Get(),frame+1,501,0)&&!route.Next(c.Get(),frame,502,0),"route enforces frame and control identity");
        Check(route.Next(c.Get(),frame,501,0)==leftImage&&route.Submitted(0,0),"first physical eye forwarded directly");
        Check(!route.Next(c.Get(),frame,501,0)&&!route.Submitted(0,0),"duplicate first eye rejected");
        pair.Begin();Check(!pair.View(c.Get(),0)&&!pair.View(c.Get(),1),"pair invalidated on next frame");
        output.Reset();Check(retained.use_count()==beforeRoute-1,"in-flight route keeps lease after frame owners reset");
        Check(route.Next(c.Get(),frame,501,1)==rightImage&&route.Submitted(1,0)&&route.Succeeded(),"route retains second eye independently of capture lifetime");
        Check(retained.use_count()==beforeRoute-2,"completed pair releases route lease");
        Check(!route.Active()&&!route.Next(c.Get(),frame,501,1),"completed route cannot be reused");
        Check(armRoute(0,1)&&route.Submitted(0,101)&&route.Next(c.Get(),frame,501,1)==rightImage&&route.Submitted(1,0)&&!route.Succeeded(),"runtime failure cannot select a native partner for an already selected pair");
        route.Reset();c->End(query.Get());
        deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while((queryStatus=c->GetData(query.Get(),&stats,sizeof(stats),0))==S_FALSE){Check(std::chrono::steady_clock::now()<deadline,"route statistics timeout");SwitchToThread();}
        HR(queryStatus,"route statistics");Check(!stats.IAVertices&&!stats.VSInvocations&&!stats.PSInvocations&&!stats.CSInvocations,"submission routing ran shaders");
        Ptr<ID3D11RenderTargetView> restoredTarget;c->OMGetRenderTargets(1,&restoredTarget,nullptr);Check(restoredTarget==rtv,"UI restored native target");
        Ptr<ID3D11VertexShader> restoredVertex;c->VSGetShader(&restoredVertex,nullptr,nullptr);Check(restoredVertex==vs,"UI restored native shader");
        const auto file=folder/std::to_string(test);auto control=Read(file/records[0]["planes"][0]["file"].get<std::string>()),target=Read(file/records[0]["planes"][1]["file"].get<std::string>()),final=Read(file/records[0]["planes"][2]["file"].get<std::string>());
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const size_t p=(y*w+x)*4,a=(y*w*2+x+realEye*w)*4,b=(y*w*2+x+(1-realEye)*w)*4;
            Check(!memcmp(control.data()+p,oracle.data()+a,4),"source UI replay differs");if(memcmp(target.data()+p,oracle.data()+b,4)){std::cerr<<"eye "<<realEye<<" pixel "<<x<<","<<y<<" target/oracle ";for(UINT k=0;k<4;++k)std::cerr<<unsigned(uint8_t(target[p+k]))<<"/"<<unsigned(oracle[b+k])<<" ";std::cerr<<"\n";throw std::runtime_error("target UI replay differs");}
            for(UINT k=0;k<4;++k){float expected=std::min(255.f,uint8_t(target[p+k])+reinterpret_cast<const uint8_t*>(worldBytes.data())[p+k]*(uint8_t(target[p+3])/255.f));Check(std::abs(uint8_t(final[p+k])-expected)<=1.01f,"UI composition");}}
        results.push_back(result);
    }
    c->ClearState();UINT warnings=0;for(UINT64 i=0;i<debug->GetNumStoredMessages();++i){SIZE_T n=0;debug->GetMessage(i,nullptr,&n);BytesVector bytes(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());debug->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"UI D3D warnings");std::ofstream(folder/"result.json")<<JSON({{"passed",true},{"debugWarnings",warnings},{"copylessSubmissionFrames",copylessFrames},{"retainedInputsImmutable",true},{"bothEyePixelsExact",true},{"scissorsExact",true},{"nativeRasterCoordinates",true},{"fullWidthPrecisionTested",true},{"publishedPairBytesExact",true},{"publicationShaderInvocations",0},{"publicationInvalidationTested",true},{"submissionConsumerTested",true},{"nativeSubmissionReferenceTested",true},{"submissionRouteTested",true},{"submissionRouteShaderInvocations",0},{"submissionConsumerShaderInvocations",0},{"stateRestored",true},{"results",results}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
