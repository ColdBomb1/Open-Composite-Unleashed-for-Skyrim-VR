#include "AFWCompactFeatureFixture.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static afw_compact_shader::Digest ParseDigest(const std::string& value){
    Check(value.size()==64,"digest length");afw_compact_shader::Digest result{};
    for(size_t i=0;i<result.size();++i)result[i]=uint8_t(std::stoul(value.substr(i*2,2),nullptr,16));return result;
}
static afw_compact_shader::Bytes Binary(const std::string& path,const afw_compact_shader::Digest& expected){
    const auto s=Read(afw_compact_shader::LongPath(std::filesystem::path(path)));afw_compact_shader::Bytes bytes(s.begin(),s.end());
    afw_compact_shader::Digest actual{};Check(afw_compact_shader::Hash(bytes,actual)&&actual==expected,"exact bytecode receipt");return bytes;
}
int main(int argc,char** argv)try{
    Check(argc==7,"usage hardware|warp frozenNative frozenOverlay cameraJob cameraResults report");const bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");
    const auto job=JSON::parse(Read(argv[4]));std::map<unsigned,JSON> results;
    std::ifstream replay(argv[5]);std::string line;while(std::getline(replay,line)){const auto row=JSON::parse(line);Check(results.emplace(row.at("ordinal"),row).second,"unique recipe");}
    Check(results.size()==job["requests"].size()&&results.size()==46,"all observed stereo vertex programs");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    using namespace afw_compact_shader;Bank bank(d.Get());Digest source{};
    Check(SourceTree(std::filesystem::absolute(argv[2]),std::filesystem::absolute(argv[3]),source),"effective frozen source tree");
    DiskCache cache(std::filesystem::absolute(argv[6]).parent_path()/(warp?"world-shader-cache-warp":"world-shader-cache-hardware"));
    struct Program{::Ptr<ID3D11VertexShader> native;std::array<::Ptr<ID3D11DeviceChild>,2> prepared;Key key;};
    std::vector<Program> programs;std::vector<Key> required;size_t codeBytes=0;unsigned loads=0,selections=0;
    for(const auto& request:job["requests"]){const auto& result=results.at(request["ordinal"].get<unsigned>());
        Check(result["native"]["matched"]==true&&result["recipe"]==request["recipe"]&&!result.contains("error")&&!result["liveReady"].get<bool>(),"native compiler recipe reproduced");
        const auto nativeDigest=ParseDigest(request["nativeSHA256"]);auto bytes=Binary(request["nativeBytecodeFile"],nativeDigest);
        Key key;key.nativeCode=nativeDigest;key.sourceTree=source;key.compiler=ParseDigest(job["compilerSHA256"]);key.stage=Stage::Vertex;
        const auto recipe=request["recipe"].dump();Check(Hash({reinterpret_cast<const uint8_t*>(recipe.data()),recipe.size()},key.recipe),"full recipe with ordered macros/null values");
        Program p;p.key=key;HR(d->CreateVertexShader(bytes.data(),bytes.size(),nullptr,&p.native),"actual native world VS");
        Check(NoteCreation(p.native.Get(),Stage::Vertex,bytes),"original shader creation identity");std::array<Code,2> loaded;
        for(unsigned eye=0;eye<2;++eye){const auto& variant=result["variants"][eye];
            Check(variant["eye"]==eye&&variant["compiled"]==true&&variant["compatibleABI"]==true,"physical camera ABI");
            auto compact=Binary(variant["bytecodeFile"],ParseDigest(variant["sha256"]));codeBytes+=compact.size();
            Check(cache.Save({key,eye,compact})&&cache.Load(key,eye,loaded[eye])&&loaded[eye].bytes==compact,"persistent exact camera cache round trip");++loads;
            auto stale=key;stale.sourceTree[0]^=1;Code missing;Check(!cache.Load(stale,eye,missing),"changed source invalidates cache");
            stale=key;stale.recipe[0]^=1;Check(!cache.Load(stale,eye,missing),"changed provider macros invalidate cache");
        }
        Check(bank.Install(p.native.Get(),bytes,loaded[0],loaded[1]),"bank loads actual native camera pair");
        for(unsigned eye=0;eye<2;++eye){p.prepared[eye]=bank.Prepared(p.native.Get(),eye);Check(bool(p.prepared[eye]),"both physical camera objects prepared");}
        programs.push_back(std::move(p));required.push_back(key);
    }
    // This seals only the isolated vertex bank in this fixture. It cannot seal
    // allocation/history/resource/view/post/UI/presentation readiness domains.
    Check(bank.BeginEpoch(17,required),"isolated observed world vertex bank");
    for(unsigned eye=0;eye<2;++eye){Check(bank.BeginFrame(17,eye,eye),"alternating camera sequence");
        for(const auto& p:programs){Check(bank.Select(p.native.Get(),Stage::Vertex,TargetDomain::CompactScene)==p.prepared[eye].Get(),"physical eye cached object");
            Check(bank.Select(p.native.Get(),Stage::Vertex,TargetDomain::IndependentNative)==p.native.Get(),"shadow/independent native object");selections+=2;}
        Check(bank.EndFrame(),"bank frame closes");}
    c->ClearState();c->Flush();for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&size),"debug message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D debug warning");}}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"nativePrograms",programs.size()},{"cachedVariants",loads},{"cachedCodeBytes",codeBytes},
        {"qualifiedSelections",selections},{"sourceTreeSHA256",Hex(source)},{"persistentCacheRoundTrip",true},{"changedSourcesAndRecipesInvalidateCache",true},
        {"noLiveCompilation",true},{"debugWarnings",0},{"realSceneContentQualified",false},{"nativeGameLayoutsQualified",false},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[6])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
