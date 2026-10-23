#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactSceneTrial.h"
#include "AFWWaterHistoryFixture.h"
using JSON=nlohmann::json;
using afw_compact_trial::Program;
using afw_compact_trial::Rules;
using afw_compact_trial::DepthStream;
using afw_compact_trial::Binary;
using afw_compact_trial::Parse;
int main(int argc,char** argv)try{
    Check(argc==4||argc==5,"hardware|warp manifest report [pattern]");const bool pattern=argc==5;const bool activePattern=pattern&&std::string(argv[4])=="pattern-active";const bool warp=std::string(argv[1])=="warp";
    auto job=JSON::parse(Read(argv[2]));std::map<std::string,Program> programs;
    std::map<std::string,Ptr<ID3D11PixelShader>> pixels;
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"queue");Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"queries");
    std::string vertexHash,copyHash;const std::string uiVertexHash="6a98eaf84e45d6caff2dea483e2d4f588b3dcdc4ed71afe674f90d6130437a47";Ptr<ID3D11VertexShader> vs,uiVS;Ptr<ID3D11ComputeShader> copyShader;
    for(const auto& row:job["programs"]){
        if(afw_compact_trial::HDRPass(row.value("connectedRaster",std::string()))||row.value("connectedRaster",std::string())=="volumetric_apply"||
            row.value("connectedCompute",std::string()).starts_with("volumetric_blur_"))continue;
        const std::string hash=row["original"]["sha256"];
        if(!row.contains("connectedRaster")&&!row.contains("connectedCompute")&&hash!="390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30"&&hash!=uiVertexHash)continue;
        Program p;p.original=Binary(row["original"]);p.connectedRaster=row.value("connectedRaster",std::string());p.connectedCompute=row.value("connectedCompute",std::string());p.probeRasterPhase=row.value("probeRasterPhase",false);
        afw_compact_shader::Key key;key.nativeCode=Parse(hash);key.recipe=Parse(row["recipe"]);key.sourceTree=Parse(job["sourceTree"]);key.compiler=Parse(job["compiler"]);key.stage=afw_compact_shader::Stage(row["stage"].get<UINT>());
        for(unsigned e=0;e<2;++e)p.cameras[e]={key,e,Binary(row["cameras"][e])};
        if(key.stage==afw_compact_shader::Stage::Vertex){if(hash==uiVertexHash)HR(d->CreateVertexShader(p.original.data(),p.original.size(),nullptr,&uiVS),"UI VS");else {vertexHash=hash;HR(d->CreateVertexShader(p.original.data(),p.original.size(),nullptr,&vs),"VS");}}
        if(!p.connectedRaster.empty()){HR(d->CreatePixelShader(p.original.data(),p.original.size(),nullptr,&pixels[hash]),"PS");Check(afw_compact_shader::NoteCreation(pixels[hash].Get(),key.stage,p.original),"PS identity");}
        if(p.connectedCompute=="copy_region"){copyHash=hash;HR(d->CreateComputeShader(p.original.data(),p.original.size(),nullptr,&copyShader),"copy CS");}
        programs.emplace(hash,std::move(p));
    }
    Check(vs&&uiVS&&copyShader&&pixels.size()==7,"manifest post stages");
    const UINT w=pattern?3647:49,h=27;Rules rules;rules.width=w*2;rules.height=h;
    struct Image{Texture texture;Ptr<ID3D11RenderTargetView> rtv;};std::map<UINT,Image> images;std::vector<afw_native_targets::Slot> slots;
    for(auto [id,format]:std::vector<std::pair<UINT,DXGI_FORMAT>>{{1,DXGI_FORMAT_R11G11B10_FLOAT},{113,DXGI_FORMAT_R11G11B10_FLOAT},
        {2,DXGI_FORMAT_R11G11B10_FLOAT},{13,DXGI_FORMAT_R8G8B8A8_UNORM},{24,DXGI_FORMAT_R11G11B10_FLOAT},{31,DXGI_FORMAT_R11G11B10_FLOAT},{32,DXGI_FORMAT_R11G11B10_FLOAT},{33,DXGI_FORMAT_R11G11B10_FLOAT},{41,DXGI_FORMAT_R8G8B8A8_UNORM},{43,DXGI_FORMAT_R16_FLOAT},{44,DXGI_FORMAT_R16_FLOAT},{14,DXGI_FORMAT_R8G8B8A8_UNORM},{114,DXGI_FORMAT_R8G8B8A8_UNORM},{4,DXGI_FORMAT_R8G8B8A8_UNORM},{7,DXGI_FORMAT_R16G16_FLOAT},{88,DXGI_FORMAT_R11G11B10_FLOAT},{89,DXGI_FORMAT_R16G16B16A16_FLOAT},{90,DXGI_FORMAT_R16G16B16A16_FLOAT},{109,DXGI_FORMAT_R16G16B16A16_FLOAT}}){
        auto& im=images[id];im.texture=Tex(d.Get(),(id>=31&&id<=33)?2:(id==109||id==24)?w:2*w,(id>=31&&id<=33)?2:(id==109||id==24)?h/2:h,1,nullptr,format);HR(d->CreateRenderTargetView(im.texture.texture.Get(),nullptr,&im.rtv),"RTV");
        rules.keys[{0,id}]=format;slots.push_back({afw_native_targets::Kind::Color,id,im.texture.texture});
    }
    D3D11_TEXTURE2D_DESC zd{};zd.Width=w*2;zd.Height=h;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;zd.Format=DXGI_FORMAT_R24G8_TYPELESS;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
    Ptr<ID3D11Texture2D> depth;HR(d->CreateTexture2D(&zd,nullptr,&depth),"depth");
    D3D11_DEPTH_STENCIL_VIEW_DESC zv{};zv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;zv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;Ptr<ID3D11DepthStencilView> dsv;HR(d->CreateDepthStencilView(depth.Get(),&zv,&dsv),"DSV");
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;Ptr<ID3D11ShaderResourceView> depthSRV;HR(d->CreateShaderResourceView(depth.Get(),&sv,&depthSRV),"depth SRV");
    zv.Flags=D3D11_DSV_READ_ONLY_DEPTH|D3D11_DSV_READ_ONLY_STENCIL;Ptr<ID3D11DepthStencilView> readDSV;HR(d->CreateDepthStencilView(depth.Get(),&zv,&readDSV),"read DSV");
    slots.push_back({afw_native_targets::Kind::Depth,0,depth});slots.push_back({afw_native_targets::Kind::Depth,7,depth});slots.push_back({afw_native_targets::Kind::Depth,1,depth});rules.keys[{1,1}]=zd.Format;rules.keys[{1,0}]=rules.keys[{1,7}]=zd.Format;
    DepthStream stream;const std::array<UINT,4> retained{1,4,7,13};
    auto begin=[&](uint64_t gen){c->ClearState();Check(stream.Begin(c.Get(),rules,slots,gen,retained,true),"stream begin");
        float z=.7f;afw_native_resource::Operation op{afw_native_resource::Kind::ClearDepth};op.view=dsv.Get();op.data=&z;op.flags=3;
        stream.Operation(c.Get(),rules,slots,op);c->ClearDepthStencilView(dsv.Get(),3,z,0);
        for(auto& [id,im]:images){float color[]{.25f,.5f,.125f,1};if(id==4){color[0]=color[1]=color[2]=0;color[3]=1;}if(id==7)color[0]=color[1]=0;
            if(id==13){color[0]=.25f;color[1]=.75f;color[2]=.8f;color[3]=1;}
            if(id>=31&&id<=33)color[0]=color[1]=id==33?.75f:.5f;
            if(id==90){color[0]=.45f;color[1]=.4f;color[2]=.35f;}
            afw_native_resource::Operation clear{afw_native_resource::Kind::ClearColor};clear.view=im.rtv.Get();clear.data=color;stream.Operation(c.Get(),rules,slots,clear);c->ClearRenderTargetView(im.rtv.Get(),color);}
    };
    std::map<ID3D11Buffer*,afw_compact_shader::Bytes> uploads;std::vector<Ptr<ID3D11Buffer>> buffers;
    auto buffer=[&](const void* data,UINT bytes,UINT bind){D3D11_BUFFER_DESC bd{};bd.ByteWidth=bytes;bd.BindFlags=bind;D3D11_SUBRESOURCE_DATA in{data};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&in,&b),"buffer");buffers.push_back(b);return b;};
    const std::array<UINT,8> copyData{0,0,w*2,h,0,0,0,0};auto copyCB=buffer(copyData.data(),sizeof(copyData),D3D11_BIND_CONSTANT_BUFFER);uploads[copyCB.Get()]={reinterpret_cast<const uint8_t*>(copyData.data()),reinterpret_cast<const uint8_t*>(copyData.data())+sizeof(copyData)};
    auto reader=[&](ID3D11Buffer* b)->const afw_compact_shader::Bytes*{auto i=uploads.find(b);return i==uploads.end()?nullptr:&i->second;};
    auto bindCopy=[&](){c->ClearState();c->CSSetShader(copyShader.Get(),nullptr,0);auto cb=copyCB.Get();c->CSSetConstantBuffers(0,1,&cb);auto s=images[1].texture.srv.Get();auto u=images[113].texture.uavs[0].Get();c->CSSetShaderResources(0,1,&s);c->CSSetUnorderedAccessViews(0,1,&u,nullptr);};
    JSON copyCommand={{"kind","Dispatch"},{"groups",{(2*w+7)/8,(h+7)/8,1}}};
    begin(171);bindCopy();Check(stream.CopyCompute(c.Get(),rules,slots,programs.at(copyHash),copyCommand,reader),"connected copy");c->Dispatch((2*w+7)/8,(h+7)/8,1);auto copyResult=stream.FlushCompute(c.Get());
    for(auto& r:copyResult["results"])Check(r["comparison"]["changedPixels"]==0,"native copy exact");
    // Distinct colors across the packed SSR image catch sampling the other
    // eye's UV domain. The connected scene copy is separately poisoned below.
    c->ClearState();std::vector<uint16_t> ssr(w*(h/2)*4);
    for(UINT y=0;y<h/2;++y)for(UINT x=0;x<w;++x){const auto i=(y*w+x)*4;ssr[i]=x<w/2?0x3000:0x3a00;ssr[i+1]=0x3400;ssr[i+2]=0x3000;ssr[i+3]=0x3c00;}
    c->UpdateSubresource(images[109].texture.texture.Get(),0,nullptr,ssr.data(),w*8,0);
    // Odd-width native bloom has a half-texel eye boundary. Distinct values
    // expose accidental local-UV sampling of this still-native input.
    std::vector<uint32_t> bloom(w*(h/2));
    for(UINT y=0;y<h/2;++y)for(UINT x=0;x<w;++x){UINT exponent=x<w/2?10:11;bloom[y*w+x]=(exponent<<6)|((9u<<6)<<11)|((8u<<5)<<22);}
    c->UpdateSubresource(images[24].texture.texture.Get(),0,nullptr,bloom.data(),w*4,0);
    // Different translucent UI in each eye over a connected world. Native
    // alpha blending must survive the compact target and final copy boundary.
    std::vector<uint8_t> uiPixels(2*w*h*4);
    for(UINT y=0;y<h;++y)for(UINT x=0;x<2*w;++x){const auto i=(y*2*w+x)*4;
        if(y>h/3&&(x%w)>w/4&&(x%w)<3*w/4){uiPixels[i]=x<w?90:20;uiPixels[i+1]=x<w?10:80;uiPixels[i+2]=30;uiPixels[i+3]=128;}}
    c->UpdateSubresource(images[14].texture.texture.Get(),0,nullptr,uiPixels.data(),2*w*4,0);
    auto savedCopy=afw_compact_trial::Scratch(d.Get(),images[113].texture.texture.Get());c->CopyResource(savedCopy.Get(),images[113].texture.texture.Get());
    struct Vertex{float x,y,z,w;uint16_t u,v;};const Vertex quad[]{{-1,-1,0,1,0,0x3c00},{-1,1,0,1,0,0},{1,1,0,1,0x3c00,0},{1,-1,0,1,0x3c00,0x3c00}};
    const uint16_t indices[]{0,1,2,0,2,3};auto vb=buffer(quad,sizeof(quad),D3D11_BIND_VERTEX_BUFFER),ib=buffer(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER);
    const D3D11_INPUT_ELEMENT_DESC elements[]{{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},{"TEXCOORD",0,DXGI_FORMAT_R16G16_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
    Ptr<ID3D11InputLayout> layout;auto& vp=programs.at(vertexHash);HR(d->CreateInputLayout(elements,2,vp.original.data(),vp.original.size(),&layout),"layout");std::array<afw_input_layout::Element,2> meta{};for(unsigned i=0;i<2;++i){strcpy_s(meta[i].semantic,elements[i].SemanticName);meta[i].format=elements[i].Format;meta[i].offset=elements[i].AlignedByteOffset;}HR(layout->SetPrivateData(afw_input_layout::Layout,sizeof(meta),meta.data()),"metadata");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");
    D3D11_DEPTH_STENCIL_DESC ds{};ds.DepthEnable=FALSE;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;ds.DepthFunc=D3D11_COMPARISON_ALWAYS;Ptr<ID3D11DepthStencilState> noDepth;HR(d->CreateDepthStencilState(&ds,&noDepth),"depth state");
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"sampler");
    JSON postResults=JSON::array();JSON draw={{"kind",0},{"instances",0},{"count",6},{"start",0},{"base",0},{"firstInstance",0}};
    JSON lastState;
    std::vector<std::string> stages{"fog_reflections","water_blend"};
    for(unsigned i=0;i<36;++i)stages.push_back("volumetric_composite");
    for(const char* pass:{"refraction","tonemap","tonemap","fullscreen_vr","ui_composite"})stages.push_back(pass);
    std::vector<Image> pressureImages;unsigned volumetricSamples=0,toneSamples=0,negatives=0;
    for(const auto& pass:stages){
        const auto found=std::find_if(programs.begin(),programs.end(),[&](const auto& item){return item.second.connectedRaster==pass;});Check(found!=programs.end(),"post program");
        const auto& hash=found->first;const auto& program=found->second;const bool water=program.connectedRaster=="water_blend",fog=pass=="fog_reflections",vl=pass=="volumetric_composite",refraction=pass=="refraction",tone=pass=="tonemap",final=pass=="fullscreen_vr",ui=pass=="ui_composite";
        const UINT exposureId=(toneSamples%2)?33:31;if(tone)++toneSamples;
        const UINT output=tone?41:refraction?2:(final||ui)?114:1;
        const UINT volumetricId=(volumetricSamples%2)?43:44;
        if(vl){
            Image image;image.texture=Tex(d.Get(),2*w,h,1,nullptr,DXGI_FORMAT_R16_FLOAT);HR(d->CreateRenderTargetView(image.texture.texture.Get(),nullptr,&image.rtv),"pressure image");
            const float light[]{.002f,0,0,1};c->ClearRenderTargetView(image.rtv.Get(),light);
            pressureImages.push_back(image);images[volumetricId]=image;++volumetricSamples;
            for(auto& slot:slots)if(slot.kind==afw_native_targets::Kind::Color&&slot.id==volumetricId)slot.texture=image.texture.texture;
        }
        if(water){float mask[]{0,0,1,1};afw_native_resource::Operation op{afw_native_resource::Kind::ClearColor};op.view=images[4].rtv.Get();op.data=mask;stream.Operation(c.Get(),rules,slots,op);c->ClearRenderTargetView(images[4].rtv.Get(),mask);}
        else if(fog) {const float poison[]{9,8,7,1};c->ClearRenderTargetView(images[113].rtv.Get(),poison);}
        if(pattern&&refraction){
            // An isolated post-stage experiment: install identical synthetic
            // scene inputs in native and compact images, after flushing the
            // prior chain. This is not evidence of scene producer correctness.
            c->ClearState();const float zero[4]{};
            afw_native_resource::Operation clear{afw_native_resource::Kind::ClearColor};clear.view=images[1].rtv.Get();clear.data=zero;
            stream.Operation(c.Get(),rules,slots,clear);
            std::vector<uint32_t> scene(2*w*h);std::vector<uint8_t> mask(2*w*h*4);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<2*w;++x){const auto i=y*2*w+x;
                const UINT value=(x*13+y*7)%63;
                scene[i]=((12u<<6)|value)|(((11u<<6)|((x+y)%63))<<11)|(((10u<<5)|(y%31))<<22);
                const bool active=activePattern&&x%w>w/5&&x%w<4*w/5&&y>h/4&&y<3*h/4;
                mask[i*4]=active?100:128;mask[i*4+1]=active?150:128;mask[i*4+2]=active?220:0;mask[i*4+3]=active?255:0;
            }
            c->UpdateSubresource(images[1].texture.texture.Get(),0,nullptr,scene.data(),2*w*4,0);
            c->UpdateSubresource(images[13].texture.texture.Get(),0,nullptr,mask.data(),2*w*4,0);
            clear.view=images[13].rtv.Get();stream.Operation(c.Get(),rules,slots,clear);
            for(unsigned eye=0;eye<2;++eye){
                c->UpdateSubresource(stream.Get(images[1].texture.texture.Get(),eye),0,nullptr,scene.data()+eye*w,2*w*4,0);
                c->UpdateSubresource(stream.Get(images[13].texture.texture.Get(),eye),0,nullptr,mask.data()+eye*w*4,2*w*4,0);
            }
        }
        c->ClearState();c->VSSetShader(ui?uiVS.Get():vs.Get(),nullptr,0);c->PSSetShader(pixels.at(hash).Get(),nullptr,0);c->IASetInputLayout(layout.Get());auto v=vb.Get();UINT stride=20,offset=0;c->IASetVertexBuffers(0,1,&v,&stride,&offset);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->RSSetState(raster.Get());D3D11_VIEWPORT viewport{0,0,float(w*2),float(h),0,1};c->RSSetViewports(1,&viewport);c->OMSetDepthStencilState(noDepth.Get(),0);
        ID3D11RenderTargetView* targets[]{images[output].rtv.Get(),images[89].rtv.Get()};c->OMSetRenderTargets(water?2:1,targets,(vl||refraction||ui)?nullptr:readDSV.Get());
        Ptr<ID3D11BlendState> additive;
        if(vl||ui){D3D11_BLEND_DESC bd{};auto& b=bd.RenderTarget[0];b.BlendEnable=TRUE;b.SrcBlend=D3D11_BLEND_ONE;b.DestBlend=ui?D3D11_BLEND_INV_SRC_ALPHA:D3D11_BLEND_ONE;b.BlendOp=D3D11_BLEND_OP_ADD;b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlendAlpha=D3D11_BLEND_ZERO;b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=15;HR(d->CreateBlendState(&bd,&additive),"additive blend");c->OMSetBlendState(additive.Get(),nullptr,~0u);}
        for(UINT slot=0;slot<7;++slot){auto raw=sampler.Get();c->PSSetSamplers(slot,1,&raw);}
        Ptr<ID3DBlob> blob;HR(D3DCreateBlob(program.original.size(),&blob),"blob");memcpy(blob->GetBufferPointer(),program.original.data(),program.original.size());auto constants=Defaults(blob.Get(),2*w,h);
        constants.Set("FogParam",F4{0,.05f,1,.5f});constants.Set("FogNearColor",F4{.25f,.3f,.4f,1});constants.Set("FogFarColor",F4{.7f,.8f,.9f,1});constants.Set("CameraNearFar",F4{1,1000});constants.Set("SSRParams",F4{1,2,1,0});constants.Set("NearFar_Menu_DistanceFactor",F4{1,1000,1,1});
        constants.Set("VolumetricLightingColor",F4{.1f,.2f,.3f,1});constants.Set("Param",F4{.5f,.8f,0,0});constants.Set("FrameParams",F4{1,0,0,0});constants.Set("Cinematic",F4{1,0,1,1});constants.Set("Tint",F4{1,1,1,0});
        if(activePattern)constants.Set("RefractionScale",F4{1});
        constants.Set("FullScreenColor",F4{.1f,.2f,.3f,.1f});constants.Set("Params0",F4{.2f,1,0,0});constants.Set("Params1",F4{1,.5f,20,1});constants.Set("UpsampleParams",F4{1,1,1,1});
        for(auto& cb:constants.cbs){auto b=buffer(cb.bytes.data(),UINT(cb.bytes.size()),D3D11_BIND_CONSTANT_BUFFER);uploads[b.Get()]=cb.bytes;auto raw=b.Get();c->PSSetConstantBuffers(cb.slot,1,&raw);}
        std::vector<std::pair<UINT,ID3D11ShaderResourceView*>> inputs=water?std::vector<std::pair<UINT,ID3D11ShaderResourceView*>>{{0,images[88].texture.srv.Get()},{1,images[90].texture.srv.Get()},{2,images[7].texture.srv.Get()},{3,depthSRV.Get()},{4,images[4].texture.srv.Get()}}:
            std::vector<std::pair<UINT,ID3D11ShaderResourceView*>>{{0,images[113].texture.srv.Get()},{2,depthSRV.Get()},{3,images[4].texture.srv.Get()},{6,images[109].texture.srv.Get()}};
        if(vl)inputs={{0,images[volumetricId].texture.srv.Get()}};
        if(ui)inputs={{0,images[14].texture.srv.Get()}};
        if(refraction)inputs={{0,images[1].texture.srv.Get()},{1,images[13].texture.srv.Get()}};
        if(tone)inputs={{0,images[24].texture.srv.Get()},{1,images[2].texture.srv.Get()},{2,images[exposureId].texture.srv.Get()}};
        if(final)inputs={{0,images[41].texture.srv.Get()}};
        JSON bindings=JSON::array();for(auto [slot,view]:inputs){c->PSSetShaderResources(slot,1,&view);bindings.push_back({{"slot",slot},{"type",2}});}
        JSON state={{"kind","raster"},{"vs",{{"sha256",ui?uiVertexHash:vertexHash},{"bindings",JSON::array()}}},{"ps",{{"sha256",hash},{"bindings",bindings}}}};lastState=state;
        auto beforeImage=afw_compact_trial::Scratch(d.Get(),images[output].texture.texture.Get());c->CopyResource(beforeImage.Get(),images[output].texture.texture.Get());
        Ptr<ID3D11Texture2D> savedInput;UINT connectedSource=refraction?1:tone?2:final?41:0;
        if(connectedSource){savedInput=afw_compact_trial::Scratch(d.Get(),images[connectedSource].texture.texture.Get());c->CopyResource(savedInput.Get(),images[connectedSource].texture.texture.Get());const float poison[]{9,8,7,1};c->ClearRenderTargetView(images[connectedSource].rtv.Get(),poison);}
        const auto before=stream.Report();stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);
        auto status=stream.Report();std::cout<<status.dump()<<'\n';Check(status["failures"]==before["failures"]&&status["fullscreenDraws"]==before["fullscreenDraws"].get<unsigned>()+1,"connected post draw");
        Ptr<ID3D11PixelShader> restored;c->PSGetShader(&restored,nullptr,nullptr);Check(restored==pixels.at(hash),"PS restored");D3D11_VIEWPORT after{};UINT count=1;c->RSGetViewports(&count,&after);Check(count==1&&!memcmp(&after,&viewport,sizeof(after)),"viewport restored");
        if(fog){ID3D11ShaderResourceView* nil=nullptr;c->PSSetShaderResources(0,1,&nil);c->CopyResource(images[113].texture.texture.Get(),savedCopy.Get());auto srv=images[113].texture.srv.Get();c->PSSetShaderResources(0,1,&srv);}
        if(savedInput){const UINT inputSlot=tone?1:0;ID3D11ShaderResourceView* nil=nullptr;c->PSSetShaderResources(inputSlot,1,&nil);c->CopyResource(images[connectedSource].texture.texture.Get(),savedInput.Get());auto srv=images[connectedSource].texture.srv.Get();c->PSSetShaderResources(inputSlot,1,&srv);}
        c->DrawIndexed(6,0,0);auto result=stream.FlushPost(c.Get());std::cout<<result.dump()<<'\n';
        if(fog||water||ui)Check(afw_compact_trial::SceneComparison::Compare(c.Get(),beforeImage.Get(),images[output].texture.texture.Get())["changedPixels"].get<unsigned>()>(ui?w*h/4:w*h),"real post effect exercised");
        for(const auto& r:result["results"]){Check(r["available"],"post output available");if(!pattern)Check(r["comparison"]["changedPixels"]==0,"post equals native");
            else if(pass=="refraction"){
                const auto& error=r["comparison"]["linearHDRDifference"];
                Check(error["nonfiniteChannels"]==0&&error["maxChannelAbsoluteError"].get<double>()<=1./128.,"bounded patterned refraction error");
            }else Check(r["comparison"]["maxByteDifference"].get<unsigned>()<=1,"bounded patterned downstream error");}
        if(tone){
            auto wrongExposure=images[32].texture.srv.Get();c->PSSetShaderResources(2,1,&wrongExposure);
            auto rejected=stream.Report()["fullscreenDraws"];stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);
            Check(stream.Report()["fullscreenDraws"]==rejected&&stream.Report()["failures"].contains("fullscreen_native_post_input"),"unregistered exposure rejected");++negatives;
            auto actualExposure=images[exposureId].texture.srv.Get();c->PSSetShaderResources(2,1,&actualExposure);
            stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);c->DrawIndexed(6,0,0);stream.FlushPost(c.Get());
            Check(stream.Valid(images[41].texture.texture.Get(),0),"tone overwrite recovers after rejected input");
        }
        Check(result["nativeSeedInputs"].size()==(water?2:tone?2:(final||refraction)?0:1),"only declared external inputs seeded");postResults.push_back(result);
    }
    Check(stream.Report()["retiredScratchImages"].get<unsigned>()>0,"scratch pressure must retire native seeds");
    Check(stream.Valid(images[1].texture.texture.Get(),0)&&stream.Valid(images[114].texture.texture.Get(),1),"retained chain survives pressure");
    auto bad=draw;bad["count"]=3;stream.Draw(c.Get(),rules,slots,programs,lastState,bad,reader);Check(!stream.Valid(images[114].texture.texture.Get(),0),"bad draw poisons output");++negatives;
    auto rejected=stream.Report()["fullscreenDraws"].get<unsigned>();
    stream.Draw(c.Get(),rules,slots,programs,lastState,draw,reader);
    Check(stream.Report()["fullscreenDraws"]==rejected&&stream.Report()["failures"].contains("fullscreen_destination_provenance"),"UI cannot rescue missing world provenance");++negatives;
    auto wrongUI=images[13].texture.srv.Get();c->PSSetShaderResources(0,1,&wrongUI);
    stream.Draw(c.Get(),rules,slots,programs,lastState,draw,reader);
    Check(stream.Report()["fullscreenDraws"]==rejected&&stream.Report()["failures"].contains("fullscreen_source_contract"),"UI must use registered UI source");++negatives;
    // A tracked refraction mask may not be replaced by its still-valid native
    // image when an unhandled producer has invalidated compact provenance.
    const auto maskProgram=std::find_if(programs.begin(),programs.end(),[](const auto& p){return p.second.connectedRaster=="refraction";});
    afw_native_resource::Operation maskPoison{afw_native_resource::Kind::Update};maskPoison.destination=images[13].texture.texture.Get();
    stream.Operation(c.Get(),rules,slots,maskPoison);
    c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(pixels.at(maskProgram->first).Get(),nullptr,0);
    auto refractionOutput=images[2].rtv.Get();c->OMSetRenderTargets(1,&refractionOutput,nullptr);c->OMSetBlendState(nullptr,nullptr,~0u);
    ID3D11ShaderResourceView* refractionInputs[]{images[1].texture.srv.Get(),images[13].texture.srv.Get()};c->PSSetShaderResources(0,2,refractionInputs);
    auto invalidState=lastState;invalidState["vs"]["sha256"]=vertexHash;invalidState["ps"]["sha256"]=maskProgram->first;
    invalidState["ps"]["bindings"]=JSON::array({{{"slot",0},{"type",2}},{{"slot",1},{"type",2}}});
    rejected=stream.Report()["fullscreenDraws"].get<unsigned>();const auto seedsBefore=stream.Report()["nativeColorInputSeeds"];
    stream.Draw(c.Get(),rules,slots,programs,invalidState,draw,reader);
    Check(stream.Report()["fullscreenDraws"]==rejected&&stream.Report()["nativeColorInputSeeds"]==seedsBefore&&
        stream.Report()["failures"].contains("color_input_provenance"),"invalid refraction mask cannot fall back to native");++negatives;
    begin(172);bindCopy();auto command=copyCommand;command["groups"][0]=1;Check(!stream.CopyCompute(c.Get(),rules,slots,programs.at(copyHash),command,reader),"bad copy coverage");++negatives;
    begin(173);bindCopy();Check(!stream.CopyCompute(c.Get(),rules,slots,programs.at(copyHash),copyCommand,[](ID3D11Buffer*)->const afw_compact_shader::Bytes*{return nullptr;}),"missing copy CPU upload");++negatives;
    begin(174);bindCopy();uploads[copyCB.Get()][0]=1;Check(!stream.CopyCompute(c.Get(),rules,slots,programs.at(copyHash),copyCommand,reader),"partial copy rejected");++negatives;
    c->ClearState();auto waterHistory=WaterHistoryFixture(d.Get(),c.Get(),programs);
    c->ClearState();for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> data(size);auto message=reinterpret_cast<D3D11_MESSAGE*>(data.data());info->GetMessage(i,message,&size);if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<message->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report={{"passed",true},{"patternedStageInput",pattern},{"activeRefraction",activePattern},{"width",w},{"connectedRefractionMaskTested",true},{"connectedPostChainTested",true},{"finalCompositionTested",true},{"uiBoundaryTested",true},{"alternatingExposureInputsTested",true},{"alternatingVolumetricInputsTested",true},{"finalSourcePoisonRejected",true},{"distinctBloomRegions",true},{"scratchPressureTested",true},{"nativeScenePoisonRejected",true},{"distinctSSRRegions",true},{"device",warp?"warp":"hardware"},{"negativeCases",negatives},{"debugWarnings",0},{"copy",copyResult},{"post",postResults}};report["waterHistory"]=waterHistory;std::ofstream(argv[3])<<report.dump(2)<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
