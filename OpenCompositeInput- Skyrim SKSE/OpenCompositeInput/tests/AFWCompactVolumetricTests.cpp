#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactSceneTrial.h"
using afw_compact_trial::JSON;
using afw_compact_trial::Program;
using afw_compact_trial::Rules;
using afw_compact_trial::DepthStream;
using afw_compact_trial::Binary;
using afw_compact_trial::Parse;
using ByteVector=afw_compact_trial::Bytes;
using afw_compact_trial::Scratch;
using afw_compact_trial::SceneComparison;

static std::vector<double> Pixels(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* texture){
    D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);Check(td.Format==DXGI_FORMAT_R16_FLOAT,"half image");
    td.BindFlags=td.MiscFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"staging");c->CopyResource(staging.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"map");
    std::vector<double> out(td.Width*td.Height);
    for(UINT y=0;y<td.Height;++y){auto row=reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(mapped.pData)+y*mapped.RowPitch);
        for(UINT x=0;x<td.Width;++x)out[y*td.Width+x]=SceneComparison::UnsignedFloat(row[x]&0x7fff,10)*(row[x]&0x8000?-1:1);}
    c->Unmap(staging.Get(),0);return out;
}
int main(int argc,char** argv)try{
    Check(argc==4||argc==5,"hardware|warp manifest report [eye-mask]");
    const afw_compact_work::Eyes selected(argc==5?std::stoul(argv[4]):3);Check(selected.Valid(),"valid eye mask");const bool warp=std::string(argv[1])=="warp";
    auto job=JSON::parse(Read(argv[2]));std::map<std::string,Program> programs;
    std::map<std::string,std::string> hashes;Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"queries");
    const std::string vertexHash="390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30";
    for(const auto& row:job["programs"]){
        const std::string hash=row["original"]["sha256"],role=row.value("connectedRaster",row.value("connectedCompute",std::string()));
        if(hash!=vertexHash&&role!="volumetric_apply"&&role!="volumetric_blur_h"&&role!="volumetric_blur_v"&&role!="volumetric_composite")continue;
        Program p;p.original=Binary(row["original"]);p.connectedRaster=row.value("connectedRaster",std::string());
        p.connectedCompute=row.value("connectedCompute",std::string());p.probeRasterPhase=row.value("probeRasterPhase",false);
        afw_compact_shader::Key key;key.nativeCode=Parse(hash);key.sourceTree=Parse(job["sourceTree"]);key.compiler=Parse(job["compiler"]);
        key.recipe=Parse(row["recipe"]);key.stage=afw_compact_shader::Stage(row["stage"].get<UINT>());
        for(unsigned e=0;e<2;++e)p.cameras[e]={key,e,Binary(row["cameras"][e])};programs[hash]=p;hashes[role]=hash;
    }
    Check(programs.size()==5,"all volumetric programs");
    Ptr<ID3D11VertexShader> vs;auto& vp=programs.at(vertexHash);HR(d->CreateVertexShader(vp.original.data(),vp.original.size(),nullptr,&vs),"VS");
    auto& ap=programs.at(hashes.at("volumetric_apply"));Ptr<ID3D11PixelShader> ps;HR(d->CreatePixelShader(ap.original.data(),ap.original.size(),nullptr,&ps),"PS");
    auto& cp=programs.at(hashes.at("volumetric_composite"));Ptr<ID3D11PixelShader> composite;HR(d->CreatePixelShader(cp.original.data(),cp.original.size(),nullptr,&composite),"composite PS");
    std::map<std::string,Ptr<ID3D11ComputeShader>> compute;
    for(const char* name:{"volumetric_blur_h","volumetric_blur_v"}){auto& p=programs.at(hashes.at(name));HR(d->CreateComputeShader(p.original.data(),p.original.size(),nullptr,&compute[name]),"CS");}
    JSON cases=JSON::array(),historyCases=JSON::array(),nativeCases=JSON::array(),nativeHistoryCases=JSON::array();unsigned negatives=0,historyNegatives=0;
    for(bool native:{false,true})for(UINT w:{49u,3647u})for(float temporal:{0.f,.65f})for(unsigned swap:{0u,1u}){
        const UINT h=257;Rules rules;rules.eyes=selected;rules.width=w*2;rules.height=h;
        struct Image {Texture t;Ptr<ID3D11RenderTargetView> rtv;};std::map<UINT,Image> images;std::vector<afw_native_targets::Slot> slots;
        for(UINT id:{1u,7u,43u,44u,45u}){
            auto format=id==1?DXGI_FORMAT_R11G11B10_FLOAT:id==7?DXGI_FORMAT_R16G16_FLOAT:DXGI_FORMAT_R16_FLOAT;
            auto& i=images[id];i.t=Tex(d.Get(),w*2,h,1,nullptr,format);HR(d->CreateRenderTargetView(i.t.texture.Get(),nullptr,&i.rtv),"RTV");
            rules.keys[{0,id}]=format;slots.push_back({afw_native_targets::Kind::Color,id,i.t.texture});
        }
        struct Depth {Ptr<ID3D11Texture2D> t;Ptr<ID3D11DepthStencilView> dsv;Ptr<ID3D11ShaderResourceView> srv;};std::array<Depth,2> depths;
        for(UINT id=0;id<2;++id){D3D11_TEXTURE2D_DESC td{};td.Width=2*w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
            td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
            auto& z=depths[id];HR(d->CreateTexture2D(&td,nullptr,&z.t),"depth");
            D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
            HR(d->CreateDepthStencilView(z.t.Get(),&vd,&z.dsv),"DSV");D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MipLevels=1;
            HR(d->CreateShaderResourceView(z.t.Get(),&sd,&z.srv),"depth SRV");rules.keys[{1,id}]=td.Format;slots.push_back({afw_native_targets::Kind::Depth,id,z.t});
        }
        DepthStream stream;afw_compact_trial::VolumetricHistory historyOwner;
        const std::array<UINT,2> retained{1,7};const uint64_t generation=(cases.size()+nativeCases.size())*4+1;
        Check(stream.Begin(c.Get(),rules,slots,generation,retained,true,&historyOwner,100),"begin");
        if(native)stream.EnableNativeVolumetricSampling();
        float z=.7f;afw_native_resource::Operation dz{afw_native_resource::Kind::ClearDepth};dz.view=depths[0].dsv.Get();dz.data=&z;dz.flags=3;
        stream.Operation(c.Get(),rules,slots,dz);for(auto& dep:depths)c->ClearDepthStencilView(dep.dsv.Get(),3,z,0);
        for(auto& [id,i]:images){float color[]{id==7?0.f:.2f,0,0,1};
            if(id==1||id==7){afw_native_resource::Operation op{afw_native_resource::Kind::ClearColor};op.view=i.rtv.Get();op.data=color;stream.Operation(c.Get(),rules,slots,op);}
            c->ClearRenderTargetView(i.rtv.Get(),color);}
        std::map<ID3D11Buffer*,ByteVector> uploads;std::vector<Ptr<ID3D11Buffer>> buffers;
        auto buffer=[&](const void* bytes,UINT size,UINT bind){D3D11_BUFFER_DESC bd{};bd.ByteWidth=size;bd.BindFlags=bind;D3D11_SUBRESOURCE_DATA data{bytes};
            Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&data,&b),"buffer");buffers.push_back(b);return b;};
        auto reader=[&](ID3D11Buffer* b)->const ByteVector*{auto i=uploads.find(b);return i==uploads.end()?nullptr:&i->second;};
        struct Vertex{float x,y,z,w;uint16_t u,v;};const Vertex quad[]{{-1,-1,0,1,0,0x3c00},{-1,1,0,1,0,0},{1,1,0,1,0x3c00,0},{1,-1,0,1,0x3c00,0x3c00}};
        const uint16_t indices[]{0,1,2,0,2,3};auto vb=buffer(quad,sizeof(quad),D3D11_BIND_VERTEX_BUFFER),ib=buffer(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER);
        const D3D11_INPUT_ELEMENT_DESC elements[]{{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},{"TEXCOORD",0,DXGI_FORMAT_R16G16_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
        Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(elements,2,vp.original.data(),vp.original.size(),&layout),"layout");
        std::array<afw_input_layout::Element,2> meta{};for(unsigned i=0;i<2;++i){strcpy_s(meta[i].semantic,elements[i].SemanticName);meta[i].format=elements[i].Format;meta[i].offset=elements[i].AlignedByteOffset;}
        HR(layout->SetPrivateData(afw_input_layout::Layout,sizeof(meta),meta.data()),"metadata");
        std::array<float,32> volume{};for(UINT i=0;i<32;++i)volume[i]=(i%8)<4?.25f:.5f;
        D3D11_TEXTURE3D_DESC tv{};tv.Width=8;tv.Height=2;tv.Depth=2;tv.MipLevels=1;tv.Format=DXGI_FORMAT_R32_FLOAT;tv.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA vin{volume.data(),32,64};Ptr<ID3D11Texture3D> vt;HR(d->CreateTexture3D(&tv,&vin,&vt),"volume");Ptr<ID3D11ShaderResourceView> volumeSRV;HR(d->CreateShaderResourceView(vt.Get(),nullptr,&volumeSRV),"volume SRV");
        const float repartition[2]{.25f,.75f};D3D11_TEXTURE1D_DESC tr{};tr.Width=2;tr.MipLevels=tr.ArraySize=1;tr.Format=DXGI_FORMAT_R32_FLOAT;tr.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA rin{repartition};Ptr<ID3D11Texture1D> rt;HR(d->CreateTexture1D(&tr,&rin,&rt),"repartition");Ptr<ID3D11ShaderResourceView> repSRV;HR(d->CreateShaderResourceView(rt.Get(),nullptr,&repSRV),"repartition SRV");
        std::vector<F4> noise(64);for(UINT i=0;i<64;++i)noise[i]={float(i%13)/13,0,0,1};auto nt=Tex(d.Get(),8,8,1,&noise);
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
        Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"sampler");sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        Ptr<ID3D11SamplerState> noiseSampler;HR(d->CreateSamplerState(&sd,&noiseSampler),"noise sampler");
        c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetInputLayout(layout.Get());
        auto rawVB=vb.Get();UINT stride=20,offset=0;c->IASetVertexBuffers(0,1,&rawVB,&stride,&offset);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");c->RSSetState(raster.Get());
        D3D11_VIEWPORT viewport{0,0,float(2*w),float(h),0,1};c->RSSetViewports(1,&viewport);
        const UINT history=swap?44:43,applied=swap?43:44;
        auto out=images[applied].rtv.Get();c->OMSetRenderTargets(1,&out,nullptr);
        for(UINT i=0;i<7;++i){auto s=i==4?noiseSampler.Get():sampler.Get();c->PSSetSamplers(i,1,&s);}
        ID3D11ShaderResourceView* inputs[]{depths[0].srv.Get(),images[history].t.srv.Get(),volumeSRV.Get(),repSRV.Get(),nt.srv.Get(),images[7].t.srv.Get(),depths[1].srv.Get()};
        c->PSSetShaderResources(0,7,inputs);Ptr<ID3DBlob> blob;HR(D3DCreateBlob(ap.original.size(),&blob),"blob");memcpy(blob->GetBufferPointer(),ap.original.data(),ap.original.size());
        auto cb=Defaults(blob.Get(),2*w,h);cb.Set("g_IntensityX_TemporalY",F4{1,temporal,0,0});
        for(const auto& data:cb.cbs){auto b=buffer(data.bytes.data(),UINT(data.bytes.size()),D3D11_BIND_CONSTANT_BUFFER);uploads[b.Get()]=data.bytes;auto raw=b.Get();c->PSSetConstantBuffers(data.slot,1,&raw);}
        JSON bindings=JSON::array();for(UINT i=0;i<7;++i)bindings.push_back({{"slot",i},{"type",2}});
        JSON state={{"kind","raster"},{"vs",{{"sha256",vertexHash},{"bindings",JSON::array()}}},{"ps",{{"sha256",hashes.at("volumetric_apply")},{"bindings",bindings}}}};
        JSON draw={{"kind",0},{"instances",0},{"count",6},{"start",0},{"base",0},{"firstInstance",0}};
        stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);Check(stream.Valid(images[applied].t.texture.Get(),selected.First()),"apply produced compact light");
        c->DrawIndexed(6,0,0);auto result=stream.FlushPost(c.Get());Check(result["success"],"apply success");
        Check(result["nativeSeedInputs"].size()==2&&result["temporalHistoryConnected"]==false,"exactly two declared history seeds");
        JSON stages=JSON::array({result});
        auto compare=[&](UINT id,const char* name){
            const auto reference=Pixels(d.Get(),c.Get(),images[id].t.texture.Get());JSON eyes=JSON::array();
            for(auto eye:selected){const auto compact=Pixels(d.Get(),c.Get(),stream.Get(images[id].t.texture.Get(),eye));double maximum=0,edgeMax=0;uint64_t different=0;
                for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const auto error=std::abs(reference[y*2*w+eye*w+x]-compact[y*w+x]);Check(std::isfinite(error),"finite light");
                    if(x>=12&&x+12<w){maximum=std::max(maximum,error);different+=error!=0;}else edgeMax=std::max(edgeMax,error);}
                Check(maximum<=.001,"volumetric interior matches native");eyes.push_back({{"eye",eye},{"interiorMax",maximum},{"edgeMax",edgeMax},{"interiorChanged",different}});}
            return JSON{{"stage",name},{"eyes",eyes}};
        };
        JSON checks=JSON::array({compare(applied,"apply")});
        const std::array<int,4> size{int(2*w),int(h),int(2*w-1),int(h-1)};auto sizeCB=buffer(size.data(),sizeof(size),D3D11_BIND_CONSTANT_BUFFER);uploads[sizeCB.Get()]={reinterpret_cast<const uint8_t*>(size.data()),reinterpret_cast<const uint8_t*>(size.data())+sizeof(size)};
        for(const char* name:{"volumetric_blur_h","volumetric_blur_v"}){
            const bool horizontal=std::string(name)=="volumetric_blur_h";const UINT src=horizontal?applied:45,dst=horizontal?45:history;
            c->ClearState();c->CSSetShader(compute.at(name).Get(),nullptr,0);auto b=sizeCB.Get();c->CSSetConstantBuffers(1,1,&b);
            ID3D11ShaderResourceView* srvs[]{images[src].t.srv.Get(),depths[0].srv.Get()};c->CSSetShaderResources(0,2,srvs);auto u=images[dst].t.uavs[0].Get();c->CSSetUnorderedAccessViews(0,1,&u,nullptr);
            JSON command={{"kind","Dispatch"},{"groups",horizontal?std::vector<UINT>{(2*w+231)/232,h,1}:std::vector<UINT>{2*w,(h+231)/232,1}}};
            auto saved=Scratch(d.Get(),images[src].t.texture.Get());c->CopyResource(saved.Get(),images[src].t.texture.Get());const float poison[]{9,9,9,9};c->ClearRenderTargetView(images[src].rtv.Get(),poison);
            Check(stream.VolumetricBlur(c.Get(),rules,slots,programs.at(hashes.at(name)),command,reader),"connected blur");
            c->CopyResource(images[src].t.texture.Get(),saved.Get());Ptr<ID3D11Buffer> restored;c->CSGetConstantBuffers(1,1,&restored);Check(restored==sizeCB,"size CB restored");
            auto groups=command["groups"].get<std::vector<UINT>>();c->Dispatch(groups[0],groups[1],groups[2]);
            auto r=stream.FlushCompute(c.Get());Check(r["success"]&&r["nativeSeedTargets"].empty(),"blur has no native seed");stages.push_back(r);checks.push_back(compare(dst,name));
            if(native)continue; // One production dispatch per stage; legacy retry tests remain below.
            auto wrong=command;wrong["groups"][0]=groups[0]+1;
            Check(!stream.VolumetricBlur(c.Get(),rules,slots,programs.at(hashes.at(name)),wrong,reader),"wrong dispatch rejected");++negatives;
            // Restore this stage after the negative case so the next one has
            // an actual valid producer, rather than overriding provenance.
            Check(stream.VolumetricBlur(c.Get(),rules,slots,programs.at(hashes.at(name)),command,reader),"recover valid blur");stream.FlushCompute(c.Get());
        }
        // The final light composite must consume our V-blur output, including
        // when the native image has been overwritten with an obvious poison.
        auto savedLight=Scratch(d.Get(),images[history].t.texture.Get());c->CopyResource(savedLight.Get(),images[history].t.texture.Get());
        c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(composite.Get(),nullptr,0);c->IASetInputLayout(layout.Get());
        c->IASetVertexBuffers(0,1,&rawVB,&stride,&offset);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->RSSetState(raster.Get());c->RSSetViewports(1,&viewport);auto main=images[1].rtv.Get();c->OMSetRenderTargets(1,&main,nullptr);
        auto light=images[history].t.srv.Get();c->PSSetShaderResources(0,1,&light);auto linear=sampler.Get();c->PSSetSamplers(0,1,&linear);
        Ptr<ID3DBlob> cbBlob;HR(D3DCreateBlob(cp.original.size(),&cbBlob),"composite blob");memcpy(cbBlob->GetBufferPointer(),cp.original.data(),cp.original.size());
        auto compositeConstants=Defaults(cbBlob.Get(),2*w,h);compositeConstants.Set("VolumetricLightingColor",F4{.1f,.2f,.3f,1});
        for(const auto& data:compositeConstants.cbs){auto b=buffer(data.bytes.data(),UINT(data.bytes.size()),D3D11_BIND_CONSTANT_BUFFER);uploads[b.Get()]=data.bytes;auto raw=b.Get();c->PSSetConstantBuffers(data.slot,1,&raw);}
        state["ps"]={{"sha256",hashes.at("volumetric_composite")},{"bindings",JSON::array({{{"slot",0},{"type",2}}})}};
        const float lightPoison[]{9,9,9,9};c->ClearRenderTargetView(images[history].rtv.Get(),lightPoison);
        stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);c->CopyResource(images[history].t.texture.Get(),savedLight.Get());c->DrawIndexed(6,0,0);
        auto final=stream.FlushPost(c.Get());Check(!final.is_null()&&final["success"]&&final["nativeSeedInputs"].empty(),"composite consumes connected light");stages.push_back(final);
        if(native){
            auto audit=stream.FinishVolumetricBatch(c.Get());
            Check(audit["report"]["failure"]==""&&audit["producer"]["report"]["failure"]=="","native volume owners succeed");
            Check(audit["results"].size()==4,"all four native volume controls captured");
            for(const auto& stage:audit["results"]){
                Check(stage["captured"]&&stage["results"].size()==selected.Size(),"native volume control both eyes");
                for(const auto& eye:stage["results"])Check(eye["available"]&&eye["comparison"]["changedBytes"]==0,"native volume exact matched-input chain");
            }
        }
        // Invalidating the producer must reject the final composite instead
        // of silently reintroducing the native light image as a fallback.
        afw_native_resource::Operation discard{afw_native_resource::Kind::DiscardResource};discard.destination=images[history].t.texture.Get();
        stream.Operation(c.Get(),rules,slots,discard);stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);
        Check(stream.FlushPost(c.Get()).is_null()&&stream.Report()["failures"].contains("volumetric_connected_source_missing"),"missing light cannot fall back to native");++negatives;
        // Native depth history is copied after application. Do not substitute
        // the frame-end main depth, which a later pass may have changed.
        Check(!stream.CommitHistory(),"missing observed history copy rejects commit");++historyNegatives;
        afw_native_resource::Operation copyDepth{afw_native_resource::Kind::Copy};
        copyDepth.source=depths[0].t.Get();copyDepth.destination=depths[1].t.Get();
        c->ClearState();stream.Operation(c.Get(),rules,slots,copyDepth);c->CopyResource(depths[1].t.Get(),depths[0].t.Get());
        z=.3f;stream.Operation(c.Get(),rules,slots,dz);c->ClearDepthStencilView(depths[0].dsv.Get(),3,z,0);
        Check(stream.CommitHistory(),"commit unblurred light and copied depth");
        auto committed=historyOwner.Describe();Check(committed["committed"],"committed metadata");
        Check(stream.Begin(c.Get(),rules,slots,generation+1,retained,true,&historyOwner,101),"second frame begin");
        if(native)stream.EnableNativeVolumetricSampling();
        Check(!historyOwner.Bootstrap()&&historyOwner.Matches(images[applied].t.texture.Get(),depths[1].t.Get()),"correct previous producer");
        Check(!historyOwner.Matches(images[history].t.texture.Get(),depths[1].t.Get()),"blurred light cannot be previous producer");++historyNegatives;
        z=.7001f;stream.Operation(c.Get(),rules,slots,dz);c->ClearDepthStencilView(depths[0].dsv.Get(),3,z,0);
        for(UINT id:{1u,7u}){float clear[]{id==7?0.f:.2f,0,0,1};afw_native_resource::Operation op{afw_native_resource::Kind::ClearColor};
            op.view=images[id].rtv.Get();op.data=clear;stream.Operation(c.Get(),rules,slots,op);c->ClearRenderTargetView(images[id].rtv.Get(),clear);}
        auto setApply=[&]{
            c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetInputLayout(layout.Get());
            c->IASetVertexBuffers(0,1,&rawVB,&stride,&offset);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->RSSetState(raster.Get());c->RSSetViewports(1,&viewport);auto dest=images[history].rtv.Get();c->OMSetRenderTargets(1,&dest,nullptr);
            inputs[1]=images[applied].t.srv.Get();c->PSSetShaderResources(0,7,inputs);
            for(UINT i=0;i<7;++i){auto s=i==4?noiseSampler.Get():sampler.Get();c->PSSetSamplers(i,1,&s);}
            for(const auto& data:cb.cbs){auto b=buffer(data.bytes.data(),UINT(data.bytes.size()),D3D11_BIND_CONSTANT_BUFFER);uploads[b.Get()]=data.bytes;auto raw=b.Get();c->PSSetConstantBuffers(data.slot,1,&raw);}
            state["ps"]={{"sha256",hashes.at("volumetric_apply")},{"bindings",bindings}};
        };
        setApply();
        auto oldLight=Scratch(d.Get(),images[applied].t.texture.Get()),oldDepth=Scratch(d.Get(),depths[1].t.Get());
        c->CopyResource(oldLight.Get(),images[applied].t.texture.Get());c->CopyResource(oldDepth.Get(),depths[1].t.Get());
        c->ClearRenderTargetView(images[applied].rtv.Get(),lightPoison);c->ClearDepthStencilView(depths[1].dsv.Get(),3,.1f,0);
        stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);
        c->DrawIndexed(6,0,0);const auto poisonedReference=Pixels(d.Get(),c.Get(),images[history].t.texture.Get());
        c->CopyResource(images[applied].t.texture.Get(),oldLight.Get());c->CopyResource(depths[1].t.Get(),oldDepth.Get());c->DrawIndexed(6,0,0);
        const auto correctReference=Pixels(d.Get(),c.Get(),images[history].t.texture.Get());uint64_t sensitivePixels=0;
        for(size_t i=0;i<correctReference.size();++i)sensitivePixels+=correctReference[i]!=poisonedReference[i];
        Check(temporal==0?sensitivePixels==0:sensitivePixels>uint64_t(w)*h,"history sensitivity control");
        auto owned=stream.FlushPost(c.Get());Check(!owned.is_null()&&owned["success"]&&owned["nativeSeedInputs"].empty()&&owned["temporalHistoryConnected"],"both histories owned despite native poison");
        auto historyCheck=compare(history,"second_frame_apply");
        if(native){auto audit=stream.FinishVolumetricBatch(c.Get());Check(audit["results"].size()==1,"owned history apply captured");
            for(const auto& eye:audit["results"][0]["results"])Check(eye["available"]&&eye["comparison"]["changedBytes"]==0,"owned history exact apply");}
        Check(stream.Report()["ownedHistoryImageImports"]==2,"both history images imported");
        stream.Operation(c.Get(),rules,slots,copyDepth);c->CopyResource(depths[1].t.Get(),depths[0].t.Get());
        Check(stream.CommitHistory(),"second frame history commit");
        // The cache owns references across reset, but must reject frame gaps,
        // a new extent, and a different native allocation identity.
        auto gap=historyOwner;gap.Begin(103,w,h,selected);Check(!gap.Bootstrap()&&!gap.Matches(images[history].t.texture.Get(),depths[1].t.Get()),"frame gap rejected");++historyNegatives;
        auto resize=historyOwner;resize.Begin(102,w+2,h,selected);Check(!resize.Bootstrap()&&!resize.Matches(images[history].t.texture.Get(),depths[1].t.Get()),"extent change rejected");++historyNegatives;
        auto identity=historyOwner;identity.Begin(102,w,h,selected);Check(!identity.Matches(images[history].t.texture.Get(),depths[0].t.Get()),"new depth allocation rejected");++historyNegatives;
        Check(stream.Begin(c.Get(),rules,slots,generation+2,retained,true,&historyOwner,103),"gap frame begin");
        if(native)stream.EnableNativeVolumetricSampling();
        stream.Operation(c.Get(),rules,slots,dz);setApply();stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);
        Check(stream.FlushPost(c.Get()).is_null()&&stream.Report()["failures"].contains("volumetric_history_provenance")&&
            stream.Report()["nativeColorInputSeeds"]==0,"gap never silently bootstraps from native");++historyNegatives;
        Check(!stream.CommitHistory(),"rejected frame cannot commit history");++historyNegatives;
        historyOwner.Reset();historyOwner.Begin(200,w,h,selected);Check(historyOwner.Bootstrap(),"explicit new trial resets history");
        (native?nativeHistoryCases:historyCases).push_back({{"nativeSampling",native},{"width",w},{"temporalWeight",temporal},{"swap",swap},{"bootstrap",result},{"commit",committed},{"owned",owned},{"check",historyCheck},{"historySensitivePixels",sensitivePixels}});
        (native?nativeCases:cases).push_back({{"nativeSampling",native},{"width",w},{"height",h},{"temporalWeight",temporal},{"swap",swap},{"checks",checks},{"stages",stages}});
        c->ClearState();stream.Reset();
    }
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> data(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());info->GetMessage(i,m,&n);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"no D3D warnings");
    std::ofstream(argv[3])<<JSON({{"passed",true},{"activeEyeMask",selected.Mask()},{"debugWarnings",warnings},{"device",argv[1]},{"cases",cases},{"negativeCases",negatives},
        {"nativeCases",nativeCases},{"nativeHistoryCases",nativeHistoryCases},{"historyCases",historyCases},{"historyNegativeCases",historyNegatives},{"ownedHistoryTested",true},{"nativeHistoryPoisoned",true},
        {"nativeVolumetricHistoryTested",true},{"nativeIntermediatePoisoned",true},{"historyInputsExplicit",true},{"unchangedBlurBytecode",true},{"finalCompositeConnected",true},{"missingProducerRejected",true}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
