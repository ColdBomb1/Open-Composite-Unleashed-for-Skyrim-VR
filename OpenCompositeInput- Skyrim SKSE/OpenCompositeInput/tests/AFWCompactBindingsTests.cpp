#include "AFWCompactFeatureFixture.h"
#include "AFW/CompactProducer.h"

static afw_compact_shader::Digest CompilerIdentity(){
    HMODULE module=nullptr;Check(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&D3DCompile),&module),"compiler module");
    std::array<wchar_t,32768> path{};Check(GetModuleFileNameW(module,path.data(),UINT(path.size()))!=0,"compiler path");
    const auto bytes=Read(path.data());afw_compact_shader::Digest hash{};
    Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},hash),"compiler hash");return hash;
}
struct Programs {
    std::array<AFW::Compact::Recipe,2> recipes;
    std::array<Ptr<ID3DBlob>,2> code;
    Ptr<ID3D11VertexShader> vertex;
    Ptr<ID3D11PixelShader> pixel;
    std::array<ID3D11DeviceChild*,2> Catalog()const{return {vertex.Get(),pixel.Get()};}
    Programs(ID3D11Device* d,Includes& includes){
        for(unsigned stage=0;stage<2;++stage){
            auto& recipe=recipes[stage];recipe.path="ISFullScreenVR.hlsl";recipe.entry="main";
            recipe.profile=stage?"ps_5_0":"vs_5_0";recipe.flags=D3DCOMPILE_OPTIMIZATION_LEVEL3;
            recipe.macros={{"VR","1"},{stage?"PSHADER":"VSHADER","1"}};
            std::vector<D3D_SHADER_MACRO> defs;
            for(auto& [name,value]:recipe.macros)defs.push_back({name.c_str(),value->c_str()});
            code[stage]=Compile(includes,Read(includes.Path(recipe.path.c_str())),-1,defs,recipe.profile.c_str());
        }
        HR(d->CreateVertexShader(code[0]->GetBufferPointer(),code[0]->GetBufferSize(),nullptr,&vertex),"native post VS");
        HR(d->CreatePixelShader(code[1]->GetBufferPointer(),code[1]->GetBufferSize(),nullptr,&pixel),"native post PS");
    }
    void Observe(AFW::Compact::Producer& producer){const auto objects=Catalog();
        for(unsigned i=0;i<2;++i)Check(producer.Observe(objects[i],Bytes(code[i].Get()),recipes[i]),producer.Failure().c_str());}
};
struct Geometry {
    Ptr<ID3D11Buffer> vertices;
    Ptr<ID3D11InputLayout> layout;
    Ptr<ID3D11RasterizerState> raster;
    Ptr<ID3D11SamplerState> sampler;
    Ptr<ID3D11Buffer> constants;
    Geometry(ID3D11Device* d,ID3DBlob* vertex){
        const float triangle[3][6]={{-1,1,0,1,0,0},{3,1,0,1,2,0},{-1,-3,0,1,0,2}};
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(triangle);bd.Usage=D3D11_USAGE_IMMUTABLE;bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA initial{triangle};HR(d->CreateBuffer(&bd,&initial,&vertices),"triangle buffer");
        const D3D11_INPUT_ELEMENT_DESC attributes[]={{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
        HR(d->CreateInputLayout(attributes,2,vertex->GetBufferPointer(),vertex->GetBufferSize(),&layout),"native input layout");
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
        HR(d->CreateRasterizerState(&rd,&raster),"rasterizer");
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD=D3D11_FLOAT32_MAX;HR(d->CreateSamplerState(&sd,&sampler),"sampler");
        const F4 values[]={{.6f,.1f,.2f,.13f},{.7f,0,0,0},{.8f,.25f,0,1},{1,1,1,1}};
        bd={};bd.ByteWidth=sizeof(values);bd.Usage=D3D11_USAGE_IMMUTABLE;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        initial={values};HR(d->CreateBuffer(&bd,&initial,&constants),"post constants");
    }
    void Bind(ID3D11DeviceContext* c,UINT w,UINT h){
        auto vb=vertices.Get();const UINT stride=24,offset=0;c->IASetVertexBuffers(0,1,&vb,&stride,&offset);
        c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->RSSetState(raster.Get());D3D11_VIEWPORT viewport{0,0,float(w),float(h),0,1};c->RSSetViewports(1,&viewport);
        auto s=sampler.Get();c->PSSetSamplers(0,1,&s);auto cb=constants.Get();c->PSSetConstantBuffers(2,1,&cb);
    }
};
struct Output {Texture image;Ptr<ID3D11RenderTargetView> view;};
static Output Target(ID3D11Device* d,UINT w,UINT h,afw_compact_work::Storage storage,uint64_t generation){
    Output t;t.image=Tex(d,w,h,1);HR(d->CreateRenderTargetView(t.image.texture.Get(),nullptr,&t.view),"raster RTV");
    Check(afw_compact_work::Tag(t.image.texture.Get(),storage,generation),"explicit output provenance");return t;
}
static Ptr<ID3D11DepthStencilView> DepthTarget(ID3D11Device* d,UINT w,UINT h,afw_compact_work::Storage storage,uint64_t generation,bool array=false){
    D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.SampleDesc.Count=1;td.ArraySize=array?2:1;
    td.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> texture;HR(d->CreateTexture2D(&td,nullptr,&texture),"depth target");
    Check(afw_compact_work::Tag(texture.Get(),storage,generation),"depth provenance");
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=td.Format;
    vd.ViewDimension=array?D3D11_DSV_DIMENSION_TEXTURE2DARRAY:D3D11_DSV_DIMENSION_TEXTURE2D;
    if(array){vd.Texture2DArray.FirstArraySlice=1;vd.Texture2DArray.ArraySize=1;}
    Ptr<ID3D11DepthStencilView> view;HR(d->CreateDepthStencilView(texture.Get(),&vd,&view),"depth view");return view;
}
static void Setup(AFW::Compact::Producer& producer,ID3D11Device* d,const std::filesystem::path& tree,const std::filesystem::path& cache,Programs& programs,Output& source,bool alreadyCached=false){
    if(alreadyCached){programs.Observe(producer);programs.Observe(producer);
        Check(producer.Compilations()==0&&producer.Count()==0,"capture never prepares variants early");}
    Check(producer.Prepare(d,tree/"native",tree/"overlay",cache,CompilerIdentity()),"prepare");
    if(!alreadyCached)programs.Observe(producer);
    Check(producer.Seal(71,source.image.srv.Get(),programs.Catalog(),127),"sealed bindings catalog");
}
static void Bound(ID3D11DeviceContext* c,ID3D11DeviceChild* expectedVS,ID3D11DeviceChild* expectedPS){
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);
    Check(vs.Get()==expectedVS&&ps.Get()==expectedPS,"actual bound shader pair");
}
static unsigned Qualify(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& tree,const std::filesystem::path& cache,bool warm){
    using afw_compact_work::Storage;Includes includes;includes.native=tree/"native";Programs programs(d,includes);
    Geometry geometry(d,programs.code[0].Get());constexpr UINT w=17,h=9;
    auto compact=Target(d,w,h,Storage::CompactScene,71),native=Target(d,w,h,Storage::IndependentNative,71);
    auto reference=Target(d,w,h,Storage::IndependentNative,71);auto compactDepth=DepthTarget(d,w,h,Storage::CompactScene,71);
    AFW::Compact::Producer producer;Setup(producer,d,tree,cache,programs,compact,true);
    Check(warm?producer.Compilations()==0:producer.Compilations()+producer.DiskHits()==4,"warm camera variants");
    const auto compilations=producer.Compilations();unsigned draws=0;
    c->ClearState();geometry.Bind(c,w,h);
    // Shader bind deliberately occurs while an independent target is current;
    // actual target flush follows it. BeginTechnique cannot classify that pass.
    auto rt=native.view.Get();c->OMSetRenderTargets(1,&rt,nullptr);
    c->VSSetShader(programs.vertex.Get(),nullptr,0);c->PSSetShader(programs.pixel.Get(),nullptr,0);
    for(uint32_t sequence=0;sequence<4;++sequence){
        const unsigned eye=sequence&1u;Check(producer.Begin({71,sequence,eye,w,h}),"alternating frame");
        std::vector<F4> colors(w*h);for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)colors[y*w+x]={.1f+.003f*x,.2f+.005f*y,.3f+.1f*eye,1};
        auto source=Tex(d,w,h,1,&colors);auto srv=source.srv.Get();c->PSSetShaderResources(0,1,&srv);
        rt=compact.view.Get();c->OMSetRenderTargets(1,&rt,nullptr);
        Check(producer.BindRaster(c),producer.Failure().c_str());
        auto selectedVS=producer.Select(programs.vertex.Get(),afw_compact_shader::Stage::Vertex);
        auto selectedPS=producer.Select(programs.pixel.Get(),afw_compact_shader::Stage::Pixel);
        Bound(c,selectedVS,selectedPS);c->Draw(3,0);++draws;
        // The readback helper clears state; rebind the previous camera objects
        // afterward to exercise the cached-object transition at the next flush.
        c->OMSetRenderTargets(0,nullptr,nullptr);
        const auto actual=Readback(d,c,compact.image); // helper clears state
        geometry.Bind(c,w,h);c->VSSetShader(static_cast<ID3D11VertexShader*>(selectedVS),nullptr,0);
        c->PSSetShader(static_cast<ID3D11PixelShader*>(selectedPS),nullptr,0);c->PSSetShaderResources(0,1,&srv);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){
            const float nx=(float(x)+.5f)/w*2-1,ny=(float(y)+.5f)/h*2-1;
            const float bright=1+std::clamp(.8f*(std::sqrt(nx*nx+ny*ny)-.25f)*.7f,0.f,1.f);
            const auto& input=colors[y*w+x];const auto& pixel=actual[y*w+x];
            Near(pixel.x,input.x*bright*.87f+.6f*.13f,"full compact radial pixels");
            Near(pixel.z,input.z*bright*.87f+.2f*.13f,"current source color");
        }
        // Independent image uses the exact original objects even though the
        // cached D3D shaders are currently camera-specialized compact objects.
        rt=native.view.Get();c->OMSetRenderTargets(1,&rt,nullptr);Check(producer.BindRaster(c),"native target bind");
        Bound(c,programs.vertex.Get(),programs.pixel.Get());c->Draw(3,0);++draws;
        rt=reference.view.Get();c->OMSetRenderTargets(1,&rt,nullptr);c->VSSetShader(programs.vertex.Get(),nullptr,0);
        c->PSSetShader(programs.pixel.Get(),nullptr,0);c->Draw(3,0);++draws;
        const auto expectedNative=Readback(d,c,reference.image),actualNative=Readback(d,c,native.image);
        for(size_t i=0;i<expectedNative.size();++i)Near(actualNative[i].x,expectedNative[i].x,"independent native pixels");
        geometry.Bind(c,w,h);c->VSSetShader(programs.vertex.Get(),nullptr,0);c->PSSetShader(programs.pixel.Get(),nullptr,0);
        rt=compact.view.Get();c->OMSetRenderTargets(1,&rt,nullptr);Check(producer.BindRaster(c),"restore compact pair");
        Bound(c,selectedVS,selectedPS);
        // Depth-only output and null PS are legitimate raster passes.
        c->OMSetRenderTargets(0,nullptr,compactDepth.Get());c->PSSetShader(nullptr,nullptr,0);
        Check(producer.BindRaster(c),"depth-only compact bind");Bound(c,selectedVS,nullptr);
        c->PSSetShader(static_cast<ID3D11PixelShader*>(selectedPS),nullptr,0);
        Check(producer.End(),"finished raster frame");
    }
    Check(producer.Compilations()==compilations,"no compilation during binding");
    Check(producer.Begin({71,4,0,w,h}),"independent cube frame");
    auto independentArrayDepth=DepthTarget(d,w,h,Storage::IndependentNative,71,true);
    c->OMSetRenderTargets(0,nullptr,independentArrayDepth.Get());c->PSSetShader(nullptr,nullptr,0);
    Check(producer.BindRaster(c),"independent array depth remains native");Bound(c,programs.vertex.Get(),nullptr);
    Check(producer.End(),"independent array end");c->ClearState();return draws;
}
static void Rejections(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& tree,const std::filesystem::path& cache){
    using afw_compact_work::Storage;Includes includes;includes.native=tree/"native";Programs programs(d,includes);Geometry geometry(d,programs.code[0].Get());
    for(unsigned test=0;test<7;++test){
        c->ClearState();auto compact=Target(d,17,9,Storage::CompactScene,71);AFW::Compact::Producer producer;
        Setup(producer,d,tree,cache,programs,compact);Check(producer.Begin({71,0,0,17,9}),"rejection frame");
        geometry.Bind(c,17,9);c->VSSetShader(programs.vertex.Get(),nullptr,0);c->PSSetShader(programs.pixel.Get(),nullptr,0);
        auto rt=compact.view.Get();c->OMSetRenderTargets(1,&rt,nullptr);
        Ptr<ID3D11PixelShader> unknown;Ptr<ID3D11UnorderedAccessView> pixelOutput;Output other;Ptr<ID3D11DepthStencilView> depth;
        if(test==0){other=Target(d,17,9,Storage::CompactScene,70);rt=other.view.Get();c->OMSetRenderTargets(1,&rt,nullptr);}
        if(test==1){other=Target(d,17,9,Storage::IndependentNative,71);ID3D11RenderTargetView* mixed[]={rt,other.view.Get()};c->OMSetRenderTargets(2,mixed,nullptr);}
        if(test==2){depth=DepthTarget(d,17,9,Storage::CompactScene,70);c->OMSetRenderTargets(1,&rt,depth.Get());}
        if(test==3){D3D11_VIEWPORT packed{0,0,34,9,0,1};c->RSSetViewports(1,&packed);}
        if(test==4){HR(d->CreatePixelShader(programs.code[1]->GetBufferPointer(),programs.code[1]->GetBufferSize(),nullptr,&unknown),"unprepared shader");c->PSSetShader(unknown.Get(),nullptr,0);}
        if(test==5){other=Target(d,17,9,Storage::IndependentNative,71);auto uav=other.image.uavs[0].Get();c->OMSetRenderTargetsAndUnorderedAccessViews(1,&rt,nullptr,1,1,&uav,nullptr);}
        if(test==6){c->OMSetRenderTargets(0,nullptr,nullptr);}
        Ptr<ID3D11VertexShader> before; c->VSGetShader(&before,nullptr,nullptr);
        Check(!producer.BindRaster(c),"invalid raster domain rejected");
        Ptr<ID3D11VertexShader> after;c->VSGetShader(&after,nullptr,nullptr);
        Check(before==after,"failed pixel/target qualification never publishes half shader pair");
        Check(producer.Allocated()&&!producer.Select(programs.vertex.Get(),afw_compact_shader::Stage::Vertex),"fault cannot fall back packed");
    }
    c->ClearState();
}
static void Epochs(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& tree,const std::filesystem::path& cache){
    using afw_compact_work::Storage;Includes includes;includes.native=tree/"native";Programs programs(d,includes);
    Geometry geometry(d,programs.code[0].Get());AFW::Compact::Producer producer;
    Check(producer.Prepare(d,tree/"native",tree/"overlay",cache,CompilerIdentity()),"epoch preparation");
    Check(producer.OpenEpoch(71),"explicit initial allocation epoch");programs.Observe(producer);
    uint32_t count=0;Check(producer.Catalog(nullptr,0,count)&&count==2,"catalog count");
    std::array<ID3D11DeviceChild*,3> catalog{};
    Check(!producer.Catalog(catalog.data(),1,count)&&count==2,"catalog capacity preserves required count");
    Check(catalog[0]==nullptr,"insufficient capacity never writes partial catalog");
    Check(producer.Catalog(catalog.data(),2,count)&&count==2,"complete borrowed catalog");
    auto first=Target(d,17,9,Storage::CompactScene,71);
    Check(producer.Seal(71,first.image.srv.Get(),{catalog.data(),count},127),"first epoch seal");
    const auto compilations=producer.Compilations();Check(producer.Begin({71,0,0,17,9}),"first epoch frame");
    Check(!producer.OpenEpoch(72),"cannot change allocation while rendering");
    Check(!producer.Catalog(nullptr,0,count)&&count==0,"sealed catalog cannot be copied for another allocation");
    auto rt=first.view.Get();c->OMSetRenderTargets(1,&rt,nullptr);geometry.Bind(c,17,9);
    c->VSSetShader(programs.vertex.Get(),nullptr,0);c->PSSetShader(programs.pixel.Get(),nullptr,0);
    Check(producer.BindRaster(c),"first epoch binding");
    auto oldVS=producer.Select(programs.vertex.Get(),afw_compact_shader::Stage::Vertex);
    Check(producer.End(),"first epoch end");Check(producer.OpenEpoch(72),"healthy allocation transition");
    Check(producer.Allocated(),"allocated flag remains sticky during transition");
    Check(!producer.OpenEpoch(73),"cannot replace an unsealed allocation epoch");
    Check(!producer.CompactSource(first.image.srv.Get()),"old source rejected in new epoch");
    auto second=Target(d,19,11,Storage::CompactScene,72);
    auto derived=Tex(d,19,11,1);
    Check(producer.Adopt(derived.texture.Get(),second.image.srv.Get()),"derived allocation in new epoch");
    Check(producer.CompactSource(derived.srv.Get()),"derived source carries new provenance");
    // Reusing immutable objects and their recipes performs no compilation.
    programs.Observe(producer);Check(producer.Compilations()==compilations,"epoch reuses prepared bytecode");
    Check(producer.Catalog(catalog.data(),2,count)&&count==2,"reopened catalog");
    // A worker publishes another object between snapshot and sealing. Even
    // byte-identical objects must be represented by their actual identities.
    Ptr<ID3D11PixelShader> another;
    HR(d->CreatePixelShader(programs.code[1]->GetBufferPointer(),programs.code[1]->GetBufferSize(),nullptr,&another),"later native object");
    Check(producer.Observe(another.Get(),Bytes(programs.code[1].Get()),programs.recipes[1]),"prepare later catalog object");
    Check(!producer.Seal(72,second.image.srv.Get(),{catalog.data(),2},127),"stale catalog snapshot rejected");
    Check(producer.Catalog(catalog.data(),3,count)&&count==3,"refresh complete catalog");
    Check(!producer.Seal(72,first.image.srv.Get(),{catalog.data(),count},127),"stale source cannot seal");
    Check(!producer.Seal(72,second.image.srv.Get(),{catalog.data(),count},126),"incomplete readiness cannot seal");
    Check(producer.Seal(72,second.image.srv.Get(),{catalog.data(),count},127),"second epoch seal");
    Check(producer.Begin({72,1,1,19,11}),"second generation selected camera");
    rt=second.view.Get();c->OMSetRenderTargets(1,&rt,nullptr);geometry.Bind(c,19,11);
    // These are deliberately the previous epoch's cached camera objects.
    c->VSSetShader(static_cast<ID3D11VertexShader*>(oldVS),nullptr,0);c->PSSetShader(another.Get(),nullptr,0);
    Check(producer.BindRaster(c),"cached object survives healthy epoch");
    Bound(c,producer.Select(programs.vertex.Get(),afw_compact_shader::Stage::Vertex),
        producer.Select(another.Get(),afw_compact_shader::Stage::Pixel));
    Check(producer.End(),"second epoch end");
    Check(!producer.OpenEpoch(72)&&!producer.OpenEpoch(0),"generation must increase");
    producer.Reject("explicit_fixture_fault");Check(!producer.OpenEpoch(73),"fault cannot reopen native fallback");
    Check(producer.Allocated(),"fault preserves compact allocation ownership");c->ClearState();
}
static void CaptureRejections(ID3D11Device* d,const std::filesystem::path& tree,const std::filesystem::path& cache){
    Includes includes;includes.native=tree/"native";Programs programs(d,includes);
    for(bool changeRecipe:{false,true}){AFW::Compact::Producer producer;
        Check(producer.Observe(programs.vertex.Get(),Bytes(programs.code[0].Get()),programs.recipes[0]),"captured native object");
        auto recipe=programs.recipes[0];auto code=afw_compact_shader::Bytes(Bytes(programs.code[0].Get()).begin(),Bytes(programs.code[0].Get()).end());
        if(changeRecipe)recipe.flags^=D3DCOMPILE_SKIP_OPTIMIZATION;else code.back()^=1;
        Check(!producer.Observe(programs.vertex.Get(),code,recipe),"inconsistent native capture rejected");
        Check(!producer.Prepare(d,tree/"native",tree/"overlay",cache,CompilerIdentity()),"cannot hydrate an inconsistent capture");
        Check(producer.Compilations()==0&&!producer.Allocated(),"failed capture cannot activate or compile variants");
    }
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage frozenTree hardware|warp cacheDirectory");const bool warp=std::string(argv[2])=="warp";
    Check(warp||std::string(argv[2])=="hardware","device selection");Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    const auto cold=Qualify(d.Get(),c.Get(),argv[1],argv[3],false);
    const auto warm=Qualify(d.Get(),c.Get(),argv[1],argv[3],true);
    const auto draws=cold+warm;
    Rejections(d.Get(),c.Get(),argv[1],argv[3]);Epochs(d.Get(),c.Get(),argv[1],argv[3]);
    CaptureRejections(d.Get(),argv[1],argv[3]);c->ClearState();c->Flush();
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T bytes=0;queue->GetMessage(i,nullptr,&bytes);std::vector<char> data(bytes);
        auto message=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(queue->GetMessage(i,message,&bytes),"debug message");
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<message->pDescription<<"\n";throw std::runtime_error("D3D warning");}}
    std::cout<<"COMPACT BINDINGS PASS device="<<argv[2]<<" gpuDraws="<<draws<<" frames=12 allocationEpochs=2 rejectionCases=7 captureRejections=2 warmCompilations=0 preexistingCache=1 cachedCameraObjects=1 independentNativePixels=1 fullCompactPixels=1 depthOnly=1 catalogRaceRejected=1 noD3DWarnings=1 liveReady=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
