#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactSceneTrial.h"
using JSON=nlohmann::json;
using afw_compact_trial::DepthStream;
#include "AFWCompactMotionFixture.h"
#include "AFWDeferredCoordinatesTests.h"
#include "AFWBurleyCoordinatesTests.h"
static JSON ActiveBurley(ID3D11Device* d,ID3D11DeviceContext* c,const char* nativePath,const char* overlayPath,const char* oldPath,const char* report){
    Includes original,compact,old;original.native=nativePath;compact.native=old.native=original.native;compact.overlay=overlayPath;old.overlay=oldPath;
    const char* file="SubsurfaceScattering/SeparableSSSCS.hlsl";
    std::vector<D3D_SHADER_MACRO> flags{{"VR","1"},{"BURLEY","1"},{"CSHADER","1"},{"FRAMEBUFFER","1"}};
    auto code=Compile(original,Read(original.Path(file)),-1,flags);
    auto dump=[&](ID3DBlob* b,const std::string& suffix){Ptr<ID3DBlob> text;HR(D3DDisassemble(b->GetBufferPointer(),b->GetBufferSize(),0,nullptr,&text),"disassembly");std::ofstream out(std::string(report)+suffix);out.write(static_cast<const char*>(text->GetBufferPointer()),text->GetBufferSize());};
    dump(code.Get(),".burley-native.asm");
    auto nativeAgain=Compile(compact,Read(compact.Path(file)),-1,flags);
    Check(Bytes(code.Get()).size()==Bytes(nativeAgain.Get()).size()&&!memcmp(code->GetBufferPointer(),nativeAgain->GetBufferPointer(),code->GetBufferSize()),"Burley native branch unchanged");
    constexpr UINT w=97,h=53;std::array<std::vector<F4>,5> values;
    for(auto& v:values)v.resize(2*w*h);
    for(UINT y=0;y<h;++y)for(UINT x=0;x<2*w;++x){const auto i=y*2*w+x;
        values[0][i]={.1f+float((x*7+y*3)%17)/20,.2f+float((x*11+y*7)%19)/25,.15f+float(x/w)*.4f,1};
        values[1][i]={.995f};values[2][i]={1,0,0,0};values[3][i]={.7f,.65f,.6f,.5f};values[4][i]={.5f,.5f,.3f,1};
    }
    auto constants=[&](ID3DBlob* shader,UINT width){auto cb=Defaults(shader,width,h);float fov=75;UINT samples=32,count=17;
        cb.Set("SSSS_FOVY",&fov,4);cb.Set("BurleySamples",&samples,4);cb.Set("FrameCount",&count,4);
        cb.Set("MeanFreePathBase",F4{5,4,3,2});return cb;};
    std::array<Texture,5> inputs;std::array<ID3D11ShaderResourceView*,5> views;
    for(unsigned i=0;i<5;++i){inputs[i]=Tex(d,2*w,h,1,&values[i]);views[i]=inputs[i].srv.Get();}
    auto out=Tex(d,2*w,h,1);auto cb=constants(code.Get(),2*w);
    afw_compact_work::Dispatch plan;plan.valid=true;plan.x=(2*w+7)/8;plan.y=(h+7)/8;plan.z=1;
    const std::array<ID3D11UnorderedAccessView*,1> output{out.uavs[0].Get()};Run(d,c,code.Get(),cb,plan,views,output);auto expected=Readback(d,c,out);
    unsigned exercised=0;for(size_t i=0;i<expected.size();++i)if(std::abs(expected[i].x-values[0][i].x)>1e-4)++exercised;
    Check(exercised>w*h,"active diffusion exercised, not passthrough");JSON results=JSON::array();
    for(unsigned eye=0;eye<2;++eye){std::array<Texture,5> local;std::array<ID3D11ShaderResourceView*,5> v;
        for(unsigned i=0;i<5;++i){std::vector<F4> part(w*h);for(UINT y=0;y<h;++y)std::copy_n(values[i].data()+y*2*w+eye*w,w,part.data()+y*w);
            local[i]=Tex(d,w,h,1,&part);v[i]=local[i].srv.Get();}
        float fixedError=0,oldError=0;double sumError=0;unsigned oldChanged=0,fixedChanged=0;
        for(unsigned variant=0;variant<2;++variant){auto& inc=variant?old:compact;auto shader=Compile(inc,Read(inc.Path(file)),eye,flags);auto settings=constants(shader.Get(),w);
            if(!variant)dump(shader.Get(),".burley-"+std::to_string(eye)+".asm");
            auto result=Tex(d,w,h,1);plan.x=(w+7)/8;const std::array<ID3D11UnorderedAccessView*,1> u{result.uavs[0].Get()};Run(d,c,shader.Get(),settings,plan,v,u);auto pixels=Readback(d,c,result);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const float* a=&pixels[y*w+x].x;const float* b=&expected[y*2*w+eye*w+x].x;float error=0;
                for(unsigned k=0;k<4;++k){Check(std::isfinite(a[k]),"finite active SSS");error=std::max(error,std::abs(a[k]-b[k]));}
                if(variant){oldError=std::max(oldError,error);oldChanged+=error>1e-4;}else {fixedError=std::max(fixedError,error);fixedChanged+=error>5e-5;sumError+=error;}
            }
        }
        results.push_back({{"eye",eye},{"maxError",fixedError},{"meanError",sumError/(w*h)},{"fixedChangedPixels",fixedChanged},{"oldMaxError",oldError},{"oldChangedPixels",oldChanged}});
        // Native and specialized DXBC may associate UV operations differently.
        // Point-load diffusion is discontinuous at integer sample boundaries;
        // allow a tiny, explicitly reported population, not a blanket equality
        // claim or a tolerance for missing pixels/incorrect stereo clamping.
        std::cout<<results.back().dump()<<'\n';Check(fixedError<.005f&&fixedChanged<=5&&sumError/(w*h)<1e-6,"active SSS bounded numerical residual");Check(oldChanged>w*h/4,"old clamp/noise negative control");
    }return {{"exercisedPixels",exercised},{"eyes",results},{"nativeBytecodeUnchanged",true}};
}
static afw_compact_trial::Program MakeProgram(ID3D11Device* d,bool sss,Ptr<ID3D11ComputeShader>& native,bool completeMotion=false){
    const std::string shared=R"(
namespace SharedData {cbuffer SharedData:register(b5){float4 BufferDim;};}
float Pattern(uint2 p){
#ifdef AFW_COMPACT_EYE
 uint eye=AFW_COMPACT_EYE; uint w=(uint)SharedData::BufferDim.x;
#else
 uint w=(uint)SharedData::BufferDim.x/2; uint eye=p.x/w;
#endif
 return ((p.x%w)+p.y*2+eye*4)%16/16.0;
}
)";
    const std::string source=shared+(sss?R"(
Texture2D<float4> ColorTexture:register(t0);Texture2D<float> DepthTexture:register(t1);
Texture2D<float4> MaskTexture:register(t2);Texture2D<float4> AlbedoTexture:register(t3);Texture2D<float4> NormalTexture:register(t4);
RWTexture2D<float4> SSSRW:register(u0);
[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){if(any(p.xy>=uint2(SharedData::BufferDim.xy)))return;
 SSSRW[p.xy]=ColorTexture[p.xy]+(MaskTexture[p.xy]+AlbedoTexture[p.xy]+NormalTexture[p.xy])*0.125+DepthTexture[p.xy]*0.125+Pattern(p.xy)*0.25;
}
)":R"(
Texture2D<float4> SpecularTexture:register(t0);Texture2D<float4> NormalRoughnessTexture:register(t2);
Texture2D<float> DepthTexture:register(t4);Texture2D<float4> ReflectanceTexture:register(t5);
TextureCube<float4> EnvTexture:register(t6);
SamplerState LinearSampler:register(s0);
RWTexture2D<float4> MainRW:register(u0);RWTexture2D<float4> NormalTAAMaskSpecularMaskRW:register(u1);RWTexture2D<float2> MotionVectorsRW:register(u2);
[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){if(any(p.xy>=uint2(SharedData::BufferDim.xy)))return;
 MainRW[p.xy]+=SpecularTexture[p.xy]*0.125+ReflectanceTexture[p.xy]*0.125+NormalRoughnessTexture[p.xy]*0.125+DepthTexture[p.xy]*0.125+EnvTexture.SampleLevel(LinearSampler,float3(1,0,0),0)*0.125;
 NormalTAAMaskSpecularMaskRW[p.xy]=float4(Pattern(p.xy),0.25,0.5,0.75);
 if((p.x%7)==0)MotionVectorsRW[p.xy]+=float2(0.125,0.25);
}
)");
    // Partial motion writes use local x in both native eyes.
    std::string text=source;auto at=text.find("(p.x%7)");if(at!=std::string::npos)text.replace(at,7,"((p.x%49)%7)");
    if(completeMotion){const std::string old="if(((p.x%49)%7)==0)MotionVectorsRW[p.xy]+=float2(0.125,0.25);";
        at=text.find(old);Check(at!=std::string::npos,"motion fixture source");
        text.replace(at,old.size(),"if(((p.x%49)%2)==1)MotionVectorsRW[p.xy]=float2(-.25,.375);");}
    Includes inc;auto n=Compile(inc,text,-1,{});afw_compact_trial::Program p;
    p.original.assign(Bytes(n.Get()).begin(),Bytes(n.Get()).end());p.connectedCompute=sss?"burley_sss":"deferred_composite";
    afw_compact_shader::Key key;key.stage=afw_compact_shader::Stage::Compute;
    Check(afw_compact_shader::Hash(p.original,key.nativeCode),"hash");key.recipe=key.compiler=key.sourceTree=key.nativeCode;
    for(unsigned eye=0;eye<2;++eye){auto code=Compile(inc,text,eye,{});p.cameras[eye]={key,eye,{Bytes(code.Get()).begin(),Bytes(code.Get()).end()}};}
    HR(d->CreateComputeShader(p.original.data(),p.original.size(),nullptr,&native),"native CS");return p;
}
int main(int argc,char** argv)try{
    Check(argc>=6&&argc<=8,"hardware|warp report nativeShaders overlay priorOverlay [lightingOverlay [burleyOverlay]]");const bool warp=std::string(argv[1])=="warp";
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug queue");Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"queries");
    auto active=ActiveBurley(d.Get(),c.Get(),argv[3],argv[4],argv[5],argv[2]);
    auto coordinates=argc>=7?DeferredCoordinates(d.Get(),c.Get(),argv[3],argv[4],argv[6]):JSON();
    auto burleyCoordinates=argc==8?BurleyCoordinates(d.Get(),c.Get(),argv[3],argv[4],argv[7]):JSON();
    afw_compact_trial::Rules rules;rules.width=98;rules.height=27;
    std::vector<afw_native_targets::Slot> slots;
    struct Image {Ptr<ID3D11Texture2D> t;Ptr<ID3D11RenderTargetView> r;Ptr<ID3D11ShaderResourceView> s;Ptr<ID3D11UnorderedAccessView> u;};
    std::map<UINT,Image> images;
    for(auto [id,format]:std::vector<std::pair<UINT,DXGI_FORMAT>>{{1,DXGI_FORMAT_R11G11B10_FLOAT},{4,DXGI_FORMAT_R8G8B8A8_UNORM},
        {5,DXGI_FORMAT_R8G8B8A8_UNORM},{6,DXGI_FORMAT_R8G8B8A8_UNORM},{7,DXGI_FORMAT_R16G16_FLOAT},
        {68,DXGI_FORMAT_R10G10B10A2_UNORM},{69,DXGI_FORMAT_R11G11B10_FLOAT},{70,DXGI_FORMAT_R8G8B8A8_UNORM},{71,DXGI_FORMAT_R10G10B10A2_UNORM},{72,DXGI_FORMAT_R11G11B10_FLOAT}}){
        auto& im=images[id];D3D11_TEXTURE2D_DESC td{};td.Width=98;td.Height=27;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=format;
        td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        HR(d->CreateTexture2D(&td,nullptr,&im.t),"image");HR(d->CreateRenderTargetView(im.t.Get(),nullptr,&im.r),"RTV");
        HR(d->CreateShaderResourceView(im.t.Get(),nullptr,&im.s),"SRV");HR(d->CreateUnorderedAccessView(im.t.Get(),nullptr,&im.u),"UAV");
        slots.push_back({afw_native_targets::Kind::Color,id,im.t,td});rules.keys[{0,id}]=format;
    }
    D3D11_TEXTURE2D_DESC zd{};zd.Width=98;zd.Height=27;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;zd.Format=DXGI_FORMAT_R32_TYPELESS;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
    Ptr<ID3D11Texture2D> depth,copy;HR(d->CreateTexture2D(&zd,nullptr,&depth),"depth");HR(d->CreateTexture2D(&zd,nullptr,&copy),"depth copy");
    slots.push_back({afw_native_targets::Kind::Depth,0,depth,zd});slots.push_back({afw_native_targets::Kind::Depth,7,copy,zd});rules.keys[{1,0}]=rules.keys[{1,7}]=zd.Format;
    D3D11_DEPTH_STENCIL_VIEW_DESC zv{};zv.Format=DXGI_FORMAT_D32_FLOAT;zv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;Ptr<ID3D11DepthStencilView> z;
    HR(d->CreateDepthStencilView(depth.Get(),&zv,&z),"DSV");D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=DXGI_FORMAT_R32_FLOAT;sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;
    Ptr<ID3D11ShaderResourceView> depthInput;HR(d->CreateShaderResourceView(copy.Get(),&sv,&depthInput),"depth SRV");
    D3D11_TEXTURE2D_DESC tempDesc{};images[1].t->GetDesc(&tempDesc);tempDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    Ptr<ID3D11Texture2D> temp;Ptr<ID3D11UnorderedAccessView> tempOut;HR(d->CreateTexture2D(&tempDesc,nullptr,&temp),"temp");HR(d->CreateUnorderedAccessView(temp.Get(),nullptr,&tempOut),"temp UAV");
    auto cubeDesc=tempDesc;cubeDesc.Width=cubeDesc.Height=1;cubeDesc.ArraySize=6;cubeDesc.MiscFlags=D3D11_RESOURCE_MISC_TEXTURECUBE;cubeDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::array<uint32_t,6> cubePixels{};std::array<D3D11_SUBRESOURCE_DATA,6> cubeData{};for(unsigned i=0;i<6;++i)cubeData[i]={&cubePixels[i],4};
    Ptr<ID3D11Texture2D> cube;Ptr<ID3D11ShaderResourceView> cubeView;HR(d->CreateTexture2D(&cubeDesc,cubeData.data(),&cube),"cube");HR(d->CreateShaderResourceView(cube.Get(),nullptr,&cubeView),"cube view");
    D3D11_SAMPLER_DESC samplerDesc{};samplerDesc.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;samplerDesc.AddressU=samplerDesc.AddressV=samplerDesc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;samplerDesc.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&samplerDesc,&sampler),"sampler");
    Ptr<ID3D11ComputeShader> sssNative,defNative;auto sss=MakeProgram(d.Get(),true,sssNative),def=MakeProgram(d.Get(),false,defNative);
    const float dims[]{98,27,1.f/98,1.f/27};afw_compact_shader::Bytes bytes(sizeof(dims));memcpy(bytes.data(),dims,sizeof(dims));
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA data{dims};Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&data,&cb),"CB");
    auto reader=[&](ID3D11Buffer* b)->const afw_compact_shader::Bytes*{return b==cb.Get()?&bytes:nullptr;};
    std::vector<UINT> retained{68,69,70,71,72};unsigned generation=1;
    auto init=[&](DepthStream& stream,bool preserveMotionSentinel=false){c->ClearState();Check(stream.Begin(c.Get(),rules,slots,++generation,retained,true),"stream");
        const float value[]{.125,.25,.5,1};for(auto& [id,im]:images){
            if(id==7&&preserveMotionSentinel)continue;
            afw_native_resource::Operation op;op.kind=afw_native_resource::Kind::ClearColor;op.view=im.r.Get();op.data=value;
            stream.Operation(c.Get(),rules,slots,op);c->ClearRenderTargetView(im.r.Get(),value);}
        float one=1;afw_native_resource::Operation clear;clear.kind=afw_native_resource::Kind::ClearDepth;clear.view=z.Get();clear.flags=D3D11_CLEAR_DEPTH;clear.data=&one;
        stream.Operation(c.Get(),rules,slots,clear);c->ClearDepthStencilView(z.Get(),D3D11_CLEAR_DEPTH,one,0);
        afw_native_resource::Operation op;op.kind=afw_native_resource::Kind::Copy;op.source=depth.Get();op.destination=copy.Get();stream.Operation(c.Get(),rules,slots,op);c->CopyResource(copy.Get(),depth.Get());
    };
    UINT activeMask=4;
    auto bind=[&](bool scattering){c->ClearState();auto b=cb.Get();c->CSSetConstantBuffers(5,1,&b);
        auto s=sampler.Get();c->CSSetSamplers(0,1,&s);
        if(scattering){c->CSSetShader(sssNative.Get(),nullptr,0);ID3D11ShaderResourceView* v[]{images[1].s.Get(),depthInput.Get(),images[72].s.Get(),images[68].s.Get(),images[71].s.Get()};c->CSSetShaderResources(0,5,v);auto u=tempOut.Get();c->CSSetUnorderedAccessViews(0,1,&u,nullptr);}
        else {c->CSSetShader(defNative.Get(),nullptr,0);ID3D11ShaderResourceView* v[]{images[69].s.Get(),nullptr,images[71].s.Get(),nullptr,depthInput.Get(),images[70].s.Get(),cubeView.Get()};c->CSSetShaderResources(0,7,v);
            ID3D11UnorderedAccessView* u[]{images[1].u.Get(),images[activeMask].u.Get(),images[7].u.Get()};c->CSSetUnorderedAccessViews(0,3,u,nullptr);}
    };
    JSON cmd={{"kind","Dispatch"},{"groups",{13,4,1}}};DepthStream stream;init(stream);stream.EnableNativeLightingAudit();bind(true);
    auto observed=[&](const afw_compact_trial::Program& program){
        const auto hash=afw_compact_shader::Hex(program.cameras[0].key.nativeCode);
        const std::map<std::string,afw_compact_trial::Program> programs{{hash,program}};
        const JSON state={{"kind","compute"},{"cs",{{"sha256",hash}}}};
        const auto revision=stream.ContentRevision(images[1].t.Get());
        stream.Draw(c.Get(),rules,slots,programs,state,cmd,reader);
        Check(!stream.Report()["computeEvents"].empty()&&stream.Report()["computeEvents"].back()["success"].get<bool>(),stream.Report().dump().c_str());
        if(program.connectedCompute=="deferred_composite")
            Check(stream.ContentRevision(images[1].t.Get())>revision,"compute output advances content revision");
    };
    const float sentinel[]{.25,.5,.75,1};c->ClearUnorderedAccessViewFloat(tempOut.Get(),sentinel);
    auto nativeTemp=afw_compact_trial::Scratch(d.Get(),temp.Get());c->CopyResource(nativeTemp.Get(),temp.Get());
    auto prior=afw_compact_trial::Scratch(d.Get(),images[1].t.Get());c->CopyResource(prior.Get(),images[1].t.Get());
    observed(sss);
    Check(afw_native_mirror::ImageComparison::Compare(c.Get(),prior.Get(),images[1].t.Get())["changedBytes"]==0,"native untouched");
    Check(afw_native_mirror::ImageComparison::Compare(c.Get(),nativeTemp.Get(),temp.Get())["changedBytes"]==0,"native compute destination untouched");
    Ptr<ID3D11ComputeShader> restored;c->CSGetShader(&restored,nullptr,nullptr);Check(restored==sssNative,"shader restored");Ptr<ID3D11Buffer> rb;c->CSGetConstantBuffers(5,1,&rb);Check(rb==cb,"CB restored");
    c->Dispatch(13,4,1);auto sssResult=stream.FlushCompute(c.Get());
    for(const auto& r:sssResult["results"])Check(r["available"]&&r["comparison"]["changedBytes"]==0,"SSS both eyes exact");
    c->ClearState();afw_native_resource::Operation cp;cp.kind=afw_native_resource::Kind::Copy;cp.source=temp.Get();cp.destination=images[1].t.Get();
    stream.Operation(c.Get(),rules,slots,cp);c->CopyResource(images[1].t.Get(),temp.Get());bind(false);
    std::array<Ptr<ID3D11Texture2D>,3> untouched;const std::array<UINT,3> postTargets{1,4,7};
    for(unsigned i=0;i<3;++i){untouched[i]=afw_compact_trial::Scratch(d.Get(),images[postTargets[i]].t.Get());c->CopyResource(untouched[i].Get(),images[postTargets[i]].t.Get());}
    // Unused stale bindings are not shader reads and must not be imported.
    auto stale=images[6].s.Get();c->CSSetShaderResources(100,1,&stale);
    observed(def);
    Ptr<ID3D11ShaderResourceView> restoredStale;c->CSGetShaderResources(100,1,&restoredStale);
    Check(restoredStale.Get()==stale,"unused native input preserved without becoming an audit dependency");
    for(unsigned i=0;i<3;++i)Check(afw_native_mirror::ImageComparison::Compare(c.Get(),untouched[i].Get(),images[postTargets[i]].t.Get())["changedBytes"]==0,"all native post outputs untouched");
    c->Dispatch(13,4,1);auto defResult=stream.FlushCompute(c.Get());
    for(const auto& r:defResult["results"])Check(r["available"]&&r["comparison"]["changedBytes"]==0,"deferred both eyes exact, partial writes preserved");
    auto lighting=stream.FinishLightingAudit(c.Get());
    Check(lighting["results"].size()==2&&lighting["report"]["failure"]==""&&lighting["report"]["nativeColorSeeds"]==0,"independent lighting controls");
    for(const auto& stage:lighting["results"]){
        Check(stage["captured"]&&stage["dispatches"]==1&&stage["referenceDispatches"]==1,"lighting reference coverage");
        for(const auto& row:stage["results"])Check(row["available"]&&row["comparison"]["changedBytes"]==0,"lighting matched input exact");
    }
    Check(stream.Report()["connectedComputeDispatches"]==4&&stream.Report()["computeNativeSeedImages"]==2,"connected chain counters");
    // An unknown later compute writer invalidates a promoted post output too.
    JSON unknown={{"kind","compute"},{"cs",{{"bindings",JSON::array({{{"slot",0},{"type",4}}})}}}};
    stream.Draw(c.Get(),rules,slots,{},unknown,cmd,reader);Check(!stream.Get(images[1].t.Get(),0),"unknown post writer invalidates provenance");
    unsigned negatives=1;
    for(unsigned scenario=0;scenario<5;++scenario){DepthStream bad;init(bad);bind(scenario!=1);
        if(scenario==0){auto wrong=cmd;wrong["groups"]={12,4,1};Check(!bad.Compute(c.Get(),rules,slots,sss,wrong,reader),"partial dispatch rejected");}
        if(scenario==1)Check(!bad.Compute(c.Get(),rules,slots,def,cmd,reader),"missing SSS copy rejected");
        if(scenario==2){afw_native_resource::Operation invalid;invalid.kind=afw_native_resource::Kind::Update;invalid.destination=images[71].t.Get();bad.Operation(c.Get(),rules,slots,invalid);Check(!bad.Compute(c.Get(),rules,slots,sss,cmd,reader),"invalid G-buffer rejected");}
        if(scenario==3)Check(!bad.Compute(c.Get(),rules,slots,sss,cmd,[](ID3D11Buffer*)->const afw_compact_shader::Bytes*{return nullptr;}),"missing fresh upload rejected");
        if(scenario==4){auto substitute=images[69].s.Get();c->CSSetShaderResources(3,1,&substitute);Check(!bad.Compute(c.Get(),rules,slots,sss,cmd,reader),"equal-size wrong target rejected");}
        ++negatives;
    }
    // Both physical mask allocations, including a repeated choice, must work
    // through real dispatch/copy routing without inferring frame parity. The
    // inactive temporal image remains untouched and has no compact provenance.
    // MAIN now begins with the observed clear and feeds SSS directly. Keep
    // earlier legacy-seed fixtures as regression coverage for bounded trials.
    retained.push_back(1);JSON maskFrames=JSON::array();
    for(UINT target:{4u,5u,5u,4u,6u}){
        activeMask=target;init(stream);bind(true);observed(sss);c->Dispatch(13,4,1);stream.FlushCompute(c.Get());
        c->ClearState();stream.Operation(c.Get(),rules,slots,cp);c->CopyResource(images[1].t.Get(),temp.Get());bind(false);
        const UINT inactive=target==4?5:4;
        auto inactiveBefore=afw_compact_trial::Scratch(d.Get(),images[inactive].t.Get());c->CopyResource(inactiveBefore.Get(),images[inactive].t.Get());
        if(target==6){
            Check(!stream.Compute(c.Get(),rules,slots,def,cmd,reader),"same-size unrelated output rejected");
            Check(stream.Report()["computeEvents"].back()["reason"]=="compute_output_target","wrong target rejected at role validation");
            Check(stream.Report()["connectedComputeDispatches"]==2,"rejected output never dispatched");++negatives;continue;
        }
        observed(def);
        Check(!stream.Get(images[inactive].t.Get(),0),"inactive mask has no compact provenance");
        Check(afw_native_mirror::ImageComparison::Compare(c.Get(),inactiveBefore.Get(),images[inactive].t.Get())["changedBytes"]==0,"inactive native mask untouched");
        c->Dispatch(13,4,1);auto compared=stream.FlushCompute(c.Get());
        Check(compared["outputTargets"]==JSON::array({1,target,7}),"reported actual mask target");
        for(const auto& r:compared["results"])Check(r["available"]&&r["comparison"]["changedBytes"]==0,"both temporal targets compare exactly");
        Check(stream.Report()["connectedComputeDispatches"]==4&&stream.Report()["computeNativeSeedImages"]==1,"connected MAIN and no temporal mask seed");
        maskFrames.push_back({{"maskTarget",target},{"comparisons",compared["results"].size()},{"exact",true},{"nativeSeedImages",1}});
    }
    init(stream);bind(true);afw_native_resource::Operation poison;poison.kind=afw_native_resource::Kind::Update;poison.destination=images[1].t.Get();
    stream.Operation(c.Get(),rules,slots,poison);
    Check(!stream.Compute(c.Get(),rules,slots,sss,cmd,reader),"poisoned MAIN cannot fall back to native crop");
    Check(stream.Report()["computeEvents"].back()["reason"]=="compute_input_provenance"&&stream.Report()["computeNativeSeedImages"]==0,"MAIN remains a required connected input");++negatives;
    auto aliased=slots;auto duplicate=*std::find_if(slots.begin(),slots.end(),[](const auto& s){return s.kind==afw_native_targets::Kind::Color&&s.id==4;});
    duplicate.id=5;aliased.push_back(duplicate);
    Check(!afw_compact_trial::ConnectedComputeOutputTarget(aliased,images[4].t.Get(),1),"ambiguous mask aliases rejected");++negatives;
    // Native frames can omit SSS entirely. Preserve the owned raster MAIN,
    // including deferred's partial read/modify/write, without importing it.
    JSON noSSSCases=JSON::array();activeMask=4;
    for(unsigned scenario=0;scenario<5;++scenario){
        init(stream);bind(false);
        if(!scenario)stream.EnableNativeLightingAudit();
        auto saved=afw_compact_trial::Scratch(d.Get(),images[1].t.Get());c->CopyResource(saved.Get(),images[1].t.Get());
        if(scenario==1){
            afw_native_resource::Operation invalid;invalid.kind=afw_native_resource::Kind::Update;invalid.destination=images[1].t.Get();
            stream.Operation(c.Get(),rules,slots,invalid);
        }else if(scenario==2||scenario==3){
            bind(true);
            if(scenario==2){observed(sss);c->Dispatch(13,4,1);stream.FlushCompute(c.Get());}
            else Check(!stream.Compute(c.Get(),rules,slots,sss,cmd,[](ID3D11Buffer*)->const afw_compact_shader::Bytes*{return nullptr;}),"failed SSS fixture");
            // Even an intact MAIN must not hide an omitted SSS result copy.
            bind(false);
        }else if(scenario==4){
            stream.Draw(c.Get(),rules,slots,{},unknown,cmd,reader);
        }
        if(scenario){
            Check(!stream.Compute(c.Get(),rules,slots,def,cmd,reader),"invalid or uncommitted MAIN rejected without native fallback");
            Check(stream.Report()["computeEvents"].back()["reason"]=="compute_sss_copy_missing","conditional SSS rejection cause");
            Check(stream.Report()["computeNativeSeedImages"]==0,"rejected conditional SSS never imports MAIN");
            ++negatives;continue;
        }
        const float corrupt[]{.875f,.75f,.625f,1};c->ClearRenderTargetView(images[1].r.Get(),corrupt);
        observed(def);
        Check(stream.Report()["computeEvents"].back()["mainInputOrigin"]=="owned_raster","direct raster provenance reported");
        // Reference uses the unmodified raster output; the candidate already
        // executed while the native source held deliberately wrong colors.
        c->ClearState();c->CopyResource(images[1].t.Get(),saved.Get());bind(false);c->Dispatch(13,4,1);
        auto compared=stream.FlushCompute(c.Get());
        for(const auto& r:compared["results"])Check(r["available"]&&r["comparison"]["changedBytes"]==0,"no-SSS both eyes exact despite poisoned native MAIN");
        Check(stream.Report()["connectedComputeDispatches"]==2&&stream.Report()["computeNativeSeedImages"]==1,"only legacy motion seed remains");
        auto directLighting=stream.FinishLightingAudit(c.Get());
        Check(directLighting["results"].size()==1,"lighting control without SSS");
        for(const auto& row:directLighting["results"][0]["results"])
            Check(row["available"]&&row["comparison"]["changedBytes"]==0,"lighting reference uses owned MAIN despite native poison");
        noSSSCases.push_back(compared);
    }
    // Nine retained images span separate draws. They are not nine MRT slots.
    retained.insert(retained.end(),{7,4,5});MotionGeometry geometry(d.Get());
    def=MakeProgram(d.Get(),false,defNative,true);activeMask=4;JSON motionCases=JSON::array();
    for(unsigned scenario=0;scenario<3;++scenario){
        init(stream,true);
        auto diagnostic=afw_compact_trial::SceneComparison::Compare(c.Get(),stream.Get(images[7].t.Get(),0),stream.Get(images[7].t.Get(),0));
        Check(diagnostic["motionVectorDifference"]["compactNonfinitePixels"]==49*27,"equal NaNs cannot pass coverage");
        if(scenario!=1){
            geometry.Bind(c.Get(),cb.Get(),images[7].r.Get(),z.Get());
            stream.Draw(c.Get(),rules,slots,geometry.programs,geometry.state,geometry.command,reader);
            Check(stream.Report()["failures"].empty(),stream.Report().dump().c_str());
            c->DrawInstanced(6,2,0,0);
            auto partial=afw_compact_trial::SceneComparison::Compare(c.Get(),stream.Get(images[7].t.Get(),0),stream.Get(images[7].t.Get(),0));
            Check(partial["motionVectorDifference"]["compactNonfinitePixels"]==24*27,"geometry fills only its own columns");
        }
        bind(true);observed(sss);c->Dispatch(13,4,1);stream.FlushCompute(c.Get());
        c->ClearState();stream.Operation(c.Get(),rules,slots,cp);c->CopyResource(images[1].t.Get(),temp.Get());
        auto saved=afw_compact_trial::Scratch(d.Get(),images[7].t.Get());c->CopyResource(saved.Get(),images[7].t.Get());
        const float corrupt[]{.875f,-.875f,0,0};c->ClearRenderTargetView(images[7].r.Get(),corrupt);
        if(scenario==2){
            afw_native_resource::Operation invalid;invalid.kind=afw_native_resource::Kind::Update;invalid.destination=images[7].t.Get();
            stream.Operation(c.Get(),rules,slots,invalid);bind(false);
            Check(!stream.Compute(c.Get(),rules,slots,def,cmd,reader),"poisoned motion cannot fall back to native");
            Check(stream.Report()["computeEvents"].back()["reason"]=="compute_motion_provenance","motion rejection cause");
            Check(stream.Report()["computeNativeSeedImages"]==0,"rejected motion never seeded");++negatives;continue;
        }
        bind(false);observed(def);
        Check(stream.Report()["computeNativeSeedImages"]==0,"geometry and sky use no native motion seed");
        c->ClearState();c->CopyResource(images[7].t.Get(),saved.Get());bind(false);c->Dispatch(13,4,1);
        auto compared=stream.FlushCompute(c.Get());
        Check(compared["motionCoverageComplete"]==(scenario==0),"complete coverage required");
        if(scenario==0){
            for(const auto& r:compared["results"])if(r["output"]==2){
                Check(r["comparison"]["changedBytes"]==0,"signed geometry and sky vectors exact despite native poison");
                Check(r["comparison"]["motionVectorDifference"]["compactNonfinitePixels"]==0,"all motion finite");
            }
        }else {
            Check(!compared["success"].get<bool>()&&!stream.Get(images[7].t.Get(),0),"unwritten motion invalidated");++negatives;
        }
        motionCases.push_back({{"scenario",scenario},{"coverageComplete",compared["motionCoverageComplete"]},{"results",compared["results"]}});
    }
    c->ClearState();UINT warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> b(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(b.data());info->GetMessage(i,m,&n);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    JSON result={{"passed",warnings==0},{"debugWarnings",warnings},{"device",argv[1]},{"activeBurley",active},{"burleyCoordinates",burleyCoordinates},{"connectedComputeChainTested",true},{"negativeCases",negatives},{"sss",sssResult},{"deferred",defResult},{"temporalMaskFrames",maskFrames}};
    result["nativeLightingAuditTested"]=true;result["nativeLightingAudit"]=lighting;
    result["deferredCoordinates"]=coordinates;
    result["connectedMotionCases"]=motionCases;result["connectedMotionTested"]=true;result["nativeMotionPoisoned"]=true;
    result["conditionalSSSTested"]=true;result["conditionalSSSNegativeCases"]=4;result["noSSSCases"]=noSSSCases;
    {std::ofstream out(argv[2]);out<<result.dump(2);}Check(!warnings,"debug warnings");return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
