#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactStereoInstances.h"
#include "../src/AFWCompactSceneDraw.h"
#include "../src/AFWUIShaderCapture.h"
#include <nlohmann/json.hpp>
#include <bit>
using JSON=nlohmann::json;
using Digest=afw_compact_shader::Digest;
using CodeBytes=afw_compact_shader::Bytes;
static Digest DigestOf(const std::string& s){
    Check(s.size()==64,"SHA length");Digest d{};for(size_t i=0;i<32;++i)d[i]=uint8_t(std::stoul(s.substr(2*i,2),nullptr,16));return d;
}
static CodeBytes Binary(const std::string& p,const std::string& hash){
    auto s=Read(afw_compact_shader::LongPath(p));CodeBytes b(s.begin(),s.end());Digest d{};
    Check(afw_compact_shader::Hash(b,d)&&d==DigestOf(hash),"immutable bytecode/upload receipt");return b;
}
static Ptr<ID3D11Buffer> Buffer(ID3D11Device* d,std::span<const uint8_t> bytes,UINT flags){
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(bytes.size());bd.BindFlags=flags;D3D11_SUBRESOURCE_DATA init{bytes.data()};
    Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&init,&b),"fixture buffer");return b;
}
static void Put(std::vector<uint8_t>& b,size_t offset,float value){Check(offset+4<=b.size(),"constant bounds");memcpy(b.data()+offset,&value,4);}
// Exercise actual per-command camera, geometry, material and animation uploads.
// Preserve observed null buffers; remaining legacy constants are synthetic.
struct VSConstants{
    struct CB{std::string name;UINT slot;CodeBytes data;Ptr<ID3D11Buffer> buffer;};
    std::vector<CB> buffers;std::array<float,2> offsets{};unsigned actualUploads=0,syntheticBuffers=0,nullBuffers=0;std::map<std::string,unsigned> actualNames;
    VSConstants(ID3D11Device* d,ID3D11ShaderReflection* reflection,const JSON& uploads){
        D3D11_SHADER_DESC sd{};HR(reflection->GetDesc(&sd),"VS reflection");
        for(UINT i=0;i<sd.ConstantBuffers;++i){auto cb=reflection->GetConstantBufferByIndex(i);D3D11_SHADER_BUFFER_DESC desc{};
            HR(cb->GetDesc(&desc),"CB reflection");D3D11_SHADER_INPUT_BIND_DESC binding{};
            if(FAILED(reflection->GetResourceBindingDescByName(desc.Name,&binding)))continue;
            CB item{desc.Name,binding.BindPoint,CodeBytes(desc.Size,0)};
            const bool legacy=item.slot==7;
            for(UINT j=0;j<desc.Variables&&!legacy;++j){auto v=cb->GetVariableByIndex(j);D3D11_SHADER_VARIABLE_DESC vd{};D3D11_SHADER_TYPE_DESC td{};
                HR(v->GetDesc(&vd),"variable");HR(v->GetType()->GetDesc(&td),"type");
                if(td.Class==D3D_SVC_MATRIX_ROWS||td.Class==D3D_SVC_MATRIX_COLUMNS){
                    const UINT vectors=td.Class==D3D_SVC_MATRIX_ROWS?td.Rows:td.Columns;
                    for(UINT a=0;a<std::max(1u,td.Elements);++a)for(UINT k=0;k<std::min(td.Rows,td.Columns);++k)
                        Put(item.data,vd.StartOffset+a*vectors*16+k*20,1.f);
                }else if(td.Type==D3D_SVT_FLOAT){
                    if(std::string(vd.Name)=="Bones"){
                        for(UINT a=0;a<td.Elements;++a)Put(item.data,vd.StartOffset+a*16+(a%3)*4,1.f);
                    }else for(UINT k=0;k+4<=vd.Size;k+=4)Put(item.data,vd.StartOffset+k,.25f);
                }
            }
            bool observed=false,nativeNull=false;
            for(const auto& u:uploads)if(u["slot"]==item.slot){
                Check(u["name"]==item.name&&u["firstConstant"]==0&&u["constantCount"]==4096,"actual whole-buffer binding");
                if(!u.at("bound").get<bool>()){nativeNull=observed=true;++nullBuffers;break;}
                item.data=Binary(u["file"],u["sha256"]);Check(item.data.size()>=desc.Size&&item.data.size()==u["bytes"],"actual allocation includes reflected ABI");
                observed=true;++actualUploads;++actualNames[item.name];break;
            }
            if(!observed)++syntheticBuffers;
            if(item.name=="VRValues"){
                D3D11_SHADER_VARIABLE_DESC vd{};HR(cb->GetVariableByName("EyeOffsetScale")->GetDesc(&vd),"native eye placement");
                memcpy(offsets.data(),item.data.data()+vd.StartOffset,8);
            }
            if(!nativeNull)item.buffer=Buffer(d,item.data,D3D11_BIND_CONSTANT_BUFFER);buffers.push_back(std::move(item));
        }
    }
    void Bind(ID3D11DeviceContext* c){for(auto& b:buffers){auto raw=b.buffer.Get();c->VSSetConstantBuffers(b.slot,1,&raw);}}
};
struct Output{
    std::string semantic;UINT index=0,component=0,words=0,offset=0;D3D_REGISTER_COMPONENT_TYPE type{};D3D_NAME system{};
};
struct Stream{
    std::vector<Output> outputs;UINT words=0;
    explicit Stream(ID3D11ShaderReflection* r,bool nativeCoordinates=false){D3D11_SHADER_DESC sd{};HR(r->GetDesc(&sd),"signature");
        for(UINT i=0;i<sd.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};HR(r->GetOutputParameterDesc(i,&p),"output");
            // Packed-eye clipping changes deliberately in the compact image.
            if(!nativeCoordinates&&(p.SystemValueType==D3D_NAME_CLIP_DISTANCE||p.SystemValueType==D3D_NAME_CULL_DISTANCE))continue;
            UINT first=0;while(first<4&&!(p.Mask&(1u<<first)))++first;UINT count=std::popcount(unsigned(p.Mask));
            Check(count&&((p.Mask>>first)==((1u<<count)-1)),"contiguous output signature");
            // SO components are relative to the semantic, not the packed
            // output register lane reported in the reflection mask.
            outputs.push_back({p.SemanticName,p.SemanticIndex,0,count,words,p.ComponentType,p.SystemValueType});words+=count;
        }
        Check(words>0&&words<=128,"SO record bounds");
    }
    Ptr<ID3D11GeometryShader> Instrument(ID3D11Device* d,const CodeBytes& code){
        std::vector<D3D11_SO_DECLARATION_ENTRY> entries;
        for(auto& o:outputs)entries.push_back({0,o.semantic.c_str(),o.index,BYTE(o.component),BYTE(o.words),0});
        UINT stride=words*4;Ptr<ID3D11GeometryShader> gs;
        auto hr=d->CreateGeometryShaderWithStreamOutput(code.data(),code.size(),entries.data(),UINT(entries.size()),&stride,1,
            D3D11_SO_NO_RASTERIZED_STREAM,nullptr,&gs);
        if(FAILED(hr)){Ptr<ID3D11InfoQueue> q;d->QueryInterface(IID_PPV_ARGS(&q));if(q)for(UINT64 i=0;i<q->GetNumStoredMessages();++i){
            SIZE_T size=0;q->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
            q->GetMessage(i,m,&size);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)std::cerr<<m->pDescription<<'\n';}}
        HR(hr,"instrument actual VS outputs");return gs;
    }
};
static UINT FormatBytes(DXGI_FORMAT f){switch(f){
    case DXGI_FORMAT_R32G32B32A32_FLOAT:return 16;
    case DXGI_FORMAT_R32G32B32_FLOAT:return 12;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R16G16B16A16_SNORM:case DXGI_FORMAT_R32G32_FLOAT:return 8;
    case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UINT:case DXGI_FORMAT_R32_FLOAT:return 4;
    default:throw std::runtime_error("unqualified IA format");}}
static UINT fixtureVertices=3,fixtureSeed=0;
static float RandomValue(UINT record,UINT lane){
    UINT bits=(record+1)*0x9e3779b9u+(lane+1)*0x85ebca6bu+fixtureSeed;
    bits^=bits>>16;bits*=0x7feb352du;bits^=bits>>15;bits*=0x846ca68bu;bits^=bits>>16;
    return float(bits>>8)*(1.f/16777216.f);
}
static std::array<float,4> Value(const std::string& semantic,UINT index,UINT record,bool instance){
    if(instance){
        if(index==4)return {float(record)*.125f,.25f,.125f,1};
        if(index==5)return {1,0,0,0};
        if(index==6)return {0,1,0,1};
        if(index==7)return {0,0,1,1};
    }
    if(fixtureSeed){
        // Reproducible non-binary vertex values expose arithmetic differences
        // hidden by the original three small, exactly representable vertices.
        const auto a=RandomValue(record,0),b=RandomValue(record,1),c=RandomValue(record,2);
        if(semantic=="POSITION")return {(a-.5f)*256.f,0,(b+.01f)*128.f,1};
        if(semantic=="BLENDWEIGHT")return {a,(1-a)*b,(1-a)*(1-b),0};
        if(semantic=="BLENDINDICES")return {0,0,0,0};
        if(semantic=="NORMAL"||semantic=="BINORMAL")return {a,b,c,1};
        return {a,b,c,RandomValue(record,3)};
    }
    // Native sky's dither coordinates apply asin(normalize(p).y+z).
    // A zero y supplies a valid direction for that shader's input domain.
    if(semantic=="POSITION")return {.125f+float(record)*.0625f,0,.5f,1};
    if(semantic=="BLENDWEIGHT")return {1,0,0,0};
    if(semantic=="BLENDINDICES")return {0,0,0,0};
    if(semantic=="NORMAL"||semantic=="BINORMAL")return {.5f,.5f,1,1};
    return {.25f,.5f,.75f,1};
}
static uint16_t Half(float value){
    // Bounded normal inputs, rounded to nearest-even for arbitrary fixtures.
    const auto bits=std::bit_cast<uint32_t>(value);if(!(bits&0x7fffffff))return uint16_t(bits>>16);
    const int exponent=int((bits>>23)&255)-127+15;Check(exponent>0&&exponent<31,"bounded half fixture");
    const UINT rounded=(bits&0x7fffff)+0xfff+((bits>>13)&1);
    return uint16_t((bits>>16&0x8000)|((exponent<<10)+(rounded>>13)));
}
static void Encode(uint8_t* target,DXGI_FORMAT format,const std::array<float,4>& value){
    const UINT size=FormatBytes(format);
    if(format==DXGI_FORMAT_R8G8B8A8_UNORM)for(UINT k=0;k<4;++k)target[k]=uint8_t(std::round(value[k]*255));
    else if(format==DXGI_FORMAT_R8G8B8A8_UINT)for(UINT k=0;k<4;++k)target[k]=uint8_t(value[k]);
    else if(format==DXGI_FORMAT_R16G16_FLOAT||format==DXGI_FORMAT_R16G16B16A16_FLOAT)
        for(UINT k=0;k<size/2;++k){uint16_t h=Half(value[k]);memcpy(target+2*k,&h,2);}
    else if(format==DXGI_FORMAT_R16G16B16A16_SNORM)
        for(UINT k=0;k<4;++k){int16_t h=int16_t(std::round(value[k]*32767));memcpy(target+2*k,&h,2);}
    else memcpy(target,value.data(),size);
}
struct Geometry{
    struct VB{UINT slot=0,stride=0,offset=0;Ptr<ID3D11Buffer> buffer;};std::vector<VB> buffers;
    std::vector<std::string> names;std::vector<D3D11_INPUT_ELEMENT_DESC> elements;Ptr<ID3D11Buffer> indices;
    Geometry(ID3D11Device* d,const JSON& row){
        names.reserve(row["elements"].size());for(const auto& e:row["elements"])names.push_back(e["semantic"]);
        UINT ordinal=0;for(const auto& e:row["elements"])elements.push_back({names[ordinal++].c_str(),e["index"],DXGI_FORMAT(e["format"].get<UINT>()),e["slot"],e["offset"],
            D3D11_INPUT_CLASSIFICATION(e["classification"].get<UINT>()),e["step"]});
        std::set<UINT> slots;for(auto& e:elements)slots.insert(e.InputSlot);
        for(UINT slot:slots){auto b=std::find_if(row["vertexBindings"].begin(),row["vertexBindings"].end(),[&](const auto& v){return v["slot"]==slot;});
            Check(b!=row["vertexBindings"].end(),"captured vertex stream");VB vb{slot,(*b)["stride"],(*b)["offset"]};
            UINT extent=0;for(auto& e:elements)if(e.InputSlot==slot)extent=std::max(extent,e.AlignedByteOffset+FormatBytes(e.Format));
            Check(vb.stride>=extent&&vb.offset<=8*1024*1024,"actual IA stream bounds");
            const UINT records=std::max(16u,fixtureVertices);
            CodeBytes data(vb.offset+vb.stride*records,0);
            for(UINT record=0;record<records;++record)for(auto& e:elements)if(e.InputSlot==slot)
                Encode(data.data()+vb.offset+vb.stride*record+e.AlignedByteOffset,e.Format,Value(e.SemanticName,e.SemanticIndex,record,e.InputSlotClass==D3D11_INPUT_PER_INSTANCE_DATA));
            vb.buffer=Buffer(d,data,D3D11_BIND_VERTEX_BUFFER);buffers.push_back(vb);
        }
        Check(row["indexBinding"]["format"]==DXGI_FORMAT_R16_UINT||row["indexBinding"]["format"]==DXGI_FORMAT_R32_UINT,"captured index format");
        const UINT bytes=row["indexBinding"]["format"]==DXGI_FORMAT_R16_UINT?2:4,offset=row["indexBinding"]["offset"];
        Check(offset<8*1024*1024,"bounded index fixture");CodeBytes data(offset+bytes*fixtureVertices,0);
        for(UINT v=0;v<fixtureVertices;++v)memcpy(data.data()+offset+bytes*v,&v,bytes);indices=Buffer(d,data,D3D11_BIND_INDEX_BUFFER);
    }
    void Bind(ID3D11DeviceContext* c,const JSON& row,ID3D11InputLayout* layout){
        c->IASetInputLayout(layout);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
        for(auto& b:buffers){auto raw=b.buffer.Get();c->IASetVertexBuffers(b.slot,1,&raw,&b.stride,&b.offset);}
        c->IASetIndexBuffer(indices.Get(),DXGI_FORMAT(row["indexBinding"]["format"].get<UINT>()),row["indexBinding"]["offset"]);
    }
};
struct Records{std::vector<uint32_t> words;UINT64 ia=0,vs=0;};
static Records Execute(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11GeometryShader* gs,UINT stride,UINT instances,bool indexed,UINT first){
    CodeBytes zeros(stride*fixtureVertices*instances,0);auto output=Buffer(d,zeros,D3D11_BIND_STREAM_OUTPUT);
    auto raw=output.Get();UINT offset=0;c->GSSetShader(gs,nullptr,0);c->SOSetTargets(1,&raw,&offset);
    D3D11_QUERY_DESC qd{D3D11_QUERY_PIPELINE_STATISTICS};Ptr<ID3D11Query> query;HR(d->CreateQuery(&qd,&query),"statistics");c->Begin(query.Get());
    if(indexed)c->DrawIndexedInstanced(fixtureVertices,instances,0,0,first);else c->DrawInstanced(fixtureVertices,instances,0,first);
    c->End(query.Get());c->SOSetTargets(0,nullptr,nullptr);c->GSSetShader(nullptr,nullptr,0);
    D3D11_BUFFER_DESC bd{};output->GetDesc(&bd);bd.BindFlags=0;bd.Usage=D3D11_USAGE_STAGING;bd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Buffer> read;HR(d->CreateBuffer(&bd,nullptr,&read),"SO readback");c->CopyResource(read.Get(),output.Get());
    D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(read.Get(),0,D3D11_MAP_READ,0,&map),"read vertex outputs");Records result;
    result.words.resize(zeros.size()/4);memcpy(result.words.data(),map.pData,zeros.size());c->Unmap(read.Get(),0);
    D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};const auto deadline=GetTickCount64()+30000;HRESULT hr;
    while((hr=c->GetData(query.Get(),&stats,sizeof(stats),0))==S_FALSE){Check(GetTickCount64()<deadline,"query completion");SwitchToThread();}
    HR(hr,"statistics result");result.ia=stats.IAVertices;result.vs=stats.VSInvocations;return result;
}
int main(int argc,char** argv)try{
    Check(argc==6,"usage hardware|warp frozenNative frozenOverlay observedInstances report");bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");const auto job=JSON::parse(Read(argv[4]));
    const bool nativeCoordinates=job.value("nativeRasterCoordinates",false);
    fixtureVertices=job.value("fixtureVertices",3u);fixtureSeed=job.value("fixtureSeed",0u);
    Check(fixtureVertices>=3&&fixtureVertices<=1024,"bounded vertex fixture size");
    Check(job["passed"]==true&&job["fullCaptureComplete"]==false&&job["wholePipelineReady"]==false,"scoped closed-frame evidence");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");Check(afw_ui_capture::LayoutHooks::Attach(d.Get()),"public IA creation metadata");
    Digest source{};Check(afw_compact_shader::SourceTree(std::filesystem::absolute(argv[2]),std::filesystem::absolute(argv[3]),source),"source identity");
    // The compiler and effective tree key are taken from the frozen replay receipt.
    const auto cameraJob=JSON::parse(Read(job["cameraJobFile"].get<std::string>()));
    afw_compact_shader::Bank bank(d.Get());unsigned cases=0,uploads=0,synthetic=0,nulls=0,rejections=0,negativeControls=0;std::map<std::string,unsigned> actualNames;
    UINT64 components=0,nativeIA=0,compactIA=0,nativeVS=0,compactVS=0,negativeDifferences=0;
    UINT64 bitDifferences=0;double maxAbsoluteDifference=0;
    std::set<std::string> programs,families;JSON reports=JSON::array();
    for(const auto& row:job["cases"]){
        const auto hash=row["nativeSHA256"].get<std::string>();auto native=Binary(row["nativeBytecodeFile"],hash);
        Ptr<ID3D11ShaderReflection> reflection;Check(afw_compact_shader::Reflection(native,afw_compact_shader::Stage::Vertex,reflection),"actual shader reflection");
        afw_compact_shader::Key key;key.nativeCode=DigestOf(hash);key.sourceTree=source;key.compiler=DigestOf(cameraJob["compilerSHA256"]);key.stage=afw_compact_shader::Stage::Vertex;
        auto recipe=row["recipe"].dump();Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(recipe.data()),recipe.size()},key.recipe),"ordered native recipe");
        Ptr<ID3D11VertexShader> nativeObject;HR(d->CreateVertexShader(native.data(),native.size(),nullptr,&nativeObject),"actual native vertex shader");
        Check(afw_compact_shader::NoteCreation(nativeObject.Get(),key.stage,native),"original creation identity");std::array<afw_compact_shader::Code,2> codes;
        for(unsigned eye=0;eye<2;++eye){const auto& v=row["variants"][eye];Check(v["eye"]==eye&&v["compatibleABI"]==true,"camera variant");
            codes[eye]={key,eye,Binary(v["bytecodeFile"],v["sha256"])};}
        Check(bank.Install(nativeObject.Get(),native,codes[0],codes[1]),"cached camera bank");
        std::array<Ptr<ID3D11VertexShader>,2> cameras;for(unsigned eye=0;eye<2;++eye)HR(bank.Prepared(nativeObject.Get(),eye)->QueryInterface(IID_PPV_ARGS(&cameras[eye])),"prepared VS");
        Geometry geometry(d.Get(),row);Ptr<ID3D11InputLayout> layout;
        HR(d->CreateInputLayout(geometry.elements.data(),UINT(geometry.elements.size()),native.data(),native.size(),&layout),"actual IA creation descriptors");
        const uint64_t generation=144+reports.size();
        afw_compact_scene::DrawLease lease;Check(lease.Prepare(bank,d.Get(),nativeObject.Get(),layout.Get(),geometry.elements,native,codes[0],codes[1],generation),"prepared actual scene shader/IA adapter");
        Check(bank.BeginEpoch(generation,std::span(&key,1)),"isolated scene vertex bank epoch");UINT sequence=0;
        VSConstants constants(d.Get(),reflection.Get(),row["uploads"]);uploads+=constants.actualUploads;synthetic+=constants.syntheticBuffers;nulls+=constants.nullBuffers;
        for(auto& [name,count]:constants.actualNames)actualNames[name]+=count;
        Stream stream(reflection.Get(),nativeCoordinates);auto nativeGS=stream.Instrument(d.Get(),native);std::array<Ptr<ID3D11GeometryShader>,2> cameraGS;
        for(unsigned eye=0;eye<2;++eye)cameraGS[eye]=stream.Instrument(d.Get(),codes[eye].bytes);
        // Grass collision is a typed VS texture. Neutral fixture data, never an
        // unbound-resource shortcut; actual scene resource contents stay unqualified.
        std::vector<F4> neutral(16,F4{});auto collision=Tex(d.Get(),4,4,1,&neutral);
        auto bind=[&](ID3D11VertexShader* vs){c->ClearState();geometry.Bind(c.Get(),row,layout.Get());constants.Bind(c.Get());c->VSSetShader(vs,nullptr,0);
            D3D11_SHADER_DESC desc{};reflection->GetDesc(&desc);for(UINT n=0;n<desc.BoundResources;++n){D3D11_SHADER_INPUT_BIND_DESC b{};reflection->GetResourceBindingDesc(n,&b);
                if(b.Type==D3D_SIT_TEXTURE){Check(b.Dimension==D3D_SRV_DIMENSION_TEXTURE2D&&b.BindCount==1,"qualified neutral VS texture");auto raw=collision.srv.Get();c->VSSetShaderResources(b.BindPoint,1,&raw);}}};
        for(bool indexed:{false,true}){
            Check(row["firstInstance"]==0,"observed data-record origin");bind(nativeObject.Get());const auto reference=Execute(d.Get(),c.Get(),nativeGS.Get(),stream.words*4,14,indexed,0);
            Check(reference.ia==14*fixtureVertices&&reference.vs==14*fixtureVertices,"native vertex invocations");nativeIA+=reference.ia;nativeVS+=reference.vs;
            for(unsigned eye=0;eye<2;++eye){bind(nativeObject.Get());afw_compact_work::Extent domain{3647,3647,0,afw_compact_work::Storage::CompactScene,generation};
                Check(bank.BeginFrame(generation,sequence++,eye),"alternating physical eye");
                auto unchanged=[&](){Ptr<ID3D11VertexShader> vs;Ptr<ID3D11InputLayout> ia;c->VSGetShader(&vs,nullptr,nullptr);c->IAGetInputLayout(&ia);
                    Check(vs==nativeObject&&ia==layout,"rejected lease preserves original VS/IA");};
                Check(!lease.Begin(c.Get(),bank,domain,eye,{14,0},false).valid,"independent pair witness rejected");unchanged();++rejections;
                auto stale=domain;stale.generation=generation-1;Check(!lease.Begin(c.Get(),bank,stale,eye,{14,0},true).valid,"stale creation generation");unchanged();++rejections;
                Check(!lease.Begin(c.Get(),bank,domain,1-eye,{14,0},true).valid,"wrong camera requested");unchanged();++rejections;
                Check(!lease.Begin(c.Get(),bank,domain,eye,{3,0},true).valid,"unpaired instance count");unchanged();++rejections;
                const auto plan=lease.Begin(c.Get(),bank,domain,eye,{14,0},true);Check(plan.valid&&plan.compact.instances==7,"single-camera pair plan");
                Check(!lease.Begin(c.Get(),bank,domain,eye,{14,0},true).valid,"nested scene lease");++rejections;
                const auto actual=Execute(d.Get(),c.Get(),cameraGS[eye].Get(),stream.words*4,plan.compact.instances,indexed,plan.compact.firstInstance);lease.End();
                unchanged();Check(bank.EndFrame(),"scene camera frame closes");
                // Eliminating the instance-ID camera input can also permit
                // native vertex-cache reuse across identical object instances.
                Check(actual.ia*2==reference.ia&&actual.vs>0&&actual.vs*2<=reference.vs,"half IA count and at most half vertex invocations");compactIA+=actual.ia;compactVS+=actual.vs;
                for(UINT object=0;object<7;++object)for(UINT vertex=0;vertex<fixtureVertices;++vertex)for(auto& o:stream.outputs)for(UINT k=0;k<o.words;++k){
                    const UINT a=(object*fixtureVertices+vertex)*stream.words+o.offset+k,b=((object*2+eye)*fixtureVertices+vertex)*stream.words+o.offset+k;
                    if(o.type==D3D_REGISTER_COMPONENT_FLOAT32){float expected=std::bit_cast<float>(reference.words[b]),observed=std::bit_cast<float>(actual.words[a]);
                        if(!nativeCoordinates&&o.system==D3D_NAME_POSITION&&o.component+k==0){
                            const float w=std::bit_cast<float>(reference.words[b+3]);expected=(expected-constants.offsets[eye]*w)*2;
                        }
                        bitDifferences+=std::bit_cast<uint32_t>(expected)!=actual.words[a];
                        maxAbsoluteDifference=std::max(maxAbsoluteDifference,std::abs(double(expected)-observed));
                        if(!std::isfinite(expected)||!std::isfinite(observed)||std::abs(expected-observed)>3e-4f+2e-5f*std::max(std::abs(expected),std::abs(observed))){
                            std::cerr<<hash<<" "<<o.semantic<<o.index<<" component="<<k<<" object="<<object<<" vertex="<<vertex<<" eye="<<eye<<" expected="<<expected<<" actual="<<observed<<'\n';throw std::runtime_error("actual VS output mismatch");}
                    }else Check(reference.words[b]==actual.words[a],"integer output preserves physical eye");++components;
                }++cases;
                if(std::any_of(geometry.elements.begin(),geometry.elements.end(),[](const auto& e){return e.InstanceDataStepRate==2;})){
                    bind(cameras[eye].Get());const auto broken=Execute(d.Get(),c.Get(),cameraGS[eye].Get(),stream.words*4,7,indexed,0);
                    UINT64 differences=0;for(size_t n=0;n<actual.words.size();++n)if(actual.words[n]!=broken.words[n])++differences;
                    Check(differences>0,"actual native shader detects omitted instance-frequency conversion");negativeDifferences+=differences;++negativeControls;
                }
            }
        }
        programs.insert(hash);families.insert(row["recipe"]["path"]);reports.push_back({{"nativeSHA256",hash},{"layoutElements",row["elements"]},{"comparedComponents",stream.words*fixtureVertices*7*4},
            {"actualUploads",constants.actualUploads},{"syntheticUnobservedBuffers",constants.syntheticBuffers},{"nativeNullBuffers",constants.nullBuffers},{"actualUploadNames",constants.actualNames},
            {"exampleFrame",row["exampleFrame"]},{"exampleOrder",row["exampleOrder"]}});
        bank.Suspend();
    }
    c->ClearState();c->Flush();for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&size),"debug message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"programs",programs.size()},{"layoutProgramPairs",reports.size()},{"families",families},
        {"cases",cases},{"comparedComponents",components},{"capturedUploads",uploads},{"syntheticUnobservedBuffers",synthetic},{"nativeNullBuffers",nulls},{"actualUploadNames",actualNames},{"nativeIAVertices",nativeIA},
        {"compactIAVerticesBothCameraTests",compactIA},{"nativeVSInvocations",nativeVS},{"compactVSInvocationsBothCameraTests",compactVS},{"singleCameraIARatio",.5},
        {"singleCameraVSInvocationRatio",double(compactVS)/(2*double(nativeVS))},
        {"rejections",rejections},{"negativeControls",negativeControls},{"negativeControlComponentDifferences",negativeDifferences},
        {"sceneLeaseRestoresNativeVSAndIA",true},{"alternatingCameraBankFrames",true},
        {"nativeRasterCoordinates",nativeCoordinates},{"clipAndCullCompared",nativeCoordinates},
        {"fixtureVertices",fixtureVertices},{"fixtureSeed",fixtureSeed},
        {"bitwiseDifferentComponents",bitDifferences},{"maxAbsoluteDifference",maxAbsoluteDifference},
        {"noShaderCompilation",true},{"nativeInputCreationDescriptors",true},{"syntheticVertexAndInstanceData",true},{"actualCapturedCameraGeometryMaterialAndBoneUploads",true},{"observedNullBindingsPreserved",true},
        {"nativeLayoutRestored",true},{"debugWarnings",0},{"fullCaptureComplete",false},{"realScenePixelsQualified",false},{"wholePipelineReady",false},{"performanceMeasured",false},{"details",reports}};
    std::ofstream(argv[5])<<report.dump(2)<<'\n';report.erase("details");std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
