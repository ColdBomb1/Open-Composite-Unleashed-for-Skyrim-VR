#pragma once
#include "../src/AFWCompactSceneTrial.h"

// Exercise the real native/camera water blend shaders through DepthStream.
// Water color is a controlled input here; its separate producer/coverage tests
// are retained. The independent packed oracle keeps its own temporal image.
inline nlohmann::json WaterHistoryFixture(ID3D11Device* d,ID3D11DeviceContext* c,
    const std::map<std::string,afw_compact_trial::Program>& programs){
    using afw_compact_trial::JSON;
    using afw_compact_trial::Rules;
    using afw_compact_trial::DepthStream;
    using afw_compact_trial::WaterHistory;
    using afw_compact_trial::Scratch;
    using afw_compact_trial::SceneComparison;
    const std::string vh="390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30";
    const std::string ph="f3f81d3a33035d38140c304d17e3db542f72e8f87041abc062edc1ae2e2bfeb6";
    const auto& vp=programs.at(vh);const auto& pp=programs.at(ph);
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    HR(d->CreateVertexShader(vp.original.data(),vp.original.size(),nullptr,&vs),"history VS");
    HR(d->CreatePixelShader(pp.original.data(),pp.original.size(),nullptr,&ps),"history PS");
    const D3D11_INPUT_ELEMENT_DESC elements[]{{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R16G16_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
    Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(elements,2,vp.original.data(),vp.original.size(),&layout),"history layout");
    std::array<afw_input_layout::Element,2> meta{};
    for(unsigned i=0;i<2;++i){strcpy_s(meta[i].semantic,elements[i].SemanticName);meta[i].format=elements[i].Format;meta[i].offset=elements[i].AlignedByteOffset;}
    HR(layout->SetPrivateData(afw_input_layout::Layout,sizeof(meta),meta.data()),"history layout metadata");
    auto buffer=[&](const void* data,UINT size,UINT bind){D3D11_BUFFER_DESC b{};b.ByteWidth=size;b.BindFlags=bind;
        D3D11_SUBRESOURCE_DATA initial{data};Ptr<ID3D11Buffer> out;HR(d->CreateBuffer(&b,&initial,&out),"history buffer");return out;};
    struct Vertex{float x,y,z,w;uint16_t u,v;};
    const Vertex quad[]{{-1,-1,0,1,0,0x3c00},{-1,1,0,1,0,0},{1,1,0,1,0x3c00,0},{1,-1,0,1,0x3c00,0x3c00}};
    const uint16_t indices[]{0,1,2,0,2,3};auto vb=buffer(quad,sizeof(quad),D3D11_BIND_VERTEX_BUFFER),ib=buffer(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"history raster");
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthFunc=D3D11_COMPARISON_ALWAYS;Ptr<ID3D11DepthStencilState> noDepth;
    HR(d->CreateDepthStencilState(&dd,&noDepth),"history depth state");
    JSON cases=JSON::array();unsigned negatives=0;
    for(UINT w:{257u,3647u})for(UINT first:{89u,90u})for(bool linear:{false,true})for(bool moving:{false,true}){
        c->ClearState();const UINT h=17;
        struct Image{::Texture image;Ptr<ID3D11RenderTargetView> rt;};std::map<UINT,Image> images;
        Rules rules;rules.width=2*w;rules.height=h;
        std::vector<afw_native_targets::Slot> slots;
        for(auto [id,format]:std::vector<std::pair<UINT,DXGI_FORMAT>>{{1,DXGI_FORMAT_R11G11B10_FLOAT},{4,DXGI_FORMAT_R8G8B8A8_UNORM},
            {7,DXGI_FORMAT_R16G16_FLOAT},{88,DXGI_FORMAT_R11G11B10_FLOAT},{89,DXGI_FORMAT_R16G16B16A16_FLOAT},{90,DXGI_FORMAT_R16G16B16A16_FLOAT}}){
            auto& im=images[id];im.image=Tex(d,2*w,h,1,nullptr,format);HR(d->CreateRenderTargetView(im.image.texture.Get(),nullptr,&im.rt),"history RTV");
            slots.push_back({afw_native_targets::Kind::Color,id,im.image.texture});rules.keys[{0,id}]=format;
        }
        D3D11_TEXTURE2D_DESC zd{};zd.Width=2*w;zd.Height=h;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;
        zd.Format=DXGI_FORMAT_R24G8_TYPELESS;zd.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL;
        Ptr<ID3D11Texture2D> depth;HR(d->CreateTexture2D(&zd,nullptr,&depth),"history depth");
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        Ptr<ID3D11DepthStencilView> clearDSV,readDSV;HR(d->CreateDepthStencilView(depth.Get(),&dv,&clearDSV),"history clear DSV");
        dv.Flags=D3D11_DSV_READ_ONLY_DEPTH|D3D11_DSV_READ_ONLY_STENCIL;HR(d->CreateDepthStencilView(depth.Get(),&dv,&readDSV),"history read DSV");
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;
        Ptr<ID3D11ShaderResourceView> depthSRV;HR(d->CreateShaderResourceView(depth.Get(),&sv,&depthSRV),"history depth SRV");
        slots.push_back({afw_native_targets::Kind::Depth,0,depth});rules.keys[{1,0}]=zd.Format;
        auto oracle=Tex(d,2*w,h,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT);
        const float initial[]{.5f,.4f,.6f,.5f},zero[4]{},poison[]{.9f,.1f,.8f,1};
        c->ClearRenderTargetView(images[179-first].rt.Get(),initial);c->CopyResource(oracle.texture.Get(),images[179-first].image.texture.Get());
        D3D11_SAMPLER_DESC sd{};sd.Filter=linear?D3D11_FILTER_MIN_MAG_MIP_LINEAR:D3D11_FILTER_MIN_MAG_MIP_POINT;
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=FLT_MAX;
        Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"history sampler");
        Ptr<ID3DBlob> code;HR(D3DCreateBlob(pp.original.size(),&code),"history blob");memcpy(code->GetBufferPointer(),pp.original.data(),pp.original.size());
        auto constants=Defaults(code.Get(),2*w,h);constants.Set("NearFar_Menu_DistanceFactor",F4{1,1000,1,1});
        std::map<ID3D11Buffer*,afw_compact_shader::Bytes> uploads;std::map<UINT,Ptr<ID3D11Buffer>> cbs;
        for(auto& cb:constants.cbs){auto b=buffer(cb.bytes.data(),UINT(cb.bytes.size()),D3D11_BIND_CONSTANT_BUFFER);uploads[b.Get()]=cb.bytes;cbs[cb.slot]=b;}
        auto reader=[&](ID3D11Buffer* b)->const afw_compact_shader::Bytes*{auto i=uploads.find(b);return i==uploads.end()?nullptr:&i->second;};
        JSON state={{"kind","raster"},{"vs",{{"sha256",vh},{"bindings",JSON::array()}}},
            {"ps",{{"sha256",ph},{"bindings",JSON::array()}}}};
        for(UINT i=0;i<5;++i)state["ps"]["bindings"].push_back({{"slot",i},{"type",2}});
        const JSON draw={{"kind",0},{"instances",0},{"count",6},{"start",0},{"base",0},{"firstInstance",0}};
        WaterHistory history;DepthStream stream;stream.EnableProducerPrograms(true);
        const std::array<UINT,3> retained{1,4,7};JSON frames=JSON::array();
        std::array<Ptr<ID3D11Texture2D>,2> savedCompact;
        for(UINT f=0;f<3;++f){
            c->ClearState();const UINT output=f%2?179-first:first,input=179-output;
            if(f)c->ClearRenderTargetView(images[input].rt.Get(),poison); // never fed to the oracle
            Check(stream.Begin(c,rules,slots,400+f,retained,true,nullptr,501+f,nullptr,nullptr,&history),"history stream begin");
            afw_native_resource::Operation z{afw_native_resource::Kind::ClearDepth};float value=.7f;z.view=clearDSV.Get();z.data=&value;z.flags=3;
            stream.Operation(c,rules,slots,z);c->ClearDepthStencilView(clearDSV.Get(),3,value,0);
            const float motion[]{moving?(f==1?.03125f:f==2?-.03125f:0.f):0.f,moving?(f==1?.0625f:f==2?-.0625f:0.f):0.f,0,0};
            for(UINT id:{1u,4u,7u,output}){afw_native_resource::Operation op{afw_native_resource::Kind::ClearColor};op.view=images[id].rt.Get();op.data=id==7?motion:zero;
                stream.Operation(c,rules,slots,op);c->ClearRenderTargetView(images[id].rt.Get(),static_cast<const float*>(op.data));}
            std::vector<uint32_t> source(2*w*h),mask(2*w*h);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<2*w;++x){const auto i=y*2*w+x;
                source[i]=((10u+f+(x>=w))<<6)|((11u<<6)<<11)|((9u<<5)<<22);
                const UINT local=x%w;const bool wet=local>w/4+f&&local<3*w/4&&y>2+f&&y<h-2;
                mask[i]=wet?0xff010000u:0;}
            c->UpdateSubresource(images[88].image.texture.Get(),0,nullptr,source.data(),2*w*4,0);
            c->UpdateSubresource(images[4].image.texture.Get(),0,nullptr,mask.data(),2*w*4,0);
            for(UINT e=0;e<2;++e)c->UpdateSubresource(stream.Get(images[4].image.texture.Get(),e),0,nullptr,mask.data()+e*w,2*w*4,0);
            c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetInputLayout(layout.Get());
            UINT stride=20,offset=0;auto vertex=vb.Get();c->IASetVertexBuffers(0,1,&vertex,&stride,&offset);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);
            c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->RSSetState(raster.Get());
            const D3D11_VIEWPORT viewport{0,0,float(2*w),float(h),0,1};c->RSSetViewports(1,&viewport);c->OMSetDepthStencilState(noDepth.Get(),0);
            ID3D11RenderTargetView* outputs[]{images[1].rt.Get(),images[output].rt.Get()};c->OMSetRenderTargets(2,outputs,readDSV.Get());
            for(auto& [slot,b]:cbs){auto raw=b.Get();c->PSSetConstantBuffers(slot,1,&raw);}
            ID3D11ShaderResourceView* srvs[]{images[88].image.srv.Get(),images[input].image.srv.Get(),images[7].image.srv.Get(),depthSRV.Get(),images[4].image.srv.Get()};c->PSSetShaderResources(0,5,srvs);
            for(UINT i=0;i<5;++i){auto raw=sampler.Get();c->PSSetSamplers(i,1,&raw);}
            auto before=Scratch(d,images[output].image.texture.Get());c->CopyResource(before.Get(),images[output].image.texture.Get());
            stream.Draw(c,rules,slots,programs,state,draw,reader);
            auto report=stream.Report();Check(report["failures"].empty()&&report["fullscreenDraws"]==1,"history connected draw");
            const auto& cached=report["producerPrograms"];
            Check(cached["preparations"]==1&&cached["entries"]==1&&cached["epochs"]==f+1&&
                cached["retainedReuses"]==f,"fullscreen history reuses one prepared program across generations");
            Check(SceneComparison::Compare(c,before.Get(),images[output].image.texture.Get())["changedPixels"]==0,"history native target untouched");
            std::array<ID3D11ShaderResourceView*,5> restored{};c->PSGetShaderResources(0,5,restored.data());
            for(UINT i=0;i<5;++i){Check(restored[i]==srvs[i],"history input bindings restored");if(restored[i])restored[i]->Release();}
            if(f)for(unsigned e=0;e<2;++e)Check(SceneComparison::Compare(c,savedCompact[e].Get(),
                stream.Get(images[input].image.texture.Get(),e))["changedPixels"]==0,"owned history import byte exact under motion");
            // A positive control proves the deliberately wrong native history
            // would visibly change this draw; matching cannot pass by ignoring history.
            Ptr<ID3D11Texture2D> wrongHistoryColor;
            if(f){c->DrawIndexed(6,0,0);wrongHistoryColor=Scratch(d,images[1].image.texture.Get());
                c->CopyResource(wrongHistoryColor.Get(),images[1].image.texture.Get());
                c->ClearRenderTargetView(images[1].rt.Get(),zero);c->ClearRenderTargetView(images[output].rt.Get(),zero);}
            // Keep a separate clean packed history for the native oracle.
            auto raw=oracle.srv.Get();c->PSSetShaderResources(1,1,&raw);c->DrawIndexed(6,0,0);
            if(f)Check(SceneComparison::Compare(c,wrongHistoryColor.Get(),images[1].image.texture.Get())["changedPixels"].get<unsigned>()>w,
                "poisoned native history positive control");
            auto result=stream.FlushPost(c);Check(result["results"].size()==4,"color and history both compared");
            JSON differences=JSON::array();unsigned exact=0;
            for(auto& r:result["results"]){Check(r["available"],"history comparison available");
                auto& comparison=r["comparison"];
                if(comparison["changedPixels"]==0)++exact;
                else differences.push_back({{"eye",r["eye"]},{"output",r["output"]},{"changedPixels",comparison["changedPixels"]},
                    {"format",comparison["format"]},{"maxByteDifference",comparison["maxByteDifference"]},
                    {"linearHDRDifference",comparison["linearHDRDifference"]},{"differenceBounds",comparison["differenceBounds"]}});
                // Spatial reprojection can expose the existing native/compact
                // float-coordinate difference. Record that separate quality
                // result without weakening the byte-exact temporal copy test.
                if(!moving)Check(comparison["changedPixels"]==0,"static history and color match native oracle");
            }
            Check(stream.CommitWaterHistory(),"history commit");auto hd=history.Describe();
            Check(hd["committed"]&&hd["loaded"]&&hd["produced"]&&hd["bootstrap"]==(f==0),"history lifecycle");
            Check(report["waterHistoryImports"]==(f?1:0),"owned history import counted");
            frames.push_back({{"frame",501+f},{"output",output},{"motion",{motion[0],motion[1]}},{"history",hd},{"exactOutputs",exact},{"nativeDifferences",differences},{"historyImportExact",true}});
            c->ClearState();c->CopyResource(oracle.texture.Get(),images[output].image.texture.Get());
            for(unsigned e=0;e<2;++e){auto t=stream.Get(images[output].image.texture.Get(),e);savedCompact[e]=Scratch(d,t);c->CopyResource(savedCompact[e].Get(),t);}
        }
        cases.push_back({{"width",w},{"initialOutput",first},{"linear",linear},{"moving",moving},{"frames",frames},{"passed",true}});
        if(moving)continue;
        // Gaps cannot silently re-bootstrap from the still-available native image.
        c->ClearState();Check(stream.Begin(c,rules,slots,500,retained,true,nullptr,505,nullptr,nullptr,&history),"gap begins invalid history");
        Check(!history.Bootstrap()&&!history.Describe()["ready"].get<bool>()&&!stream.CommitWaterHistory(),"gap cannot commit or bootstrap");++negatives;
        const std::array<Ptr<ID3D11Texture2D>,2> pair{images[89].image.texture,images[90].image.texture};
        auto a=Tex(d,w,h,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT),b=Tex(d,w,h,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT);
        const std::array<Ptr<ID3D11Texture2D>,2> eyes{a.texture,b.texture};
        auto outA=Tex(d,w,h,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT),outB=Tex(d,w,h,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT);
        const std::array<Ptr<ID3D11Texture2D>,2> outputEyes{outA.texture,outB.texture};
        auto begin=[&]{history.Reset();Check(history.Begin(10,w,h,pair),"unit history begin");};
        auto cleared=[&]{begin();Check(history.Clear(images[90].rt.Get(),zero),"unit clear");};
        auto loaded=[&]{cleared();Check(history.Load(c,images[89].image.srv.Get(),eyes),"unit load");};
        begin();Check(!history.Load(c,images[89].image.srv.Get(),eyes),"missing clear rejected");++negatives;
        begin();Check(!history.Clear(images[90].rt.Get(),poison),"nonzero clear rejected");++negatives;
        begin();Check(!history.Clear(images[1].rt.Get(),zero),"unregistered clear rejected");++negatives;
        cleared();Check(!history.Clear(images[90].rt.Get(),zero),"double clear rejected");++negatives;
        cleared();Check(!history.Load(c,images[90].image.srv.Get(),eyes),"read/write alias rejected");++negatives;
        cleared();Check(!history.Load(c,images[89].image.srv.Get(),{a.texture,a.texture}),"same eye images rejected");++negatives;
        cleared();Check(!history.Load(c,images[89].image.srv.Get(),{a.texture,{}}),"missing eye rejected");++negatives;
        loaded();Check(!history.Load(c,images[89].image.srv.Get(),eyes),"repeated import rejected");++negatives;
        loaded();Check(!history.Commit(eyes,true),"import cannot commit without producer");++negatives;
        loaded();Check(!history.Produced(images[89].image.texture.Get()),"wrong producer rejected");++negatives;
        loaded();Check(history.Produced(images[90].image.texture.Get())&&!history.Commit(eyes,true),"import cannot masquerade as output");++negatives;
        loaded();Check(history.Produced(images[90].image.texture.Get()),"unit produced");Check(!history.Commit(eyes,false),"invalid frame rejected");++negatives;
        loaded();Check(history.Produced(images[90].image.texture.Get())&&history.Commit(outputEyes,true),"unit commit");
        Check(history.Begin(11,w,h,pair)&&!history.Clear(images[90].rt.Get(),zero),"previous history cannot be cleared");++negatives;
        loaded();Check(history.Produced(images[90].image.texture.Get())&&history.Commit(outputEyes,true),"unit commit again");
        Check(history.Begin(11,w,h,pair)&&history.Clear(images[89].rt.Get(),zero),"unit next frame");
        Check(!history.Load(c,images[90].image.srv.Get(),outputEyes),"snapshot cannot overwrite itself");++negatives;
        begin();Check(!history.Begin(11,w,h,{pair[0],pair[0]}),"native pair alias rejected");++negatives;
        begin();Check(!history.Begin(11,w+1,h,pair),"resize needs matching allocations");++negatives;
        // Resource operations use the same production rejection path as a capture.
        for(auto kind:{afw_native_resource::Kind::Update,afw_native_resource::Kind::Copy,afw_native_resource::Kind::DiscardResource,
            afw_native_resource::Kind::Map,afw_native_resource::Kind::CommandList}){
            history.Reset();Check(stream.Begin(c,rules,slots,600,retained,true,nullptr,100,nullptr,nullptr,&history),"write test begin");
            afw_native_resource::Operation op{kind};op.destination=pair[0].Get();op.map=D3D11_MAP_WRITE;
            stream.Operation(c,rules,slots,op);Check(history.Describe()["failed"]&&!stream.CommitWaterHistory(),"external write invalidates history");++negatives;
        }
        // Independent blend uses MRT1's state; MRT0's RGB mask must not leak.
        D3D11_BLEND_DESC bd{};bd.IndependentBlendEnable=TRUE;bd.RenderTarget[0].RenderTargetWriteMask=7;bd.RenderTarget[1].RenderTargetWriteMask=15;
        Ptr<ID3D11BlendState> blend;HR(d->CreateBlendState(&bd,&blend),"history blend state");c->OMSetBlendState(blend.Get(),nullptr,~0u);
        Check(WaterHistory::OutputContract(c,images[90].rt.Get())["valid"],"independent history RGBA overwrite");
        bd.RenderTarget[1].RenderTargetWriteMask=7;blend.Reset();HR(d->CreateBlendState(&bd,&blend),"missing alpha state");c->OMSetBlendState(blend.Get(),nullptr,~0u);
        Check(!WaterHistory::OutputContract(c,images[90].rt.Get())["valid"].get<bool>(),"missing alpha rejected");++negatives;
        c->OMSetBlendState(nullptr,nullptr,1);Check(!WaterHistory::OutputContract(c,images[90].rt.Get())["valid"].get<bool>(),"partial sample mask rejected");++negatives;
        c->ClearState();
    }
    return {{"passed",true},{"cases",cases},{"negativeCases",negatives},{"nativeHistoryPoisoned",true},
        {"independentPackedOracle",true},{"nativePoisonPositiveControl",true},{"nonzeroMotion",true},{"nativeTargetsUnchanged",true},{"bindingsRestored",true},{"scope","byte-exact water temporal routing and static native equality; motion native differences measured separately"}};
}
