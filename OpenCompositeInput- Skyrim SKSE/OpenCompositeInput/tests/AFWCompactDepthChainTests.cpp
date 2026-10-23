#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactSceneTrial.h"
#include <random>

// Same perspective geometry and per-eye resolution; only the packed viewport
// transform differs. Demonstrates why stereo depth is not a valid EQUAL-test
// input for an independently rasterized compact color pass.
static const char* shader=R"(
cbuffer VRValues:register(b13){float AlphaTestRefRS;float StereoEnabled;float2 EyeOffsetScale;};
struct Output {float4 position:SV_Position;float3 shading:TEXCOORD0;};
Output vs(float4 p:POSITION,uint id:SV_InstanceID) {
 Output result;result.shading=p.xyz/p.w;
#ifdef AFW_NATIVE_EYE
 id=AFW_NATIVE_EYE;
#endif
#ifndef AFW_COMPACT_EYE
 precise float x=p.x*(2-StereoEnabled)*.5+(id==0?EyeOffsetScale.x:EyeOffsetScale.y)*p.w;p.x=x;
#endif
 result.position=p;return result;
}
float4 ps(Output input):SV_Target{return float4(saturate(input.shading*.4+.5),1);}
)";
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp report");const bool warp=std::string(argv[1])=="warp";
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL fl;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&fl,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"queue");
    auto compile=[&](const char* entry,const char* profile,bool compact,int eye=-1){
        std::vector<D3D_SHADER_MACRO> defs;if(compact)defs.push_back({"AFW_COMPACT_EYE","0"});
        if(eye>=0)defs.push_back({"AFW_NATIVE_EYE",eye?"1":"0"});defs.push_back({nullptr,nullptr});Ptr<ID3DBlob> b,e;
        HR(D3DCompile(shader,strlen(shader),"depth-chain",defs.data(),nullptr,entry,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&b,&e),"compile");return b;};
    auto nv=compile("vs","vs_5_0",false),cv=compile("vs","vs_5_0",true),pc=compile("ps","ps_5_0",false);
    Ptr<ID3D11VertexShader> nativeVS,compactVS;Ptr<ID3D11PixelShader> ps;
    HR(d->CreateVertexShader(nv->GetBufferPointer(),nv->GetBufferSize(),nullptr,&nativeVS),"native VS");
    HR(d->CreateVertexShader(cv->GetBufferPointer(),cv->GetBufferSize(),nullptr,&compactVS),"compact VS");
    std::array<Ptr<ID3D11VertexShader>,2> coordinateVS;
    for(int eye=0;eye<2;++eye){auto code=compile("vs","vs_5_0",false,eye);HR(d->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&coordinateVS[eye]),"coordinate VS");}
    HR(d->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&ps),"PS");
    const F4 placement{0,1,-.5,.5};D3D11_BUFFER_DESC cbDesc{};cbDesc.ByteWidth=sizeof(placement);cbDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA cbInit{&placement};Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&cbDesc,&cbInit,&cb),"placement CB");
    auto cbRaw=cb.Get();c->VSSetConstantBuffers(13,1,&cbRaw);
    afw_compact_trial::Program placementProgram;placementProgram.original.assign(Bytes(nv.Get()).begin(),Bytes(nv.Get()).end());
    afw_compact_shader::Bytes placementBytes(sizeof(placement));memcpy(placementBytes.data(),&placement,sizeof(placement));
    auto reader=[&](ID3D11Buffer* b)->const afw_compact_shader::Bytes*{return b==cb.Get()?&placementBytes:nullptr;};
    Check(afw_compact_trial::NativeRasterPlacement(c.Get(),placementProgram,reader),"current native placement admitted");
    placementBytes.resize(8);Check(!afw_compact_trial::NativeRasterPlacement(c.Get(),placementProgram,reader),"short placement upload rejected");
    placementBytes.resize(sizeof(placement));memcpy(placementBytes.data(),&placement,sizeof(placement));
    float bad=0;memcpy(placementBytes.data()+4,&bad,4);Check(!afw_compact_trial::NativeRasterPlacement(c.Get(),placementProgram,reader),"non-stereo placement rejected");
    memcpy(placementBytes.data(),&placement,sizeof(placement));memcpy(placementBytes.data()+8,&bad,4);
    Check(!afw_compact_trial::NativeRasterPlacement(c.Get(),placementProgram,reader),"unknown eye placement rejected");
    memcpy(placementBytes.data(),&placement,sizeof(placement));cbRaw=nullptr;c->VSSetConstantBuffers(13,1,&cbRaw);
    Check(!afw_compact_trial::NativeRasterPlacement(c.Get(),placementProgram,reader),"unbound placement rejected");
    cbRaw=cb.Get();c->VSSetConstantBuffers(13,1,&cbRaw);
    D3D11_INPUT_ELEMENT_DESC element{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};Ptr<ID3D11InputLayout> layout;
    HR(d->CreateInputLayout(&element,1,nv->GetBufferPointer(),nv->GetBufferSize(),&layout),"layout");
    std::mt19937 random(157);auto unit=[&]{return float(random()%100000)/100000.f;};std::vector<F4> vertices;
    for(unsigned i=0;i<128;++i){float x=unit()*1.8f-.9f,y=unit()*1.8f-.9f;
        for(auto xy:std::array<std::array<float,2>,3>{{{x-.08f,y-.09f},{x,y+.08f},{x+.07f,y-.06f}}}){
            float w=unit()*3+.8f;vertices.push_back({xy[0]*w,xy[1]*w,(.3f+unit()*.55f)*w,w});}}
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(vertices.size()*sizeof(F4));bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA init{vertices.data()};Ptr<ID3D11Buffer> vb;HR(d->CreateBuffer(&bd,&init,&vb),"vertices");
    auto raw=vb.Get();UINT stride=sizeof(F4),offset=0;c->IASetVertexBuffers(0,1,&raw,&stride,&offset);c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");c->RSSetState(raster.Get());
    D3D11_DEPTH_STENCIL_DESC zd{};zd.DepthEnable=TRUE;zd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;zd.DepthFunc=D3D11_COMPARISON_LESS;
    Ptr<ID3D11DepthStencilState> write,equal;HR(d->CreateDepthStencilState(&zd,&write),"depth write");zd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;zd.DepthFunc=D3D11_COMPARISON_EQUAL;HR(d->CreateDepthStencilState(&zd,&equal),"depth equal");
    constexpr UINT width=511,height=377;
    auto depth=[&](UINT w){D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,nullptr,&t),"depth");return t;};
    auto view=[&](ID3D11Texture2D* t){D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;Ptr<ID3D11DepthStencilView> v;HR(d->CreateDepthStencilView(t,&vd,&v),"depth view");return v;};
    auto native=depth(width*2),own=depth(width),mixed=depth(width);auto nview=view(native.Get()),oview=view(own.Get()),mview=view(mixed.Get());
    auto run=[&](bool compact,ID3D11DepthStencilView* z,ID3D11RenderTargetView* color,ID3D11DepthStencilState* state,UINT phase=0,afw_compact_trial::RasterPhaseStore* store=nullptr,UINT virtualEye=2){
        D3D11_VIEWPORT vp{0,0,float(compact?width:width*2),float(height),0,1};c->RSSetViewports(1,&vp);
        D3D11_RECT sc{0,0,LONG(compact?width:width*2),LONG(height)};c->RSSetScissorRects(1,&sc);
        c->VSSetShader(virtualEye<2?coordinateVS[virtualEye].Get():(compact?compactVS.Get():nativeVS.Get()),nullptr,0);c->PSSetShader(color?ps.Get():nullptr,nullptr,0);
        c->OMSetRenderTargets(color?1:0,color?&color:nullptr,z);c->OMSetDepthStencilState(state,0);
        afw_compact_trial::RasterPhaseProbe probe;
        afw_compact_trial::RasterPhaseStore::Pass retained;
        if(phase)Check(compact&&(store?retained.Begin(*store,c.Get(),width,height,phase):probe.Begin(c.Get(),width,height,phase)),"phase begin");
        afw_compact_trial::NativeRasterScope coordinates;
        if(virtualEye<2)Check(coordinates.Begin(c.Get(),width,height,virtualEye,phase),"native coordinate scope");
        c->DrawInstanced(UINT(vertices.size()),compact?1:2,0,0);
        coordinates.End();probe.Commit();retained.Commit();
        D3D11_VIEWPORT restored{};UINT count=1;c->RSGetViewports(&count,&restored);
        Check(count==1&&memcmp(&restored,&vp,sizeof(vp))==0,"coordinate/phase viewport restored");};
    c->ClearDepthStencilView(nview.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);run(false,nview.Get(),nullptr,write.Get());
    c->ClearDepthStencilView(oview.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);run(true,oview.Get(),nullptr,write.Get());
    c->OMSetRenderTargets(0,nullptr,nullptr);
    nlohmann::json reports=nlohmann::json::array();uint64_t mixedFailures=0;
    for(unsigned eye=0;eye<2;++eye){Check(afw_compact_trial::Crop(c.Get(),native.Get(),mixed.Get(),eye),"crop");
        std::array<Ptr<ID3D11Texture2D>,3> colors;std::array<Ptr<ID3D11RenderTargetView>,3> views;
        for(unsigned k=0;k<3;++k){D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;
            HR(d->CreateTexture2D(&td,nullptr,&colors[k]),"color");HR(d->CreateRenderTargetView(colors[k].Get(),nullptr,&views[k]),"view");const float zero[4]{};c->ClearRenderTargetView(views[k].Get(),zero);}
        // Independent compact draw is the oracle for the connected sequence.
        c->ClearDepthStencilView(oview.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);run(true,oview.Get(),views[0].Get(),write.Get());
        run(true,oview.Get(),views[1].Get(),equal.Get());run(true,mview.Get(),views[2].Get(),equal.Get());c->OMSetRenderTargets(0,nullptr,nullptr);
        auto connected=afw_native_mirror::ImageComparison::Compare(c.Get(),colors[0].Get(),colors[1].Get());
        auto mixedColor=afw_native_mirror::ImageComparison::Compare(c.Get(),colors[0].Get(),colors[2].Get());
        auto depthDiff=afw_compact_trial::SceneComparison::Compare(c.Get(),own.Get(),mixed.Get());
        Check(connected["available"]&&connected["changedPixels"]==0,"connected depth/color must agree exactly");
        mixedFailures+=mixedColor["changedPixels"].get<uint64_t>();reports.push_back({{"nativeEye",eye},{"connected",connected},{"stereoDepthIntoCompactColor",mixedColor},{"depth",depthDiff}});
    }
    // V166 changed the color viewport but imported origin-zero depth. Reproduce
    // that mismatch, then generate BOTH passes on the same one-column phase.
    // Copying depth bytes alone cannot change their rasterization provenance.
    auto phased=depth(width);auto phasedView=view(phased.Get());
    std::array<Ptr<ID3D11Texture2D>,3> phaseColors;std::array<Ptr<ID3D11RenderTargetView>,3> phaseViews;
    for(unsigned k=0;k<3;++k){D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;
        HR(d->CreateTexture2D(&td,nullptr,&phaseColors[k]),"phase color");HR(d->CreateRenderTargetView(phaseColors[k].Get(),nullptr,&phaseViews[k]),"phase view");
        const float zero[4]{};c->ClearRenderTargetView(phaseViews[k].Get(),zero);}
    c->ClearDepthStencilView(phasedView.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
    run(true,phasedView.Get(),phaseViews[0].Get(),write.Get(),1);
    run(true,phasedView.Get(),phaseViews[1].Get(),equal.Get(),1);
    run(true,oview.Get(),phaseViews[2].Get(),equal.Get(),1);c->OMSetRenderTargets(0,nullptr,nullptr);
    auto phaseConnected=afw_native_mirror::ImageComparison::Compare(c.Get(),phaseColors[0].Get(),phaseColors[1].Get());
    auto phaseMixed=afw_native_mirror::ImageComparison::Compare(c.Get(),phaseColors[0].Get(),phaseColors[2].Get());
    Check(phaseConnected["available"]&&phaseConnected["changedPixels"]==0,"phase-aligned depth/color must agree");
    Check(phaseMixed["available"]&&phaseMixed["changedPixels"].get<uint64_t>()>0,"fixture must expose shifted-color/origin-zero-depth error");
    afw_compact_trial::RasterPhaseStore retained;
    c->ClearDepthStencilView(phasedView.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
    for(auto& v:phaseViews){const float zero[4]{};c->ClearRenderTargetView(v.Get(),zero);}
    run(true,phasedView.Get(),phaseViews[0].Get(),write.Get(),1,&retained);
    run(true,phasedView.Get(),phaseViews[1].Get(),equal.Get(),1,&retained);
    Check(retained.Draws()==2&&retained.Allocations()==3&&retained.Flushes()==0,"perspective depth persists without per-draw copies");
    c->OMSetRenderTargets(0,nullptr,nullptr);for(unsigned k=0;k<2;++k)retained.Flush(phaseColors[k].Get());
    const auto retainedResult=afw_native_mirror::ImageComparison::Compare(c.Get(),phaseColors[0].Get(),phaseColors[1].Get());
    Check(retainedResult["available"]&&retainedResult["changedPixels"]==0,"persistent phase depth/color agree for perspective geometry");
    // Keep native clip-space packing and viewport scale but rasterize only the
    // selected instance into a one-eye image. Translation is a coordinate
    // convention, not a second-eye allocation or draw.
    nlohmann::json virtualReports=nlohmann::json::array();
    auto nativeColor=Tex(d.Get(),width*2,height,1,nullptr,DXGI_FORMAT_R8G8B8A8_UNORM);
    Ptr<ID3D11RenderTargetView> nativeColorView;HR(d->CreateRenderTargetView(nativeColor.texture.Get(),nullptr,&nativeColorView),"native color view");
    const float clearColor[4]{};c->ClearRenderTargetView(nativeColorView.Get(),clearColor);
    run(false,nview.Get(),nativeColorView.Get(),equal.Get());c->OMSetRenderTargets(0,nullptr,nullptr);
    for(UINT eye=0;eye<2;++eye){
        afw_compact_trial::RasterPhaseStore phase;
        for(auto& v:phaseViews)c->ClearRenderTargetView(v.Get(),clearColor);
        c->ClearDepthStencilView(phasedView.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
        run(true,phasedView.Get(),phaseViews[0].Get(),write.Get(),eye,&phase,eye);
        run(true,phasedView.Get(),phaseViews[1].Get(),equal.Get(),eye,&phase,eye);
        c->OMSetRenderTargets(0,nullptr,nullptr);phase.Flush(phased.Get());
        for(UINT k=0;k<2;++k)phase.Flush(phaseColors[k].Get());
        Check(afw_compact_trial::Crop(c.Get(),native.Get(),mixed.Get(),eye),"virtual reference crop");
        Check(afw_compact_trial::Crop(c.Get(),nativeColor.texture.Get(),phaseColors[2].Get(),eye),"virtual color crop");
        auto diff=afw_compact_trial::SceneComparison::Compare(c.Get(),mixed.Get(),phased.Get());
        auto colorDiff=afw_compact_trial::SceneComparison::Compare(c.Get(),phaseColors[2].Get(),phaseColors[0].Get());
        auto connected=afw_native_mirror::ImageComparison::Compare(c.Get(),phaseColors[0].Get(),phaseColors[1].Get());
        Check(connected["available"]&&connected["changedPixels"]==0,"native coordinates depth/color agree");
        Check(diff["available"]&&colorDiff["available"],"coordinate comparisons available");
        if(!eye)Check(diff["changedPixels"]==0&&colorDiff["changedPixels"]==0,"left native coordinates exact");
        else Check(colorDiff["maxByteDifference"].get<UINT>()<=1&&colorDiff["changedPixels"].get<UINT>()<32,"right native-coordinate color tolerance");
        virtualReports.push_back({{"eye",eye},{"depth",diff},{"color",colorDiff},{"connected",connected}});
    }
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<uint8_t> m(n);auto msg=reinterpret_cast<D3D11_MESSAGE*>(m.data());info->GetMessage(i,msg,&n);if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<msg->pDescription<<'\n';}}
    Check(!warnings,"D3D warnings");Check(mixedFailures>0,"fixture must expose mixed-grid depth error");
    std::ofstream out(argv[2]);out<<nlohmann::json({{"passed",true},{"device",warp?"warp":"hardware"},{"debugWarnings",warnings},{"mixedGridMismatches",mixedFailures},{"reports",reports},
        {"phaseAlignedDepthColorTested",true},{"phaseConnected",phaseConnected},{"phaseMixed",phaseMixed},
        {"persistentPhaseDepthColorTested",true},{"persistentPhaseConnected",retainedResult},{"nativeCoordinateExperiment",virtualReports},
        {"nativePlacementNegativeCases",4},{"nativeCoordinateScopeTested",true}}).dump(2);
    std::cout<<"connected depth/color exact; mixed-grid mismatches "<<mixedFailures<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
