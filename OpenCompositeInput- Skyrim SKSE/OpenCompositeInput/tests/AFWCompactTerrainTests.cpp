#include "AFWCompactFeatureFixture.h"
#include "AFW/CompactProducer.h"

static afw_compact_shader::Digest CompilerIdentity(){
    HMODULE module=nullptr;Check(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&D3DCompile),&module),"compiler module");
    std::array<wchar_t,32768> path{};Check(GetModuleFileNameW(module,path.data(),UINT(path.size()))!=0,"compiler path");
    const auto bytes=Read(path.data());afw_compact_shader::Digest hash{};
    Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},hash),"compiler hash");return hash;
}
static Texture Scalar(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,const std::vector<float>* input=nullptr){
    Texture t;D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
    td.Format=format;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    const bool depth=format==DXGI_FORMAT_R24G8_TYPELESS;
    if(!depth)td.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;
    std::vector<uint32_t> normalized;if(input&&depth){normalized.resize(input->size());
        for(size_t i=0;i<input->size();++i)normalized[i]=uint32_t(std::round((*input)[i]*16777215.f));}
    std::vector<uint16_t> normalized16;const bool unorm16=format==DXGI_FORMAT_R16_UNORM;
    if(input&&unorm16){normalized16.resize(input->size());for(size_t i=0;i<input->size();++i)normalized16[i]=uint16_t(std::round((*input)[i]*65535.f));}
    Check(!input||depth||unorm16||format==DXGI_FORMAT_R32_FLOAT,"input scalar format");
    D3D11_SUBRESOURCE_DATA initial{input?(depth?static_cast<const void*>(normalized.data()):unorm16?static_cast<const void*>(normalized16.data()):input->data()):nullptr,w*(unorm16?2u:4u),0};
    HR(d->CreateTexture2D(&td,input?&initial:nullptr,&t.texture),"scalar texture");
    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=depth?DXGI_FORMAT_R24_UNORM_X8_TYPELESS:format;
    srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
    HR(d->CreateShaderResourceView(t.texture.Get(),&srv,&t.srv),"scalar SRV");
    if(!depth){Ptr<ID3D11UnorderedAccessView> u;HR(d->CreateUnorderedAccessView(t.texture.Get(),nullptr,&u),"scalar UAV");t.uavs.push_back(u);}
    return t;
}
static std::vector<float> ReadScalar(ID3D11Device* d,ID3D11DeviceContext* c,Texture& image){
    c->ClearState();D3D11_TEXTURE2D_DESC td{};image.texture->GetDesc(&td);const UINT w=td.Width,h=td.Height;
    td.Usage=D3D11_USAGE_STAGING;td.BindFlags=0;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"scalar staging");c->CopyResource(staging.Get(),image.texture.Get());
    D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map),"scalar readback");std::vector<float> result(w*h);
    for(UINT y=0;y<h;++y){const auto row=static_cast<const uint8_t*>(map.pData)+y*map.RowPitch;
        for(UINT x=0;x<w;++x)result[y*w+x]=td.Format==DXGI_FORMAT_R16_UNORM?reinterpret_cast<const uint16_t*>(row)[x]/65535.f:reinterpret_cast<const float*>(row)[x];}
    c->Unmap(staging.Get(),0);return result;
}
struct Program {
    AFW::Compact::Recipe recipe;Ptr<ID3DBlob> code;Ptr<ID3D11ComputeShader> native;
    Program(ID3D11Device* d,Includes& includes){
        recipe.path="TerrainBlending/DepthBlend.hlsl";recipe.entry="main";recipe.profile="cs_5_0";recipe.flags=D3DCOMPILE_OPTIMIZATION_LEVEL3;
        recipe.macros={{"VR","1"},{"CSHADER","1"}};
        code=Compile(includes,Read(includes.Path(recipe.path.c_str())),-1,{{"VR","1"},{"CSHADER","1"}});
        HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&native),"native depth merge");
    }
};
static void Prepare(AFW::Compact::Producer& producer,ID3D11Device* d,const std::filesystem::path& tree,const std::filesystem::path& cache,Program& program,Texture& source){
    Check(producer.Prepare(d,tree/"native",tree/"overlay",cache,CompilerIdentity()),"terrain preparation");
    Check(producer.Observe(program.native.Get(),Bytes(program.code.Get()),program.recipe),producer.Failure().c_str());
    ID3D11DeviceChild* catalog[]={program.native.Get()};Check(producer.Seal(81,source.srv.Get(),catalog,127),"terrain seal");
}
static unsigned Qualify(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& tree,const std::filesystem::path& cache,bool warm){
    Includes includes;includes.native=tree/"native";Program program(d,includes);AFW::Compact::Producer producer;
    constexpr UINT w=19,h=11;const DXGI_FORMAT formats[]={DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R16_UNORM,DXGI_FORMAT_R32_FLOAT};
    std::array<Texture,3> outputs,control;for(size_t i=0;i<3;++i){outputs[i]=Scalar(d,w,h,formats[i]);control[i]=Scalar(d,w*2,h,formats[i]);
        Check(afw_compact_work::Tag(outputs[i].texture.Get(),afw_compact_work::Storage::CompactScene,81),"output tag");}
    Prepare(producer,d,tree,cache,program,outputs[0]);const auto compilations=producer.Compilations();
    Check(!warm||compilations==0,"warm terrain variants");unsigned dispatches=0;
    for(uint32_t sequence=0;sequence<4;++sequence){const unsigned eye=sequence&1u;
        Check(producer.Begin({81,sequence,eye,w,h}),"terrain frame");
        std::array<std::vector<float>,2> values;for(auto& v:values)v.resize(w*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){values[0][y*w+x]=.7f+.003f*x+.01f*eye;
            values[1][y*w+x]=x<w/2?.1f+.005f*y:.9f;}
        std::array<Texture,2> inputs,packed;
        for(size_t i=0;i<2;++i){const auto format=sequence<2?DXGI_FORMAT_R24G8_TYPELESS:DXGI_FORMAT_R16_UNORM;
            inputs[i]=Scalar(d,w,h,format,&values[i]);Check(afw_compact_work::Tag(inputs[i].texture.Get(),afw_compact_work::Storage::CompactScene,81),"input tag");
            std::vector<float> stereo(w*2*h,.98f);for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)stereo[y*w*2+x+eye*w]=values[i][y*w+x];
            packed[i]=Scalar(d,w*2,h,format,&stereo);}
        const std::array<ID3D11ShaderResourceView*,2> views{inputs[0].srv.Get(),inputs[1].srv.Get()};
        const std::array<ID3D11UnorderedAccessView*,3> uavs{outputs[0].uavs[0].Get(),outputs[1].uavs[0].Get(),outputs[2].uavs[0].Get()};
        c->ClearState();c->CSSetShaderResources(0,2,views.data());c->CSSetUnorderedAccessViews(0,3,uavs.data(),nullptr);
        c->CSSetShader(program.native.Get(),nullptr,0);
        // A stale packed-size CB must be replaced only for this pass.
        const uint32_t oldDimensions[]={w*2,h,111,222};D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.Usage=D3D11_USAGE_IMMUTABLE;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA initial{oldDimensions};Ptr<ID3D11Buffer> oldBuffer;HR(d->CreateBuffer(&bd,&initial,&oldBuffer),"old bounds CB");
        auto rawBuffer=oldBuffer.Get();c->CSSetConstantBuffers(0,1,&rawBuffer);
        Check(producer.DispatchTerrainDepth(c,program.native.Get(),views,uavs),producer.Failure().c_str());++dispatches;
        Ptr<ID3D11Buffer> restored;Ptr<ID3D11ComputeShader> restoredShader;c->CSGetConstantBuffers(0,1,&restored);c->CSGetShader(&restoredShader,nullptr,nullptr);
        Check(restored==oldBuffer&&restoredShader==program.native,"terrain pass restores native logical state");
        std::array<std::vector<float>,3> actual;for(size_t i=0;i<3;++i)actual[i]=ReadScalar(d,c,outputs[i]);
        c->ClearState();Constants constants(program.code.Get());constants.Set("BlendSize",oldDimensions,8);constants.Bind(d,c);
        ID3D11ShaderResourceView* packedViews[]={packed[0].srv.Get(),packed[1].srv.Get()};
        ID3D11UnorderedAccessView* packedOutputs[]={control[0].uavs[0].Get(),control[1].uavs[0].Get(),control[2].uavs[0].Get()};
        c->CSSetShaderResources(0,2,packedViews);c->CSSetUnorderedAccessViews(0,3,packedOutputs,nullptr);
        c->CSSetShader(program.native.Get(),nullptr,0);c->Dispatch((w*2+7)/8,(h+7)/8,1);++dispatches;
        for(size_t i=0;i<3;++i){const auto expected=ReadScalar(d,c,control[i]);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const float value=actual[i][y*w+x];Near(value,expected[y*w*2+x+eye*w],"same native-eye depth merge pixels");
                Near(value,i==2?values[0][y*w+x]:std::min(values[0][y*w+x],values[1][y*w+x]),"nontrivial merged depth");}}
        Check(producer.End(),"terrain frame end");
    }
    Check(producer.Compilations()==compilations,"no terrain frame compilation");return dispatches;
}
static unsigned EngineRouting(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& tree,const std::filesystem::path& cache){
    using afw_compact_work::Storage;Includes includes;includes.native=tree/"native";Program program(d,includes);
    AFW::Compact::Producer producer;constexpr UINT w=19,h=11;
    std::array<Texture,3> compact,independent;
    const DXGI_FORMAT formats[]={DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R16_UNORM,DXGI_FORMAT_R32_FLOAT};
    for(size_t i=0;i<3;++i){compact[i]=Scalar(d,w,h,formats[i]);independent[i]=Scalar(d,w,h,formats[i]);
        Check(afw_compact_work::Tag(compact[i].texture.Get(),Storage::CompactScene,81),"engine compact tag");
        Check(afw_compact_work::Tag(independent[i].texture.Get(),Storage::IndependentNative,81),"engine independent tag");}
    Prepare(producer,d,tree,cache,program,compact[0]);const auto compiles=producer.Compilations();
    Ptr<ID3D11ComputeShader> unrelated;HR(d->CreateComputeShader(program.code->GetBufferPointer(),program.code->GetBufferSize(),nullptr,&unrelated),"uncataloged bound CS");
    AFW::Compact::Producer inactive;Check(inactive.RouteEngineCompute(nullptr,unrelated.Get())==unrelated.Get(),"native route is inert before compact allocation");
    std::vector<float> main(w*h),terrain(w*h);for(UINT i=0;i<w*h;++i){main[i]=.6f+.001f*(i%w);terrain[i]=(i%w)<w/2?.2f+.001f*(i/w):.9f;}
    auto a=Scalar(d,w,h,DXGI_FORMAT_R16_UNORM,&main),b=Scalar(d,w,h,DXGI_FORMAT_R16_UNORM,&terrain);
    const uint32_t dimensions[]={w,h,0,0};unsigned draws=0;
    ID3D11ComputeShader* cached=nullptr;
    for(uint32_t sequence=0;sequence<4;++sequence){const unsigned eye=sequence&1u;Check(producer.Begin({81,sequence,eye,w,h}),"engine compute frame");
        for(unsigned domain=0;domain<2;++domain){c->ClearState();auto& images=domain?independent:compact;
            ID3D11ShaderResourceView* inputs[]={a.srv.Get(),b.srv.Get()};ID3D11UnorderedAccessView* outputs[]={images[0].uavs[0].Get(),images[1].uavs[0].Get(),images[2].uavs[0].Get()};
            // This is the actual target state AFTER native SetDirtyStates;
            // the old bound CS is deliberately unrelated to the new wrapper.
            c->CSSetShaderResources(0,2,inputs);c->CSSetUnorderedAccessViews(0,3,outputs,nullptr);c->CSSetShader(unrelated.Get(),nullptr,0);
            auto selected=producer.RouteEngineCompute(c,domain?cached:program.native.Get());Check(selected,producer.Failure().c_str());
            Ptr<ID3D11ComputeShader> stillBound;c->CSGetShader(&stillBound,nullptr,nullptr);Check(stillBound==unrelated,"route does not prematurely bind cached CS");
            Check(domain?selected==program.native.Get():selected!=program.native.Get(),"wrapper domain normalized");
            if(!domain){cached=selected;Check(cached==producer.Select(program.native.Get(),afw_compact_shader::Stage::Compute),"selected physical camera object");}
            Constants constants(program.code.Get());constants.Set("BlendSize",dimensions,8);constants.Bind(d,c);
            // Native Renderer binds the private wrapper AFTER the route.
            c->CSSetShader(selected,nullptr,0);c->Dispatch((w+7)/8,(h+7)/8,1);++draws;
            for(size_t i=0;i<3;++i){const auto pixels=ReadScalar(d,c,images[i]);for(UINT p=0;p<w*h;++p)
                Near(pixels[p],i==2?main[p]:std::min(main[p],terrain[p]),"engine full selected/native pixels");}
        }
        Check(producer.End(),"engine compute end");
    }
    // Native independent shaders do not need an invented compact recipe.
    Check(producer.Begin({81,4,0,w,h}),"independent-only frame");c->ClearState();auto nativeOutput=independent[0].uavs[0].Get();
    c->CSSetUnorderedAccessViews(0,1,&nativeOutput,nullptr);Check(producer.RouteEngineCompute(c,unrelated.Get())==unrelated.Get(),"uncataloged independent shader stays native");
    Check(producer.End(),"independent-only end");Check(producer.Compilations()==compiles,"engine routing never compiles");
    for(unsigned test=0;test<7;++test){c->ClearState();AFW::Compact::Producer invalid;Prepare(invalid,d,tree,cache,program,compact[0]);
        Check(invalid.Begin({81,0,0,w,h}),"invalid engine route frame");
        auto bad=Scalar(d,w,h,DXGI_FORMAT_R32_FLOAT);
        if(test!=1)Check(afw_compact_work::Tag(bad.texture.Get(),test==3?Storage::IndependentNative:Storage::CompactScene,test==2?80:81),"bad engine tag");
        ID3D11UnorderedAccessView* outputs[]={compact[0].uavs[0].Get(),bad.uavs[0].Get()};
        if(test!=0)c->CSSetUnorderedAccessViews(0,2,outputs,nullptr);
        c->CSSetShader(unrelated.Get(),nullptr,0);
        Ptr<ID3D11DeviceContext> deferred;if(test==6)HR(d->CreateDeferredContext(0,&deferred),"deferred route context");
        Check(!invalid.RouteEngineCompute(test==6?deferred.Get():c,test==4?unrelated.Get():test==5?nullptr:program.native.Get()),"invalid engine compute rejected");
        Ptr<ID3D11ComputeShader> unchanged;c->CSGetShader(&unchanged,nullptr,nullptr);Check(unchanged==unrelated,"rejected route leaves CS unchanged");
        Check(invalid.Allocated()&&!invalid.OpenEpoch(82),"engine route failure cannot enable packed fallback");
    }
    c->ClearState();std::cout<<"COMPACT ENGINE COMPUTE PASS gpuDispatches="<<draws<<" frames=5 rejectionCases=7 actualUAVDomain=1 lateBind=1 independentNative=1 cachedObjects=1 frameCompilations=0 liveReady=0\n";
    return draws;
}
static unsigned capturedRecipes=0;
static void CaptureVisitor(ID3D11DeviceChild* shader,std::span<const uint8_t> code,const AFW::Compact::Recipe& recipe){
    Check(shader&&!code.empty()&&recipe.profile=="cs_5_0","complete pre-preparation capture export");++capturedRecipes;
}
static void WindowsIncludes(ID3D11Device* d,const std::filesystem::path& tree,const std::filesystem::path& cache){
    Includes includes;includes.native=tree/"native";
    // Actual installed source includes Common/Framebuffer.hlsli whereas the
    // filename is FrameBuffer.hlsli. Native Windows D3D already accepts it.
    const char* path="ISVolumetricLightingGenerateCS.hlsl";
    auto code=Compile(includes,Read(includes.Path(path)),-1,{{"VR","1"},{"CSHADER","1"}});
    Ptr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader),"native volume shader");
    AFW::Compact::Recipe recipe;recipe.path="isvolumetriclightinggeneratecs.HLSL";recipe.entry="main";recipe.profile="cs_5_0";
    recipe.flags=D3DCOMPILE_OPTIMIZATION_LEVEL3;recipe.macros={{"VR","1"},{"CSHADER","1"}};
    for(unsigned warm=0;warm<2;++warm){AFW::Compact::Producer producer;
        Check(producer.Observe(shader.Get(),Bytes(code.Get()),recipe),"pre-existing volume recipe capture");
        const auto before=capturedRecipes;Check(producer.VisitCaptured(CaptureVisitor)&&capturedRecipes==before+1,"native preflight includes early objects");
        Check(producer.Prepare(d,tree/"native",tree/"overlay",cache,CompilerIdentity()),producer.Failure().c_str());
        Check(producer.Count()==1&&(!warm||producer.Compilations()==0),"case-insensitive frozen shader/include preparation and warm cache");
        Check(!producer.VisitCaptured(CaptureVisitor)&&!producer.Allocated(),"preflight export cannot activate or replay prepared objects");
    }
    std::cout<<"COMPACT WINDOWS SOURCES PASS recipes=1 variants=2 earlyCapture=1 caseInsensitiveIncludes=1 warmCompilations=0 compactAllocated=0\n";
}
static void Rejections(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& tree,const std::filesystem::path& cache){
    Includes includes;includes.native=tree/"native";Program program(d,includes);
    for(unsigned test=0;test<7;++test){c->ClearState();AFW::Compact::Producer producer;
        auto source=Scalar(d,19,11,test==6?DXGI_FORMAT_R32_FLOAT:DXGI_FORMAT_R24G8_TYPELESS);Check(afw_compact_work::Tag(source.texture.Get(),afw_compact_work::Storage::CompactScene,81),"reject source tag");
        Prepare(producer,d,tree,cache,program,source);Check(producer.Begin({81,0,0,19,11}),"reject frame");
        std::array<Texture,3> output;const DXGI_FORMAT formats[]={DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R16_UNORM,DXGI_FORMAT_R32_FLOAT};
        for(size_t i=0;i<3;++i){output[i]=Scalar(d,i==2&&test==2?38:19,11,i==1&&test==3?DXGI_FORMAT_R32_FLOAT:formats[i]);
            Check(afw_compact_work::Tag(output[i].texture.Get(),i==2&&test==1?afw_compact_work::Storage::IndependentNative:afw_compact_work::Storage::CompactScene,
                i==2&&test==0?80:81),"rejected output tag");}
        const std::array<ID3D11ShaderResourceView*,2> inputs{source.srv.Get(),source.srv.Get()};
        const std::array<ID3D11UnorderedAccessView*,3> outputs{output[0].uavs[0].Get(),output[1].uavs[0].Get(),output[2].uavs[0].Get()};
        c->CSSetShaderResources(0,2,inputs.data());c->CSSetUnorderedAccessViews(0,3,outputs.data(),nullptr);c->CSSetShader(program.native.Get(),nullptr,0);
        if(test==4){ID3D11ShaderResourceView* empty=nullptr;c->CSSetShaderResources(0,1,&empty);}
        Ptr<ID3D11ComputeShader> unknown;if(test==5){HR(d->CreateComputeShader(program.code->GetBufferPointer(),program.code->GetBufferSize(),nullptr,&unknown),"unknown native shader");}
        Check(!producer.DispatchTerrainDepth(c,test==5?unknown.Get():program.native.Get(),inputs,outputs),"invalid terrain pass rejected");
        Check(producer.Allocated()&&!producer.OpenEpoch(82),"faulted terrain cannot reopen fallback");
    }
    c->ClearState();
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage frozenTree hardware|warp cacheDirectory");const bool warp=std::string(argv[2])=="warp";
    Check(warp||std::string(argv[2])=="hardware","device selection");Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    const auto cold=Qualify(d.Get(),c.Get(),argv[1],argv[3],false);
    const auto warm=Qualify(d.Get(),c.Get(),argv[1],argv[3],true);
    EngineRouting(d.Get(),c.Get(),argv[1],argv[3]);
    WindowsIncludes(d.Get(),argv[1],argv[3]);
    Rejections(d.Get(),c.Get(),argv[1],argv[3]);c->ClearState();c->Flush();
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T bytes=0;queue->GetMessage(i,nullptr,&bytes);std::vector<char> data(bytes);
        auto message=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(queue->GetMessage(i,message,&bytes),"debug message");
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<message->pDescription<<"\n";throw std::runtime_error("D3D warning");}}
    std::cout<<"COMPACT TERRAIN PASS device="<<argv[2]<<" gpuDispatches="<<cold+warm<<" frames=8 rejectionCases=7 warmCompilations=0 nativeFormats=1 fullPerEyeGrid=1 restoresBindings=1 noD3DWarnings=1 liveReady=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
