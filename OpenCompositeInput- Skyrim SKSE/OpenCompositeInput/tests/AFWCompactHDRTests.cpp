#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactSceneTrial.h"
#include "AFWNativeTerminalTests.h"
using afw_compact_trial::JSON;
using afw_compact_trial::Program;
using afw_compact_trial::Rules;
using afw_compact_trial::DepthStream;
using afw_compact_trial::Binary;
using afw_compact_trial::Parse;
using ByteVector=afw_compact_trial::Bytes;
using afw_compact_trial::Scratch;
using afw_compact_trial::SceneComparison;

static std::vector<uint32_t> Packed(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* image){
    D3D11_TEXTURE2D_DESC td{};image->GetDesc(&td);Check(td.Format==DXGI_FORMAT_R11G11B10_FLOAT,"packed format");
    td.BindFlags=td.MiscFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"staging");c->CopyResource(staging.Get(),image);
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"map");std::vector<uint32_t> data(td.Width*td.Height);
    for(UINT y=0;y<td.Height;++y)memcpy(data.data()+y*td.Width,static_cast<const uint8_t*>(m.pData)+y*m.RowPitch,td.Width*4);
    c->Unmap(staging.Get(),0);return data;
}
int main(int argc,char** argv)try{
    Check(argc==4||argc==5,"hardware|warp manifest report [eye-mask]");
    const afw_compact_work::Eyes selected(argc==5?std::stoul(argv[4]):3);Check(selected.Valid(),"valid eye mask");auto job=JSON::parse(Read(argv[2]));
    const bool bloom=job.value("connectedBloomFilters",false);
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");
    Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"queries");
    NativeTerminalTests(d.Get(),c.Get(),job);
    const std::string vertexHash="6a98eaf84e45d6caff2dea483e2d4f588b3dcdc4ed71afe674f90d6130437a47";
    std::map<std::string,Program> programs;std::map<std::string,std::string> hashes;std::map<std::string,Ptr<ID3D11PixelShader>> pixels;
    for(const auto& row:job["programs"]){
        const std::string hash=row["original"]["sha256"],role=row.value("connectedRaster",std::string());
        if(hash!=vertexHash&&!afw_compact_trial::HDRPass(role)&&!afw_compact_trial::BloomPass(role)&&role!="tonemap")continue;
        Program p;p.original=Binary(row["original"]);p.connectedRaster=role;p.probeRasterPhase=row.value("probeRasterPhase",false);
        afw_compact_shader::Key key;key.nativeCode=Parse(hash);key.sourceTree=Parse(job["sourceTree"]);key.compiler=Parse(job["compiler"]);
        key.recipe=Parse(row["recipe"]);key.stage=afw_compact_shader::Stage(row["stage"].get<UINT>());
        for(unsigned e=0;e<2;++e)p.cameras[e]={key,e,Binary(row["cameras"][e])};programs[hash]=p;hashes[role]=hash;
        if(!role.empty())HR(d->CreatePixelShader(p.original.data(),p.original.size(),nullptr,&pixels[role]),"PS");
    }
    Check(programs.size()==(bloom?8:6),"HDR programs");auto& vp=programs.at(vertexHash);Ptr<ID3D11VertexShader> vs;
    HR(d->CreateVertexShader(vp.original.data(),vp.original.size(),nullptr,&vs),"VS");
    JSON cases=JSON::array(),nativeCases=JSON::array();unsigned negatives=0,exposureCases=0;
    for(const auto* name:{"hdr_color","tonemap"}){
        const auto* contract=afw_compact_trial::FindPostContract(name);Check(contract,"source route contract");
        Check(afw_compact_trial::PostSourceTarget(*contract,1)&&afw_compact_trial::PostSourceTarget(*contract,2),"both native source routes");
        for(UINT target:{0u,3u,26u,88u}){Check(!afw_compact_trial::PostSourceTarget(*contract,target),"unrelated source rejected");++negatives;}
    }
    Check(!afw_compact_trial::HDRLink("hdr_color",1,27)&&!afw_compact_trial::HDRLink("hdr_color",3,26),"wrong HDR link rejected");negatives+=2;
    const bool exposureHistoryEnabled=job.value("connectedExposureHistory",false);
    for(bool native:{false,true})for(UINT w:{2045u,3647u})for(unsigned dynamic:{0u,1u})for(UINT sourceTarget:{1u,2u}){
        const UINT h=w==3647&&dynamic?3647:257,exposure=dynamic?33:31,previous=dynamic?31:33;
        Rules rules;rules.eyes=selected;rules.width=w*2;rules.height=h;rules.hdrReduction=true;rules.bloomFilters=bloom;
        struct Image{Texture t;Ptr<ID3D11RenderTargetView> rtv;UINT width,height;};std::map<UINT,Image> images;
        std::vector<afw_native_targets::Slot> slots;
        for(UINT id:{sourceTarget,22u,24u,26u,27u,28u,29u,30u,31u,33u,41u}){
            auto& im=images[id];im.width=w*2;im.height=h;if(id==24||id==22){im.width=w;im.height=h/2;if(bloom)Check(afw_compact_trial::BloomSize(w*2,h,id,im.width,im.height),"bloom shape");}
            if(id!=sourceTarget&&id!=22&&id!=24&&id!=41)Check(afw_compact_trial::HDRSize(w*2,h,id,im.width,im.height),"shape");
            const auto format=id==41?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_R11G11B10_FLOAT;
            im.t=Tex(d.Get(),im.width,im.height,1,nullptr,format);HR(d->CreateRenderTargetView(im.t.texture.Get(),nullptr,&im.rtv),"RTV");
            slots.push_back({afw_native_targets::Kind::Color,id,im.t.texture});rules.keys[{0,id}]=format;
        }
        D3D11_TEXTURE2D_DESC zd{};zd.Width=w*2;zd.Height=h;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;
        zd.Format=DXGI_FORMAT_R24G8_TYPELESS;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        Ptr<ID3D11Texture2D> depth;HR(d->CreateTexture2D(&zd,nullptr,&depth),"depth");
        D3D11_DEPTH_STENCIL_VIEW_DESC zv{};zv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;zv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        Ptr<ID3D11DepthStencilView> dsv;HR(d->CreateDepthStencilView(depth.Get(),&zv,&dsv),"DSV");
        slots.push_back({afw_native_targets::Kind::Depth,0,depth});rules.keys[{1,0}]=zd.Format;
        afw_compact_resources::Allocation allocation;
        Check(!rules.Resolve(slots,images[previous].t.texture.Get(),allocation),"material exposure stays native");++negatives;
        Check(rules.Resolve(slots,images[previous].t.texture.Get(),allocation,true),"scoped reduction allocation");
        auto badRules=rules;badRules.hdrReduction=false;
        Check(!badRules.Resolve(slots,images[previous].t.texture.Get(),allocation,true),"feature disabled rejects reduction");++negatives;
        afw_compact_trial::ExposureHistory exposureHistory;
        const bool ownedHistory=exposureHistoryEnabled&&dynamic;
        // Different eye/row values detect incorrect eye selection, unwanted
        // averaging and accidentally reading the poisoned stereo history.
        std::array<uint32_t,4> priorExposure{};
        for(UINT y=0;y<2;++y)for(UINT eye=0;eye<2;++eye)
            priorExposure[y*2+eye]=((13u+eye)<<6)|(y*23u)|(((12u<<6)|(eye*13u+y*17u))<<11)|(10u<<27);
        c->UpdateSubresource(images[previous].t.texture.Get(),0,nullptr,priorExposure.data(),8,0);
        if(ownedHistory){
            exposureHistory.Begin(10,w,h,selected);std::array<Ptr<ID3D11Texture2D>,2> produced;
            for(auto eye:selected){auto image=Tex(d.Get(),1,2,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
                const uint32_t data[]{priorExposure[eye],priorExposure[eye+2]};
                c->UpdateSubresource(image.texture.Get(),0,nullptr,data,4,0);produced[eye]=image.texture;}
            Check(exposureHistory.Commit(images[previous].t.texture.Get(),produced),"fixture prior exposure producer");
        }
        DepthStream stream;const std::array<UINT,1> retained{sourceTarget};c->ClearState();
        Check(stream.Begin(c.Get(),rules,slots,cases.size()+1,retained,true,nullptr,11,nullptr,
            exposureHistoryEnabled?&exposureHistory:nullptr),"begin");
        if(native)stream.EnableNativeHDRSampling();
        const bool terminalActive=native&&job.value("nativeTerminalSampling",false);
        if(terminalActive)stream.EnableNativeTerminalSampling();
        if(exposureHistoryEnabled){Check(!stream.CommitExposureHistory(),"unproduced exposure cannot commit");++negatives;
            // Restore the independently generated prior frame after exercising
            // commit failure, which deliberately drops any saved history.
            if(ownedHistory){exposureHistory.Reset();exposureHistory.Begin(10,w,h,selected);
                std::array<Ptr<ID3D11Texture2D>,2> produced;
                for(auto eye:selected){auto image=Tex(d.Get(),1,2,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
                    const uint32_t data[]{priorExposure[eye],priorExposure[eye+2]};
                    c->UpdateSubresource(image.texture.Get(),0,nullptr,data,4,0);produced[eye]=image.texture;}
                Check(exposureHistory.Commit(images[previous].t.texture.Get(),produced),"restore prior fixture");exposureHistory.Begin(11,w,h,selected);}
        }
        float z=.7f;afw_native_resource::Operation dz{afw_native_resource::Kind::ClearDepth};dz.view=dsv.Get();dz.data=&z;dz.flags=3;
        stream.Operation(c.Get(),rules,slots,dz);c->ClearDepthStencilView(dsv.Get(),3,z,0);
        const float zero[4]{};afw_native_resource::Operation clear{afw_native_resource::Kind::ClearColor};clear.view=images[sourceTarget].rtv.Get();clear.data=zero;stream.Operation(c.Get(),rules,slots,clear);
        // Prior exposure is initialized above and is independent of current color.
        std::vector<uint32_t> pattern(w*2*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<2*w;++x){UINT red=((x<w?11u:12u)<<6)|((x*13+y*7)%63);
            pattern[y*2*w+x]=red|(((10u<<6)|((x+y*5)%63))<<11)|(((9u<<5)|(y%31))<<22);}
        c->UpdateSubresource(images[sourceTarget].t.texture.Get(),0,nullptr,pattern.data(),2*w*4,0);
        std::array<Ptr<ID3D11Texture2D>,2> expected;
        for(auto eye:selected){auto compact=stream.Get(images[sourceTarget].t.texture.Get(),eye);
            Check(compact,"initial compact");c->UpdateSubresource(compact,0,nullptr,pattern.data()+eye*w,w*2*4,0);
            expected[eye]=Scratch(d.Get(),compact);c->CopyResource(expected[eye].Get(),compact);}
        std::map<UINT,std::array<Ptr<ID3D11Texture2D>,2>> oracleImages;oracleImages[sourceTarget]=expected;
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

        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
        Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
        Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"sampler");
        JSON stages=JSON::array();UINT source=sourceTarget;
        std::vector<UINT> outputs{26u,27u,28u,29u,30u,exposure};if(bloom){outputs.push_back(22);outputs.push_back(24);}
        for(UINT output:outputs){
            const bool filter=output==22||output==24;
            if(output==22)source=26;expected=oracleImages.at(source);
            const std::string role=output==22?"bloom_vertical":output==24?"bloom_horizontal":output==26?"hdr_color":output==27?"hdr_luminance":output==exposure?"hdr_adapt":"hdr_reduce";
            auto& program=programs.at(hashes.at(role));auto& input=images[source];auto& out=images[output];
            c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(pixels.at(role).Get(),nullptr,0);c->IASetInputLayout(layout.Get());
            auto rawVB=vb.Get();UINT stride=20,offset=0;c->IASetVertexBuffers(0,1,&rawVB,&stride,&offset);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->RSSetState(raster.Get());D3D11_VIEWPORT viewport{0,0,float(out.width),float(out.height),0,1};c->RSSetViewports(1,&viewport);
            auto rt=out.rtv.Get();c->OMSetRenderTargets(1,&rt,nullptr);auto rawSampler=sampler.Get();c->PSSetSamplers(0,1,&rawSampler);c->PSSetSamplers(1,1,&rawSampler);
            Ptr<ID3D11SamplerState> historySampler;
            if(role=="hdr_adapt"&&exposureHistoryEnabled){
                auto border=sd;border.AddressU=border.AddressV=D3D11_TEXTURE_ADDRESS_BORDER;
                border.BorderColor[0]=border.BorderColor[1]=border.BorderColor[2]=7.f;
                HR(d->CreateSamplerState(&border,&historySampler),"history border sampler");
                auto raw=historySampler.Get();c->PSSetSamplers(1,1,&raw);
            }
            ID3D11ShaderResourceView* views[]{input.t.srv.Get(),images[filter?exposure:previous].t.srv.Get()};c->PSSetShaderResources(0,(role=="hdr_adapt"||output==22)?2:1,views);
            Ptr<ID3DBlob> blob;HR(D3DCreateBlob(program.original.size(),&blob),"blob");memcpy(blob->GetBufferPointer(),program.original.data(),program.original.size());
            if(filter){
                std::array<F4,19> data{};data[0]={.1f,.5f,0,0};data[1]={float(dynamic),0,1.f/1.2f,1.2f};
                for(UINT i=0;i<15;++i)data[i+3]={output==24?(float(i)-7)/out.width:0,output==22?(float(i)-7)/out.height:0,1.f/15,0};
                auto b=buffer(data.data(),sizeof(data),D3D11_BIND_CONSTANT_BUFFER);uploads[b.Get()]=ByteVector(reinterpret_cast<uint8_t*>(data.data()),reinterpret_cast<uint8_t*>(data.data())+sizeof(data));
                auto raw=b.Get();c->PSSetConstantBuffers(2,1,&raw);
                std::array<F4,88> frame{};frame[85]=frame[86]={1,1,1,1};auto f=buffer(frame.data(),sizeof(frame),D3D11_BIND_CONSTANT_BUFFER);raw=f.Get();c->PSSetConstantBuffers(12,1,&raw);
            }
            auto constants=Defaults(blob.Get(),w*2,h);constants.Set("Flags",F4{output==26?float(dynamic):0,0,0,0});
            constants.Set("BlurScale",F4{1.f/input.width,1.f/input.height,0,0});constants.Set("Param",F4{0,0,.125f,.25f});
            constants.Set("DynamicResolutionParams1",F4{1,1,1,1});constants.Set("DynamicResolutionParams2",F4{1,1,1,1});
            std::array<F4,16> taps{};if(output==26||output==27){for(UINT i=0;i<4;++i)taps[i]={i%2?1.f:-1.f,i/2?1.f:-1.f,.25f,0};}
            else for(UINT i=0;i<16;++i)taps[i]={float(i%4)-1.5f,float(i/4)-1.5f,.0625f,0};
            constants.Set("BlurOffsets",taps.data(),sizeof(taps));
            Ptr<ID3D11Buffer> parameters;
            for(const auto& data:constants.cbs){auto b=buffer(data.bytes.data(),UINT(data.bytes.size()),D3D11_BIND_CONSTANT_BUFFER);uploads[b.Get()]=data.bytes;auto raw=b.Get();c->PSSetConstantBuffers(data.slot,1,&raw);if(data.slot==2)parameters=b;}
            if(filter)c->PSGetConstantBuffers(2,1,&parameters);
            JSON bindings=JSON::array({{{"slot",0},{"type",2}}});if(role=="hdr_adapt"||output==22)bindings.push_back({{"slot",1},{"type",2}});
            JSON state={{"kind","raster"},{"vs",{{"sha256",vertexHash},{"bindings",JSON::array()}}},{"ps",{{"sha256",hashes.at(role)},{"bindings",bindings}}}};
            JSON draw={{"kind",0},{"instances",0},{"count",6},{"start",0},{"base",0},{"firstInstance",0}};
            // Every native current-frame input is poisoned for the compact draw.
            auto saved=Scratch(d.Get(),input.t.texture.Get());c->CopyResource(saved.Get(),input.t.texture.Get());
            const float poison[]{9,8,7,1};c->ClearRenderTargetView(input.rtv.Get(),poison);
            if(role=="hdr_adapt"&&ownedHistory)c->ClearRenderTargetView(images[previous].rtv.Get(),poison);
            stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);
            if(role=="hdr_adapt"&&ownedHistory)c->UpdateSubresource(images[previous].t.texture.Get(),0,nullptr,priorExposure.data(),8,0);
            std::cout<<stream.Report().dump()<<'\n';Check(selected.All([&](auto e){return stream.Valid(out.t.texture.Get(),e);}),"HDR output produced");
            Ptr<ID3D11PixelShader> restored;c->PSGetShader(&restored,nullptr,nullptr);Check(restored==pixels.at(role),"PS restored");
            Ptr<ID3D11Buffer> restoredCB;c->PSGetConstantBuffers(2,1,&restoredCB);Check(restoredCB==parameters,"native parameters restored");
            D3D11_VIEWPORT after{};UINT count=1;c->RSGetViewports(&count,&after);Check(!memcmp(&viewport,&after,sizeof(after)),"viewport restored");
            c->CopyResource(input.t.texture.Get(),saved.Get());c->DrawIndexed(6,0,0);auto full=Scratch(d.Get(),out.t.texture.Get());c->CopyResource(full.Get(),out.t.texture.Get());
            auto result=stream.FlushPost(c.Get());Check(!result.is_null()&&result["success"],"stage success");
            Check(result["nativeSeedInputs"].size()==(role=="hdr_adapt"&&!ownedHistory?1u:0u),"exposure history source contract");
            if(role=="hdr_adapt"&&exposureHistoryEnabled){
                Ptr<ID3D11SamplerState> restoredSampler;c->PSGetSamplers(1,1,&restoredSampler);
                Check(restoredSampler==historySampler,"history sampler restored exactly");
                Check(result["exposureSampling"][1]["boundaryAdjusted"],"history boundary clamp applied");
                Check(stream.Report()["exposureHistoryImports"]==(ownedHistory?1u:0u),"owned exposure import count");
                const auto& inputs=result[ownedHistory?"connectedInputs":"nativeSeedInputs"];
                Check(std::any_of(inputs.begin(),inputs.end(),[&](const JSON& i){return i.value("target",0u)==previous&&
                    i.value("domain",std::string())==(ownedHistory?"previous_compact_exposure":"initial_native_exposure_bootstrap");}),"exposure history provenance label");
            }
            if(native){
                stages.push_back({{"source",source},{"output",output},{"native",result}});
                for(auto eye:selected)expected[eye]=stream.Get(out.t.texture.Get(),eye);
                oracleImages[output]=expected;source=output;continue;
            }
            // Independent oracle: execute the original unmodified shader on a
            // full viewport. Extend each eye's previous ORACLE image over the
            // other half, so hardware sampling reproduces a single-eye clamp.
            // Candidate results are never fed to this reference chain.
            JSON eyes=JSON::array();
            for(auto eye:selected){auto packed=Packed(d.Get(),c.Get(),expected[eye].Get());const UINT cw=(input.width+1)/2,origin=eye*(input.width/2);
                std::vector<uint32_t> extended(input.width*input.height);
                for(UINT y=0;y<input.height;++y)for(UINT x=0;x<input.width;++x)extended[y*input.width+x]=packed[y*cw+std::clamp(int(x)-int(origin),0,int(cw)-1)];
                c->UpdateSubresource(input.t.texture.Get(),0,nullptr,extended.data(),input.width*4,0);c->DrawIndexed(6,0,0);
                auto compact=stream.Get(out.t.texture.Get(),eye);auto next=Scratch(d.Get(),compact);
                Check(afw_compact_trial::Crop(c.Get(),out.t.texture.Get(),next.Get(),eye,true),"oracle crop");
                auto comparison=SceneComparison::Compare(c.Get(),next.Get(),compact);std::cout<<comparison.dump()<<'\n';
                auto numeric=comparison["linearHDRDifference"];
                Check(comparison["available"]&&numeric["nonfiniteChannels"]==0&&numeric["maxChannelAbsoluteError"].get<double>()<=.00390625,"HDR matches independent native oracle");
                eyes.push_back({{"eye",eye},{"comparison",comparison}});expected[eye]=next;
            }
            c->CopyResource(input.t.texture.Get(),saved.Get());c->CopyResource(out.t.texture.Get(),full.Get());
            if(filter){
                auto data=uploads.at(parameters.Get());uploads.erase(parameters.Get());
                stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);Check(!stream.Valid(out.t.texture.Get(),selected.First()),"missing CPU contents rejected");++negatives;
                uploads[parameters.Get()]=data;
                auto wrong=rules;wrong.width+=8;stream.Draw(c.Get(),wrong,slots,programs,state,draw,reader);
                Check(!stream.Valid(out.t.texture.Get(),selected.First()),"wrong bloom geometry rejected");++negatives;
                D3D11_SAMPLER_DESC wrap=sd;wrap.AddressU=D3D11_TEXTURE_ADDRESS_WRAP;Ptr<ID3D11SamplerState> wrapSampler;
                HR(d->CreateSamplerState(&wrap,&wrapSampler),"wrap sampler");auto raw=wrapSampler.Get();c->PSSetSamplers(0,1,&raw);
                stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);Check(!stream.Valid(out.t.texture.Get(),selected.First()),"bloom wrap rejected");++negatives;
                raw=sampler.Get();c->PSSetSamplers(0,1,&raw);
            }
            // Bad constants and non-full draws cannot publish a valid output.
            auto bytes=uploads[parameters.Get()];float invalid=filter?std::numeric_limits<float>::quiet_NaN():1;memcpy(uploads[parameters.Get()].data()+(filter?0:96),&invalid,4);
            stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);Check(!stream.Valid(out.t.texture.Get(),selected.First()),"wrong input dimensions rejected");++negatives;
            uploads[parameters.Get()]=bytes;auto partial=draw;partial["count"]=3;stream.Draw(c.Get(),rules,slots,programs,state,partial,reader);
            Check(!stream.Valid(out.t.texture.Get(),selected.First()),"partial draw rejected");++negatives;
            stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);Check(stream.Valid(out.t.texture.Get(),selected.First()),"full overwrite recovers");stream.FlushPost(c.Get());
            stages.push_back({{"source",source},{"output",output},{"native",result},{"oracle",eyes}});oracleImages[output]=expected;source=output;
        }
        // The final tone mapper must consume owned exposure, not silently
        // return to native exposure after the new reduction chain.
        c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(pixels.at("tonemap").Get(),nullptr,0);
        c->IASetInputLayout(layout.Get());auto rawVB=vb.Get();UINT stride=20,offset=0;c->IASetVertexBuffers(0,1,&rawVB,&stride,&offset);
        c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->RSSetState(raster.Get());D3D11_VIEWPORT viewport{0,0,float(2*w),float(h),0,1};c->RSSetViewports(1,&viewport);
        D3D11_DEPTH_STENCIL_DESC nd{};nd.DepthFunc=D3D11_COMPARISON_ALWAYS;Ptr<ID3D11DepthStencilState> noDepth;
        HR(d->CreateDepthStencilState(&nd,&noDepth),"no depth");c->OMSetDepthStencilState(noDepth.Get(),0);
        auto rt=images[41].rtv.Get();c->OMSetRenderTargets(1,&rt,dsv.Get());
        for(UINT i=0;i<3;++i){auto raw=sampler.Get();c->PSSetSamplers(i,1,&raw);}
        if(!bloom)c->ClearRenderTargetView(images[24].rtv.Get(),zero);c->ClearRenderTargetView(images[41].rtv.Get(),zero);
        ID3D11ShaderResourceView* toneInputs[]{images[24].t.srv.Get(),images[sourceTarget].t.srv.Get(),images[exposure].t.srv.Get()};c->PSSetShaderResources(0,3,toneInputs);
        auto& tone=programs.at(hashes.at("tonemap"));Ptr<ID3DBlob> blob;HR(D3DCreateBlob(tone.original.size(),&blob),"tone blob");memcpy(blob->GetBufferPointer(),tone.original.data(),tone.original.size());
        auto constants=Defaults(blob.Get(),2*w,h);constants.Set("Param",F4{.5f,.8f,0,0});constants.Set("FrameParams",F4{1,0,0,0});constants.Set("Cinematic",F4{1,0,1,1});constants.Set("Tint",F4{1,1,1,0});
        for(const auto& data:constants.cbs){auto b=buffer(data.bytes.data(),UINT(data.bytes.size()),D3D11_BIND_CONSTANT_BUFFER);uploads[b.Get()]=data.bytes;auto raw=b.Get();c->PSSetConstantBuffers(data.slot,1,&raw);}
        JSON bindings=JSON::array();for(UINT i=0;i<3;++i)bindings.push_back({{"slot",i},{"type",2}});
        JSON state={{"kind","raster"},{"vs",{{"sha256",vertexHash},{"bindings",JSON::array()}}},{"ps",{{"sha256",hashes.at("tonemap")},{"bindings",bindings}}}};
        JSON draw={{"kind",0},{"instances",0},{"count",6},{"start",0},{"base",0},{"firstInstance",0}};
        stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);auto toneResult=stream.FlushPost(c.Get());
        Check(!toneResult.is_null()&&toneResult["success"]&&toneResult["nativeSeedInputs"].size()==(bloom?0:1),"only bloom native at tone boundary");
        std::array<Ptr<ID3D11Texture2D>,2> savedTone;
        for(auto e:selected){auto compact=stream.Get(images[41].t.texture.Get(),e);Check(compact,"tone output");savedTone[e]=Scratch(d.Get(),compact);c->CopyResource(savedTone[e].Get(),compact);}
        JSON toneOracle=JSON::array();
        if(native){
            auto audit=stream.FinishHDRBatch(c.Get());
            Check(audit["report"]["failure"]==""&&audit["producer"]["report"]["failure"]=="","native HDR owners succeed");
            const auto& repeated=audit["repeat"];
            Check(!repeated["failed"]&&!repeated["unfinished"]&&repeated["stages"].size()==(bloom?8:6),"HDR repeat stage coverage");
            Check(repeated["readbackBytes"].get<uint64_t>()<=repeated["readbackBudget"].get<uint64_t>(),"aggregate HDR repeat budget");
            for(const auto& stage:repeated["stages"]){
                for(const auto* phase:{"afterControl","afterValidation","afterProducer","afterRepeat"})
                    Check(stage["states"][phase]["available"]&&stage["states"][phase]["identical"],"HDR original graphics state restored");
                Check(stage["inputs"]["available"]&&!stage["inputs"]["results"].empty(),"HDR repeat input coverage");
                for(const auto& row:stage["inputs"]["results"])Check(row["comparison"]["changedBytes"]==0,"HDR repeat input exact");
                Check(stage["earlierReference"].size()==selected.Size()&&stage["results"].size()==1,"HDR repeated outputs present");
                for(const auto& row:stage["earlierReference"])Check(row["available"]&&row["comparison"]["changedBytes"]==0,"HDR repeated original exact");
                for(const auto& row:stage["results"][0]["results"])Check(row["available"]&&row["comparison"]["changedBytes"]==0,"HDR repeated producer exact");
            }
            Check(audit["results"].size()==(bloom?8:6),"native HDR complete stage count");
            for(const auto& stage:audit["results"]){Check(stage["captured"]&&stage["results"].size()==selected.Size(),"HDR both eyes captured");
                for(const auto& eye:stage["results"]){
                    if(!eye["available"]||eye["comparison"]["changedBytes"]!=0)std::cerr<<"HDR control mismatch "<<stage["stage"]<<" eye "<<eye["eye"]<<'\n';
                    Check(eye["available"]&&eye["comparison"]["changedBytes"]==0,"HDR exact matched inputs");}}
            nativeCases.push_back({{"eyeWidth",w},{"height",h},{"dynamic",dynamic},{"sourceTarget",sourceTarget},{"audit",audit}});
        }
        if(bloom&&!native){
            // Feed the native shader independent extended oracle images. This
            // checks the terminal compact-bloom UV mapping, not just provenance.
            auto bloomSaved=Scratch(d.Get(),images[24].t.texture.Get());c->CopyResource(bloomSaved.Get(),images[24].t.texture.Get());
            auto exposureSaved=Scratch(d.Get(),images[exposure].t.texture.Get());c->CopyResource(exposureSaved.Get(),images[exposure].t.texture.Get());
            for(auto eye:selected){
                for(UINT id:{24u,exposure}){auto& im=images[id];auto data=Packed(d.Get(),c.Get(),oracleImages.at(id)[eye].Get());
                    const UINT cw=(im.width+1)/2,origin=eye*(im.width/2);std::vector<uint32_t> full(im.width*im.height);
                    for(UINT y=0;y<im.height;++y)for(UINT x=0;x<im.width;++x)full[y*im.width+x]=data[y*cw+std::clamp(int(x)-int(origin),0,int(cw)-1)];
                    c->UpdateSubresource(im.t.texture.Get(),0,nullptr,full.data(),im.width*4,0);
                }
                c->DrawIndexed(6,0,0);auto oracle=Scratch(d.Get(),savedTone[eye].Get());
                Check(afw_compact_trial::Crop(c.Get(),images[41].t.texture.Get(),oracle.Get(),eye),"tone oracle crop");
                auto comparison=SceneComparison::Compare(c.Get(),oracle.Get(),savedTone[eye].Get());
                std::cout<<"TONE ORACLE "<<comparison.dump()<<'\n';
                Check(comparison["available"]&&comparison["maxByteDifference"].get<unsigned>()<=1,"compact bloom tonemap matches native oracle");
                toneOracle.push_back(comparison);
            }
            c->CopyResource(images[24].t.texture.Get(),bloomSaved.Get());c->CopyResource(images[exposure].t.texture.Get(),exposureSaved.Get());
        }
        if(terminalActive){auto terminal=stream.FinishTerminalBatch(c.Get());Check(terminal["results"].size()==1,"integrated tone captured");
            for(const auto& r:terminal["results"][0]["results"])Check(r["available"]&&r["comparison"]["changedBytes"]==0,"integrated tone exact");
            const auto& repeat=terminal["repeat"];
            for(const auto* phase:{"afterControl","afterValidation","afterProducer","afterRepeat"})
                Check(repeat["states"][phase]["available"]&&repeat["states"][phase]["identical"],"integrated original state restored");
            Check(repeat["inputs"]["available"]&&!repeat["inputs"]["results"].empty(),"integrated tone input audit");
            for(const auto& r:repeat["inputs"]["results"])Check(r["comparison"]["changedBytes"]==0,"integrated tone input equality");
            Check(repeat["earlierReference"].size()==selected.Size()&&repeat["results"].size()==1,"integrated repeat coverage");
            for(const auto& r:repeat["earlierReference"])Check(r["available"]&&r["comparison"]["changedBytes"]==0,"integrated repeated original exact");
            for(const auto& r:repeat["results"][0]["results"])Check(r["available"]&&r["comparison"]["changedBytes"]==0,"integrated repeat producer exact");}
        if(!terminalActive){
        const float poisonExposure[]{20,1,10,1};c->ClearRenderTargetView(images[exposure].rtv.Get(),poisonExposure);
        if(bloom)c->ClearRenderTargetView(images[24].rtv.Get(),poisonExposure);
        stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);Check(!stream.FlushPost(c.Get()).is_null(),"tone repeat");
        for(auto e:selected)Check(SceneComparison::Compare(c.Get(),savedTone[e].Get(),stream.Get(images[41].t.texture.Get(),e))["changedPixels"]==0,"native exposure poison has no effect");
        if(bloom){
            // Positive control: prove the compact bloom image participates in
            // visible output, rather than passing poison tests by ignoring it.
            const float bright[]{2.f,.75f,.25f,1};
            for(auto eye:selected){Ptr<ID3D11RenderTargetView> view;
                HR(d->CreateRenderTargetView(stream.Get(images[24].t.texture.Get(),eye),nullptr,&view),"owned bloom RTV");
                c->ClearRenderTargetView(view.Get(),bright);}
            stream.Draw(c.Get(),rules,slots,programs,state,draw,reader);Check(!stream.FlushPost(c.Get()).is_null(),"tone positive control");
            for(auto eye:selected)Check(SceneComparison::Compare(c.Get(),savedTone[eye].Get(),stream.Get(images[41].t.texture.Get(),eye))["changedPixels"].get<unsigned>()>w*h/2,"owned bloom affects output");
        }
        }
        if(exposureHistoryEnabled){
            std::array<std::vector<uint32_t>,2> current;
            for(auto eye:selected)current[eye]=Packed(d.Get(),c.Get(),stream.Get(images[exposure].t.texture.Get(),eye));
            Check(stream.CommitExposureHistory(),"adapted exposure commits");exposureHistory.Begin(12,w,h,selected);
            Check(!exposureHistory.Bootstrap()&&exposureHistory.Matches(images[exposure].t.texture.Get()),"ping-pong output is next history");
            Check(!exposureHistory.Matches(images[previous].t.texture.Get()),"old history allocation rejected");++negatives;
            Check(!exposureHistory.Import(c.Get(),images[exposure].t.texture.Get(),0,images[exposure].t.texture.Get()),"stereo destination rejected");++negatives;
            for(auto eye:selected){auto destination=Tex(d.Get(),1,2,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
                Check(exposureHistory.Import(c.Get(),images[exposure].t.texture.Get(),eye,destination.texture.Get()),"next exposure imports");
                Check(Packed(d.Get(),c.Get(),destination.texture.Get())==current[eye],"next history exact current eye");}
            exposureHistory.Begin(12,w+2,h,selected);Check(!exposureHistory.Bootstrap()&&!exposureHistory.Matches(images[exposure].t.texture.Get()),"resolution change invalidates history");++negatives;
            exposureHistory.Begin(14,w,h,selected);Check(!exposureHistory.Bootstrap()&&!exposureHistory.Matches(images[exposure].t.texture.Get()),"history gap rejected");++negatives;
            exposureHistory.Reset();exposureHistory.Begin(20,w,h,selected);Check(exposureHistory.Bootstrap(),"scene reset permits bootstrap");if(!native)++exposureCases;
        }
        if(!native)cases.push_back({{"eyeWidth",w},{"dynamic",dynamic},{"sourceTarget",sourceTarget},{"exposure",exposure},{"stages",stages},{"toneOracle",toneOracle}});c->ClearState();stream.Reset();
    }
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> data(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());info->GetMessage(i,m,&n);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"no D3D warnings");std::ofstream(argv[3])<<JSON({{"passed",true},{"activeEyeMask",selected.Mask()},{"device",argv[1]},{"debugWarnings",warnings},
        {"nativeHDRRepeatTested",true},{"nativeTerminalRepeatTested",true},{"nativeTerminalTested",true},{"nativeTerminalIntegrated",job.value("nativeTerminalSampling",false)},{"nativeHDRTested",true},{"nativeCases",nativeCases},{"cases",cases},{"negativeCases",negatives},{"exposureHistoryCases",exposureCases},{"nativeIntermediatePoisoned",true},{"independentNativeOracle",true},{"tonemapUsesOwnedExposure",true},{"connectedBloomTested",bloom},{"tonemapUsesOwnedBloom",bloom},{"ownedBloomPositiveControl",bloom}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
