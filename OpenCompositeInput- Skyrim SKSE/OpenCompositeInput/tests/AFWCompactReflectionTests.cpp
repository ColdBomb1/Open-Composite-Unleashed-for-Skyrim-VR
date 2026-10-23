#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactSceneTrial.h"
#include "AFWNativeGaussianTests.h"
#include "AFWNativeVolumetricTests.h"
using afw_compact_trial::JSON;
using afw_compact_trial::Program;
using afw_compact_trial::Rules;
using afw_compact_trial::DepthStream;
using afw_compact_trial::Binary;
using afw_compact_trial::Parse;
using afw_compact_trial::Scratch;
using afw_compact_trial::Crop;
using afw_compact_trial::SceneComparison;
using Data=std::vector<uint8_t>;
static Data Pixels(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* image){
    D3D11_TEXTURE2D_DESC td{};image->GetDesc(&td);auto bpp=afw_native_mirror::ImageComparison::Bytes(td.Format);
    td.BindFlags=td.MiscFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"staging");c->CopyResource(staging.Get(),image);
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"read pixels");Data data(size_t(td.Width)*td.Height*bpp);
    for(UINT y=0;y<td.Height;++y)memcpy(data.data()+size_t(y)*td.Width*bpp,static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch,size_t(td.Width)*bpp);
    c->Unmap(staging.Get(),0);return data;
}
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp manifest report");const auto job=JSON::parse(Read(argv[2]));
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");
    Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"query tracking");
    const std::string vh="390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30";
    std::map<std::string,Program> programs;std::map<std::string,std::string> hashes;
    std::map<std::string,Ptr<ID3D11PixelShader>> ps;std::map<std::string,Ptr<ID3D11ComputeShader>> cs;
    std::array<afw_compact_trial::Bytes,2> volumeCodes;
    for(const auto& row:job["programs"]){
        const auto role=row.value("connectedCompute",std::string());
        if(role=="volumetric_blur_h"||role=="volumetric_blur_v")volumeCodes[role=="volumetric_blur_h"?0:1]=Binary(row["original"]);
    }
    for(const auto& row:job["programs"]){const std::string hash=row["original"]["sha256"],role=row.value("connectedRaster",row.value("connectedCompute",std::string()));
        if(hash!=vh&&role!="normal_downsample"&&role!="ssr_raytrace"&&role!="ssr_blur_h"&&role!="ssr_blur_v"&&role!="fog_reflections")continue;
        Program p;p.original=Binary(row["original"]);p.connectedRaster=row.value("connectedRaster",std::string());p.connectedCompute=row.value("connectedCompute",std::string());p.probeRasterPhase=row.value("probeRasterPhase",false);
        afw_compact_shader::Key key;key.nativeCode=Parse(hash);key.sourceTree=Parse(job["sourceTree"]);key.compiler=Parse(job["compiler"]);key.recipe=Parse(row["recipe"]);key.stage=afw_compact_shader::Stage(row["stage"].get<UINT>());
        for(UINT eye=0;eye<2;++eye)p.cameras[eye]={key,eye,Binary(row["cameras"][eye])};programs[hash]=p;hashes[role]=hash;
        if(!p.connectedRaster.empty())HR(d->CreatePixelShader(p.original.data(),p.original.size(),nullptr,&ps[role]),"pixel shader");
        if(!p.connectedCompute.empty())HR(d->CreateComputeShader(p.original.data(),p.original.size(),nullptr,&cs[role]),"compute shader");
    }
    NativeVolumetricTests(d.Get(),c.Get(),volumeCodes);NativeVolumetricRasterTests(d.Get(),c.Get());
    NativeGaussianTests(d.Get(),c.Get(),{programs.at(hashes.at("ssr_blur_h")).original,programs.at(hashes.at("ssr_blur_v")).original});
    Check(programs.size()==6,"program count");Ptr<ID3D11VertexShader> vs;auto& vertex=programs.at(vh);
    HR(d->CreateVertexShader(vertex.original.data(),vertex.original.size(),nullptr,&vs),"vertex");
    std::vector<Ptr<ID3D11Buffer>> buffers;std::map<ID3D11Buffer*,Data> uploads;
    auto buffer=[&](const void* data,UINT size,UINT bind){D3D11_BUFFER_DESC bd{};bd.ByteWidth=size;bd.BindFlags=bind;D3D11_SUBRESOURCE_DATA init{data};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&init,&b),"buffer");buffers.push_back(b);return b;};
    auto reader=[&](ID3D11Buffer* b)->const Data*{auto i=uploads.find(b);return i==uploads.end()?nullptr:&i->second;};
    struct Vertex{float x,y,z,w;uint16_t u,v;};const Vertex quad[]{{-1,1,0,1,0,0},{1,1,0,1,0x3c00,0},{-1,-1,0,1,0,0x3c00},{1,-1,0,1,0x3c00,0x3c00}};
    const uint16_t indices[]{0,1,2,2,1,3};auto vb=buffer(quad,sizeof(quad),D3D11_BIND_VERTEX_BUFFER),ib=buffer(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER);
    const D3D11_INPUT_ELEMENT_DESC elements[]{{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},{"TEXCOORD",0,DXGI_FORMAT_R16G16_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
    Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(elements,2,vertex.original.data(),vertex.original.size(),&layout),"layout");
    std::array<afw_input_layout::Element,2> metadata{};for(UINT i=0;i<2;++i){strcpy_s(metadata[i].semantic,elements[i].SemanticName);metadata[i].format=elements[i].Format;metadata[i].offset=elements[i].AlignedByteOffset;}
    HR(layout->SetPrivateData(afw_input_layout::Layout,sizeof(metadata),metadata.data()),"layout metadata");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"sampler");
    JSON cases=JSON::array();unsigned negatives=0,samplingCases=0,alphaCases=0;uint64_t hits=0;
    for(UINT w:{257u,3647u})for(UINT normal:{4u,5u}){
        // Cross both 960-column and 540-row native Gaussian tile boundaries.
        const UINT h=w==3647&&normal==5?1153:129,rw=w,rh=h/2,cw=(rw+1)/2;Rules rules;rules.width=2*w;rules.height=h;rules.reflections=true;
        struct Image{Texture t;Ptr<ID3D11RenderTargetView> rt;UINT width,height;};std::map<UINT,Image> images;std::vector<afw_native_targets::Slot> slots;
        for(UINT id:{1u,3u,normal,6u,109u,110u,111u,113u}){
            auto& im=images[id];const bool reduced=id==6||(id>=109&&id<=111);im.width=reduced?rw:2*w;im.height=reduced?rh:h;
            const auto format=id==normal||id==6?DXGI_FORMAT_R8G8B8A8_UNORM:(id>=109&&id<=111)?DXGI_FORMAT_R16G16B16A16_FLOAT:DXGI_FORMAT_R11G11B10_FLOAT;
            im.t=Tex(d.Get(),im.width,im.height,1,nullptr,format);HR(d->CreateRenderTargetView(im.t.texture.Get(),nullptr,&im.rt),"RT");
            slots.push_back({afw_native_targets::Kind::Color,id,im.t.texture});rules.keys[{0,id}]=format;
        }
        D3D11_TEXTURE2D_DESC zd{};zd.Width=2*w;zd.Height=h;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;zd.Format=DXGI_FORMAT_R24G8_TYPELESS;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        Ptr<ID3D11Texture2D> z;HR(d->CreateTexture2D(&zd,nullptr,&z),"depth");D3D11_DEPTH_STENCIL_VIEW_DESC zv{};zv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;zv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        Ptr<ID3D11DepthStencilView> dz;HR(d->CreateDepthStencilView(z.Get(),&zv,&dz),"DSV");D3D11_SHADER_RESOURCE_VIEW_DESC zs{};zs.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;zs.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;zs.Texture2D.MipLevels=1;
        zv.Flags=D3D11_DSV_READ_ONLY_DEPTH|D3D11_DSV_READ_ONLY_STENCIL;Ptr<ID3D11DepthStencilView> readDepth;HR(d->CreateDepthStencilView(z.Get(),&zv,&readDepth),"read-only depth");
        D3D11_DEPTH_STENCIL_DESC noZ{};noZ.DepthFunc=D3D11_COMPARISON_ALWAYS;Ptr<ID3D11DepthStencilState> noDepth;HR(d->CreateDepthStencilState(&noZ,&noDepth),"no depth writes");
        Ptr<ID3D11ShaderResourceView> sz;HR(d->CreateShaderResourceView(z.Get(),&zs,&sz),"depth SRV");slots.push_back({afw_native_targets::Kind::Depth,0,z});rules.keys[{1,0}]=zd.Format;
        const bool alphaEnabled=job.value("connectedAlphaHistory",false),ownedAlpha=alphaEnabled&&normal==5;
        afw_compact_trial::AlphaHistory alphaHistory;
        if(ownedAlpha){
            // The producer starts from an observed clear. Fixture content is
            // written independently into its owned eyes, not copied from the
            // native texture subsequently used by the reference renderer.
            DepthStream producer;const std::array<UINT,1> alphaTarget{3};
            Check(producer.Begin(c.Get(),rules,slots,90+cases.size(),alphaTarget,true,nullptr,10,&alphaHistory),"alpha producer begin");
            Check(!producer.CommitAlphaHistory(),"uncleared alpha cannot commit");++negatives;
            const float clear[]{0,0,0,0};afw_native_resource::Operation co{afw_native_resource::Kind::ClearColor};co.view=images[3].rt.Get();co.data=clear;
            producer.Operation(c.Get(),rules,slots,co);
            for(UINT eye=0;eye<2;++eye){std::vector<uint32_t> pixels(w*h);
                for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const UINT sx=x+eye*w;
                    pixels[y*w+x]=(((eye?13u:12u)<<6)|((sx*3+y)%32))|(((11u<<6)|(y%32))<<11)|(((10u<<5)|(sx%16))<<22);}
                c->UpdateSubresource(producer.Get(images[3].t.texture.Get(),eye),0,nullptr,pixels.data(),w*4,0);}
            Check(producer.CommitAlphaHistory(),"completed alpha producer commits");
        }
        c->ClearState();DepthStream stream;std::vector<UINT> retained{1,normal,113};if(alphaEnabled)retained.push_back(3);
        Check(stream.Begin(c.Get(),rules,slots,100+cases.size(),retained,true,nullptr,11,alphaEnabled?&alphaHistory:nullptr),"stream begin");
        float depth=.4f;afw_native_resource::Operation op{afw_native_resource::Kind::ClearDepth};op.view=dz.Get();op.flags=3;op.data=&depth;stream.Operation(c.Get(),rules,slots,op);c->ClearDepthStencilView(dz.Get(),3,depth,0);
        std::vector<uint32_t> depthData(2*w*h);for(UINT y=0;y<h;++y)for(UINT x=0;x<2*w;++x)depthData[y*2*w+x]=uint32_t((.4+double(y)*.1/h)*16777215);
        auto uploadDesc=zd;uploadDesc.BindFlags=0;Ptr<ID3D11Texture2D> uploadDepth;D3D11_SUBRESOURCE_DATA init{depthData.data(),w*2*4};HR(d->CreateTexture2D(&uploadDesc,&init,&uploadDepth),"depth pattern");c->CopyResource(z.Get(),uploadDepth.Get());
        for(UINT eye=0;eye<2;++eye)Check(Crop(c.Get(),z.Get(),stream.Get(z.Get(),eye),eye),"fixture depth setup");
        for(UINT id:{1u,3u,normal,113u}){
            auto& im=images[id];const float clear[]{.25f,.3f,.4f,1};c->ClearRenderTargetView(im.rt.Get(),clear);
            if(id!=3){afw_native_resource::Operation co{afw_native_resource::Kind::ClearColor};co.view=im.rt.Get();co.data=clear;stream.Operation(c.Get(),rules,slots,co);}
            std::vector<uint32_t> pixels(2*w*h);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<2*w;++x){const bool right=x>=w;
                pixels[y*2*w+x]=id==normal?(128u|(180u<<8)|((64u+(x+y)%128)<<16)|(255u<<24)):
                    (((right?13u:12u)<<6)|((x*3+y)%32))|(((11u<<6)|(y%32))<<11)|(((10u<<5)|(x%16))<<22);}
            c->UpdateSubresource(im.t.texture.Get(),0,nullptr,pixels.data(),2*w*4,0);
            if(id!=3)for(UINT eye=0;eye<2;++eye)c->UpdateSubresource(stream.Get(im.t.texture.Get(),eye),0,nullptr,pixels.data()+eye*w,2*w*4,0);
        }
        afw_compact_resources::Allocation allocation;Check(!rules.Resolve(slots,images[6].t.texture.Get(),allocation),"reduced allocation requires scope");++negatives;
        auto disabled=rules;disabled.reflections=false;Check(!disabled.Resolve(slots,images[6].t.texture.Get(),allocation,true),"disabled allocation rejected");++negatives;
        JSON stageReports=JSON::array();
        std::map<UINT,std::array<Ptr<ID3D11Texture2D>,2>> referenceChain;
        const JSON draw={{"kind",0},{"instances",0},{"count",6},{"start",0},{"base",0},{"firstInstance",0}};
        for(const std::string role:{"normal_downsample","ssr_raytrace","ssr_blur_h","ssr_blur_v","fog_reflections"}){
            const bool blur=role.starts_with("ssr_blur"),down=role=="normal_downsample",fog=role=="fog_reflections",horizontal=role=="ssr_blur_h";
            const UINT output=down?6:role=="ssr_raytrace"?110:horizontal?111:blur?109:1;
            auto& out=images[output];auto& p=programs.at(hashes.at(role));c->ClearState();
            if(fog){
                // Fog's reflection mask differs from the ray tracer's gate.
                // Activate the consumer explicitly instead of accepting a
                // no-reflection image as evidence of correct SSR sampling.
                const float mask[]{.5f,.7f,0,1};c->ClearRenderTargetView(images[normal].rt.Get(),mask);
                afw_native_resource::Operation clear{afw_native_resource::Kind::ClearColor};clear.view=images[normal].rt.Get();clear.data=mask;stream.Operation(c.Get(),rules,slots,clear);
            }
            std::vector<std::pair<UINT,ID3D11ShaderResourceView*>> inputs=down?std::vector<std::pair<UINT,ID3D11ShaderResourceView*>>{{0,images[normal].t.srv.Get()}}:
                blur?std::vector<std::pair<UINT,ID3D11ShaderResourceView*>>{{0,images[horizontal?110:111].t.srv.Get()}}:
                fog?std::vector<std::pair<UINT,ID3D11ShaderResourceView*>>{{0,images[113].t.srv.Get()},{2,sz.Get()},{3,images[normal].t.srv.Get()},{6,images[109].t.srv.Get()}}:
                    std::vector<std::pair<UINT,ID3D11ShaderResourceView*>>{{0,images[6].t.srv.Get()},{1,images[1].t.srv.Get()},{2,sz.Get()},{3,images[3].t.srv.Get()}};
            JSON bindings=JSON::array();for(auto [slot,view]:inputs){bindings.push_back({{"slot",slot},{"type",2}});if(blur)c->CSSetShaderResources(slot,1,&view);else c->PSSetShaderResources(slot,1,&view);}
            auto rawSampler=sampler.Get();for(UINT i=0;i<7;++i){c->PSSetSamplers(i,1,&rawSampler);c->CSSetSamplers(i,1,&rawSampler);}
            Ptr<ID3D11Buffer> parameters;
            D3D11_VIEWPORT viewport{0,0,float(out.width),float(out.height),0,1};
            const auto groups=horizontal?std::vector<UINT>{(rw+959)/960,rh,1}:std::vector<UINT>{rw,(rh+539)/540,1};
            JSON command=blur?JSON{{"kind","Dispatch"},{"groups",groups}}:draw;
            JSON state=blur?JSON{{"kind","compute"},{"cs",{{"sha256",hashes.at(role)},{"bindings",bindings}}}}:
                JSON{{"kind","raster"},{"vs",{{"sha256",vh},{"bindings",JSON::array()}}},{"ps",{{"sha256",hashes.at(role)},{"bindings",bindings}}}};
            if(blur){
                auto u=out.t.uavs[0].Get();c->CSSetUnorderedAccessViews(0,1,&u,nullptr);c->CSSetShader(cs.at(role).Get(),nullptr,0);
                std::array<F4,43> data{};data[0]={1.f/rw,1.f/rh,0,0};data[1]={1-1.f/rw,1-1.f/rh,0,0};parameters=buffer(data.data(),sizeof(data),D3D11_BIND_CONSTANT_BUFFER);
                uploads[parameters.Get()]=Data(reinterpret_cast<const uint8_t*>(data.data()),reinterpret_cast<const uint8_t*>(data.data())+sizeof(data));auto raw=parameters.Get();c->CSSetConstantBuffers(0,1,&raw);
            }else{
                c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.at(role).Get(),nullptr,0);c->IASetInputLayout(layout.Get());auto raw=vb.Get();UINT stride=20,offset=0;c->IASetVertexBuffers(0,1,&raw,&stride,&offset);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->RSSetState(raster.Get());c->RSSetViewports(1,&viewport);auto rt=out.rt.Get();c->OMSetRenderTargets(1,&rt,nullptr);
                if(fog){c->OMSetDepthStencilState(noDepth.Get(),0);c->OMSetRenderTargets(1,&rt,readDepth.Get());}
                Ptr<ID3DBlob> blob;HR(D3DCreateBlob(p.original.size(),&blob),"blob");memcpy(blob->GetBufferPointer(),p.original.data(),p.original.size());auto constants=Defaults(blob.Get(),2*w,h);
                constants.Set("FrameParams",F4{1,0,0,0});constants.Set("SSRParams",fog?F4{1,2,1,0}:F4{.4f,.04f,.2f,2.5f});constants.Set("DefaultNormal",F4{0,.8f,-.6f,0});
                constants.Set("FogParam",F4{0,.05f,1,.5f});constants.Set("FogNearColor",F4{.25f,.3f,.4f,1});constants.Set("FogFarColor",F4{.7f,.8f,.9f,1});constants.Set("CameraNearFar",F4{1,1000});
                constants.Set("TexelSize",F4{1.f/(2*w),1.f/h});uint32_t count=4;constants.Set("SamplesCount",&count,4);
                std::array<F4,16> taps{};for(UINT i=0;i<4;++i)taps[i]={i/2?1.f:-1.f,i%2?1.f:-1.f,.25f,0};constants.Set("OffsetsAndWeights",taps.data(),sizeof(taps));
                for(const auto& data:constants.cbs){auto b=buffer(data.bytes.data(),UINT(data.bytes.size()),D3D11_BIND_CONSTANT_BUFFER);uploads[b.Get()]=data.bytes;auto cb=b.Get();c->PSSetConstantBuffers(data.slot,1,&cb);if(data.slot==2)parameters=b;}
            }
            // Native oracle runs before poisoning. It never consumes candidate output.
            if(blur)c->Dispatch(groups[0],groups[1],1);else c->DrawIndexed(6,0,0);
            auto nativeOutput=Scratch(d.Get(),out.t.texture.Get());c->CopyResource(nativeOutput.Get(),out.t.texture.Get());
            std::map<UINT,Ptr<ID3D11Texture2D>> saved;
            for(auto [slot,view]:inputs){auto tex=afw_compact_trial::Texture(view);if(tex==z||(!blur&&!down&&!fog&&slot==3&&!ownedAlpha))continue;
                for(auto& [id,im]:images)if(im.t.texture==tex){saved[id]=Scratch(d.Get(),tex.Get());c->CopyResource(saved[id].Get(),tex.Get());const float poison[]{7,8,9,1};c->ClearRenderTargetView(im.rt.Get(),poison);}}
            stream.Draw(c.Get(),rules,slots,programs,state,command,reader);
            auto status=stream.Report();std::cout<<role<<" "<<status.dump()<<'\n';Check(stream.Valid(out.t.texture.Get(),0)&&stream.Valid(out.t.texture.Get(),1),"connected reflection output");
            if(blur){Ptr<ID3D11Buffer> restored;c->CSGetConstantBuffers(0,1,&restored);Check(restored==parameters,"blur CB restoration");}
            else{Ptr<ID3D11PixelShader> restored;c->PSGetShader(&restored,nullptr,nullptr);Check(restored==ps.at(role),"PS restoration");D3D11_VIEWPORT after{};UINT n=1;c->RSGetViewports(&n,&after);Check(!memcmp(&viewport,&after,sizeof(after)),"viewport restoration");}
            for(auto [id,copy]:saved)c->CopyResource(images[id].t.texture.Get(),copy.Get());
            // Flush compares native execution with current compact images.
            auto result=blur?stream.FlushCompute(c.Get()):stream.FlushPost(c.Get());Check(result["success"],"reported success");
            if(!blur)Check(result["nativeSeedInputs"].size()==(role=="ssr_raytrace"&&!ownedAlpha?1u:0u),"alpha source contract");
            if(alphaEnabled&&role=="ssr_raytrace"){
                Check(stream.Report()["alphaHistoryImports"]==(ownedAlpha?1u:0u),"owned alpha import count");
                const auto& list=result[ownedAlpha?"connectedInputs":"nativeSeedInputs"];
                Check(std::any_of(list.begin(),list.end(),[&](const JSON& i){return i.value("target",0u)==3&&
                    i.value("domain",std::string())==(ownedAlpha?"previous_compact_alpha":"initial_native_alpha_bootstrap");}),"alpha provenance label");
            }
            JSON errors=JSON::array();
            for(UINT eye=0;eye<2;++eye){auto actual=stream.Get(out.t.texture.Get(),eye);auto expected=Scratch(d.Get(),actual);Check(Crop(c.Get(),nativeOutput.Get(),expected.Get(),eye,!fog),"oracle crop");
                if(down){
                    // The original packed sampler can interpolate across its
                    // half boundary. Extend the selected eye over the other
                    // half for an independent single-image clamp reference.
                    auto source=Pixels(d.Get(),c.Get(),saved.at(normal).Get());Data extended(source.size());
                    for(UINT y=0;y<h;++y)for(UINT x=0;x<2*w;++x){const auto sx=eye*w+UINT(std::clamp(int(x)-int(eye*w),0,int(w)-1));
                        memcpy(extended.data()+(size_t(y)*2*w+x)*4,source.data()+(size_t(y)*2*w+sx)*4,4);}
                    c->UpdateSubresource(images[normal].t.texture.Get(),0,nullptr,extended.data(),2*w*4,0);c->DrawIndexed(6,0,0);
                    Check(Crop(c.Get(),out.t.texture.Get(),expected.Get(),eye,true),"normal edge oracle");
                    c->CopyResource(images[normal].t.texture.Get(),saved.at(normal).Get());c->CopyResource(out.t.texture.Get(),nativeOutput.Get());
                }
                if(role=="ssr_raytrace"){
                    // Match raster interpolation as well as pixel positions.
                    // Translating a viewport can alter interpolated UVs by an
                    // ULP; a grazing ray can then take a different branch.
                    // This oracle keeps the ORIGINAL shader and stereo inputs
                    // but draws its selected half on the same clipped grid.
                    auto reference=Tex(d.Get(),cw,rh,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT);
                    Ptr<ID3D11RenderTargetView> referenceRT;HR(d->CreateRenderTargetView(reference.texture.Get(),nullptr,&referenceRT),"ray oracle RT");
                    // The candidate has no partner-eye image. Put the other
                    // camera outside this fixture's scene for the original
                    // shader oracle, so its optional cross-eye rescue cannot
                    // add data that a true one-eye renderer does not have.
                    Ptr<ID3D11Buffer> nativeFrame;c->PSGetConstantBuffers(12,1,&nativeFrame);auto frameData=uploads.at(nativeFrame.Get());
                    const float farCamera=10000;memcpy(frameData.data()+(80+1-eye)*16,&farCamera,4);
                    auto oracleFrame=buffer(frameData.data(),UINT(frameData.size()),D3D11_BIND_CONSTANT_BUFFER);auto frameRaw=oracleFrame.Get();c->PSSetConstantBuffers(12,1,&frameRaw);
                    auto rt=referenceRT.Get();c->OMSetRenderTargets(1,&rt,nullptr);
                    D3D11_VIEWPORT clipped{-float(eye*(rw/2)),0,float(rw),float(rh),0,1};c->RSSetViewports(1,&clipped);c->DrawIndexed(6,0,0);
                    c->CopyResource(expected.Get(),reference.texture.Get());rt=out.rt.Get();c->OMSetRenderTargets(1,&rt,nullptr);c->RSSetViewports(1,&viewport);
                    frameRaw=nativeFrame.Get();c->PSSetConstantBuffers(12,1,&frameRaw);
                }
                if(blur){
                    // Independent one-eye reference: original immutable CS,
                    // explicit dimensions and prior ORACLE pixels. In
                    // particular, test all border taps without permitting
                    // the packed oracle to filter across the eye boundary.
                    auto referenceInput=Tex(d.Get(),cw,rh,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT);
                    auto referenceOutput=Tex(d.Get(),cw,rh,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT);
                    c->CopyResource(referenceInput.texture.Get(),referenceChain.at(horizontal?110u:111u)[eye].Get());
                    const std::array<F4,2> dimensions{{{1.f/cw,1.f/rh,0,0},{1-1.f/cw,1-1.f/rh,0,0}}};
                    auto cb=buffer(dimensions.data(),sizeof(dimensions),D3D11_BIND_CONSTANT_BUFFER);auto raw=cb.Get();c->CSSetConstantBuffers(0,1,&raw);
                    auto srv=referenceInput.srv.Get();c->CSSetShaderResources(0,1,&srv);auto uav=referenceOutput.uavs[0].Get();c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
                    c->Dispatch(horizontal?(cw+959)/960:cw,horizontal?rh:(rh+539)/540,1);c->CopyResource(expected.Get(),referenceOutput.texture.Get());
                    raw=parameters.Get();c->CSSetConstantBuffers(0,1,&raw);srv=inputs[0].second;c->CSSetShaderResources(0,1,&srv);uav=out.t.uavs[0].Get();c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
                }
                referenceChain[output][eye]=expected;
                auto a=Pixels(d.Get(),c.Get(),actual),b=Pixels(d.Get(),c.Get(),expected.Get());double maxError=0,maxContributionError=0,maxOpacityError=0;uint64_t count=0;
                const UINT width=fog?w:cw,height=fog?h:rh,bpp=down?4:8;
                if(!fog)for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){
                    const auto pixel=(size_t(y)*width+x)*bpp;
                    const double aa=down?1:SceneComparison::HalfFloat(a.data()+pixel+6),ba=down?1:SceneComparison::HalfFloat(b.data()+pixel+6);
                    maxOpacityError=std::max(maxOpacityError,std::abs(aa-ba));
                    for(UINT k=0;k<4;++k){size_t offset=(size_t(y)*width+x)*bpp+(down?k:2*k);double av=down?a[offset]/255.:SceneComparison::HalfFloat(a.data()+offset),bv=down?b[offset]/255.:SceneComparison::HalfFloat(b.data()+offset);
                        Check(std::isfinite(av)&&std::isfinite(bv),"finite reflections");
                        if(k<3)maxContributionError=std::max(maxContributionError,std::abs(av*aa-bv*ba));
                        if(!down&&std::abs(av-bv)>.004&&std::abs(av-bv)>maxError)std::cout<<"difference "<<role<<" eye="<<eye<<" x="<<x<<" y="<<y<<" component="<<k<<" actual="<<av<<" expected="<<bv<<" opacity="<<aa<<","<<ba<<'\n';
                        maxError=std::max(maxError,std::abs(av-bv));if(!down&&k==3&&av>.01)++count;}
                }
                if(role=="ssr_raytrace")hits+=count;
                std::cout<<role<<" eye "<<eye<<" max "<<maxError<<" contribution "<<maxContributionError<<" opacity "<<maxOpacityError<<" hits "<<count<<'\n';
                // Check raw RGBA as well as the visible contribution over
                // EVERY pixel; low opacity must not conceal a raw mismatch.
                if(!fog)Check(down?maxError<=1.01/255.:(maxError<=.004&&maxContributionError<=.004&&maxOpacityError<=.004),"independent native reflection oracle");
                JSON comparison=SceneComparison::Compare(c.Get(),expected.Get(),actual);
                errors.push_back({{"eye",eye},{"acceptanceScope",fog?"dependency_controls":"per_pixel_native_oracle"},
                    {"maxRawError",fog?comparison["linearHDRDifference"]["maxChannelAbsoluteError"]:JSON(maxError)},
                    {"maxContributionError",fog?JSON():JSON(maxContributionError)},{"maxOpacityError",fog?JSON():JSON(maxOpacityError)},
                    {"hits",count},{"fullImageDiagnostic",comparison}});
            }
            stageReports.push_back({{"role",role},{"eyes",errors}});
            if(fog){
                std::array<Data,2> original;std::array<Ptr<ID3D11Texture2D>,2> savedSSR;
                for(UINT eye=0;eye<2;++eye){
                    original[eye]=Pixels(d.Get(),c.Get(),stream.Get(out.t.texture.Get(),eye));
                    auto reflection=stream.Get(images[109].t.texture.Get(),eye);savedSSR[eye]=Scratch(d.Get(),reflection);c->CopyResource(savedSSR[eye].Get(),reflection);
                    Ptr<ID3D11RenderTargetView> rt;HR(d->CreateRenderTargetView(reflection,nullptr,&rt),"owned reflection control");const float hot[]{8,7,6,1};c->ClearRenderTargetView(rt.Get(),hot);
                }
                stream.Draw(c.Get(),rules,slots,programs,state,command,reader);Check(stream.Valid(out.t.texture.Get(),0),"fog control");stream.FlushPost(c.Get());
                for(UINT eye=0;eye<2;++eye){auto altered=Pixels(d.Get(),c.Get(),stream.Get(out.t.texture.Get(),eye));uint64_t different=0;
                    for(size_t i=0;i<altered.size();i+=4)different+=memcmp(altered.data()+i,original[eye].data()+i,4)!=0;
                    Check(different>100,"owned reflection must change fog output");c->CopyResource(stream.Get(images[109].t.texture.Get(),eye),savedSSR[eye].Get());}
                // Invalidate the producer without mutating the native image.
                afw_native_resource::Operation unexpected{afw_native_resource::Kind::ClearColor};unexpected.view=images[109].rt.Get();
                stream.Operation(c.Get(),rules,slots,unexpected);stream.Draw(c.Get(),rules,slots,programs,state,command,reader);
                Check(!stream.Valid(out.t.texture.Get(),0)&&stream.Report()["failures"].contains("reflection_fog_provenance"),"fog rejects invalid compact SSR");++negatives;
                continue;
            }
            if(w==257&&normal==4){
                // Every supported sampler must produce the same one-eye image
                // as an independently bound CLAMP sampler with that filter.
                // This includes anisotropic footprints and all native border
                // modes. Verify exact restoration, including NULL defaults.
                const UINT samplerCount=role=="ssr_raytrace"?4u:1u;
                auto bind=[&](ID3D11SamplerState* value){for(UINT i=0;i<samplerCount;++i){
                    if(blur)c->CSSetSamplers(i,1,&value);else c->PSSetSamplers(i,1,&value);}};
                auto rerun=[&](){stream.Draw(c.Get(),rules,slots,programs,state,command,reader);
                    Check(stream.Valid(out.t.texture.Get(),0)&&stream.Valid(out.t.texture.Get(),1),"sampling stage valid");
                    if(blur)stream.FlushCompute(c.Get());else stream.FlushPost(c.Get());};
                for(auto filter:{D3D11_FILTER_MIN_MAG_MIP_POINT,D3D11_FILTER_MIN_MAG_MIP_LINEAR,D3D11_FILTER_ANISOTROPIC}){
                    auto desc=sd;desc.Filter=filter;desc.MaxAnisotropy=filter==D3D11_FILTER_ANISOTROPIC?16:1;
                    desc.MipLODBias=.25f;desc.MinLOD=0;desc.MaxLOD=4;
                    Ptr<ID3D11SamplerState> clamp;HR(d->CreateSamplerState(&desc,&clamp),"filter reference");bind(clamp.Get());rerun();
                    std::array<Data,2> expected;for(UINT eye=0;eye<2;++eye)expected[eye]=Pixels(d.Get(),c.Get(),stream.Get(out.t.texture.Get(),eye));
                    for(UINT mode=1;mode<=5;++mode){
                        desc.AddressU=D3D11_TEXTURE_ADDRESS_MODE(mode);desc.AddressV=D3D11_TEXTURE_ADDRESS_MODE(6-mode);
                        desc.BorderColor[0]=20;desc.BorderColor[1]=30;desc.BorderColor[2]=40;desc.BorderColor[3]=1;
                        Ptr<ID3D11SamplerState> native;HR(d->CreateSamplerState(&desc,&native),"native border mode");bind(native.Get());rerun();
                        for(UINT eye=0;eye<2;++eye)Check(Pixels(d.Get(),c.Get(),stream.Get(out.t.texture.Get(),eye))==expected[eye],"sampler border equivalence");
                        for(UINT i=0;i<samplerCount;++i){Ptr<ID3D11SamplerState> restored;
                            if(blur)c->CSGetSamplers(i,1,&restored);else c->PSGetSamplers(i,1,&restored);
                            Check(restored==native,"native sampler restoration");}
                        ++samplingCases;
                    }
                }
                bind(sampler.Get());rerun();std::array<Data,2> expected;
                for(UINT eye=0;eye<2;++eye)expected[eye]=Pixels(d.Get(),c.Get(),stream.Get(out.t.texture.Get(),eye));
                bind(nullptr);rerun();
                for(UINT eye=0;eye<2;++eye)Check(Pixels(d.Get(),c.Get(),stream.Get(out.t.texture.Get(),eye))==expected[eye],"default sampler equivalence");
                for(UINT i=0;i<samplerCount;++i){Ptr<ID3D11SamplerState> restored;
                    if(blur)c->CSGetSamplers(i,1,&restored);else c->PSGetSamplers(i,1,&restored);
                    Check(!restored,"NULL sampler restoration");}++samplingCases;
                auto comparisonDesc=sd;comparisonDesc.Filter=D3D11_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR;
                comparisonDesc.ComparisonFunc=D3D11_COMPARISON_LESS;
                Ptr<ID3D11SamplerState> comparison;HR(d->CreateSamplerState(&comparisonDesc,&comparison),"comparison sampler");bind(comparison.Get());
                afw_compact_trial::ReflectionSampling unsupported;Check(!unsupported.Prepare(c.Get(),blur,samplerCount)&&!unsupported.Begin(c.Get()),"comparison sampler rejected before mutation");++negatives;
                bind(sampler.Get());rerun();
            }
            // Missing uploads and partial dispatches/draws cannot manufacture provenance.
            auto bytes=uploads.at(parameters.Get());uploads.erase(parameters.Get());stream.Draw(c.Get(),rules,slots,programs,state,command,reader);
            if(!fog){Check(!stream.Valid(out.t.texture.Get(),0),"missing upload rejected");++negatives;}
            uploads[parameters.Get()]=bytes;
            if(!fog){auto partial=command;if(blur)partial["groups"]=std::vector<UINT>{1,1,1};else partial["count"]=3;
                stream.Draw(c.Get(),rules,slots,programs,state,partial,reader);Check(!stream.Valid(out.t.texture.Get(),0),"partial coverage rejected");++negatives;
                stream.Draw(c.Get(),rules,slots,programs,state,command,reader);Check(stream.Valid(out.t.texture.Get(),0),"recovered fixture stage");if(blur)stream.FlushCompute(c.Get());else stream.FlushPost(c.Get());}
        }
        if(alphaEnabled){
            Check(!stream.CommitAlphaHistory(),"imported history cannot commit as current alpha");++negatives;
            const float clear[]{0,0,0,0};afw_native_resource::Operation co{afw_native_resource::Kind::ClearColor};co.view=images[3].rt.Get();co.data=clear;
            stream.Operation(c.Get(),rules,slots,co);Check(stream.CommitAlphaHistory(),"empty transparent frame is valid after clear");
            const auto comparisons=stream.CompareAlphaHistory(c.Get());Check(comparisons.size()==2,"final alpha comparisons available");
            for(const auto& comparison:comparisons)Check(comparison["available"]&&comparison["comparison"]["changedPixels"].get<unsigned>()>0,
                "final alpha comparison distinguishes owned clear from native content");
            alphaHistory.Begin(12,w,h);Check(!alphaHistory.Bootstrap()&&alphaHistory.Matches(images[3].t.texture.Get()),"next alpha frame ready");
            Check(!alphaHistory.Matches(images[1].t.texture.Get()),"different native allocation rejected");++negatives;
            Check(!alphaHistory.Import(c.Get(),images[3].t.texture.Get(),0,images[3].t.texture.Get()),"stereo destination rejected");++negatives;
            for(UINT eye=0;eye<2;++eye){auto destination=Tex(d.Get(),w,h,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
                Check(alphaHistory.Import(c.Get(),images[3].t.texture.Get(),eye,destination.texture.Get()),"next alpha frame imports");
                auto pixels=Pixels(d.Get(),c.Get(),destination.texture.Get());Check(std::all_of(pixels.begin(),pixels.end(),[](uint8_t v){return !v;}),"history uses current owned clear, not native contents");}
            alphaHistory.Begin(14,w,h);Check(!alphaHistory.Bootstrap()&&!alphaHistory.Matches(images[3].t.texture.Get()),"history gap rejects without native fallback");++negatives;
            alphaHistory.Reset();alphaHistory.Begin(20,w,h);Check(alphaHistory.Bootstrap(),"scene reset explicitly permits bootstrap");++alphaCases;
        }
        cases.push_back({{"eyeWidth",w},{"height",h},{"normalTarget",normal},{"stages",stageReports}});
    }
    Check(hits>100,"active reflection hits required");
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T bytes=0;info->GetMessage(i,nullptr,&bytes);Data data(bytes);auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(info->GetMessage(i,m,&bytes),"D3D message");if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report={{"passed",true},{"device",argv[1]},{"cases",cases},{"negativeCases",negatives},{"samplerCases",samplingCases},{"alphaHistoryCases",alphaCases},{"reflectiveHits",hits},{"independentNativeOracle",true},{"gaussianBordersTested",true},{"nativeGaussianTested",true},{"nativeVolumetricTested",true},{"nativeInputsPoisoned",true},{"fogUsesOwnedReflection",true},{"invalidReflectionRejected",true},{"debugWarnings",0},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<report.dump(2)<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
