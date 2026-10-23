#include "AFWCompactFeatureFixture.h"
#include "../src/AFWShaderDeclarations.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <set>

using JSON=nlohmann::json;
using Kind=afw_shader_declarations::Kind;
static JSON Describe(const afw_shader_declarations::Program& p) {
    JSON bindings=JSON::array();
    for(const auto& b:p.bindings)bindings.push_back({{"kind",unsigned(b.kind)},{"slot",b.slot},{"constantVectors",b.constantVectors}});
    return {{"valid",p.valid},{"error",p.error},{"bindings",bindings},{"numthreads",p.threads},
        {"constantLayoutAvailable",false},{"compactABIQualified",false}};
}
static Ptr<ID3DBlob> Compile(const char* source,const char* profile){
    Ptr<ID3DBlob> code,error;const auto hr=D3DCompile(source,strlen(source),"declarations",nullptr,nullptr,"main",profile,0,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr,"compile declarations");return code;
}
static bool Has(const afw_shader_declarations::Program& p,Kind kind,unsigned slot,unsigned vectors=0){
    return std::ranges::any_of(p.bindings,[&](const auto& b){return b.kind==kind&&b.slot==slot&&(!vectors||b.constantVectors==vectors);});
}
int main(int argc,char** argv)try{
    if(argc==4&&std::string(argv[1])=="catalog") {
        std::ifstream input(argv[2]);const auto job=JSON::parse(input);JSON result=JSON::array();unsigned failures=0;
        for(const auto& item:job) {
            std::ifstream file(afw_compact_shader::LongPath(std::filesystem::path(item.at("path").get<std::string>())),std::ios::binary|std::ios::ate);
            Check(bool(file),"catalog code exists");const auto length=file.tellg();Check(length>0&&length<=16*1024*1024,"bounded catalog code");
            afw_compact_shader::Bytes code(size_t(length),0);file.seekg(0);Check(bool(file.read(reinterpret_cast<char*>(code.data()),length)),"catalog read");
            afw_compact_shader::Digest hash{};Check(afw_compact_shader::Hash(code,hash)&&afw_compact_shader::Hex(hash)==item.at("sha256").get<std::string>(),"actual code identity");
            const auto p=afw_shader_declarations::Prepare(code);JSON row=Describe(p);row["sha256"]=item.at("sha256");
            row["assembly"]=p.assembly;failures+=!p.valid;result.push_back(std::move(row));
        }
        std::ofstream(argv[3])<<JSON({{"programs",result},{"failures",failures},{"wholePipelineReady",false}}).dump(2)<<'\n';
        std::cout<<JSON({{"programs",result.size()},{"failures",failures}}).dump()<<'\n';return failures?1:0;
    }
    Check(argc==1,"usage: [catalog input.json output.json]");
    const auto code=Compile("cbuffer K:register(b3){float4 v[7];} Texture2D<float4> input:register(t17);"
        "SamplerState samp:register(s4);RWTexture2D<float4> output:register(u2);"
        "[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){output[p.xy]=v[6]+input.SampleLevel(samp,p.xy/16.,0);}","cs_5_0");
    Ptr<ID3DBlob> stripped;HR(D3DStripShader(code->GetBufferPointer(),code->GetBufferSize(),D3DCOMPILER_STRIP_REFLECTION_DATA,&stripped),"strip RDEF");
    Ptr<ID3D11ShaderReflection> r;HR(D3DReflect(stripped->GetBufferPointer(),stripped->GetBufferSize(),IID_PPV_ARGS(&r)),"stripped reflection");
    D3D11_SHADER_DESC desc{};HR(r->GetDesc(&desc),"stripped description");Check(!desc.BoundResources&&!desc.ConstantBuffers,"reproduce engine metadata gap");
    const auto native=afw_shader_declarations::Prepare(Bytes(code.Get())),actual=afw_shader_declarations::Prepare(Bytes(stripped.Get()));
    Check(native.valid&&actual.valid&&native.bindings==actual.bindings&&native.threads==actual.threads,"stripped executable retains exact slots");
    Check(Has(actual,Kind::ConstantBuffer,3,7)&&Has(actual,Kind::ShaderResource,17)&&Has(actual,Kind::Sampler,4)&&
          Has(actual,Kind::UnorderedAccess,2)&&actual.threads==std::array<unsigned,3>{8,8,1},"resource declarations survive removed RDEF");
    const auto raw=Compile("ByteAddressBuffer a:register(t3);RWByteAddressBuffer b:register(u0);"
        "[numthreads(1,1,1)]void main(uint3 p:SV_DispatchThreadID){b.Store(p.x*4,a.Load(p.x*4));}","cs_5_0");
    const auto structured=Compile("StructuredBuffer<float4> a:register(t127);RWStructuredBuffer<float4> b:register(u7);"
        "[numthreads(1,1,1)]void main(uint3 p:SV_DispatchThreadID){b[p.x]=a[p.x];}","cs_5_0");
    for(auto code:{raw,structured}) {const auto p=afw_shader_declarations::Prepare(Bytes(code.Get()));
        Check(p.valid&&p.bindings.size()==2,"raw and structured resource slot recovery");}
    const std::array<uint8_t,8> invalid{};
    Check(!afw_shader_declarations::Prepare(invalid).valid&&!afw_shader_declarations::Prepare(Bytes(stripped.Get()).first(12)).valid,
        "malformed or truncated code cannot grant slot coverage");
    std::cout<<JSON({{"passed",true},{"strippedBindingsRecovered",4},{"reflectionGapReproduced",true},
        {"constantLayoutInferred",false},{"wholePipelineReady",false}}).dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
