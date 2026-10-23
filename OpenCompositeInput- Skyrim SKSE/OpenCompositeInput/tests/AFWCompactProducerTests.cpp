#include "AFWCompactFeatureFixture.h"
#include "AFW/CompactProducer.h"
#pragma warning(push)
#pragma warning(disable: 4244 4838)
#include "Features/ScreenSpaceShadows/bend_sss_cpu.h"
#pragma warning(pop)

static afw_compact_shader::Digest CompilerIdentity(){
    HMODULE module=nullptr;Check(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&D3DCompile),&module),"actual compiler module");
    std::array<wchar_t,32768> path{};Check(GetModuleFileNameW(module,path.data(),UINT(path.size()))!=0,"compiler path");
    const auto bytes=Read(path.data());afw_compact_shader::Digest hash{};
    Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},hash),"compiler SHA");return hash;
}
struct Program {AFW::Compact::Recipe recipe;Ptr<ID3DBlob> original;Ptr<ID3D11ComputeShader> native;bool right=false,terrain=false,sync=false;};
static std::vector<Program> Programs(ID3D11Device* d,Includes& inc){
    std::vector<Program> result;
    for(bool terrain:{false,true})for(unsigned kind=0;kind<3;++kind){
        Program p;p.right=kind==1;p.terrain=terrain;p.sync=kind==2;
        p.recipe.path=p.sync?"ScreenSpaceShadows/StereoSyncCS.hlsl":"ScreenSpaceShadows/RaymarchCS.hlsl";
        p.recipe.entry="main";p.recipe.profile="cs_5_0";p.recipe.flags=D3DCOMPILE_OPTIMIZATION_LEVEL3;
        p.recipe.macros={{"VR","1"},{"WINPC","1"},{"DX11","1"},{"COMPUTESHADER","1"}};
        if(p.sync)p.recipe.macros.emplace_back("FRAMEBUFFER","1");else p.recipe.macros.emplace_back("SAMPLE_COUNT","64");
        if(p.right)p.recipe.macros.emplace_back("RIGHT","1");if(terrain)p.recipe.macros.emplace_back("TERRAIN_BLENDING","1");
        std::vector<D3D_SHADER_MACRO> defs;for(const auto& [name,value]:p.recipe.macros)defs.push_back({name.c_str(),value->c_str()});
        defs.push_back({nullptr,nullptr});
        const auto captured=AFW::Compact::Recipe::Capture((std::filesystem::path(L"Data/Shaders")/p.recipe.path).c_str(),
            "main","cs_5_0",p.recipe.flags,defs.data());
        Check(captured.path==p.recipe.path&&captured.macros==p.recipe.macros&&captured.flags==p.recipe.flags,"actual compiler recipe capture");
        defs.pop_back();
        p.original=Compile(inc,Read(inc.Path(p.recipe.path.c_str())),-1,defs);
        HR(d->CreateComputeShader(p.original->GetBufferPointer(),p.original->GetBufferSize(),nullptr,&p.native),"native producer CS");
        result.push_back(std::move(p));
    }return result;
}
static Texture Depth(ID3D11Device* d,UINT w,UINT h,bool packed,bool terrain){
    Texture t;const UINT width=packed?w*2:w;std::vector<float> data(width*h);
    for(UINT y=0;y<h;++y)for(UINT x=0;x<width;++x){const UINT sx=x%w;
        data[y*width+x]=sx>w/3&&sx<w/2&&y>h/4&&y<3*h/4?.28f:.53f+float((sx+y)%7)*.0005f;}
    D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=terrain?DXGI_FORMAT_R32_FLOAT:DXGI_FORMAT_R24G8_TYPELESS;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint32_t> normalized(data.size());for(size_t i=0;i<data.size();++i)normalized[i]=uint32_t(std::round(data[i]*16777215.f));
    D3D11_SUBRESOURCE_DATA initial{terrain?static_cast<const void*>(data.data()):normalized.data(),width*4,0};
    HR(d->CreateTexture2D(&td,&initial,&t.texture),"actual shadow depth format");
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=terrain?td.Format:DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MipLevels=1;
    HR(d->CreateShaderResourceView(t.texture.Get(),&sd,&t.srv),"actual shadow depth SRV");return t;
}
static std::vector<float> ReadShadow(ID3D11Device* d,ID3D11DeviceContext* c,Texture& t){
    c->ClearState();D3D11_TEXTURE2D_DESC desc{};t.texture->GetDesc(&desc);const UINT w=desc.Width,h=desc.Height;
    desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> copy;HR(d->CreateTexture2D(&desc,nullptr,&copy),"shadow staging");c->CopyResource(copy.Get(),t.texture.Get());
    D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(copy.Get(),0,D3D11_MAP_READ,0,&map),"shadow readback");
    std::vector<float> result(w*h);for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)
        result[y*w+x]=static_cast<const uint8_t*>(map.pData)[y*map.RowPitch+x]/255.f;
    c->Unmap(copy.Get(),0);return result;
}
static unsigned Sweep(ID3D11Device* d,ID3D11DeviceContext* c,Program& p,ID3D11ComputeShader* shader,
    Texture& depth,Texture& output,UINT w,UINT h,unsigned physicalEye){
    const float white[4]={1,1,1,1};c->ClearUnorderedAccessViewFloat(output.uavs[0].Get(),white);
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_BORDER;
    sd.BorderColor[0]=sd.BorderColor[1]=sd.BorderColor[2]=sd.BorderColor[3]=1;sd.MaxLOD=D3D11_FLOAT32_MAX;
    sd.MaxAnisotropy=1;
    Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"shadow border sampler");auto s=sampler.Get();
    c->CSSetSamplers(0,1,&s);auto srv=depth.srv.Get();auto uav=output.uavs[0].Get();
    c->CSSetShaderResources(0,1,&srv);c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);c->CSSetShader(shader,nullptr,0);
    float light[4]={physicalEye?.63f:-.57f,.27f,-.55f,1.f};int viewport[2]={int(w),int(h)},low[2]={0,0},high[2]={int(w),int(h)};
    const auto list=Bend::BuildDispatchList(light,viewport,low,high);
    Check(list.DispatchCount>0&&list.DispatchCount<=8,"production Bend dispatch list");
    for(int i=0;i<list.DispatchCount;++i){const auto& dispatch=list.Dispatch[i];Constants cb(p.original.Get());
        cb.Set("LightCoordinate",list.LightCoordinate_Shader,sizeof(list.LightCoordinate_Shader));
        cb.Set("WaveOffset",dispatch.WaveOffset_Shader,sizeof(dispatch.WaveOffset_Shader));
        float nearDepth=0,farDepth=1;cb.Set("NearDepthValue",&nearDepth,4);cb.Set("FarDepthValue",&farDepth,4);
        cb.Set("InvDepthTextureSize",F4{1.f/w,1.f/h,0,0});cb.Set("DynamicRes",F4{1,1,0,0});
        uint32_t samples=64,reads=3;cb.Set("DynamicSampleCount",&samples,4);cb.Set("DynamicReadCount",&reads,4);
        float thickness=.01f,bilinear=.02f,contrast=4;cb.Set("SurfaceThickness",&thickness,4);
        cb.Set("BilinearThreshold",&bilinear,4);cb.Set("ShadowContrast",&contrast,4);cb.Bind(d,c);
        c->Dispatch(dispatch.WaveCount[0],dispatch.WaveCount[1],dispatch.WaveCount[2]);
    }c->ClearState();return unsigned(list.DispatchCount);
}
static unsigned Qualify(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& tree,
    const std::filesystem::path& cache,bool warm,unsigned& frames){
    Includes inc;inc.native=afw_compact_shader::LongPath(tree/"native");auto programs=Programs(d,inc);
    AFW::Compact::Producer producer;Check(producer.Prepare(d,inc.native,tree/"overlay",cache,CompilerIdentity()),"prepare live producer");
    std::vector<ID3D11DeviceChild*> catalog;for(auto& p:programs){
        Check(producer.Observe(p.native.Get(),Bytes(p.original.Get()),p.recipe),producer.Failure().c_str());catalog.push_back(p.native.Get());}
    Check(producer.Count()==6,"all actual shadow recipes registered");
    const auto preparedCompilations=producer.Compilations();
    Check(warm?preparedCompilations==0&&producer.DiskHits()==12:preparedCompilations+producer.DiskHits()==12,"cold versus warm camera cache");
    constexpr UINT w=97,h=53;constexpr uint64_t gen=71;auto source=Depth(d,w,h,false,true);
    Check(afw_compact_work::Tag(source.texture.Get(),afw_compact_work::Storage::CompactScene,gen),"tag native-sized compact source");
    Check(producer.CompactSource(source.srv.Get()),"explicit compact source provenance");
    auto output=Tex(d,w,h,1,nullptr,DXGI_FORMAT_R8_UNORM);Check(producer.Adopt(output.texture.Get(),source.srv.Get()),"actual feature output adoption");
    Check(!producer.Seal(gen,source.srv.Get(),catalog,63),"partial pipeline readiness cannot seal");
    Check(!producer.Seal(gen,source.srv.Get(),std::span(catalog).first(5),127),"partial shader catalog cannot seal");
    Check(producer.Seal(gen,source.srv.Get(),catalog,127),"explicit complete epoch");
    unsigned gpu=0;uint32_t seq=0;
    for(bool terrain:{false,true})for(unsigned eye=0;eye<2;++eye){
        auto& p=programs[(terrain?3:0)+eye]; // left,right,sync for each depth format
        auto depth=Depth(d,w,h,false,terrain),packed=Depth(d,w,h,true,terrain);
        Check(afw_compact_work::Tag(depth.texture.Get(),afw_compact_work::Storage::CompactScene,gen),"same epoch depth");
        auto nativeOutput=Tex(d,w*2,h,1,nullptr,DXGI_FORMAT_R8_UNORM);
        Check(producer.Begin({gen,seq,eye,w,h}),"alternating frame receipt");AFW::Compact::Frame current;
        Check(producer.Current(current)&&current.physicalEye==eye&&current.width==w,"physical camera owns full image");
        Check(producer.Views(depth.srv.Get(),output.uavs[0].Get()),"actual producer pass views");
        // Production uses one native recipe as the identity for both compact
        // cameras; RIGHT is a packed-image offset, never the physical eye.
        auto selected=producer.Select(programs[terrain?3:0].native.Get(),afw_compact_shader::Stage::Compute);
        Check(selected&&selected!=p.native.Get(),"selected prepared camera object");
        gpu+=Sweep(d,c,p,static_cast<ID3D11ComputeShader*>(selected),depth,output,w,h,eye);
        gpu+=Sweep(d,c,p,p.native.Get(),packed,nativeOutput,w,h,eye);
        const auto actual=ReadShadow(d,c,output),expected=ReadShadow(d,c,nativeOutput);
        auto nativeMin=expected,nativeMax=expected;unsigned nativeDifferences=0;
        // Bend's overlapping wave writes are not deterministic at a handful
        // of boundary pixels even with an identical native shader and input.
        // Measure that envelope; permit only a one-pixel boundary neighborhood
        // beyond it, with strict total error/affected-pixel limits.
        for(unsigned repeat=0;repeat<3;++repeat){
            gpu+=Sweep(d,c,p,p.native.Get(),packed,nativeOutput,w,h,eye);
            const auto repeated=ReadShadow(d,c,nativeOutput);
            for(size_t i=0;i<expected.size();++i){nativeMin[i]=std::min(nativeMin[i],repeated[i]);nativeMax[i]=std::max(nativeMax[i],repeated[i]);}
        }
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const UINT i=y*w*2+x+(eye?w:0);
            if(nativeMax[i]-nativeMin[i]>1.01f/255)++nativeDifferences;}
        unsigned shadowed=0,mismatches=0,nativeShadowed=0;float maxDiff=0,sumDiff=0;for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){
            const float a=actual[y*w+x],e=expected[y*w*2+x+(eye?w:0)];
            const auto diff=std::abs(a-e);maxDiff=std::max(maxDiff,diff);sumDiff+=diff;
            if(diff>1.01f/255){
                ++mismatches;float low=1,high=0;
                for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){const int nx=int(x)+dx,ny=int(y)+dy;
                    if(nx<0||ny<0||nx>=int(w)||ny>=int(h))continue;
                    const auto index=UINT(ny)*w*2+UINT(nx)+(eye?w:0);low=std::min(low,nativeMin[index]);high=std::max(high,nativeMax[index]);}
                Check(a>=low-1.01f/255&&a<=high+1.01f/255,"shadow error exceeds measured one-pixel native boundary");
            }
            if(a<.99f)++shadowed;if(e<.99f)++nativeShadowed;
        }std::cout<<"SHADOW COMPARE terrain="<<terrain<<" eye="<<eye<<" differences="<<mismatches<<" max="<<maxDiff<<" mean="<<sumDiff/(w*h)<<" compactOcclusion="<<shadowed<<" nativeOcclusion="<<nativeShadowed<<" nativeRepeatDifferences="<<nativeDifferences<<"\n";
        Check(mismatches<=w*h/100&&sumDiff/(w*h)<.002f,"shadow boundary error remains below one percent and mean .002");
        Check(shadowed>0,"test includes actual occlusion");
        Check(producer.End(),"finished source frame");++seq;++frames;
    }
    Check(producer.Compilations()==preparedCompilations,"no compilation during compact frames");
    Check(!producer.Begin({gen,seq,1u-(seq&1u),w,h}),"wrong camera receipt faults epoch");
    AFW::Compact::Frame invalid;
    Check(producer.Allocated()&&!producer.Current(invalid),"fault retains compact allocation identity");
    return gpu;
}
static void Rejections(ID3D11Device* d,const std::filesystem::path& tree,const std::filesystem::path& cache){
    Includes inc;inc.native=afw_compact_shader::LongPath(tree/"native");auto programs=Programs(d,inc);
    const auto compiler=CompilerIdentity();
    for(unsigned test=0;test<7;++test){
        AFW::Compact::Producer producer;Check(producer.Prepare(d,inc.native,tree/"overlay",cache,compiler),"rejection prepare");
        std::vector<ID3D11DeviceChild*> catalog;for(auto& p:programs){
            Check(producer.Observe(p.native.Get(),Bytes(p.original.Get()),p.recipe),"rejection catalog");catalog.push_back(p.native.Get());}
        auto source=Depth(d,97,53,false,true);auto output=Tex(d,97,53,1,nullptr,DXGI_FORMAT_R8_UNORM);
        afw_compact_work::Tag(source.texture.Get(),afw_compact_work::Storage::CompactScene,71);
        Check(producer.Adopt(output.texture.Get(),source.srv.Get()),"rejection output");
        if(test==0){auto unknown=Depth(d,97,53,false,true);auto child=Tex(d,97,53,1);
            Check(!producer.Adopt(child.texture.Get(),unknown.srv.Get()),"untagged parent rejected");continue;}
        if(test==1){auto independent=Depth(d,97,53,false,true);auto child=Tex(d,97,53,1);
            afw_compact_work::Tag(independent.texture.Get(),afw_compact_work::Storage::IndependentNative,71);
            Check(!producer.Adopt(child.texture.Get(),independent.srv.Get()),"independent image cannot own compact effects");continue;}
        if(test==2){Check(!producer.Seal(72,source.srv.Get(),catalog,127),"stale source epoch rejected");continue;}
        Check(producer.Seal(71,source.srv.Get(),catalog,127),"rejection seal");
        if(test==3){Check(!producer.Begin({71,0,0,98,53}),"frame larger than actual image rejected");}
        else {Check(producer.Begin({71,0,0,97,53}),"rejection frame");
            if(test==4){auto unknown=Depth(d,97,53,false,true);Check(!producer.Views(unknown.srv.Get(),output.uavs[0].Get()),"unknown source view rejected");}
            if(test==5){auto stale=Depth(d,97,53,false,true);afw_compact_work::Tag(stale.texture.Get(),afw_compact_work::Storage::CompactScene,70);
                Check(!producer.Views(stale.srv.Get(),output.uavs[0].Get()),"stale depth generation rejected");}
            if(test==6){Check(!producer.Observe(programs[0].native.Get(),Bytes(programs[0].original.Get()),programs[0].recipe),"creation inside sealed frame rejected");}
        }
        Check(producer.Allocated()&&producer.Select(programs[0].native.Get(),afw_compact_shader::Stage::Compute)==nullptr,"fault never binds packed native on compact targets");
    }
    const D3D_SHADER_MACRO nullValue[]={{"FEATURE",nullptr},{nullptr,nullptr}},emptyValue[]={{"FEATURE",""},{nullptr,nullptr}};
    const auto nullRecipe=AFW::Compact::Recipe::Capture(L"Data\\Shaders\\test.hlsl","main","cs_5_0",0,nullValue);
    const auto emptyRecipe=AFW::Compact::Recipe::Capture(L"Data\\Shaders\\test.hlsl","main","cs_5_0",0,emptyValue);
    Check(nullRecipe.macros!=emptyRecipe.macros,"null and empty macro definitions remain distinct");
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage frozenTree hardware|warp cacheDirectory");
    const bool warp=std::string(argv[2])=="warp";Check(warp||std::string(argv[2])=="hardware","device choice");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> q;HR(d.As(&q),"debug queue");unsigned frames=0;
    const auto cold=Qualify(d.Get(),c.Get(),argv[1],argv[3],false,frames);
    const auto warm=Qualify(d.Get(),c.Get(),argv[1],argv[3],true,frames);
    const unsigned gpu=cold+warm;
    Rejections(d.Get(),argv[1],argv[3]);
    c->ClearState();c->Flush();for(UINT64 i=0;i<q->GetNumStoredMessages();++i){SIZE_T n=0;q->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto msg=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
        HR(q->GetMessage(i,msg,&n),"D3D message");if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<msg->pDescription<<"\n";throw std::runtime_error("D3D warning");}}
    std::cout<<"COMPACT PRODUCER PASS device="<<argv[2]<<" frames="<<frames<<" gpuDispatches="<<gpu<<" recipes=6 rejectionCases=7 warmCompilations=0 boundaryTolerancePixels=1 fullPerEyeGrid=1 noD3DWarnings=1 liveReady=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
