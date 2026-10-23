#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactSceneTrial.h"
#include "AFWNativeWaterRasterTests.h"
#include "AFWNativeWaterControlTests.h"
#include "AFWNativeReflectionTests.h"
#include "AFWSelectedEyeTests.h"
#include <iostream>
using JSON=nlohmann::json;
static void PhaseOutputs(ID3D11Device* d,ID3D11DeviceContext* c,bool r32){
    D3D11_TEXTURE2D_DESC td{};td.Width=49;td.Height=5;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    std::array<Ptr<ID3D11Texture2D>,8> images,before;std::array<Ptr<ID3D11RenderTargetView>,8> views;
    std::array<ID3D11RenderTargetView*,8> raw{};
    for(unsigned i=0;i<8;++i){
        HR(d->CreateTexture2D(&td,nullptr,&images[i]),"phase MRT texture");
        HR(d->CreateRenderTargetView(images[i].Get(),nullptr,&views[i]),"phase MRT view");raw[i]=views[i].Get();
        const float value[]{float(i)/8,0.2f,0.4f,1};c->ClearRenderTargetView(raw[i],value);
        before[i]=afw_compact_trial::Scratch(d,images[i].Get());c->CopyResource(before[i].Get(),images[i].Get());
    }
    td.Format=r32?DXGI_FORMAT_R32_TYPELESS:DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> depth;HR(d->CreateTexture2D(&td,nullptr,&depth),"phase depth");
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;vd.Format=r32?DXGI_FORMAT_D32_FLOAT:DXGI_FORMAT_D24_UNORM_S8_UINT;
    Ptr<ID3D11DepthStencilView> zv;HR(d->CreateDepthStencilView(depth.Get(),&vd,&zv),"phase depth view");
    const UINT flags=r32?D3D11_CLEAR_DEPTH:D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL;
    c->ClearDepthStencilView(zv.Get(),flags,.375f,37);auto depthBefore=afw_compact_trial::Scratch(d,depth.Get());c->CopyResource(depthBefore.Get(),depth.Get());
    c->OMSetRenderTargets(8,raw.data(),zv.Get());const D3D11_VIEWPORT vp{0,0,49,5,0,1};const D3D11_RECT sc{0,0,49,5};
    c->RSSetViewports(1,&vp);c->RSSetScissorRects(1,&sc);
    {afw_compact_trial::RasterPhaseProbe p;Check(p.Begin(c,49,5,1),"phase seed MRT begin");p.Commit();}
    for(unsigned i=0;i<8;++i)Check(afw_native_mirror::ImageComparison::Compare(c,images[i].Get(),before[i].Get())["changedBytes"]==0,"all MRT seed bits retained");
    Check(afw_native_mirror::ImageComparison::Compare(c,depth.Get(),depthBefore.Get())["changedBytes"]==0,"phase seed depth/stencil bits retained");
    {
        afw_compact_trial::RasterPhaseProbe p;Check(p.Begin(c,49,5,1),"phase write MRT begin");
        std::array<ID3D11RenderTargetView*,8> shifted{};Ptr<ID3D11DepthStencilView> shiftedDepth;c->OMGetRenderTargets(8,shifted.data(),&shiftedDepth);
        for(unsigned i=0;i<8;++i){const float value[]{0.1f,float(i)/8,0.6f,1};c->ClearRenderTargetView(shifted[i],value);shifted[i]->Release();}
        c->ClearDepthStencilView(shiftedDepth.Get(),flags,.625f,92);p.Commit();
    }
    for(unsigned i=0;i<8;++i){
        const float value[]{0.1f,float(i)/8,0.6f,1};auto actual=afw_compact_trial::Scratch(d,images[i].Get());c->CopyResource(actual.Get(),images[i].Get());
        c->ClearRenderTargetView(raw[i],value);
        Check(afw_native_mirror::ImageComparison::Compare(c,images[i].Get(),actual.Get())["changedBytes"]==0,"all MRT active columns committed");
    }
    auto actualDepth=afw_compact_trial::Scratch(d,depth.Get());c->CopyResource(actualDepth.Get(),depth.Get());c->ClearDepthStencilView(zv.Get(),flags,.625f,92);
    Check(afw_native_mirror::ImageComparison::Compare(c,depth.Get(),actualDepth.Get())["changedBytes"]==0,"phase depth/stencil active columns committed");
    D3D11_VIEWPORT restored{};UINT count=1;c->RSGetViewports(&count,&restored);Check(count==1&&memcmp(&vp,&restored,sizeof(vp))==0,"phase viewport restored");
    D3D11_RECT restoredSc{};count=1;c->RSGetScissorRects(&count,&restoredSc);Check(count==1&&memcmp(&sc,&restoredSc,sizeof(sc))==0,"phase scissor restored");
    {afw_compact_trial::RasterPhaseProbe p;Check(!p.Begin(c,49,5,2),"unsupported phase rejected");}
    {afw_compact_trial::RasterPhaseProbe p;Check(p.Begin(c,49,5,1),"phase cancel begin");} // no commit
    std::array<ID3D11RenderTargetView*,8> final{};Ptr<ID3D11DepthStencilView> finalDepth;c->OMGetRenderTargets(8,final.data(),&finalDepth);
    for(unsigned i=0;i<8;++i){Check(final[i]==raw[i],"phase targets restored on cancel");final[i]->Release();}Check(finalDepth==zv,"phase DSV restored");
    afw_compact_trial::RasterPhaseStore store;
    for(unsigned pass=0;pass<3;++pass){
        afw_compact_trial::RasterPhaseStore::Pass p;Check(p.Begin(store,c,49,5,1),"stored MRT begin");
        std::array<ID3D11RenderTargetView*,8> targets{};Ptr<ID3D11DepthStencilView> z;c->OMGetRenderTargets(8,targets.data(),&z);
        for(unsigned i=0;i<8;++i){const float value[]{float(pass)/4,float(i)/8,0.5f,1};c->ClearRenderTargetView(targets[i],value);targets[i]->Release();}
        c->ClearDepthStencilView(z.Get(),flags,.75f,88);p.Commit();
    }
    Check(store.Allocations()==9&&store.Seeds()==9&&store.Flushes()==0&&store.Draws()==3,"outputs persist without per-draw copies");
    for(unsigned i=0;i<8;++i){store.Flush(images[i].Get());auto saved=afw_compact_trial::Scratch(d,images[i].Get());c->CopyResource(saved.Get(),images[i].Get());
        const float expected[]{.5f,float(i)/8,.5f,1};c->ClearRenderTargetView(raw[i],expected);
        Check(afw_native_mirror::ImageComparison::Compare(c,images[i].Get(),saved.Get())["changedBytes"]==0,"stored MRT commits latest contents");}
    store.Flush(depth.Get());c->CopyResource(actualDepth.Get(),depth.Get());c->ClearDepthStencilView(zv.Get(),flags,.75f,88);
    Check(afw_native_mirror::ImageComparison::Compare(c,depth.Get(),actualDepth.Get())["changedBytes"]==0,"stored depth and stencil exact");
    Check(store.Flushes()==9,"one flush per dirty attachment");store.Flush(depth.Get());Check(store.Flushes()==9,"clean image needs no copy");
    store.Invalidate(depth.Get());c->ClearDepthStencilView(zv.Get(),flags,.125f,13);
    {afw_compact_trial::RasterPhaseStore::Pass p;Check(p.Begin(store,c,49,5,1),"reseed after clear");p.Commit();}
    store.Flush(depth.Get());c->CopyResource(actualDepth.Get(),depth.Get());c->ClearDepthStencilView(zv.Get(),flags,.125f,13);
    Check(store.Allocations()==10&&afw_native_mirror::ImageComparison::Compare(c,depth.Get(),actualDepth.Get())["changedBytes"]==0,"invalidated storage cannot restore old depth");
    c->OMSetRenderTargets(0,nullptr,nullptr);c->RSSetScissorRects(0,nullptr);
}
static void AttributionTests(ID3D11Device* d,ID3D11DeviceContext* c){
    auto texture=[&](DXGI_FORMAT f,const std::array<uint32_t,4>& data){
        D3D11_TEXTURE2D_DESC td{};td.Width=4;td.Height=td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=f;
        D3D11_SUBRESOURCE_DATA init{data.data(),16};Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,&init,&t),"comparison fixture");return t;};
    auto before=texture(DXGI_FORMAT_R8G8B8A8_UNORM,{0,0,0,0});
    auto native=texture(DXGI_FORMAT_R8G8B8A8_UNORM,{0,1,1,1}),compact=texture(DXGI_FORMAT_R8G8B8A8_UNORM,{2,0,1,2});
    auto r=afw_compact_trial::SceneComparison::Compare(c,native.Get(),compact.Get(),before.Get());
    Check(r["nativeDrawWork"]["changedPixels"]==3,"native draw count");const auto& a=r["drawAttribution"];
    Check(a["compactChangedPixels"]==3&&a["nativeOnlyChangedPixels"]==1&&a["compactOnlyChangedPixels"]==1&&
        a["bothChangedPixels"]==2&&a["bothChangedButDifferentPixels"]==1,"three-way attribution");
    auto z=texture(DXGI_FORMAT_R24G8_TYPELESS,{100,255,256,400}),zc=texture(DXGI_FORMAT_R24G8_TYPELESS,{101,256,256,400|(1u<<24)});
    auto zr=afw_compact_trial::SceneComparison::Compare(c,z.Get(),zc.Get())["depthDifference"];
    Check(zr["oneUnitPixels"]==2&&zr["largerPixels"]==0&&zr["stencilChangedPixels"]==1&&zr["maxUnits"]==1,"depth numeric units across byte boundary");
    auto hdr=texture(DXGI_FORMAT_R11G11B10_FLOAT,{960,960,960,960}),hdrc=texture(DXGI_FORMAT_R11G11B10_FLOAT,{960,961,962,960});
    auto h=afw_compact_trial::SceneComparison::Compare(c,hdr.Get(),hdrc.Get())["linearHDRDifference"];
    Check(h["overOnePercentPixels"]==2&&h["nonfiniteChannels"]==0,"HDR decoded classification");
    Check(std::abs(h["maxChannelAbsoluteError"].get<double>()-.03125)<1e-12,"HDR float decode");
    auto packed=texture(DXGI_FORMAT_R10G10B10A2_UNORM,{1023u,0u,2u<<30,0u});
    auto packedOther=texture(DXGI_FORMAT_R10G10B10A2_UNORM,{1022u,3u<<10,3u<<30,1u<<20});
    auto un=afw_compact_trial::SceneComparison::Compare(c,packed.Get(),packedOther.Get())["unormDifference"]["channels"];
    Check(un[0]["maxUnits"]==1&&un[0]["overOneUnitPixels"]==0&&un[1]["maxUnits"]==3&&
        un[1]["overTwoUnitPixels"]==1&&un[2]["maxUnits"]==1&&un[3]["maxUnits"]==1,"packed UNORM decoded by channel");
    Check(std::abs(un[3]["meanAbsoluteError"].get<double>()-1.0/12)<1e-12,"two-bit alpha normalization");
    auto r16=texture(DXGI_FORMAT_R16_UNORM,{65535u|(256u<<16),0u,0u,0u});
    auto r16Other=texture(DXGI_FORMAT_R16_UNORM,{65534u|(255u<<16),3u,0u,0u});
    auto red=afw_compact_trial::SceneComparison::Compare(c,r16.Get(),r16Other.Get())["unormDifference"]["channels"][0];
    Check(red["changedPixels"]==3&&red["overOneUnitPixels"]==1&&red["maxUnits"]==3,"16-bit carry is one numeric unit");
    // Known individual pixels distinguish one-pixel edges from an interior
    // material error. These counts are diagnostics, never a relaxed tolerance.
    std::vector<uint32_t> edgeNative(35*35,960),edgeCandidate=edgeNative;
    for(auto [x,y]:std::array<std::pair<UINT,UINT>,4>{{{0,0},{34,0},{0,34},{34,34}}})edgeCandidate[y*35+x]=1088;
    edgeCandidate[1*35+1]=961;edgeCandidate[5*35+2]=962;
    edgeCandidate[4*35+4]=961;edgeCandidate[17*35+17]=961;
    auto edgeTexture=[&](const std::vector<uint32_t>& data){D3D11_TEXTURE2D_DESC td{};
        td.Width=td.Height=35;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R11G11B10_FLOAT;
        D3D11_SUBRESOURCE_DATA init{data.data(),35*4};Ptr<ID3D11Texture2D> t;
        HR(d->CreateTexture2D(&td,&init,&t),"boundary fixture");return t;};
    auto en=edgeTexture(edgeNative),ec=edgeTexture(edgeCandidate);
    auto er=afw_compact_trial::SceneComparison::Compare(c,en.Get(),ec.Get());const auto& eb=er["boundaryDifference"];
    Check(er["changedPixels"]==8&&eb["distanceBands"]["outermost"]==4&&
        eb["distanceBands"]["pixels1Through3"]==2&&eb["distanceBands"]["pixels4Through15"]==1&&
        eb["distanceBands"]["pixels16OrMore"]==1&&eb["interiorChangedPixels"]==4,"exact boundary distance counts");
    for(const auto* side:{"left","right","top","bottom"})Check(eb["sides"][side]==2,"corners counted on both sides");
    Check(eb["interiorExamples"].size()==4&&eb["interiorExamples"][0]["x"]==1,"interior witnesses exclude border");
    Check(er["linearHDRDifference"]["maxChannelAbsoluteError"]==3.0&&
        er["linearHDRDifference"]["maxInteriorChannelAbsoluteError"]==.03125,"separate edge and interior HDR error");
}
static const char* source=R"(
namespace SharedData { cbuffer SharedData:register(b5){float4 BufferDim;}; }
cbuffer VRValues:register(b13){float AlphaTestRefRS;float StereoEnabled;float2 EyeOffsetScale;};
Texture2D<float4> Source:register(t0);
namespace ScreenSpaceShadows { Texture2D<unorm float> ScreenSpaceShadowsTexture:register(t45); }
struct V{float4 position:SV_Position;float4 color:COLOR0;};
V LogicalRaster(V v){
#if defined(AFW_PHASE_PROBE) && defined(AFW_COMPACT_EYE)
v.position.x-=AFW_COMPACT_EYE*(uint(SharedData::BufferDim.x)&1u);
#endif
return v;}
#ifdef VSHADER
V main(float2 position:POSITION,float4 color:COLOR0,uint inst:SV_InstanceID){
#ifdef AFW_COMPACT_EYE
uint eye=AFW_COMPACT_EYE;uint object=inst;
#else
uint eye=inst%2;uint object=inst/2;
#endif
V v;position.x=position.x*0.40 + (object==0?-0.48:0.48);
#if !defined(AFW_COMPACT_EYE) || defined(AFW_NATIVE_COORDINATES)
position.x=position.x*(2-StereoEnabled)*0.5+(eye==0?EyeOffsetScale.x:EyeOffsetScale.y);
#endif
#ifdef DEPTH_GRADIENT
float z=.5+position.y*.27+position.x*.19;
#else
float z=.25;
#endif
v.position=float4(position,z,1);v.color=color+float4(eye*0.1,0,0,0);return v;}
#elif defined(MRT_DEPTH)
struct Out {float4 c0:SV_Target0;float4 c1:SV_Target1;float4 c2:SV_Target2;float4 c3:SV_Target3;
 float4 c4:SV_Target4;float4 c5:SV_Target5;float4 c6:SV_Target6;float4 c7:SV_Target7;float z:SV_Depth;};
Out main(V v){v=LogicalRaster(v);Out o;o.c0=o.c1=o.c2=o.c3=o.c4=o.c5=o.c6=o.c7=v.color;
 uint w,h;Source.GetDimensions(w,h);
 o.z=.1+Source.Load(int3(uint2(v.position.xy),0)).r*.01+
 ScreenSpaceShadows::ScreenSpaceShadowsTexture.Load(int3(uint2(v.position.xy),0))*.01+
 (abs(SharedData::BufferDim.x-w)>.1?.5:0);return o;}
#elif defined(DEPTH_ONLY)
void main(V v){if(v.color.g < 0.3)discard;}
#elif defined(DERIVATIVE_TEST)
float4 main(V v):SV_Target {
 v=LogicalRaster(v);float2 local=v.position.xy;
#ifndef AFW_COMPACT_EYE
 local.x-=floor(local.x/(SharedData::BufferDim.x*.5))*(SharedData::BufferDim.x*.5);
#endif
 float value=frac(local.x*local.x*.001+local.y*local.y*.003);
 return float4(.5+ddx_fine(value),.5+ddy_fine(value),v.color.z,1);
}
#else
float4 main(V v):SV_Target {v=LogicalRaster(v);uint w,h;Source.GetDimensions(w,h);
 if(abs(SharedData::BufferDim.x-w)>0.1)return float4(1,0,1,1);
 return Source.Load(int3(uint2(v.position.xy),0))*0.5+v.color*0.4+ScreenSpaceShadows::ScreenSpaceShadowsTexture.Load(int3(uint2(v.position.xy),0))*0.1;}
#endif
)";
static afw_compact_trial::Program Program(ID3D11Device* d,bool vertex,Ptr<ID3D11DeviceChild>& native,bool depthOnly=false,bool mrtDepth=false,bool phase=false,bool derivatives=false,bool coordinates=false,bool depthGradient=false){
    afw_compact_trial::Program p;Includes inc;std::vector<D3D_SHADER_MACRO> defs;if(vertex)defs.push_back({"VSHADER","1"});if(depthOnly)defs.push_back({"DEPTH_ONLY","1"});if(mrtDepth)defs.push_back({"MRT_DEPTH","1"});
    if(coordinates)defs.push_back({"AFW_NATIVE_COORDINATES","1"});p.nativeRasterCoordinates=coordinates;
    if(depthGradient)defs.push_back({"DEPTH_GRADIENT","1"});
    if(phase)defs.push_back({"AFW_PHASE_PROBE","1"});if(derivatives)defs.push_back({"DERIVATIVE_TEST","1"});p.probeRasterPhase=phase;
    auto code=Compile(inc,source,-1,defs,vertex?"vs_5_0":"ps_5_0");p.original.assign(Bytes(code.Get()).begin(),Bytes(code.Get()).end());
    if(vertex){Ptr<ID3D11VertexShader> s;HR(d->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&s),"vertex");native=s;}
    else{Ptr<ID3D11PixelShader> s;HR(d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&s),"pixel");native=s;}
    afw_compact_shader::Key key;key.stage=vertex?afw_compact_shader::Stage::Vertex:afw_compact_shader::Stage::Pixel;
    Check(afw_compact_shader::Hash(p.original,key.nativeCode),"hash");key.sourceTree=key.recipe=key.compiler=key.nativeCode;
    for(unsigned eye=0;eye<2;++eye){auto c=Compile(inc,source,int(eye),defs,vertex?"vs_5_0":"ps_5_0");p.cameras[eye]={key,eye,{Bytes(c.Get()).begin(),Bytes(c.Get()).end()}};}
    return p;
}
static void NativeDepthInputTests(ID3D11Device* d,ID3D11DeviceContext* c){
    for(bool sharedAtlas:{false,true}){
    using afw_compact_trial::NativeDepthInputs;
    using afw_compact_trial::SceneComparison;
    D3D11_TEXTURE2D_DESC td{};td.Width=14;td.Height=5;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
    auto image=[&](){Ptr<ID3D11Texture2D> p;HR(d->CreateTexture2D(&td,nullptr,&p),"input depth fixture");return p;};
    auto root=image(),copy=image(),chained=image(),unknown=image();std::array<Ptr<ID3D11Texture2D>,2> owned{image(),image()};
    if(sharedAtlas)owned[1]=owned[0];
    auto clear=[&](ID3D11Texture2D* p,float value,UINT8 stencil){D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
        vd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        Ptr<ID3D11DepthStencilView> v;HR(d->CreateDepthStencilView(p,&vd,&v),"input depth clear view");
        c->ClearDepthStencilView(v.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,value,stencil);};
    auto view=[&](ID3D11Texture2D* p,DXGI_FORMAT format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS){
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};vd.Format=format;vd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;vd.Texture2D.MipLevels=1;
        Ptr<ID3D11ShaderResourceView> v;HR(d->CreateShaderResourceView(p,&vd,&v),"input depth shader view");return v;};
    clear(root.Get(),1,0);clear(owned[0].Get(),.25f,7);clear(owned[1].Get(),.75f,21);
    auto rv=view(root.Get()),cv=view(copy.Get()),sv=view(copy.Get(),DXGI_FORMAT_X24_TYPELESS_G8_UINT),chainView=view(chained.Get());
    NativeDepthInputs inputs;
    Check(inputs.Prepare(c,rv.Get(),root.Get(),owned,1),"owned root snapshot");
    for(UINT eye=0;eye<2;++eye)Check(SceneComparison::Compare(c,afw_compact_trial::Texture(inputs.Resolve(rv.Get(),eye)).Get(),owned[eye].Get())["changedBytes"]==0,"root SRV derives only from owned pixels");
    Check(inputs.Prepare(c,rv.Get(),root.Get(),owned,1)&&inputs.Report()["rootRefreshes"]==1,"same depth revision reused");
    afw_native_resource::Operation op;op.kind=afw_native_resource::Kind::Copy;op.source=root.Get();op.destination=copy.Get();
    inputs.Operation(c,op,root.Get(),owned,1,true);
    Check(inputs.Prepare(c,cv.Get(),root.Get(),owned,1)&&inputs.Prepare(c,sv.Get(),root.Get(),owned,1),"owned copy supports depth and stencil views");
    auto before=afw_compact_trial::Scratch(d,owned[0].Get());c->CopyResource(before.Get(),owned[0].Get());
    clear(owned[0].Get(),.5f,31);clear(owned[1].Get(),.625f,45);
    Check(inputs.Prepare(c,rv.Get(),root.Get(),owned,2),"new root revision refreshed");
    Check(SceneComparison::Compare(c,afw_compact_trial::Texture(inputs.Resolve(rv.Get(),0)).Get(),owned[0].Get())["changedBytes"]==0,"new root pixels used");
    Check(SceneComparison::Compare(c,afw_compact_trial::Texture(inputs.Resolve(cv.Get(),0)).Get(),before.Get())["changedBytes"]==0,"earlier copy stays at its own producer point");
    op.source=copy.Get();op.destination=chained.Get();inputs.Operation(c,op,root.Get(),owned,2,true);
    Check(inputs.Prepare(c,chainView.Get(),root.Get(),owned,2),"chained owned copy");
    Check(SceneComparison::Compare(c,afw_compact_trial::Texture(inputs.Resolve(chainView.Get(),0)).Get(),before.Get())["changedBytes"]==0,"copy chain retains source revision");
    op.source=root.Get();op.destination=copy.Get();inputs.Operation(c,op,root.Get(),owned,2,true);
    Check(SceneComparison::Compare(c,afw_compact_trial::Texture(inputs.Resolve(cv.Get(),0)).Get(),owned[0].Get())["changedBytes"]==0,"existing SRV sees overwritten owned copy");
    Check(inputs.Report()["copyEvents"]==3&&inputs.Report()["nativeDepthImports"]==0,"copy accounting has no native import");
    const auto physical=sharedAtlas?1u:2u;
    Check(inputs.Report()["allocatedSnapshots"]==3&&inputs.Report()["physicalImages"]==3*physical&&
        inputs.Report()["sharedSnapshots"]==(sharedAtlas?3:0)&&
        inputs.Report()["allocationBytes"]==uint64_t(td.Width)*td.Height*4*3*physical&&
        inputs.Report()["textureCopies"]==5*physical&&inputs.Report()["copiedBytes"]==uint64_t(td.Width)*td.Height*4*5*physical,
        "snapshot allocations and copies follow actual source layout");
    Check((inputs.Resolve(cv.Get(),0)==inputs.Resolve(cv.Get(),1))==sharedAtlas,
        "shared snapshots expose the same owned SRV for each eye");
    NativeDepthInputs direct;
    Check(direct.Prepare(c,rv.Get(),root.Get(),owned,2,true),"qualified root borrows owned depth");
    for(UINT eye=0;eye<2;++eye)Check(afw_compact_trial::Texture(direct.Resolve(rv.Get(),eye))==owned[eye],
        "borrowed view references owned atlas without copying");
    Check(direct.Report()["textureCopies"]==0&&direct.Report()["allocationBytes"]==0,
        "read-only root borrowing needs no snapshot storage");
    Check(direct.Prepare(c,rv.Get(),root.Get(),owned,3),"ordinary root reader still snapshots");
    Check(afw_compact_trial::Texture(direct.Resolve(rv.Get(),0))!=owned[0]&&direct.Report()["rootRefreshes"]==1,
        "switching reader mode rebuilds its shader view");
    Check(direct.Prepare(c,rv.Get(),root.Get(),owned,3,true)&&
        afw_compact_trial::Texture(direct.Resolve(rv.Get(),0))==owned[0],"switching back restores direct owned view");
    D3D11_DEPTH_STENCIL_VIEW_DESC borrowedDS{};borrowedDS.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;
    borrowedDS.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    Ptr<ID3D11DepthStencilView> writable;HR(d->CreateDepthStencilView(owned[0].Get(),&borrowedDS,&writable),"borrow writable DSV");
    c->OMSetRenderTargets(0,nullptr,writable.Get());NativeDepthInputs writableBorrow;
    Check(!writableBorrow.Prepare(c,rv.Get(),root.Get(),owned,3,true)&&
        writableBorrow.Report()["failure"]=="input_depth_borrow_writable_binding","direct root rejects a writable DSV alias");
    borrowedDS.Flags=D3D11_DSV_READ_ONLY_DEPTH|D3D11_DSV_READ_ONLY_STENCIL;
    Ptr<ID3D11DepthStencilView> readonly;HR(d->CreateDepthStencilView(owned[0].Get(),&borrowedDS,&readonly),"borrow readonly DSV");
    c->OMSetRenderTargets(0,nullptr,readonly.Get());NativeDepthInputs safeBorrow;
    Check(safeBorrow.Prepare(c,rv.Get(),root.Get(),owned,3,true),"direct root allows read-only DSV alias");
    c->OMSetRenderTargets(0,nullptr,nullptr);
    using afw_compact_trial::DepthStream;
    Check(DepthStream::RasterDepthTests(nullptr),"unknown depth state remains conservative");
    for(UINT test=0;test<3;++test){
        D3D11_DEPTH_STENCIL_DESC ds{};ds.DepthEnable=test==1;ds.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;ds.StencilEnable=test==2;
        ds.FrontFace=ds.BackFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_COMPARISON_ALWAYS};
        Ptr<ID3D11DepthStencilState> state;HR(d->CreateDepthStencilState(&ds,&state),"depth test state");
        c->OMSetDepthStencilState(state.Get(),0);
        Check(DepthStream::RasterDepthTests(c)==(test!=0),"read-only tests still require geometry depth");
    }
    c->OMSetDepthStencilState(nullptr,0);Check(DepthStream::RasterDepthTests(c),"default depth state requires synchronization");
    // Copies use the one root revision domain, including chains. Only a new
    // version needs physical transfer; existing views keep their identity.
    inputs.Operation(c,op,root.Get(),owned,2,true); // root -> copy, already v2
    op.source=copy.Get();op.destination=chained.Get();inputs.Operation(c,op,root.Get(),owned,2,true);
    inputs.Operation(c,op,root.Get(),owned,2,true); // repeat the updated chain
    op.source=root.Get();inputs.Operation(c,op,root.Get(),owned,2,true); // same version, other source
    Check(inputs.Report()["copyEvents"]==7&&inputs.Report()["reusedCopyEvents"]==3&&
        inputs.Report()["textureCopies"]==6*physical,"same-version copies skip physical transfers");
    for(UINT eye=0;eye<2;++eye)Check(SceneComparison::Compare(c,
        afw_compact_trial::Texture(inputs.Resolve(chainView.Get(),eye)).Get(),owned[eye].Get())["changedBytes"]==0,
        "updated copy chain stays exact after repeated copies");
    NativeDepthInputs invalidCached;op.source=root.Get();op.destination=copy.Get();
    invalidCached.Operation(c,op,root.Get(),owned,2,true);
    invalidCached.Operation(c,op,root.Get(),{},2,true);
    Check(invalidCached.Failed(),"cached revision never bypasses source validation");
    NativeDepthInputs changedLayout;Check(changedLayout.Prepare(c,rv.Get(),root.Get(),owned,2),"layout identity fixture");
    auto changed=owned;changed[1]=sharedAtlas?image():owned[0];
    Check(!changedLayout.Prepare(c,rv.Get(),root.Get(),changed,3)&&
        changedLayout.Report()["failure"]=="input_depth_layout_changed","snapshot layout cannot change within its lifetime");
    NativeDepthInputs nativeSource;
    Check(!nativeSource.Prepare(c,rv.Get(),root.Get(),{root,root},2)&&
        nativeSource.Report()["failure"]=="input_depth_native_source","native depth cannot seed a private snapshot");
    NativeDepthInputs rejected;auto uv=view(unknown.Get());
    Check(!rejected.Prepare(c,uv.Get(),root.Get(),owned,2),"unowned depth input rejected");
    NativeDepthInputs early;op.source=root.Get();op.destination=copy.Get();early.Operation(c,op,root.Get(),owned,0,false);
    Check(!early.Failed()&&early.Report()["deferredCopies"]==1&&early.Report()["copyEvents"]==0,
        "pre-clear history copy stays unowned without stopping later producers");
    early.Operation(c,op,root.Get(),owned,0,false);
    op.source=copy.Get();op.destination=chained.Get();early.Operation(c,op,root.Get(),owned,0,false);
    Check(!early.Failed()&&early.Report()["pendingCopies"]==2,"uninitialized copy lineage remains unreadable");
    op.source=root.Get();op.destination=copy.Get();early.Operation(c,op,root.Get(),owned,3,true);
    Check(early.Prepare(c,cv.Get(),root.Get(),owned,3),"complete current-frame copy supersedes pre-clear history");
    for(UINT eye=0;eye<2;++eye)Check(SceneComparison::Compare(c,afw_compact_trial::Texture(early.Resolve(cv.Get(),eye)).Get(),owned[eye].Get())["changedBytes"]==0,
        "recovered history destination contains exact independent pixels");
    Check(!early.Resolve(chainView.Get(),0),"recovering source does not retroactively initialize its earlier copy");
    op.source=copy.Get();op.destination=chained.Get();early.Operation(c,op,root.Get(),owned,3,true);
    Check(early.Prepare(c,chainView.Get(),root.Get(),owned,3)&&early.Report()["pendingCopies"]==0&&
        early.Report()["resolvedDeferredCopies"]==2,"observed recopy recovers the chained destination");
    op.source=root.Get();op.destination=copy.Get();early.Operation(c,op,root.Get(),owned,0,false);
    Check(!early.Resolve(cv.Get(),0)&&early.Resolve(chainView.Get(),0),"invalid overwrite revokes only the overwritten view");
    early.Operation(c,op,root.Get(),owned,4,true);
    Check(early.Prepare(c,cv.Get(),root.Get(),owned,4)&&early.Resolve(cv.Get(),0),"cached view recovers only after complete valid overwrite");
    NativeDepthInputs invalidRead;invalidRead.Operation(c,op,root.Get(),owned,0,false);
    Check(!invalidRead.Prepare(c,cv.Get(),root.Get(),owned,4)&&invalidRead.Failed()&&
        invalidRead.Report()["failure"]=="input_depth_before_producer","reading unresolved pre-clear history is rejected");
    op.kind=afw_native_resource::Kind::ClearDepth;op.view=nullptr;op.source=nullptr;op.destination=copy.Get();
    inputs.Operation(c,op,root.Get(),owned,2,true);Check(inputs.Failed()&&!inputs.Resolve(cv.Get(),0),"external write invalidates all sampled ownership");
    }
}
int main(int argc,char** argv)try{
    Check(argc==3||argc==4,"hardware|warp report [r32]");bool r32=argc==4;bool warp=std::string(argv[1])=="warp";
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug queue");
    SelectedEyeHistoryTests(d.Get(),c.Get());
    std::set<UINT64> intentionalDepthOnlyNotices;
    auto ownedDraw=[&](auto& owned,const auto& rules,const auto& programs,const auto& state,const auto& command,const auto& reader){
        const auto first=info->GetNumStoredMessages();
        owned.Draw(c.Get(),rules,programs,state,command,reader);
        // A depth-only replay intentionally discards the original PS color
        // outputs. Accept that specific notice only inside this call; all
        // other warnings and every message outside the scope still fail.
        for(auto i=first;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);
            std::vector<uint8_t> bytes(size);auto message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
            HR(info->GetMessage(i,message,&size),"depth-only diagnostic");
            if(message->ID==D3D11_MESSAGE_ID_DEVICE_DRAW_RENDERTARGETVIEW_NOT_SET)intentionalDepthOnlyNotices.insert(i);
        }
    };
    AttributionTests(d.Get(),c.Get());
    PhaseOutputs(d.Get(),c.Get(),r32);
    NativeWaterRasterTests(d.Get(),c.Get(),r32);
    NativeWaterControlTests(d.Get(),c.Get());
    NativeReflectionTests(d.Get(),c.Get());
    if(!r32)NativeDepthInputTests(d.Get(),c.Get());
    Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"query guard");
    Ptr<ID3D11DeviceChild> nv,np;auto vs=Program(d.Get(),true,nv),ps=Program(d.Get(),false,np);
    Ptr<ID3D11VertexShader> v;Ptr<ID3D11PixelShader> p;HR(nv.As(&v),"cast VS");HR(np.As(&p),"cast PS");
    const std::array<D3D11_INPUT_ELEMENT_DESC,2> elements{{{"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,1,0,D3D11_INPUT_PER_INSTANCE_DATA,2}}};
    Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(elements.data(),2,vs.original.data(),vs.original.size(),&layout),"layout");
    std::array<afw_input_layout::Element,2> meta{};for(unsigned i=0;i<2;++i){strcpy_s(meta[i].semantic,elements[i].SemanticName);meta[i].format=elements[i].Format;meta[i].slot=elements[i].InputSlot;meta[i].classification=elements[i].InputSlotClass;meta[i].step=elements[i].InstanceDataStepRate;}
    HR(layout->SetPrivateData(afw_input_layout::Layout,sizeof(meta),meta.data()),"metadata");
    auto buffer=[&](const void* data,UINT size,UINT flags){D3D11_BUFFER_DESC desc{};desc.ByteWidth=size;desc.BindFlags=flags;D3D11_SUBRESOURCE_DATA init{data};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&desc,&init,&b),"buffer");return b;};
    const float vertices[]{-1,-0.8f,0,0.8f,1,-0.8f};std::array<F4,6> colors{};colors[3]={0.3f,0.6f,0.2f,1};colors[4]={0.6f,0.2f,0.4f,1};
    auto vb=buffer(vertices,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER),ib=buffer(colors.data(),sizeof(colors),D3D11_BIND_VERTEX_BUFFER);
    const float dims[]{98,27,1.f/98,1.f/27};auto cb=buffer(dims,sizeof(dims),D3D11_BIND_CONSTANT_BUFFER);afw_compact_shader::Bytes cpu(sizeof(dims));memcpy(cpu.data(),dims,sizeof(dims));
    const float placement[]{0,1,-.5f,.5f};auto vr=buffer(placement,sizeof(placement),D3D11_BIND_CONSTANT_BUFFER);
    afw_compact_shader::Bytes vrCPU(sizeof(placement));memcpy(vrCPU.data(),placement,sizeof(placement));
    D3D11_TEXTURE2D_DESC td{};td.Width=98;td.Height=27;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    Ptr<ID3D11Texture2D> root,color,depth;std::vector<uint32_t> pixels(98*27);for(unsigned y=0;y<27;++y)for(unsigned x=0;x<98;++x)pixels[y*98+x]=0xff000000u|x*2|(y*8<<8);
    D3D11_SUBRESOURCE_DATA init{pixels.data(),98*4};HR(d->CreateTexture2D(&td,&init,&root),"root");HR(d->CreateTexture2D(&td,nullptr,&color),"color");
    auto shadowDesc=td;shadowDesc.Format=DXGI_FORMAT_R8_UNORM;shadowDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    std::vector<uint8_t> mask(98*27);for(unsigned y=0;y<27;++y)for(unsigned x=0;x<98;++x)mask[y*98+x]=uint8_t(x<49?32:192);
    D3D11_SUBRESOURCE_DATA maskInit{mask.data(),98};Ptr<ID3D11Texture2D> shadow;HR(d->CreateTexture2D(&shadowDesc,&maskInit,&shadow),"shadow mask");
    Ptr<ID3D11ShaderResourceView> shadowView;HR(d->CreateShaderResourceView(shadow.Get(),nullptr,&shadowView),"shadow view");
    td.Format=r32?DXGI_FORMAT_R32_TYPELESS:DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;HR(d->CreateTexture2D(&td,nullptr,&depth),"depth");
    Ptr<ID3D11RenderTargetView> rt;HR(d->CreateRenderTargetView(color.Get(),nullptr,&rt),"RTV");Ptr<ID3D11ShaderResourceView> srv;HR(d->CreateShaderResourceView(root.Get(),nullptr,&srv),"SRV");
    D3D11_DEPTH_STENCIL_VIEW_DESC zd{};zd.Format=r32?DXGI_FORMAT_D32_FLOAT:DXGI_FORMAT_D24_UNORM_S8_UINT;zd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;Ptr<ID3D11DepthStencilView> ds;HR(d->CreateDepthStencilView(depth.Get(),&zd,&ds),"DSV");
    std::vector<afw_native_targets::Slot> slots;for(auto [kind,id,t]:{std::tuple{afw_native_targets::Kind::Color,1u,root.Get()},std::tuple{afw_native_targets::Kind::Color,2u,color.Get()},std::tuple{afw_native_targets::Kind::Depth,0u,depth.Get()}}){D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);slots.push_back({kind,id,t,desc});}
    afw_compact_trial::Rules rules;rules.width=98;rules.height=27;rules.keys={{{0,1},DXGI_FORMAT_R8G8B8A8_UNORM},{{0,2},DXGI_FORMAT_R8G8B8A8_UNORM},{{1,0},r32?DXGI_FORMAT_R32_TYPELESS:DXGI_FORMAT_R24G8_TYPELESS}};
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");c->RSSetState(raster.Get());
    auto bind=[&]{c->IASetInputLayout(layout.Get());ID3D11Buffer* bs[]{vb.Get(),ib.Get()};UINT strides[]{8,16},offsets[]{0,0};c->IASetVertexBuffers(0,2,bs,strides,offsets);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(v.Get(),nullptr,0);c->PSSetShader(p.Get(),nullptr,0);auto b=cb.Get();c->PSSetConstantBuffers(5,1,&b);auto r=rt.Get();c->OMSetRenderTargets(1,&r,ds.Get());auto s=srv.Get();c->PSSetShaderResources(0,1,&s);auto sh=shadowView.Get();c->PSSetShaderResources(45,1,&sh);D3D11_VIEWPORT view{0,0,98,27,0,1};c->RSSetViewports(1,&view);};
    bind();const float clear[]{0.04f,0.08f,0.12f,1};c->ClearRenderTargetView(rt.Get(),clear);c->ClearDepthStencilView(ds.Get(),r32?D3D11_CLEAR_DEPTH:(D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL),1,7);
    JSON state={{"kind","raster"},{"vs",{{"bindings",JSON::array()}}},{"ps",{{"bindings",JSON::array({{{"type",2},{"slot",0}},{{"type",2},{"slot",45}}})}}}};
    JSON command={{"kind",3},{"count",3},{"instances",4},{"start",0},{"base",0},{"firstInstance",3}};
    auto vrRaw=vr.Get();c->VSSetConstantBuffers(13,1,&vrRaw);
    auto reader=[&](ID3D11Buffer* b)->const afw_compact_shader::Bytes*{return b==cb.Get()?&cpu:b==vr.Get()?&vrCPU:nullptr;};
    auto originalColor=afw_compact_trial::Scratch(d.Get(),color.Get()),originalDepth=afw_compact_trial::Scratch(d.Get(),depth.Get());
    c->CopyResource(originalColor.Get(),color.Get());c->CopyResource(originalDepth.Get(),depth.Get());
    afw_compact_trial::Draw draw;Check(draw.Issue(c.Get(),rules,slots,vs,ps,state,command,reader,1,1000000),draw.failure.c_str());
    Ptr<ID3D11DeviceChild> phaseNative;auto phasePS=Program(d.Get(),false,phaseNative,false,false,true);
    Check(phasePS.original==ps.original,"phase prologue leaves native bytecode unchanged");
    afw_compact_trial::Draw phaseDraw;
    if(!phaseDraw.Issue(c.Get(),rules,slots,vs,phasePS,state,command,reader,2,1000000))throw std::runtime_error("phase draw: "+phaseDraw.failure);
    Check(afw_native_mirror::ImageComparison::Compare(c.Get(),originalColor.Get(),color.Get())["changedBytes"]==0,"native color unchanged before original");
    Check(afw_native_mirror::ImageComparison::Compare(c.Get(),originalDepth.Get(),depth.Get())["changedBytes"]==0,"native depth unchanged before original");
    Ptr<ID3D11InputLayout> restored;c->IAGetInputLayout(&restored);Check(restored==layout,"native layout restored");
    Ptr<ID3D11Buffer> restoredCB;c->PSGetConstantBuffers(5,1,&restoredCB);Check(restoredCB==cb,"native CB restored");
    Ptr<ID3D11PixelShader> restoredPS;c->PSGetShader(&restoredPS,nullptr,nullptr);Check(restoredPS==p,"native PS restored");
    c->DrawInstanced(3,4,0,3);auto comparisons=draw.Compare(c.Get());
    {std::ofstream debug(std::string(argv[2])+".debug.json");debug<<comparisons.dump(2);}
    for(const auto& eye:comparisons){for(const auto& image:eye["images"])Check(image.at("available")&&image.at("changedBytes")==0,"compact pixels equal native eye");
        Check(eye["images"][0]["nativeDrawWork"]["changedPixels"].get<unsigned>()>0,"nonempty draw witness");}
    for(const auto& eye:phaseDraw.Compare(c.Get()))for(const auto& image:eye["images"])
        Check(image.at("available")&&image.at("changedBytes")==0,"phase probe preserves color loads, depth and stencil");
    // A derivative-sensitive shader is different at origin zero for the odd
    // right eye, but exact after the output shift + logical-position prologue.
    Ptr<ID3D11DeviceChild> derivativeNative,derivativePhaseNative;
    auto derivative=Program(d.Get(),false,derivativeNative,false,false,false,true);
    auto derivativePhase=Program(d.Get(),false,derivativePhaseNative,false,false,true,true);
    Check(derivative.original==derivativePhase.original,"same native derivative shader");
    Ptr<ID3D11PixelShader> derivativeShader;HR(derivativeNative.As(&derivativeShader),"derivative PS");
    c->PSSetShader(derivativeShader.Get(),nullptr,0);
    c->ClearRenderTargetView(rt.Get(),clear);c->ClearDepthStencilView(ds.Get(),r32?D3D11_CLEAR_DEPTH:(D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL),1,7);
    auto derivativeState=state;derivativeState["ps"]["bindings"]=JSON::array();
    afw_compact_trial::Draw zeroGrid,matchedGrid;
    if(!zeroGrid.Issue(c.Get(),rules,slots,vs,derivative,derivativeState,command,reader,3,1000000))throw std::runtime_error("zero grid: "+zeroGrid.failure);
    if(!matchedGrid.Issue(c.Get(),rules,slots,vs,derivativePhase,derivativeState,command,reader,4,1000000))throw std::runtime_error("matched grid: "+matchedGrid.failure);
    c->DrawInstanced(3,4,0,3);auto zeroImages=zeroGrid.Compare(c.Get()),matchedImages=matchedGrid.Compare(c.Get());
    Check(zeroImages[1]["images"][0]["changedPixels"].get<unsigned>()>0,"odd-grid negative control");
    for(const auto& eye:matchedImages)for(const auto& image:eye["images"])
        Check(image.at("available")&&image.at("changedBytes")==0,"phase-aligned derivatives exact");
    bind();
    // Missing CPU upload, unowned equal-size output, odd instance count and
    // active query must reject before issuing a compact draw.
    unsigned negatives=0,scissorCases=0;
    {D3D11_DEPTH_STENCIL_DESC dd{};Ptr<ID3D11DepthStencilState> z;HR(d->CreateDepthStencilState(&dd,&z),"no-write depth");
        D3D11_BLEND_DESC bd{};Ptr<ID3D11BlendState> b;HR(d->CreateBlendState(&bd,&b),"no-write blend");
        c->OMSetDepthStencilState(z.Get(),0);c->OMSetBlendState(b.Get(),nullptr,~0u);afw_compact_trial::Draw x;
        Check(!x.Issue(c.Get(),rules,slots,vs,ps,state,command,reader,2,1000000)&&x.failure=="no_image_writes","no-write draw excluded");
        c->OMSetDepthStencilState(nullptr,0);c->OMSetBlendState(nullptr,nullptr,~0u);++negatives;}
    {afw_compact_trial::Draw x;Check(!x.Issue(c.Get(),rules,slots,vs,ps,state,command,[](ID3D11Buffer*)->const afw_compact_shader::Bytes*{return nullptr;},2,1000000)&&x.failure=="fresh_dimensions_upload","missing upload");++negatives;}
    {auto bad=rules;bad.keys.erase({0,2});afw_compact_trial::Draw x;Check(!x.Issue(c.Get(),bad,slots,vs,ps,state,command,reader,2,1000000)&&x.failure=="unqualified_output","unowned output");++negatives;}
    {auto bad=command;bad["instances"]=3;afw_compact_trial::Draw x;Check(!x.Issue(c.Get(),rules,slots,vs,ps,state,bad,reader,2,1000000)&&x.failure=="stereo_pair","odd count");++negatives;}
    {afw_compact_resources::Allocation a;Check(!afw_compact_trial::ShadowInput(ps,44,shadowView.Get(),rules,a)&&
        !afw_compact_trial::ShadowInput(ps,45,srv.Get(),rules,a),"shadow slot and format contract");++negatives;}
    {D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION,0};Ptr<ID3D11Query> q;HR(d->CreateQuery(&qd,&q),"query");c->Begin(q.Get());afw_compact_trial::Draw x;Check(!x.Issue(c.Get(),rules,slots,vs,ps,state,command,reader,2,1000000)&&x.failure=="query_active_or_unknown","query exclusion");c->End(q.Get());++negatives;}
    // Connected producer: two live depth draws, alpha discard, a depth copy,
    // then the real color consumer. Unknown writers poison the provenance;
    // a partial clear or a new frame must never silently repair it.
    Ptr<ID3D11DeviceChild> nd;auto depthProgram=Program(d.Get(),false,nd,true);
    Ptr<ID3D11PixelShader> depthPS;HR(nd.As(&depthPS),"depth PS");
    auto vh=afw_compact_shader::Hex(vs.cameras[0].key.nativeCode),dh=afw_compact_shader::Hex(depthProgram.cameras[0].key.nativeCode);
    std::map<std::string,afw_compact_trial::Program> depthPrograms{{vh,vs},{dh,depthProgram}};
    JSON depthState={{"kind","raster"},{"vs",{{"sha256",vh},{"bindings",JSON::array()}}},
        {"ps",{{"sha256",dh},{"bindings",JSON::array()}}}};
    Ptr<ID3D11Texture2D> copyDepth;HR(d->CreateTexture2D(&td,nullptr,&copyDepth),"copied depth");
    slots.push_back({afw_native_targets::Kind::Depth,7,copyDepth,td});rules.keys[{1,7}]=td.Format;
    afw_compact_trial::DepthStream stream;Check(stream.Begin(c.Get(),rules,slots,71),"stream begin");
    Check(!stream.Get(depth.Get(),0),"no invented initial depth");
    afw_native_resource::Operation clearDepth{afw_native_resource::Kind::ClearDepth};float farDepth=1;
    clearDepth.view=ds.Get();clearDepth.data=&farDepth;clearDepth.x=7;
    clearDepth.flags=r32?D3D11_CLEAR_DEPTH:D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL;
    auto resetDepth=[&]{c->CopyResource(originalDepth.Get(),depth.Get());stream.Operation(c.Get(),rules,slots,clearDepth);
        Check(afw_native_mirror::ImageComparison::Compare(c.Get(),originalDepth.Get(),depth.Get())["changedBytes"]==0,"stream clear preserves native depth");
        c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);};
    resetDepth();Check(stream.Get(depth.Get(),0)&&stream.Get(depth.Get(),1),"observed full clear");
    c->OMSetRenderTargets(0,nullptr,ds.Get());c->PSSetShader(depthPS.Get(),nullptr,0);
    for(unsigned i=0;i<2;++i){c->CopyResource(originalDepth.Get(),depth.Get());stream.Draw(c.Get(),rules,slots,depthPrograms,depthState,command,reader);
        Check(afw_native_mirror::ImageComparison::Compare(c.Get(),originalDepth.Get(),depth.Get())["changedBytes"]==0,"stream draw preserves native depth");
        c->DrawInstanced(3,4,0,3);}
    Check(stream.Report()["draws"]==2&&stream.Report()["preparedDrawLayouts"]==1,"two depth draws reuse prepared state");
    auto noPixel=depthState;noPixel["ps"]=nullptr;c->PSSetShader(nullptr,nullptr,0);
    stream.Draw(c.Get(),rules,slots,depthPrograms,noPixel,command,reader);c->DrawInstanced(3,4,0,3);
    Check(stream.Report()["draws"]==3&&stream.Report()["preparedDrawLayouts"]==2,"native null PS preserved by depth stream");
    afw_native_resource::Operation copyOp{afw_native_resource::Kind::Copy};copyOp.source=depth.Get();copyOp.destination=copyDepth.Get();
    stream.Operation(c.Get(),rules,slots,copyOp);c->CopyResource(copyDepth.Get(),depth.Get());
    for(unsigned eye=0;eye<2;++eye){Check(stream.Get(copyDepth.Get(),eye),"copy provenance");
        auto ref=afw_compact_trial::Scratch(d.Get(),stream.Get(depth.Get(),eye));
        Check(afw_compact_trial::Crop(c.Get(),depth.Get(),ref.Get(),eye),"stream reference crop");
        Check(afw_native_mirror::ImageComparison::Compare(c.Get(),ref.Get(),stream.Get(copyDepth.Get(),eye))["changedBytes"]==0,"connected depth and stencil exact");}
    bind();c->ClearRenderTargetView(rt.Get(),clear);
    D3D11_DEPTH_STENCIL_DESC eq{};eq.DepthEnable=TRUE;eq.DepthFunc=D3D11_COMPARISON_EQUAL;eq.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    Ptr<ID3D11DepthStencilState> equal;HR(d->CreateDepthStencilState(&eq,&equal),"stream equal");c->OMSetDepthStencilState(equal.Get(),0);
    afw_compact_trial::Draw linked;Check(linked.Issue(c.Get(),rules,slots,vs,ps,state,command,reader,72,1000000,&stream),linked.failure.c_str());
    c->DrawInstanced(3,4,0,3);auto linkedResult=linked.Compare(c.Get());
    for(const auto& eye:linkedResult){Check(eye["images"][0]["nativeDrawWork"]["changedPixels"].get<unsigned>()>0,"connected color exercised");
        for(const auto& im:eye["images"])Check(im["available"]&&im["changedBytes"]==0,"connected EQUAL color exact");}
    // Terrain-style mixed depth/G-buffer producer: all eight MRTs stay
    // private, while SV_Depth contributes to the persistent compact image.
    Ptr<ID3D11DeviceChild> mrtNative;auto mrtProgram=Program(d.Get(),false,mrtNative,false,true);
    Ptr<ID3D11PixelShader> mrtPS;HR(mrtNative.As(&mrtPS),"MRT depth PS");
    const auto mh=afw_compact_shader::Hex(mrtProgram.cameras[0].key.nativeCode);depthPrograms.emplace(mh,mrtProgram);
    auto mrtState=depthState;mrtState["ps"]["sha256"]=mh;mrtState["ps"]["bindings"]=state["ps"]["bindings"];
    std::array<Ptr<ID3D11Texture2D>,8> mrtImages,mrtBefore;std::array<Ptr<ID3D11RenderTargetView>,8> mrtViews;
    std::array<ID3D11RenderTargetView*,8> mrtRaw{};D3D11_TEXTURE2D_DESC colorDesc{};color->GetDesc(&colorDesc);
    for(unsigned i=0;i<8;++i){HR(d->CreateTexture2D(&colorDesc,nullptr,&mrtImages[i]),"MRT image");
        HR(d->CreateRenderTargetView(mrtImages[i].Get(),nullptr,&mrtViews[i]),"MRT view");
        c->ClearRenderTargetView(mrtViews[i].Get(),clear);mrtBefore[i]=afw_compact_trial::Scratch(d.Get(),mrtImages[i].Get());
        c->CopyResource(mrtBefore[i].Get(),mrtImages[i].Get());mrtRaw[i]=mrtViews[i].Get();
        slots.push_back({afw_native_targets::Kind::Color,10+i,mrtImages[i],colorDesc});rules.keys[{0,10+i}]=colorDesc.Format;}
    c->OMSetRenderTargets(8,mrtRaw.data(),ds.Get());c->PSSetShader(mrtPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
    c->CopyResource(originalDepth.Get(),depth.Get());stream.Draw(c.Get(),rules,slots,depthPrograms,mrtState,command,reader);
    Check(stream.Report()["colorAndDepthDraws"]==1&&stream.Report()["nativeColorInputSeeds"]==2&&stream.Get(depth.Get(),0),"mixed depth/MRT and screen inputs supported");
    const auto seedAudit=stream.Report()["nativeSeedAudit"];
    Check(seedAudit["batches"]==2&&seedAudit["images"].size()==2&&seedAudit["unrecordedBatches"]==0&&
        seedAudit["omittedBindingOccurrences"]==0,"all successful native imports are accounted for");
    bool sawShadow=false,sawColor=false;
    for(const auto& image:seedAudit["images"]){
        Check(image["batches"]==1&&image["bindings"].size()==1,"one copy batch per distinct input image");
        const auto& input=image["bindings"][0]["input"];
        sawShadow|=input["slot"]==45&&input["target"]==45;
        sawColor|=input["slot"]==0&&input["target"]==1;
    }
    Check(sawShadow&&sawColor,"shadow provider and native target imports retain binding identity");
    for(unsigned i=0;i<8;++i)Check(afw_native_mirror::ImageComparison::Compare(c.Get(),mrtBefore[i].Get(),mrtImages[i].Get())["changedBytes"]==0,"all native MRTs preserved");
    Check(afw_native_mirror::ImageComparison::Compare(c.Get(),originalDepth.Get(),depth.Get())["changedBytes"]==0,"native depth preserved by mixed draw");
    {
        Includes inc;
        const std::string sliced=std::string("#define main AFWDepthOriginalMain\n")+source+
            "\n#undef main\nfloat main(V v):SV_Depth{return AFWDepthOriginalMain(v).z;}";
        const std::vector<D3D_SHADER_MACRO> defs{{"MRT_DEPTH","1"}};
        auto nativeSlice=Compile(inc,sliced.c_str(),-1,defs,"ps_5_0");
        auto residualPrograms=depthPrograms;auto& material=residualPrograms.at(mh);
        material.depthOnly.assign(Bytes(nativeSlice.Get()).begin(),Bytes(nativeSlice.Get()).end());
        for(UINT eye=0;eye<2;++eye){auto slice=Compile(inc,sliced.c_str(),int(eye),defs,"ps_5_0");
            material.residualDepthCameras[eye].assign(Bytes(slice.Get()).begin(),Bytes(slice.Get()).end());}
        afw_compact_trial::DepthStream fullMaterial,residualMaterial;
        Check(fullMaterial.Begin(c.Get(),rules,slots,172)&&residualMaterial.Begin(c.Get(),rules,slots,173),"residual streams begin");
        for(auto* value:{&fullMaterial,&residualMaterial})value->Operation(c.Get(),rules,slots,clearDepth);
        D3D11_DEPTH_STENCIL_DESC stencil{};stencil.DepthEnable=TRUE;stencil.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
        stencil.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;stencil.StencilEnable=TRUE;stencil.StencilReadMask=255;stencil.StencilWriteMask=255;
        stencil.FrontFace=stencil.BackFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_REPLACE,D3D11_COMPARISON_ALWAYS};
        Ptr<ID3D11DepthStencilState> writeStencil;HR(d->CreateDepthStencilState(&stencil,&writeStencil),"residual stencil");
        c->OMSetDepthStencilState(writeStencil.Get(),37);
        fullMaterial.Draw(c.Get(),rules,slots,residualPrograms,mrtState,command,reader);
        Check(residualMaterial.DrawMaterialDepth(c.Get(),rules,slots,residualPrograms,mrtState,command,reader),"material depth-only execution");
        for(UINT eye=0;eye<2;++eye)
            Check(afw_native_mirror::ImageComparison::Compare(c.Get(),fullMaterial.Get(depth.Get(),eye),residualMaterial.Get(depth.Get(),eye))["changedBytes"]==0,
                "residual preserves exact translated SV_Depth and stencil");
        Check(residualMaterial.Report()["colorAndDepthDraws"]==0&&residualMaterial.Report()["colorOnlyDraws"]==0,
            "residual writes no duplicate material color");
        Ptr<ID3D11PixelShader> restoredPS;c->PSGetShader(&restoredPS,nullptr,nullptr);Check(restoredPS==mrtPS,"residual restores original pixel shader");
        std::array<ID3D11RenderTargetView*,8> restoredRT{};c->OMGetRenderTargets(8,restoredRT.data(),nullptr);
        for(UINT i=0;i<8;++i){Check(restoredRT[i]==mrtRaw[i],"residual restores all original outputs");if(restoredRT[i])restoredRT[i]->Release();}
        Check(afw_native_mirror::ImageComparison::Compare(c.Get(),originalDepth.Get(),depth.Get())["changedBytes"]==0,"residual cannot modify native depth");
        auto missing=residualPrograms;missing.at(mh).residualDepthCameras[1].clear();
        afw_compact_trial::DepthStream rejected;Check(rejected.Begin(c.Get(),rules,slots,174),"rejected residual begin");
        rejected.Operation(c.Get(),rules,slots,clearDepth);
        Check(!rejected.DrawMaterialDepth(c.Get(),rules,slots,missing,mrtState,command,reader)&&rejected.DrawCount()==0,
            "missing residual camera cannot fall back to full material shading");
        D3D11_BLEND_DESC coverage{};coverage.AlphaToCoverageEnable=TRUE;
        for(auto& target:coverage.RenderTarget)target.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        Ptr<ID3D11BlendState> coverageBlend;HR(d->CreateBlendState(&coverage,&coverageBlend),"residual alpha coverage");
        c->OMSetBlendState(coverageBlend.Get(),nullptr,UINT_MAX);
        afw_compact_trial::DepthStream coverageRejected;Check(coverageRejected.Begin(c.Get(),rules,slots,175),"coverage residual begin");
        coverageRejected.Operation(c.Get(),rules,slots,clearDepth);
        Check(!coverageRejected.DrawMaterialDepth(c.Get(),rules,slots,residualPrograms,mrtState,command,reader)&&coverageRejected.DrawCount()==0,
            "alpha-to-coverage cannot lose its color-dependent coverage");
        c->OMSetBlendState(nullptr,nullptr,UINT_MAX);
        c->OMSetDepthStencilState(nullptr,0);
        auto alphaPrograms=depthPrograms;auto& alpha=alphaPrograms.at(dh);alpha.depthOnly=alpha.original;
        for(UINT eye=0;eye<2;++eye)alpha.residualDepthCameras[eye]=alpha.cameras[eye].bytes;
        afw_compact_trial::DepthStream fullAlpha,residualAlpha,withoutDiscard;
        Check(fullAlpha.Begin(c.Get(),rules,slots,176)&&residualAlpha.Begin(c.Get(),rules,slots,177)&&
            withoutDiscard.Begin(c.Get(),rules,slots,178),"residual discard streams begin");
        for(auto* value:{&fullAlpha,&residualAlpha,&withoutDiscard})value->Operation(c.Get(),rules,slots,clearDepth);
        c->PSSetShader(depthPS.Get(),nullptr,0);
        fullAlpha.Draw(c.Get(),rules,slots,alphaPrograms,depthState,command,reader);
        Check(residualAlpha.DrawMaterialDepth(c.Get(),rules,slots,alphaPrograms,depthState,command,reader),"residual alpha discard draw");
        c->PSSetShader(nullptr,nullptr,0);withoutDiscard.Draw(c.Get(),rules,slots,alphaPrograms,noPixel,command,reader);
        UINT changedWithoutDiscard=0;
        for(UINT eye=0;eye<2;++eye){
            Check(afw_native_mirror::ImageComparison::Compare(c.Get(),fullAlpha.Get(depth.Get(),eye),residualAlpha.Get(depth.Get(),eye))["changedBytes"]==0,
                "residual alpha discard coverage remains exact");
            changedWithoutDiscard+=afw_native_mirror::ImageComparison::Compare(c.Get(),fullAlpha.Get(depth.Get(),eye),withoutDiscard.Get(depth.Get(),eye))["changedBytes"].get<UINT>();
        }
        Check(changedWithoutDiscard>0,"discard fixture detects an incorrectly omitted pixel shader");
        c->PSSetShader(mrtPS.Get(),nullptr,0);
    }
    afw_compact_trial::Draw selectedMRT;
    const std::array<UINT,3> selectedTargets{12,14,17};
    Check(selectedMRT.Issue(c.Get(),rules,slots,vs,mrtProgram,mrtState,command,reader,170,1000000,nullptr,false,selectedTargets),
        selectedMRT.failure.c_str());
    c->DrawInstanced(3,4,0,3);
    const auto selectedResults=selectedMRT.Compare(c.Get());
    for(const auto& eye:selectedResults){
        Check(eye["images"].size()==5,"first color, selected MRTs and depth only");
        for(unsigned n=0;n<4;++n){
            const auto& image=eye["images"][n];
            Check(image["sourceTarget"]["kind"]==0&&image["sourceTarget"]["target"]==(n?selectedTargets[n-1]:10),"selected MRT identity");
            Check(image["available"]&&image["changedBytes"]==0,"selected MRT exact native comparison");
        }
    }
    for(unsigned eye=0;eye<2;++eye){auto ref=afw_compact_trial::Scratch(d.Get(),stream.Get(depth.Get(),eye));
        Check(afw_compact_trial::Crop(c.Get(),depth.Get(),ref.Get(),eye),"mixed reference crop");
        Check(afw_native_mirror::ImageComparison::Compare(c.Get(),ref.Get(),stream.Get(depth.Get(),eye))["changedBytes"]==0,"mixed PS depth reproduced");}
    c->OMSetDepthStencilState(nullptr,0);c->OMSetRenderTargets(0,nullptr,ds.Get());c->PSSetShader(depthPS.Get(),nullptr,0);
    auto unknown=depthState;unknown["ps"]["sha256"]=std::string(64,'0');stream.Draw(c.Get(),rules,slots,depthPrograms,unknown,command,reader);
    Check(!stream.Get(depth.Get(),0)&&stream.Get(copyDepth.Get(),0),"unknown writer invalidates only its current image");
    if(!r32){auto partial=clearDepth;partial.flags=D3D11_CLEAR_STENCIL;stream.Operation(c.Get(),rules,slots,partial);
        Check(!stream.Get(depth.Get(),0),"partial clear cannot recover unknown depth");}
    resetDepth();Check(stream.Get(depth.Get(),0),"full clear recovers depth");
    afw_native_resource::Operation discard{afw_native_resource::Kind::DiscardResource};discard.destination=copyDepth.Get();
    stream.Operation(c.Get(),rules,slots,discard);Check(!stream.Get(copyDepth.Get(),0),"discard invalidates copy");
    Check(stream.Begin(c.Get(),rules,slots,73)&&!stream.Get(depth.Get(),0)&&!stream.Get(copyDepth.Get(),0),"new frame rejects stale depth");
    resetDepth();
    {D3D11_QUERY_DESC desc{D3D11_QUERY_OCCLUSION,0};Ptr<ID3D11Query> query;HR(d->CreateQuery(&desc,&query),"stream query");
        c->Begin(query.Get());stream.Draw(c.Get(),rules,slots,depthPrograms,depthState,command,reader);c->End(query.Get());
        Check(!stream.Get(depth.Get(),0)&&stream.Report()["failures"]["depth_query"]==1,"query cannot count extra connected draws");}
    bind();c->OMSetDepthStencilState(nullptr,0);
    // Restore the previous occluded geometry used by the manifest retry test.
    c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);c->DrawInstanced(3,4,0,3);
    // Exercise the actual manifest/selection/delayed-compare owner too, not
    // only the low-level draw lease. The second call must not duplicate a case.
    const auto assets=std::filesystem::path(std::string(argv[2])+".assets");std::filesystem::create_directories(assets);
    auto asset=[&](const afw_compact_shader::Bytes& bytes,const std::string& name){auto path=std::filesystem::absolute(assets/name);
        std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());f.close();afw_compact_shader::Digest hash{};
        Check(afw_compact_shader::Hash(bytes,hash),"fixture asset hash");return JSON{{"path",path.string()},{"sha256",afw_compact_shader::Hex(hash)}};};
    JSON records=JSON::array();for(const auto& prog:{vs,ps}){const auto& key=prog.cameras[0].key;const auto name=afw_compact_shader::Hex(key.nativeCode);
        records.push_back({{"original",asset(prog.original,name+"-native")},{"stage",unsigned(key.stage)},
            {"recipe",afw_compact_shader::Hex(key.recipe)},{"cameras",{asset(prog.cameras[0].bytes,name+"-0"),asset(prog.cameras[1].bytes,name+"-1")}}});}
    const auto vhash=afw_compact_shader::Hex(vs.cameras[0].key.nativeCode),phash=afw_compact_shader::Hex(ps.cameras[0].key.nativeCode);
    JSON ruleRecords=JSON::array();for(const auto& [key,format]:rules.keys)ruleRecords.push_back({{"kind",key.first},{"target",key.second},{"format",unsigned(format)}});
    JSON job={{"schema",1},{"width",98},{"height",27},{"rules",ruleRecords},{"programs",records},
        {"sourceTree",vhash},{"compiler",vhash},{"cases",JSON::array({{{"vs",vhash},{"ps",phash},{"family","fixture"}}})}};
    job["comparisonPhase"]=3;
    const auto marker=assets/"request.json",trace=assets/"trace.jsonl";{std::ofstream out(marker);out<<job;}
    afw_compact_trial::Trial trial;trial.Initialize(marker,trace);Check(trial.Requested(),"manifest owner requested");
    state["vs"]["sha256"]=vhash;state["ps"]["sha256"]=phash;
    trial.Begin(c.Get(),110,4,slots);trial.Command(c.Get(),state,command,reader);trial.End(c.Get());
    // Existing depth occludes the first sample. It may retry on the next frame,
    // but never spend every slot on the same occluded material in this frame.
    trial.Begin(c.Get(),111,3,slots);trial.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);
    trial.Command(c.Get(),state,command,reader);trial.End(c.Get());
    c->ClearRenderTargetView(rt.Get(),clear);c->ClearDepthStencilView(ds.Get(),r32?D3D11_CLEAR_DEPTH:(D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL),1,7);
    trial.Begin(c.Get(),112,3,slots);
    // The first occurrence is the already sampled object; no trial is issued.
    trial.Command(c.Get(),state,command,reader);
    trial.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);trial.End(c.Get());
    std::ifstream input(trace);std::string line;unsigned pairs=0;
    while(std::getline(input,line)){auto row=JSON::parse(line);if(row["event"]=="comparison"){
        Check(row["phase"]==3,"menu cannot consume a world comparison");
        ++pairs;Check(row["compactInstances"]==2&&row["nativeInstances"]==4,"wrapper instance count");
        for(const auto& eye:row["results"])for(const auto& image:eye["images"])Check(image["available"]&&image["changedBytes"]==0,"wrapper pixels");}
        else if(row["event"]=="frame_end"&&row["phase"]==4)Check(row["issued"]==0&&row["total"]==0&&row["readbackBytes"]==0,"menu spends no comparison budget");}
    Check(pairs==2,"one occluded attempt per frame then visible retry");
    job.erase("comparisonPhase"); // Remaining fixtures exercise default admission.
    job["connectedDepth"]=true;{std::ofstream out(marker);out<<job;}
    afw_compact_trial::Trial integrated;const auto integratedTrace=assets/"connected.jsonl";
    integrated.Initialize(marker,integratedTrace);integrated.Begin(c.Get(),113,3,slots);
    integrated.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
    c->OMSetRenderTargets(0,nullptr,ds.Get());c->PSSetShader(nullptr,nullptr,0);
    integrated.Command(c.Get(),noPixel,command,reader);c->DrawInstanced(3,4,0,3);
    bind();c->OMSetDepthStencilState(equal.Get(),0);c->ClearRenderTargetView(rt.Get(),clear);
    integrated.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);integrated.End(c.Get());
    std::ifstream integratedInput(integratedTrace);unsigned linkedPairs=0;
    while(std::getline(integratedInput,line)){const auto row=JSON::parse(line);if(row["event"]=="comparison"){
        ++linkedPairs;Check(!row.contains("connectedFailure")&&row["depthStream"]["draws"]==1,"integrated stream reached consumer");
        for(const auto& eye:row["connectedResults"])for(const auto& im:eye["images"])Check(im["available"]&&im["changedBytes"]==0,"integrated connected exact");}}
    Check(linkedPairs==1,"integrated stream comparison count");
    // A depth-writing color sample must copy the pre-draw stream, not its
    // own completed depth (which would reject the whole draw under LESS).
    const auto writerTrace=assets/"writer.jsonl";afw_compact_trial::Trial writer;
    writer.Initialize(marker,writerTrace);writer.Begin(c.Get(),115,3,slots);
    writer.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
    bind();c->OMSetDepthStencilState(nullptr,0);c->ClearRenderTargetView(rt.Get(),clear);
    writer.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);writer.End(c.Get());
    std::ifstream writerInput(writerTrace);unsigned writerPairs=0;
    while(std::getline(writerInput,line)){const auto row=JSON::parse(line);if(row["event"]=="comparison"){
        ++writerPairs;Check(row["depthStream"]["draws"]==0&&!row.contains("connectedFailure"),"writer sampled pre-draw depth");
        for(const auto& eye:row["connectedResults"]){Check(eye["images"][0]["nativeDrawWork"]["changedPixels"].get<unsigned>()>0,"writer visible");
            for(const auto& im:eye["images"])Check(im["available"]&&im["changedBytes"]==0,"depth-writing color comparison exact");}}}
    Check(writerPairs==1,"depth writer comparison count");
    // Paired shader experiments must use the same compact depth, original
    // native identities and one original draw. Deliberately swap candidate
    // camera bytecodes to prove the comparison actually selects that bank.
    auto candidate=records[0];std::swap(candidate["cameras"][0],candidate["cameras"][1]);
    job["comparisonPrograms"]=JSON::array({candidate});job["comparisonSourceTree"]=vhash;job["compareNativeDepth"]=true;
    {std::ofstream out(marker);out<<job;}
    const auto variantsTrace=assets/"variants.jsonl";afw_compact_trial::Trial variants;
    variants.Initialize(marker,variantsTrace);variants.Begin(c.Get(),117,3,slots);
    variants.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);c->ClearRenderTargetView(rt.Get(),clear);
    variants.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);variants.End(c.Get());
    std::ifstream variantsInput(variantsTrace);unsigned variantPairs=0;
    while(std::getline(variantsInput,line)){const auto row=JSON::parse(line);if(row["event"]=="comparison"){
        ++variantPairs;Check(row["comparisonMode"]=="native_and_compact_depth"&&!row.contains("connectedFailure"),"paired native/compact depth mode");
        for(const auto& eye:row["results"])for(const auto& im:eye["images"])Check(im["available"]&&im["changedBytes"]==0,"reference bank unchanged");
        for(const auto& eye:row["connectedResults"])Check(eye["images"][0]["changedPixels"].get<unsigned>()>0,"distinct candidate bank exercised");}}
    Check(variantPairs==1,"paired variant comparison count");
    job.erase("compareNativeDepth");
    auto phaseRecord=records[1];phaseRecord["probeRasterPhase"]=true;
    phaseRecord["cameras"]={asset(phasePS.cameras[0].bytes,"phase-left"),asset(phasePS.cameras[1].bytes,"phase-right")};
    job["comparisonPrograms"]=JSON::array({phaseRecord});{std::ofstream out(marker);out<<job;}
    const auto phaseTrace=assets/"phase.jsonl";afw_compact_trial::Trial phaseTrial;
    phaseTrial.Initialize(marker,phaseTrace);phaseTrial.Begin(c.Get(),118,3,slots);
    phaseTrial.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);c->ClearRenderTargetView(rt.Get(),clear);
    phaseTrial.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);phaseTrial.End(c.Get());
    std::ifstream phaseInput(phaseTrace);unsigned phasePairs=0;
    while(std::getline(phaseInput,line)){const auto row=JSON::parse(line);if(row["event"]=="comparison"){
        ++phasePairs;Check(row["candidateRasterPhase"]==true&&!row.contains("connectedFailure"),"manifest selects phase probe");
        for(const auto& eye:row["connectedResults"])for(const auto& im:eye["images"])Check(im["available"]&&im["changedBytes"]==0,"phase manifest exact");}}
    Check(phasePairs==1,"phase manifest comparison count");
    auto invalidPhaseJob=job;invalidPhaseJob["programs"][1]["probeRasterPhase"]=true;
    {std::ofstream out(marker);out<<invalidPhaseJob;}bool rejectedPhase=false;
    try{afw_compact_trial::Trial invalid;invalid.Initialize(marker,assets/"invalid-phase.jsonl");}catch(const std::runtime_error&){rejectedPhase=true;}
    Check(rejectedPhase,"diagnostic phase cannot enter connected stream bank");
    job.erase("comparisonPrograms");job.erase("comparisonSourceTree");
    // Reject an occluded sample using a tiny visibility read, then advance
    // across the configured stride to a visible draw in the SAME frame.
    // Native rendering must remain untouched by these private queries.
    job["connectedDepth"]=false;job["minimumRasterSamples"]=1;job["cases"][0]["sampleStride"]=2;
    for(const auto& targets:std::vector<std::vector<UINT>>{{1,1},{999},{1,2,3,4,5,6,7,8,9}}){
        auto bad=job;bad["comparisonColorTargets"]=targets;{std::ofstream out(marker);out<<bad;}
        bool rejected=false;try{afw_compact_trial::Trial trial;trial.Initialize(marker,assets/"invalid-comparison.jsonl");}
        catch(const std::runtime_error&){rejected=true;}Check(rejected,"invalid selected comparison targets rejected");
    }
    {auto bad=job;bad["compareNativeDepth"]=true;{std::ofstream out(marker);out<<bad;}
        bool rejected=false;try{afw_compact_trial::Trial trial;trial.Initialize(marker,assets/"invalid-depth-comparison.jsonl");}
        catch(const std::runtime_error&){rejected=true;}Check(rejected,"paired depth diagnostic requires connected depth");}
    {std::ofstream out(marker);out<<job;}
    afw_compact_trial::Trial sampling;const auto samplingTrace=assets/"sampling.jsonl";
    sampling.Initialize(marker,samplingTrace);sampling.Begin(c.Get(),114,3,slots);
    bind();c->OMSetDepthStencilState(nullptr,0);
    sampling.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);sampling.Flush(c.Get());
    c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
    sampling.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3); // stride skips this occurrence
    c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);c->ClearRenderTargetView(rt.Get(),clear);
    sampling.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);sampling.End(c.Get());
    Check(!afw_native_mirror::QueryGuard::Inspect(c.Get()).Blocked(),"private visibility queries all ended");
    std::ifstream samplingInput(samplingTrace);unsigned sampledPairs=0,rejectedSamples=0;
    while(std::getline(samplingInput,line)){const auto row=JSON::parse(line);
        if(row["event"]=="coverage_rejected"){
            ++rejectedSamples;Check(row["occurrence"]==0&&row["rasterCoverage"]["available"]&&
                row["rasterCoverage"]["samples"][0]==0&&row["rasterCoverage"]["samples"][1]==0,"zero coverage rejected before image readback");
        }else if(row["event"]=="comparison"){
            ++sampledPairs;Check(row["occurrence"]==2&&row["rasterCoverage"]["available"],"visible sample at configured stride");
            for(const auto& count:row["rasterCoverage"]["samples"])Check(count.get<UINT64>()>0,"visible query samples");
            for(const auto& eye:row["results"])for(const auto& im:eye["images"])Check(im["available"]&&im["changedBytes"]==0,"visibility sampling preserves comparison");
        }else if(row["event"]=="frame_end")Check(row["issued"]==2&&row["readbackBytes"]==draw.ReadbackBytes(),"occluded readback budget refunded");
    }
    Check(sampledPairs==1&&rejectedSamples==1,"single-frame visibility retry");
    // All eight candidates are occluded: retain a final native comparison
    // instead of silently claiming success from empty compact images.
    job["cases"][0]["sampleStride"]=1;{std::ofstream out(marker);out<<job;}
    const auto exhaustedTrace=assets/"exhausted.jsonl";afw_compact_trial::Trial exhausted;
    exhausted.Initialize(marker,exhaustedTrace);exhausted.Begin(c.Get(),116,3,slots);
    for(unsigned i=0;i<9;++i){exhausted.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);}exhausted.End(c.Get());
    std::ifstream exhaustedInput(exhaustedTrace);unsigned exhaustedPairs=0,exhaustedRejects=0;
    while(std::getline(exhaustedInput,line)){const auto row=JSON::parse(line);
        if(row["event"]=="coverage_rejected")++exhaustedRejects;
        else if(row["event"]=="comparison"){++exhaustedPairs;Check(row["belowSampleThreshold"]&&row["occurrence"]==7,"last small sample retained");}
        else if(row["event"]=="frame_end")Check(row["issued"]==8&&row["readbackBytes"]==draw.ReadbackBytes(),"bounded sampling and readback");}
    Check(exhaustedPairs==1&&exhaustedRejects==7,"exhausted sampling final comparison");
    // Connected color starts at the observed clear, survives depth prepass,
    // and accumulates depth-read-only blended draws without native reseeding.
    auto declared=state;
    for(auto& b:declared["ps"]["bindings"]){b["type"]=nullptr;b["source"]="executable_declaration";b["bindingClass"]="shader_resource";}
    for(const char* stage:{"vs","ps"})for(const char* kind:{"constant_buffer","sampler"})
        declared[stage]["bindings"].push_back({{"type",nullptr},{"slot",0},{"source","executable_declaration"},{"bindingClass",kind}});
    Check(!afw_compact_trial::ShaderResourceBinding(JSON{{"type",nullptr}})&&
          !afw_compact_trial::UnorderedAccessBinding(JSON{{"type",nullptr}}),"null type is not an invented resource class");
    for(const char* kind:{"constant_buffer","sampler"}){
        JSON b={{"type",nullptr},{"source","executable_declaration"},{"bindingClass",kind}};
        Check(!afw_compact_trial::ShaderResourceBinding(b)&&!afw_compact_trial::UnorderedAccessBinding(b),"non-image declarations ignored");
    }
    depthPrograms.emplace(phash,ps);
    afw_compact_trial::DepthStream colorStream;const std::array<UINT,1> retained{2};
    Check(colorStream.Begin(c.Get(),rules,slots,200,retained),"retained color allocation");
    Check(!colorStream.Get(color.Get(),0),"uninitialized color is unavailable");
    afw_native_resource::Operation clearColor{afw_native_resource::Kind::ClearColor};clearColor.view=rt.Get();clearColor.data=clear;
    colorStream.Operation(c.Get(),rules,slots,clearColor);c->ClearRenderTargetView(rt.Get(),clear);
    colorStream.Operation(c.Get(),rules,slots,clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
    bind();c->OMSetDepthStencilState(nullptr,0);c->OMSetRenderTargets(0,nullptr,ds.Get());c->PSSetShader(nullptr,nullptr,0);
    colorStream.Draw(c.Get(),rules,slots,depthPrograms,noPixel,command,reader);c->DrawInstanced(3,4,0,3);
    D3D11_BLEND_DESC blend{};auto& blendTarget=blend.RenderTarget[0];blendTarget.BlendEnable=TRUE;
    blendTarget.SrcBlend=blendTarget.DestBlend=blendTarget.SrcBlendAlpha=blendTarget.DestBlendAlpha=D3D11_BLEND_ONE;
    blendTarget.BlendOp=blendTarget.BlendOpAlpha=D3D11_BLEND_OP_ADD;blendTarget.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    Ptr<ID3D11BlendState> additive;HR(d->CreateBlendState(&blend,&additive),"additive retained sequence");
    bind();c->OMSetDepthStencilState(equal.Get(),0);c->OMSetBlendState(additive.Get(),nullptr,UINT_MAX);
    for(unsigned i=0;i<3;++i){
        c->CopyResource(originalColor.Get(),color.Get());colorStream.Draw(c.Get(),rules,slots,depthPrograms,i==1?declared:state,command,reader);
        Check(afw_native_mirror::ImageComparison::Compare(c.Get(),originalColor.Get(),color.Get())["changedBytes"]==0,"connected draw preserves native color");
        c->DrawInstanced(3,4,0,3);
    }
    auto colorResults=colorStream.CompareColors(c.Get());
    for(const auto& r:colorResults)Check(r["available"]&&r["comparison"]["changedBytes"]==0,"connected blended color exact");
    Check(colorStream.Report()["draws"]==4&&colorStream.Report()["colorClears"]==1&&
          colorStream.Report()["nativeRetainedColorSeeds"]==0,"all retained draws without color seed");
    // Reuse the actual depth/color program owners across fresh attachment
    // generations. Include both single-eye directions and a stereo epoch;
    // cached layouts cannot keep the old eye mask or authorize stale pixels.
    {
        afw_compact_trial::DepthStream cached;cached.EnableProducerStorage(true);cached.EnableProducerPrograms(true);
        for(unsigned frame=0;frame<66;++frame){
            auto currentRules=rules;currentRules.eyes=afw_compact_work::Eyes(frame==64?3:1u<<(frame&1));
            Check(cached.Begin(c.Get(),currentRules,slots,1000+frame,retained),"cached producer begin");
            Check(!cached.Get(color.Get(),currentRules.eyes.First())&&!cached.Get(depth.Get(),currentRules.eyes.First()),"program cache cannot retain attachment validity");
            cached.Operation(c.Get(),currentRules,slots,clearColor);cached.Operation(c.Get(),currentRules,slots,clearDepth);
            c->ClearRenderTargetView(rt.Get(),clear);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            bind();c->OMSetBlendState(nullptr,nullptr,~0u);c->OMSetDepthStencilState(nullptr,0);
            c->OMSetRenderTargets(0,nullptr,ds.Get());c->PSSetShader(nullptr,nullptr,0);
            cached.Draw(c.Get(),currentRules,slots,depthPrograms,noPixel,command,reader);c->DrawInstanced(3,4,0,3);
            bind();c->OMSetDepthStencilState(equal.Get(),0);
            cached.Draw(c.Get(),currentRules,slots,depthPrograms,state,command,reader);c->DrawInstanced(3,4,0,3);
            const auto report=cached.Report();Check(report["failures"].empty(),"cached producer current generation admitted");
            for(const auto& r:cached.CompareColors(c.Get()))Check(r["available"]&&r["comparison"]["changedBytes"]==0,"cached alternating producer matches fresh native pixels");
            const auto& programs=report["producerPrograms"];
            Check(programs["enabled"]&&programs["entries"]==2&&programs["preparations"]==2&&programs["evictions"]==0&&
                programs["epochs"]==2*(frame+1)&&programs["retainedReuses"]==2*frame,"two program preparations survive every generation and eye policy");
        }
        const auto before=cached.Report()["draws"];
        cached.Draw(c.Get(),rules,slots,depthPrograms,state,command,[](ID3D11Buffer*)->const afw_compact_shader::Bytes*{return nullptr;});
        Check(cached.Report()["draws"]==before&&cached.Report()["failures"].contains("depth_upload"),"cached program cannot substitute stale constant uploads");
        cached.Reset();Check(cached.Report()["producerPrograms"]["entries"]==0,"explicit reset releases program storage");
        bind();c->OMSetBlendState(additive.Get(),nullptr,UINT_MAX);
    }
    {
        auto phasePrograms=depthPrograms;phasePrograms[phash]=phasePS;
        afw_compact_trial::DepthStream aligned;Check(aligned.Begin(c.Get(),rules,slots,202,retained,true),"aligned stream allocation");
        aligned.Operation(c.Get(),rules,slots,clearColor);aligned.Operation(c.Get(),rules,slots,clearDepth);
        c->ClearRenderTargetView(rt.Get(),clear);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
        bind();c->OMSetDepthStencilState(nullptr,0);c->OMSetRenderTargets(0,nullptr,ds.Get());c->PSSetShader(nullptr,nullptr,0);
        aligned.Draw(c.Get(),rules,slots,phasePrograms,noPixel,command,reader);c->DrawInstanced(3,4,0,3);
        bind();c->OMSetDepthStencilState(equal.Get(),0);
        for(unsigned i=0;i<3;++i){aligned.Draw(c.Get(),rules,slots,phasePrograms,state,command,reader);c->DrawInstanced(3,4,0,3);}
        const auto stats=aligned.Report();Check(stats["failures"].empty()&&stats["phaseOutputDraws"]==4&&stats["phaseOutputAllocations"]==2&&stats["phaseOutputFlushes"]==0,"connected outputs reuse depth and color");
        for(const auto& row:aligned.CompareColors(c.Get()))Check(row["available"]&&row["comparison"]["changedBytes"]==0,"aligned blended sequence exact");
        Check(aligned.Report()["phaseOutputFlushes"]==1,"only compared color materialized");
        Check(aligned.Get(depth.Get(),1)&&aligned.Report()["phaseOutputFlushes"]==2,"depth materialized on demand");
        aligned.Draw(c.Get(),rules,slots,depthPrograms,state,command,reader);
        Check(!aligned.Get(color.Get(),1)&&aligned.Report()["failures"].contains("depth_raster_phase_contract"),"unshifted PS rejected in aligned stream");
    }
    Ptr<ID3D11ShaderResourceView> colorSRV;HR(d->CreateShaderResourceView(color.Get(),nullptr,&colorSRV),"retained input");
    c->OMSetRenderTargets(0,nullptr,nullptr);auto inputColor=colorSRV.Get();c->PSSetShaderResources(0,1,&inputColor);
    Check(colorStream.ReadsColor(c.Get(),state),"first retained consumer detected");
    Check(colorStream.ReadsColor(c.Get(),declared),"declaration-only first retained consumer detected");
    for(const char* stage:{"vs","cs"}){
        JSON read={{stage,declared["ps"]}};
        if(!strcmp(stage,"vs"))c->VSSetShaderResources(0,1,&inputColor);else c->CSSetShaderResources(0,1,&inputColor);
        Check(colorStream.ReadsColor(c.Get(),read),"declaration-only vertex/compute consumer detected");
        ID3D11ShaderResourceView* empty=nullptr;
        if(!strcmp(stage,"vs"))c->VSSetShaderResources(0,1,&empty);else c->CSSetShaderResources(0,1,&empty);
    }
    ID3D11ShaderResourceView* noInput=nullptr;c->PSSetShaderResources(0,1,&noInput);
    bind();auto unknownColor=state;unknownColor["ps"]["sha256"]=std::string(64,'0');
    colorStream.Draw(c.Get(),rules,slots,depthPrograms,unknownColor,command,reader);
    Check(!colorStream.Get(color.Get(),0)&&colorStream.Get(depth.Get(),0),"unknown color-only writer invalidates color, preserves depth");
    colorStream.Operation(c.Get(),rules,slots,clearColor);Check(colorStream.Get(color.Get(),0),"full color clear recovers provenance");
    auto partialColor=clearColor;partialColor.kind=afw_native_resource::Kind::ClearView;
    colorStream.Operation(c.Get(),rules,slots,partialColor);Check(!colorStream.Get(color.Get(),0),"unimplemented partial write fails closed");
    Check(colorStream.Begin(c.Get(),rules,slots,201,retained)&&!colorStream.Get(color.Get(),0),"new frame rejects stale color");
    c->OMSetBlendState(nullptr,nullptr,UINT_MAX);
    // Actual manifest owner: compare one connected world sequence, after its
    // original draws, then stop color readbacks for subsequent frame pairs.
    job["connectedDepth"]=true;job["minimumRasterSamples"]=0;job["connectedColorTargets"]=retained;
    {std::ofstream out(marker);out<<job;}
    const auto sequenceTrace=assets/"color-sequence.jsonl";afw_compact_trial::Trial sequence;sequence.Initialize(marker,sequenceTrace);
    sequence.Begin(c.Get(),210,3,slots);sequence.Operation(c.Get(),clearDepth);sequence.Operation(c.Get(),clearColor);
    c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);c->ClearRenderTargetView(rt.Get(),clear);bind();c->OMSetDepthStencilState(nullptr,0);
    sequence.Command(c.Get(),declared,command,reader);c->DrawInstanced(3,4,0,3);
    c->OMSetRenderTargets(0,nullptr,nullptr);c->PSSetShaderResources(0,1,&inputColor);
    sequence.Command(c.Get(),declared,command,reader);sequence.End(c.Get());sequence.Begin(c.Get(),211,3,slots);sequence.End(c.Get());
    std::ifstream sequenceInput(sequenceTrace);unsigned sequences=0;
    while(std::getline(sequenceInput,line)){auto row=JSON::parse(line);if(row["event"]=="color_sequence"){
        ++sequences;Check(row["boundary"]=="first_consumer"&&row["depthStream"]["nativeRetainedColorSeeds"]==0,"compare before native consumer");
        for(const auto& result:row["results"])Check(result["available"]&&result["comparison"]["changedBytes"]==0,"manifest connected sequence exact");}}
    Check(sequences==1,"one connected color readback frame per run");
    for(UINT selectedPhase:{3u,4u})for(bool denseTrace:{false,true}){
        auto pairJob=job;pairJob["connectedColorFrameLimit"]=2;pairJob["traceColorDraws"]=true;pairJob["traceColorFullResolution"]=denseTrace;
        pairJob["connectedColorPhase"]=selectedPhase;
        if(denseTrace)pairJob["traceColorTargets"]=retained;
        {std::ofstream out(marker);out<<pairJob;}
        const auto trace=assets/(denseTrace?"color-pair-dense.jsonl":"color-pair.jsonl");afw_compact_trial::Trial pair;pair.Initialize(marker,trace);
        pair.Begin(c.Get(),220,selectedPhase==3?4:3,slots);pair.End(c.Get()); // Other phase cannot consume the budget.
        for(unsigned frame=221;frame<=223;++frame){
            c->PSSetShaderResources(0,1,&noInput);bind();c->OMSetDepthStencilState(nullptr,0);
            pair.Begin(c.Get(),frame,selectedPhase,slots);pair.Operation(c.Get(),clearDepth);pair.Operation(c.Get(),clearColor);
            c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);c->ClearRenderTargetView(rt.Get(),clear);
            pair.Command(c.Get(),declared,command,reader);c->DrawInstanced(3,4,0,3);pair.End(c.Get());
        }
        std::ifstream input(trace);unsigned count=0,traces=0;
        while(std::getline(input,line)){const auto row=JSON::parse(line);
        if(row["event"]=="color_trace"){
            ++traces;Check(row["frame"]==221&&row["failures"]==0&&row["records"].size()==2,"first world frame gets both eye trace records");
            Check(row["sparse"]==!denseTrace,"manifest selects trace coverage");
            for(const auto& r:row["records"])Check(r["samples"]==(denseTrace?r["width"].get<UINT>()*r["height"].get<UINT>():4096)&&r["changedRGB"]==0&&r["nonfinite"]==0,"trace follows completed original draw");
        }
        if(row["event"]=="color_sequence"){
            Check(row["frame"]==221+count,"only consecutive world frames compared");++count;
            for(const auto& result:row["results"])Check(result["available"]&&result["comparison"]["changedBytes"]==0,"fresh connected color in each frame");}}
        Check(count==2&&traces==1,"bounded two-frame sequence and first-frame trace");
        for(const auto& targets:std::vector<JSON>{JSON::array({2,2}),JSON::array({999})}){
            auto invalidJob=pairJob;invalidJob["traceColorTargets"]=targets;
            {std::ofstream out(marker);out<<invalidJob;}
            bool rejected=false;try{afw_compact_trial::Trial invalid;invalid.Initialize(marker,assets/"invalid-trace-target.jsonl");}catch(const std::runtime_error&){rejected=true;}
            Check(rejected,"duplicate or unretained trace target rejected");
        }
        {auto invalidJob=pairJob;invalidJob["traceColorDraws"]=false;invalidJob["traceColorFullResolution"]=false;
            invalidJob["traceColorTargets"]=retained;{std::ofstream out(marker);out<<invalidJob;}
            bool rejected=false;try{afw_compact_trial::Trial invalid;invalid.Initialize(marker,assets/"disabled-trace-target.jsonl");}catch(const std::runtime_error&){rejected=true;}
            Check(rejected,"target selection requires enabled trace");}
        for(unsigned limit:{0u,3u}){pairJob["connectedColorFrameLimit"]=limit;{std::ofstream out(marker);out<<pairJob;}
            bool rejected=false;try{afw_compact_trial::Trial invalid;invalid.Initialize(marker,assets/"invalid-pair.jsonl");}catch(const std::runtime_error&){rejected=true;}
            Check(rejected,"invalid connected frame budget rejected");}
        {std::ofstream out(marker);out<<job;}
    }
    {
        auto alignedJob=job;alignedJob["connectedRasterPhase"]=true;alignedJob["programs"][1]=phaseRecord;
        {std::ofstream out(marker);out<<alignedJob;}
        const auto trace=assets/"connected-phase.jsonl";afw_compact_trial::Trial aligned;
        aligned.Initialize(marker,trace);aligned.Begin(c.Get(),215,3,slots);aligned.Operation(c.Get(),clearDepth);aligned.Operation(c.Get(),clearColor);
        c->PSSetShaderResources(0,1,&noInput);bind();c->OMSetDepthStencilState(nullptr,0);
        c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);c->ClearRenderTargetView(rt.Get(),clear);
        aligned.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);aligned.End(c.Get());
        std::ifstream input(trace);unsigned pairs=0;
        while(std::getline(input,line)){const auto row=JSON::parse(line);if(row["event"]=="comparison"){
            ++pairs;Check(row["comparisonMode"]=="connected_raster_phase_vs_native"&&!row.contains("connectedResults"),"single connected comparison avoids duplicate draws");
            for(const auto& eye:row["results"])for(const auto& im:eye["images"])Check(im["available"]&&im["changedBytes"]==0,"connected phase manifest exact");}}
        Check(pairs==1,"connected phase manifest exercised");
        alignedJob["width"]=100;{std::ofstream out(marker);out<<alignedJob;}bool rejected=false;
        try{afw_compact_trial::Trial invalid;invalid.Initialize(marker,assets/"invalid-phase-width.jsonl");}catch(const std::runtime_error&){rejected=true;}
        Check(rejected,"fixed odd-grid shader bank rejects even eye width");
        {std::ofstream out(marker);out<<job;}
    }
    {
        Ptr<ID3D11DeviceChild> nativeCoordinates;auto coordinateVS=Program(d.Get(),true,nativeCoordinates,false,false,false,false,true);
        Check(coordinateVS.original==vs.original,"coordinate mode preserves native shader");
        if(!r32){
            afw_compact_trial::NativeCoordinateDepth owned;
            auto ownedPrograms=depthPrograms;ownedPrograms[vh]=coordinateVS;
            bind();c->PSSetShader(depthPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
            Check(owned.Begin(c.Get(),rules,slots,911),"native-coordinate depth begin");
            Check(!owned.Get(0)&&!owned.Get(1),"depth starts without native import");
            owned.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            for(unsigned pass=0;pass<3;++pass){
                ownedDraw(owned,rules,ownedPrograms,depthState,command,reader);
                Check(owned.Get(0)&&owned.Get(1),owned.Report().dump().c_str());
                Ptr<ID3D11DepthStencilView> restored;c->OMGetRenderTargets(0,nullptr,&restored);Check(restored==ds,"owned depth restores app attachment");
                c->DrawInstanced(3,4,0,3);
            }
            Check(owned.Report()["draws"]==3&&owned.Report()["cameraInstances"]==12&&owned.Report()["nativeDepthImports"]==0,"single-camera instance accounting");
            for(const auto& eye:owned.Compare(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"native-coordinate alpha depth exact");
            afw_native_resource::Operation unowned{afw_native_resource::Kind::Copy};unowned.destination=depth.Get();
            owned.Operation(c.Get(),unowned);Check(!owned.Get(0)&&owned.Report()["failure"]=="depth_external_write","unowned depth writes invalidate");
            owned.Operation(c.Get(),clearDepth);Check(!owned.Get(0),"clear cannot erase ownership failure");
            owned.Reset();bind();
            Check(owned.Begin(c.Get(),rules,slots,912),"shader depth begin");
            owned.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            c->PSSetShader(mrtPS.Get(),nullptr,0);
            auto explicitDepth=mrtState;explicitDepth["vs"]["sha256"]=vh;
            ownedDraw(owned,rules,ownedPrograms,explicitDepth,command,reader);
            Check(owned.Get(0),owned.Report().dump().c_str());
            c->DrawInstanced(3,4,0,3);
            for(const auto& eye:owned.Compare(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"shader-written native depth exact");
            owned.Reset();bind();
            Ptr<ID3D11DeviceChild> gradientNative;auto gradient=Program(d.Get(),true,gradientNative,false,false,false,false,true,true);
            Ptr<ID3D11VertexShader> gradientVS;HR(gradientNative.As(&gradientVS),"gradient depth vertex");
            auto gradientPrograms=ownedPrograms;const auto gh=afw_compact_shader::Hex(gradient.cameras[0].key.nativeCode);
            gradientPrograms[gh]=gradient;gradientPrograms[dh].probeRasterPhase=true;auto gradientState=depthState;gradientState["vs"]["sha256"]=gh;
            c->VSSetShader(gradientVS.Get(),nullptr,0);c->PSSetShader(depthPS.Get(),nullptr,0);
            Check(owned.Begin(c.Get(),rules,slots,913),"interpolated depth begin");
            owned.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            ownedDraw(owned,rules,gradientPrograms,gradientState,command,reader);Check(owned.Get(0),owned.Report().dump().c_str());
            c->DrawInstanced(3,4,0,3);
            for(const auto& eye:owned.Compare(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"interpolated hardware depth exact");

            // Keep exact shader-sampled depth separate from translated raster
            // depth. WARP rejects sloped EQUAL-tested geometry if those images
            // are conflated, although the same error can pass on hardware.
            afw_compact_trial::DepthStream consumers;
            const std::array<UINT,1> retainedConsumer{2};
            Check(consumers.Begin(c.Get(),rules,slots,950,retainedConsumer,true),"owned-depth consumer begin");
            consumers.UseOwnedMainDepth();consumers.Operation(c.Get(),rules,slots,clearDepth);
            consumers.Operation(c.Get(),rules,slots,clearColor);
            consumers.Draw(c.Get(),rules,slots,gradientPrograms,gradientState,command,reader);
            auto importDepth=[&](){return consumers.ImportOwnedMainDepth(c.Get(),owned.Source(),
                {owned.Image(0),owned.Image(1)},owned.Revision());};
            Check(importDepth(),"first owned-depth import");
            Check(consumers.Report()["ownedDepthExtractCopies"]==2&&consumers.Report()["ownedDepthIntermediateCopies"]==0,
                "sampled depth extracts directly without intermediate copies");
            for(UINT eye=0;eye<2;++eye){
                D3D11_TEXTURE2D_DESC sampledOnly{};consumers.Get(depth.Get(),eye)->GetDesc(&sampledOnly);
                Check(sampledOnly.BindFlags==D3D11_BIND_SHADER_RESOURCE,"sampled depth has no raster binding capability");
                Ptr<ID3D11DepthStencilView> rejected;
                Check(!consumers.SampledDepthMap(eye)->Resolve(ds.Get(),rejected)&&!rejected,
                    "sampled depth cannot resolve a raster DSV");
            }

            for(const auto& eye:consumers.CompareMainDepth(c.Get()))
                Check(eye["available"]&&eye["comparison"]["changedBytes"]==0,"owned depth/stencil reaches consumers exactly");
            Check(importDepth()&&consumers.Report()["ownedDepthImports"]==1,"unchanged revision avoids repeat transfer");
            // A shader source override must never redirect the raster DSV.
            // Both views can be live together when native depth is read-only.
            afw_compact_resources::Allocation depthAllocation;
            Check(rules.Resolve(slots,depth.Get(),depthAllocation),"sample binding depth rule");
            auto sampleRule=depthAllocation.rule;sampleRule.sampledDepthOnly=true;
            sampleRule.compact.BindFlags&=~D3D11_BIND_DEPTH_STENCIL;
            Check(afw_compact_targets::Valid(sampleRule),"explicit sampled-only depth rule accepted");
            auto badSampleRule=sampleRule;badSampleRule.key.kind=afw_compact_targets::Kind::Color;
            Check(!afw_compact_targets::Valid(badSampleRule),"sampled-only capability cannot change color rules");
            badSampleRule=sampleRule;badSampleRule.compact.BindFlags|=D3D11_BIND_RENDER_TARGET;
            Check(!afw_compact_targets::Valid(badSampleRule),"sampled depth cannot gain an output capability");
            badSampleRule=sampleRule;badSampleRule.sampledDepthOnly=false;
            Check(!afw_compact_targets::Valid(badSampleRule),"depth capability change requires explicit role");
            afw_compact_resources::Map geometryMap;
            Check(geometryMap.Prepare(d.Get(),950,std::span(&depthAllocation,1)),"sample binding geometry map");
            D3D11_DEPTH_STENCIL_VIEW_DESC readOnlyDesc{};ds->GetDesc(&readOnlyDesc);
            readOnlyDesc.Flags=D3D11_DSV_READ_ONLY_DEPTH|D3D11_DSV_READ_ONLY_STENCIL;
            Ptr<ID3D11DepthStencilView> readOnly;
            HR(d->CreateDepthStencilView(depth.Get(),&readOnlyDesc,&readOnly),"read-only depth fixture");
            D3D11_SHADER_RESOURCE_VIEW_DESC sampledDesc{};sampledDesc.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            sampledDesc.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sampledDesc.Texture2D.MipLevels=1;
            Ptr<ID3D11ShaderResourceView> sampled;
            HR(d->CreateShaderResourceView(depth.Get(),&sampledDesc,&sampled),"sampled depth fixture");
            c->OMSetRenderTargets(0,nullptr,readOnly.Get());auto sampledRaw=sampled.Get();c->PSSetShaderResources(15,1,&sampledRaw);
            afw_compact_resources::Inputs depthReads;depthReads.stage[1].set(15);
            {
                afw_compact_resources::BindingScope scope;
                Check(scope.Begin(c.Get(),geometryMap,950,depthReads,false,consumers.SampledDepthMap(0)),"separate sampled depth lease");
                Ptr<ID3D11ShaderResourceView> activeSource;c->PSGetShaderResources(15,1,&activeSource);
                Ptr<ID3D11DepthStencilView> activeDepth;c->OMGetRenderTargets(0,nullptr,&activeDepth);
                Ptr<ID3D11Resource> sr,dr;activeSource->GetResource(&sr);activeDepth->GetResource(&dr);
                Check(sr.Get()==consumers.Get(depth.Get(),0)&&dr.Get()==geometryMap.Texture(depth.Get())&&sr!=dr,
                    "SRV uses exact depth while DSV keeps raster depth");
                Check(scope.SampledSources()==1&&!geometryMap.Reset()&&!consumers.SampledDepthMap(0)->Reset(),"both maps leased");
            }
            Ptr<ID3D11ShaderResourceView> restoredSource;c->PSGetShaderResources(15,1,&restoredSource);
            Ptr<ID3D11DepthStencilView> restoredDepth;c->OMGetRenderTargets(0,nullptr,&restoredDepth);
            Check(restoredSource==sampled&&restoredDepth==readOnly,"native depth views restored");
            {
                afw_compact_resources::BindingScope scope;
                Check(!scope.Begin(c.Get(),geometryMap,950,depthReads,false,&geometryMap),"same map cannot masquerade as separate sampled owner");
                Check(!geometryMap.Busy(),"rejected sample lease releases geometry map");
            }
            ID3D11ShaderResourceView* noSource=nullptr;c->PSSetShaderResources(15,1,&noSource);
            c->OMSetRenderTargets(0,nullptr,ds.Get());

            auto gradientConsumerPrograms=gradientPrograms;
            gradientConsumerPrograms[afw_compact_shader::Hex(ps.cameras[0].key.nativeCode)]=phasePS;
            auto gradientConsumerState=state;gradientConsumerState["vs"]["sha256"]=gh;
            c->PSSetShader(p.Get(),nullptr,0);c->OMSetDepthStencilState(equal.Get(),0);
            auto colorTarget=rt.Get();c->OMSetRenderTargets(1,&colorTarget,ds.Get());c->ClearRenderTargetView(rt.Get(),clear);
            consumers.Draw(c.Get(),rules,slots,gradientConsumerPrograms,gradientConsumerState,command,reader);
            c->DrawInstanced(3,4,0,3);
            for(const auto& eye:consumers.CompareColors(c.Get()))
                Check(eye["available"]&&eye["comparison"]["changedBytes"]==0,"sloped EQUAL-tested material remains exact");
            c->OMSetDepthStencilState(nullptr,0);c->PSSetShader(depthPS.Get(),nullptr,0);
            c->OMSetRenderTargets(0,nullptr,ds.Get());
            consumers.Draw(c.Get(),rules,slots,gradientPrograms,gradientState,command,reader);
            Check(consumers.Report()["geometryDepthPreserved"]&&consumers.DrawCount()==3,"geometry keeps its matching local depth");

            // Replace the gradient with the ordinary prepass, then shade using
            // EQUAL: even a tiny depth transfer error would remove pixels.
            bind();c->PSSetShader(depthPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
            Check(owned.Begin(c.Get(),rules,slots,951),"consumer flat-depth producer");
            owned.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            // New producer epochs require a new consumer stream; revision
            // numbers alone must never authorize reusing the old frame.
            Check(consumers.Begin(c.Get(),rules,slots,952,retainedConsumer,true),"new consumer epoch");
            consumers.UseOwnedMainDepth();consumers.Operation(c.Get(),rules,slots,clearDepth);
            consumers.Operation(c.Get(),rules,slots,clearColor);
            ownedDraw(owned,rules,ownedPrograms,depthState,command,reader);
            auto rasterPrograms=ownedPrograms;rasterPrograms[dh].probeRasterPhase=true;
            consumers.Draw(c.Get(),rules,slots,rasterPrograms,depthState,command,reader);c->DrawInstanced(3,4,0,3);
            Check(importDepth(),"flat owned-depth import");
            auto consumerPrograms=ownedPrograms;consumerPrograms[afw_compact_shader::Hex(ps.cameras[0].key.nativeCode)]=phasePS;
            bind();c->OMSetDepthStencilState(equal.Get(),0);c->ClearRenderTargetView(rt.Get(),clear);
            consumers.Draw(c.Get(),rules,slots,consumerPrograms,state,command,reader);c->DrawInstanced(3,4,0,3);
            Check(consumers.Report()["failures"].empty()&&consumers.DrawCount()==2,"material accepts matching raster depth");
            for(const auto& eye:consumers.CompareColors(c.Get()))
                Check(eye["available"]&&eye["comparison"]["changedBytes"]==0,"EQUAL-tested material remains exact");
            auto copy=afw_native_resource::Operation{afw_native_resource::Kind::Copy};copy.source=depth.Get();copy.destination=copyDepth.Get();
            consumers.Operation(c.Get(),rules,slots,copy);c->CopyResource(copyDepth.Get(),depth.Get());
            for(UINT eye=0;eye<2;++eye){auto actual=consumers.Get(copyDepth.Get(),eye);
                auto reference=afw_compact_trial::Scratch(d.Get(),actual);
                Check(afw_compact_trial::Crop(c.Get(),copyDepth.Get(),reference.Get(),eye)&&
                    afw_native_mirror::ImageComparison::Compare(c.Get(),actual,reference.Get())["changedBytes"]==0,"depth copy consumes owned revision");}
            const auto revision=owned.Revision();
            consumers.RejectOwnedMainDepth();consumers.Operation(c.Get(),rules,slots,clearDepth);
            Check(!importDepth()&&!consumers.Get(depth.Get(),0),"producer failure stays invalid after clear/import");
            Check(consumers.Begin(c.Get(),rules,slots,953),"invalid depth-source fixture");consumers.UseOwnedMainDepth();
            Check(!consumers.ImportOwnedMainDepth(c.Get(),depth.Get(),{depth.Get(),depth.Get()},revision),"native depth cannot masquerade as owned images");
            Check(consumers.Begin(c.Get(),rules,slots,954),"stale revision fixture");consumers.UseOwnedMainDepth();
            Check(importDepth()&&!consumers.ImportOwnedMainDepth(c.Get(),owned.Source(),
                {owned.Image(0),owned.Image(1)},revision-1),"older producer revision rejected");
            {
                afw_compact_trial::NativeCoordinateDepth atlasOwner;
                bind();c->VSSetShader(gradientVS.Get(),nullptr,0);c->PSSetShader(depthPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
                Check(atlasOwner.Begin(c.Get(),rules,slots,955,false,false,false,false,false,false,true),"shared depth atlas begin");
                atlasOwner.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
                ownedDraw(atlasOwner,rules,gradientPrograms,gradientState,command,reader);c->DrawInstanced(3,4,0,3);
                Check(atlasOwner.SharedAtlas()&&atlasOwner.Image(0)==atlasOwner.Image(1)&&
                    atlasOwner.Report()["mainDepthAllocations"]==1&&atlasOwner.Report()["depthClearCalls"]==1,
                    "disjoint eye depth shares one allocation and one clear");
                for(const auto& eye:atlasOwner.Compare(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"shared atlas preserves interpolated depth/stencil");
                afw_compact_trial::DepthStream atlasConsumers;
                Check(atlasConsumers.Begin(c.Get(),rules,slots,956),"shared atlas consumers");atlasConsumers.UseOwnedMainDepth();
                atlasConsumers.Operation(c.Get(),rules,slots,clearDepth);
                Check(atlasConsumers.ImportGeometryDepth(c.Get(),atlasOwner.Source(),
                    {atlasOwner.Image(0),atlasOwner.Image(1)},atlasOwner.Revision(),true),"shared geometry depth import");
                for(const auto& eye:atlasConsumers.CompareMainDepth(c.Get()))
                    Check(eye["available"]&&eye["comparison"]["changedBytes"]==0,"shared atlas reaches both sampled eye depths exactly");
                Check(atlasConsumers.Report()["ownedDepthFullCopies"]==1&&
                    atlasConsumers.Report()["ownedDepthFullBytes"]==uint64_t(td.Width)*td.Height*4,
                    "shared atlas only copied once before both half extractions");
                Check(atlasConsumers.ImportOwnedMainDepthAtlas(c.Get(),atlasOwner.Source(),atlasOwner.Image(0),atlasOwner.Revision())&&
                    atlasConsumers.Report()["ownedDepthFullCopies"]==1,"unchanged shared revision requires no full copy");
                afw_compact_trial::DepthStream noAlias;
                Check(noAlias.Begin(c.Get(),rules,slots,957),"unqualified alias fixture");noAlias.UseOwnedMainDepth();
                Check(!noAlias.ImportOwnedMainDepth(c.Get(),atlasOwner.Source(),
                    {atlasOwner.Image(0),atlasOwner.Image(1)},atlasOwner.Revision()),"legacy pair API rejects duplicate image identity");
                Check(noAlias.Begin(c.Get(),rules,slots,958),"native atlas rejection fixture");noAlias.UseOwnedMainDepth();
                Check(!noAlias.ImportOwnedMainDepthAtlas(c.Get(),depth.Get(),depth.Get(),atlasOwner.Revision()),"native game depth is never an owned atlas");
            }
            // One selected owner must draw exactly its camera, leave the other
            // atlas half cleared, and never publish a partner image.
            for(unsigned eye=0;eye<2;++eye){
                auto selectedRules=rules;selectedRules.eyes=afw_compact_work::Eyes(1u<<eye);
                afw_compact_trial::NativeCoordinateDepth single;
                bind();c->VSSetShader(gradientVS.Get(),nullptr,0);c->PSSetShader(depthPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
                Check(single.Begin(c.Get(),selectedRules,slots,960+eye,false,false,false,false,false,false,true),"selected native depth begin");
                single.Operation(c.Get(),clearDepth);
                auto clearAtlas=afw_compact_trial::Scratch(d.Get(),single.Image(eye));c->CopyResource(clearAtlas.Get(),single.Image(eye));
                ownedDraw(single,selectedRules,gradientPrograms,gradientState,command,reader);
                Check(single.Image(eye)&&!single.Image(1-eye)&&single.Report()["cameraInstances"]==2,"only selected camera submitted");
                // The shared atlas is full width; use unbound half images for exact comparison.
                D3D11_TEXTURE2D_DESC half{};clearAtlas->GetDesc(&half);half.Width/=2;half.BindFlags=0;
                Ptr<ID3D11Texture2D> inactiveBefore,inactiveAfter;
                HR(d->CreateTexture2D(&half,nullptr,&inactiveBefore),"inactive before");HR(d->CreateTexture2D(&half,nullptr,&inactiveAfter),"inactive after");
                Check(afw_compact_trial::Crop(c.Get(),clearAtlas.Get(),inactiveBefore.Get(),1-eye)&&
                    afw_compact_trial::Crop(c.Get(),single.Image(eye),inactiveAfter.Get(),1-eye),"inactive crop");
                Check(afw_compact_trial::SceneComparison::Compare(c.Get(),inactiveBefore.Get(),inactiveAfter.Get())["changedBytes"]==0,"inactive atlas receives no geometry");
                ownedDraw(single,selectedRules,gradientPrograms,gradientState,command,reader);
                Check(single.Report()["cameraInstances"]==4,"fixed eye bank advances without alternating camera");
                const auto comparison=single.Compare(c.Get());Check(comparison.size()==1&&comparison[0]["eye"]==eye&&comparison[0]["comparison"]["changedBytes"]==0,"selected depth matches native");
                afw_compact_trial::DepthStream selectedStream;
                Check(selectedStream.Begin(c.Get(),selectedRules,slots,970+eye),"selected compact begin");selectedStream.UseOwnedMainDepth();
                selectedStream.Operation(c.Get(),selectedRules,slots,clearDepth);
                Check(selectedStream.ImportGeometryDepth(c.Get(),single.Source(),{single.Image(0),single.Image(1)},single.Revision(),true),"selected geometry import");
                Check(selectedStream.Get(depth.Get(),eye)&&!selectedStream.Get(depth.Get(),1-eye)&&
                    selectedStream.Report()["ownedDepthExtractCopies"]==1,"only selected compact depth exists");
                auto selectedCopy=afw_native_resource::Operation{afw_native_resource::Kind::Copy};
                selectedCopy.source=depth.Get();selectedCopy.destination=copyDepth.Get();
                selectedStream.Operation(c.Get(),selectedRules,slots,selectedCopy);
                Check(!selectedStream.Report()["ownedDepthFailed"]&&selectedStream.Report()["failures"].empty(),"selected depth copy keeps owner valid");
                auto sampledMap=selectedStream.SampledDepthMap(eye);
                Check(sampledMap&&sampledMap->Texture(copyDepth.Get())&&
                    selectedStream.Get(copyDepth.Get(),eye)==sampledMap->Texture(copyDepth.Get())&&
                    !selectedStream.SampledDepthMap(1-eye)&&!selectedStream.Get(copyDepth.Get(),1-eye),
                    "depth copy propagates sampled provenance only to active eye");
                auto expectedCopy=afw_compact_trial::Scratch(d.Get(),selectedStream.Get(copyDepth.Get(),eye));
                Check(afw_compact_trial::Crop(c.Get(),single.Image(eye),expectedCopy.Get(),eye)&&
                    afw_native_mirror::ImageComparison::Compare(c.Get(),expectedCopy.Get(),selectedStream.Get(copyDepth.Get(),eye))["changedBytes"]==0,
                    "selected depth copy preserves exact depth and stencil");
                Check(selectedStream.Report()["ownedDepthCopies"]==1&&selectedStream.Report()["sampledDepthImagesPerEye"]==2&&
                    selectedStream.Report()["sampledDepthImageCounts"][eye]==2&&selectedStream.Report()["sampledDepthImageCounts"][1-eye]==0&&
                    selectedStream.ImportGeometryDepth(c.Get(),single.Source(),{single.Image(0),single.Image(1)},single.Revision(),true),
                    "selected depth copy remains compatible with later geometry import");
            }
            owned.Reset();bind();c->PSSetShader(depthPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
            Check(owned.Begin(c.Get(),rules,slots,914),"missing clear fixture");
            ownedDraw(owned,rules,ownedPrograms,depthState,command,reader);
            Check(!owned.Get(0)&&owned.Report()["failure"]=="depth_missing_clear","missing clear rejects");
            Check(owned.Begin(c.Get(),rules,slots,915),"partial clear fixture");
            auto partialClear=clearDepth;partialClear.flags=D3D11_CLEAR_DEPTH;owned.Operation(c.Get(),partialClear);
            Check(!owned.Get(0)&&owned.Report()["failure"]=="depth_partial_initial_clear","uninitialized stencil rejects");
            Check(owned.Begin(c.Get(),rules,slots,916),"unknown pixel fixture");owned.Operation(c.Get(),clearDepth);
            auto unknownPixel=depthState;unknownPixel["ps"]["sha256"]=std::string(64,'0');
            ownedDraw(owned,rules,ownedPrograms,unknownPixel,command,reader);
            Check(!owned.Get(0)&&owned.Report()["failure"]=="depth_pixel_identity","unknown pixel identity rejects");
            Includes geometryIncludes;
            auto geometryCode=Compile(geometryIncludes,R"(
struct V {float4 position:SV_Position;float4 color:COLOR0;};
[maxvertexcount(3)] void main(triangle V input[3],inout TriangleStream<V> output){
    for(uint i=0;i<3;++i)output.Append(input[i]);}
)",-1,{},"gs_5_0");
            Ptr<ID3D11GeometryShader> geometry;HR(d->CreateGeometryShader(geometryCode->GetBufferPointer(),geometryCode->GetBufferSize(),nullptr,&geometry),"extra stage fixture");
            Check(owned.Begin(c.Get(),rules,slots,917),"extra stage rejection fixture");owned.Operation(c.Get(),clearDepth);
            c->GSSetShader(geometry.Get(),nullptr,0);ownedDraw(owned,rules,ownedPrograms,depthState,command,reader);
            Check(!owned.Get(0)&&owned.Report()["failure"]=="depth_extra_shader_stage","unqualified geometry stage rejects");
            c->GSSetShader(nullptr,nullptr,0);
            owned.Reset();bind();

            // Color work can be sliced away only after the original discard
            // behavior has been preserved. An unused full-size t45 is absent
            // from the slice even though it remains in the original shader.
            const std::string alphaSource=R"(
struct V{float4 position:SV_Position;float4 color:COLOR0;};
Texture2D<float> UnusedLighting:register(t45);
float4 main(V v):SV_Target{if(v.color.g<.3)discard;
 return v.color+UnusedLighting.Load(int3(uint2(v.position.xy),0));}
)";
            Includes sliceIncludes;
            auto originalAlpha=Compile(sliceIncludes,alphaSource.c_str(),-1,{},"ps_5_0");
            auto slicedAlpha=Compile(sliceIncludes,("#define main AFWDepthOriginalMain\n"+alphaSource+
                "\n#undef main\nvoid main(V v){AFWDepthOriginalMain(v);}").c_str(),-1,{},"ps_5_0");
            afw_compact_trial::Program alpha;
            alpha.original.assign(Bytes(originalAlpha.Get()).begin(),Bytes(originalAlpha.Get()).end());
            alpha.depthOnly.assign(Bytes(slicedAlpha.Get()).begin(),Bytes(slicedAlpha.Get()).end());
            Check(afw_compact_shader::DepthOnlyCompatible(alpha.original,alpha.depthOnly),"alpha slice ABI");
            Ptr<ID3D11PixelShader> alphaPS;HR(d->CreatePixelShader(alpha.original.data(),alpha.original.size(),nullptr,&alphaPS),"alpha slice native");
            afw_compact_shader::Digest ah{};Check(afw_compact_shader::Hash(alpha.original,ah),"alpha slice hash");
            auto alphaHash=afw_compact_shader::Hex(ah);auto slicedPrograms=ownedPrograms;slicedPrograms[alphaHash]=alpha;
            auto alphaState=depthState;alphaState["ps"]["sha256"]=alphaHash;
            c->PSSetShader(alphaPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
            Check(owned.Begin(c.Get(),rules,slots,940,true),"alpha slice owner begin");
            owned.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            ownedDraw(owned,rules,slicedPrograms,alphaState,command,reader);
            Check(owned.Get(0),owned.Report().dump().c_str());
            Check(owned.Report()["nativeScreenInputBindings"].empty(),"unused lighting input removed by slice");
            Ptr<ID3D11PixelShader> restoredPixel;c->PSGetShader(&restoredPixel,nullptr,nullptr);
            Check(restoredPixel==alphaPS,"slice restores original pixel shader");
            c->DrawInstanced(3,4,0,3);
            for(const auto& eye:owned.Compare(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"alpha slice keeps exact depth coverage");

            // A real SV_Depth output and its texture inputs must survive.
            auto depthSlice=Compile(sliceIncludes,(std::string("#define main AFWDepthOriginalMain\n")+source+
                "\n#undef main\nfloat main(V v):SV_Depth{return AFWDepthOriginalMain(v).z;}").c_str(),-1,
                {{"MRT_DEPTH","1"}},"ps_5_0");
            auto depthSlicedPrograms=ownedPrograms;auto depthHash=explicitDepth["ps"]["sha256"].get<std::string>();
            auto& depthSliceProgram=depthSlicedPrograms.at(depthHash);
            depthSliceProgram.depthOnly.assign(Bytes(depthSlice.Get()).begin(),Bytes(depthSlice.Get()).end());
            Check(afw_compact_shader::DepthOnlyCompatible(depthSliceProgram.original,depthSliceProgram.depthOnly),"SV_Depth slice ABI");
            bind();c->PSSetShader(mrtPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
            Check(owned.Begin(c.Get(),rules,slots,941,true),"SV_Depth slice begin");
            owned.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            ownedDraw(owned,rules,depthSlicedPrograms,explicitDepth,command,reader);
            Check(owned.Get(0),owned.Report().dump().c_str());c->DrawInstanced(3,4,0,3);
            for(const auto& eye:owned.Compare(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"SV_Depth slice exact");
            Check(!afw_compact_shader::DepthOnlyCompatible(depthSliceProgram.original,alpha.depthOnly),"slice cannot remove SV_Depth");
            Check(owned.Begin(c.Get(),rules,slots,942,true),"missing slice begin");owned.Operation(c.Get(),clearDepth);
            ownedDraw(owned,rules,ownedPrograms,explicitDepth,command,reader);
            Check(!owned.Get(0)&&owned.Report()["failure"]=="depth_slice_abi","missing slice rejects");
            owned.Reset();bind();

            // Keep the native raster/depth domain for all eight attachments.
            // A sloped EQUAL test, discard, and independent write masks make
            // missing coverage or a changed blend operation observable.
            for(bool screenControl:{false,true})for(bool sharedAtlas:{false,true}){
            Includes materialIncludes;
            auto materialCode=Compile(materialIncludes,R"(
struct V{float4 position:SV_Position;float4 color:COLOR0;};
Texture2D<float> OwnedDepth:register(t17);
Texture2D<float4> OwnedShadow:register(t14);
Texture2D<float> OwnedScreenShadow:register(t45);
struct O{float4 a:SV_Target0,b:SV_Target1,c:SV_Target2,d:SV_Target3,
 e:SV_Target4,f:SV_Target5,g:SV_Target6,h:SV_Target7;};
O main(V v){if(v.color.g<.3)discard;O o;
float4 c=v.color+float4(frac(v.position.x*.17)*.03,frac(v.position.y*.11)*.07,0,0);
c.b+=OwnedDepth.Load(int3(uint2(v.position.xy),0))*.2;
c.r+=OwnedShadow.Load(int3(uint2(v.position.xy),0)).r*.2;
c.g+=OwnedScreenShadow.Load(int3(uint2(v.position.xy),0))*.15;
o.a=o.b=o.c=o.d=o.e=o.f=o.g=o.h=c;return o;}
)",-1,{},"ps_5_0");
            afw_compact_trial::Program materialProgram;
            materialProgram.original.assign(Bytes(materialCode.Get()).begin(),Bytes(materialCode.Get()).end());
            afw_compact_shader::Digest materialHash{};Check(afw_compact_shader::Hash(materialProgram.original,materialHash),"material hash");
            const auto materialName=afw_compact_shader::Hex(materialHash);
            auto materialPrograms=gradientPrograms;materialPrograms[materialName]=materialProgram;
            Ptr<ID3D11PixelShader> materialPS;HR(d->CreatePixelShader(materialCode->GetBufferPointer(),materialCode->GetBufferSize(),nullptr,&materialPS),"native material PS");
            auto materialState=gradientState;materialState["ps"]={{"sha256",materialName},{"bindings",JSON::array({{{"slot",17},{"type",2}},{{"slot",14},{"type",2}},{{"slot",45},{"type",2}}})}};
            afw_compact_trial::DepthStream materialsStream;
            afw_compact_trial::NativeCoordinateMaterials materials;
            std::array<UINT,8> materialTargets{10,11,12,13,14,15,16,17};
            Check(materialsStream.Begin(c.Get(),rules,slots,980,materialTargets),"native material consumer begin");
            materialsStream.Operation(c.Get(),rules,slots,clearDepth);
            for(UINT i=0;i<8;++i){auto op=clearColor;op.view=mrtViews[i].Get();
                materialsStream.Operation(c.Get(),rules,slots,op);c->ClearRenderTargetView(mrtViews[i].Get(),clear);}
            bind();c->VSSetShader(gradientVS.Get(),nullptr,0);c->PSSetShader(depthPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
            auto shadowTD=td;shadowTD.Format=DXGI_FORMAT_R8G8B8A8_UNORM;shadowTD.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
            Ptr<ID3D11Texture2D> nativeShadow;HR(d->CreateTexture2D(&shadowTD,nullptr,&nativeShadow),"native shadow target");
            Ptr<ID3D11RenderTargetView> nativeShadowRT;HR(d->CreateRenderTargetView(nativeShadow.Get(),nullptr,&nativeShadowRT),"native shadow RTV");
            Ptr<ID3D11ShaderResourceView> nativeShadowSRV;HR(d->CreateShaderResourceView(nativeShadow.Get(),nullptr,&nativeShadowSRV),"native shadow SRV");
            slots.push_back({afw_native_targets::Kind::Color,18,nativeShadow,shadowTD});
            rules.keys[{0,18}]=shadowTD.Format;
            Check(owned.Begin(c.Get(),rules,slots,981,false,true,true,true,true,screenControl,sharedAtlas),"native material and shadow depth begin");
            Ptr<ID3D11Texture2D> materialDepth;
            // The copy is shader-readable in the real renderer too.
            D3D11_TEXTURE2D_DESC materialDepthDesc{};depth->GetDesc(&materialDepthDesc);materialDepthDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            HR(d->CreateTexture2D(&materialDepthDesc,nullptr,&materialDepth),"material depth input");
            afw_native_resource::Operation materialCopy;materialCopy.kind=afw_native_resource::Kind::Copy;
            materialCopy.source=depth.Get();materialCopy.destination=materialDepth.Get();
            // Match the captured frame: two previous-frame copies, a full
            // clear and prepass, then replacement before material sampling.
            for(UINT copy=0;copy<2;++copy){owned.Operation(c.Get(),materialCopy);c->CopyResource(materialDepth.Get(),depth.Get());}
            Check(!owned.Failed()&&owned.Report()["materialDepthInputs"]["deferredCopies"]==2,"early copies do not poison producer");
            owned.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            ownedDraw(owned,rules,materialPrograms,gradientState,command,reader);c->DrawInstanced(3,4,0,3);
            owned.Operation(c.Get(),materialCopy);c->CopyResource(materialDepth.Get(),depth.Get());
            D3D11_SHADER_RESOURCE_VIEW_DESC materialDepthView{};materialDepthView.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            materialDepthView.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;materialDepthView.Texture2D.MipLevels=1;
            Ptr<ID3D11ShaderResourceView> materialDepthSRV;HR(d->CreateShaderResourceView(materialDepth.Get(),&materialDepthView,&materialDepthSRV),"material depth SRV");
            // Independent R8 producer uses the original per-eye compute program
            // and a copied depth snapshot. Opposite halves contain different data,
            // so selecting the wrong camera cannot accidentally pass equality.
            auto screenTD=td;screenTD.Format=DXGI_FORMAT_R8_UNORM;screenTD.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
            Ptr<ID3D11Texture2D> screenTexture;HR(d->CreateTexture2D(&screenTD,nullptr,&screenTexture),"screen shadow texture");
            Ptr<ID3D11UnorderedAccessView> screenUAV;HR(d->CreateUnorderedAccessView(screenTexture.Get(),nullptr,&screenUAV),"screen shadow UAV");
            Ptr<ID3D11ShaderResourceView> screenSRV;HR(d->CreateShaderResourceView(screenTexture.Get(),nullptr,&screenSRV),"screen shadow SRV");
            const float screenClear[4]={1,1,1,1};afw_native_resource::Operation screenOp{afw_native_resource::Kind::ClearFloat};
            screenOp.view=screenUAV.Get();screenOp.data=screenClear;owned.Operation(c.Get(),screenOp);c->ClearUnorderedAccessViewFloat(screenUAV.Get(),screenClear);
            afw_compact_trial::NativeScreenShadows::Programs screenPrograms;
            std::array<Ptr<ID3D11ComputeShader>,2> screenShaders;
            std::array<std::string,2> screenNames;
            for(UINT eye=0;eye<2;++eye){
                auto code=Compile(materialIncludes,R"(
Texture2D<float> Depth:register(t0);RWTexture2D<unorm float> Shadow:register(u0);
[numthreads(64,1,1)]void main(uint3 g:SV_GroupID,uint i:SV_GroupIndex){
 if(any(g))return;uint w,h;Shadow.GetDimensions(w,h);
 for(uint p=i;p<(w/2)*h;p+=64){uint2 q=uint2(p%(w/2)+EYE*(w/2),p/(w/2));
 Shadow[q]=Depth.Load(int3(q,0))*.75+EYE*.1;}}
)",-1,{{"EYE",eye?"1":"0"}},"cs_5_0");
                afw_compact_trial::NativeScreenShadows::Program program;program.eye=eye;
                program.code.assign(Bytes(code.Get()).begin(),Bytes(code.Get()).end());
                afw_compact_shader::Digest digest{};Check(afw_compact_shader::Hash(program.code,digest),"screen shadow hash");
                screenNames[eye]=afw_compact_shader::Hex(digest);screenPrograms.emplace(screenNames[eye],program);
                HR(d->CreateComputeShader(program.code.data(),program.code.size(),nullptr,&screenShaders[eye]),"screen shadow shader");
            }
            afw_compact_shadow::Constants screenData{};
            afw_compact_shadow::Write(screenData,0,std::array<float,4>{20,12,.5f,1});
            afw_compact_shadow::Write(screenData,32,std::array<float,2>{2.f/rules.width,1.f/rules.height});
            const auto screenList=afw_compact_shadow::NativeList(screenData,{rules.width/2,rules.height});Check(screenList.DispatchCount>0,"screen shadow tiling");
            afw_compact_shadow::Write(screenData,16,std::array<int,2>{screenList.Dispatch[0].WaveOffset_Shader[0],screenList.Dispatch[0].WaveOffset_Shader[1]});
            afw_compact_trial::Bytes screenBytes(screenData.begin(),screenData.end());
            D3D11_BUFFER_DESC screenBD{};screenBD.ByteWidth=128;screenBD.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA screenInitial{screenBytes.data(),0,0};Ptr<ID3D11Buffer> screenCB;
            HR(d->CreateBuffer(&screenBD,&screenInitial,&screenCB),"screen shadow constants");
            auto screenReader=[&](ID3D11Buffer* b)->const afw_compact_trial::Bytes*{return b==screenCB.Get()?&screenBytes:reader(b);};
            auto screenBufferRaw=screenCB.Get();c->CSSetConstantBuffers(1,1,&screenBufferRaw);
            auto screenDepthRaw=materialDepthSRV.Get();auto screenOutputRaw=screenUAV.Get();
            c->CSSetShaderResources(0,1,&screenDepthRaw);c->CSSetUnorderedAccessViews(0,1,&screenOutputRaw,nullptr);
            JSON screenCommand={{"kind","Dispatch"},{"groups",{screenList.Dispatch[0].WaveCount[0],screenList.Dispatch[0].WaveCount[1],screenList.Dispatch[0].WaveCount[2]}}};
            for(UINT eye=0;eye<2;++eye){
                c->CSSetShader(screenShaders[eye].Get(),nullptr,0);
                JSON screenState={{"kind","compute"},{"cs",{{"sha256",screenNames[eye]}}}};
                owned.Draw(c.Get(),rules,materialPrograms,screenState,screenCommand,screenReader,nullptr,&screenPrograms);
                Check(!owned.Failed(),owned.ScreenShadowReport().dump().c_str());
                Ptr<ID3D11ShaderResourceView> restored;c->CSGetShaderResources(0,1,&restored);Check(restored==materialDepthSRV,"screen shadow depth restored");
                Ptr<ID3D11UnorderedAccessView> restoredUAV;c->CSGetUnorderedAccessViews(0,1,&restoredUAV);Check(restoredUAV==screenUAV,"screen shadow output restored");
                c->Dispatch(screenList.Dispatch[0].WaveCount[0],screenList.Dispatch[0].WaveCount[1],screenList.Dispatch[0].WaveCount[2]);
                auto audit=owned.FlushScreenShadowAudit(c.Get());
                Check(audit["eye"]==eye&&audit["depth"]["changedBytes"]==0&&audit["repeats"]==true,"screen audit checks exact active-eye inputs");
                Check(audit["repeatA_vs_repeatB"]["changedBytes"]==0&&audit["native_vs_repeatA"]["changedBytes"]==0,"deterministic shader repeat is exact");
                Check(owned.FlushScreenShadowAudit(c.Get()).is_null(),"screen audit finishes once");
            }
            ID3D11UnorderedAccessView* noScreenOutput=nullptr;c->CSSetUnorderedAccessViews(0,1,&noScreenOutput,nullptr);
            ID3D11ShaderResourceView* noScreenInput=nullptr;c->CSSetShaderResources(0,1,&noScreenInput);
            for(const auto& eye:owned.CompareScreenShadows(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"independent screen shadows exact");
            if(screenControl){
                const float different[4]={.21f,.21f,.21f,.21f};c->ClearUnorderedAccessViewFloat(screenUAV.Get(),different);
                for(const auto& eye:owned.CompareScreenShadows(c.Get()))Check(eye["comparison"]["changedBytes"]>0,"native control input deliberately differs from owned output");
            }
            // Original pixel shader, independently sampled root depth, preserved
            // read-only DSV and two blended producer draws with different scissors.
            auto shadowCode=Compile(materialIncludes,R"(
struct V{float4 position:SV_Position;float4 color:COLOR0;};
Texture2D<float> RootDepth:register(t2);
float4 main(V v):SV_Target{float z=RootDepth.Load(int3(uint2(v.position.xy),0));return float4(z*.3+v.color.r*.4,.2,.1,.4);}
)",-1,{},"ps_5_0");
            afw_compact_trial::Program shadowProgram;shadowProgram.original.assign(Bytes(shadowCode.Get()).begin(),Bytes(shadowCode.Get()).end());
            afw_compact_shader::Digest shadowHash{};Check(afw_compact_shader::Hash(shadowProgram.original,shadowHash),"shadow shader hash");
            const auto shadowName=afw_compact_shader::Hex(shadowHash);materialPrograms[shadowName]=shadowProgram;
            Ptr<ID3D11PixelShader> shadowPS;HR(d->CreatePixelShader(shadowCode->GetBufferPointer(),shadowCode->GetBufferSize(),nullptr,&shadowPS),"shadow PS");
            auto shadowState=gradientState;shadowState["ps"]={{"sha256",shadowName},{"bindings",JSON::array({{{"slot",2},{"type",2}}})}};
            auto shadowClear=clearColor;shadowClear.view=nativeShadowRT.Get();owned.Operation(c.Get(),shadowClear);c->ClearRenderTargetView(nativeShadowRT.Get(),clear);
            const uint64_t oldShadowBudget=materialsStream.Report()["budgetBytesPerEye"];
            Check(materialsStream.RetainAuxiliaryColor(rules,slots,18),"retain independent shadow consumer image");
            Check(materialsStream.Report()["budgetBytesPerEye"]==oldShadowBudget+uint64_t(rules.width/2)*rules.height*4,"bounded retained shadow allocation");
            Check(!materialsStream.RetainAuxiliaryColor(rules,slots,18),"duplicate retained shadow rejected");
            Check(materialsStream.Report()["budgetBytesPerEye"]==oldShadowBudget+uint64_t(rules.width/2)*rules.height*4,"duplicate shadow cannot increase budget");
            Check(!materialsStream.ImportOwnedShadowMask(c.Get(),owned.ShadowSource(),
                {owned.ShadowImage(0),owned.ShadowImage(1)},owned.ShadowRevision(),sharedAtlas),"shadow import needs observed clear");
            materialsStream.Operation(c.Get(),rules,slots,shadowClear);
            auto nativeShadowRaw=nativeShadowRT.Get();c->OMSetRenderTargets(1,&nativeShadowRaw,readOnly.Get());
            c->PSSetShader(shadowPS.Get(),nullptr,0);auto shadowDepthRaw=sampled.Get();c->PSSetShaderResources(2,1,&shadowDepthRaw);
            D3D11_DEPTH_STENCIL_DESC shadowDepthState{};shadowDepthState.DepthEnable=TRUE;shadowDepthState.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
            shadowDepthState.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;shadowDepthState.StencilEnable=TRUE;shadowDepthState.StencilReadMask=255;
            shadowDepthState.FrontFace.StencilFunc=shadowDepthState.BackFace.StencilFunc=D3D11_COMPARISON_EQUAL;
            shadowDepthState.FrontFace.StencilFailOp=shadowDepthState.FrontFace.StencilDepthFailOp=shadowDepthState.FrontFace.StencilPassOp=D3D11_STENCIL_OP_KEEP;
            shadowDepthState.BackFace=shadowDepthState.FrontFace;
            Ptr<ID3D11DepthStencilState> shadowDS;HR(d->CreateDepthStencilState(&shadowDepthState,&shadowDS),"shadow depth state");c->OMSetDepthStencilState(shadowDS.Get(),7);
            D3D11_BLEND_DESC shadowBlendDesc{};auto& sb=shadowBlendDesc.RenderTarget[0];sb.BlendEnable=TRUE;sb.SrcBlend=D3D11_BLEND_SRC_ALPHA;
            sb.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;sb.BlendOp=sb.BlendOpAlpha=D3D11_BLEND_OP_ADD;sb.SrcBlendAlpha=D3D11_BLEND_ONE;sb.DestBlendAlpha=D3D11_BLEND_ZERO;sb.RenderTargetWriteMask=15;
            Ptr<ID3D11BlendState> shadowBlend;HR(d->CreateBlendState(&shadowBlendDesc,&shadowBlend),"shadow blend");c->OMSetBlendState(shadowBlend.Get(),nullptr,UINT_MAX);
            for(UINT pass=0;pass<2;++pass){
                auto scissorRaster=rd;scissorRaster.ScissorEnable=pass!=0;Ptr<ID3D11RasterizerState> sr;HR(d->CreateRasterizerState(&scissorRaster,&sr),"shadow scissor raster");
                c->RSSetState(sr.Get());D3D11_RECT clipped{0,4,50,30};c->RSSetScissorRects(1,&clipped);
                owned.Draw(c.Get(),rules,materialPrograms,shadowState,command,reader);
                Check(!owned.Failed(),owned.Report().dump().c_str());
                Ptr<ID3D11DepthStencilView> restored;c->OMGetRenderTargets(0,nullptr,&restored);Check(restored==readOnly,"shadow readonly DSV restored");
                Ptr<ID3D11ShaderResourceView> restoredSample;c->PSGetShaderResources(2,1,&restoredSample);Check(restoredSample==sampled,"shadow depth input restored");
                c->DrawInstanced(3,4,0,3);
                for(const auto& eye:owned.CompareShadow(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"each blended shadow producer matches native");
                const auto revision=owned.ShadowRevision();
                Check(!materialsStream.ImportOwnedShadowMask(c.Get(),owned.ShadowSource(),
                    {owned.ShadowImage(0),owned.ShadowImage(1)},revision,!sharedAtlas),
                    "shadow import rejects a mismatching explicit storage layout");
                Check(materialsStream.ImportOwnedShadowMask(c.Get(),owned.ShadowSource(),
                    {owned.ShadowImage(0),owned.ShadowImage(1)},revision,sharedAtlas),"owned shadow feeds compact consumers");
                for(UINT eye=0;eye<2;++eye){
                    auto actual=materialsStream.Get(nativeShadow.Get(),eye);auto expected=afw_compact_trial::Scratch(d.Get(),actual);
                    Check(expected&&afw_compact_trial::Crop(c.Get(),nativeShadow.Get(),expected.Get(),eye),"shadow reference crop");
                    Check(afw_compact_trial::SceneComparison::Compare(c.Get(),expected.Get(),actual)["changedBytes"]==0,"compact shadow input exact");
                }
                Check(materialsStream.ImportOwnedShadowMask(c.Get(),owned.ShadowSource(),
                    {owned.ShadowImage(0),owned.ShadowImage(1)},revision,sharedAtlas)&&materialsStream.Report()["ownedShadowImports"]==pass+1,
                    "repeated consumer does not copy unchanged shadow");
                Check(!materialsStream.ImportOwnedShadowMask(c.Get(),owned.ShadowSource(),
                    {owned.ShadowImage(0),owned.ShadowImage(1)},revision-1,sharedAtlas),"stale shadow revision rejected");
                Check(!materialsStream.ImportOwnedShadowMask(c.Get(),owned.ShadowSource(),
                    {nativeShadow.Get(),nativeShadow.Get()},revision,sharedAtlas),"native shadow alias rejected even at cached revision");
            }
            Check(owned.ShadowReport()["draws"]==2&&owned.ShadowReport()["depthInputBindings"][shadowName+":2"]==2,"shadow producer accounting");
            Check(afw_compact_trial::DepthStream::ReadsResource(c.Get(),shadowState,color.Get())==false,"unbound resource not read");
            // A third independent clear changes the revision. Poison the native
            // reference alone to prove the import cannot silently fall back.
            auto savedShadow=afw_compact_trial::Scratch(d.Get(),nativeShadow.Get());Check(savedShadow,"shadow backup");
            c->CopyResource(savedShadow.Get(),nativeShadow.Get());
            owned.Operation(c.Get(),shadowClear);materialsStream.Operation(c.Get(),rules,slots,shadowClear);
            const float poisonShadow[4]={.91f,.82f,.73f,.64f};c->ClearRenderTargetView(nativeShadowRT.Get(),poisonShadow);
            Check(materialsStream.ImportOwnedShadowMask(c.Get(),owned.ShadowSource(),
                {owned.ShadowImage(0),owned.ShadowImage(1)},owned.ShadowRevision(),sharedAtlas),"new clear advances shadow consumer");
            for(UINT eye=0;eye<2;++eye){
                auto actual=materialsStream.Get(nativeShadow.Get(),eye);auto expected=afw_compact_trial::Scratch(d.Get(),actual);
                Check(afw_compact_trial::Crop(c.Get(),owned.ShadowImage(eye),expected.Get(),eye),"owned shadow crop");
                Check(afw_compact_trial::SceneComparison::Compare(c.Get(),expected.Get(),actual)["changedBytes"]==0,"poisoned native reference cannot supply shadow");
                Check(afw_compact_trial::Crop(c.Get(),nativeShadow.Get(),expected.Get(),eye),"poison shadow crop");
                Check(afw_compact_trial::SceneComparison::Compare(c.Get(),expected.Get(),actual)["changedBytes"]>0,"native poison remains different");
            }
            // Restore both producer and reference for the existing material tests.
            for(UINT eye=0;eye<2;++eye)c->CopyResource(owned.ShadowImage(eye),savedShadow.Get());
            c->CopyResource(nativeShadow.Get(),savedShadow.Get());
            c->RSSetState(raster.Get());c->OMSetBlendState(nullptr,nullptr,UINT_MAX);c->OMSetDepthStencilState(nullptr,0);
            ID3D11ShaderResourceView* noShadowDepth=nullptr;c->PSSetShaderResources(2,1,&noShadowDepth);
            auto materialDepthRaw=materialDepthSRV.Get();c->PSSetShaderResources(17,1,&materialDepthRaw);
            c->OMSetRenderTargets(8,mrtRaw.data(),ds.Get());c->PSSetShader(materialPS.Get(),nullptr,0);c->OMSetDepthStencilState(equal.Get(),0);
            auto materialShadowRaw=nativeShadowSRV.Get();c->PSSetShaderResources(14,1,&materialShadowRaw);
            auto screenMaterialRaw=screenSRV.Get();c->PSSetShaderResources(45,1,&screenMaterialRaw);
            D3D11_BLEND_DESC masks{};masks.IndependentBlendEnable=TRUE;
            for(UINT i=0;i<8;++i)masks.RenderTarget[i].RenderTargetWriteMask=BYTE(i%3==0?15:i%3==1?7:3);
            Ptr<ID3D11BlendState> materialBlend;HR(d->CreateBlendState(&masks,&materialBlend),"material write masks");
            c->OMSetBlendState(materialBlend.Get(),nullptr,UINT_MAX);
            Check(afw_compact_trial::NativeCoordinateMaterials::Eligible(c.Get(),materialState,command),"eight-output draw selected");
            for(UINT pass=0;pass<2;++pass){
                const auto* views=materials.Prepare(c.Get(),materialsStream,rules);Check(views,materials.Report().dump().c_str());
                for(UINT i=0;i<8;++i)Check((*views)[0][i]==(*views)[1][i]&&
                    afw_compact_trial::Texture((*views)[0][i].Get())!=mrtImages[i],"one private atlas per material attachment");
                const auto depthRevision=owned.Revision();
                owned.Draw(c.Get(),rules,materialPrograms,materialState,command,reader,views);
                Check(owned.Revision()==depthRevision,"read-only material preserves depth revision");
                Check(!owned.Failed(),owned.Report().dump().c_str());materials.Commit();
                Ptr<ID3D11PixelShader> restoredPS;c->PSGetShader(&restoredPS,nullptr,nullptr);Check(restoredPS==materialPS,"material PS restored");
                Ptr<ID3D11ShaderResourceView> restoredSRV;c->PSGetShaderResources(17,1,&restoredSRV);Check(restoredSRV==materialDepthSRV,"native material depth input restored");
                std::array<ID3D11RenderTargetView*,8> restoredRT{};Ptr<ID3D11DepthStencilView> restoredDepth;
                c->OMGetRenderTargets(8,restoredRT.data(),&restoredDepth);Check(restoredDepth==ds,"material DSV restored");
                for(UINT i=0;i<8;++i){Check(restoredRT[i]==mrtRaw[i],"native material RTV restored");restoredRT[i]->Release();}
                c->DrawInstanced(3,4,0,3);
            }
            Check(materials.Report()["compactSeeds"]==16&&materials.Report()["consumerFlushes"]==0,"material attachments retained across draws");
            uint64_t atlasBytes=0;
            for(const auto& image:mrtImages){D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);
                atlasBytes+=uint64_t(desc.Width)*desc.Height*afw_native_mirror::ImageComparison::Bytes(desc.Format);}
            Check(materials.Report()["allocationCount"]==8&&materials.Report()["bytes"]==atlasBytes&&
                materials.Report()["previousLayoutBytes"]==atlasBytes*2&&materials.Report()["initialClears"]==0,
                "shared material atlas halves allocation bytes and needs no redundant clear");
            Check(owned.Report()["materialDepthInputs"]["copyEvents"]==1&&owned.Report()["materialDepthInputs"]["reads"]==6&&
                owned.Report()["materialDepthInputs"]["resolvedDeferredCopies"]==1&&owned.Report()["materialDepthInputs"]["pendingCopies"]==0&&
                owned.Report()["materialNativeScreenInputBindings"].empty(),"material shader uses independent copied depth");
            afw_compact_trial::NativeCoordinateMaterials::Access unrelated;
            Check(materials.Flush(c.Get(),materialsStream,&unrelated)&&materials.Dirty()&&materials.Report()["consumerFlushes"]==0,
                "unrelated command leaves material exports pending");
            unrelated.writes.insert(mrtImages[0].Get());
            Check(materials.Flush(c.Get(),materialsStream,&unrelated,true)&&materials.Report()["consumerFlushes"]==0,
                "another producer draw can keep its own atlas pending");
            Check(materials.Flush(c.Get(),materialsStream,&unrelated)&&materials.Report()["consumerFlushes"]==1,
                "foreign writer receives current destination contents");
            unrelated.writes.clear();unrelated.reads.insert(mrtImages[1].Get());
            Check(materials.Flush(c.Get(),materialsStream,&unrelated)&&materials.Report()["consumerFlushes"]==2,
                "consumer receives only its referenced dirty color");
            auto accessState=materialState;accessState["vs"]["bindings"]=JSON::array();
            const auto capturedAccess=afw_compact_trial::NativeCoordinateMaterials::Access::Capture(c.Get(),accessState);
            Check(capturedAccess.complete&&capturedAccess.reads.contains(nativeShadow.Get())&&capturedAccess.writes.contains(mrtImages[0].Get()),
                "command access follows actual reflected shader bindings and outputs");
            accessState["gs"]={{"bindings",JSON::array()}};
            Check(!afw_compact_trial::NativeCoordinateMaterials::Access::Capture(c.Get(),accessState).complete,
                "unknown shader stages require conservative full export");
            afw_native_resource::Operation exportCopy{afw_native_resource::Kind::Copy};
            exportCopy.source=mrtImages[2].Get();exportCopy.destination=mrtImages[3].Get();
            auto operationAccess=afw_compact_trial::NativeCoordinateMaterials::Access::ForOperation(exportCopy);
            Check(operationAccess.complete&&operationAccess.reads.contains(exportCopy.source)&&
                operationAccess.writes.contains(exportCopy.destination),"copy access includes source and destination");
            Check(materials.Flush(c.Get(),materialsStream,&operationAccess)&&materials.Report()["consumerFlushes"]==4&&
                materials.Report()["operationExports"]==2&&materials.Report()["operationDeferredChecks"]==4,
                "copy boundary preserves both affected images and defers unrelated attachments");
            afw_native_resource::Operation exportClear{afw_native_resource::Kind::ClearView};exportClear.view=mrtViews[4].Get();
            operationAccess=afw_compact_trial::NativeCoordinateMaterials::Access::ForOperation(exportClear);
            Check(operationAccess.complete&&operationAccess.writes.contains(mrtImages[4].Get())&&
                materials.Flush(c.Get(),materialsStream,&operationAccess)&&materials.Report()["consumerFlushes"]==5,
                "view operation preserves only its affected target");
            afw_native_resource::Operation exportUnknown{afw_native_resource::Kind::CommandList};
            operationAccess=afw_compact_trial::NativeCoordinateMaterials::Access::ForOperation(exportUnknown);
            Check(!operationAccess.complete&&materials.Flush(c.Get(),materialsStream,&operationAccess)&&
                !materials.Dirty()&&materials.Report()["consumerFlushes"]==8,
                "opaque command lists retain complete export fallback");
            afw_compact_trial::NativeCoordinateMaterials::Access unknownAccess;unknownAccess.complete=false;
            Check(materials.Flush(c.Get(),materialsStream,&unknownAccess),"unknown access commits every native-address material output");
            for(const auto& eye:materialsStream.CompareColors(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"all material channels and EQUAL coverage match native");
            for(const auto& eye:owned.Compare(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"material depth/stencil remains exact");
            Check(materials.Report()["consumerFlushes"]==8&&materials.Report()["nativeColorSeeds"]==0,"one compact commit per material attachment");
            Check(materials.Flush(c.Get(),materialsStream)&&materials.Report()["consumerFlushes"]==8,"clean material boundary does no copy");
            Check(materials.Prepare(c.Get(),materialsStream,rules)&&materials.Report()["compactSeeds"]==16&&
                materials.Report()["seedReuses"]==8&&materials.Report()["avoidedSeedBytes"]==atlasBytes,
                "reading committed material colors does not require copying them back");
            for(UINT i=0;i<8;++i){auto op=clearColor;op.view=mrtViews[i].Get();
                materialsStream.Operation(c.Get(),rules,slots,op);c->ClearRenderTargetView(mrtViews[i].Get(),clear);}
            auto refreshed=materials.Prepare(c.Get(),materialsStream,rules);Check(refreshed,"material reseed after clear");
            owned.Draw(c.Get(),rules,materialPrograms,materialState,command,reader,refreshed);materials.Commit();c->DrawInstanced(3,4,0,3);
            Check(materials.Report()["compactSeeds"]==32&&materials.Flush(c.Get(),materialsStream),"new cleared lineage imported");
            for(const auto& eye:materialsStream.CompareColors(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"clear cannot resurrect stale material color");
            Check(!materialsStream.ImportMaterialColor(c.Get(),mrtImages[0].Get(),{mrtImages[0].Get(),mrtImages[0].Get()}),"native scene image is not an owned material import");
            const auto copiedRevision=materialsStream.ContentRevision(mrtImages[0].Get());
            afw_native_resource::Operation copied;copied.kind=afw_native_resource::Kind::Copy;
            copied.source=mrtImages[1].Get();copied.destination=mrtImages[0].Get();
            materialsStream.Operation(c.Get(),rules,slots,copied);c->CopyResource(copied.destination,copied.source);
            Check(materialsStream.ContentRevision(mrtImages[0].Get())>copiedRevision,"copy advances image revision");
            const auto copiedViews=materials.Prepare(c.Get(),materialsStream,rules);
            Check(copiedViews&&materials.Report()["compactSeeds"]==34&&materials.Report()["seedReuses"]==15,
                "external copy refreshes only the changed atlas");
            for(UINT i=0;i<8;++i)for(UINT eye=0;eye<2;++eye){
                auto compact=materialsStream.Get(mrtImages[i].Get(),eye);
                auto atlas=afw_compact_trial::Texture((*copiedViews)[eye][i].Get());
                auto cropped=afw_compact_trial::Scratch(d.Get(),compact);
                Check(afw_compact_trial::Crop(c.Get(),atlas.Get(),cropped.Get(),eye)&&
                    afw_compact_trial::SceneComparison::Compare(c.Get(),compact,cropped.Get())["changedBytes"]==0,
                    "cached and refreshed atlas contents both match current owned colors");
            }
            afw_compact_trial::NativeCoordinateMaterials interrupted;
            Check(interrupted.Prepare(c.Get(),materialsStream,rules),"dirty revision fixture");interrupted.Commit();
            auto intervening=clearColor;intervening.view=mrtViews[0].Get();
            materialsStream.Operation(c.Get(),rules,slots,intervening);c->ClearRenderTargetView(mrtViews[0].Get(),clear);
            Check(!interrupted.Prepare(c.Get(),materialsStream,rules)&&
                interrupted.Report()["failure"]=="material_dirty_source_changed","cannot overwrite an intervening producer with stale dirty color");
            Check(owned.ShadowReport()["materialInputBindings"][materialName+":14"]==3&&owned.ShadowReport()["nativeColorSeeds"]==0,owned.ShadowReport().dump().c_str());
            const auto shadowImages=sharedAtlas?1u:2u;
            const auto maskReport=owned.ShadowReport(),screenReport=owned.ScreenShadowReport();
            Check(owned.SharedShadowAtlas()==sharedAtlas&&
                (owned.ShadowImage(0)==owned.ShadowImage(1))==sharedAtlas&&
                maskReport["sharedAtlas"]==sharedAtlas&&maskReport["physicalImages"]==shadowImages&&
                maskReport["allocationBytes"]==uint64_t(td.Width)*td.Height*4*shadowImages&&
                maskReport["clearCalls"]==maskReport["clears"].get<UINT>()*shadowImages,
                "raster shadow atlas allocates and clears only its physical images");
            Check(screenReport["sharedAtlas"]==sharedAtlas&&screenReport["physicalImages"]==shadowImages&&
                screenReport["allocationBytes"]==uint64_t(td.Width)*td.Height*shadowImages&&
                screenReport["clearCalls"]==screenReport["clears"].get<UINT>()*shadowImages,
                "screen shadow atlas allocates and clears only its physical images");
            Check(owned.ScreenShadowReport()["materialReads"]==3&&owned.ScreenShadowReport()["dispatches"]==JSON::array({1,1}),"screen shadow producer feeds materials");
            Check(owned.ScreenShadowReport()["nativeMaterialControlReads"]==(screenControl?3:0)&&
                owned.ScreenShadowReport()["auditDispatches"]==JSON::array({1,1})&&owned.ScreenShadowReport()["auditReadbackBytes"]>0,"diagnostic control is explicitly accounted");
            afw_compact_trial::NativeScreenShadows earlyScreen;earlyScreen.Begin(rules.width,rules.height);
            Check(earlyScreen.Operation(c.Get(),screenOp),"screen shadow observed clear");
            Check(!earlyScreen.PrepareInput(c.Get(),screenSRV.Get(),"test:45"),"screen shadow read before producer rejected");
            ID3D11ShaderResourceView* emptyScreen=nullptr;c->PSSetShaderResources(45,1,&emptyScreen);
            c->CSSetUnorderedAccessViews(0,1,&screenOutputRaw,nullptr);
            afw_compact_trial::NativeScreenShadows unknownScreen;unknownScreen.Begin(rules.width,rules.height);
            Check(unknownScreen.Operation(c.Get(),screenOp),"screen shadow negative clear");
            Check(!unknownScreen.Dispatch(c.Get(),{},JSON(),screenCommand,screenReader,
                [](auto*){return true;},[](auto*,UINT)->ID3D11ShaderResourceView*{return nullptr;}),"unknown screen shadow writer rejected");
            afw_compact_trial::NativeScreenShadows badWave;badWave.Begin(rules.width,rules.height);
            Check(badWave.Operation(c.Get(),screenOp),"bad wave clear");
            auto badCommand=screenCommand;badCommand["groups"][0]=65;
            Check(!badWave.Dispatch(c.Get(),screenPrograms,{{"cs",{{"sha256",screenNames[1]}}}},badCommand,screenReader,
                [](auto*){return true;},[](auto*,UINT)->ID3D11ShaderResourceView*{return nullptr;}),"wrong screen shadow wave layout rejected");
            c->CSSetUnorderedAccessViews(0,1,&noScreenOutput,nullptr);
            afw_native_resource::Operation invalidShadow{afw_native_resource::Kind::Copy};invalidShadow.destination=nativeShadow.Get();invalidShadow.source=color.Get();
            owned.Operation(c.Get(),invalidShadow);Check(owned.Failed(),"unowned shadow overwrite rejected");
            afw_compact_trial::NativeShadowMask earlyShadow;Check(earlyShadow.Begin(c.Get(),rules,slots),"shadow negative fixture");
            Check(!earlyShadow.PrepareInput(c.Get(),nativeShadowSRV.Get()),"shadow read before clear rejected");
            slots.pop_back();
            ID3D11ShaderResourceView* emptyDepth=nullptr;c->PSSetShaderResources(17,1,&emptyDepth);c->PSSetShaderResources(14,1,&emptyDepth);c->PSSetShaderResources(45,1,&emptyDepth);
            c->OMSetBlendState(nullptr,nullptr,UINT_MAX);c->OMSetDepthStencilState(nullptr,0);owned.Reset();bind();
            }

            // Forward color/velocity/alpha share the original raster domain
            // and owned depth. Audit at export, before later post overwrites.
            for(bool matchedControl:{false,true}){
            auto forwardSlots=slots;auto forwardRules=rules;
            std::array<Ptr<ID3D11Texture2D>,3> targets;
            std::array<Ptr<ID3D11RenderTargetView>,3> outputs;
            std::array<ID3D11RenderTargetView*,3> raw{};
            constexpr UINT ids[]{1,85,3};
            constexpr DXGI_FORMAT formats[]{DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R8G8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM};
            for(UINT i=0;i<3;++i){
                auto desc=td;desc.Format=formats[i];desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
                HR(d->CreateTexture2D(&desc,nullptr,&targets[i]),"forward target");
                HR(d->CreateRenderTargetView(targets[i].Get(),nullptr,&outputs[i]),"forward RTV");raw[i]=outputs[i].Get();
                std::erase_if(forwardSlots,[&](const auto& s){return s.kind==afw_native_targets::Kind::Color&&s.id==ids[i];});
                forwardSlots.push_back({afw_native_targets::Kind::Color,ids[i],targets[i],desc});forwardRules.keys[{0,ids[i]}]=formats[i];
            }
            afw_compact_trial::DepthStream forwardStream;afw_compact_trial::NativeCoordinateMaterials forwardOwner;
            const std::array<UINT,2> retained{1,3};
            Check(forwardStream.Begin(c.Get(),forwardRules,forwardSlots,985,retained),"forward stream begin");
            const uint64_t beforeBudget=forwardStream.Report()["budgetBytesPerEye"];
            Check(forwardStream.RetainAuxiliaryColor(forwardRules,forwardSlots,85),"forward RG8 retention");
            Check(forwardStream.Report()["budgetBytesPerEye"]==beforeBudget+uint64_t(rules.width/2)*rules.height*2,"exact RG8 reserve");
            Check(!forwardStream.RetainAuxiliaryColor(forwardRules,forwardSlots,85),"duplicate RG8 retention rejected");
            bind();c->VSSetShader(gradientVS.Get(),nullptr,0);c->PSSetShader(depthPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
            afw_compact_trial::NativeCoordinateDepth forwardDepth;
            Check(forwardDepth.Begin(c.Get(),forwardRules,forwardSlots,986,true,true,false,false,false,false,true),"forward depth owner");
            forwardDepth.Operation(c.Get(),clearDepth);forwardStream.Operation(c.Get(),forwardRules,forwardSlots,clearDepth);
            c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            // A regular depth prepass, followed by a shader-readable copy.
            auto forwardPrograms=gradientPrograms;
            auto prepassState=gradientState;prepassState["ps"]=nullptr;c->PSSetShader(nullptr,nullptr,0);
            ownedDraw(forwardDepth,forwardRules,forwardPrograms,prepassState,command,reader);c->DrawInstanced(3,4,0,3);
            Ptr<ID3D11Texture2D> copiedDepth;auto depthDesc=td;depthDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            HR(d->CreateTexture2D(&depthDesc,nullptr,&copiedDepth),"forward copied depth");
            afw_native_resource::Operation copyDepthOp{afw_native_resource::Kind::Copy};copyDepthOp.source=depth.Get();copyDepthOp.destination=copiedDepth.Get();
            forwardDepth.Operation(c.Get(),copyDepthOp);c->CopyResource(copiedDepth.Get(),depth.Get());
            D3D11_SHADER_RESOURCE_VIEW_DESC depthView{};depthView.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;depthView.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;depthView.Texture2D.MipLevels=1;
            Ptr<ID3D11ShaderResourceView> copiedSRV;HR(d->CreateShaderResourceView(copiedDepth.Get(),&depthView,&copiedSRV),"forward depth SRV");
            Includes includes;auto code=Compile(includes,R"(
struct V{float4 position:SV_Position;float4 color:COLOR0;};
Texture2D<float> Depth:register(t3);
struct O{float4 color:SV_Target0;float2 velocity:SV_Target1;float4 alpha:SV_Target2;};
O main(V v){if(v.color.g<.3)discard;O o;float z=Depth.Load(int3(uint2(v.position.xy),0));
o.color=float4(v.color.r,z,frac(v.position.x*.17),.4);o.velocity=float2(v.color.g,z);o.alpha=float4(z,.2,v.color.r,.5);return o;}
)",-1,{},"ps_5_0");
            afw_compact_trial::Program program;program.original.assign(Bytes(code.Get()).begin(),Bytes(code.Get()).end());
            afw_compact_shader::Digest digest{};Check(afw_compact_shader::Hash(program.original,digest),"forward PS hash");
            const auto name=afw_compact_shader::Hex(digest);forwardPrograms[name]=program;
            Ptr<ID3D11PixelShader> pixel;HR(d->CreatePixelShader(program.original.data(),program.original.size(),nullptr,&pixel),"forward PS");
            auto forwardState=gradientState;forwardState["ps"]={{"sha256",name},{"bindings",JSON::array({{{"slot",3},{"type",2}}})}};
            c->PSSetShader(pixel.Get(),nullptr,0);auto depthRaw=copiedSRV.Get();c->PSSetShaderResources(3,1,&depthRaw);
            c->OMSetRenderTargets(3,raw.data(),ds.Get());
            Check(afw_compact_trial::NativeCoordinateMaterials::ForwardEligible(c.Get(),forwardState,command,forwardSlots),"exact forward layout eligible");
            auto wrong=forwardSlots;for(auto& s:wrong)if(s.kind==afw_native_targets::Kind::Color&&s.id==85)s.id=84;
            Check(!afw_compact_trial::NativeCoordinateMaterials::ForwardEligible(c.Get(),forwardState,command,wrong),"forward target identity required");
            std::swap(raw[0],raw[1]);c->OMSetRenderTargets(3,raw.data(),ds.Get());
            Check(!afw_compact_trial::NativeCoordinateMaterials::ForwardEligible(c.Get(),forwardState,command,forwardSlots),"misordered forward targets rejected");
            std::swap(raw[0],raw[1]);c->OMSetRenderTargets(2,raw.data(),ds.Get());
            Check(!afw_compact_trial::NativeCoordinateMaterials::ForwardEligible(c.Get(),forwardState,command,forwardSlots),"missing forward target rejected");
            std::array<ID3D11RenderTargetView*,4> extra{raw[0],raw[1],raw[2],rt.Get()};c->OMSetRenderTargets(4,extra.data(),ds.Get());
            Check(!afw_compact_trial::NativeCoordinateMaterials::ForwardEligible(c.Get(),forwardState,command,forwardSlots),"extra forward target rejected");
            c->OMSetRenderTargets(3,raw.data(),ds.Get());
            for(UINT i:{0u,2u}){auto op=clearColor;op.view=outputs[i].Get();forwardStream.Operation(c.Get(),forwardRules,forwardSlots,op);c->ClearRenderTargetView(outputs[i].Get(),clear);}
            afw_compact_trial::NativeCoordinateMaterials uninitialized;
            Check(!uninitialized.PrepareForward(c.Get(),forwardStream,forwardRules,forwardSlots),"forward velocity needs observed initialization");
            auto velocityClear=clearColor;velocityClear.view=outputs[1].Get();forwardStream.Operation(c.Get(),forwardRules,forwardSlots,velocityClear);c->ClearRenderTargetView(outputs[1].Get(),clear);
            if(matchedControl){const float inherited[4]{.4f,.3f,.2f,1};c->ClearRenderTargetView(outputs[0].Get(),inherited);}
            D3D11_BLEND_DESC blending{};blending.IndependentBlendEnable=TRUE;
            for(UINT i=0;i<3;++i){auto& b=blending.RenderTarget[i];b.RenderTargetWriteMask=i==2?7:15;b.BlendEnable=TRUE;b.SrcBlend=D3D11_BLEND_SRC_ALPHA;b.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlendAlpha=D3D11_BLEND_ZERO;}
            // RG8 has no alpha: use explicit factors independent of an absent channel.
            blending.RenderTarget[1].SrcBlend=D3D11_BLEND_ONE;blending.RenderTarget[1].DestBlend=D3D11_BLEND_ZERO;
            Ptr<ID3D11BlendState> blend;HR(d->CreateBlendState(&blending,&blend),"forward blending");c->OMSetBlendState(blend.Get(),nullptr,UINT_MAX);
            auto scissorDesc=rd;scissorDesc.ScissorEnable=TRUE;Ptr<ID3D11RasterizerState> clipped;HR(d->CreateRasterizerState(&scissorDesc,&clipped),"forward scissor");c->RSSetState(clipped.Get());
            for(UINT pass=0;pass<3;++pass){
                D3D11_RECT scissor{LONG(pass*4),2,LONG(rules.width-pass*3),LONG(rules.height-2)};c->RSSetScissorRects(1,&scissor);
                c->OMSetDepthStencilState(pass==2?nullptr:equal.Get(),0);const auto revision=forwardDepth.Revision();
                auto views=forwardOwner.PrepareForward(c.Get(),forwardStream,forwardRules,forwardSlots);Check(views,forwardOwner.Report().dump().c_str());
                if(matchedControl)Check(forwardOwner.PrepareMatchedAudit(c.Get()),"matched starting colors prepared");
                forwardDepth.Draw(c.Get(),forwardRules,forwardPrograms,forwardState,command,reader,views,nullptr,false,false,true);
                Check(!forwardDepth.Failed(),forwardDepth.Report().dump().c_str());forwardOwner.Commit();
                if(matchedControl){
                    auto savedColor=afw_compact_trial::Scratch(d.Get(),targets[0].Get()),savedDepth=afw_compact_trial::Scratch(d.Get(),depth.Get());
                    c->CopyResource(savedColor.Get(),targets[0].Get());c->CopyResource(savedDepth.Get(),depth.Get());
                    Check(forwardOwner.ReplayMatchedAudit(c.Get(),command,depth.Get(),revision,forwardDepth.Revision()),"original stereo control draw");
                    Check(afw_compact_trial::SceneComparison::Compare(c.Get(),savedColor.Get(),targets[0].Get())["changedBytes"]==0&&
                        afw_compact_trial::SceneComparison::Compare(c.Get(),savedDepth.Get(),depth.Get())["changedBytes"]==0,"audit never writes native color or depth");
                }
                c->DrawInstanced(3,4,0,3);
                Check(forwardDepth.Revision()==revision+(pass==2?1:0),"forward depth revision follows writes");
                if(pass==1){afw_compact_trial::NativeCoordinateMaterials::Access access;access.reads.insert(targets[1].Get());
                    Check(forwardOwner.Flush(c.Get(),forwardStream,&access,false,true)&&forwardOwner.Report()["consumerFlushes"]==1,"partial forward export");}
            }
            Check(forwardDepth.Report()["materialDraws"]==0&&forwardDepth.ForwardDrawCount()==3&&forwardDepth.Report()["forwardPrograms"][name]==3,"forward separate draw census");
            Check(forwardOwner.Flush(c.Get(),forwardStream,nullptr,false,true),"final forward export");
            auto audit=forwardOwner.AuditResults(c.Get(),forwardSlots);Check(audit.size()==6,"all forward output eyes audited");
            auto correct=[&](const auto& row){return row["drawsAtCapture"]==3&&row["comparison"]["available"]&&
                (matchedControl&&row["target"]==1?row["comparison"]["changedBytes"].template get<uint64_t>()>0:row["comparison"]["changedBytes"]==0);};
            for(const auto& row:audit)Check(correct(row),"forward audit preserves inherited input difference");
            if(matchedControl){
                const auto matched=forwardOwner.MatchedAuditResults(c.Get()),initial=forwardOwner.SeedAuditResults(c.Get());
                Check(matched.size()==2&&initial.size()==2&&forwardOwner.Report()["matchedAuditDraws"]==3&&forwardOwner.Report()["auditNativeDepthCopies"]==1,"bounded matched reference accounting");
                for(const auto& row:matched)Check(row["comparison"]["changedBytes"]==0&&row["drawsAtCapture"]==3,"matched input forward output exact");
                for(const auto& row:initial)Check(row["comparison"]["changedBytes"].get<uint64_t>()>0,"initial HDR difference exposed");
            }
            const float poison[4]{.9f,.8f,.7f,.6f};for(auto& view:outputs)c->ClearRenderTargetView(view.Get(),poison);
            for(const auto& row:forwardOwner.AuditResults(c.Get(),forwardSlots))Check(correct(row),"later native overwrite cannot change saved audit");
            for(const auto& row:forwardStream.CompareColors(c.Get()))Check(row["comparison"]["changedBytes"]>0,"poison differs from retained forward color");
            Check(forwardOwner.AuditReadbackBytes()==uint64_t(rules.width)*rules.height*(matchedControl?36:20),"forward audit byte ledger");
            for(const auto& row:forwardDepth.Compare(c.Get()))Check(row["comparison"]["changedBytes"]==0,"forward shares exact private depth");
            ID3D11ShaderResourceView* empty=nullptr;c->PSSetShaderResources(3,1,&empty);c->RSSetState(raster.Get());c->OMSetBlendState(nullptr,nullptr,UINT_MAX);c->OMSetDepthStencilState(nullptr,0);bind();
            }

            // UI uses a single independent color attachment and read-only depth.
            {
            auto uiTD=td;uiTD.Format=DXGI_FORMAT_R8G8B8A8_UNORM;uiTD.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
            Ptr<ID3D11Texture2D> uiTexture;HR(d->CreateTexture2D(&uiTD,nullptr,&uiTexture),"UI texture");
            Ptr<ID3D11RenderTargetView> uiRT;HR(d->CreateRenderTargetView(uiTexture.Get(),nullptr,&uiRT),"UI RTV");
            auto uiSlots=slots;std::erase_if(uiSlots,[](const auto& s){return s.kind==afw_native_targets::Kind::Color&&s.id==14;});
            uiSlots.push_back({afw_native_targets::Kind::Color,14,uiTexture,uiTD});auto uiRules=rules;uiRules.keys[{0,14}]=uiTD.Format;
            afw_compact_trial::DepthStream uiStream;afw_compact_trial::NativeCoordinateMaterials uiOwner;
            Check(uiStream.Begin(c.Get(),uiRules,uiSlots,989),"UI stream begin");
            const uint64_t budget=uiStream.Report()["budgetBytesPerEye"];
            Check(uiStream.RetainAuxiliaryColor(uiRules,uiSlots,14),"UI retention");
            Check(uiStream.Report()["budgetBytesPerEye"]==budget+uint64_t(rules.width/2)*rules.height*4,"bounded UI storage");
            Check(!uiStream.RetainAuxiliaryColor(uiRules,uiSlots,14),"duplicate UI retention rejected");
            Check(!uiStream.Get(uiTexture.Get(),0),"UI unavailable before clear");
            Includes uiIncludes;auto uiCode=Compile(uiIncludes,R"(
struct V{float4 position:SV_Position;float4 color:COLOR0;};
float4 main(V v):SV_Target{if(v.color.g<.3)discard;return float4(frac(v.position.x*.17),v.color.g,v.color.r,.5);}
)",-1,{},"ps_5_0");
            afw_compact_trial::Program uiProgram;uiProgram.original.assign(Bytes(uiCode.Get()).begin(),Bytes(uiCode.Get()).end());
            afw_compact_shader::Digest uiHash{};Check(afw_compact_shader::Hash(uiProgram.original,uiHash),"UI pixel hash");
            const auto uiName=afw_compact_shader::Hex(uiHash);auto uiPrograms=gradientPrograms;uiPrograms[uiName]=uiProgram;
            Ptr<ID3D11PixelShader> uiPS;HR(d->CreatePixelShader(uiCode->GetBufferPointer(),uiCode->GetBufferSize(),nullptr,&uiPS),"UI PS");
            auto uiState=gradientState;uiState["ps"]={{"sha256",uiName}};
            Check(owned.Begin(c.Get(),uiRules,uiSlots,990),"UI depth owner");owned.Operation(c.Get(),clearDepth);
            bind();c->VSSetShader(gradientVS.Get(),nullptr,0);c->PSSetShader(depthPS.Get(),nullptr,0);
            c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            ownedDraw(owned,uiRules,uiPrograms,gradientState,command,reader);c->DrawInstanced(3,4,0,3);
            D3D11_DEPTH_STENCIL_DESC uiDS{};uiDS.DepthEnable=TRUE;uiDS.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;uiDS.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
            Ptr<ID3D11DepthStencilState> uiDepth;HR(d->CreateDepthStencilState(&uiDS,&uiDepth),"UI read-only state");
            auto uiRaw=uiRT.Get();c->OMSetRenderTargets(1,&uiRaw,ds.Get());c->OMSetDepthStencilState(uiDepth.Get(),0);c->PSSetShader(uiPS.Get(),nullptr,0);
            afw_compact_trial::NativeCoordinateMaterials earlyUI;
            Check(!earlyUI.Prepare(c.Get(),uiStream,uiRules,false,true),"UI rejects uninitialized color");
            const float uiClear[4]={0,0,0,1};auto uiClearOp=clearColor;uiClearOp.view=uiRT.Get();uiClearOp.data=uiClear;
            uiStream.Operation(c.Get(),uiRules,uiSlots,uiClearOp);c->ClearRenderTargetView(uiRT.Get(),uiClear);
            for(unsigned eye=0;eye<2;++eye){
                auto selectedRules=uiRules;selectedRules.eyes=afw_compact_work::Eyes(1u<<eye);
                afw_compact_trial::DepthStream clearOnlyUI;
                Check(clearOnlyUI.Begin(c.Get(),selectedRules,uiSlots,995+eye)&&clearOnlyUI.RetainAuxiliaryColor(selectedRules,uiSlots,14),"selected UI allocation");
                Check(!clearOnlyUI.Ready(uiTexture.Get()),"selected UI requires a current clear");
                clearOnlyUI.Operation(c.Get(),selectedRules,uiSlots,uiClearOp);
                Check(clearOnlyUI.Ready(uiTexture.Get())&&clearOnlyUI.Get(uiTexture.Get(),eye)&&!clearOnlyUI.Get(uiTexture.Get(),1-eye),"clear-only selected UI is ready without inactive pixels");
                const auto comparison=clearOnlyUI.CompareAuxiliaryColor(c.Get(),uiTexture.Get(),14);
                Check(comparison.size()==1&&comparison[0]["eye"]==eye&&comparison[0]["available"]&&comparison[0]["comparison"]["changedBytes"]==0,"selected UI clear matches native pixels");
            }
            auto knownUI=uiState;knownUI["vs"]["sha256"]="d73502ad118c3187fc70c603be4047566c30113dff71ee3d711a5d43a2db657d";
            knownUI["ps"]["sha256"]="a8d064f5f45aee1f8366327329cb62b72472279e67d3385115869806b773f309";
            Check(afw_compact_trial::NativeCoordinateMaterials::UIEligible(c.Get(),knownUI,command,uiSlots),"known UI route");
            Check(!afw_compact_trial::NativeCoordinateMaterials::UIEligible(c.Get(),uiState,command,uiSlots),"unknown UI shader rejected");
            auto wrongSlots=uiSlots;std::erase_if(wrongSlots,[](const auto& s){return s.kind==afw_native_targets::Kind::Color&&s.id==14;});
            Check(!afw_compact_trial::NativeCoordinateMaterials::UIEligible(c.Get(),knownUI,command,wrongSlots),"wrong UI target rejected");
            c->OMSetRenderTargets(2,mrtRaw.data(),ds.Get());afw_compact_trial::NativeCoordinateMaterials extraUI;
            Check(!extraUI.Prepare(c.Get(),uiStream,uiRules,false,true),"UI rejects extra attachment");
            c->OMSetRenderTargets(1,&uiRaw,ds.Get());c->OMSetDepthStencilState(nullptr,0);
            Check(!afw_compact_trial::NativeCoordinateMaterials::UIEligible(c.Get(),knownUI,command,uiSlots),"UI depth writes rejected");
            c->OMSetDepthStencilState(uiDepth.Get(),0);
            D3D11_BLEND_DESC uiBD{};auto& ub=uiBD.RenderTarget[0];ub.BlendEnable=TRUE;ub.SrcBlend=D3D11_BLEND_SRC_ALPHA;
            ub.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;ub.BlendOp=ub.BlendOpAlpha=D3D11_BLEND_OP_ADD;
            ub.SrcBlendAlpha=D3D11_BLEND_ONE;ub.DestBlendAlpha=D3D11_BLEND_ZERO;ub.RenderTargetWriteMask=15;
            Ptr<ID3D11BlendState> uiBlend;HR(d->CreateBlendState(&uiBD,&uiBlend),"UI alpha blend");c->OMSetBlendState(uiBlend.Get(),nullptr,UINT_MAX);
            for(UINT pass=0;pass<2;++pass){
                auto uiRD=rd;uiRD.ScissorEnable=pass!=0;Ptr<ID3D11RasterizerState> uiRS;HR(d->CreateRasterizerState(&uiRD,&uiRS),"UI scissor");c->RSSetState(uiRS.Get());
                D3D11_RECT rect{2,3,LONG(rules.width)-4,LONG(rules.height)-2};c->RSSetScissorRects(1,&rect);
                auto views=uiOwner.Prepare(c.Get(),uiStream,uiRules,false,true);Check(views,"UI prepare");
                Check((*views)[0][0]==(*views)[1][0]&&afw_compact_trial::Texture((*views)[0][0].Get())!=uiTexture,
                    "UI eyes share private storage without sharing raster coverage");
                for(UINT eye=0;eye<2;++eye)for(UINT i=1;i<8;++i)Check(!(*views)[eye][i],"UI unused output stays null");
                const auto depthRevision=owned.Revision();
                owned.Draw(c.Get(),uiRules,uiPrograms,uiState,command,reader,views,nullptr,false,true);
                Check(owned.Revision()==depthRevision,"read-only UI preserves depth revision");
                Check(!owned.Failed(),owned.Report().dump().c_str());uiOwner.Commit();c->DrawInstanced(3,4,0,3);
                Check(uiOwner.Flush(c.Get(),uiStream),"UI flush");
                for(const auto& eye:uiStream.CompareAuxiliaryColor(c.Get(),uiTexture.Get(),14))Check(eye["available"]&&eye["comparison"]["changedBytes"]==0,"projected UI exact");
                for(const auto& eye:owned.Compare(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"UI preserves scene depth");
            }
            Check(owned.UIDrawCount()==2&&owned.MaterialDrawCount()==0,"UI accounting separate from materials");
            Check(uiOwner.Report()["allocationCount"]==1&&uiOwner.Report()["bytes"]==uint64_t(uiTD.Width)*uiTD.Height*4,
                "one exact-size UI atlas");
            Check(uiOwner.Report()["compactSeeds"]==2&&uiOwner.Report()["seedReuses"]==1,
                "blended UI retains synchronized color across a consumer boundary");
            Check(uiStream.Report()["nativeColorInputSeeds"]==0&&uiOwner.Report()["nativeColorSeeds"]==0,"UI has no native color seed");
            // Revision reuse must follow the actual private DSV's possible writes,
            // including stencil-only writes and original read-only view flags.
            afw_compact_trial::DepthStream revisionConsumers;
            Check(revisionConsumers.Begin(c.Get(),uiRules,uiSlots,992),"depth revision consumers");revisionConsumers.UseOwnedMainDepth();
            revisionConsumers.Operation(c.Get(),uiRules,uiSlots,clearDepth);
            auto importRevision=[&](){return revisionConsumers.ImportOwnedMainDepth(c.Get(),owned.Source(),
                {owned.Image(0),owned.Image(1)},owned.Revision());};
            Check(importRevision(),"initial revision import");
            auto revisionViews=uiOwner.Prepare(c.Get(),uiStream,uiRules,false,true);Check(revisionViews,"revision output views");
            auto checkRevision=[&](ID3D11DepthStencilState* state,bool writes,ID3D11DepthStencilView* sourceView){
                c->OMSetRenderTargets(1,&uiRaw,sourceView);c->OMSetDepthStencilState(state,3);
                const auto before=owned.Revision();const uint64_t copies=revisionConsumers.Report()["ownedDepthImports"];
                std::array<Ptr<ID3D11Texture2D>,2> saved;
                for(UINT eye=0;eye<2;++eye){saved[eye]=afw_compact_trial::Scratch(d.Get(),owned.Image(eye));
                    c->CopyResource(saved[eye].Get(),owned.Image(eye));}
                owned.Draw(c.Get(),uiRules,uiPrograms,uiState,command,reader,revisionViews,nullptr,false,true);
                Check(!owned.Failed()&&owned.Revision()==before+(writes?1:0),
                    ("depth revision follows possible writes: expected "+std::to_string(before+(writes?1:0))+" "+owned.Report().dump()).c_str());
                Check(importRevision()&&revisionConsumers.Report()["ownedDepthImports"]==copies+(writes?1:0),
                    "read-only draw reuses copies; possible writer refreshes copies");
                for(UINT eye=0;eye<2;++eye){
                    if(!writes)Check(afw_native_mirror::ImageComparison::Compare(c.Get(),saved[eye].Get(),owned.Image(eye))["changedBytes"]==0,
                        "read-only state cannot change private depth or stencil");
                    auto sampled=revisionConsumers.Get(depth.Get(),eye);auto expected=afw_compact_trial::Scratch(d.Get(),sampled);
                    Check(afw_compact_trial::Crop(c.Get(),owned.Image(eye),expected.Get(),eye)&&
                        afw_native_mirror::ImageComparison::Compare(c.Get(),expected.Get(),sampled)["changedBytes"]==0,
                        "revision cache retains exact current depth and stencil");
                }
            };
            for(UINT test=0;test<11;++test){
                D3D11_DEPTH_STENCIL_DESC descriptor{};descriptor.DepthFunc=D3D11_COMPARISON_ALWAYS;
                descriptor.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
                descriptor.FrontFace=descriptor.BackFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_COMPARISON_ALWAYS};
                descriptor.StencilWriteMask=255;
                if(test==0)descriptor.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL; // depth disabled
                if(test==1)descriptor.DepthEnable=TRUE;
                if(test>=2)descriptor.StencilEnable=TRUE;
                if(test==2){descriptor.StencilWriteMask=0;descriptor.FrontFace.StencilPassOp=D3D11_STENCIL_OP_REPLACE;}
                if(test==4){descriptor.StencilEnable=FALSE;descriptor.FrontFace.StencilPassOp=D3D11_STENCIL_OP_REPLACE;}
                // Keep depth testing enabled so depth-fail stencil operations
                // remain meaningful when the D3D11 state cache canonicalizes it.
                if(test>=5){descriptor.DepthEnable=TRUE;auto& face=test<8?descriptor.FrontFace:descriptor.BackFace;
                    if(test%3==2)face.StencilPassOp=D3D11_STENCIL_OP_REPLACE;
                    else if(test%3==0)face.StencilFailOp=D3D11_STENCIL_OP_REPLACE;
                    else face.StencilDepthFailOp=D3D11_STENCIL_OP_REPLACE;}
                Ptr<ID3D11DepthStencilState> state;HR(d->CreateDepthStencilState(&descriptor,&state),"revision state");
                checkRevision(state.Get(),test>=5,ds.Get());
            }
            checkRevision(nullptr,true,ds.Get());
            auto readOnlyDesc=zd;readOnlyDesc.Flags=D3D11_DSV_READ_ONLY_DEPTH|D3D11_DSV_READ_ONLY_STENCIL;
            Ptr<ID3D11DepthStencilView> readOnlySource;HR(d->CreateDepthStencilView(depth.Get(),&readOnlyDesc,&readOnlySource),"revision read-only source");
            checkRevision(nullptr,true,readOnlySource.Get());
            const auto beforeClear=owned.Revision();owned.Operation(c.Get(),clearDepth);
            Check(owned.Revision()>beforeClear&&importRevision(),"clear always refreshes depth revision");
            Check(owned.Report()["draws"]==unsigned(owned.Report()["depthWritingDraws"])+unsigned(owned.Report()["depthReadOnlyDraws"]),
                "every completed depth draw classified once");
            const float poison[4]={.9f,.8f,.7f,.6f};c->ClearRenderTargetView(uiRT.Get(),poison);
            for(const auto& eye:uiStream.CompareAuxiliaryColor(c.Get(),uiTexture.Get(),14))Check(eye["comparison"]["changedBytes"]>0,"UI native poison cannot replace owned output");
            Check(uiStream.Begin(c.Get(),uiRules,uiSlots,991)&&uiStream.RetainAuxiliaryColor(uiRules,uiSlots,14)&&!uiStream.Get(uiTexture.Get(),0),"UI ownership reset per frame");
            c->OMSetBlendState(nullptr,nullptr,UINT_MAX);c->OMSetDepthStencilState(nullptr,0);c->RSSetState(raster.Get());owned.Reset();bind();
            }

            // Water's two attachments and its depth/stencil must be produced
            // together in native raster coordinates, including odd eye widths.
            Includes maskIncludes;
            auto maskCode=Compile(maskIncludes,R"(
struct V{float4 position:SV_Position;float4 color:COLOR0;};
struct O{float4 mask:SV_Target0;float4 motion:SV_Target1;};
O main(V v){if(v.color.g<.3)discard;O o;
 o.mask=float4(frac(v.position.x*.17),v.color.g,v.position.z,.5);
 o.motion=float4(v.color.r,frac(v.position.y*.11),.7,.8);return o;}
)",-1,{},"ps_5_0");
            afw_compact_trial::Program maskProgram;
            maskProgram.original.assign(Bytes(maskCode.Get()).begin(),Bytes(maskCode.Get()).end());
            afw_compact_shader::Digest maskHash{};Check(afw_compact_shader::Hash(maskProgram.original,maskHash),"water mask shader hash");
            const auto maskName=afw_compact_shader::Hex(maskHash);
            auto maskPrograms=gradientPrograms;maskPrograms[maskName]=maskProgram;
            auto maskState=gradientState;maskState["ps"]={{"sha256",maskName}};
            Ptr<ID3D11PixelShader> maskPS;HR(d->CreatePixelShader(maskCode->GetBufferPointer(),maskCode->GetBufferSize(),nullptr,&maskPS),"water mask shader");
            afw_compact_trial::DepthStream maskStream;afw_compact_trial::NativeCoordinateMaterials masks;
            const std::array<UINT,1> maskTargets{11};
            Check(maskStream.Begin(c.Get(),rules,slots,985,maskTargets),"water mask stream");
            Check(maskStream.RetainAuxiliaryColor(rules,slots,10),"track auxiliary mask before its clear");
            Check(!maskStream.Get(mrtImages[0].Get(),0),"auxiliary mask must not seed native color before clear");
            maskStream.Operation(c.Get(),rules,slots,clearDepth);
            for(UINT i=0;i<2;++i){auto op=clearColor;op.view=mrtViews[i].Get();
                maskStream.Operation(c.Get(),rules,slots,op);c->ClearRenderTargetView(mrtViews[i].Get(),clear);}
            bind();c->VSSetShader(gradientVS.Get(),nullptr,0);c->PSSetShader(maskPS.Get(),nullptr,0);
            D3D11_VIEWPORT maskViewport{};UINT maskViewportCount=1;c->RSGetViewports(&maskViewportCount,&maskViewport);
            const auto originalMaskViewport=maskViewport;maskViewport.MaxDepth=.9999979734420776f;c->RSSetViewports(1,&maskViewport);
            c->OMSetRenderTargets(2,mrtRaw.data(),ds.Get());
            Check(owned.Begin(c.Get(),rules,slots,986),"water mask depth owner");
            owned.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            auto knownMask=maskState;
            knownMask["vs"]["sha256"]="940d4fb12c7dd44f0d25559e2ed9dae6b955006ae2ec67ce77b7bb7ee07161b2";
            knownMask["ps"]["sha256"]="8e5fe02e6f0681456c22a70cfbc0678f94fa36220d19c932a97664de99738c9a";
            Check(afw_compact_trial::NativeCoordinateMaterials::WaterMaskEligible(c.Get(),knownMask,command),"known two-output mask route");
            Check(!afw_compact_trial::NativeCoordinateMaterials::WaterMaskEligible(c.Get(),maskState,command),"unknown mask shader cannot opt in");
            c->OMSetRenderTargets(3,mrtRaw.data(),ds.Get());
            Check(!afw_compact_trial::NativeCoordinateMaterials::WaterMaskEligible(c.Get(),knownMask,command),"extra mask output cannot opt in");
            afw_compact_trial::NativeCoordinateMaterials badMask;
            Check(!badMask.Prepare(c.Get(),maskStream,rules,true),"sparse mask rejects extra target");
            c->OMSetRenderTargets(2,mrtRaw.data(),ds.Get());
            D3D11_DEPTH_STENCIL_DESC maskDS{};maskDS.DepthEnable=TRUE;maskDS.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
            maskDS.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;maskDS.StencilReadMask=255;maskDS.StencilWriteMask=2;
            maskDS.FrontFace=maskDS.BackFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_REPLACE,D3D11_COMPARISON_ALWAYS};
            for(UINT pass=0;pass<2;++pass){
                maskDS.StencilEnable=pass==0;Ptr<ID3D11DepthStencilState> state;
                HR(d->CreateDepthStencilState(&maskDS,&state),"water depth/stencil state");c->OMSetDepthStencilState(state.Get(),2);
                auto before=afw_compact_trial::Scratch(d.Get(),mrtImages[0].Get());c->CopyResource(before.Get(),mrtImages[0].Get());
                const auto* views=masks.Prepare(c.Get(),maskStream,rules,true);Check(views,masks.Report().dump().c_str());
                for(UINT i=0;i<2;++i)Check((*views)[0][i]==(*views)[1][i],"water mask and motion use one atlas each");
                for(UINT eye=0;eye<2;++eye)for(UINT i=2;i<8;++i)Check(!(*views)[eye][i],"unused mask targets stay null");
                owned.Draw(c.Get(),rules,maskPrograms,maskState,command,reader,views,nullptr,true);
                Check(!owned.Failed(),owned.Report().dump().c_str());masks.Commit();
                c->DrawInstanced(3,4,0,3);
                if(!pass)Check(afw_native_mirror::ImageComparison::Compare(c.Get(),mrtImages[0].Get(),before.Get())["changedPixels"]>0,"water mask must write visible pixels");
                Check(masks.Flush(c.Get(),maskStream),"water mask commits both outputs");
                for(const auto& eye:maskStream.CompareColors(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"water motion exact");
                for(UINT eye=0;eye<2;++eye){auto compact=maskStream.Get(mrtImages[0].Get(),eye);
                    auto reference=afw_compact_trial::Scratch(d.Get(),compact);
                    Check(reference&&afw_compact_trial::Crop(c.Get(),mrtImages[0].Get(),reference.Get(),eye),"auxiliary mask reference crop");
                    Check(afw_compact_trial::SceneComparison::Compare(c.Get(),reference.Get(),compact)["changedBytes"]==0,"auxiliary water mask exact");}
                for(const auto& eye:owned.Compare(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"water mask depth and stencil exact");
            }
            Check(owned.Report()["waterMaskDraws"]==2&&owned.MaterialDrawCount()==0,"mask and material draw accounting independent");
            Check(masks.Report()["nativeColorSeeds"]==0&&masks.Report()["compactSeeds"]==4&&masks.Report()["seedReuses"]==2,
                "mask retains owned compact lineage across a consumer boundary");
            Check(masks.Report()["allocationCount"]==2&&masks.Report()["initialClears"]==0,"two sparse mask atlases");
            maskStream.Reset();Check(maskStream.Report()["auxiliaryColorCount"]==0,"auxiliary mask ownership expires with frame");
            c->RSSetViewports(1,&originalMaskViewport);c->OMSetDepthStencilState(nullptr,0);owned.Reset();bind();
        }

        auto coordinateJob=job;coordinateJob["connectedRasterPhase"]=true;
        coordinateJob["programs"][1]=phaseRecord;
        coordinateJob["programs"][0]["cameras"]={asset(coordinateVS.cameras[0].bytes,"coordinates-left"),asset(coordinateVS.cameras[1].bytes,"coordinates-right")};
        coordinateJob["programs"][0]["nativeRasterCoordinates"]=true;
        {std::ofstream out(marker);out<<coordinateJob;}
        const auto trace=assets/"native-coordinates.jsonl";afw_compact_trial::Trial coordinates;
        coordinates.Initialize(marker,trace);c->PSSetShaderResources(0,1,&noInput);bind();c->OMSetDepthStencilState(nullptr,0);
        coordinates.Begin(c.Get(),230,3,slots);coordinates.Operation(c.Get(),clearDepth);coordinates.Operation(c.Get(),clearColor);
        c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);c->ClearRenderTargetView(rt.Get(),clear);
        coordinates.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);coordinates.End(c.Get());
        std::ifstream input(trace);unsigned pairs=0,streams=0;
        while(std::getline(input,line)){const auto row=JSON::parse(line);
            if(row["event"]=="comparison"){
                ++pairs;for(const auto& eye:row["results"])for(const auto& im:eye["images"])
                    Check(im["available"]&&im["changedBytes"]==0,"native coordinate manifest exact");
            }else if(row["event"]=="depth_stream_end"){
                ++streams;Check(row["report"]["nativeCoordinateDraws"]==1&&row["report"]["failures"].empty(),"connected native coordinate draw");}}
        Check(pairs==1&&streams==1,"both coordinate paths exercised");
        if(!r32){
            // Exercise the real Trial orchestration, including the critical
            // before/after boundary of a color draw that also writes depth.
            auto feedJob=coordinateJob;
            feedJob["nativeCoordinateDepth"]=true;feedJob["nativeDepthOnly"]=true;
            feedJob["connectedOwnedDepth"]=true;feedJob["comparisonNativeDepth"]=true;
            feedJob["connectedColorTargets"]=JSON::array({2});feedJob["connectedColorFrameLimit"]=2;
            feedJob.erase("comparisonPrograms");
            Includes feedIncludes;
            auto slice=Compile(feedIncludes,(std::string("#define main AFWDepthOriginalMain\n")+source+
                "\n#undef main\nvoid main(V v){AFWDepthOriginalMain(v);}").c_str(),-1,{},"ps_5_0");
            afw_compact_shader::Bytes sliceBytes(Bytes(slice.Get()).begin(),Bytes(slice.Get()).end());
            feedJob["programs"][1]["depthOnly"]=asset(sliceBytes,"consumer-color-depth-slice");
            const auto& key=depthProgram.cameras[0].key;
            feedJob["programs"].push_back({{"stage",unsigned(key.stage)},
                {"original",asset(depthProgram.original,"consumer-depth-native")},
                {"recipe",afw_compact_shader::Hex(key.recipe)},
                {"cameras",{asset(depthProgram.cameras[0].bytes,"consumer-depth-left"),asset(depthProgram.cameras[1].bytes,"consumer-depth-right")}},
                {"probeRasterPhase",true},{"depthOnly",asset(depthProgram.original,"consumer-depth-slice")}});
            {std::ofstream out(marker);out<<feedJob;}
            const auto feedTrace=assets/"owned-consumers.jsonl";afw_compact_trial::Trial feed;
            feed.Initialize(marker,feedTrace);
            for(UINT frame=0;frame<2;++frame){
                bind();c->OMSetDepthStencilState(nullptr,0);
                feed.Begin(c.Get(),960+frame,3,slots);
                feed.Operation(c.Get(),clearDepth);feed.Operation(c.Get(),clearColor);
                c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);c->ClearRenderTargetView(rt.Get(),clear);
                if(frame){
                    c->OMSetRenderTargets(0,nullptr,ds.Get());c->PSSetShader(depthPS.Get(),nullptr,0);
                    feed.Command(c.Get(),depthState,command,reader);c->DrawInstanced(3,4,0,3);
                    bind();c->OMSetDepthStencilState(equal.Get(),0);
                }
                feed.Command(c.Get(),state,command,reader);c->DrawInstanced(3,4,0,3);feed.End(c.Get());
            }
            // The last fixture deliberately leaves EQUAL active. Restore the
            // default depth test before the independent scissor controls.
            c->OMSetDepthStencilState(nullptr,0);
            std::ifstream feedInput(feedTrace);UINT depthChecks=0,colorChecks=0,streamChecks=0;
            while(std::getline(feedInput,line)){const auto row=JSON::parse(line);
                if(row["event"]=="owned_depth_consumers_end"){
                    ++depthChecks;for(const auto& eye:row["results"])
                        Check(eye["available"]&&eye["comparison"]["changedBytes"]==0,"Trial routes latest exact depth to consumers");
                }else if(row["event"]=="color_sequence"){
                    ++colorChecks;for(const auto& eye:row["results"])
                        Check(eye["available"]&&eye["comparison"]["changedBytes"]==0,"Trial shades before its own depth contribution");
                }else if(row["event"]=="depth_stream_end"){
                    ++streamChecks;const auto& report=row["report"];
                    Check(report["ownedMainDepth"]&&report["failures"].empty()&&report["mainValid"],"Trial retains owned depth provenance");
                    Check(report["geometryDepthPreserved"]&&report["draws"]==(row["frame"]==961?2:1),"Trial preserves matching raster geometry depth");
                }
            }
            Check(depthChecks==2&&colorChecks==2&&streamChecks==2,"two complete owned-depth consumer frames");

            Ptr<ID3D11DeviceChild> phaseMRTNative;
            auto phaseMRT=Program(d.Get(),false,phaseMRTNative,false,true,true);
            Check(phaseMRT.original==mrtProgram.original,"material bank preserves native shader identity");
            auto attachedJob=feedJob;attachedJob["nativeCoordinateMaterials"]=true;
            attachedJob["traceColorDraws"]=false;attachedJob["traceColorFullResolution"]=false;
            attachedJob.erase("traceColorTargets");
            attachedJob["connectedColorTargets"]={10,11,12,13,14,15,16,17};
            attachedJob["comparisonColorTargets"]={10,11,12,13,14,15,16,17};
            attachedJob["cases"][0]["ps"]=mh;
            attachedJob["programs"][1]={{"stage",1},{"original",asset(phaseMRT.original,"attached-material-native")},
                {"recipe",afw_compact_shader::Hex(phaseMRT.cameras[0].key.recipe)},
                {"cameras",{asset(phaseMRT.cameras[0].bytes,"attached-material-left"),asset(phaseMRT.cameras[1].bytes,"attached-material-right")}},
                {"probeRasterPhase",true}};
            Includes residualIncludes;
            const std::string residualSource=std::string("#define main AFWDepthOriginalMain\n")+source+
                "\n#undef main\nfloat main(V v):SV_Depth{return AFWDepthOriginalMain(v).z;}";
            std::vector<D3D_SHADER_MACRO> residualDefs{{"MRT_DEPTH","1"},{"AFW_PHASE_PROBE","1"}};
            auto materialSlice=Compile(residualIncludes,residualSource.c_str(),-1,residualDefs,"ps_5_0");
            attachedJob["programs"][1]["depthOnly"]=asset({Bytes(materialSlice.Get()).begin(),Bytes(materialSlice.Get()).end()},"material-residual-native");
            // Use a genuine single-output consumer and require visible work.
            // Frame zero tests shader-written material depth; frame one tests
            // the preceding geometry depth. Both use EQUAL with writes off.
            std::array<Ptr<ID3D11PixelShader>,2> consumerPS;
            std::array<JSON,2> consumerStates;
            const std::string consumerSource=std::string("#define main AFWConsumerOriginalMain\n")+source+
                "\n#undef main\nstruct ConsumerOutput {float4 color:SV_Target;float depth:SV_Depth;};\n"
                "ConsumerOutput main(V v){Out original=AFWConsumerOriginalMain(v);ConsumerOutput o;"
                "o.color=1-original.c0;\n#ifdef GEOMETRY_PREPASS\no.depth=v.position.z;\n#else\no.depth=original.z;\n#endif\nreturn o;}";
            auto consumerSliceSource=consumerSource;
            const auto consumerEntry=consumerSliceSource.find("ConsumerOutput main(V v)");
            Check(consumerEntry!=std::string::npos,"consumer entry exists");
            consumerSliceSource.replace(consumerEntry,std::string("ConsumerOutput main(V v)").size(),"ConsumerOutput AFWConsumerMain(V v)");
            consumerSliceSource+="\nfloat main(V v):SV_Depth{return AFWConsumerMain(v).depth;}";
            for(UINT frame=0;frame<2;++frame){
                auto defs=residualDefs;if(frame)defs.push_back({"GEOMETRY_PREPASS","1"});
                auto native=Compile(residualIncludes,consumerSource.c_str(),-1,defs,"ps_5_0");
                auto slice=Compile(residualIncludes,consumerSliceSource.c_str(),-1,defs,"ps_5_0");
                HR(d->CreatePixelShader(native->GetBufferPointer(),native->GetBufferSize(),nullptr,&consumerPS[frame]),"single-output depth consumer");
                auto original=asset({Bytes(native.Get()).begin(),Bytes(native.Get()).end()},"geometry-consumer-"+std::to_string(frame));
                JSON cameras=JSON::array();
                for(UINT eye=0;eye<2;++eye){auto code=Compile(residualIncludes,consumerSource.c_str(),int(eye),defs,"ps_5_0");
                    cameras.push_back(asset({Bytes(code.Get()).begin(),Bytes(code.Get()).end()},"geometry-consumer-"+std::to_string(frame)+"-"+std::to_string(eye)));}
                attachedJob["programs"].push_back({{"stage",1},{"original",original},{"recipe",original["sha256"]},
                    {"cameras",cameras},{"probeRasterPhase",true},
                    {"depthOnly",asset({Bytes(slice.Get()).begin(),Bytes(slice.Get()).end()},"geometry-consumer-depth-"+std::to_string(frame))}});
                consumerStates[frame]=mrtState;consumerStates[frame]["ps"]["sha256"]=original["sha256"];
            }
            for(UINT mode=0;mode<4;++mode){
            const bool soleWriter=mode!=0,residualDepth=mode>=2,geometryOwner=mode==3;
            attachedJob["nativeMaterialSoleWriter"]=soleWriter;
            attachedJob["nativeMaterialResidualDepth"]=residualDepth;
            attachedJob["nativeGeometryDepthOwner"]=geometryOwner;
            if(residualDepth){
                attachedJob["programs"][1]["residualDepthCameras"]=JSON::array();
                for(UINT eye=0;eye<2;++eye){auto slice=Compile(residualIncludes,residualSource.c_str(),int(eye),residualDefs,"ps_5_0");
                    attachedJob["programs"][1]["residualDepthCameras"].push_back(asset({Bytes(slice.Get()).begin(),Bytes(slice.Get()).end()},"material-residual-"+std::to_string(eye)));}
            }
            {std::ofstream out(marker);out<<attachedJob;}
            const auto attachedTrace=assets/(geometryOwner?"geometry-depth-owner.jsonl":residualDepth?"residual-material-depth.jsonl":soleWriter?"sole-material-writer.jsonl":"native-material-attachments.jsonl");
            afw_compact_trial::Trial attached;attached.Initialize(marker,attachedTrace);
            for(UINT frame=0;frame<2;++frame){
                bind();c->OMSetRenderTargets(8,mrtRaw.data(),ds.Get());c->PSSetShader(mrtPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
                // This fixture isolates DSV handoff. The synthetic shadow SRV
                // is not a connected producer in this Trial; leave it null
                // consistently for both the material and its consumer.
                if(geometryOwner){ID3D11ShaderResourceView* empty=nullptr;c->PSSetShaderResources(45,1,&empty);}
                attached.Begin(c.Get(),970+frame,3,slots);attached.Operation(c.Get(),clearDepth);
                c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
                for(UINT i=0;i<8;++i){auto op=clearColor;op.view=mrtViews[i].Get();attached.Operation(c.Get(),op);c->ClearRenderTargetView(mrtViews[i].Get(),clear);}
                if(soleWriter&&frame){
                    // Build the translated/native depth prepasses normally,
                    // then prove the read-only material executes only once.
                    c->OMSetRenderTargets(0,nullptr,ds.Get());c->PSSetShader(depthPS.Get(),nullptr,0);
                    attached.Command(c.Get(),depthState,command,reader);c->DrawInstanced(3,4,0,3);
                    // A writable view with writes disabled is read-only too;
                    // eligibility must inspect the actual pipeline state.
                    c->OMSetRenderTargets(8,mrtRaw.data(),ds.Get());c->PSSetShader(mrtPS.Get(),nullptr,0);
                    c->OMSetDepthStencilState(equal.Get(),0);
                    D3D11_DEPTH_STENCIL_DESC stencilWriter{};equal->GetDesc(&stencilWriter);
                    stencilWriter.StencilEnable=TRUE;stencilWriter.StencilWriteMask=255;
                    stencilWriter.FrontFace=stencilWriter.BackFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_REPLACE,D3D11_COMPARISON_ALWAYS};
                    Ptr<ID3D11DepthStencilState> writingStencil;HR(d->CreateDepthStencilState(&stencilWriter,&writingStencil),"material stencil writer");
                    c->OMSetDepthStencilState(writingStencil.Get(),0);
                    Check(!afw_compact_trial::NativeCoordinateMaterials::ReadOnlyDepth(c.Get()),"stencil-writing material cannot be delegated");
                    c->OMSetDepthStencilState(equal.Get(),0);
                }
                attached.Command(c.Get(),mrtState,command,reader);c->DrawInstanced(3,4,0,3);
                if(geometryOwner){
                    // The first non-material depth-tested consumer must see
                    // the independently produced depth, including EQUAL.
                    c->OMSetRenderTargets(1,mrtRaw.data(),ds.Get());c->OMSetDepthStencilState(equal.Get(),0);
                    c->PSSetShader(consumerPS[frame].Get(),nullptr,0);
                    auto beforeConsumer=afw_compact_trial::Scratch(d.Get(),mrtImages[0].Get());
                    c->CopyResource(beforeConsumer.Get(),mrtImages[0].Get());
                    attached.Command(c.Get(),consumerStates[frame],command,reader);c->DrawInstanced(3,4,0,3);
                    Check(afw_native_mirror::ImageComparison::Compare(c.Get(),mrtImages[0].Get(),beforeConsumer.Get())["changedPixels"]>0,
                        "EQUAL consumer must change native pixels, not pass by drawing nothing");
                }
                attached.End(c.Get());
            }
            std::ifstream attachedInput(attachedTrace);UINT attachedColors=0,attachedDepths=0,attachedReports=0,routeReports=0;
            while(std::getline(attachedInput,line)){const auto row=JSON::parse(line);
                if(row["event"]=="color_sequence"){
                    ++attachedColors;for(const auto& eye:row["results"])
                        Check(eye["comparison"]["changedBytes"]==0,"integrated native material output exact");
                }else if(row["event"]=="native_coordinate_depth_end"){
                    ++attachedDepths;Check(row["report"]["failure"]==""&&row["report"]["materialDraws"]==1,"integrated material uses owned depth");
                    for(const auto& eye:row["results"])Check(eye["comparison"]["changedBytes"]==0,"integrated material depth exact");
                }else if(row["event"]=="native_coordinate_materials_end"){
                    ++attachedReports;Check(row["report"]["failure"]==""&&row["report"]["draws"]==1&&row["report"]["consumerFlushes"]==8,"integrated material boundary commits");
                }else if(row["event"]=="depth_stream_end"){
                    Check(row["report"]["failures"].empty(),"integrated material consumer stays valid");
                    Check(row["report"]["draws"]==1,"geometry owner retains only the non-material consumer; legacy keeps its prepass or residual");
                    if(geometryOwner)Check(row["report"]["geometryDepthImports"]>0,"geometry owner installs independent depth");
                }else if(row["event"]=="native_material_route_end"){
                    ++routeReports;const auto& report=row["report"];const bool readOnly=row["frame"]==971;
                    Check(report["materialDraws"]==1&&report["nativeOwnerCommittedDraws"]==1,"sole-writer requires committed owner");
                    Check(report["delegatedReadOnlyDraws"]==(readOnly?1:0)&&report["retainedDepthWritingDraws"]==(!readOnly&&!residualDepth?1:0),"read-only material delegated; writable material retained only in legacy route");
                    Check(report["residualDepthDraws"]==(!readOnly&&residualDepth&&!geometryOwner?1:0),"writable material keeps only its depth contribution");
                }
            }
            Check(attachedColors==2&&attachedDepths==2&&attachedReports==2,"two integrated material attachment frames");
            Check(routeReports==(soleWriter?2:0),"sole material route is opt-in");
            }
            // A missing owner shader must stop the candidate before either
            // translated replay or a fabricated ownership success is recorded.
            const auto badOwnerTrace=assets/"sole-material-owner-failure.jsonl";
            afw_compact_trial::Trial badOwner;badOwner.Initialize(marker,badOwnerTrace);
            bind();c->OMSetRenderTargets(8,mrtRaw.data(),ds.Get());c->PSSetShader(mrtPS.Get(),nullptr,0);
            c->OMSetDepthStencilState(equal.Get(),0);badOwner.Begin(c.Get(),975,3,slots);
            badOwner.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
            for(UINT i=0;i<8;++i){auto op=clearColor;op.view=mrtViews[i].Get();badOwner.Operation(c.Get(),op);c->ClearRenderTargetView(mrtViews[i].Get(),clear);}
            auto unknownMaterial=mrtState;unknownMaterial["ps"]["sha256"]=std::string(64,'f');bool ownerRejected=false;
            try{badOwner.Command(c.Get(),unknownMaterial,command,reader);}catch(const std::runtime_error& e){
                ownerRejected=std::string(e.what())=="trial_native_material_owner_failed";
            }
            Check(ownerRejected,"sole material owner failure cannot fall back to translated rendering");badOwner.Abort();
            std::ifstream badOwnerInput(badOwnerTrace);bool ownerFailureRecorded=false;
            while(std::getline(badOwnerInput,line)){const auto row=JSON::parse(line);if(row["event"]=="command_failure")
                ownerFailureRecorded=row["reason"]=="trial_native_material_owner_failed"&&row["depthStream"]["draws"]==0;
            }
            Check(ownerFailureRecorded,"rejected owner performs zero translated draws");c->OMSetDepthStencilState(nullptr,0);
            feedJob["nativeDepthOnly"]=false;{std::ofstream out(marker);out<<feedJob;}
            bool rejected=false;try{afw_compact_trial::Trial invalid;invalid.Initialize(marker,assets/"invalid-owned-consumers.jsonl");}catch(const std::runtime_error&){rejected=true;}
            Check(rejected,"consumer mode requires qualified depth slices");
            {std::ofstream out(marker);out<<coordinateJob;}
        }
        // V192 rejected a full viewport with a stored partial scissor. Prove
        // inert rectangles are ignored and active packed rectangles clip the
        // same pixels as native, through BOTH isolated and connected draws.
        struct ScissorCase {const char* name;bool enabled,defaultState;std::vector<D3D11_RECT> rectangles;};
        const std::vector<ScissorCase> cases{
            {"disabled-stale",false,false,{{0,7,51,32}}},
            {"disabled-multiple",false,false,{{0,7,51,32},{55,1,97,26}}},
            {"default-stale",false,true,{{0,7,51,32}}},
            {"active-left",true,false,{{0,0,49,27}}},
            {"active-right",true,false,{{49,0,98,27}}},
            {"active-crossing",true,false,{{35,7,62,32}}},
            {"active-outside",true,false,{{100,0,111,27}}},
            {"active-empty",true,false,{{42,3,42,20}}},
            {"active-full",true,false,{{0,0,110,32}}}
        };
        for(const auto& test:cases){
            const auto scissorTrace=assets/(std::string("scissor-")+test.name+".jsonl");
            afw_compact_trial::Trial clipped;clipped.Initialize(marker,scissorTrace);bind();
            auto descriptor=rd;descriptor.ScissorEnable=test.enabled;
            Ptr<ID3D11RasterizerState> actual;if(!test.defaultState)HR(d->CreateRasterizerState(&descriptor,&actual),"scissor state");
            c->RSSetState(actual.Get());c->RSSetScissorRects(UINT(test.rectangles.size()),test.rectangles.data());
            clipped.Begin(c.Get(),240+scissorCases,3,slots);
            clipped.Operation(c.Get(),clearDepth);clipped.Operation(c.Get(),clearColor);
            c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);c->ClearRenderTargetView(rt.Get(),clear);
            clipped.Command(c.Get(),state,command,reader);
            Ptr<ID3D11RasterizerState> after;c->RSGetState(&after);Check(after==actual,"native rasterizer restored");
            UINT count=16;std::array<D3D11_RECT,16> rectangles{};c->RSGetScissorRects(&count,rectangles.data());
            Check(count==test.rectangles.size()&&!memcmp(rectangles.data(),test.rectangles.data(),count*sizeof(D3D11_RECT)),"all native scissor rectangles restored");
            c->DrawInstanced(3,4,0,3);clipped.End(c.Get());
            std::ifstream result(scissorTrace);unsigned compared=0,connected=0;
            while(std::getline(result,line)){const auto row=JSON::parse(line);
                if(row["event"]=="comparison"){
                    ++compared;for(const auto& eye:row["results"])for(const auto& im:eye["images"])
                        Check(im["available"]&&im["changedBytes"]==0,"scissored compact draw equals native crop");
                }else if(row["event"]=="depth_stream_end"){
                    ++connected;Check(row["report"]["nativeCoordinateDraws"]==1&&row["report"]["failures"].empty(),"scissor connected draw succeeds");
                }
            }
            Check(compared==1&&connected==1,"scissor exercised both comparison paths");
            if(!r32){
                bind();c->RSSetState(actual.Get());c->RSSetScissorRects(UINT(test.rectangles.size()),test.rectangles.data());
                c->PSSetShader(depthPS.Get(),nullptr,0);c->OMSetDepthStencilState(nullptr,0);
                auto depthProgramsAtNativeCoordinates=depthPrograms;depthProgramsAtNativeCoordinates[vh]=coordinateVS;
                afw_compact_trial::NativeCoordinateDepth owned;Check(owned.Begin(c.Get(),rules,slots,930+scissorCases),"clipped depth begin");
                owned.Operation(c.Get(),clearDepth);c->ClearDepthStencilView(ds.Get(),clearDepth.flags,1,7);
                ownedDraw(owned,rules,depthProgramsAtNativeCoordinates,depthState,command,reader);
                Check(owned.Get(0),owned.Report().dump().c_str());c->DrawInstanced(3,4,0,3);
                for(const auto& eye:owned.Compare(c.Get()))Check(eye["comparison"]["changedBytes"]==0,"clipped hardware depth exact");
            }
            ++scissorCases;
        }
        c->RSSetState(raster.Get());c->RSSetScissorRects(0,nullptr);
        coordinateJob["programs"][1]["nativeRasterCoordinates"]=true;{std::ofstream out(marker);out<<coordinateJob;}
        bool rejected=false;try{afw_compact_trial::Trial invalid;invalid.Initialize(marker,assets/"invalid-coordinates.jsonl");}catch(const std::runtime_error&){rejected=true;}
        Check(rejected,"native vertex coordinates cannot label a pixel shader");
        {std::ofstream out(marker);out<<job;}
    }
    // If a later integration contract fails, keep its exact command/state.
    c->PSSetShaderResources(0,1,&noInput);bind();
    const auto failureTrace=assets/"command-failure.jsonl";afw_compact_trial::Trial failed;
    failed.Initialize(marker,failureTrace);failed.Begin(c.Get(),212,3,slots);
    failed.Operation(c.Get(),clearDepth);failed.Operation(c.Get(),clearColor);
    auto malformed=command;malformed["instances"]=nullptr;bool caught=false;
    try{failed.Command(c.Get(),declared,malformed,reader);}catch(const std::exception&){caught=true;}
    failed.Abort();Check(caught,"invalid command rejected");
    std::ifstream failureInput(failureTrace);bool failureRecorded=false;
    while(std::getline(failureInput,line)){auto row=JSON::parse(line);if(row["event"]=="command_failure")
        failureRecorded=row["command"]==malformed&&row["state"]==declared&&row["frame"]==212;}
    Check(failureRecorded,"failed command evidence retained");
    auto ud=colorDesc;ud.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;Ptr<ID3D11Texture2D> uImage;
    HR(d->CreateTexture2D(&ud,nullptr,&uImage),"retained UAV image");
    Ptr<ID3D11UnorderedAccessView> uView;Ptr<ID3D11RenderTargetView> uTarget;
    HR(d->CreateUnorderedAccessView(uImage.Get(),nullptr,&uView),"retained UAV");HR(d->CreateRenderTargetView(uImage.Get(),nullptr,&uTarget),"retained UAV RTV");
    slots.push_back({afw_native_targets::Kind::Color,99,uImage,ud});rules.keys[{0,99}]=ud.Format;
    afw_compact_trial::DepthStream uStream;const std::array<UINT,1> uIds{99};
    Check(uStream.Begin(c.Get(),rules,slots,220,uIds),"UAV provenance fixture");
    auto uClear=clearColor;uClear.view=uTarget.Get();uStream.Operation(c.Get(),rules,slots,uClear);
    auto u=uView.Get();c->CSSetUnorderedAccessViews(0,1,&u,nullptr);
    JSON csWrite={{"kind","compute"},{"cs",{{"bindings",JSON::array({{{"type",4},{"slot",0}}})}}}};
    uStream.Draw(c.Get(),rules,slots,depthPrograms,csWrite,JSON(),reader);
    Check(!uStream.Get(uImage.Get(),0),"unreplayed compute write invalidates retained image");
    uStream.Operation(c.Get(),rules,slots,uClear);
    JSON declaredUAV={{"type",nullptr},{"slot",0},{"source","executable_declaration"},{"bindingClass","unordered_access"}};
    csWrite["cs"]["bindings"]=JSON::array({declaredUAV});
    uStream.Draw(c.Get(),rules,slots,depthPrograms,csWrite,JSON(),reader);
    Check(!uStream.Get(uImage.Get(),0),"declaration-only compute UAV invalidates retained image");
    u=nullptr;c->CSSetUnorderedAccessViews(0,1,&u,nullptr);uStream.Operation(c.Get(),rules,slots,uClear);
    u=uView.Get();c->OMSetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,1,&u,nullptr);
    auto psWrite=state;psWrite["ps"]["bindings"]=JSON::array({{{"type",4},{"slot",0}}});
    uStream.Draw(c.Get(),rules,slots,depthPrograms,psWrite,command,reader);
    Check(!uStream.Get(uImage.Get(),0),"unreplayed pixel UAV write invalidates retained image without an RTV");
    uStream.Operation(c.Get(),rules,slots,uClear);psWrite["ps"]["bindings"]=JSON::array({declaredUAV});
    uStream.Draw(c.Get(),rules,slots,depthPrograms,psWrite,command,reader);
    Check(!uStream.Get(uImage.Get(),0),"declaration-only pixel UAV invalidates retained image without an RTV");
    u=nullptr;c->OMSetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,1,&u,nullptr);c->ClearState();
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<uint8_t> m(n);auto msg=reinterpret_cast<D3D11_MESSAGE*>(m.data());info->GetMessage(i,msg,&n);if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING&&!intentionalDepthOnlyNotices.contains(i)){++warnings;std::cerr<<msg->pDescription<<'\n';}}
    Check(warnings==0,"D3D debug warnings");JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"depthFormat",r32?"D32":"D24S8"},{"eyes",2},{"outputs",2},{"negativeChecks",negatives},
        {"comparisonPhaseTested",true},
        {"selectedComparisonMRTsTested",true},{"nativeAndCompactDepthComparisonTested",true},
        {"connectedColorSequenceTested",true},{"colorSequenceFrames",sequences},
        {"twoConnectedWorldFramesTested",true},
        {"fullResolutionColorTraceTested",true},
        {"nativeRasterManifestTested",true},
        {"scissorCases",scissorCases},{"scissorPixelsMatchNative",true},{"scissorStateRestored",true},
        {"declarationOnlyBindingsTested",true},{"failedCommandEvidenceTested",failureRecorded},
        {"decodedUNormComparisonTested",true},{"nativeCoordinateDepthTested",!r32},{"nativeCoordinateDepthGradientTested",!r32},{"depthWriteRevisionsTested",!r32},
        {"directSampledDepthTested",!r32},{"depthSnapshotReuseTested",true},{"selectedDepthCopyTested",!r32},{"selectedUIClearTested",!r32},
        {"nativeReflectionBatchTested",true},{"nativeWaterSamplingTested",true},{"matchedWaterAuditTested",true},{"matchedForwardAuditTested",!r32},{"nativeForwardMaterialsTested",!r32},{"readonlyDepthBorrowTested",true},{"geometrySyncScopeTested",true},
        {"sharedShadowAtlasesTested",!r32},{"sharedDepthSnapshotsTested",true},{"sharedDepthAtlasTested",!r32},{"operationMaterialExportsTested",!r32},{"selectiveMaterialExportsTested",!r32},{"materialSeedCacheTested",!r32},{"sharedMaterialAtlasTested",!r32},{"connectedColorPhaseTested",true},{"connectedUIInputTested",!r32},{"connectedShadowInputTested",!r32},{"nativeWaterMaskTested",!r32},{"nativeWaterRasterTested",true},{"nativeGeometryDepthOwnerTested",!r32},{"nativeMaterialResidualDepthTested",!r32},{"nativeMaterialSoleWriterTested",!r32},{"nativeDepthSliceTested",!r32},{"ownedDepthConsumersTested",!r32},{"nativeMaterialAttachmentsTested",!r32},{"nativeMaterialDepthInputsTested",!r32},{"preclearMaterialDepthInputsTested",!r32},{"nativeShadowMaskTested",!r32},{"nativeScreenShadowsTested",!r32},{"nativeScreenShadowAuditTested",!r32},{"nativeScreenShadowControlTested",!r32},{"intentionalDepthOnlyNotices",intentionalDepthOnlyNotices.size()},{"exactBoundaryAttributionTested",true},
        {"rasterPhaseProbeTested",true},{"rasterPhaseDerivativeNegativeControl",true},
        {"rasterPhaseMRTAndStencilTested",true},
        {"rasterPhaseManifestTested",true},
        {"connectedRasterPhaseTested",true},{"persistentPhaseStorageTested",true},
        {"producerProgramReuseFrames",66},{"nativeSeedAccountingTested",true},{"selectedTraceTargetsTested",true},{"preservedStartInstance",3},{"nativeImagesUnchanged",true},{"manifestOwnerTested",true},{"comparisonAttributionTested",true},{"connectedDepthStreamTested",true},{"mixedDepthStreamTested",true},{"visibilitySamplingTested",true},{"shaderVariantComparisonTested",true},{"oneAttemptPerFrameTested",true},
        {"nativeInstances",4},{"compactInstances",2},{"debugWarnings",warnings},{"comparisons",comparisons},{"performanceMeasured",false}};
    std::ofstream out(argv[2]);out<<report.dump(2);std::cout<<"compact scene integration passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
