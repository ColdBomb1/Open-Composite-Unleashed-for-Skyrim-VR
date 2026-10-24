#pragma once
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeMaterialMotion.h"
static JSON WaterTemporalCases(ID3D11Device* d,ID3D11DeviceContext* c,const std::vector<uint8_t>& code){
    constexpr UINT W=129,H=65,N=W*H;std::vector<uint32_t> current(N,0xff203040u),prior(N),coverage(N,0x00ff0000u),empty(N);
    std::vector<float> z(N,.8f),opaque(N,.95f),motion(N*2,0);
    for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x)prior[y*W+x]=0xff208000u|((x/8)%2?200:20);
    auto now=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,current.data()),old=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,prior.data());
    auto water=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,coverage.data()),oldWater=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,coverage.data());
    auto depth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,z.data()),oldDepth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,z.data()),ground=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,opaque.data());
    auto player=Make(d,W,H,DXGI_FORMAT_R8_UINT,empty.data());
    D3D11_TEXTURE2D_DESC md{};md.Width=W;md.Height=H;md.MipLevels=md.ArraySize=md.SampleDesc.Count=1;md.Format=DXGI_FORMAT_R32G32_FLOAT;md.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA mi{motion.data(),W*8};Ptr<ID3D11Texture2D> mv;Ptr<ID3D11ShaderResourceView> motionView;
    HR(d->CreateTexture2D(&md,&mi,&mv),"temporal motion");HR(d->CreateShaderResourceView(mv.Get(),nullptr,&motionView),"temporal motion view");
    Ptr<ID3D11Texture2D> cameraMV;Ptr<ID3D11ShaderResourceView> cameraView;HR(d->CreateTexture2D(&md,&mi,&cameraMV),"temporal camera motion");HR(d->CreateShaderResourceView(cameraMV.Get(),nullptr,&cameraView),"camera motion view");
    Images images{depth.view.Get(),now.view.Get(),water.view.Get(),ground.view.Get(),now.view.Get(),depth.view.Get()};
    afw_finished_water::History history;history.color=old.view.Get();history.depth=oldDepth.view.Get();history.water=oldWater.view.Get();
    history.motion=motionView.Get();history.cameraMotion=cameraView.Get();history.player=player.view.Get();history.parameters.enabled=1;
    for(UINT i=0;i<4;++i)history.parameters.inverse[i*4+i]=history.parameters.transform[i*4+i]=1;
    afw_finished_water::Detail pass;Check(pass.Prepare(d,code.data(),code.size(),W,H),"temporal water prepare");auto p=Params(W,H);p.model=3;
    auto execute=[&](bool previous){Check(pass.Execute(p,images,previous?&history:nullptr),"temporal water execute");return Pixels(d,c,pass.Texture());};
    auto fallback=execute(false);UINT cases=0,pixels=0;
    for(int shift:{-3,3}){
        history.parameters.inverse[3]=float(2*shift)/W;history.parameters.transform[3]=-float(2*shift)/W;
        auto result=execute(true);
        for(UINT y=12;y<H-12;++y)for(UINT x=16;x<W-16;++x){const auto at=(y*W+x)*4;const UINT expected=prior[y*W+x+shift];
            for(UINT channel=0;channel<4;++channel)Check(std::abs(int(result[at+channel])-int((expected>>(channel*8))&255))<=1,"native target-eye reflection follows history camera transform");++pixels;}
        ++cases;
        for(UINT bad=0;bad<5;++bad){
            if(bad==0){c->UpdateSubresource(oldWater.texture.Get(),0,nullptr,empty.data(),W*4,0);}
            if(bad==1){auto wrong=z;std::fill(wrong.begin(),wrong.end(),.5f);c->UpdateSubresource(oldDepth.texture.Get(),0,nullptr,wrong.data(),W*4,0);}
            if(bad==2){std::fill(motion.begin(),motion.end(),.1f);c->UpdateSubresource(mv.Get(),0,nullptr,motion.data(),W*8,0);}
            if(bad==3){std::vector<uint32_t> occupied(N,0xffffffffu);c->UpdateSubresource(player.texture.Get(),0,nullptr,occupied.data(),W*4,0);}
            if(bad==4)history.parameters.confidence=0;
            Check(execute(true)==fallback,"invalid water history uses current reconstruction exactly");++cases;
            c->UpdateSubresource(oldWater.texture.Get(),0,nullptr,coverage.data(),W*4,0);c->UpdateSubresource(oldDepth.texture.Get(),0,nullptr,z.data(),W*4,0);
            std::fill(motion.begin(),motion.end(),0.f);c->UpdateSubresource(mv.Get(),0,nullptr,motion.data(),W*8,0);
            c->UpdateSubresource(player.texture.Get(),0,nullptr,empty.data(),W*4,0);history.parameters.confidence=1;
        }
        p.enabled=0;Check(execute(true)==result,"same-eye water does not need uniform material optics");p.enabled=1;++cases;
    }
    c->UpdateSubresource(water.texture.Get(),0,nullptr,empty.data(),W*4,0);
    Check(execute(true)==Pixels(d,c,now.texture.Get()),"current dry pixels never take old water");++cases;
    auto bad=history;bad.depth=old.view.Get();Check(!pass.Execute(p,images,&bad)&&!pass.Color(),"bad temporal depth view fails closed");++cases;
    bad=history;bad.parameters.inverse[0]=std::numeric_limits<float>::quiet_NaN();Check(!pass.Execute(p,images,&bad)&&!pass.Color(),"bad temporal matrix fails closed");++cases;
    c->ClearState();return {{"passed",true},{"cases",cases},{"checkedReflectionPixels",pixels},{"historyOnlyFromPriorNativeEye",true}};
}
// Bounded water-border and pre-resolve ownership regressions. No game captures.
static JSON WaterEdgeCases(ID3D11Device* d,ID3D11DeviceContext* c,const std::vector<uint8_t>& code){
    constexpr UINT W=512,H=512,N=W*H;
    std::vector<uint32_t> rgb(N),base(N,0xff808080u),mask(N,0x00800000u);
    std::vector<float> surface(N,.8f),opaque(N,.95f);
    for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x)rgb[y*W+x]=0xff808000u|(x/2);
    auto src=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,rgb.data()),target=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,base.data());
    auto coverage=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,mask.data());
    auto z=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,surface.data()),ground=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,opaque.data());
    Images images{z.view.Get(),src.view.Get(),coverage.view.Get(),ground.view.Get(),target.view.Get(),z.view.Get()};
    afw_finished_water::Detail pass;Check(pass.Prepare(d,code.data(),code.size(),W,H),"edge water prepare");
    JSON cases=JSON::array();
    for(float direction:{-1.f,1.f}){
        auto p=Params(W,H);p.transform[3]=direction;p.inverse[3]=-direction;p.model=1;
        Check(pass.Execute(p,images),"hard water border reference");auto old=Pixels(d,c,pass.Texture());
        p.model=2;Check(pass.Execute(p,images),"smooth water border");auto now=Pixels(d,c,pass.Texture());
        int oldJump=0,newJump=0;UINT fractional=0,unchangedInterior=0;
        for(UINT x=1;x<W;++x){const auto at=(H/2*W+x)*4,prev=at-4;
            oldJump=(std::max)(oldJump,std::abs(int(old[at])-int(old[prev])));
            newJump=(std::max)(newJump,std::abs(int(now[at])-int(now[prev])));
            if(now[at]!=128&&now[at]!=old[at])++fractional;
            if(x>W/3&&x<2*W/3){Check(now[at]==old[at],"interior correction preserved");++unchangedInterior;}
            Check(now[at]>=std::min<uint8_t>(128,old[at])&&now[at]<=std::max<uint8_t>(128,old[at]),"edge change bounded by original correction");
        }
        Check(oldJump>=8&&newJump<=oldJump/2+1&&fractional>=4,"hard correction cutoff replaced by gradual ramp");
        for(UINT i=0;i<N;++i){Check(now[i*4+3]==255,"water alpha unchanged");
            if(now[i*4]!=128)Check(old[i*4]!=128,"no water correction outside valid reference footprints");}
        // Same RGB with fractional current confidence must still be corrected.
        for(UINT i=0;i<N;++i)base[i]=(i%2?0x80808080u:0x00808080u);
        c->UpdateSubresource(target.texture.Get(),0,nullptr,base.data(),W*4,0);
        Check(pass.Execute(p,images),"fractional current water");auto partial=Pixels(d,c,pass.Texture());
        for(UINT i=0;i<N;++i){Check(partial[i*4+3]==(i%2?128:0),"confidence retained");
            Check(partial[i*4]==(i%2?now[i*4]:128),"current confidence admitted and holes untouched");}
        std::fill(base.begin(),base.end(),0xff808080u);c->UpdateSubresource(target.texture.Get(),0,nullptr,base.data(),W*4,0);
        cases.push_back({{"direction",direction},{"oldMaximumStep",oldJump},{"newMaximumStep",newJump},{"fractionalPixels",fractional},{"interiorPixels",unchangedInterior}});
    }
    c->ClearState();return {{"passed",true},{"cases",cases}};
}

struct TestCurrentFilter {
    ID3D11DeviceContext* c;ID3D11ComputeShader* shader;ID3D11ShaderResourceView* view;ID3D11UnorderedAccessView* output;UINT width,height,calls=0;
    static ID3D11ShaderResourceView* Apply(void* data,const afw_finished_world::Plane& color,const afw_finished_world::Plane&){
        auto& f=*static_cast<TestCurrentFilter*>(data);++f.calls;auto* v=color.srv.Get();
        f.c->CSSetShaderResources(0,1,&v);f.c->CSSetUnorderedAccessViews(0,1,&f.output,nullptr);f.c->CSSetShader(f.shader,nullptr,0);
        f.c->Dispatch((f.width+7)/8,(f.height+7)/8,1);f.c->ClearState();return f.view;
    }
};
static JSON WaterOwnershipCases(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& manifest){
    namespace fw=afw_finished_world;constexpr UINT W=512,H=256,N=W*H;
    auto a=Load(manifest.at("world").at(0)),b=Load(manifest.at("world").at(1)),r=Load(manifest.at("edgeResolve"));
    fw::Programs programs{{a.data(),a.size()},{b.data(),b.size()},{r.data(),r.size()}};
    programs.cacheUsability=manifest.value("cacheUsability",false);
    fw::World world;Check(world.Prepare(d,programs,W,H),"filter world prepare");
    std::vector<uint32_t> rgb(N,0xff204030u),prior(N,0xff906010u),zeros(N,0);std::vector<float> z(N,.8f);std::vector<float> movement(N*2,0);
    auto source=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,rgb.data()),history=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,prior.data());
    auto depth=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,z.data()),mask=Make(d,W,H,DXGI_FORMAT_R8_UINT,zeros.data());
    D3D11_TEXTURE2D_DESC md{};md.Width=W;md.Height=H;md.MipLevels=md.ArraySize=md.SampleDesc.Count=1;md.Format=DXGI_FORMAT_R32G32_FLOAT;md.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA mi{movement.data(),W*8};Ptr<ID3D11Texture2D> motion;Ptr<ID3D11ShaderResourceView> mv;
    HR(d->CreateTexture2D(&md,&mi,&motion),"motion fixture");HR(d->CreateShaderResourceView(motion.Get(),nullptr,&mv),"motion view");
    fw::Images real{depth.view.Get(),source.view.Get(),mask.view.Get()},old{depth.view.Get(),history.view.Get(),mask.view.Get(),mv.Get(),mv.Get()};
    fw::Parameters p;p.width=p.sourceWidth=W;p.height=p.sourceHeight=H;p.nearZ=1;p.farZ=100;p.border=6;
    for(UINT i=0;i<4;++i)p.transform[i*4+i]=1;auto hp=p;hp.border=0;
    auto outDesc=md;outDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;outDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    Ptr<ID3D11Texture2D> output;Ptr<ID3D11ShaderResourceView> ov;Ptr<ID3D11UnorderedAccessView> ou;
    HR(d->CreateTexture2D(&outDesc,nullptr,&output),"filter output");HR(d->CreateShaderResourceView(output.Get(),nullptr,&ov),"filter view");HR(d->CreateUnorderedAccessView(output.Get(),nullptr,&ou),"filter UAV");
    const char* sourceCode="Texture2D<float4> src:register(t0);RWTexture2D<float4> dst:register(u0);[numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){uint w,h;dst.GetDimensions(w,h);if(p.x>=w||p.y>=h)return;float4 c=src[p.xy];dst[p.xy]=float4(saturate(c.rgb+float3(.2,0,0)),c.a);}";
    Ptr<ID3DBlob> bytecode,errors;HR(D3DCompile(sourceCode,strlen(sourceCode),nullptr,nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&bytecode,&errors),"filter shader compile");
    Ptr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(bytecode->GetBufferPointer(),bytecode->GetBufferSize(),nullptr,&shader),"filter shader");
    TestCurrentFilter f{c,shader.Get(),ov.Get(),ou.Get(),W,H};UINT mixed=0,historical=0;
    for(float direction:{-1.f,1.f}){
        p.transform[3]=direction*.75f;c->PSSetShaderResources(5,1,source.view.GetAddressOf());
        Check(world.Execute(p,real,&hp,&old),"reference world");auto before=Pixels(d,c,world.Color()->texture.Get()),beforeDepth=Pixels(d,c,world.Depth()->texture.Get());
        Check(world.Execute(p,real,&hp,&old,TestCurrentFilter::Apply,&f),"pre-resolve current filter");
        Ptr<ID3D11ShaderResourceView> restored;c->PSGetShaderResources(5,1,&restored);Check(restored==source.view,"world filter restores outer state");
        auto after=Pixels(d,c,world.Color()->texture.Get()),current=Pixels(d,c,output.Get()),previous=Pixels(d,c,world.HistoryColor()->texture.Get());
        Check(beforeDepth==Pixels(d,c,world.Depth()->texture.Get()),"filter never changes resolved depth");
        for(UINT i=0;i<N;++i){auto at=i*4;
            if(before[at+3]==128){Check(memcmp(before.data()+at,after.data()+at,4)==0,"history-only color is never corrected");++historical;}
            if(current[at+3]&&current[at+3]<255&&previous[at+3]){
                float cc=std::clamp((current[at+3]/255.f-.01f)/.99f,0.f,1.f),hc=std::clamp((previous[at+3]/255.f-.01f)/.99f,0.f,1.f);
                float weight=(1-cc)*hc,total=cc+weight;if(total<=.0001f)continue;
                float expected=current[at]+(previous[at]-float(current[at]))*weight/total;
                Check(std::abs(after[at]-expected)<=1.01f,"only current contribution receives correction before history mix");++mixed;
            }
            Check(before[at+3]==after[at+3],"resolved ownership unchanged");
        }
    }
    Check(mixed>100&&historical>100&&f.calls==2,"both history paths exercised");
    for(UINT mode=0;mode<3;++mode){
        auto bad=[](void* data,const fw::Plane&,const fw::Plane& depth)->ID3D11ShaderResourceView*{
            auto mode=*static_cast<UINT*>(data);if(mode==2)throw std::runtime_error("injected filter failure");return mode==1?depth.srv.Get():nullptr;};
        bool rejected=false;try{rejected=!world.Execute(p,real,&hp,&old,bad,&mode);}catch(const std::runtime_error&){rejected=mode==2;}
        Check(rejected&&!world.Color()&&!world.Depth(),"failed current filter cannot expose stale output");
        Ptr<ID3D11ShaderResourceView> restored;c->PSGetShaderResources(5,1,&restored);Check(restored==source.view,"failure restores outer state");
    }
    c->ClearState();return {{"passed",true},{"mixedPixels",mixed},{"historyPixels",historical},{"rejections",3}};
}

struct ReplayWaterFilter {
    afw_finished_water::Detail* pass;Parameters parameters;Images inputs;
    const afw_finished_water::History* history=nullptr;
    const afw_finished_water::Appearance* appearance=nullptr;
    static ID3D11ShaderResourceView* Apply(void* data,const afw_finished_world::Plane& color,const afw_finished_world::Plane& depth){
        auto& f=*static_cast<ReplayWaterFilter*>(data);f.inputs.warped=color.srv.Get();f.inputs.warpedDepth=depth.srv.Get();
        return f.pass->Execute(f.parameters,f.inputs,f.history,f.appearance)?f.pass->Color():nullptr;
    }
    static bool Resolve(void* data,const afw_finished_world::Plane& color,const afw_finished_world::Plane& depth,
        const afw_finished_world::Plane& old,const afw_finished_world::Plane& oldDepth,
        const afw_finished_world::Plane& target,const afw_finished_world::Plane& targetDepth,const afw_finished_world::Plane& confidence){
        auto& f=*static_cast<ReplayWaterFilter*>(data);f.inputs.warped=color.srv.Get();f.inputs.warpedDepth=depth.srv.Get();
        afw_finished_water::Resolved output{old.srv.Get(),oldDepth.srv.Get(),target.uav.Get(),targetDepth.uav.Get(),confidence.uav.Get()};
        return f.pass->Execute(f.parameters,f.inputs,f.history,f.appearance,&output);
    }
};
// One real consecutive capture pair, native target used only by external scoring.
static JSON ReplayWaterTemporal(ID3D11Device* d,ID3D11DeviceContext* c,const std::vector<uint8_t>& code,
    const JSON& manifest,const Parameters& parameters,Images inputs,const JSON& recorded,const std::filesystem::path& folder){
    namespace fw=afw_finished_world;const UINT W=parameters.width,H=parameters.height,N=W*H;
    std::array<Image,5> old;const char* names[]{"color","depth","water","motion","player"};
    const DXGI_FORMAT formats[]{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R24G8_TYPELESS,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R8_UINT};
    for(UINT i=0;i<5;++i){auto data=Load(recorded.at(names[i]));const UINT bytes=i==4?1:4;
        Check(data.size()==size_t(N)*bytes,"temporal capture plane size");old[i]=Make(d,W,H,formats[i],data.data(),bytes);}
    auto cameraCode=Load(manifest.at("world").at(3));Ptr<ID3D11ComputeShader> cameraShader;
    HR(d->CreateComputeShader(cameraCode.data(),cameraCode.size(),nullptr,&cameraShader),"recorded camera shader");
    auto motion=recorded.at("cameraMotion").get<std::array<float,20>>();D3D11_BUFFER_DESC bd{};bd.ByteWidth=80;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA bi{motion.data()};Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&bi,&cb),"recorded camera constants");
    D3D11_TEXTURE2D_DESC td{};td.Width=W;td.Height=H;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R16G16_FLOAT;
    td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;Ptr<ID3D11Texture2D> camera;Ptr<ID3D11ShaderResourceView> cameraView;Ptr<ID3D11UnorderedAccessView> cameraOut;
    HR(d->CreateTexture2D(&td,nullptr,&camera),"recorded camera texture");HR(d->CreateShaderResourceView(camera.Get(),nullptr,&cameraView),"recorded camera view");
    HR(d->CreateUnorderedAccessView(camera.Get(),nullptr,&cameraOut),"recorded camera output");
    c->CSSetShader(cameraShader.Get(),nullptr,0);c->CSSetConstantBuffers(2,1,cb.GetAddressOf());c->CSSetShaderResources(0,1,old[1].view.GetAddressOf());
    c->CSSetUnorderedAccessViews(7,1,cameraOut.GetAddressOf(),nullptr);c->Dispatch((W+7)/8,(H+7)/8,1);c->ClearState();
    afw_finished_water::History history;history.parameters.enabled=1;history.parameters.transform=recorded.at("transform").get<std::array<float,16>>();
    history.parameters.inverse=recorded.at("inverse").get<std::array<float,16>>();history.color=old[0].view.Get();history.depth=old[1].view.Get();
    history.parameters.confidence=recorded.value("confidence",1.f);
    history.water=old[2].view.Get();history.motion=old[3].view.Get();history.player=old[4].view.Get();history.cameraMotion=cameraView.Get();
    auto scatter=Load(manifest.at("world").at(0)),gather=Load(manifest.at("world").at(1)),resolve=Load(manifest.at(manifest.contains("historyPrimaryResolve")?"historyPrimaryResolve":"edgeResolve"));
    if(manifest.contains("historySecondaryWorld")){scatter=Load(manifest.at("historySecondaryWorld").at(0));gather=Load(manifest.at("historySecondaryWorld").at(1));}
    const bool appearanceReplay=recorded.contains("appearance");
    afw_finished_water::Appearance appearance;Image currentMotion,currentMask;
    if(appearanceReplay){const auto& a=recorded.at("appearance");appearance.parameters.enabled=1;
        appearance.parameters.cameraMotion=a.at("cameraMotion").get<std::array<float,16>>();
        auto motionBytes=Load(a.at("motion")),maskBytes=Load(a.at("player"));
        Check(motionBytes.size()==size_t(N)*4&&maskBytes.size()==N,"appearance current input sizes");
        currentMotion=Make(d,W,H,DXGI_FORMAT_R16G16_FLOAT,motionBytes.data());currentMask=Make(d,W,H,DXGI_FORMAT_R8_UINT,maskBytes.data(),1);
        appearance.motion=currentMotion.view.Get();appearance.player=currentMask.view.Get();}
    if(appearanceReplay&&recorded.at("appearance").value("mode",1)==2){
        const auto& a=recorded.at("appearance");appearance.parameters.enabled=2;
        appearance.parameters.previousSourceToHistory=a.at("previousSourceToHistory").get<std::array<float,16>>();
        appearance.parameters.historyToPreviousSource=a.at("historyToPreviousSource").get<std::array<float,16>>();
        appearance.parameters.sourceInfinity=recorded.at("sourceInfinity");appearance.parameters.historyInfinity=recorded.at("historyInfinity");
    }
    fw::Programs programs{{scatter.data(),scatter.size()},{gather.data(),gather.size()},{resolve.data(),resolve.size()}};
    std::array<std::vector<uint8_t>,2> historyCodes;
    if(appearanceReplay){
        for(UINT i=0;i<2;++i)historyCodes[i]=Load(manifest.at(manifest.contains("historyPrimaryWorld")?"historyPrimaryWorld":"historyWorld").at(i));
        programs.historyScatter={historyCodes[0].data(),historyCodes[0].size()};
        programs.historyGather={historyCodes[1].data(),historyCodes[1].size()};
        programs.edgeResolve={resolve.data(),resolve.size()};
    }
    programs.cacheUsability=manifest.value("cacheUsability",false);
    fw::World world;Check(world.Prepare(d,programs,W,H),"temporal recorded world");afw_finished_water::Detail pass;
    // Optional source-only A/B of history filtering, with identical geometry,
    // appearance mode and frozen input resources. Never consumes native target.
    fw::World referenceWorld;std::vector<uint8_t> referenceGather,referenceCurrentGather,referenceScatter,referenceCurrentScatter;
    const bool filterReplay=recorded.contains("referenceHistoryGather");
    if(filterReplay){referenceGather=Load(recorded.at("referenceHistoryGather"));auto referencePrograms=programs;referencePrograms.cacheUsability=recorded.value("referenceCacheUsability",false);
        referencePrograms.historyGather={referenceGather.data(),referenceGather.size()};
        if(recorded.contains("referenceCurrentGather")){
            referenceCurrentGather=Load(recorded.at("referenceCurrentGather"));
            referencePrograms.gather={referenceCurrentGather.data(),referenceCurrentGather.size()};
        }
        if(recorded.contains("referenceHistoryScatter")){
            referenceScatter=Load(recorded.at("referenceHistoryScatter"));referencePrograms.historyScatter={referenceScatter.data(),referenceScatter.size()};
            referenceCurrentScatter=Load(recorded.at("referenceCurrentScatter"));referencePrograms.scatter={referenceCurrentScatter.data(),referenceCurrentScatter.size()};
        }
        Check(referenceWorld.Prepare(d,referencePrograms,W,H),"filter reference world");}
    fw::World* activeWorld=&world;
    Check(pass.Prepare(d,code.data(),code.size(),W,H),"temporal recorded water");
    const bool fused=manifest.contains("waterFusedResolve");
    if(fused){auto shader=Load(manifest.at("waterFusedResolve"));Check(pass.PrepareResolve(shader.data(),shader.size()),"fused recorded water");}
    std::vector<uint8_t> zeros(N);auto player=Make(d,W,H,DXGI_FORMAT_R8_UINT,zeros.data(),1);
    fw::Parameters p;p.width=p.sourceWidth=W;p.height=p.sourceHeight=H;p.border=UINT(std::ceil(std::min(W,H)*.02f));
    p.nearZ=parameters.nearZ;p.farZ=parameters.farZ;p.transform=parameters.transform;
    std::copy_n(parameters.source,4,p.source);std::copy_n(parameters.target,4,p.target);
    fw::Images real{inputs.depth,inputs.color,player.view.Get()};ReplayWaterFilter filter{&pass,parameters,inputs};
    auto hp=p;hp.historical=1;hp.transform=history.parameters.transform;
    if(appearanceReplay){p.excludeCurrentPlayer=1;real.mask=currentMask.view.Get();
        p.sourceInfinity=recorded.at("sourceInfinity");p.targetInfinity=recorded.at("targetInfinity");
        hp.sourceInfinity=recorded.at("historyInfinity");hp.targetInfinity=p.targetInfinity;}
    fw::Images previous{old[1].view.Get(),old[0].view.Get(),old[4].view.Get(),old[3].view.Get(),cameraView.Get()};
    const bool primaryReplay=appearance.parameters.enabled==2;
    fw::PrimaryEvidence primary;primary.historyFirst=true;primary.cameraToPrevious=appearance.parameters.cameraMotion;
    primary.motion=appearance.motion;primary.player=appearance.player;primary.water=inputs.mask;
    afw_finished_material::Motion material,referenceMaterial;std::array<float,16> materialTransform{};
    const bool materialReplay=recorded.contains("referenceMaterialMotion");
    if(manifest.contains("materialMotion")){
        auto code=Load(manifest.at("materialMotion"));
        Check(material.Prepare(d,{code.data(),code.size()},W,H,manifest.value("cooperativeMaterial",false)),"recorded material prepare");
        materialTransform=recorded.at("materialTransform").get<std::array<float,16>>();
        if(materialReplay){auto referenceCode=Load(recorded.at("referenceMaterialMotion"));
            Check(filterReplay&&referenceMaterial.Prepare(d,{referenceCode.data(),referenceCode.size()},W,H,recorded.value("referenceCooperativeMaterial",false)),"recorded reference material prepare");}
    }
    auto run=[&](bool temporal,bool materialOnly=false,bool worldOnly=false){filter.parameters.model=appearanceReplay||temporal?3:2;filter.history=appearanceReplay||temporal?&history:nullptr;
        if(primaryReplay)appearance.parameters.enabled=temporal||filterReplay?2:1;
        filter.appearance=appearanceReplay&&(temporal||primaryReplay)?&appearance:nullptr;
        activeWorld=filterReplay&&!temporal?&referenceWorld:&world;
        primary.historyWater=primary.materialMotion=nullptr;
        if((temporal||materialReplay)&&manifest.contains("materialMotion")){
            auto& activeMaterial=temporal?material:referenceMaterial;
            if(!worldOnly)Check(activeMaterial.Execute(materialTransform,{previous.depth,previous.color,previous.mask,history.water,
                real.depth,real.color,real.mask,inputs.mask}),"recorded material execute");
            primary.historyWater=history.water;primary.materialMotion=activeMaterial.View();
        }
        if(materialOnly)return;
        Check(activeWorld->Execute(p,real,appearanceReplay?&hp:nullptr,appearanceReplay?&previous:nullptr,ReplayWaterFilter::Apply,&filter,primaryReplay?&primary:nullptr,fused&&(temporal||recorded.value("referenceFusedResolve",false))?ReplayWaterFilter::Resolve:nullptr),"temporal recorded execute");};
    auto confidenceBytes=[&](){Ptr<ID3D11Resource> r;Ptr<ID3D11Texture2D> t;activeWorld->Edge().confidence->GetResource(&r);HR(r.As(&t),"confidence texture");return Pixels(d,c,t.Get());};
    run(false);auto reference=Pixels(d,c,activeWorld->Color()->texture.Get()),depth=Pixels(d,c,activeWorld->Depth()->texture.Get());
    const auto referenceConfidence=confidenceBytes();
    const bool geometryComparison=recorded.value("geometryComparison",false);
    Check(!geometryComparison||(filterReplay&&recorded.contains("referenceCurrentGather")),"geometry comparison requires explicit shader controls");
    run(true);auto candidate=Pixels(d,c,activeWorld->Color()->texture.Get());
    const bool confidenceExact=referenceConfidence==confidenceBytes();
    if(fused)Check(confidenceExact,"fused source confidence exact");
    const bool depthExact=depth==Pixels(d,c,activeWorld->Depth()->texture.Get());
    if(!geometryComparison)Check(depthExact,"temporal depth exact");
    // Optional offline stage evidence. The crop selects output bytes only; it
    // does not change any shader input, dispatch, visibility or color choice.
    if(recorded.contains("stageCrop")){
        const auto rect=recorded.at("stageCrop").get<std::array<UINT,4>>();
        Check(rect[2]&&rect[3]&&rect[0]<W&&rect[1]<H&&rect[2]<=W-rect[0]&&rect[3]<=H-rect[1],"stage crop bounds");
        for(const auto& item:{std::pair{"history-gather",world.HistoryColor()->texture.Get()},
            std::pair{"current-gather",world.CurrentColor()->texture.Get()},
            std::pair{"history-depth",world.HistoryDepth()->texture.Get()},
            std::pair{"current-depth",world.CurrentDepth()->texture.Get()},
            std::pair{"current-water",pass.Texture()},std::pair{"resolved",world.Color()->texture.Get()}}){
            if(!item.second)continue; // Fused correction has no standalone intermediate.
            const auto bytes=Pixels(d,c,item.second);std::ofstream stream(folder/(std::string(item.first)+"-crop.bin"),std::ios::binary);
            for(UINT y=0;y<rect[3];++y)stream.write(reinterpret_cast<const char*>(bytes.data()+((rect[1]+y)*W+rect[0])*4),rect[2]*4);
            Check(bool(stream),"stage crop output");
        }
        std::ofstream(folder/"stage-crop.json")<<JSON{{"rect",rect},{"colorFormat","RGBA8_UNORM"},{"depthFormat","R32_FLOAT"},{"nativeTargetInputs",0}}.dump(2);
    }
    UINT changed=0,ownershipChanged=0,coverageLost=0,coverageGained=0;
    for(UINT i=0;i<N;++i){ownershipChanged+=reference[i*4+3]!=candidate[i*4+3];
        coverageLost+=reference[i*4+3]&&!candidate[i*4+3];coverageGained+=!reference[i*4+3]&&candidate[i*4+3];
        if(!geometryComparison)Check(reference[i*4+3]==candidate[i*4+3],"temporal provenance exact");
        const bool difference=memcmp(reference.data()+i*4,candidate.data()+i*4,3)!=0;changed+=difference;
        if(!geometryComparison&&!reference[i*4+3])Check(!difference,"temporal uncovered pixels unchanged");}
    for(const auto& item:{std::pair{"reference.bin",&reference},std::pair{"candidate.bin",&candidate}}){
        std::ofstream stream(folder/item.first,std::ios::binary);stream.write(reinterpret_cast<const char*>(item.second->data()),item.second->size());Check(bool(stream),"temporal recorded output");}
    // Warm both pipelines before interleaving A/B. Shader/clock startup must not
    // be mistaken for a component saving. All resources already exist here.
    const bool measureTiming=recorded.value("measureTiming",true);
    if(measureTiming&&manifest.contains("materialMotion")){
        GpuCost(d,c,[&]{run(false);},32,8);GpuCost(d,c,[&]{run(true);},32,8);
    }
    const UINT timingIterations=manifest.contains("materialMotion")?16:4,timingSamples=manifest.contains("materialMotion")?9:3;
    JSON timing=JSON::array();if(measureTiming)for(bool newer:{false,true,true,false})timing.push_back({{"candidate",newer},{"timing",GpuCost(d,c,[&]{run(newer);},timingIterations,timingSamples)}});
    JSON stages;
    if(measureTiming&&recorded.value("profileStages",false)){
        stages["materialMotion"]=GpuCost(d,c,[&]{run(true,true);},16,9);
        stages["worldWaterResolve"]=GpuCost(d,c,[&]{run(true,false,true);},16,9);
        if(recorded.value("profileDispatches",false))stages["dispatches"]=AFWWorldStageCost(d,c,[&]{run(true,false,true);});
    }
    run(true);Check(candidate==Pixels(d,c,world.Color()->texture.Get()),"temporal capture deterministic");
    if(recorded.value("saveCompositionInputs",false)){
        auto depth=Pixels(d,c,world.Depth()->texture.Get()),confidence=confidenceBytes();
        for(const auto& item:{std::pair{"composition-depth.bin",&depth},std::pair{"composition-confidence.bin",&confidence}}){
            std::ofstream stream(folder/item.first,std::ios::binary);stream.write(reinterpret_cast<const char*>(item.second->data()),item.second->size());Check(bool(stream),"composition inputs");
        }
    }
    if(manifest.contains("materialMotion")){
        auto data=Pixels(d,c,material.Texture());std::ofstream stream(folder/"material-field.bin",std::ios::binary);
        stream.write(reinterpret_cast<const char*>(data.data()),data.size());Check(bool(stream),"material field evidence");
    }
    return {{"passed",true},{"changedPixels",changed},{"depthExact",depthExact},{"ownershipExact",ownershipChanged==0},
        {"confidenceExact",confidenceExact},{"geometryComparison",geometryComparison},{"ownershipChanged",ownershipChanged},{"coverageLost",coverageLost},{"coverageGained",coverageGained},
        {"nativeTargetInputs",0},{"historyFilterAB",filterReplay},{"timing",timing},{"stageTiming",stages},
        {"scope",appearanceReplay?"recorded current and old native source, full world/history/water, before player/UI; no current native target inputs":
            "one consecutive native source pair; current world and water; no player or history hole-fill; captured pauses not live age validation"}};
}
// Saved full-resolution water sources, regenerated with the live world shaders.
// No cross-version water/world image pairing and no native partner input.
static JSON ReplayWaterCurrent(ID3D11Device* d,ID3D11DeviceContext* c,const std::vector<uint8_t>& code,
    const JSON& manifest,const Parameters& parameters,Images inputs,const std::filesystem::path& output){
    namespace fw=afw_finished_world;const UINT W=parameters.width,H=parameters.height,N=W*H;
    auto scatter=Load(manifest.at("world").at(0)),gather=Load(manifest.at("world").at(1)),resolve=Load(manifest.at("edgeResolve"));
    auto oldCode=Load(manifest.at("waterDetail"));
    fw::Programs programs{{scatter.data(),scatter.size()},{gather.data(),gather.size()},{resolve.data(),resolve.size()}};
    programs.cacheUsability=manifest.value("cacheUsability",false);
    fw::World world;Check(world.Prepare(d,programs,W,H),"captured current world prepare");
    afw_finished_water::Detail reference,candidate;
    Check(reference.Prepare(d,oldCode.data(),oldCode.size(),W,H)&&candidate.Prepare(d,code.data(),code.size(),W,H),"captured water variants");
    std::vector<uint32_t> zero(N,0);auto mask=Make(d,W,H,DXGI_FORMAT_R8_UINT,zero.data());
    fw::Parameters p;p.width=p.sourceWidth=W;p.height=p.sourceHeight=H;p.border=UINT(std::ceil(std::min(W,H)*.02f));
    p.nearZ=parameters.nearZ;p.farZ=parameters.farZ;p.transform=parameters.transform;
    std::copy_n(parameters.source,4,p.source);std::copy_n(parameters.target,4,p.target);
    fw::Images real{inputs.depth,inputs.color,mask.view.Get()};
    ReplayWaterFilter filter{&candidate,parameters,inputs};filter.parameters.model=2;
    auto oldParameters=parameters;oldParameters.model=1;
    auto runOld=[&]{Check(world.Execute(p,real),"captured original resolve");
        auto source=inputs;source.warped=world.Color()->srv.Get();source.warpedDepth=world.Depth()->srv.Get();
        Check(reference.Execute(oldParameters,source),"captured original water");};
    auto runNew=[&]{Check(world.Execute(p,real,nullptr,nullptr,ReplayWaterFilter::Apply,&filter),"captured water before resolve");};
    runOld();auto old=Pixels(d,c,reference.Texture()),oldDepth=Pixels(d,c,world.Depth()->texture.Get());
    runNew();auto now=Pixels(d,c,world.Color()->texture.Get());
    Check(oldDepth==Pixels(d,c,world.Depth()->texture.Get()),"saved water depth unchanged");
    UINT changed=0,opaque=0,holes=0;
    for(UINT i=0;i<N;++i){const auto at=i*4;Check(old[at+3]==now[at+3],"saved water provenance unchanged");
        const bool difference=memcmp(old.data()+at,now.data()+at,3)!=0;changed+=difference;
        if(!old[at+3]){Check(!difference,"saved uncovered pixels unchanged");++holes;}else ++opaque;}
    std::ofstream stream(output,std::ios::binary);stream.write(reinterpret_cast<const char*>(now.data()),now.size());stream.close();Check(bool(stream),"saved water output");
    // ABBA queue intervals, no staging/readbacks inside the measured passes.
    JSON timings=JSON::array();for(bool newer:{false,true,true,false}){
        auto cost=GpuCost(d,c,[&]{if(newer)runNew();else runOld();},4,3);
        timings.push_back({{"candidate",newer},{"timing",cost}});}
    runNew();Check(now==Pixels(d,c,world.Color()->texture.Get()),"saved water deterministic");
    return {{"passed",true},{"changedPixels",changed},{"unchangedPixels",N-changed},{"coveredPixels",opaque},{"holesUnchanged",holes},
        {"depthExact",true},{"ownershipExact",true},{"timing",timings},{"scope","current world and water, no history/player/UI; queue elapsed"}};
}
