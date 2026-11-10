#include "AFWCompactFeatureFixture.h"
#include "../src/AFWDirectStereoWarp.h"
#include "../src/AFWDirectStereoTiming.h"
#include "../src/AFWDirectStereoRuntime.h"
#include "AFWDirectStereoWaterHistoryFixture.h"
using JSON=nlohmann::json;
static UINT waterDrawIssues=0;
static void STDMETHODCALLTYPE CountWaterDraw(ID3D11DeviceContext* c,UINT count,UINT start){
    ++waterDrawIssues;using Draw=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT);
    reinterpret_cast<Draw>((*reinterpret_cast<uintptr_t**>(c))[13])(c,count,start);
}
static Ptr<ID3D11Texture2D> Plane(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,UINT flags,const void* bytes=nullptr){
    D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.Format=format;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.BindFlags=flags;
    D3D11_SUBRESOURCE_DATA data{bytes,w*4};Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,bytes?&data:nullptr,&t),"plane");return t;
}
static std::vector<uint32_t> Pixels(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t){
    D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> out;HR(d->CreateTexture2D(&td,nullptr,&out),"readback");c->CopyResource(out.Get(),t);D3D11_MAPPED_SUBRESOURCE m{};
    HR(c->Map(out.Get(),0,D3D11_MAP_READ,0,&m),"map");std::vector<uint32_t> result(td.Width*td.Height);
    for(UINT y=0;y<td.Height;++y)memcpy(result.data()+y*td.Width,static_cast<const uint8_t*>(m.pData)+y*m.RowPitch,td.Width*4);
    c->Unmap(out.Get(),0);return result;
}
#include "AFWDirectStereoQualityFixture.h"
int main(int argc,char** argv)try{
    Check(argc==4||argc==5,"hardware|warp programs.json report.json [paired|source|continuous]");const bool software=std::string(argv[1])=="warp";
    const bool offcenter=argc==5&&std::string(argv[4])=="source-offcenter";
    const bool paired=argc==5&&std::string(argv[4])=="paired",source=offcenter||(argc==5&&std::string(argv[4])=="source");
    const bool waterOnly=argc==5&&std::string(argv[4])=="water";
    const bool continuous=argc==5&&std::string(argv[4])=="continuous";
    Check(argc==4||paired||source||waterOnly||continuous,"diagnostic mode argument");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,software?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,
        nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");
    JSON nativeWaterTest;
    UINT materialLayoutCases=0,finalLayoutCases=0,playerRangeCases=0;
    const auto materialManifest=JSON::parse(Read(argv[2]));
    if(materialManifest.value("playerDepthRanges",false))for(UINT index:{1u,2u}){
        auto wrong=materialManifest;wrong["player"][index]=wrong.at("player").at(3);bool rejected=false;
        try{afw_direct::LiveWarp probe;probe.Enable(wrong);}catch(const std::runtime_error& e){rejected=std::string(e.what())=="live_player_depth_range_contract";}
        Check(rejected,"mixed-depth capability requires paired shader layout");++playerRangeCases;
    }
    if(materialManifest.contains("finalComposePacked"))for(const char* key:{"edgeCompose","uiComposePacked"}){
        auto wrong=materialManifest;wrong["finalComposePacked"]=wrong.at(key);bool rejected=false;
        try{afw_direct::LiveWarp probe;probe.Enable(wrong);}catch(const std::runtime_error& e){rejected=std::string(e.what())=="live_final_compose_contract";}
        Check(rejected,"old final shader layout refused");++finalLayoutCases;
    }
    if(materialManifest.contains("materialMotion"))for(UINT mode=0;mode<2;++mode){
        auto wrong=materialManifest;
        if(mode==0)wrong["cooperativeMaterial"]=!wrong.value("cooperativeMaterial",false);
        else{wrong["cooperativeMaterial"]=true;wrong.erase("materialMotion");}
        bool rejected=false;
        try{afw_direct::LiveWarp probe;probe.Enable(wrong);}catch(const std::runtime_error& e){rejected=std::string(e.what())=="live_material_group_contract";}
        Check(rejected,"material dispatch layout mismatch refused before execution");++materialLayoutCases;
    }
    if(JSON::parse(Read(argv[2])).contains("waterMaterialEvidence")){
        afw_direct::WaterMaterialEvidence material;
        for(const auto& entry:JSON::parse(Read(argv[2])).at("waterMaterialEvidence"))
            material.Add(afw_direct::Digest(entry.at("nativeSHA256")),afw_direct::VerifiedFile(entry.at("diagnostic")));
        Check(material.Enabled(),"actual native material diagnostic shader contract");
    }
    if(JSON::parse(Read(argv[2])).contains("nativeWaterHistory"))nativeWaterTest=NativeWaterHistoryFixture(d.Get(),c.Get(),std::filesystem::absolute(argv[2]));
    if(waterOnly){
        for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<uint8_t> b(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());
            info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("water D3D warning");}}
        std::ofstream(argv[3])<<nativeWaterTest.dump(2);std::cout<<nativeWaterTest.dump()<<'\n';return 0;}
    constexpr UINT W=97,H=53,A=2*W;
    std::vector<uint32_t> color(A*H),ui(A*H,0xff000000u),z(A*H,0x00ff0000),motion(A*H,0);
    for(UINT y=0;y<H;++y)for(UINT x=0;x<A;++x)color[y*A+x]=x<W?0xff3030c0u:0xff30c030u;
    // A separate, opaque blue UI patch in both eyes, after world reconstruction.
    for(UINT e=0;e<2;++e)for(UINT y=12;y<20;++y)for(UINT x=20;x<30;++x)ui[y*A+e*W+x]=0x00ff0000u;
    auto final=Plane(d.Get(),A,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET,color.data());
    auto depth=Plane(d.Get(),A,H,DXGI_FORMAT_R24G8_TYPELESS,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL,z.data());
    auto mv=Plane(d.Get(),A,H,DXGI_FORMAT_R16G16_FLOAT,D3D11_BIND_SHADER_RESOURCE,motion.data());
    Ptr<ID3D11ShaderResourceView> motionView;HR(d->CreateShaderResourceView(mv.Get(),nullptr,&motionView),"motion input view");
    auto uit=Plane(d.Get(),A,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET,ui.data());
    Ptr<ID3D11RenderTargetView> uiRT;Ptr<ID3D11ShaderResourceView> uiView;
    HR(d->CreateRenderTargetView(uit.Get(),nullptr,&uiRT),"UI target");HR(d->CreateShaderResourceView(uit.Get(),nullptr,&uiView),"UI input");
    const float emptyUI[4]{0,0,0,1};
    std::array<uint8_t,0x4000> renderer{};
    auto slot=[&](size_t offset,ID3D11Texture2D* t){memcpy(renderer.data()+offset,&t,sizeof(t));};
    slot(0xa60+114*0x30,final.Get());slot(0x21d0,depth.Get());slot(0xa60+7*0x30,mv.Get());slot(0xa60+14*0x30,uit.Get());
    Ptr<ID3D11RenderTargetView> rt;HR(d->CreateRenderTargetView(final.Get(),nullptr,&rt),"rt");
    D3D11_DEPTH_STENCIL_VIEW_DESC dd{};dd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    Ptr<ID3D11DepthStencilView> dsv;HR(d->CreateDepthStencilView(depth.Get(),&dd,&dsv),"depth view");
    std::array<Ptr<ID3D11VertexShader>,2> materialVS;std::array<afw_compact_shader::Bytes,2> materialCode;Ptr<ID3D11PixelShader> materialPS;
    Includes materialIncludes;
    const std::string material=R"(struct O{float4 p:SV_Position;float4 current:POSITION1;float4 previous:POSITION2;};
      O main(uint id:SV_VertexID){float2 xy=id==0?float2(-4,-4):id==1?float2(4,-4):float2(0,4);O o;
        o.current=o.previous=float4(xy,30,1);o.p=float4(xy,float(1000.0/995.0*30-5000.0/995.0),30);
        o.p.x=o.p.x*.5+(AFW_COMPACT_EYE? .5:-.5)*o.p.w;return o;})";
    for(UINT e=0;e<2;++e){auto b=Compile(materialIncludes,material,e,{},"vs_5_0");auto bytes=Bytes(b.Get());materialCode[e]={bytes.begin(),bytes.end()};HR(d->CreateVertexShader(bytes.data(),bytes.size(),nullptr,&materialVS[e]),"material vertex");}
    auto ps=Compile(materialIncludes,"float4 main():SV_Target{return float4(1,1,1,1);}",-1,{},"ps_5_0");HR(d->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&materialPS),"material pixel");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"material raster");
    const char* shader=R"(
      cbuffer Cameras:register(b12){row_major float4x4 CameraView[2];row_major float4x4 CameraViewProj[2];
        row_major float4x4 CameraPreviousViewProjUnjittered[2];float4 CameraPosAdjust[2];float4 CameraPreviousPosAdjust[2];row_major float4x4 CameraProj[2];};
      float4 main(uint id:SV_VertexID):SV_Position{return CameraView[id%2][0]+CameraViewProj[id%2][0]+CameraPreviousViewProjUnjittered[id%2][0]+
        CameraPosAdjust[id%2]+CameraPreviousPosAdjust[id%2]+CameraProj[id%2][0];})";
    Includes inc;auto blob=Compile(inc,shader,-1,{},"vs_5_0");auto code=Bytes(blob.Get());afw_compact_shader::Bytes native(code.begin(),code.end());
    afw_compact_trial::FinishedFrameCamera::Layout layout;Check(afw_compact_trial::FinishedFrameCamera::Reflect(native,layout),"camera layout");
    std::vector<uint8_t> cameraBytes(layout.size);std::array<float,16> identity{},projection{};for(UINT i=0;i<4;++i)identity[i*5]=1;
    projection[0]=projection[5]=1;projection[10]=1000.f/995;projection[11]=-5000.f/995;projection[14]=1;
    for(UINT e=0;e<2;++e){for(UINT f:{0u,1u,2u,5u})memcpy(cameraBytes.data()+layout.offsets[f]+e*64,f==0?identity.data():projection.data(),64);
        float origin[4]{e?3.2f:-3.2f};for(UINT f:{3u,4u})memcpy(cameraBytes.data()+layout.offsets[f]+e*16,origin,16);}
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=layout.size;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"cb");
    afw_direct::Constants constants;afw_native_resource::Operation upload{};upload.kind=afw_native_resource::Kind::Update;upload.destination=cb.Get();upload.data=cameraBytes.data();constants.Observe(upload);
    afw_direct::LiveWarp live;live.Enable(JSON::parse(Read(argv[2])));Check(live.Prepare(c.Get(),renderer.data(),A,H),"prepare adapter");
    const auto waterProgram=afw_direct::VerifiedFile(JSON::parse(Read(argv[2])).at("waterMaterials").at(0));
    Ptr<ID3D11PixelShader> waterPS;HR(d->CreatePixelShader(waterProgram.data(),waterProgram.size(),nullptr,&waterPS),"native water program");
    afw_direct_post::NotePixel(waterPS.Get(),waterProgram.data(),waterProgram.size());
    Ptr<ID3D11ShaderReflection> waterReflection;Check(afw_compact_shader::Reflection(waterProgram,afw_compact_shader::Stage::Pixel,waterReflection),"water reflection");
    D3D11_SHADER_INPUT_BIND_DESC waterBinding{};HR(waterReflection->GetResourceBindingDescByName("PerMaterial",&waterBinding),"water material binding");
    auto* waterBuffer=waterReflection->GetConstantBufferByName("PerMaterial");D3D11_SHADER_BUFFER_DESC waterDescription{};HR(waterBuffer->GetDesc(&waterDescription),"water buffer");
    std::vector<uint8_t> waterBytes(waterDescription.Size);
    D3D11_SHADER_VARIABLE_DESC fog{},nearColor{};HR(waterBuffer->GetVariableByName("FogParam")->GetDesc(&fog),"water fog");HR(waterBuffer->GetVariableByName("FogNearColor")->GetDesc(&nearColor),"water fog color");
    const float opticalRange[4]{0,0,256,256},opticalPower[4]{0,0,0,1};memcpy(waterBytes.data()+fog.StartOffset,opticalRange,16);memcpy(waterBytes.data()+nearColor.StartOffset,opticalPower,16);
    Ptr<ID3D11Buffer> waterCB;bd.ByteWidth=waterDescription.Size;HR(d->CreateBuffer(&bd,nullptr,&waterCB),"water material constants");
    afw_native_resource::Operation waterUpload{};waterUpload.kind=afw_native_resource::Kind::Update;waterUpload.destination=waterCB.Get();waterUpload.data=waterBytes.data();constants.Observe(waterUpload);
    c->UpdateSubresource(waterCB.Get(),0,nullptr,waterBytes.data(),0,0);
    std::vector<uint32_t> opaqueData(A*H,0x00ffff00u),coverageData(A*H,0x00ff0000u);
    auto opaqueWater=Plane(d.Get(),A,H,DXGI_FORMAT_R24G8_TYPELESS,D3D11_BIND_SHADER_RESOURCE,opaqueData.data());
    auto waterCoverage=Plane(d.Get(),A,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,coverageData.data());
    Ptr<ID3D11ShaderResourceView> opaqueWaterView,waterCoverageView;
    D3D11_SHADER_RESOURCE_VIEW_DESC waterView{};waterView.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;waterView.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;waterView.Texture2D.MipLevels=1;
    HR(d->CreateShaderResourceView(opaqueWater.Get(),&waterView,&opaqueWaterView),"live water depth");HR(d->CreateShaderResourceView(waterCoverage.Get(),nullptr,&waterCoverageView),"live water coverage");
    const std::array<float,8> fov{-1,1,-1,1,-1,1,-1,1};Ptr<ID3D11Texture2D> packed;
    UINT pixelChecks=0,playerPixelChecks=0;
    for(UINT frame=1;frame<=12;++frame){
        const UINT eye=frame&1;live.Begin(frame,eye,true);c->ClearState();c->UpdateSubresource(final.Get(),0,nullptr,color.data(),A*4,0);c->UpdateSubresource(cb.Get(),0,nullptr,cameraBytes.data(),0,0);
        c->VSSetConstantBuffers(layout.slot,1,cb.GetAddressOf());const D3D11_VIEWPORT vp{0,0,float(A),float(H),0,1};c->RSSetViewports(1,&vp);
        live.Camera(c.Get(),native,constants,int64_t(frame)*1000000);Check(live.MatchesProjection(fov),"current native camera FOV");
        c->OMSetRenderTargets(1,rt.GetAddressOf(),dsv.Get());c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,0.996f,0);
        c->RSSetState(raster.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(materialVS[eye].Get(),nullptr,0);c->PSSetShader(materialPS.Get(),nullptr,0);
        {auto lease=live.PlayerDraw(c.Get(),materialCode[eye],3,1);c->Draw(3,0);}
        c->PSSetShader(waterPS.Get(),nullptr,0);c->PSSetConstantBuffers(waterBinding.BindPoint,1,waterCB.GetAddressOf());c->PSSetShaderResources(7,1,opaqueWaterView.GetAddressOf());
        live.WaterMaterial(c.Get(),constants);c->PSSetShaderResources(4,1,waterCoverageView.GetAddressOf());live.WaterBlend(c.Get());
        live.World(c.Get());c->UpdateSubresource(uit.Get(),0,nullptr,ui.data(),A*4,0);live.UI(c.Get());
        c->ClearRenderTargetView(uiRT.Get(),emptyUI); // Native may reuse UI storage before Submit.
        auto nativeBefore=Pixels(d.Get(),c.Get(),final.Get());
        packed=live.Complete(final.Get(),fov);Check(bool(packed),"completed partner");
        Ptr<ID3D11RenderTargetView> after;c->OMGetRenderTargets(1,&after,nullptr);Check(after==rt,"graphics bindings restored");
        auto pixels=Pixels(d.Get(),c.Get(),packed.Get());const UINT target=1-eye;
        Check(pixels[16*A+target*W+25]==0x00ff0000u,"target UI exact");
        Check(pixels[30*A+target*W+65]==((frame>1?!eye:eye)?0xff30c030u:0xff3030c0u),"water uses previous real target eye after priming, never current native partner");pixelChecks+=2;
        unsigned white=0;for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x)white+=pixels[y*A+target*W+x]==0xffffffffu;
        Check(white>5,"retained player material visible in target eye");++playerPixelChecks;
        Check(Pixels(d.Get(),c.Get(),final.Get())==nativeBefore,"native source unmodified");
    }
    auto report=live.Report();Check(report.at("completed")==12,"all frames completed");Check(report.at("storageAllocations")==12,"four-plane preallocated banks reused");
    Check(report.at("storageOwnedBytes")==uint64_t(W)*H*48,"unused composite images not allocated");
    Check(report.at("copyBytesAvoidedPerGeneratedFrame")==uint64_t(W)*H*8,"two full-eye copies removed");
    Check(report.at("finalPackedComposition")==materialManifest.contains("finalComposePacked"),"final fused path selected");
    Check(report.at("finalIntermediateBytesAvoided")==uint64_t(W)*H*(materialManifest.contains("finalComposePacked")?8:0),"final intermediates omitted");
    Check(report.at("retainedPlayerDraws")==12,"original player positions retained");
    Check(report.at("waterFrames")==12,"water correction executed through live reconstruction");
    Check(report.at("historyUsed").get<unsigned>()>=10,"consecutive live history retained");
    if(JSON::parse(Read(argv[2])).contains("waterAppearance"))
        Check(report.at("staticAppearanceEnabled").get<bool>()&&report.at("staticAppearanceAvailableFrames").get<unsigned>()>=10,"guarded appearance supplied through live adapter");
    if(JSON::parse(Read(argv[2])).contains("historyPrimaryWorld"))Check(report.at("worldHistoryPrimary").get<bool>(),"history-primary live programs installed together");
    if(JSON::parse(Read(argv[2])).contains("materialMotion"))Check(report.at("materialMotionEnabled").get<bool>()&&report.at("materialMotionFrames")==11,
        "material correspondence supplied exactly on eligible historical frames");
    live.Begin(50,0,false);live.Begin(51,1,true);c->VSSetConstantBuffers(layout.slot,1,cb.GetAddressOf());D3D11_VIEWPORT vp{0,0,float(A),float(H),0,1};c->RSSetViewports(1,&vp);
    live.Camera(c.Get(),native,constants);c->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);live.World(c.Get());live.UI(c.Get());live.Complete(final.Get(),fov);
    auto changed=fov;changed[0]-=.1f;Check(!live.MatchesProjection(changed),"changed FOV rejected");
    afw_direct::DirectSchedule schedule;schedule.WithWarp();schedule.Tick(3,0,true);schedule.Tick(4,1,true);
    std::array<UINT,6> phases{};for(UINT f=0;f<6000;++f){schedule.Tick(3,10000+f*20,true);if(schedule.Armed()){
        ++phases[schedule.Phase()];Check(schedule.Reduced()==(schedule.Phase()>=1&&schedule.Phase()<=4),"reduced schedule");
        Check(schedule.Warp()==(schedule.Phase()==2||schedule.Phase()==3),"warp schedule");}}
    Check(schedule.Phase()==6&&*std::min_element(phases.begin(),phases.end())>=360,"balanced six phases");
    std::array<afw_finished_world::Camera,2> cameras;
    Check(afw_compact_trial::FinishedFrameCamera::Decode(layout,cameraBytes,3,1,1000000000,W,H,2,0,1,cameras),"jitter fixture camera");
    auto prior=cameras[1];prior.sequence=2;prior.displayTime-=10000000;
    const float jitter=1.f/W;cameras[1].vp[8]+=jitter;
    for(UINT i=0;i<2;++i)cameras[1].renderFov[i]-=jitter;cameras[1].displayFov=cameras[1].renderFov;
    afw_finished_world::FramePlan jitterPlan;
    Check(afw_finished_world::Plan(cameras[0],cameras[1],&prior,100000000,jitterPlan,1.001f)&&jitterPlan.hasHistory,"subpixel jitter keeps history using actual transforms");
    Check(afw_finished_world::Plan(cameras[0],cameras[1],&prior,100000000,jitterPlan)&&!jitterPlan.hasHistory,"default strict history unchanged");
    auto changedFov=cameras[1];changedFov.renderFov[0]-=.1f;
    Check(!afw_finished_world::CompatibleRasterFov(prior,changedFov,1.001f),"span change rejected");
    changedFov=prior;for(UINT i=0;i<2;++i)changedFov.renderFov[i]+=3.f/W;
    Check(!afw_finished_world::CompatibleRasterFov(prior,changedFov,1.001f),"large center change rejected");
    // Test the actual Runtime -> native selected draw -> final world boundary
    // -> first/second Submit integration, not only the isolated adapter.
    const auto folder=std::filesystem::absolute(std::filesystem::path(argv[3]).replace_extension(".fixture"));
    std::filesystem::create_directories(folder);
    auto receipt=[&](const std::filesystem::path& path){auto bytes=afw_direct::File(path);afw_compact_shader::Digest hash{};
        Check(afw_compact_shader::Hash(bytes,hash),"receipt hash");return JSON{{"path",path.string()},{"sha256",afw_compact_shader::Hex(hash)}};};
    auto artifact=[&](const std::string& name,ID3DBlob* b){auto path=folder/name;std::ofstream f(path,std::ios::binary);
        f.write(static_cast<const char*>(b->GetBufferPointer()),b->GetBufferSize());f.close();return receipt(path);};
    const std::string cameraDeclaration(shader, std::string(shader).find("float4 main"));
    const std::string runtimeVertex=cameraDeclaration+R"(
      struct O{float4 p:SV_Position;float4 current:POSITION1;float4 previous:POSITION2;};
      O main(uint id:SV_VertexID,uint instance:SV_InstanceID,float2 unused:POSITION){
      #ifdef AFW_COMPACT_EYE
        uint eye=AFW_COMPACT_EYE;
      #else
        uint eye=instance&1;
      #endif
        float2 xy=id==0?float2(-4,-4):id==1?float2(4,-4):float2(0,4);xy+=unused;
        O o;o.current=o.previous=float4(xy,30,1);o.p=mul(CameraViewProj[eye],o.current);
        o.p.x=o.p.x*.5+(eye? .5:-.5)*o.p.w;return o;})";
    auto nv=Compile(inc,runtimeVertex,-1,{},"vs_5_0");
    JSON program{{"original",artifact("native.bin",nv.Get())},{"stage",0},{"recipe",{{"path","fixture.hlsl"},{"entry","main"},{"profile","vs_5_0"},{"flags",0},{"macros",JSON::array()}}}};
    program["cameras"]=JSON::array();for(UINT e=0;e<2;++e){auto ev=Compile(inc,runtimeVertex,e,{},"vs_5_0");program["cameras"].push_back(artifact("eye"+std::to_string(e)+".bin",ev.Get()));}
    JSON manifest{{"schema",1},{"kind","native_coordinate_direct_selectors"},{"passed",true},{"constantBuffersUnchanged",true},
        {"pixelShadersUnchanged",true},{"textureStorageUnchanged",true},{"compiler",{{"sha256",program.at("original").at("sha256")}}},{"programs",JSON::array({program})}};
    const auto mp=folder/"programs.json";std::ofstream(mp)<<manifest.dump();
    Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"query coverage");
    Check(afw_ui_capture::LayoutHooks::Attach(d.Get()),"layout metadata hook");
    Ptr<ID3D11VertexShader> nativeVS;Ptr<ID3D11InputLayout> inputLayout;
    HR(d->CreateVertexShader(nv->GetBufferPointer(),nv->GetBufferSize(),nullptr,&nativeVS),"runtime vertex");
    Check(afw_ui_capture::Store(nativeVS.Get(),afw_ui_capture::Bytecode,nv->GetBufferPointer(),UINT(nv->GetBufferSize())),"native code metadata");
    D3D11_INPUT_ELEMENT_DESC element{"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
    HR(d->CreateInputLayout(&element,1,nv->GetBufferPointer(),nv->GetBufferSize(),&inputLayout),"runtime layout");
    Ptr<ID3D11Buffer> vertices,stereo;const float zeros[12]{};D3D11_BUFFER_DESC vd{};vd.ByteWidth=sizeof(zeros);vd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{zeros};HR(d->CreateBuffer(&vd,&initial,&vertices),"runtime vertices");vd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;HR(d->CreateBuffer(&vd,nullptr,&stereo),"stereo buffer");
    const float stereoData[12]{0,1,-.5f,.5f};
    auto tone=Plane(d.Get(),A,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE);
    Ptr<ID3D11ShaderResourceView> toneView;HR(d->CreateShaderResourceView(tone.Get(),nullptr,&toneView),"tone view");
    slot(0xa60+1*0x30,final.Get());slot(0xa60+41*0x30,tone.Get());
    auto fullVS=Compile(inc,"struct O{float4 p:SV_Position;float2 uv:TEXCOORD0;};O main(uint id:SV_VertexID){O o;o.p=float4(id==1?3:-1,id==2?3:-1,0,1);o.uv=o.p.xy*float2(.5,-.5)+.5;return o;}",-1,{},"vs_5_0");
    auto fullPS=Compile(inc,"Texture2D<float4> t:register(t0);float4 main(float4 p:SV_Position):SV_Target{return t.Load(int3(p.xy,0));}",-1,{},"ps_5_0");
    Ptr<ID3D11VertexShader> fullscreenVS;Ptr<ID3D11PixelShader> fullscreenPS;
    HR(d->CreateVertexShader(fullVS->GetBufferPointer(),fullVS->GetBufferSize(),nullptr,&fullscreenVS),"fullscreen vertex");
    HR(d->CreatePixelShader(fullPS->GetBufferPointer(),fullPS->GetBufferSize(),nullptr,&fullscreenPS),"fullscreen pixel");
    const auto* contract=afw_compact_trial::FindPostContract("fullscreen_vr");afw_compact_shader::Digest tag{};
    auto digit=[](char ch){return ch<='9'?ch-'0':ch-'a'+10;};for(size_t i=0;i<32;++i)tag[i]=uint8_t(digit(contract->hash[2*i])*16+digit(contract->hash[2*i+1]));
    // Synthetic fixture explicitly supplies the contract identity. Production
    // only gets this tag from hashing the actual native shader at creation.
    HR(fullscreenPS->SetPrivateData(afw_direct_post::PixelIdentity,sizeof(tag),tag.data()),"fixture post identity");
    Ptr<ID3D11PixelShader> uiCompositePS;HR(d->CreatePixelShader(fullPS->GetBufferPointer(),fullPS->GetBufferSize(),nullptr,&uiCompositePS),"UI composite");
    contract=afw_compact_trial::FindPostContract("ui_composite");
    for(size_t i=0;i<32;++i)tag[i]=uint8_t(digit(contract->hash[2*i])*16+digit(contract->hash[2*i+1]));
    HR(uiCompositePS->SetPrivateData(afw_direct_post::PixelIdentity,sizeof(tag),tag.data()),"UI identity");
    // Reproduce both recorded native water-consumer attachment states, through
    // Runtime::Draw rather than calling LiveWater::Blend directly. Fixture
    // shaders supply contract tags explicitly; production tags actual bytecode.
    auto waterColor=Plane(d.Get(),A,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET);
    Ptr<ID3D11ShaderResourceView> waterColorView;Ptr<ID3D11RenderTargetView> waterColorRT;
    HR(d->CreateShaderResourceView(waterColor.Get(),nullptr,&waterColorView),"water color input");
    HR(d->CreateRenderTargetView(waterColor.Get(),nullptr,&waterColorRT),"water material output");slot(0xa60+88*0x30,waterColor.Get());
    std::array<Ptr<ID3D11Texture2D>,2> waterHistory,waterMasks;
    std::array<Ptr<ID3D11RenderTargetView>,2> waterHistoryRT;
    std::array<Ptr<ID3D11ShaderResourceView>,2> waterHistoryView,waterMaskView;
    for(UINT i=0;i<2;++i){
        waterHistory[i]=Plane(d.Get(),A,H,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET);
        waterMasks[i]=Plane(d.Get(),A,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,coverageData.data());
        HR(d->CreateRenderTargetView(waterHistory[i].Get(),nullptr,&waterHistoryRT[i]),"water history output");
        HR(d->CreateShaderResourceView(waterHistory[i].Get(),nullptr,&waterHistoryView[i]),"water history input");
        HR(d->CreateShaderResourceView(waterMasks[i].Get(),nullptr,&waterMaskView[i]),"water mask input");
        slot(0xa60+(89+i)*0x30,waterHistory[i].Get());slot(0xa60+(4+i)*0x30,waterMasks[i].Get());
    }
    Ptr<ID3D11PixelShader> waterFixturePS,waterBlendPS;
    HR(d->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&waterFixturePS),"water fixture material");
    Check(afw_compact_shader::Hash(waterProgram,tag),"water material tag");
    HR(waterFixturePS->SetPrivateData(afw_direct_post::PixelIdentity,sizeof(tag),tag.data()),"water fixture identity");
    auto blendCode=Compile(inc,"Texture2D<float4> t:register(t0);struct O{float4 a:SV_Target0;float4 b:SV_Target1;};O main(float4 p:SV_Position){O o;o.a=t.Load(int3(p.xy,0));o.b=float4(.1,.2,.3,1);return o;}",-1,{},"ps_5_0");
    HR(d->CreatePixelShader(blendCode->GetBufferPointer(),blendCode->GetBufferSize(),nullptr,&waterBlendPS),"water blend fixture");
    contract=afw_compact_trial::FindPostContract("water_blend");
    for(size_t i=0;i<32;++i)tag[i]=uint8_t(digit(contract->hash[2*i])*16+digit(contract->hash[2*i+1]));
    HR(waterBlendPS->SetPrivateData(afw_direct_post::PixelIdentity,sizeof(tag),tag.data()),"water blend identity");
    auto bindWaterConsumer=[&](UINT index,UINT mask){
        c->OMSetRenderTargets(0,nullptr,nullptr);ID3D11ShaderResourceView* none=nullptr;c->PSSetShaderResources(1,1,&none);
        ID3D11RenderTargetView* outputs[]{rt.Get(),waterHistoryRT[index].Get()};c->OMSetRenderTargets(2,outputs,nullptr);
        c->PSSetShader(waterBlendPS.Get(),nullptr,0);c->PSSetShaderResources(0,1,waterColorView.GetAddressOf());
        c->PSSetShaderResources(1,1,waterHistoryView[1-index].GetAddressOf());c->PSSetShaderResources(4,1,waterMaskView[mask].GetAddressOf());
        c->PSSetShaderResources(2,1,motionView.GetAddressOf());
    };
    std::array<float,348> waterFrameData{};
    for(UINT e=0;e<2;++e)for(UINT i=0;i<16;++i){waterFrameData[64+e*16+i]=projection[i];waterFrameData[96+e*16+i]=projection[i];}
    for(UINT i=0;i<4;++i){waterFrameData[340+i]=1;waterFrameData[344+i]=1;}
    Ptr<ID3D11Buffer> waterFrameCB,waterSettingsCB;bd.ByteWidth=sizeof(waterFrameData);
    HR(d->CreateBuffer(&bd,nullptr,&waterFrameCB),"native-layout water frame");bd.ByteWidth=16;
    HR(d->CreateBuffer(&bd,nullptr,&waterSettingsCB),"water temporal factor");
    const float waterSettings[4]{5,1000,0,0}; // no color filtering in integration; analytic fixture tests that separately
    D3D11_SAMPLER_DESC waterSamplerDesc{};waterSamplerDesc.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    waterSamplerDesc.AddressU=waterSamplerDesc.AddressV=waterSamplerDesc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;waterSamplerDesc.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> waterSampler;HR(d->CreateSamplerState(&waterSamplerDesc,&waterSampler),"water native samplers");
    UINT waterConsumerCases=0;
    for(UINT i=0;i<2;++i)for(UINT m=0;m<2;++m){c->ClearState();bindWaterConsumer(i,m);UINT w=0,h=0;
        Check(afw_direct_post::Attachments(c.Get(),renderer.data(),*contract,w,h,afw_direct_post::AttachmentPurpose::WaterSnapshot)&&w==A&&h==H,"both native history/mask states observed");
        Check(afw_direct_post::Attachments(c.Get(),renderer.data(),*contract,w,h)==(i==0),"observation does not expand temporal reduction");++waterConsumerCases;
        c->PSSetShaderResources(1,1,waterColorView.GetAddressOf());
        Check(!afw_direct_post::Attachments(c.Get(),renderer.data(),*contract,w,h,afw_direct_post::AttachmentPurpose::WaterSnapshot),"wrong history input refused");++waterConsumerCases;
        bindWaterConsumer(i,m);slot(0xa60+(4+m)*0x30,nullptr);
        Check(!afw_direct_post::Attachments(c.Get(),renderer.data(),*contract,w,h,afw_direct_post::AttachmentPurpose::WaterSnapshot),"unregistered mask refused");++waterConsumerCases;slot(0xa60+(4+m)*0x30,waterMasks[m].Get());
    }
    c->ClearState();
    D3D11_DEPTH_STENCIL_DESC uiDS{};uiDS.DepthEnable=TRUE;uiDS.DepthFunc=D3D11_COMPARISON_ALWAYS;uiDS.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    Ptr<ID3D11DepthStencilState> uiDepthState;HR(d->CreateDepthStencilState(&uiDS,&uiDepthState),"UI depth state");
    Ptr<ID3D11ComputeShader> blurShader;
    HR(d->CreateComputeShader(afw_blur::bytecode::NativeV,sizeof(afw_blur::bytecode::NativeV),nullptr,&blurShader),"native blur");
    Check(afw_blur::Tag(d.Get(),blurShader.Get(),afw_blur::bytecode::NativeV,sizeof(afw_blur::bytecode::NativeV),
        [](ID3D11Device* d,const void* b,size_t n,ID3D11ClassLinkage* l,ID3D11ComputeShader** s){return d->CreateComputeShader(b,n,l,s);},
        [](auto...){}),"native blur exact tag");
    auto blurInput=Tex(d.Get(),A,H,1,nullptr,DXGI_FORMAT_R32_FLOAT),blurDepth=Tex(d.Get(),A,H,1,nullptr,DXGI_FORMAT_R32_FLOAT),
        blurOutput=Tex(d.Get(),A,H,1,nullptr,DXGI_FORMAT_R32_FLOAT);
    const float blurClear[4]{};c->ClearUnorderedAccessViewFloat(blurInput.uavs[0].Get(),blurClear);c->ClearUnorderedAccessViewFloat(blurDepth.uavs[0].Get(),blurClear);
    const UINT blurDims[]{A,H,A-1,H-1};D3D11_BUFFER_DESC blurDesc{};blurDesc.ByteWidth=16;blurDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA blurData{blurDims};Ptr<ID3D11Buffer> blurCB;HR(d->CreateBuffer(&blurDesc,&blurData,&blurCB),"blur dims");
    UINT integratedBlurReplacements=0;
    if(continuous){
        for(const char* option:{"pairedCapture","sourceEvidence","sourceEvidenceOffcenterWater","waterMaterialEvidence"}){
            afw_direct::Runtime rejected;
            Check(!rejected.Initialize(c.Get(),{{"kind","continuous_gameplay"},{option,true}})&&rejected.Error()=="gameplay_diagnostics_forbidden",
                "continuous gameplay rejects diagnostic readbacks before allocating resources");
        }
    }
    afw_direct::Runtime runtime;Check(runtime.Initialize(c.Get(),{{"kind",continuous?"continuous_gameplay":"render_warp_comparison"},{"output",folder.string()},
        {"programs",receipt(mp)},{"warpPrograms",receipt(std::filesystem::absolute(argv[2]))},{"pairedCapture",paired},{"sourceEvidence",source},
        {"sourceEvidenceOffcenterWater",offcenter}}),"combined runtime initialize");
    runtime.Hooks(31);const auto origin=GetTickCount64();unsigned generated=0,blank=0,nativePairs=0;
    for(UINT f=1;f<=5000;++f){
        // The synthetic clock advances20ms per iteration. Give the diagnostic
        // file thread real wall time as well; production never sleeps/waits.
        if(source&&f%8==0)Sleep(1);
        // Gameplay also exercises a later menu and a lost hook after activation.
        const bool menu=f==200||(continuous&&f==2500),lostHook=continuous&&f==3200;
        runtime.Projection(fov);runtime.Begin(f,menu?4:3,renderer.data(),!lostHook,true,origin+f*20);
        c->ClearState();c->UpdateSubresource(final.Get(),0,nullptr,color.data(),A*4,0);
        c->VSSetShader(nativeVS.Get(),nullptr,0);c->PSSetShader(materialPS.Get(),nullptr,0);c->IASetInputLayout(inputLayout.Get());
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);UINT stride=8,offset=0;c->IASetVertexBuffers(0,1,vertices.GetAddressOf(),&stride,&offset);
        c->VSSetConstantBuffers(12,1,cb.GetAddressOf());c->VSSetConstantBuffers(13,1,stereo.GetAddressOf());
        auto update=[&](ID3D11Buffer* b,const void* data){afw_native_resource::Operation op{};op.kind=afw_native_resource::Kind::Update;op.destination=b;op.data=data;
            runtime.Resource(c.Get(),op);c->UpdateSubresource(b,0,nullptr,data,0,0);};update(cb.Get(),cameraBytes.data());update(stereo.Get(),stereoData);
        const D3D11_VIEWPORT v{0,0,float(A),float(H),0,1};c->RSSetViewports(1,&v);c->RSSetState(raster.Get());
        c->OMSetRenderTargets(1,rt.GetAddressOf(),dsv.Get());c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,0.996f,0);
        afw_probe::ObservedDraw draw{.kind=afw_probe::ObservedDraw::Kind::Instanced,.original=(*reinterpret_cast<uintptr_t**>(c.Get()))[21],.count=3,.instances=2};
        for(UINT i=0;i<12;++i){
            // Body/hands can use distinct ranges in one frame. Change both
            // order and range over time, including after history re-priming.
            if(continuous&&materialManifest.value("playerDepthRanges",false)){
                auto range=v;range.MinDepth=(i+f)%3==0?.1f:0;range.MaxDepth=(i+f)%3==1?.1f:1;
                c->RSSetViewports(1,&range);
            }
            // The diagnostic SO replay must leave native attachments intact.
            std::vector<uint32_t> before,beforeDepth;if(paired&&f%150==0&&i==0){before=Pixels(d.Get(),c.Get(),final.Get());beforeDepth=Pixels(d.Get(),c.Get(),depth.Get());}
            if(!runtime.Draw(c.Get(),draw,true)){
                if(!before.empty())Check(before==Pixels(d.Get(),c.Get(),final.Get())&&beforeDepth==Pixels(d.Get(),c.Get(),depth.Get()),"native-fed diagnostic never paints material or depth pixels");
                draw.Replay(c.Get());}
        }
        c->RSSetViewports(1,&v);
        c->ClearRenderTargetView(uiRT.Get(),emptyUI);c->OMSetRenderTargets(1,uiRT.GetAddressOf(),dsv.Get());c->OMSetDepthStencilState(uiDepthState.Get(),0);
        // Same qualified VS and world DSV as scene geometry: only destination
        // identity separates this UI producer from the reduced scene.
        Check(!runtime.Draw(c.Get(),draw),"UI producer never reduced");draw.Replay(c.Get());
        if(f%150==0){auto p=Pixels(d.Get(),c.Get(),uit.Get());
            for(UINT e=0;e<2;++e){unsigned painted=0;for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x)painted+=p[y*A+e*W+x]==0xffffffffu;
                Check(painted>5,"native UI producer paints both eyes");}}
        c->OMSetDepthStencilState(nullptr,0);c->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);
        c->UpdateSubresource(uit.Get(),0,nullptr,ui.data(),A*4,0);
        afw_probe::ObservedDraw post{.kind=afw_probe::ObservedDraw::Kind::Vertices,.original=(*reinterpret_cast<uintptr_t**>(c.Get()))[13],.count=3};
        c->IASetInputLayout(nullptr);c->VSSetShader(fullscreenVS.Get(),nullptr,0);c->PSSetShader(waterFixturePS.Get(),nullptr,0);
        c->OMSetRenderTargets(1,waterColorRT.GetAddressOf(),nullptr);c->PSSetShaderResources(7,1,opaqueWaterView.GetAddressOf());
        c->PSSetConstantBuffers(waterBinding.BindPoint,1,waterCB.GetAddressOf());update(waterCB.Get(),waterBytes.data());
        Check(!runtime.Draw(c.Get(),post),"native material boundary");post.Replay(c.Get());
        // Flip the pair relative to eye parity every 64 frames. Admission must
        // follow resource identity even across a menu/history reset.
        const UINT historyIndex=(f^(f/64))&1;bindWaterConsumer(historyIndex,(f/32)&1);
        update(waterFrameCB.Get(),waterFrameData.data());update(waterSettingsCB.Get(),waterSettings);
        c->PSSetConstantBuffers(12,1,waterFrameCB.GetAddressOf());c->PSSetConstantBuffers(2,1,waterSettingsCB.GetAddressOf());
        for(UINT s=0;s<5;++s)c->PSSetSamplers(s,1,waterSampler.GetAddressOf());c->PSSetShaderResources(3,1,opaqueWaterView.GetAddressOf());
        auto waterPost=post;waterPost.original=reinterpret_cast<uintptr_t>(&CountWaterDraw);const auto beforeWater=waterDrawIssues;
        if(!runtime.Draw(c.Get(),waterPost))waterPost.Replay(c.Get());
        Check(waterDrawIssues==beforeWater+1,"native water draw issued exactly once with or without capture");
        c->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);
        c->CopyResource(tone.Get(),final.Get());c->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);c->IASetInputLayout(nullptr);
        c->VSSetShader(fullscreenVS.Get(),nullptr,0);c->PSSetShader(fullscreenPS.Get(),nullptr,0);c->PSSetShaderResources(0,1,toneView.GetAddressOf());
        if(!runtime.Draw(c.Get(),post))post.Replay(c.Get());
        if(continuous&&f%500==0){
            c->CSSetShader(blurShader.Get(),nullptr,0);c->CSSetConstantBuffers(1,1,blurCB.GetAddressOf());
            ID3D11ShaderResourceView* inputs[]{blurInput.srv.Get(),blurDepth.srv.Get()};c->CSSetShaderResources(0,2,inputs);
            c->CSSetUnorderedAccessViews(0,1,blurOutput.uavs[0].GetAddressOf(),nullptr);
            UINT x=A,y=(H+231)/232,z=1;
            if(runtime.ComputeBefore(c.Get(),{.x=x,.y=y,.z=z},x,y,z)){
                Check(x==(A+15)/16&&y==(H+15)/16,"direct runtime retains full-output tiled blur launch");++integratedBlurReplacements;
            }
            c->Dispatch(x,y,z);runtime.ComputeAfter();Ptr<ID3D11ComputeShader> restored;c->CSGetShader(&restored,nullptr,nullptr);
            Check(restored==blurShader,"direct runtime restores native blur shader");
        }
        if(f&2)runtime.PlayerEnd();
        c->PSSetShader(uiCompositePS.Get(),nullptr,0);c->PSSetShaderResources(0,1,uiView.GetAddressOf());
        Check(!runtime.Draw(c.Get(),post),"native UI composite not reduced");post.Replay(c.Get());
        c->ClearRenderTargetView(uiRT.Get(),emptyUI);
        bool replaced=false;for(UINT e=0;e<2;++e){
            if(continuous&&f==3900&&e==1)continue; // Incomplete previous pair must revoke reduction next frame.
            auto* t=runtime.Submission(final.Get(),f,e,!menu,{e*.5f,0,(e+1)*.5f,1});
            if(continuous&&(menu||lostHook))Check(!t,"interrupted gameplay submits native pair");
            if(continuous&&f==3901)Check(!t,"incomplete prior pair returns next frame to native stereo");
            if(t){replaced=true;Check(e!=(f&1),"real eye never replaced");if(f%150==0){auto px=Pixels(d.Get(),c.Get(),t);
                if(px[30*A+e*W+65]==0xff000000u)++blank;else{Check(px[16*A+e*W+25]==0x00ff0000u,"runtime generated target UI");++generated;}}}
            runtime.Submitted(f,e,true);}
        if(!(f&2))runtime.PlayerEnd();if(!replaced)++nativePairs;
        if(continuous&&f>4800)Check(replaced,"continuous gameplay remains active beyond all benchmark phases");
        Check(runtime.Error().empty(),runtime.Error().c_str());if(f%60==0)c->Flush();
    }
    runtime.Save();auto integrated=JSON::parse(afw_direct::File(folder/"runtime.json"));
    Check(integrated.at("phase")== (continuous?2:6)&&integrated.at("warpSubmissionWitness")==3,"complete integrated schedule");
    Check(integrated.at("warp").at("completed").get<unsigned>()>=720&&generated>0&&((paired||continuous)?blank==0:blank>0)&&nativePairs>360,"all output routes exercised");
    if(continuous){
        Check(integrated.at("kind")=="direct_continuous_gameplay"&&integrated.at("performanceBenchmark")==false&&integrated.at("samples").empty(),"gameplay has no benchmark collection");
        if(materialManifest.value("playerDepthRanges",false))Check(integrated.at("warp").at("mixedPlayerDepthFrames").get<UINT>()>4000,"mixed player ranges remain active across continuous schedule");
        Check(integrated.at("gpuTimingQueriesAllocated")==false&&integrated.at("blankTextureAllocated")==false,"gameplay never allocates timing queries or blank partner");
        Check(integrated.at("lastFrame").at("handlerMs")==0&&integrated.at("epoch").get<unsigned>()>=3,"no per-draw clocks; requalified interruptions");
        Check(integratedBlurReplacements>0&&integrated.at("fullOutputVerticalBlurReplacements")==integratedBlurReplacements,"full-output blur preserved in continuous runtime");
    }
    if(paired){
        Check(integrated.at("kind")=="direct_paired_warp_diagnostic"&&integrated.at("performanceBenchmark")==false&&integrated.at("samples").empty(),"diagnostics cannot be performance measurements");
        const auto& capture=integrated.at("captures");
        Check(capture.at("failure")==""&&capture.at("completed")==4&&capture.at("keyMask")==15,"four diagnostic bundles completed");
        Check(integrated.at("diagnosticPlayerStreamOnlyDraws").get<unsigned>()>0,"native diagnostic player retention executed");
        UINT bundles=0,nativeReference=0;
        for(const auto& entry:std::filesystem::directory_iterator(folder/"captures")){
            auto record=JSON::parse(Read(entry.path()/"capture.json"));Check(record.at("complete")&&record.at("nativePartnerIsScoreOnly"),"complete source-only diagnostic bundle");
            ++bundles;nativeReference+=record.at("nativeReferenceValid").get<bool>();
            const auto& counts=record.at("renderCounts");
            if(record.at("nativeReferenceValid"))Check(!counts.at("reduced")&&counts.at("geometryReplaced")==0&&counts.at("postReplaced")==0&&counts.at("computeReplaced")==0,"native capture has no reduced rendering");
            else Check(counts.at("reduced")&&counts.at("geometryReplaced").get<UINT>()>10,"reduced capture contains actual AFW work reduction");
            for(const auto& file:record.at("files")){auto bytes=Read(entry.path()/file.at("file").get<std::string>());afw_compact_shader::Digest digest{};
                Check(bytes.size()==file.at("bytes").get<size_t>()&&afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},digest)&&afw_compact_shader::Hex(digest)==file.at("sha256").get<std::string>(),"raw diagnostic plane integrity");}
        }
        Check(bundles==4&&nativeReference==2,"paired native references and reduced sources for both physical eyes");
    }
    const auto& waterStats=integrated.at("warp").at("water");
    Check(integrated.at("warp").at("waterFrames")==integrated.at("warp").at("completed"),"water correction on every generated frame");
    Check(waterStats.at("materialFramesByEye")==waterStats.at("blendFramesByEye")&&waterStats.at("blendFramesByEye")==waterStats.at("readyFramesByEye"),"water coverage and readiness symmetric by physical eye");
    Check(waterStats.at("missingBlendFrames")==0&&waterStats.at("invalidOpticsFrames")==0,"no silent missing water consumer");
    Check(integrated.at("warp").at("phaseSpecializedWorld")==JSON::parse(Read(argv[2])).contains("historyWorld"),"world shader variants installed");
    std::array<unsigned,6> accepted{};for(const auto& s:integrated.at("samples"))if(s.at("valid")==true&&s.at("settled")==true){
        const auto p=s.at("phase").get<unsigned>();if(p<6){++accepted[p];if(p==2||p==3){
            Check(s.at("counts").at("warpCompleted")==1,"generated samples measured");
            Check(s.at("warpTimestampMask")==127,"all warp stage markers present");double total=0;
            for(const auto& interval:s.at("warpStageMs")){const auto ms=interval.get<double>();Check(std::isfinite(ms)&&ms>=0,"valid stage timing");total+=ms;}
            Check(total<=s.at("gpuWithSubmitMs").get<double>()-s.at("gpuToSubmitMs").get<double>()+1e-6,"warp timings lie inside measured Submit");
        }else Check(s.at("warpTimestampMask")==0,"native and render-only have no warp stage markers");}}
    Check(continuous||paired||source||*std::min_element(accepted.begin(),accepted.end())>40,"settled integrated timestamps in every mode");
    if(source){const auto& capture=integrated.at("sourceEvidence");
        Check(integrated.at("performanceBenchmark")==false&&integrated.at("samples").empty(),"source capture is not performance evidence");
        Check(capture.at("failure")==""&&capture.at("completed")== (offcenter?32:24)&&!capture.at("busy"),"all upstream diagnostic windows completed");
        Check(capture.at("queuedByPhase")== (offcenter?JSON::array({8,8,8,0,0,8}):JSON::array({8,8,0,0,0,8})),"native reduced native capture order");
    }
    Check(!afw_direct::Runtime::WarpSubmitContract(1,{0,0,.5f,1},0,0)&&!afw_direct::Runtime::WarpSubmitContract(0,{0,0,.5f,1},2,0)&&
        !afw_direct::Runtime::WarpSubmitContract(0,{0,0,.5f,1},0,8),"unsupported submission metadata rejected");
    const auto edgeCases=EdgeResolveCases(d.Get(),c.Get(),JSON::parse(Read(argv[2])));
    const auto edgeCompositionCases=EdgeCompositionCases(d.Get(),c.Get(),JSON::parse(Read(argv[2])));
    const auto packedCases=PackedUICases(d.Get(),c.Get(),JSON::parse(Read(argv[2])));
    const auto compactCases=CompactSourceCases(d.Get(),c.Get());
    const auto waterCases=WaterAdapterCases(d.Get(),c.Get());
    if(!nativeWaterTest.is_null()){
        const auto& hist=integrated.at("nativeWaterHistory");Check(hist.at("rejected")==0&&hist.at("applied").get<UINT>()>(paired?500u:1000u),"native water history integrated in reduced phases");
        const UINT expectedCold=continuous?2*integrated.at("epoch").get<UINT>():2;
        Check(hist.at("reused").get<UINT>()+expectedCold==hist.at("applied").get<UINT>(),"both physical-eye histories reset once per activation");
        report["nativeWaterHistoryTest"]=nativeWaterTest;report["nativeWaterHistory"]=hist;
    }
    UINT warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<uint8_t> bytes(n);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<"\n";}}
    Check(!warnings,"D3D11 debug warnings");report.update({{"passed",true},{"debugWarnings",warnings},{"pixelChecks",pixelChecks},
        {"nativeSourceUnchanged",true},{"bindingsRestored",true},{"sixPhaseSchedule",!continuous},{"historicalSuiteRun",false},
        {"playerPixelChecks",playerPixelChecks},{"runtimeAcceptedSamples",accepted},{"runtimeGeneratedFrames",integrated.at("warp").at("completed")},
        {"stereoUIProducerPreserved",true},{"uiSnapshotSurvivesClear",true},{"edgeResolveCases",edgeCases},{"waterAdapterCases",waterCases},
        {"waterConsumerCases",waterConsumerCases},{"runtimeWaterFrames",integrated.at("warp").at("waterFrames")},
        {"runtimeWaterReadyByEye",waterStats.at("readyFramesByEye")},{"warpStageTimingsValidated",!continuous},
        {"packedUICases",packedCases},{"compactSourceCases",compactCases},
        {"edgeCompositionCases",edgeCompositionCases},
        {"pairedCaptureTest",paired},{"pairedCaptures",paired?integrated.at("captures"):JSON()},
        {"sourceEvidenceTest",source},{"sourceEvidence",source?integrated.at("sourceEvidence"):JSON()},
        {"waterDrawIssues",waterDrawIssues},
        {"phaseSpecializedWorld",integrated.at("warp").at("phaseSpecializedWorld")}});
    report["materialLayoutCases"]=materialLayoutCases;
    report["finalLayoutCases"]=finalLayoutCases;
    report["playerDepthRangeLayoutCases"]=playerRangeCases;
    report["mixedPlayerDepthRanges"]=continuous&&materialManifest.value("playerDepthRanges",false);
    report["continuousGameplayTest"]=continuous;
    report["integratedBlurReplacements"]=integratedBlurReplacements;
    report["gpuTimingQueriesAllocated"]=integrated.at("gpuTimingQueriesAllocated");
    report["blankTextureAllocated"]=integrated.at("blankTextureAllocated");
    Check(report.value("cooperativeMaterial",false)==materialManifest.value("cooperativeMaterial",false),"live material dispatch mode reported");
    std::ofstream(argv[3])<<report.dump(2);std::cout<<"live warp adapter passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
