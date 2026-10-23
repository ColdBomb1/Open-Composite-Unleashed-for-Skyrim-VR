#pragma once
// Small GPU regressions for the live quality adapter, not captured-scene replay.
static UINT EdgeCompositionCases(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& manifest){
    constexpr UINT W=97,H=53,N=W*H;
    const auto base=afw_direct::VerifiedFile(manifest.at("background")),guided=afw_direct::VerifiedFile(manifest.at("edgeBackground"));
    const auto composition=afw_direct::VerifiedFile(manifest.at("edgeCompose"));
    const auto resolveCode=afw_direct::VerifiedFile(manifest.at("edgeResolve"));
    afw_finished_player::Background background;
    Check(background.Prepare(d,{base.data(),base.size()},W,H,{guided.data(),guided.size()}),"guided background");
    Ptr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(composition.data(),composition.size(),nullptr,&shader),"edge compose");
    Ptr<ID3D11ComputeShader> resolve;HR(d->CreateComputeShader(resolveCode.data(),resolveCode.size(),nullptr,&resolve),"edge confidence producer");
    D3D11_BUFFER_DESC rbd{};rbd.ByteWidth=sizeof(afw_finished_world::Parameters);rbd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    afw_finished_world::Parameters params;params.width=W;params.height=H;D3D11_SUBRESOURCE_DATA rdata{&params};
    Ptr<ID3D11Buffer> rcb;HR(d->CreateBuffer(&rbd,&rdata,&rcb),"edge confidence constants");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(afw_finished_player::Crop);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"edge crop");
    UINT cases=0;
    for(UINT mode=0;mode<4;++mode)for(UINT side=0;side<2;++side)for(UINT hand=0;hand<2;++hand){
        std::vector<UINT> world(N),now(N),old(N),player(N,0xffb020e0u),ui(W*2*H,0xff000000u);
        std::vector<float> depth(N,.5f),prior(N,mode==3?.8f:.5f),pd(N,1.f);
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){
            const UINT p=y*W+x,q=side?W-1-x:x;
            const UINT alpha=q<16?0:q>=32?255:3+(q-16)*252/16;
            const UINT rgb=q<16?32:q<32?128-(q-16)*96/16:32;
            // Mode 0 current only; 1 history only; 2 reliable consistent
            // history; 3 unreliable current with a different historical depth.
            now[p]=mode==1?0:(alpha<<24);
            old[p]=mode==1?(alpha<<24):mode>=2?(q<16?0:0xff000000u):0;
            world[p]=q<16?0:((mode==1?128u:255u)<<24)|rgb|(rgb<<8)|(rgb<<16);
            if(hand&&q>=14&&q<23&&y>=12&&y<21)pd[p]=.2f;
            if(q>=14&&q<23&&y>=30&&y<39)ui[y*2*W+W+x]=0x0000ff00u;
        }
        std::array<Ptr<ID3D11Texture2D>,8> t{
            Plane(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,world.data()),
            Plane(d,W,H,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE,depth.data()),
            Plane(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,player.data()),
            Plane(d,W,H,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE,pd.data()),
            Plane(d,2*W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,ui.data()),
            Plane(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,now.data()),
            Plane(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,old.data()),
            Plane(d,W,H,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE,prior.data())};
        std::array<Ptr<ID3D11ShaderResourceView>,8> v;for(UINT i=0;i<8;++i)HR(d->CreateShaderResourceView(t[i].Get(),nullptr,&v[i]),"edge source view");
        auto color=Plane(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_UNORDERED_ACCESS),z=Plane(d,W,H,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_UNORDERED_ACCESS);
        Ptr<ID3D11UnorderedAccessView> cu,zu;HR(d->CreateUnorderedAccessView(color.Get(),nullptr,&cu),"edge result");HR(d->CreateUnorderedAccessView(z.Get(),nullptr,&zu),"edge result depth");
        auto confidence=Plane(d,W,H,DXGI_FORMAT_R8_UNORM,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS);
        Ptr<ID3D11UnorderedAccessView> confidenceU;Ptr<ID3D11ShaderResourceView> confidenceV;
        HR(d->CreateUnorderedAccessView(confidence.Get(),nullptr,&confidenceU),"confidence output");HR(d->CreateShaderResourceView(confidence.Get(),nullptr,&confidenceV),"confidence view");
        c->ClearState();ID3D11ShaderResourceView* resolveInputs[]{v[5].Get(),v[1].Get(),v[6].Get(),v[7].Get()};
        ID3D11UnorderedAccessView* resolveOutputs[]{cu.Get(),zu.Get(),confidenceU.Get()};
        c->CSSetShaderResources(6,4,resolveInputs);c->CSSetUnorderedAccessViews(2,3,resolveOutputs,nullptr);c->CSSetConstantBuffers(0,1,rcb.GetAddressOf());
        c->CSSetShader(resolve.Get(),nullptr,0);c->Dispatch((W+7)/8,(H+7)/8,1);c->ClearState();
        afw_finished_world::EdgeEvidence edge{confidenceV.Get()};
        c->ClearState();background.Execute(c,v[0].Get(),v[1].Get(),&edge);c->ClearState();background.Bind(c);
        ID3D11ShaderResourceView* inputs[]{v[0].Get(),v[1].Get(),v[2].Get(),v[3].Get(),v[4].Get()};c->CSSetShaderResources(0,5,inputs);
        auto* support=edge.confidence;c->CSSetShaderResources(12,1,&support);
        afw_finished_player::Crop crop{0,0,W,H,W,1,hand,1};c->UpdateSubresource(cb.Get(),0,nullptr,&crop,0,0);c->CSSetConstantBuffers(0,1,cb.GetAddressOf());
        ID3D11UnorderedAccessView* outputs[]{cu.Get(),zu.Get()};c->CSSetUnorderedAccessViews(0,2,outputs,nullptr);c->CSSetShader(shader.Get(),nullptr,0);c->Dispatch((W+7)/8,(H+7)/8,1);c->ClearState();
        const auto result=Pixels(d,c,color.Get()),actualDepth=Pixels(d,c,z.Get());
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){
            const UINT p=y*W+x,q=side?W-1-x:x;float expectedDepth=pd[p]<1?pd[p]:depth[p];UINT bits;memcpy(&bits,&expectedDepth,4);
            Check(actualDepth[p]==bits,"edge color continuity never alters geometry depth");
            if(hand&&q>=14&&q<23&&y>=30&&y<39){Check(result[p]==0x0000ff00u,"current physical-eye UI owns edge");continue;}
            if(pd[p]<1){Check(result[p]==player[p],"edge feather never fades hands");continue;}
            if(q>=32){Check(result[p]==(world[p]|(hand?0xff000000u:0u)),"reliable interior unchanged");continue;}
            if(mode!=2&&q<=16)Check((result[p]&255)==32,"source edge glow excluded from background and coverage boundary");
            if(mode==2&&q>=16)Check(result[p]==world[p],"reliable depth-consistent history prevents needless feather");
            if(!hand&&q>=16)Check((result[p]>>24)==(world[p]>>24),"current/history provenance retained");
        }
        if(mode!=2)for(UINT q=14;q<32;++q){
            const UINT x=side?W-1-q:q,next=side?W-2-q:q+1;
            Check(std::abs(int(result[5*W+x]&255)-int(result[5*W+next]&255))<=8,"smooth observed-to-estimated boundary on either side");}
        ++cases;
    }
    return cases;
}

static UINT PackedUICases(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& manifest){
    constexpr UINT W=97,H=53,A=2*W;const UINT sentinel=0x7135a9cdu;
    std::vector<UINT> scene(W*H),ui(A*H),initial(A*H,sentinel);
    for(UINT i=0;i<scene.size();++i)scene[i]=i*2654435761u;
    for(UINT i=0;i<ui.size();++i)ui[i]=i*2246822519u;
    auto st=Plane(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,scene.data());
    auto ut=Plane(d,A,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,ui.data());
    auto expected=Plane(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_UNORDERED_ACCESS);
    auto packed=Plane(d,A,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_UNORDERED_ACCESS);
    Ptr<ID3D11ShaderResourceView> sv,uv;HR(d->CreateShaderResourceView(st.Get(),nullptr,&sv),"packed scene");HR(d->CreateShaderResourceView(ut.Get(),nullptr,&uv),"packed UI");
    Ptr<ID3D11UnorderedAccessView> ev,pv;HR(d->CreateUnorderedAccessView(expected.Get(),nullptr,&ev),"reference UI output");HR(d->CreateUnorderedAccessView(packed.Get(),nullptr,&pv),"packed UI output");
    Ptr<ID3D11ComputeShader> reference,candidate;const auto a=afw_direct::VerifiedFile(manifest.at("uiCompose")),b=afw_direct::VerifiedFile(manifest.at("uiComposePacked"));
    HR(d->CreateComputeShader(a.data(),a.size(),nullptr,&reference),"reference UI shader");HR(d->CreateComputeShader(b.data(),b.size(),nullptr,&candidate),"packed UI shader");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"packed UI constants");
    UINT cases=0;
    for(UINT sourceEye=0;sourceEye<2;++sourceEye)for(UINT targetEye=0;targetEye<2;++targetEye){
        c->ClearState();c->UpdateSubresource(packed.Get(),0,nullptr,initial.data(),A*4,0);
        const UINT params[]{sourceEye*W,targetEye*W,W,H};c->UpdateSubresource(cb.Get(),0,nullptr,params,0,0);
        ID3D11ShaderResourceView* inputs[]{sv.Get(),uv.Get()};c->CSSetShaderResources(0,2,inputs);c->CSSetConstantBuffers(0,1,cb.GetAddressOf());
        c->CSSetUnorderedAccessViews(0,1,ev.GetAddressOf(),nullptr);c->CSSetShader(reference.Get(),nullptr,0);c->Dispatch((W+7)/8,(H+7)/8,1);
        c->CSSetUnorderedAccessViews(0,1,pv.GetAddressOf(),nullptr);c->CSSetShader(candidate.Get(),nullptr,0);c->Dispatch((W+7)/8,(H+7)/8,1);c->ClearState();
        const auto old=Pixels(d,c,expected.Get()),now=Pixels(d,c,packed.Get());
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){
            Check(now[y*A+targetEye*W+x]==old[y*W+x],"packed UI exactly matches independent old shader");
            Check(now[y*A+(1-targetEye)*W+x]==sentinel,"packed UI leaves real-eye half untouched");}
        ++cases;
    }
    return cases;
}

static UINT CompactSourceCases(ID3D11Device* d,ID3D11DeviceContext* c){
    constexpr UINT W=41,H=29,A=W*2;
    std::vector<UINT> color(A*H),depth(A*H),motion(A*H),ui(A*H),zero(A*H);
    for(UINT y=0;y<H;++y)for(UINT x=0;x<A;++x){const auto p=y*A+x;
        color[p]=0xff000000u+p;depth[p]=0x00500000u+p;motion[p]=0x24002400u+p;ui[p]=0x80000000u+p;}
    auto image=Plane(d,A,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,color.data());
    auto dz=Plane(d,A,H,DXGI_FORMAT_R24G8_TYPELESS,D3D11_BIND_SHADER_RESOURCE,depth.data());
    auto mv=Plane(d,A,H,DXGI_FORMAT_R16G16_FLOAT,D3D11_BIND_SHADER_RESOURCE,motion.data());
    auto overlay=Plane(d,A,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,ui.data());
    UINT cases=0;
    for(UINT eye=0;eye<2;++eye){
        c->ClearState();c->UpdateSubresource(image.Get(),0,nullptr,color.data(),A*4,0);c->UpdateSubresource(overlay.Get(),0,nullptr,ui.data(),A*4,0);
        afw_compact_trial::FinishedFrameOutput output;Check(output.Begin(c,20+eye,1,eye,W,H,{},false,true),"compact source begin");
        Check(output.NativeWorld(c,image.Get())&&output.NativeUI(c,overlay.Get()),"compact source boundaries");
        c->UpdateSubresource(image.Get(),0,nullptr,zero.data(),A*4,0);c->UpdateSubresource(overlay.Get(),0,nullptr,zero.data(),A*4,0);
        Check(output.NativeSeal(c,image.Get(),dz.Get(),mv.Get()),"compact source sealed");
        Check(!output.View(1,20+eye,1),"unused composite cannot be exposed");
        const auto r=output.Report();Check(r.at("storageOwnedBytes")==uint64_t(W)*H*16&&r.at("snapshotBytes")==uint64_t(W)*H*16,"four immutable planes only");
        for(UINT index:{0u,2u,3u,4u}){
            auto* view=output.View(index,20+eye,1);Check(view!=nullptr,"required source retained");Ptr<ID3D11Resource> resource;view->GetResource(&resource);Ptr<ID3D11Texture2D> t;HR(resource.As(&t),"compact texture");
            const auto pixels=Pixels(d,c,t.Get());const auto& data=index==0?color:index==2?depth:index==3?motion:ui;const UINT e=index==4?1-eye:eye;
            for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x)Check(pixels[y*W+x]==data[y*A+e*W+x],"compact sources frozen with correct eye");
        }
        Check(!output.View(0,21+eye,1)&&!output.View(0,20+eye,2),"compact source lifetime guarded");++cases;
    }
    return cases;
}

static UINT EdgeResolveCases(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& manifest){
    constexpr UINT N=40;
    std::array<uint32_t,N> now{},old{};std::array<float,N> depth{},prior{};
    for(UINT i=0;i<N;++i){now[i]=0x400000ffu;old[i]=((3+i*6)<<24)|0x00ff0000u;depth[i]=prior[i]=.5f;}
    old[0]=0;old[1]=0x03ff0000u;
    now[34]=0xff0000ffu;old[34]=0xffff0000u; // Interior current surface owns color.
    prior[35]=.7f;old[35]=0xffff0000u; // No blend across depth discontinuity.
    now[36]=0;old[36]=0xffff0000u;now[37]=old[37]=0;
    now[38]=0x030000ffu;old[38]=0x03ff0000u;
    now[39]=0x010000ffu;old[39]=0x01ff0000u;
    std::array<Ptr<ID3D11Texture2D>,4> inputs{
        Plane(d,N,1,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,now.data()),
        Plane(d,N,1,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE,depth.data()),
        Plane(d,N,1,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,old.data()),
        Plane(d,N,1,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE,prior.data())};
    std::array<Ptr<ID3D11ShaderResourceView>,4> views;std::array<ID3D11ShaderResourceView*,4> raw{};
    for(UINT i=0;i<4;++i){HR(d->CreateShaderResourceView(inputs[i].Get(),nullptr,&views[i]),"edge input");raw[i]=views[i].Get();}
    auto color=Plane(d,N,1,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_UNORDERED_ACCESS),z=Plane(d,N,1,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_UNORDERED_ACCESS);
    Ptr<ID3D11UnorderedAccessView> colorU,zU;HR(d->CreateUnorderedAccessView(color.Get(),nullptr,&colorU),"edge color");HR(d->CreateUnorderedAccessView(z.Get(),nullptr,&zU),"edge depth");
    const auto bytes=afw_direct::VerifiedFile(manifest.at("world").at(2));Ptr<ID3D11ComputeShader> shader;
    HR(d->CreateComputeShader(bytes.data(),bytes.size(),nullptr,&shader),"edge resolve");
    afw_finished_world::Parameters p;p.width=N;p.height=1;D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(p);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{&p};Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&initial,&cb),"edge parameters");
    c->ClearState();c->CSSetShader(shader.Get(),nullptr,0);c->CSSetConstantBuffers(0,1,cb.GetAddressOf());c->CSSetShaderResources(6,4,raw.data());
    ID3D11UnorderedAccessView* outputs[]{colorU.Get(),zU.Get()};c->CSSetUnorderedAccessViews(2,2,outputs,nullptr);c->Dispatch((N+7)/8,1,1);c->ClearState();
    auto result=Pixels(d,c,color.Get());
    auto confidence=[](uint32_t pixel){return std::clamp((float(pixel>>24)/255-.01f)/.99f,0.f,1.f);};
    for(UINT i=0;i<N;++i){
        if(!(now[i]>>24)){Check(result[i]==((old[i]>>24)?0x80ff0000u:0u),"explicit history/hole coverage");continue;}
        float weight=0;if((old[i]>>24)&&depth[i]==prior[i]){
            const float a=confidence(now[i]),b=(1-a)*confidence(old[i]);if(a+b>.0001f)weight=b/(a+b);}
        Check(std::abs(int(result[i]&255)-int(std::lround(255*(1-weight))))<=1&&
            std::abs(int((result[i]>>16)&255)-int(std::lround(255*weight)))<=1&&result[i]>>24==255,"normalized two-source border color");
    }
    Check(((result[1]>>16)&255)<3,"historical boundary meets current continuously");
    for(UINT i=2;i<34;++i)Check(((result[i]>>16)&255)>=((result[i-1]>>16)&255),"historical edge fade monotonic");
    return N;
}

static UINT WaterAdapterCases(ID3D11Device* d,ID3D11DeviceContext* c){
    constexpr UINT W=41,H=29,A=W*2;
    Includes includes;auto code=Compile(includes,"cbuffer PerMaterial:register(b3){float4 FogParam;float4 FogNearColor;};float4 main():SV_Target{return FogParam+FogNearColor;}",-1,{},"ps_5_0");
    const auto b=Bytes(code.Get());afw_compact_shader::Bytes bytes(b.begin(),b.end());
    Ptr<ID3D11PixelShader> ps;HR(d->CreatePixelShader(b.data(),b.size(),nullptr,&ps),"water material fixture");afw_direct_post::NotePixel(ps.Get(),b.data(),b.size());
    std::vector<uint32_t> depth(A*H),mask(A*H);
    for(UINT y=0;y<H;++y)for(UINT x=0;x<A;++x){depth[y*A+x]=x<W?0x00700000:0x00800000;mask[y*A+x]=x<W?0x00010000:0x00020000;}
    auto opaque=Plane(d,A,H,DXGI_FORMAT_R24G8_TYPELESS,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL,depth.data());
    auto coverage=Plane(d,A,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,mask.data());
    auto scratch=Plane(d,A,H,DXGI_FORMAT_R24G8_TYPELESS,D3D11_BIND_SHADER_RESOURCE);
    Ptr<ID3D11ShaderResourceView> opaqueView,maskView;D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;v.Texture2D.MipLevels=1;
    HR(d->CreateShaderResourceView(opaque.Get(),&v,&opaqueView),"opaque view");HR(d->CreateShaderResourceView(coverage.Get(),nullptr,&maskView),"mask view");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=64;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"water constants");
    std::array<float,16> values{0,0,150,160,0,0,0,2.8f};
    afw_direct::Constants constants;auto upload=[&](){afw_native_resource::Operation op{};op.kind=afw_native_resource::Kind::Update;op.destination=cb.Get();op.data=values.data();
        constants.Observe(op);c->UpdateSubresource(cb.Get(),0,nullptr,values.data(),0,0);};
    afw_direct::LiveWater water;water.MaterialProgram(bytes);Check(water.Prepare(d,W,H,scratch.Get()),"prepare water adapter");
    UINT cases=0;
    auto bind=[&](){c->ClearState();c->PSSetShader(ps.Get(),nullptr,0);c->PSSetShaderResources(7,1,opaqueView.GetAddressOf());
        c->PSSetShaderResources(4,1,maskView.GetAddressOf());c->PSSetConstantBuffers(3,1,cb.GetAddressOf());upload();};
    for(UINT eye=0;eye<2;++eye){bind();c->UpdateSubresource(opaque.Get(),0,nullptr,depth.data(),A*4,0);c->UpdateSubresource(coverage.Get(),0,nullptr,mask.data(),A*4,0);
        water.Begin(10,eye,1);water.MaterialDraw(c,constants);water.MaterialDraw(c,constants);water.Blend(c);
        std::vector<uint32_t> erased(A*H);c->UpdateSubresource(opaque.Get(),0,nullptr,erased.data(),A*4,0);c->UpdateSubresource(coverage.Get(),0,nullptr,erased.data(),A*4,0);
        const auto* s=water.Seal();Check(s&&s->Optics()==std::array<float,3>{150,160,2.8f},"live water optical uploads");
        for(UINT plane=0;plane<2;++plane){Ptr<ID3D11Resource> r;s->View(plane,10,1,eye)->GetResource(&r);Ptr<ID3D11Texture2D> t;HR(r.As(&t),"copied water plane");
            auto pixels=Pixels(d,c,t.Get());Check(std::all_of(pixels.begin(),pixels.end(),[&](uint32_t p){return p==(plane?(eye?0x00020000u:0x00010000u):(eye?0x00800000u:0x00700000u));}),"correct physical eye water copy");}
        Check(!s->View(0,11,1,eye)&&!s->View(1,10,2,eye)&&!s->View(0,10,1,1-eye),"water lifetime guards");++cases;
    }
    bind();water.Begin(11,0,1);water.MaterialDraw(c,constants);Check(!water.Seal(),"missing blend rejected");++cases;
    bind();water.Begin(12,0,1);water.MaterialDraw(c,constants);values[3]=170;upload();water.MaterialDraw(c,constants);water.Blend(c);
    {const auto* s=water.Seal();Check(s&&!s->OpticsReady(),"mixed optics disable optical fallback but preserve temporal coverage");}++cases;values[3]=160;
    bind();water.Begin(13,0,1);water.MaterialDraw(c,constants);afw_native_resource::Operation change{};change.kind=afw_native_resource::Kind::Copy;change.destination=opaque.Get();water.Resource(change);
    water.Blend(c);Check(!water.Seal(),"opaque rewrite between water draws rejected");++cases;
    bind();water.Begin(14,0,1);water.MaterialDraw(c,constants);water.Blend(c);water.Resource(change);Check(water.Seal()!=nullptr,"native reuse after snapshot allowed");++cases;
    bind();water.Begin(15,0,1);afw_direct::Constants missing;water.MaterialDraw(c,missing);water.Blend(c);
    {const auto* s=water.Seal();Check(s&&!s->OpticsReady(),"missing optical uploads cannot authorize optical fallback");}++cases;
    bind();water.Begin(16,0,1);water.MaterialDraw(c,constants);water.Blend(c);water.MaterialDraw(c,constants);Check(!water.Seal(),"material after boundary rejected");++cases;
    bind();water.Begin(17,0,1);water.MaterialDraw(c,constants);c->PSSetShaderResources(4,1,opaqueView.GetAddressOf());water.Blend(c);Check(!water.Seal(),"wrong mask format rejected");++cases;
    // A new real-eye mask must not overwrite the preceding eye's retained mask.
    bind();c->UpdateSubresource(coverage.Get(),0,nullptr,mask.data(),A*4,0);water.Begin(20,0,2);water.MaterialDraw(c,constants);water.Blend(c);
    auto* sealed=water.Seal();Check(sealed!=nullptr,"coverage bank first source");Ptr<ID3D11ShaderResourceView> previous=sealed->View(1,20,2,0);
    Ptr<ID3D11Resource> resource;previous->GetResource(&resource);Ptr<ID3D11Texture2D> retained;HR(resource.As(&retained),"retained coverage");
    auto before=Pixels(d,c,retained.Get());water.Begin(21,1,2);water.MaterialDraw(c,constants);water.Blend(c);
    Check(water.Seal()!=nullptr&&before==Pixels(d,c,retained.Get()),"previous physical-eye coverage survives next capture");++cases;
    c->ClearState();return cases;
}
