#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactRasterPass.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
using Stage=afw_compact_shader::Stage;
using Digest=afw_compact_shader::Digest;
using BytesVector=afw_compact_shader::Bytes;
static Digest Parse(const std::string& text){Check(text.size()==64,"digest length");Digest d{};
    for(size_t i=0;i<32;++i)d[i]=uint8_t(std::stoul(text.substr(i*2,2),nullptr,16));return d;}
static BytesVector Binary(const std::string& path,const std::string& hash){auto s=Read(afw_compact_shader::LongPath(path));
    BytesVector b(s.begin(),s.end());Digest actual{};Check(afw_compact_shader::Hash(b,actual)&&actual==Parse(hash),"code/upload receipt");return b;}
static Ptr<ID3D11DeviceChild> Shader(ID3D11Device* d,Stage stage,const BytesVector& code){
    if(stage==Stage::Vertex){Ptr<ID3D11VertexShader> s;HR(d->CreateVertexShader(code.data(),code.size(),nullptr,&s),"native VS");return s;}
    if(stage==Stage::Pixel){Ptr<ID3D11PixelShader> s;HR(d->CreatePixelShader(code.data(),code.size(),nullptr,&s),"native PS");return s;}
    Ptr<ID3D11ComputeShader> s;HR(d->CreateComputeShader(code.data(),code.size(),nullptr,&s),"native CS");return s;
}
static void SetShader(ID3D11DeviceContext* c,Stage stage,ID3D11DeviceChild* object){
    if(stage==Stage::Vertex){Ptr<ID3D11VertexShader> s;object->QueryInterface(IID_PPV_ARGS(&s));c->VSSetShader(s.Get(),nullptr,0);}
    else if(stage==Stage::Pixel){Ptr<ID3D11PixelShader> s;object->QueryInterface(IID_PPV_ARGS(&s));c->PSSetShader(s.Get(),nullptr,0);}
    else {Ptr<ID3D11ComputeShader> s;object->QueryInterface(IID_PPV_ARGS(&s));c->CSSetShader(s.Get(),nullptr,0);}
}
static Ptr<ID3D11DeviceChild> GetShader(ID3D11DeviceContext* c,Stage stage){
    if(stage==Stage::Vertex){Ptr<ID3D11VertexShader> s;c->VSGetShader(&s,nullptr,nullptr);return s;}
    if(stage==Stage::Pixel){Ptr<ID3D11PixelShader> s;c->PSGetShader(&s,nullptr,nullptr);return s;}
    Ptr<ID3D11ComputeShader> s;c->CSGetShader(&s,nullptr,nullptr);return s;
}
static Ptr<ID3D11Buffer> Buffer(ID3D11Device* d,const BytesVector& bytes){D3D11_BUFFER_DESC bd{};
    bd.ByteWidth=UINT(bytes.size());bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA init{bytes.data()};
    Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&init,&b),"native CB");return b;}
static void BindCB(ID3D11DeviceContext1* c,Stage stage,UINT slot,ID3D11Buffer* b,UINT first,UINT count){
    if(stage==Stage::Vertex)c->VSSetConstantBuffers1(slot,1,&b,&first,&count);
    else if(stage==Stage::Pixel)c->PSSetConstantBuffers1(slot,1,&b,&first,&count);
    else c->CSSetConstantBuffers1(slot,1,&b,&first,&count);
}
static Ptr<ID3D11Buffer> GetCB(ID3D11DeviceContext1* c,Stage stage,UINT slot,UINT& first,UINT& count){Ptr<ID3D11Buffer> b;
    if(stage==Stage::Vertex)c->VSGetConstantBuffers1(slot,1,&b,&first,&count);
    else if(stage==Stage::Pixel)c->PSGetConstantBuffers1(slot,1,&b,&first,&count);
    else c->CSGetConstantBuffers1(slot,1,&b,&first,&count);return b;
}
static BytesVector ReadCB(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Buffer* b){D3D11_BUFFER_DESC desc{};b->GetDesc(&desc);
    desc.BindFlags=desc.MiscFlags=desc.StructureByteStride=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Buffer> staging;HR(d->CreateBuffer(&desc,nullptr,&staging),"CB readback");c->CopyResource(staging.Get(),b);
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"CB map");BytesVector result(desc.ByteWidth);
    memcpy(result.data(),m.pData,result.size());c->Unmap(staging.Get(),0);return result;
}
struct Program {
    JSON row;Stage stage{};BytesVector code;afw_compact_shader::Key key;
    Ptr<ID3D11DeviceChild> native;std::array<afw_compact_shader::Code,2> variants;
    std::array<Ptr<ID3D11DeviceChild>,2> prepared;
    afw_compact_shared::ShaderLease lease;
};
struct Scene {JSON row;Program* vs=nullptr;Program* ps=nullptr;
    std::vector<std::string> names;std::vector<D3D11_INPUT_ELEMENT_DESC> elements;Ptr<ID3D11InputLayout> layout;
    afw_compact_raster::ScenePass pass;};
struct UploadData {Ptr<ID3D11Buffer> buffer;BytesVector bytes;afw_compact_shared::Upload upload;};
static void LayoutMetadata(ID3D11InputLayout* layout,std::span<const D3D11_INPUT_ELEMENT_DESC> elements){
    std::vector<afw_input_layout::Element> captured(elements.size());
    for(size_t i=0;i<elements.size();++i){const auto& e=elements[i];auto& v=captured[i];
        Check(e.SemanticName&&strlen(e.SemanticName)<sizeof(v.semantic),"fixture semantic bounds");strcpy_s(v.semantic,e.SemanticName);
        v.index=e.SemanticIndex;v.format=e.Format;v.slot=e.InputSlot;v.offset=e.AlignedByteOffset;v.classification=e.InputSlotClass;v.step=e.InstanceDataStepRate;}
    HR(layout->SetPrivateData(afw_input_layout::Layout,UINT(captured.size()*sizeof(captured[0])),captured.data()),"exact public fixture layout descriptors");
}
static UploadData Upload(ID3D11Device* d,ID3D11DeviceContext1* c,Program& p,const JSON& sample){UploadData data;
    if(sample.is_null())return data;
    data.bytes=Binary(sample["cpuPath"],sample["cpuSHA256"]);data.buffer=Buffer(d,data.bytes);
    const UINT first=sample["firstConstant"],count=sample["constantCount"];
    BindCB(c,p.stage,sample["slot"],data.buffer.Get(),first,count);
    data.upload={data.buffer.Get(),first,count,data.bytes};return data;
}
static JSON Sample(const Program& p,const JSON& key){if(key.is_null())return nullptr;
    for(const auto& sample:p.row["samples"])if(sample["key"]==key)return sample;
    throw std::runtime_error("missing captured sample");}
int main(int argc,char** argv)try{
    Check(argc==4,"usage hardware|warp pipelineJob report");const bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");auto job=JSON::parse(Read(argv[2]));
    Check(job["nativePrograms"]==151&&job["catalogRecipeReplays"]==379&&!job["wholePipelineReady"].get<bool>(),"scoped observed program bank");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");Ptr<ID3D11DeviceContext1> c1;HR(c.As(&c1),"ranged binding interface");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    Digest source{};Check(afw_compact_shader::SourceTree(job["nativeSource"].get<std::string>(),job["overlaySource"].get<std::string>(),source),"source contents");
    afw_compact_shader::Bank bank(d.Get());afw_compact_shader::DiskCache cache(std::filesystem::absolute(argv[3]).parent_path()/(warp?"pipeline-cache-warp":"pipeline-cache-hardware"));
    std::map<std::string,std::unique_ptr<Program>> programs;std::vector<afw_compact_shader::Key> required;
    UINT cacheLoads=0,sharedPrograms=0;
    for(const auto& row:job["programs"]){auto p=std::make_unique<Program>();p->row=row;p->stage=Stage(row["stage"].get<UINT>());
        p->code=Binary(row["nativeBytecodeFile"],row["nativeSHA256"]);p->native=Shader(d.Get(),p->stage,p->code);
        Check(afw_compact_shader::NoteCreation(p->native.Get(),p->stage,p->code),"public original shader identity");
        p->key.nativeCode=Parse(row["nativeSHA256"]);p->key.sourceTree=source;p->key.compiler=Parse(job["compilerSHA256"]);p->key.stage=p->stage;
        auto recipe=row["recipe"].dump();Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(recipe.data()),recipe.size()},p->key.recipe),"complete compiler recipe key");
        for(UINT eye=0;eye<2;++eye){const auto& v=row["variants"][eye];auto bytes=Binary(v["bytecodeFile"],v["sha256"]);
            Check(cache.Save({p->key,eye,bytes})&&cache.Load(p->key,eye,p->variants[eye])&&p->variants[eye].bytes==bytes,"persistent camera cache");++cacheLoads;}
        const UINT uploadBytes=row["samples"].empty()?704u:row["samples"][0]["bytes"].get<UINT>();
        Check(p->lease.Prepare(bank,d.Get(),p->native.Get(),p->stage,p->code,p->variants[0],p->variants[1],uploadBytes),"prepare coherent shader/dimension stage");
        sharedPrograms+=p->lease.DimensionsRequired();
        for(UINT eye=0;eye<2;++eye)p->prepared[eye]=bank.Prepared(p->native.Get(),eye);
        required.push_back(p->key);programs.emplace(row["nativeSHA256"],std::move(p));
    }
    std::vector<std::unique_ptr<Scene>> scenes;
    for(const auto& row:job["sceneCases"]){if(row["instances"].get<UINT>()<2||(row["instances"].get<UINT>()&1))continue;
        auto s=std::make_unique<Scene>();s->row=row;s->vs=programs.at(row["vertex"]).get();s->ps=programs.at(row["pixel"]).get();
        s->names.reserve(row["elements"].size());for(const auto& e:row["elements"])s->names.push_back(e["semantic"]);
        UINT index=0;for(const auto& e:row["elements"])s->elements.push_back({s->names[index++].c_str(),e["index"],DXGI_FORMAT(e["format"].get<UINT>()),e["slot"],e["offset"],
            D3D11_INPUT_CLASSIFICATION(e["classification"].get<UINT>()),e["step"]});
        HR(d->CreateInputLayout(s->elements.data(),UINT(s->elements.size()),s->vs->code.data(),s->vs->code.size(),&s->layout),"actual scene layout");
        LayoutMetadata(s->layout.Get(),s->elements);
        Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;HR(s->vs->native.As(&vs),"scene VS");HR(s->ps->native.As(&ps),"scene PS");
        Check(s->pass.Prepare(bank,d.Get(),vs.Get(),ps.Get(),s->layout.Get(),s->elements,s->vs->code,s->ps->code,
            s->vs->variants,s->ps->variants,704,704,145),"joint prepared scene pass");scenes.push_back(std::move(s));
    }
    auto root=Tex(d.Get(),3647,3647,2);Check(afw_compact_work::Tag(root.texture.Get(),afw_compact_work::Storage::CompactScene,145),"explicit fixture root registration");
    // Root SRV must identify mip zero. A smaller raster mip must not reduce
    // the shared scene dimensions used by depth/lighting sampling.
    Ptr<ID3D11RenderTargetView> rtv;D3D11_RENDER_TARGET_VIEW_DESC rd{};rd.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
    rd.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;rd.Texture2D.MipSlice=1;HR(d->CreateRenderTargetView(root.texture.Get(),&rd,&rtv),"compact mip RTV");
    D3D11_TEXTURE2D_DESC zd{};zd.Width=zd.Height=1823;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;zd.Format=DXGI_FORMAT_D32_FLOAT;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> z;Ptr<ID3D11DepthStencilView> dsv;HR(d->CreateTexture2D(&zd,nullptr,&z),"compact depth");HR(d->CreateDepthStencilView(z.Get(),nullptr,&dsv),"compact DSV");
    Check(afw_compact_work::Tag(z.Get(),afw_compact_work::Storage::CompactScene,145),"explicit depth registration");
    Check(bank.BeginEpoch(145,required),"isolated program epoch");size_t leases=0,bytesCompared=0,sceneLeases=0,negativeChecks=0,rangedLeases=0,retainedCompactBindings=0;
    const afw_compact_constants::Image nativeRoot{7294,3647};
    for(UINT eye=0;eye<2;++eye){const afw_compact_work::Frame frame{145,eye,eye};Check(bank.BeginFrame(145,eye,eye),"alternating physical camera frame");
        std::set<Stage> rangedStages;
        for(auto& [code,owner]:programs){auto& p=*owner;
            Check(bank.Select(p.native.Get(),p.stage,afw_compact_shader::TargetDomain::IndependentNative)==p.native.Get(),"independent work stays original");
            if(p.row["samples"].empty()){c->ClearState();SetShader(c.Get(),p.stage,p.native.Get());
                if(!p.lease.DimensionsRequired()){Check(p.lease.Begin(c.Get(),bank,frame,root.srv.Get(),nativeRoot,{}),"camera-only stage");
                    Check(GetShader(c.Get(),p.stage)==p.prepared[eye],"physical camera selection");p.lease.End();Check(GetShader(c.Get(),p.stage)==p.native,"native stage restoration");}
                continue;}
            for(const auto& sample:p.row["samples"]){c->ClearState();SetShader(c.Get(),p.stage,p.native.Get());auto upload=Upload(d.Get(),c1.Get(),p,sample);
                Check(p.lease.DimensionsRequired()&&p.lease.ConstantSlot()==sample["slot"],"named reflected shared ABI");
                Check(p.lease.Begin(c.Get(),bank,frame,root.srv.Get(),nativeRoot,upload.upload),"captured camera + root dimensions transaction");
                Check(GetShader(c.Get(),p.stage)==p.prepared[eye],"cached physical camera");UINT first=0,count=0;
                auto bound=GetCB(c1.Get(),p.stage,sample["slot"],first,count);Check(bound!=upload.buffer&&first==upload.upload.firstConstant&&count==upload.upload.constantCount,"owned exact CB range");
                auto expected=upload.bytes;const float dims[4]{3647,3647,1.f/3647,1.f/3647};
                memcpy(expected.data()+first*16+sample["offset"].get<UINT>(),dims,16);
                Check(ReadCB(d.Get(),c.Get(),bound.Get())==expected,"all captured bytes including material/lighting/tail preserved");bytesCompared+=expected.size();
                Check(!p.lease.Begin(c.Get(),bank,frame,root.srv.Get(),nativeRoot,upload.upload),"nested stage rejected");++negativeChecks;
                p.lease.End();bound=GetCB(c1.Get(),p.stage,sample["slot"],first,count);
                Check(bound==upload.buffer&&first==upload.upload.firstConstant&&count==upload.upload.constantCount&&GetShader(c.Get(),p.stage)==p.native,"exact native range and shader restored");
                Check(ReadCB(d.Get(),c.Get(),upload.buffer.Get())==upload.bytes,"provider upload never mutated");++leases;
                Check(p.lease.Begin(c.Get(),bank,frame,root.srv.Get(),nativeRoot,upload.upload,true),"native numeric dimensions with compact storage");
                bound=GetCB(c1.Get(),p.stage,sample["slot"],first,count);
                Check(bound==upload.buffer&&ReadCB(d.Get(),c.Get(),bound.Get())==upload.bytes,"native numeric dimensions retained exactly");
                p.lease.End();Check(GetShader(c.Get(),p.stage)==p.native,"native numeric shader restored");
                auto changed=upload.bytes;changed[sample["offset"].get<UINT>()]^=1;auto bad=upload.upload;bad.bytes=changed;
                Check(!p.lease.Begin(c.Get(),bank,frame,root.srv.Get(),nativeRoot,bad)&&GetShader(c.Get(),p.stage)==p.native,"unexpected dimensions rejected without state mutation");
                Check(!p.lease.Begin(c.Get(),bank,{146,eye,eye},root.srv.Get(),nativeRoot,upload.upload),"stale root epoch rejected");
                bad.bytes={};Check(!p.lease.Begin(c.Get(),bank,frame,root.srv.Get(),nativeRoot,bad),"unobserved upload rejected");negativeChecks+=3;
                if(rangedStages.insert(p.stage).second){
                    // A provider can suballocate its shared CB. Preserve prefix,
                    // tail and the exact range rather than assuming offset zero.
                    afw_compact_shared::Dimensions dimensions;
                    Check(dimensions.Prepare(d.Get(),p.stage,p.code,1024),"ranged shared preparation");
                    BytesVector nativeBytes(1024,0x5a);memcpy(nativeBytes.data()+256,upload.bytes.data(),upload.bytes.size());
                    auto nativeBuffer=Buffer(d.Get(),nativeBytes);const UINT rangeFirst=16,rangeCount=48;
                    BindCB(c1.Get(),p.stage,sample["slot"],nativeBuffer.Get(),rangeFirst,rangeCount);
                    afw_compact_shared::Upload ranged{nativeBuffer.Get(),rangeFirst,rangeCount,nativeBytes};
                    auto compactBytes=nativeBytes;memcpy(compactBytes.data()+256+sample["offset"].get<UINT>(),dims,16);
                    Check(dimensions.Begin(c.Get(),frame,root.srv.Get(),nativeRoot,ranged),"nonzero ranged shared lease");
                    auto rewritten=GetCB(c1.Get(),p.stage,sample["slot"],first,count);
                    Check(rewritten!=nativeBuffer&&first==rangeFirst&&count==rangeCount&&ReadCB(d.Get(),c.Get(),rewritten.Get())==compactBytes,"ranged rewrite preserves complete allocation");
                    dimensions.End();auto restored=GetCB(c1.Get(),p.stage,sample["slot"],first,count);
                    Check(restored==nativeBuffer&&first==rangeFirst&&count==rangeCount&&ReadCB(d.Get(),c.Get(),nativeBuffer.Get())==nativeBytes,"ranged native binding and bytes restored");++rangedLeases;
                    ranged.space=afw_compact_shared::UploadSpace::CompactScene;
                    Check(!dimensions.Begin(c.Get(),frame,root.srv.Get(),nativeRoot,ranged),"false compact producer witness rejected");++negativeChecks;
                    auto compactBuffer=Buffer(d.Get(),compactBytes);BindCB(c1.Get(),p.stage,sample["slot"],compactBuffer.Get(),rangeFirst,rangeCount);
                    ranged.buffer=compactBuffer.Get();ranged.bytes=compactBytes;
                    Check(dimensions.Begin(c.Get(),frame,root.srv.Get(),nativeRoot,ranged),"already compact producer upload validated");
                    auto retained=GetCB(c1.Get(),p.stage,sample["slot"],first,count);
                    Check(retained==compactBuffer&&first==rangeFirst&&count==rangeCount,"compact producer needs no replacement CB");
                    dimensions.End();retained=GetCB(c1.Get(),p.stage,sample["slot"],first,count);
                    Check(retained==compactBuffer&&ReadCB(d.Get(),c.Get(),compactBuffer.Get())==compactBytes,"compact producer remains unchanged");++retainedCompactBindings;
                    Check(dimensions.Begin(c.Get(),frame,root.srv.Get(),nativeRoot,ranged,true),"compact upload can restore native numeric dimensions");
                    auto numeric=GetCB(c1.Get(),p.stage,sample["slot"],first,count);
                    Check(numeric!=compactBuffer&&first==rangeFirst&&count==rangeCount&&ReadCB(d.Get(),c.Get(),numeric.Get())==nativeBytes,"numeric restoration preserves complete ranged allocation");
                    dimensions.End();retained=GetCB(c1.Get(),p.stage,sample["slot"],first,count);
                    Check(retained==compactBuffer&&ReadCB(d.Get(),c.Get(),compactBuffer.Get())==compactBytes,"numeric restoration never changes provider bytes");
                }
            }
        }
        for(auto& owner:scenes){auto& s=*owner;c->ClearState();SetShader(c.Get(),Stage::Vertex,s.vs->native.Get());SetShader(c.Get(),Stage::Pixel,s.ps->native.Get());c->IASetInputLayout(s.layout.Get());
            auto vertex=Upload(d.Get(),c1.Get(),*s.vs,Sample(*s.vs,s.row["vertexSample"])),pixel=Upload(d.Get(),c1.Get(),*s.ps,Sample(*s.ps,s.row["pixelSample"]));
            auto raw=rtv.Get();c->OMSetRenderTargets(1,&raw,dsv.Get());D3D11_VIEWPORT before{0,0,3647,1823,0,.9999979734420776f};c->RSSetViewports(1,&before);
            D3D11_RECT scissor{0,0,3647,1823};c->RSSetScissorRects(1,&scissor);
            const afw_compact_instances::Draw draw{s.row["instances"],s.row["firstInstance"]};
            auto plan=s.pass.Begin(c.Get(),bank,frame,root.srv.Get(),nativeRoot,{3647,1823},vertex.upload,pixel.upload,draw,true);
            Check(plan.valid&&plan.compact.instances==draw.instances/2&&plan.compact.firstInstance==draw.firstInstance,"combined scene pass preserves object instancing");
            UINT n=1;D3D11_VIEWPORT after{};c->RSGetViewports(&n,&after);Check(n==1&&after.Width==1823&&after.Height==1823&&after.MinDepth==before.MinDepth&&after.MaxDepth==before.MaxDepth,"actual mip + native depth range");
            Check(GetShader(c.Get(),Stage::Vertex)==s.vs->prepared[eye]&&GetShader(c.Get(),Stage::Pixel)==s.ps->prepared[eye],"both shader stages use same physical camera");
            s.pass.End();n=1;c->RSGetViewports(&n,&after);Check(n==1&&!memcmp(&before,&after,sizeof(before)),"all native raster viewport bytes restored");
            Check(GetShader(c.Get(),Stage::Vertex)==s.vs->native&&GetShader(c.Get(),Stage::Pixel)==s.ps->native,"scene shader transaction restored");
            Ptr<ID3D11InputLayout> layout;c->IAGetInputLayout(&layout);Check(layout==s.layout,"scene IA restored");++sceneLeases;
            // A later invalid draw must unwind earlier pixel/dimension/viewport
            // leases instead of leaving a partially compact pipeline bound.
            Check(!s.pass.Begin(c.Get(),bank,frame,root.srv.Get(),nativeRoot,{3647,1823},vertex.upload,pixel.upload,{1,0},true).valid,"invalid instance transaction rejected");
            n=1;c->RSGetViewports(&n,&after);Check(!memcmp(&before,&after,sizeof(before))&&GetShader(c.Get(),Stage::Pixel)==s.ps->native,"failed transaction rolls back earlier stages");++negativeChecks;
        }
        Check(bank.EndFrame(),"frame closes");
    }
    c->ClearState();c->Flush();for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&n),"debug message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"programs",programs.size()},{"cacheLoads",cacheLoads},{"sharedDimensionPrograms",sharedPrograms},
        {"capturedSharedLeases",leases},{"capturedBytesCompared",bytesCompared},{"jointSceneLeases",sceneLeases},{"negativeChecks",negativeChecks},
        {"nonzeroRangedLeases",rangedLeases},{"alreadyCompactBindingsRetained",retainedCompactBindings},
        {"compactRootExtent",{3647,3647}},{"oddMipExtent",{1823,1823}},{"depthRangePreserved",true},{"nativeStateRestored",true},{"originalUploadsUnchanged",true},
        {"noLiveCompilation",true},{"debugWarnings",0},{"wholePipelineReady",false},{"realScenePixelsQualified",false},{"liveOwnershipQualified",false},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
