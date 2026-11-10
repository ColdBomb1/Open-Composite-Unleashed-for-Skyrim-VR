#include "AFWCompactFeatureFixture.h"
#include <nlohmann/json.hpp>
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePlayerMask.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePlayerFrame.h"
#include "../src/AFWFinishedFramePlayer.h"
#include "../src/AFWFinishedFrameWarp.h"
using JSON=nlohmann::json;
namespace fp=afw_finished_player;
namespace fw=afw_finished_world;
using ByteVector=std::vector<uint8_t>;
static ByteVector Load(const JSON& file){auto text=Read(afw_compact_shader::LongPath(file.at("path").get<std::string>()));
    ByteVector bytes(text.begin(),text.end());afw_compact_shader::Digest hash{};
    Check(afw_compact_shader::Hash(bytes,hash)&&afw_compact_shader::Hex(hash)==file.at("sha256").get<std::string>(),"fixture digest");return bytes;}
static fw::Plane Image(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,const ByteVector& bytes){
    Check(bytes.size()==size_t(w)*h*4,"image bytes");D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;
    td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=format;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{bytes.data(),w*4};fw::Plane p;HR(d->CreateTexture2D(&td,&init,&p.texture),"image");
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=format==DXGI_FORMAT_R24G8_TYPELESS?DXGI_FORMAT_R24_UNORM_X8_TYPELESS:format;
    sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;HR(d->CreateShaderResourceView(p.texture.Get(),&sv,&p.srv),"image SRV");return p;}
static ByteVector Pixels(ID3D11Device* d,ID3D11DeviceContext* c,const fw::Plane* image,UINT bpp){
    Check(image!=nullptr,"missing image");D3D11_TEXTURE2D_DESC td{};image->texture->GetDesc(&td);td.BindFlags=0;
    td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"staging");
    c->CopyResource(staging.Get(),image->texture.Get());D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"map");
    ByteVector bytes(size_t(td.Width)*td.Height*bpp);for(UINT y=0;y<td.Height;++y)memcpy(bytes.data()+size_t(y)*td.Width*bpp,static_cast<const char*>(m.pData)+y*m.RowPitch,size_t(td.Width)*bpp);c->Unmap(staging.Get(),0);return bytes;}
static void Save(const std::filesystem::path& file,const ByteVector& bytes){std::ofstream f(file,std::ios::binary);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());Check(bool(f),"write");}
static fw::Camera Camera(const JSON& j,UINT w,UINT h,UINT frame){fw::Camera c;
    c.view=j.at("view").get<decltype(c.view)>();c.vp=j.at("vp").get<decltype(c.vp)>();c.previousVP=j.at("previousVP").get<decltype(c.previousVP)>();
    c.origin=j.at("origin").get<decltype(c.origin)>();c.previousOrigin=j.at("previousOrigin").get<decltype(c.previousOrigin)>();
    c.renderFov=c.displayFov=j.at("renderFov").get<decltype(c.renderFov)>();c.sourceWidth=w;c.sourceHeight=h;c.crop={0,0,w,h};
    c.eye=j.at("eye");c.sequence=frame;c.generation=c.sceneEpoch=1;c.displayTime=int64_t(frame)*1000000;return c;}
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp job output");const auto job=JSON::parse(Read(argv[2]));const std::filesystem::path out=argv[3];std::filesystem::create_directories(out);
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug");
    if(job.contains("compileSource")){
        auto root=std::filesystem::path(job.at("compileSource").get<std::string>());JSON manifest=JSON::array();
        for(auto [file,name,profile]:{std::array<const char*,3>{"player-geometry-stream.hlsl","vertex","vs_5_0"},
            {"player-geometry-mask.hlsl","mask","ps_5_0"},{"player-geometry-color.hlsl","color","ps_5_0"},{"player-geometry-composite.hlsl","compose","cs_5_0"},{"world-background.hlsl","background","cs_5_0"}}){
            auto text=Read(root/(job.value("diagnostic",false)&&std::string(name)=="color"?"player-geometry-diagnostics.hlsl":file));Ptr<ID3DBlob> code,error;
            std::vector<D3D_SHADER_MACRO> macros{{"AFW_COMPOSE_UI","1"},{"AFW_WORLD_BACKGROUND","1"},{"AFW_REPAIR_GAPS","1"}};
            if(job.value("playerDepthRanges",false))macros.push_back({"AFW_PLAYER_DEPTH_RANGES","1"});macros.push_back({nullptr,nullptr});
            Includes inc;inc.native=root;auto hr=D3DCompile(text.data(),text.size(),file,macros.data(),&inc,"Main",profile,D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_PACK_MATRIX_ROW_MAJOR|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
            if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr,"compile player");
            auto bytes=Bytes(code.Get());ByteVector owned(bytes.begin(),bytes.end());auto path=std::filesystem::absolute(out/(std::string(name)+".dxbc"));Save(path,owned);
            afw_compact_shader::Digest hash{};Check(afw_compact_shader::Hash(owned,hash),"hash");manifest.push_back({{"entry",name},{"path",path.string()},{"sha256",afw_compact_shader::Hex(hash)}});
        }std::ofstream(out/"programs.json")<<manifest.dump(2);return 0;
    }
    std::array<ByteVector,4> code;for(unsigned i=0;i<4;++i)code[i]=Load(job.at("programs").at(i));
    ByteVector background;if(job.at("programs").size()>4)background=Load(job.at("programs").at(4));
    fp::Programs programs{{code[0].data(),code[0].size()},{code[2].data(),code[2].size()},{code[3].data(),code[3].size()},{background.data(),background.size()}};
    afw_compact_trial::FinishedFramePlayer combined;combined.Enable(code,background);
    afw_compact_trial::FinishedFrameWarp worldConsumer;std::array<ByteVector,4> worldCode;
    for(unsigned i=0;i<4;++i)worldCode[i]=Load(job.at("worldPrograms").at(i));worldConsumer.Enable(std::move(worldCode));
    const char* captureSource=R"(struct V{float4 current:POSITION1;float4 previous:POSITION2;};
        struct O{float4 screen:SV_Position;float4 current:POSITION1;float4 previous:POSITION2;};
        O main(V v){O o;o.screen=float4(0,0,.5,1);o.current=v.current;o.previous=v.previous;return o;})";
    Ptr<ID3DBlob> captureCode,captureError;HR(D3DCompile(captureSource,strlen(captureSource),"retained-replay",nullptr,nullptr,"main","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&captureCode,&captureError),"capture shader");
    Ptr<ID3D11VertexShader> captureVS;HR(d->CreateVertexShader(captureCode->GetBufferPointer(),captureCode->GetBufferSize(),nullptr,&captureVS),"capture VS");
    const D3D11_INPUT_ELEMENT_DESC captureElements[]{{"POSITION",1,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},{"POSITION",2,DXGI_FORMAT_R32G32B32A32_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
    Ptr<ID3D11InputLayout> captureLayout;HR(d->CreateInputLayout(captureElements,2,captureCode->GetBufferPointer(),captureCode->GetBufferSize(),&captureLayout),"capture layout");
    auto captureSpan=Bytes(captureCode.Get());ByteVector captureBytes(captureSpan.begin(),captureSpan.end());
    fw::Plane previousColor,previousDepth;fp::Mask previousMask;fw::Camera previousCamera;bool havePrevious=false;JSON results=JSON::array();
    for(const auto& f:job.at("frames")){
        const UINT w=f.at("width"),h=f.at("height"),frame=f.at("frame"),eye=f.at("eye");auto prefix=std::to_string(frame)+"-eye"+std::to_string(eye);
        auto sourceBytes=Load(f.at("world"));auto color=Image(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,sourceBytes);
        auto depth=Image(d.Get(),w,h,DXGI_FORMAT_R24G8_TYPELESS,Load(f.at("depth")));
        auto world=Image(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,Load(f.at("warpColor")));
        auto worldDepth=Image(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT,Load(f.at("warpDepth")));
        auto positions=Load(f.at("geometry"));D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(positions.size());bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;bd.Usage=D3D11_USAGE_IMMUTABLE;
        D3D11_SUBRESOURCE_DATA initial{positions.data()};Ptr<ID3D11Buffer> vertices;HR(d->CreateBuffer(&bd,&initial,&vertices),"vertices");
        std::vector<fp::Draw> draws;std::vector<Ptr<ID3D11RasterizerState>> rasterStates;
        for(const auto& r:f.at("ranges")){D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_MODE(r.at("cullMode").get<UINT>());
            rd.FrontCounterClockwise=r.at("frontCounterClockwise");rd.DepthClipEnable=r.at("depthClip");Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");
            draws.push_back({vertices.Get(),raster.Get(),r.at("first").get<UINT>()*32,r.at("count"),r.at("minDepth"),r.at("maxDepth")});rasterStates.push_back(raster);}
        const std::array<float,2> cameraRange{f.at("minDepth"),f.at("maxDepth")};
        const auto real=afw_compact_trial::FinishedFramePlayer::GeometryCamera(Camera(f.at("cameras").at(eye),w,h,frame),cameraRange),
            target=afw_compact_trial::FinishedFramePlayer::GeometryCamera(Camera(f.at("cameras").at(1-eye),w,h,frame),cameraRange);
        fp::Projection projection{};for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)projection.values[y*4+x]=real.vp[x*4+y];
        fp::Mask mask;Check(mask.Prepare(d.Get(),programs.vertex,{code[1].data(),code[1].size()},w,h),"mask prepare");
        D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE,0};Ptr<ID3D11Predicate> predicate;HR(d->CreatePredicate(&q,&predicate),"predicate");
        c->Begin(predicate.Get());c->End(predicate.Get());c->SetPredication(predicate.Get(),TRUE);c->VSSetShader(captureVS.Get(),nullptr,0);
        Check(mask.Execute(projection,draws.data(),UINT(draws.size()),depth.srv.Get()),mask.Failure());
        Ptr<ID3D11Predicate> after;BOOL predValue=FALSE;c->GetPredication(&after,&predValue);Ptr<ID3D11VertexShader> afterVS;c->VSGetShader(&afterVS,nullptr,nullptr);
        Check(after==predicate&&predValue&&afterVS==captureVS,"mask failed to restore caller state");c->ClearState();
        auto maskBytes=Pixels(d.Get(),c.Get(),mask.Image(),1);
        Save(out/(prefix+"-mask.bin"),maskBytes);Save(out/(prefix+"-mask-depth.bin"),Pixels(d.Get(),c.Get(),mask.Depth(),4));
        const auto masked=std::count_if(maskBytes.begin(),maskBytes.end(),[](uint8_t v){return v!=0;});Check(masked>0,"empty player mask");
        Check(Pixels(d.Get(),c.Get(),&depth,4)==Load(f.at("depth")),"mask modified source depth");
        Check(!mask.Execute(projection,draws.data(),UINT(draws.size()),mask.Depth()->srv.Get())&&!mask.Image(),"mask source alias accepted");
        auto bad=draws;bad[0].count=UINT_MAX;Check(!mask.Execute(projection,bad.data(),UINT(bad.size()),depth.srv.Get())&&!mask.Image(),"mask invalid draw exposed output");
        ByteVector wrongBytes(size_t(w)*h*4);float negative=-1;for(size_t p=0;p<wrongBytes.size();p+=4)memcpy(wrongBytes.data()+p,&negative,4);
        auto wrong=Image(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT,wrongBytes);
        Check(mask.Execute(projection,draws.data(),UINT(draws.size()),wrong.srv.Get()),"occluded mask execution");
        auto empty=Pixels(d.Get(),c.Get(),mask.Image(),1);Check(std::all_of(empty.begin(),empty.end(),[](auto v){return v==0;}),"occluded geometry entered mask");
        Check(mask.Execute(projection,nullptr,0,depth.srv.Get()),"empty player frame failed");empty=Pixels(d.Get(),c.Get(),mask.Image(),1);
        Check(std::all_of(empty.begin(),empty.end(),[](auto v){return v==0;}),"previous player mask survived empty frame");
        Check(mask.Execute(projection,draws.data(),UINT(draws.size()),depth.srv.Get()),"mask recovery");
        Check(Pixels(d.Get(),c.Get(),mask.Image(),1)==maskBytes,"mask recovery differs");
        fp::Player player;Check(player.Prepare(d.Get(),programs,w,h,w,h),"player prepare");fp::ColorParameters params;fp::Crop crop;
        const std::array<float,4> range{draws.front().minDepth,draws.front().maxDepth,draws.front().minDepth,draws.front().maxDepth};
        for(const auto& draw:draws)Check(draw.minDepth==range[0]&&draw.maxDepth==range[1],"mixed depth range needs per-draw color params");
        Check(fp::Build(real,target,nullptr,range,projection,params,crop),"source plan");crop.ui=0;
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)projection.values[y*4+x]=real.vp[x*4+y];
        for(unsigned i=16;i<24;++i)projection.values[i]=0;
        for(unsigned i=32;i<36;++i)params.values[i]=0;
        fw::Images inputs{depth.srv.Get(),color.srv.Get(),mask.Image()->srv.Get()};
        Check(player.Execute(projection,params,crop,draws.data(),UINT(draws.size()),inputs,nullptr,world.srv.Get(),worldDepth.srv.Get()),player.Failure());
        auto same=Pixels(d.Get(),c.Get(),player.PlayerColor(),4);Save(out/(prefix+"-same-color.bin"),same);
        UINT sameCovered=0,sameMismatch=0;for(size_t p=0;p<maskBytes.size();++p)if(same[p*4+3]){++sameCovered;for(unsigned channel=0;channel<3;++channel)if(std::abs(int(same[p*4+channel])-int(sourceBytes[p*4+channel]))>2){++sameMismatch;break;}}
        if(!job.value("diagnostic",false)&&!job.value("worldOnly",false))Check(sameMismatch==0&&sameCovered>masked*.85,"same-eye player reconstruction differs");
        Check(fp::Build(real,target,havePrevious?&previousCamera:nullptr,range,projection,params,crop),"target plan");crop.ui=0;
        fw::Images history{previousDepth.srv.Get(),previousColor.srv.Get(),havePrevious?previousMask.Image()->srv.Get():nullptr};
        Check(player.Execute(projection,params,crop,job.value("worldOnly",false)?nullptr:draws.data(),job.value("worldOnly",false)?0:UINT(draws.size()),inputs,havePrevious?&history:nullptr,world.srv.Get(),worldDepth.srv.Get()),player.Failure());
        auto targetBytes=Pixels(d.Get(),c.Get(),player.PlayerColor(),4);Save(out/(prefix+"-player-color.bin"),targetBytes);
        Save(out/(prefix+"-player-depth.bin"),Pixels(d.Get(),c.Get(),player.PlayerDepth(),4));Save(out/(prefix+"-combined.bin"),Pixels(d.Get(),c.Get(),player.Color(),4));
        if(job.value("diagnostic",false)||job.value("worldOnly",false)){results.push_back({{"frame",frame},{"diagnostic",true}});continue;}
        size_t covered=0;
        for(size_t p=0;p<maskBytes.size();++p)if(targetBytes[p*4+3])++covered;
        // Exercise the actual runtime connector with retained positions and
        // immutable source planes, independently of the direct dispatcher above.
        afw_compact_trial::FinishedFrameCamera camera;afw_compact_trial::FinishedFrameCamera::Layout cameraLayout;
        Check(afw_compact_trial::FinishedFrameCamera::Reflect(Load(f.at("vertex")),cameraLayout),"connector camera reflection");
        Check(camera.Load(cameraLayout,Load(f.at("camera")),frame,1,int64_t(frame)*1000000,w,h,1-eye,cameraRange[0],cameraRange[1]),"connector camera load");
        afw_compact_trial::FinishedFrameGeometry geometry;c->ClearState();geometry.Begin(c.Get(),frame,frame,eye,w,h);
        c->VSSetShader(captureVS.Get(),nullptr,0);c->IASetInputLayout(captureLayout.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for(const auto& draw:draws){UINT stride=32;auto* b=draw.vertices;c->IASetVertexBuffers(0,1,&b,&stride,&draw.offset);
            const D3D11_VIEWPORT vp{0,0,float(w),float(h),draw.minDepth,draw.maxDepth};c->RSSetViewports(1,&vp);c->RSSetState(draw.raster);
            afw_compact_trial::FinishedFrameGeometry::Lease lease(&geometry,c.Get(),eye,true,captureBytes,draw.count,1,vp,draw.raster);c->Draw(draw.count,0);}
        c->ClearState();afw_compact_trial::FinishedFrameOutput output;
        auto native=Image(d.Get(),1,1,DXGI_FORMAT_R8G8B8A8_UNORM,ByteVector(4));
        auto motion=Image(d.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT,Load(f.at("motion")));
        auto ui=Image(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,ByteVector(size_t(w)*h*4));
        Check(output.Begin(c.Get(),frame,frame,eye,w,h)&&output.Post(c.Get(),"tonemap",nullptr,nullptr,0)&&
            output.Post(c.Get(),"fullscreen_vr",native.texture.Get(),color.texture.Get(),1)&&output.Post(c.Get(),"ui_composite",native.texture.Get(),color.texture.Get(),2)&&
            output.Seal(c.Get(),native.texture.Get(),color.texture.Get(),2,native.texture.Get(),depth.texture.Get(),native.texture.Get(),motion.texture.Get(),native.texture.Get(),ui.texture.Get()),"connector output");
        Check(combined.Prepare(c.Get(),w,h)&&worldConsumer.Prepare(c.Get(),w,h),"connector prepare");
        auto* sourceMask=combined.Source(output,camera,geometry);
        auto warpResult=worldConsumer.Execute(c.Get(),output,camera,false,sourceMask);
        Check(warpResult["playerMode"]=="retained_player_separated","connector world separation");
        auto result=combined.Complete(c.Get(),worldConsumer.Color(),worldConsumer.Depth(),true);
        geometry.Finish(false);
        results.push_back({{"frame",frame},{"eye",eye},{"maskedPixels",masked},{"sameEyeCovered",sameCovered},{"sameEyeMismatched",sameMismatch},{"targetCovered",covered},{"history",bool(params.history)}});
        previousColor=std::move(color);previousDepth=std::move(depth);previousMask=std::move(mask);previousCamera=real;havePrevious=true;
    }
    if(!background.empty()&&!job.value("diagnostic",false)&&!job.value("worldOnly",false)){
        // A hole cannot alter any already observed pixel, borrow foreground
        // player color, invent depth, or manufacture an image from no donors.
        const UINT w=65,h=33;ByteVector colors(w*h*4),depths(w*h*4),zeros(w*h*4);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){size_t p=(y*w+x)*4;
            const bool hole=x>=20&&x<45&&y>=8&&y<25;const float z=hole?1.f:.75f;
            colors[p]=hole?0:32;colors[p+1]=hole?0:96;colors[p+2]=hole?0:160;colors[p+3]=hole?0:255;memcpy(depths.data()+p,&z,4);}
        auto world=Image(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,colors),depth=Image(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT,depths);
        auto mask=Image(d.Get(),w,h,DXGI_FORMAT_R8_UINT,zeros);
        fp::Player fill;Check(fill.Prepare(d.Get(),programs,w,h,w,h),"background synthetic prepare");
        fp::Projection projection{};fp::ColorParameters params{};params.width=w;params.height=h;params.depthRange={0,1,0,1};
        fp::Crop crop{0,0,w,h,w,0,0,0};fw::Images source{depth.srv.Get(),world.srv.Get(),mask.srv.Get()};
        Check(fill.Execute(projection,params,crop,nullptr,0,source,nullptr,world.srv.Get(),depth.srv.Get()),"background synthetic dispatch");
        auto color=Pixels(d.Get(),c.Get(),fill.Color(),4),z=Pixels(d.Get(),c.Get(),fill.Depth(),4);
        Check(z==depths,"estimated background never invents depth");
        for(size_t p=0;p<colors.size();p+=4){
            if(colors[p+3])Check(!memcmp(color.data()+p,colors.data()+p,4),"background changed observed world pixel");
            else Check(color[p]==32&&color[p+1]==96&&color[p+2]==160&&color[p+3]==64,"background hole donor or confidence");
        }
        auto empty=Image(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,zeros);
        Check(fill.Execute(projection,params,crop,nullptr,0,source,nullptr,empty.srv.Get(),depth.srv.Get()),"background empty dispatch");
        Check(Pixels(d.Get(),c.Get(),fill.Color(),4)==zeros,"background fabricated color without any donor");
    }
    auto files=combined.SavePending(c.Get(),out,job.at("frames").back().at("frame"));
    c->ClearState();UINT warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);ByteVector bytes(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(warnings==0,"debug warnings");std::ofstream(out/"result.json")<<JSON({{"passed",true},{"debugWarnings",warnings},{"results",results},{"files",files},{"backgroundTested",!background.empty()},{"nativePartnerInputs",0},{"productionReady",false}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
