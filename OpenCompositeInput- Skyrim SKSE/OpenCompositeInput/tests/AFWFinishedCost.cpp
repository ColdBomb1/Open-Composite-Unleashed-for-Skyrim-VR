#include "AFWCompactFeatureFixture.h"
#include "AFWGpuCost.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeFrame.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePlayer.h"
using JSON=nlohmann::json;namespace fw=afw_finished_world;
static std::vector<uint8_t> Load(const JSON& f){auto text=Read(afw_compact_shader::LongPath(f.at("path").get<std::string>()));
    std::vector<uint8_t> bytes(text.begin(),text.end());afw_compact_shader::Digest hash{};
    Check(afw_compact_shader::Hash(bytes,hash)&&afw_compact_shader::Hex(hash)==f.at("sha256").get<std::string>(),"input digest");return bytes;}
static fw::Plane Image(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,const std::vector<uint8_t>& bytes,UINT bpp=4){
    Check(bytes.empty()||bytes.size()==size_t(w)*h*bpp,"plane size");fw::Plane p;D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;
    td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=format;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|(bytes.empty()?D3D11_BIND_UNORDERED_ACCESS:0);
    D3D11_SUBRESOURCE_DATA data{bytes.data(),w*bpp};HR(d->CreateTexture2D(&td,bytes.empty()?nullptr:&data,&p.texture),"plane");
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=format==DXGI_FORMAT_R24G8_TYPELESS?DXGI_FORMAT_R24_UNORM_X8_TYPELESS:format;
    sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;HR(d->CreateShaderResourceView(p.texture.Get(),&sv,&p.srv),"view");
    if(bytes.empty())HR(d->CreateUnorderedAccessView(p.texture.Get(),nullptr,&p.uav),"output view");return p;}
static std::string Digest(ID3D11Device* d,ID3D11DeviceContext* c,const fw::Plane* p,std::vector<uint8_t>* pixels=nullptr){
    D3D11_TEXTURE2D_DESC td{};p->texture->GetDesc(&td);td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"staging");c->CopyResource(staging.Get(),p->texture.Get());
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"read result");std::vector<uint8_t> b(size_t(td.Width)*td.Height*4);
    for(UINT y=0;y<td.Height;++y)memcpy(b.data()+size_t(y)*td.Width*4,static_cast<const char*>(m.pData)+y*m.RowPitch,size_t(td.Width)*4);c->Unmap(staging.Get(),0);
    afw_compact_shader::Digest hash{};Check(afw_compact_shader::Hash(b,hash),"result digest");if(pixels)*pixels=std::move(b);return afw_compact_shader::Hex(hash);}
static fw::Camera Camera(const JSON& j,UINT w,UINT h,UINT frame){fw::Camera c;
    c.view=j.at("view").get<decltype(c.view)>();c.vp=j.at("vp").get<decltype(c.vp)>();c.previousVP=j.at("previousVP").get<decltype(c.previousVP)>();
    c.origin=j.at("origin").get<decltype(c.origin)>();c.previousOrigin=j.at("previousOrigin").get<decltype(c.previousOrigin)>();
    c.renderFov=c.displayFov=j.at("renderFov").get<decltype(c.renderFov)>();c.sourceWidth=w;c.sourceHeight=h;c.crop={0,0,w,h};
    c.eye=j.at("eye");c.sequence=frame;c.generation=c.sceneEpoch=1;c.displayTime=int64_t(frame)*1000000;return c;}
static JSON CopyCost(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& job){
    const UINT w=job.at("width"),h=job.at("height");Check(w>=2&&w<=8192&&h>=2&&h<=8192,"copy cost dimensions");
    auto scene=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{}),ui=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{});
    auto native=Image(d,2*w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{}),unused=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{});
    auto intermediate=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{}),old=Image(d,2*w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{}),now=Image(d,2*w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{});
    const float a[]{.2f,.3f,.4f,.7f},b[]{.1f,.05f,.08f,.65f},zero[4]{};
    c->ClearUnorderedAccessViewFloat(scene.uav.Get(),a);c->ClearUnorderedAccessViewFloat(ui.uav.Get(),b);c->ClearUnorderedAccessViewFloat(native.uav.Get(),a);
    std::array<Ptr<ID3D11ComputeShader>,2> shaders;
    for(UINT i=0;i<2;++i){const auto bytes=Load(job.at(i?"uiComposePacked":"uiCompose"));HR(d->CreateComputeShader(bytes.data(),bytes.size(),nullptr,&shaders[i]),"copy cost shader");}
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"copy cost constants");
    JSON results=JSON::array();
    for(UINT eye=0;eye<2;++eye){
        c->ClearState();c->ClearUnorderedAccessViewFloat(old.uav.Get(),zero);c->ClearUnorderedAccessViewFloat(now.uav.Get(),zero);
        const UINT origin[]{0,(1-eye)*w,w,h};c->UpdateSubresource(cb.Get(),0,nullptr,origin,0,0);
        auto run=[&](bool direct){
            c->ClearState();const D3D11_BOX box{eye*w,0,0,(eye+1)*w,h,1};
            if(!direct)c->CopySubresourceRegion(unused.texture.Get(),0,0,0,0,native.texture.Get(),0,&box);
            ID3D11ShaderResourceView* inputs[]{scene.srv.Get(),ui.srv.Get()};auto* u=direct?now.uav.Get():intermediate.uav.Get();
            c->CSSetShaderResources(0,2,inputs);c->CSSetConstantBuffers(0,1,cb.GetAddressOf());c->CSSetUnorderedAccessViews(0,1,&u,nullptr);
            c->CSSetShader(shaders[direct?1:0].Get(),nullptr,0);c->Dispatch((w+7)/8,(h+7)/8,1);c->ClearState();
            if(!direct)c->CopySubresourceRegion(old.texture.Get(),0,(1-eye)*w,0,0,intermediate.texture.Get(),0,nullptr);
        };
        auto control=[&]{run(false);};auto candidate=[&]{run(true);};control();candidate();
        const auto expected=Digest(d,c,&old);Check(Digest(d,c,&now)==expected,"direct UI packed pixels differ");
        JSON abba=JSON::array();abba.push_back(GpuCost(d,c,control,8,9));abba.push_back(GpuCost(d,c,candidate,8,9));
        abba.push_back(GpuCost(d,c,candidate,8,9));abba.push_back(GpuCost(d,c,control,8,9));
        Check(Digest(d,c,&old)==expected&&Digest(d,c,&now)==expected,"copy benchmark changed outputs");
        results.push_back({{"eye",eye},{"pixelsExact",true},{"width",w},{"height",h},{"abbaReferenceCandidateCandidateReference",abba}});
    }
    return {{"passed",true},{"wholeFramePerformance",false},{"results",results},
        {"scope","frozen source-composite snapshot plus UI composition and packing only; excludes game rendering and reconstruction"}};
}
static UINT DebugWarnings(ID3D11Device* d){
    if(!(d->GetCreationFlags()&D3D11_CREATE_DEVICE_DEBUG))return 0;
    Ptr<ID3D11InfoQueue> info;HR(d->QueryInterface(IID_PPV_ARGS(&info)),"cost debug queue");UINT warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);
        auto* message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,message,&n);
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<message->pDescription<<'\n';}}
    return warnings;
}
static JSON BackgroundReductionCases(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& job){
    UINT cases=0;uint64_t pixels=0;
    for(const auto size:{std::array<UINT,2>{2,3},{7,9},{32,32},{97,53},{258,131}}){
        const auto w=size[0],h=size[1],ow=(w+3)/4,oh=(h+3)/4;
        for(UINT pattern=0;pattern<3;++pattern)for(UINT guided=0;guided<2;++guided){
            std::vector<uint8_t> colors(size_t(w)*h*4),confidence(size_t(w)*h),zs(size_t(w)*h*4);
            for(UINT p=0;p<w*h;++p){
                const uint32_t rgba=(p*2654435761u)^0x35bfec92u;memcpy(colors.data()+size_t(p)*4,&rgba,4);
                colors[p*4+3]=pattern==0?0:pattern==1?255:colors[p*4+3];confidence[p]=p%4?255:uint8_t(p);
                float z=float(p%31)/30;
                if(pattern==2){if(p%13==0)z=std::numeric_limits<float>::quiet_NaN();else if(p%17==0)z=-.1f;else if(p%19==0)z=1.1f;}
                memcpy(zs.data()+size_t(p)*4,&z,4);
            }
            auto color=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,colors),depth=Image(d,w,h,DXGI_FORMAT_R32_FLOAT,zs);
            auto edge=Image(d,w,h,DXGI_FORMAT_R8_UNORM,confidence,1);
            std::array<fw::Plane,2> output,outputDepth;
            const UINT dimensions[]{w,h,ow,oh};D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(dimensions);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA data{dimensions};Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&data,&cb),"background reduction constants");
            for(UINT i=0;i<2;++i){
                const auto code=Load(job.at(i?"candidatePrograms":"referencePrograms").at(guided?"edgeBackground":"background"));
                Ptr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(code.data(),code.size(),nullptr,&shader),"background reduction shader");
                output[i]=Image(d,ow,oh,DXGI_FORMAT_R8G8B8A8_UNORM,{});outputDepth[i]=Image(d,ow,oh,DXGI_FORMAT_R32_FLOAT,{});
                c->ClearState();const float poison[]{.71f,.23f,.93f,.17f};c->ClearUnorderedAccessViewFloat(output[i].uav.Get(),poison);c->ClearUnorderedAccessViewFloat(outputDepth[i].uav.Get(),poison);
                ID3D11ShaderResourceView* inputs[]{color.srv.Get(),depth.srv.Get()};c->CSSetShaderResources(0,2,inputs);auto* support=edge.srv.Get();c->CSSetShaderResources(12,1,&support);
                ID3D11UnorderedAccessView* targets[]{output[i].uav.Get(),outputDepth[i].uav.Get()};c->CSSetUnorderedAccessViews(0,2,targets,nullptr);
                c->CSSetConstantBuffers(0,1,cb.GetAddressOf());c->CSSetShader(shader.Get(),nullptr,0);c->Dispatch((ow+7)/8,(oh+7)/8,1);c->ClearState();
            }
            Check(Digest(d,c,&output[0])==Digest(d,c,&output[1]),"background color exact including partial tiles");
            Check(Digest(d,c,&outputDepth[0])==Digest(d,c,&outputDepth[1]),"background donor depth exact");
            ++cases;pixels+=uint64_t(ow)*oh;
        }
    }
    const auto warnings=DebugWarnings(d);Check(!warnings,"background debug warnings");
    return {{"passed",true},{"cases",cases},{"pixels",pixels},{"colorExact",true},{"depthExact",true},{"debugWarnings",warnings}};
}
static JSON CompositionCost(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& job){
    const UINT w=job.at("width"),h=job.at("height");Check(w>=2&&w<=8192&&h>=2&&h<=8192,"composition dimensions");
    auto world=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,Load(job.at("worldColor")));
    auto worldDepth=Image(d,w,h,DXGI_FORMAT_R32_FLOAT,Load(job.at("worldDepth")));
    auto confidence=Image(d,w,h,DXGI_FORMAT_R8_UNORM,Load(job.at("confidence")),1);
    const auto mask=Load(job.at("playerMask"));auto pixels=Load(job.at("sourceColor"));
    Check(mask.size()==size_t(w)*h&&pixels.size()==size_t(w)*h*4,"composition player source sizes");
    std::vector<float> depths(size_t(w)*h,1.f);
    for(size_t p=0;p<depths.size();++p){
        if(mask[p]&&job.value("syntheticPlayer",true)){depths[p]=.1f;pixels[p*4+3]=p%5?255:0;}
        else pixels[p*4+3]=0;
    }
    std::vector<uint8_t> depthBytes(depths.size()*4);memcpy(depthBytes.data(),depths.data(),depthBytes.size());
    auto player=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,pixels),playerDepth=Image(d,w,h,DXGI_FORMAT_R32_FLOAT,depthBytes);
    std::array<afw_finished_player::Background,2> background;
    std::array<Ptr<ID3D11ComputeShader>,2> shader;std::array<fw::Plane,2> color,depth;
    for(UINT i=0;i<2;++i){const auto& m=job.at(i?"candidatePrograms":"referencePrograms");
        const auto base=Load(m.at("background")),guided=Load(m.at("edgeBackground")),compose=Load(m.at("edgeCompose"));
        Check(background[i].Prepare(d,{base.data(),base.size()},w,h,{guided.data(),guided.size()}),"composition background");
        HR(d->CreateComputeShader(compose.data(),compose.size(),nullptr,&shader[i]),"composition shader");
        color[i]=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{});depth[i]=Image(d,w,h,DXGI_FORMAT_R32_FLOAT,{});
    }
    const afw_finished_player::Crop crop{0,0,w,h,w,0,0,1};
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(crop);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{&crop};Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&initial,&cb),"composition constants");
    const fw::EdgeEvidence edge{confidence.srv.Get()};
    auto build=[&](UINT i){c->ClearState();background[i].Execute(c,world.srv.Get(),worldDepth.srv.Get(),&edge);c->ClearState();};
    auto compose=[&](UINT i){c->ClearState();
        ID3D11ShaderResourceView* input[]{world.srv.Get(),worldDepth.srv.Get(),player.srv.Get(),playerDepth.srv.Get(),nullptr};
        c->CSSetShaderResources(0,5,input);background[i].Bind(c);auto* support=edge.confidence;c->CSSetShaderResources(12,1,&support);
        ID3D11UnorderedAccessView* output[]{color[i].uav.Get(),depth[i].uav.Get()};c->CSSetUnorderedAccessViews(0,2,output,nullptr);
        c->CSSetConstantBuffers(0,1,cb.GetAddressOf());c->CSSetShader(shader[i].Get(),nullptr,0);c->Dispatch((w+7)/8,(h+7)/8,1);c->ClearState();
    };
    auto run=[&](UINT i){build(i);compose(i);};run(0);run(1);
    const auto expected=Digest(d,c,&color[0]),expectedDepth=Digest(d,c,&depth[0]);
    Check(expected==Digest(d,c,&color[1])&&expectedDepth==Digest(d,c,&depth[1]),"composition A/B exact color and depth");
    JSON timing=JSON::array(),stages=JSON::array();
    if(job.value("benchmark",true)){
        for(UINT i:{0u,1u,1u,0u})timing.push_back({{"candidate",i!=0},{"timing",GpuCost(d,c,[&]{run(i);},16,9)}});
        for(UINT i=0;i<2;++i)stages.push_back({{"background",GpuCost(d,c,[&]{build(i);},16,9)},{"composition",GpuCost(d,c,[&]{compose(i);},16,9)}});
    }
    Check(expected==Digest(d,c,&color[1])&&expectedDepth==Digest(d,c,&depth[1]),"composition stable after timing");
    const auto warnings=DebugWarnings(d);Check(!warnings,"composition debug warnings");
    return {{"passed",true},{"pixelsExact",true},{"depthExact",true},{"timing",timing},{"stages",stages},{"debugWarnings",warnings},
        {"scope","recorded reconstructed world plus synthetic player coverage; background and composition only, no game rendering or player raster"}};
}
static JSON EdgeCost(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& job,const fw::World& world,UINT w,UINT h,UINT frame){
    const auto& manifest=job.at("edgePrograms");
    const auto base=Load(manifest.at("background")),guided=Load(manifest.at("edgeBackground"));
    const auto oldCode=Load(manifest.at("player").at(3)),newCode=Load(manifest.at("edgeCompose"));
    std::array<afw_finished_player::Background,2> background;
    std::array<Ptr<ID3D11ComputeShader>,2> shader;
    for(UINT i=0;i<2;++i){const auto& code=i?newCode:oldCode;
        HR(d->CreateComputeShader(code.data(),code.size(),nullptr,&shader[i]),"edge cost shader");
        Check(background[i].Prepare(d,{base.data(),base.size()},w,h,i?fw::Bytecode{guided.data(),guided.size()}:fw::Bytecode{}),"edge cost background");}
    auto player=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{}),playerDepth=Image(d,w,h,DXGI_FORMAT_R32_FLOAT,{});
    const float zero[4]{},one[]{1,1,1,1};c->ClearUnorderedAccessViewFloat(player.uav.Get(),zero);c->ClearUnorderedAccessViewFloat(playerDepth.uav.Get(),one);
    std::array<fw::Plane,2> color,depth;for(UINT i=0;i<2;++i){color[i]=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{});depth[i]=Image(d,w,h,DXGI_FORMAT_R32_FLOAT,{});}
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(afw_finished_player::Crop);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    const afw_finished_player::Crop crop{0,0,w,h,w,0,0,0};D3D11_SUBRESOURCE_DATA initial{&crop};Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&initial,&cb),"edge cost crop");
    const auto edge=world.Edge();
    auto build=[&](UINT i){c->ClearState();background[i].Execute(c,world.Color()->srv.Get(),world.Depth()->srv.Get(),i?&edge:nullptr);c->ClearState();};
    auto compose=[&](UINT i){c->ClearState();
        ID3D11ShaderResourceView* inputs[]{world.Color()->srv.Get(),world.Depth()->srv.Get(),player.srv.Get(),playerDepth.srv.Get(),nullptr};
        c->CSSetShaderResources(0,5,inputs);background[i].Bind(c);
        if(i){auto* support=edge.confidence;c->CSSetShaderResources(12,1,&support);}
        ID3D11UnorderedAccessView* outputs[]{color[i].uav.Get(),depth[i].uav.Get()};c->CSSetUnorderedAccessViews(0,2,outputs,nullptr);
        c->CSSetConstantBuffers(0,1,cb.GetAddressOf());c->CSSetShader(shader[i].Get(),nullptr,0);c->Dispatch((w+7)/8,(h+7)/8,1);c->ClearState();};
    auto run=[&](UINT i){build(i);compose(i);};
    run(0);run(1);Check(Digest(d,c,&depth[0])==Digest(d,c,&depth[1]),"edge cost preserves depth");
    std::vector<uint8_t> original,current,history,a,b;Digest(d,c,world.Color(),&original);Digest(d,c,world.CurrentColor(),&current);Digest(d,c,world.HistoryColor(),&history);
    const auto da=Digest(d,c,&color[0],&a),db=Digest(d,c,&color[1],&b);uint64_t changed=0,interior=0,stable=0;
    for(size_t p=0;p<a.size();p+=4){const bool different=!std::equal(a.begin()+p,a.begin()+p+4,b.begin()+p);changed+=different;
        if((original[p+3]==255&&current[p+3]==255)||(original[p+3]==128&&history[p+3]==255)){
            ++interior;Check(!different,"edge composition modified reliable interior");++stable;}}
    auto control=[&]{run(0);};auto candidate=[&]{run(1);};JSON abba=JSON::array();
    abba.push_back(GpuCost(d,c,control,8,9));abba.push_back(GpuCost(d,c,candidate,8,9));
    abba.push_back(GpuCost(d,c,candidate,8,9));abba.push_back(GpuCost(d,c,control,8,9));
    Check(da==Digest(d,c,&color[0])&&db==Digest(d,c,&color[1]),"edge benchmark outputs stable");
    if(job.contains("edgePreview")){
        const std::filesystem::path folder=job.at("edgePreview").get<std::string>();std::filesystem::create_directories(folder);
        for(UINT i=0;i<2;++i){const auto& pixels=i?b:a;const UINT size=1000,rows=std::max(1u,UINT(uint64_t(h)*size/w));
            std::ofstream out(folder/(std::to_string(frame)+(i?"-candidate.ppm":"-reference.ppm")),std::ios::binary);out<<"P6\n"<<size<<' '<<rows<<"\n255\n";
            for(UINT y=0;y<rows;++y)for(UINT x=0;x<size;++x){const size_t p=(size_t(y)*h/rows*w+size_t(x)*w/size)*4;out.write(reinterpret_cast<const char*>(pixels.data()+p),3);}}
    }
    JSON stages=JSON::array();for(UINT i=0;i<2;++i){auto x=[&]{build(i);};auto y=[&]{compose(i);};stages.push_back({{"background",GpuCost(d,c,x,8,9)},{"compose",GpuCost(d,c,y,8,9)}});}
    return {{"stagesReferenceCandidate",stages},{"frame",frame},{"width",w},{"height",h},{"changedPixels",changed},{"reliableInteriorPixels",interior},{"reliableInteriorUnchanged",stable==interior},
        {"depthExact",true},{"abbaReferenceCandidateCandidateReference",abba},{"scope","background hierarchy and world composition only; frozen game world, no player raster, water, UI or game rendering"}};
}
#include "AFWFinalCompositionCost.h"
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp job output.json");const auto job=JSON::parse(Read(argv[2]));const bool debug=job.value("debug",true);
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        debug?D3D11_CREATE_DEVICE_DEBUG:0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    if(job.value("finalCompositionCost",false)){std::ofstream(argv[3])<<FinalCompositionCost(d.Get(),c.Get(),job).dump(2);return 0;}
    if(job.value("copyCost",false)){std::ofstream(argv[3])<<CopyCost(d.Get(),c.Get(),job).dump(2);return 0;}
    if(job.value("compositionCost",false)){std::ofstream(argv[3])<<CompositionCost(d.Get(),c.Get(),job).dump(2);return 0;}
    if(job.value("backgroundReductionCases",false)){std::ofstream(argv[3])<<BackgroundReductionCases(d.Get(),c.Get(),job).dump(2);return 0;}
    std::array<std::vector<uint8_t>,4> code;for(UINT i=0;i<4;++i)code[i]=Load(job.at("programs").at(i));
    fw::Programs programs{{code[0].data(),code[0].size()},{code[1].data(),code[1].size()},{code[2].data(),code[2].size()}};
    std::vector<uint8_t> edgeCode;
    if(job.contains("edgePrograms")){edgeCode=Load(job.at("edgePrograms").at("edgeResolve"));programs.edgeResolve={edgeCode.data(),edgeCode.size()};}
    std::array<std::vector<uint8_t>,2> historyCode;
    if(job.contains("historyPrograms")){for(UINT i=0;i<2;++i)historyCode[i]=Load(job.at("historyPrograms").at(i));
        programs.historyScatter={historyCode[0].data(),historyCode[0].size()};programs.historyGather={historyCode[1].data(),historyCode[1].size()};}
    std::array<std::vector<uint8_t>,3> referenceCode;fw::Programs referencePrograms;
    std::array<std::vector<uint8_t>,2> referenceHistoryCode;
    const bool compare=job.contains("referencePrograms");
    if(compare){for(UINT i=0;i<3;++i)referenceCode[i]=Load(job.at("referencePrograms").at(i));
        referencePrograms={{referenceCode[0].data(),referenceCode[0].size()},{referenceCode[1].data(),referenceCode[1].size()},{referenceCode[2].data(),referenceCode[2].size()}};}
    if(compare&&job.contains("referenceHistoryPrograms")){
        for(UINT i=0;i<2;++i)referenceHistoryCode[i]=Load(job.at("referenceHistoryPrograms").at(i));
        referencePrograms.historyScatter={referenceHistoryCode[0].data(),referenceHistoryCode[0].size()};
        referencePrograms.historyGather={referenceHistoryCode[1].data(),referenceHistoryCode[1].size()};}
    Ptr<ID3D11ComputeShader> cameraShader;HR(d->CreateComputeShader(code[3].data(),code[3].size(),nullptr,&cameraShader),"camera shader");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=80;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"camera constants");
    fw::Plane oldColor,oldDepth,oldMotion,oldMask;fw::Camera oldCamera;bool haveOld=false;JSON results=JSON::array();
    for(const auto& f:job.at("frames")){
        const UINT w=f.at("width"),h=f.at("height"),eye=f.at("eye"),frame=f.at("frame");
        auto color=Image(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,Load(f.at("world")));
        auto depth=Image(d.Get(),w,h,DXGI_FORMAT_R24G8_TYPELESS,Load(f.at("depth")));
        auto motion=Image(d.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT,Load(f.at("motion")));
        const bool masked=f.contains("mask");auto mask=Image(d.Get(),w,h,DXGI_FORMAT_R8_UINT,masked?Load(f.at("mask")):std::vector<uint8_t>(size_t(w)*h),1);
        auto cameraMotion=Image(d.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT,{});
        auto real=Camera(f.at("cameras").at(eye),w,h,frame),target=Camera(f.at("cameras").at(1-eye),w,h,frame);fw::FramePlan plan;
        Check(fw::Plan(real,target,haveOld?&oldCamera:nullptr,60000000000ll,plan),"frame plan");plan.current.excludeCurrentPlayer=masked;
        fw::World world,reference;Check(world.Prepare(d.Get(),programs,w,h),"prepare world");
        if(compare)Check(reference.Prepare(d.Get(),referencePrograms,w,h),"prepare reference");
        fw::Images current{depth.srv.Get(),color.srv.Get(),mask.srv.Get()},previous{oldDepth.srv.Get(),oldColor.srv.Get(),oldMask.srv.Get(),oldMotion.srv.Get(),cameraMotion.srv.Get()};
        auto run=[&](fw::World& output){if(plan.hasHistory){c->ClearState();c->UpdateSubresource(cb.Get(),0,nullptr,plan.historyCameraMotion.data(),0,0);auto* b=cb.Get();auto* v=oldDepth.srv.Get();auto* u=cameraMotion.uav.Get();
                c->CSSetConstantBuffers(2,1,&b);c->CSSetShaderResources(0,1,&v);c->CSSetUnorderedAccessViews(7,1,&u,nullptr);c->CSSetShader(cameraShader.Get(),nullptr,0);
                c->Dispatch((w+7)/8,(h+7)/8,1);c->ClearState();}
            Check(output.Execute(plan.current,current,plan.hasHistory?&plan.history:nullptr,plan.hasHistory?&previous:nullptr),output.Failure());};
        auto work=[&]{run(world);};auto control=[&]{run(reference);};
        work();const auto beforeColor=Digest(d.Get(),c.Get(),world.Color()),beforeDepth=Digest(d.Get(),c.Get(),world.Depth());
        if(job.contains("edgePrograms")){
            if(compare){control();Check(beforeColor==Digest(d.Get(),c.Get(),reference.Color())&&beforeDepth==Digest(d.Get(),c.Get(),reference.Depth()),"confidence producer preserves world color and depth");}
            auto cost=EdgeCost(d.Get(),c.Get(),job,world,w,h,frame);
            if(compare){JSON intervals=JSON::array();intervals.push_back(GpuCost(d.Get(),c.Get(),control,8,9));intervals.push_back(GpuCost(d.Get(),c.Get(),work,8,9));
                intervals.push_back(GpuCost(d.Get(),c.Get(),work,8,9));intervals.push_back(GpuCost(d.Get(),c.Get(),control,8,9));
                cost["worldWithConfidenceABBA"]=intervals;cost["worldColorAndDepthExact"]=true;}
            results.push_back(std::move(cost));
            oldColor=std::move(color);oldDepth=std::move(depth);oldMotion=std::move(motion);oldMask=std::move(mask);oldCamera=real;haveOld=true;continue;
        }
        if(compare){control();const bool sameColor=beforeColor==Digest(d.Get(),c.Get(),reference.Color()),sameDepth=beforeDepth==Digest(d.Get(),c.Get(),reference.Depth());
            std::cout<<JSON({{"frame",frame},{"history",plan.hasHistory},{"sameColor",sameColor},{"sameDepth",sameDepth}}).dump()<<std::endl;
            if(!sameColor){std::vector<uint8_t> a,b;Digest(d.Get(),c.Get(),world.Color(),&a);Digest(d.Get(),c.Get(),reference.Color(),&b);
                uint64_t changed=0,alpha=0;int maximum=0;JSON examples=JSON::array();
                for(size_t i=0;i<a.size();i+=4){bool different=false;for(UINT k=0;k<3;++k){maximum=(std::max)(maximum,std::abs(int(a[i+k])-b[i+k]));different|=a[i+k]!=b[i+k];}
                    changed+=different;alpha+=a[i+3]!=b[i+3];if(different&&examples.size()<6)examples.push_back({{"pixel",i/4},{"candidate",std::vector<uint8_t>(a.begin()+i,a.begin()+i+4)},{"reference",std::vector<uint8_t>(b.begin()+i,b.begin()+i+4)}});}
                std::cout<<JSON({{"changedPixels",changed},{"alphaMismatch",alpha},{"maximumChannelDifference",maximum},{"examples",examples}}).dump()<<std::endl;}
            Check(sameColor&&sameDepth,"optimized output differs from reference");}
        JSON abba=JSON::array();
        if(compare)abba.push_back(GpuCost(d.Get(),c.Get(),control,job.value("iterations",8u),job.value("samples",9u)));
        auto cost=GpuCost(d.Get(),c.Get(),work,job.value("iterations",8u),job.value("samples",9u));
        if(compare){abba.push_back(cost);abba.push_back(GpuCost(d.Get(),c.Get(),work,job.value("iterations",8u),job.value("samples",9u)));
            abba.push_back(GpuCost(d.Get(),c.Get(),control,job.value("iterations",8u),job.value("samples",9u)));
            cost["abbaReferenceCandidateCandidateReference"]=abba;cost["referencePixelsExact"]=true;}
        Check(beforeColor==Digest(d.Get(),c.Get(),world.Color())&&beforeDepth==Digest(d.Get(),c.Get(),world.Depth()),"frozen outputs changed");
        cost.update({{"frame",frame},{"width",w},{"height",h},{"history",plan.hasHistory},{"playerMask",masked},{"stableColorSHA256",beforeColor},{"stableDepthSHA256",beforeDepth},
            {"component","world reconstruction including history camera motion; excludes player, UI, water correction, submission and renderer"},{"worldTextureBytes",world.TextureBytes()}});results.push_back(cost);
        oldColor=std::move(color);oldDepth=std::move(depth);oldMotion=std::move(motion);oldMask=std::move(mask);oldCamera=real;haveOld=true;
    }
    c->ClearState();UINT warnings=0;if(debug){Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug");for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> b(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}}
    Check(!warnings,"debug warnings");std::ofstream(argv[3])<<JSON({{"passed",true},{"wholeFramePerformance",false},{"debugWarnings",warnings},{"results",results}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
