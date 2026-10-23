#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactTemporal.h"
namespace temporal=afw_compact_temporal;
static temporal::Camera Camera(float x,float z,float angle,float origin=100000.f){
    const float co=std::cos(angle),si=std::sin(angle),relative=x+100000.f-origin;
    temporal::Camera camera;
    camera.inverseView={{co,0,si,relative, 0,1,0,0, -si,0,co,z, 0,0,0,1}};
    camera.viewProjection={{co,0,-si,-co*relative+si*z, 0,1,0,0,
        si,0,co,-si*relative-co*z, si,0,co,-si*relative-co*z}};
    camera.positionAdjust={origin,0,0,0};camera.ndcToView={2,-2,-1,1};return camera;
}
struct Point {float x,y,z;};
static Point World(const temporal::Camera& c,float u,float v,float plane){
    const auto& m=c.inverseView.values;const float nx=2*u-1,ny=1-2*v;
    const float dz=m[8]*nx+m[9]*ny+m[10],depth=(plane-m[11])/dz;
    return {(m[0]*nx+m[1]*ny+m[2])*depth+m[3]+c.positionAdjust.x,
        (m[4]*nx+m[5]*ny+m[6])*depth+m[7],plane};
}
static F4 Project(const temporal::Camera& c,Point p){
    const auto& m=c.viewProjection.values;p.x-=c.positionAdjust.x;p.z-=c.positionAdjust.z;
    const float w=m[12]*p.x+m[13]*p.y+m[14]*p.z+m[15];
    return {(.5f*(m[0]*p.x+m[1]*p.y+m[2]*p.z+m[3])/w)+.5f,
        (-.5f*(m[4]*p.x+m[5]*p.y+m[6]*p.z+m[7])/w)+.5f,0,w};
}
static F4 EncodedNormal(const temporal::Camera& c,bool disagree){
    // Fixed world -Z, transformed into the current camera's view space.
    if(disagree)return {.5f,1.f,0,0};
    const auto& m=c.inverseView.values;float x=m[8],y=m[9],z=m[10];
    const float norm=std::abs(x)+std::abs(y)+std::abs(z);x/=norm;y/=norm;z/=norm;
    if(z<0){float old=x;x=(1-std::abs(y))*(old>=0?1:-1);y=(1-std::abs(old))*(y>=0?1:-1);}
    return {x*.5f+.5f,y*.5f+.5f,0,0};
}
static void SetFrame(Constants& cb,const temporal::Camera& current,const temporal::Camera& previous,unsigned eye){
    std::array<temporal::Matrix,2> now{current.viewProjection,current.viewProjection},past{previous.viewProjection,previous.viewProjection},inv{current.inverseView,current.inverseView};
    std::array<temporal::Float4,2> adjust{current.positionAdjust,current.positionAdjust},oldAdjust{previous.positionAdjust,previous.positionAdjust};
    // The unrendered camera is deliberately unrelated. Accidentally selecting
    // it must fail even when the selected image occupies texture origin zero.
    const auto other=Camera(1000,50,-.3f,99900),otherPast=Camera(900,30,.2f,100100);
    now[1-eye]=other.viewProjection;past[1-eye]=otherPast.viewProjection;inv[1-eye]=other.inverseView;
    adjust[1-eye]=other.positionAdjust;oldAdjust[1-eye]=otherPast.positionAdjust;
    cb.Set("CameraViewProjUnjittered",now.data(),sizeof(now));cb.Set("CameraPreviousViewProjUnjittered",past.data(),sizeof(past));
    cb.Set("CameraViewInverse",inv.data(),sizeof(inv));cb.Set("CameraPosAdjust",adjust.data(),sizeof(adjust));cb.Set("CameraPreviousPosAdjust",oldAdjust.data(),sizeof(oldAdjust));
    cb.Set("NDCToViewMul",F4{2,-2,2,-2});cb.Set("NDCToViewAdd",F4{-1,1,-1,1});
    cb.Set("DepthFadeRange",F4{0,10000});cb.Set("DepthDisocclusion",F4{.05f});cb.Set("GIStrength",F4{1});
    uint32_t maxFrames=16;cb.Set("MaxAccumFrames",&maxFrames,4);
}
static void SetHistory(Constants& cb,const temporal::Constants& h){
    cb.Set("AFWHistoryViewProjection",&h.historyViewProjection,64);cb.Set("AFWHistoryInverseView",&h.historyInverseView,64);
    cb.Set("AFWHistoryPositionAdjust",&h.historyPositionAdjust,16);cb.Set("AFWHistoryNdcToView",&h.historyNdcToView,16);
    cb.Set("AFWHistoryControl",&h.control,16);cb.Set("AFWHistoryFrame",&h.frame,16);
    cb.Set("AFWHistoryTolerances",&h.tolerances,16);cb.Set("AFWHistoryIdentity",&h.identity,16);
}
static const char* Produce=R"(
cbuffer Producer:register(b0){row_major float4x4 InverseView;float4 Ndc;float4 Dimensions;uint Eye;};
RWTexture2D<float3> Geometry:register(u0);RWTexture2D<unorm float> AO:register(u1);RWTexture2D<unorm float> Count:register(u2);
#ifdef GI
RWTexture2D<float4> Y:register(u3);RWTexture2D<float2> Chroma:register(u4);RWTexture2D<float4> Specular:register(u5);
#endif
[numthreads(8,8,1)]void main(uint2 p:SV_DispatchThreadID){
 if(any(p>=uint2(Dimensions.xy)))return;float2 uv=(p+.5)/Dimensions.xy;
 float3 ray=mul((float3x3)InverseView,float3(Ndc.xy*uv+Ndc.zw,1));
 float depth=(100-InverseView[2][3])/ray.z;
 Geometry[p]=float3(depth,.5,.5);AO[p]=(Eye==0?.15:.55)+.001*p.x;Count[p]=8.0/255.0;
#ifdef GI
 Y[p]=float4(.2+.001*p.x,.3,.4,.5);Chroma[p]=float2(.1,.2);Specular[p]=float4(.3,.4,.5,.6);
#endif
})";
static void ProduceHistory(ID3D11Device* d,ID3D11DeviceContext* c,ID3DBlob* code,const temporal::Lease& lease,
                           const temporal::Camera& camera,const afw_compact_work::Frame& frame,unsigned& dispatches){
    Constants cb(code);cb.Set("InverseView",&camera.inverseView,64);cb.Set("Ndc",&camera.ndcToView,16);
    cb.Set("Dimensions",F4{float(lease.constants.frame.z),float(lease.constants.frame.w)});cb.Set("Eye",&frame.physicalEye,4);
    std::array<ID3D11UnorderedAccessView*,6> u{};for(size_t role=0;role<6;++role)u[role]=lease.output->images[role].uav.Get();
    auto kernel=afw_compact_work::Kernel::Prepare(Bytes(code));auto plan=afw_compact_work::PlanDispatch(frame,u[0],kernel);
    Run(d,c,code,cb,plan,{},u);++dispatches;
}
static float Quant(float v){return std::round(v*255.f)/255.f;}
static afw_compact_shader::Key ShaderKey(Includes& compact,ID3DBlob* native,const std::vector<D3D_SHADER_MACRO>& defs){
    using namespace afw_compact_shader;Key key;key.stage=Stage::Compute;
    Check(Hash(::Bytes(native),key.nativeCode)&&SourceTree(compact.native,compact.overlay,key.sourceTree),"temporal code/tree identity");
    wchar_t compiler[MAX_PATH]{};Check(GetModuleFileNameW(GetModuleHandleW(L"d3dcompiler_47.dll"),compiler,MAX_PATH)>0,"compiler DLL");
    auto bytes=Read(compiler);Check(Hash({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},key.compiler),"compiler identity");
    std::vector<std::pair<std::string,std::string>> macros;for(auto def:defs)macros.emplace_back(def.Name,def.Definition);
    Check(Recipe("ScreenSpaceGI/radianceDisocc.cs.hlsl","main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,macros,key.recipe),"temporal recipe identity");return key;
}
static void RunOwned(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11ComputeShader* shader,Constants& cb,
    const afw_compact_work::Dispatch& plan,std::span<ID3D11ShaderResourceView* const> inputs,
    std::span<ID3D11UnorderedAccessView* const> outputs,temporal::Owner& owner,const temporal::Lease& lease){
    Check(plan.valid,"owned dispatch plan");c->ClearState();cb.Bind(d,c);
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> s;HR(d->CreateSamplerState(&sd,&s),"owned sampler");ID3D11SamplerState* samplers[2]={s.Get(),s.Get()};c->CSSetSamplers(0,2,samplers);
    c->CSSetShaderResources(0,UINT(inputs.size()),inputs.data());c->CSSetUnorderedAccessViews(0,UINT(outputs.size()),outputs.data(),nullptr);
    // Deliberately different prior history bindings; the pass owner must supply
    // the actual banks and restore these unrelated caller bindings afterward.
    c->CSSetShaderResources(3,1,&inputs[1]);c->CSSetShaderResources(5,1,&inputs[2]);
    Ptr<ID3D11Buffer> previous; c->CSGetConstantBuffers(7,1,&previous);
    temporal::HistoryScope scope;Check(scope.Begin(c,owner,lease),"owned scoped CB/resources");
    auto attempt=lease;Check(!owner.Commit(attempt),"cannot commit while history read scope is active");
    auto altered=lease;altered.constants.control.z^=1;temporal::HistoryScope second;Check(!second.Begin(c,owner,altered),"tampered lease cannot bind");
    c->CSSetShader(shader,nullptr,0);c->Dispatch(plan.x,plan.y,plan.z);
    ID3D11UnorderedAccessView* empty[6]{};c->CSSetUnorderedAccessViews(0,6,empty,nullptr);scope.End();
    Check(!second.Begin(c,owner,altered),"tampered constants cannot bind after scope ends");
    Ptr<ID3D11Buffer> restored;Ptr<ID3D11ShaderResourceView> old3,old5;c->CSGetConstantBuffers(7,1,&restored);c->CSGetShaderResources(3,1,&old3);c->CSGetShaderResources(5,1,&old5);
    Check(restored==previous&&old3.Get()==inputs[1]&&old5.Get()==inputs[2],"feature history bindings restore");c->ClearState();
}
static void ShaderCases(ID3D11Device* d,ID3D11DeviceContext* c,Includes& native,Includes& compact,unsigned& dispatches,unsigned& cameraFrames){
    const char* file="ScreenSpaceGI/radianceDisocc.cs.hlsl";const auto original=Read(native.Path(file)),adapted=Read(compact.Path(file));
    for(bool gi:{false,true})for(unsigned mip=0;mip<3;++mip){
        std::vector<D3D_SHADER_MACRO> defs={{"VR","1"},{"CSHADER","1"},{"FRAMEBUFFER","1"},{"TEMPORAL_DENOISER","1"}};
        if(gi){defs.push_back({"GI","1"});defs.push_back({"GI_SPECULAR","1"});}
        if(mip)defs.push_back({mip==1?"HALF_RES":"QUARTER_RES","1"});
        auto n=Compile(native,original,-1,defs),same=Compile(compact,adapted,-1,defs);
        Check(n->GetBufferSize()==same->GetBufferSize()&&!memcmp(n->GetBufferPointer(),same->GetBufferPointer(),n->GetBufferSize()),"native temporal bytecode unchanged");
        std::array<Ptr<ID3DBlob>,2> variants;
        for(unsigned eye=0;eye<2;++eye){variants[eye]=Compile(compact,adapted,eye,defs);auto nr=Reflect(n.Get()),cr=Reflect(variants[eye].Get());
            Check(!afw_compact_shader::Compatible(nr.Get(),cr.Get()),"extra history bindings require owner");
            Check(afw_compact_shader::Compatible(nr.Get(),cr.Get(),temporal::ABI,temporal::NormalABI),"explicit temporal ABI");
            auto bad=temporal::ABI[0];bad.slot=6;Check(!afw_compact_shader::Compatible(nr.Get(),cr.Get(),{&bad,1},temporal::NormalABI),"wrong owned CB slot");
            auto fields=std::vector<afw_compact_shader::OwnedField>(std::begin(temporal::Fields),std::end(temporal::Fields));fields[0].storage=D3D_SVC_MATRIX_COLUMNS;
            bad=temporal::ABI[0];bad.fields=fields;Check(!afw_compact_shader::Compatible(nr.Get(),cr.Get(),{&bad,1},temporal::NormalABI),"matrix-major ABI mismatch");
            auto resource=temporal::NormalABI[0];resource.slot=11;Check(!afw_compact_shader::Compatible(nr.Get(),cr.Get(),temporal::ABI,{&resource,1}),"wrong activated normal SRV");
        }
        auto key=ShaderKey(compact,n.Get(),defs);std::array<afw_compact_shader::Code,2> codes;
        for(unsigned eye=0;eye<2;++eye)codes[eye]={key,eye,{Bytes(variants[eye].Get()).begin(),Bytes(variants[eye].Get()).end()}};
        Ptr<ID3D11ComputeShader> nativeShader;HR(d->CreateComputeShader(n->GetBufferPointer(),n->GetBufferSize(),nullptr,&nativeShader),"native temporal object");
        Check(afw_compact_shader::NoteCreation(nativeShader.Get(),key.stage,Bytes(n.Get())),"actual temporal object identity");
        afw_compact_shader::Bank bank(d);Check(!bank.Install(nativeShader.Get(),Bytes(n.Get()),codes[0],codes[1]),"bank denies unowned extension");
        Check(bank.Install(nativeShader.Get(),Bytes(n.Get()),codes[0],codes[1],temporal::ABI,temporal::NormalABI)&&bank.BeginEpoch(91,{&key,1}),"owned temporal variants qualify");
        std::array<afw_compact_work::Kernel,2> kernels;for(unsigned eye=0;eye<2;++eye)kernels[eye]=afw_compact_work::Kernel::Prepare(Bytes(variants[eye].Get()));
        auto producer=Compile(compact,Produce,-1,gi?std::vector<D3D_SHADER_MACRO>{{"GI","1"}}:std::vector<D3D_SHADER_MACRO>{});
        auto sourceDomain=Tex(d,97,53,3);Check(afw_compact_work::Tag(sourceDomain.texture.Get(),afw_compact_work::Storage::CompactScene,91),"source domain provenance");
        temporal::Owner owner;Check(owner.Configure(d,91,sourceDomain.srv.Get(),mip,gi),"temporal resource creation from actual compact view");
        Check(owner.Width()==std::max(1u,97u>>mip)&&owner.Height()==std::max(1u,53u>>mip),"temporal native mip extent");
        std::array<temporal::Camera,2> historyCamera{};
        for(uint32_t seq=0;seq<24;++seq){
            const unsigned eye=seq&1u,kind=seq/2;const bool expectHistory=kind!=0&&kind!=4;
            const float base=eye?3.f:0.f,theta=kind==1?.02f:0;
            const float x=kind==9?1000.f:float(seq)*2+base;
            auto camera=Camera(x,kind==1?2.f:0.f,theta,100000.f+float(seq)*50);
            auto previous=Camera(x-2,kind==1?1.f:0.f,theta*.5f,100000.f+float(seq)*50-25);
            temporal::Frame frame{{91,seq,eye},kind<4?101u:102u,1};auto lease=owner.Begin(frame,camera);
            Check(bank.BeginFrame(91,seq,eye),"coupled shader-bank frame");
            auto selected=bank.Select(nativeShader.Get(),key.stage,afw_compact_shader::TargetDomain::CompactScene);
            Ptr<ID3D11ComputeShader> selectedShader;Check(selected&&SUCCEEDED(selected->QueryInterface(IID_PPV_ARGS(&selectedShader))),"selected physical-camera temporal shader");
            Check(lease.valid&&lease.historyValid==expectHistory,"same-eye cold/scene history validity");
            Check(lease.constants.control.z==eye,"history physical eye identity");
            if(expectHistory){Check(lease.constants.frame.y==seq-2&&lease.history!=lease.output,"sequence-2 and separate read/write bank");
                Check(lease.history->Get(temporal::Role::Geometry).texture==lease.output->Get(temporal::Role::Geometry).texture,"geometry reused after disocclusion read");
                Check(lease.history->Get(temporal::Role::AO).texture!=lease.output->Get(temporal::Role::AO).texture,"AO simultaneous read/write cannot alias");
                Check(!memcmp(&lease.constants.historyInverseView,&historyCamera[eye].inverseView,64),"camera committed with same history");}
            unsigned w=97,h=53,ow=owner.Width(),oh=owner.Height();
            auto depth=Tex(d,w,h,3),normal=Tex(d,w,h,1),motion=Tex(d,w,h,1);
            auto colorData=std::vector<F4>(w*h,F4{.2f,.3f,.4f,1});auto color=Tex(d,w,h,1,&colorData);
            const float plane=kind==3?150.f:kind==7?10.f:100.f;
            for(UINT level=0;level<3;++level){UINT dw=std::max(1u,w>>level),dh=std::max(1u,h>>level);std::vector<F4> pixels(dw*dh);
                for(UINT y=0;y<dh;++y)for(UINT xx=0;xx<dw;++xx){auto world=World(camera,(xx+.5f)/dw,(y+.5f)/dh,plane);
                    const auto& m=camera.inverseView.values;const float relative=world.x-camera.positionAdjust.x-m[3];
                    pixels[y*dw+xx]={m[2]*relative+m[6]*world.y+m[10]*(plane-m[11]),0,0,0};}
                c->UpdateSubresource(depth.texture.Get(),level,nullptr,pixels.data(),dw*sizeof(F4),0);}
            std::vector<F4> vectors(w*h),normals(w*h,EncodedNormal(camera,kind==6));
            for(UINT y=0;y<h;++y)for(UINT xx=0;xx<w;++xx){auto world=World(camera,(xx+.5f)/w,(y+.5f)/h,plane);
                auto currentScreen=Project(camera,world),lastScreen=Project(previous,world);
                vectors[y*w+xx]={lastScreen.x-currentScreen.x+(kind==2?4.f/w:0),lastScreen.y-currentScreen.y,0,0};}
            c->UpdateSubresource(motion.texture.Get(),0,nullptr,vectors.data(),w*sizeof(F4),0);
            c->UpdateSubresource(normal.texture.Get(),0,nullptr,normals.data(),w*sizeof(F4),0);
            std::array<Texture,6> outputs;std::array<ID3D11UnorderedAccessView*,6> outs{};
            for(size_t i=0;i<outputs.size();++i){outputs[i]=Tex(d,ow,oh,1,nullptr,i==1?DXGI_FORMAT_R16G16B16A16_UNORM:DXGI_FORMAT_R32G32B32A32_FLOAT);Check(afw_compact_work::Tag(outputs[i].texture.Get(),afw_compact_work::Storage::CompactScene,91),"tag remap result");outs[i]=outputs[i].uavs[0].Get();const float empty[4]={-9,-9,-9,-9};c->ClearUnorderedAccessViewFloat(outs[i],empty);}
            std::array<ID3D11ShaderResourceView*,10> ins={gi?color.srv.Get():nullptr,depth.srv.Get(),normal.srv.Get(),nullptr,motion.srv.Get()};
            // Cold history is explicitly unbound; the shader must not fetch it.
            if(lease.history){auto& b=*lease.history;ins[3]=b.Get(temporal::Role::Geometry).srv.Get();ins[5]=b.Get(temporal::Role::Accumulation).srv.Get();
                ins[6]=b.Get(temporal::Role::AO).srv.Get();if(gi){ins[7]=b.Get(temporal::Role::Irradiance).srv.Get();ins[8]=b.Get(temporal::Role::Chroma).srv.Get();ins[9]=b.Get(temporal::Role::Specular).srv.Get();}}
            auto hcb=lease.constants;if(kind==8)hcb.control.z=1-eye;if(kind==10)hcb.identity.x=hcb.identity.y=0;
            if(kind==11)for(unsigned k=12;k<16;++k)hcb.historyViewProjection.values[k]*=-1;
            auto cb=Defaults(variants[eye].Get(),w,h);SetFrame(cb,camera,previous,eye);SetHistory(cb,hcb);
            auto plan=afw_compact_work::PlanDispatch(frame.render,outs[1],kernels[eye]);
            if(kind<8)RunOwned(d,c,selectedShader.Get(),cb,plan,ins,outs,owner,lease);
            else Run(d,c,variants[eye].Get(),cb,plan,ins,outs);++dispatches;++cameraFrames;
            auto count=Readback(d,c,outputs[1]),ao=Readback(d,c,outputs[2]);
            const bool accepted=kind==1||kind==5;
            for(UINT y=oh/4;y<oh*3/4;++y)for(UINT xx=ow/4;xx<ow*3/4;++xx){
                const size_t index=y*ow+xx;
                if(!accepted){Near(ao[index].x,0,"invalid/dynamic/disoccluded history rejected");Near(count[index].x,1.f/255,"fresh accumulation after rejection");}
                else{auto world=World(camera,(xx+.5f)/ow,(y+.5f)/oh,plane);auto uv=Project(historyCamera[eye],world);float px=uv.x*ow-.5f;int left=int(std::floor(px));float weight=px-left;
                    float expected=Quant((eye==0?.15f:.55f)+.001f*left)*(1-weight)+Quant((eye==0?.15f:.55f)+.001f*(left+1))*weight;
                    Check(std::abs(ao[index].x-expected)<.006f,"actual same-eye two-frame AO reprojection");
                    const float dx=uv.x-(xx+.5f)/ow,dy=uv.y-(y+.5f)/oh;
                    const float maxAccum=16-12*std::clamp(std::sqrt(dx*dx+dy*dy)*20,0.f,1.f);
                    Near(count[index].x,std::min(9.f,maxAccum)/255,"same-eye accumulation with retained motion cap");}
            }
            // All active compact outputs are deterministic, including FP.
            for(auto p:count)Check(std::isfinite(p.x)&&p.x>=1.f/255,"full odd-grid count coverage");
            if(gi){auto y=Readback(d,c,outputs[3]),co=Readback(d,c,outputs[4]),spec=Readback(d,c,outputs[5]),radiance=Readback(d,c,outputs[0]);
                const size_t middle=(oh/2)*ow+ow/2;
                if(accepted){Check(std::abs(y[middle].z-.4f)<.001f&&std::abs(co[middle].y-.2f)<.001f&&std::abs(spec[middle].w-.6f)<.001f,"GI/chroma/specular history carried together");}
                else{Near(y[middle].z,0,"GI rejection");Near(co[middle].y,0,"chroma rejection");Near(spec[middle].w,0,"specular rejection");}
                for(auto p:radiance)Check(std::isfinite(p.x)&&(kind==7?p.x==0:p.x>0),"fresh radiance independent of history validity");
            }
            ProduceHistory(d,c,producer.Get(),lease,camera,frame.render,dispatches);
            Check(owner.Commit(lease)&&!owner.Commit(lease),"atomic history commit, no double commit");
            Check(bank.EndFrame(),"coupled bank frame completion");
            historyCamera[eye]=camera;
        }
    }
    // The actual feature calls this pass for radiance (GI) or denoising. An
    // AO-only, non-temporal pass is never selected by DrawSSGI.
    for(const auto& flags:std::vector<std::vector<const char*>>{{"GI"},{"GI","HALF_RATE"},{"GI","TEMPORAL_DENOISER"}}){
        std::vector<D3D_SHADER_MACRO> defs={{"VR","1"},{"CSHADER","1"},{"FRAMEBUFFER","1"}};for(auto f:flags)defs.push_back({f,"1"});
        auto n=Compile(native,original,-1,defs),same=Compile(compact,adapted,-1,defs);Check(n->GetBufferSize()==same->GetBufferSize()&&!memcmp(n->GetBufferPointer(),same->GetBufferPointer(),n->GetBufferSize()),"non-temporal native bytecode");
        for(int eye=0;eye<2;++eye){auto code=Compile(compact,adapted,eye,defs);auto nr=Reflect(n.Get()),cr=Reflect(code.Get());D3D11_SHADER_INPUT_BIND_DESC binding{};
            const bool history=SUCCEEDED(cr->GetResourceBindingDescByName("AFWGIHistoryV1",&binding));
            Check(afw_compact_shader::Compatible(nr.Get(),cr.Get(),history?std::span(temporal::ABI):std::span<const afw_compact_shader::OwnedBuffer>{},
                history?std::span(temporal::NormalABI):std::span<const afw_compact_shader::OwnedResource>{}),"inactive/half-rate temporal binding contract");}
    }
}
static void LifetimeCases(ID3D11Device* d){
    auto source=Tex(d,97,53,3),unknown=Tex(d,97,53,3),independent=Tex(d,97,53,3);
    Check(afw_compact_work::Tag(source.texture.Get(),afw_compact_work::Storage::CompactScene,92)&&
          afw_compact_work::Tag(independent.texture.Get(),afw_compact_work::Storage::IndependentNative,92),"temporal source identities");
    temporal::Owner owner;Check(!owner.Configure(d,0,source.srv.Get(),0,false),"invalid generation");
    Check(!owner.Configure(d,92,unknown.srv.Get(),0,false)&&!owner.Configure(d,92,independent.srv.Get(),0,false),"unknown/native feature source rejected");
    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};source.srv->GetDesc(&desc);desc.Texture2D.MostDetailedMip=1;desc.Texture2D.MipLevels=2;
    Ptr<ID3D11ShaderResourceView> cropped;HR(d->CreateShaderResourceView(source.texture.Get(),&desc,&cropped),"cropped source view");
    Check(!owner.Configure(d,92,cropped.Get(),0,false),"cropped source cannot become whole scene grid");
    Check(owner.Configure(d,92,source.srv.Get(),1,true)&&!owner.Configure(d,93,source.srv.Get(),1,true),"immutable creation epoch");
    auto camera=Camera(0,0,0);temporal::Frame frame{{92,UINT32_MAX-1,0},100,1};
    auto a=owner.Begin(frame,camera);Check(a.valid&&!a.historyValid,"first left cold");
    Check(!owner.Begin(frame,camera).valid,"no overlapping frame lease");Check(owner.Commit(a),"first commit");
    frame.render.sequence=UINT32_MAX;frame.render.physicalEye=1;a=owner.Begin(frame,camera);Check(owner.Commit(a),"first right commit");
    frame.render.sequence=0;frame.render.physicalEye=0;a=owner.Begin(frame,camera);Check(a.valid&&a.historyValid,"unsigned sequence wrap same-eye history");
    afw_compact_work::Extent extent{};Check(afw_compact_work::Query(a.output->Get(temporal::Role::Geometry).uav.Get(),92,extent)&&extent.width==48&&extent.height==26,"actual history resource mip size");
    for(auto& image:a.output->images){D3D11_TEXTURE2D_DESC desc{};image.texture->GetDesc(&desc);Check(desc.Width==48&&desc.Height==26,"all roles same grid");
        Ptr<ID3D11Device> actual;image.texture->GetDevice(&actual);Check(actual.Get()==d,"owned device");}
    auto stale=a;owner.Abort();Check(!owner.Commit(stale),"abort cannot publish unfinished resources");
    frame.render.sequence=1;frame.render.physicalEye=1;a=owner.Begin(frame,camera);Check(a.historyValid&&owner.Commit(a),"abort retains other eye");
    frame.render.sequence=2;frame.render.physicalEye=0;a=owner.Begin(frame,camera);Check(!a.historyValid&&owner.Commit(a),"aborted eye cold");
    frame.render.sequence=5;frame.render.physicalEye=1;a=owner.Begin(frame,camera);Check(!a.historyValid&&owner.Commit(a),"sequence gap invalidates history");
    frame.render.sequence=6;frame.render.physicalEye=0;frame.policy=2;a=owner.Begin(frame,camera);Check(!a.historyValid&&owner.Commit(a),"effect/DR policy change");
    frame.render.sequence=7;frame.render.physicalEye=1;frame.scene=101;a=owner.Begin(frame,camera);Check(!a.historyValid&&owner.Commit(a),"save/scene transition");
    frame.render.sequence=8;frame.render.physicalEye=0;frame.render.generation=93;Check(!owner.Begin(frame,camera).valid,"foreign creation generation");
    frame.render.generation=92;frame.render.physicalEye=1;Check(!owner.Begin(frame,camera).valid,"physical-eye parity");
    frame.render.physicalEye=0;camera.inverseView.values[0]=NAN;Check(!owner.Begin(frame,camera).valid,"invalid camera snapshot");
    owner.ResetHistory();camera=Camera(0,0,0);a=owner.Begin(frame,camera);Check(a.valid&&!a.historyValid,"explicit reset");owner.Abort();
}
static void MotionHelper(ID3D11Device* d,ID3D11DeviceContext* c,Includes& native,Includes& compact,unsigned& dispatches){
    const char* source=R"(
#include "Common/MotionBlur.hlsli"
#ifndef AFW_DEFAULT_PHYSICAL_EYE
#define AFW_DEFAULT_PHYSICAL_EYE 0
#endif
RWTexture2D<float4> Out:register(u0);
[numthreads(8,8,1)]void main(uint2 p:SV_DispatchThreadID){
 uint w,h;Out.GetDimensions(w,h);if(any(p>=uint2(w,h)))return;
 float4 now=float4(p.x,p.y,100,1),previous=now;previous.x+=3;
 Out[p]=float4(MotionBlur::GetSSMotionVector(now,previous),MotionBlur::GetSSMotionVector(now,previous,AFW_DEFAULT_PHYSICAL_EYE));
})";
    std::vector<D3D_SHADER_MACRO> defs={{"VR","1"},{"CSHADER","1"},{"FRAMEBUFFER","1"}};
    auto n=Compile(native,source,-1,defs),same=Compile(compact,source,-1,defs);
    Check(n->GetBufferSize()==same->GetBufferSize()&&!memcmp(n->GetBufferPointer(),same->GetBufferPointer(),n->GetBufferSize()),"native default motion helper unchanged");
    for(unsigned eye=0;eye<2;++eye){auto code=Compile(compact,source,eye,defs);auto cb=Defaults(code.Get(),97,53);
        const auto current0=Camera(0,0,0,100000),current1=Camera(3,0,0,100000),past0=Camera(-2,0,0,100000),past1=Camera(7,0,0,100000);
        std::array<temporal::Matrix,2> now{current0.viewProjection,current1.viewProjection},past{past0.viewProjection,past1.viewProjection};
        cb.Set("CameraViewProjUnjittered",now.data(),sizeof(now));cb.Set("CameraPreviousViewProjUnjittered",past.data(),sizeof(past));
        auto output=Tex(d,97,53,1);Check(afw_compact_work::Tag(output.texture.Get(),afw_compact_work::Storage::CompactScene,94),"motion output provenance");
        auto kernel=afw_compact_work::Kernel::Prepare(Bytes(code.Get()));auto plan=afw_compact_work::PlanDispatch({94,eye,eye},output.uavs[0].Get(),kernel);
        std::array<ID3D11UnorderedAccessView*,1> u={output.uavs[0].Get()};Run(d,c,code.Get(),cb,plan,{},u);++dispatches;
        auto got=Readback(d,c,output);for(auto p:got){Near(p.x,eye==0?.025f:-.005f,"default velocity uses selected camera and native previous model");Near(p.z,p.x,"default and explicit camera velocity agree");Near(p.y,0,"motion y");}
    }
}
int main(int argc,char** argv)try{
    Check(argc==3,"usage stagedShaderDirectory hardware|warp");Includes native,compact;native.native=afw_compact_shader::LongPath(std::filesystem::path(argv[1])/"native");compact.native=native.native;compact.overlay=afw_compact_shader::LongPath(std::filesystem::path(argv[1])/"overlay");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};bool warp=std::string(argv[2])=="warp";Check(warp||std::string(argv[2])=="hardware","device choice");
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> q;HR(d.As(&q),"debug queue");unsigned dispatches=0,frames=0;LifetimeCases(d.Get());ShaderCases(d.Get(),c.Get(),native,compact,dispatches,frames);MotionHelper(d.Get(),c.Get(),native,compact,dispatches);
    c->ClearState();c->Flush();for(UINT64 i=0;i<q->GetNumStoredMessages();++i){SIZE_T n=0;q->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto msg=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(q->GetMessage(i,msg,&n),"debug message");if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<msg->pDescription<<"\n";throw std::runtime_error("D3D warning");}}
    std::cout<<"COMPACT TEMPORAL PASS device="<<argv[2]<<" gpuDispatches="<<dispatches<<" cameraFrames="<<frames<<" nativeBytecodeUnchanged=1 ownedABI=1 sameEyeSequence2=1 cameraMotion=1 objectMotionRejected=1 noHistoryCopies=1 oddMipSizes=1 lifetimeReset=1 scopedBindingsRestore=1 cameraMotionDefault=1 bankCoupled=1 noD3DWarnings=1 liveReady=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
