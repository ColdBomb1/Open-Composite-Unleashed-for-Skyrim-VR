#include "../src/AFWNativeCatalogReplay.h"
#include "../src/AFWDepthOnlyProgram.h"
#include <atomic>
#include <iostream>
#include <mutex>
#include <thread>
#include <regex>

// Offline compiler/ABI qualification of actual captured recipes. No device,
// compact images, live shader selection or readiness bit is created here.
namespace {
using namespace afw_native_replay;
class CameraSources {
    std::map<std::string, Bytes> files;
    std::filesystem::path codeOutput;
    bool depthOnly=false;
    bool compactDepthOnly=false;
    static inline std::mutex codeWrite;
    class Includes final : public ID3DInclude {
        const std::map<std::string, Bytes>& files;
        std::filesystem::path base;
    public:
        Includes(const std::map<std::string, Bytes>& files, std::filesystem::path base) : files(files), base(std::move(base)) {}
        HRESULT Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* size) override {
            const auto found = files.find(PathKey(base / name));
            if (found == files.end() || found->second.empty() || found->second.size() > UINT_MAX) return E_FAIL;
            *data = found->second.data(); *size = UINT(found->second.size()); return S_OK;
        }
        HRESULT Close(LPCVOID) override { return S_OK; }
    };
    void Read(const std::filesystem::path& root, const std::string& relative, const std::string& expected) {
        const auto path = std::filesystem::path(relative);
        const auto key = PathKey(path);
        if (path.is_absolute() || key.starts_with("../")) throw std::runtime_error("camera source path");
        std::ifstream f(afw_compact_shader::LongPath(root / path), std::ios::binary);
        Bytes bytes((std::istreambuf_iterator<char>(f)), {});
        if (!f || bytes.empty() || bytes.size() > afw_compact_shader::MaximumCodeBytes || Hash(bytes) != expected)
            throw std::runtime_error("camera source identity");
        files[key] = std::move(bytes);
    }
public:
    CameraSources(const std::filesystem::path& native, const std::filesystem::path& overlay, const JSON& job, const JSON& manifest) {
        depthOnly=job.value("depthOnly",false);
        compactDepthOnly=job.value("compactDepthOnly",false);
        if(compactDepthOnly&&!depthOnly)throw std::runtime_error("compact depth slice policy");
        if (!native.is_absolute() || !overlay.is_absolute()) throw std::runtime_error("absolute camera roots required");
        for (auto it = job.at("sources").begin(); it != job.at("sources").end(); ++it) Read(native, it.key(), it.value());
        std::set<std::string> seen;
        for (const auto& source : manifest.at("overlayFiles")) {
            if(depthOnly&&!compactDepthOnly)throw std::runtime_error("depth slice requires unchanged native source tree");
            const auto path = source.at("path").get<std::string>();
            if (!seen.insert(PathKey(path)).second) throw std::runtime_error("duplicate camera overlay");
            Read(overlay, path, source.at("sha256").get<std::string>());
        }
        if ((!depthOnly||compactDepthOnly)&&!files.contains(PathKey("Common/AFWCompactDomain.hlsli"))) throw std::runtime_error("camera domain missing");
        if(job.contains("bytecodeOutput")){
            codeOutput=std::filesystem::path(job.at("bytecodeOutput").get<std::string>());
            if(!codeOutput.is_absolute())throw std::runtime_error("absolute offline bytecode output required");
            std::filesystem::create_directories(codeOutput);
        }
    }
    JSON Compile(const JSON& record, unsigned eye, decltype(&D3DCompile) compile, ID3D11ShaderReflection* nativeReflection) const {
        const auto& recipe = record.at("recipe");
        const auto path = recipe.at("path").get<std::string>(), profile = recipe.at("profile").get<std::string>();
        const auto entry = recipe.at("entry").get<std::string>();
        const auto flags = recipe.at("flags").get<UINT>();
        const auto source = files.find(PathKey(path));
        if (source == files.end() || eye > 1) throw std::runtime_error("camera recipe");
        std::vector<std::pair<std::string, std::optional<std::string>>> owned;
        bool utility = false, vr = false;
        for (const auto& m : recipe.at("macros")) {
            const auto name = m.at("name").get<std::string>();
            if (name.starts_with("AFW_COMPACT")) throw std::runtime_error("caller camera macro");
            owned.emplace_back(name, m.at("value").is_null() ? std::nullopt : std::optional(m.at("value").get<std::string>()));
            utility |= name == "WINPC" && owned.back().second == "";
            vr |= name == "VR";
        }
        if (!vr) throw std::runtime_error("native VR recipe required");
        if(depthOnly){
            if(profile!="ps_5_0"||entry!="main"||(!compactDepthOnly&&eye))throw std::runtime_error("depth slice recipe");
            owned.emplace_back("main","AFWDepthOriginalMain");
        }
        if(!depthOnly||compactDepthOnly)owned.emplace_back("AFW_COMPACT_EYE", std::to_string(eye));
        std::vector<D3D_SHADER_MACRO> macros;
        for (const auto& [name, value] : owned) macros.push_back({name.c_str(), value ? value->c_str() : nullptr});
        macros.push_back({nullptr, nullptr});
        Includes includes(files, utility ? std::filesystem::path{} : std::filesystem::path(path).parent_path());
        Ptr<ID3DBlob> code, errors;
        std::string wrapped;
        if(depthOnly){
            Ptr<ID3DBlob> preprocessed;
            if(FAILED(D3DPreprocess(source->second.data(),source->second.size(),("Data/Shaders/"+path).c_str(),
                macros.data(),&includes,&preprocessed,&errors)))throw std::runtime_error(errors?
                    std::string(static_cast<const char*>(errors->GetBufferPointer()),errors->GetBufferSize()):"depth preprocess");
            wrapped.assign(static_cast<const char*>(preprocessed->GetBufferPointer()),preprocessed->GetBufferSize());
            while(!wrapped.empty()&&wrapped.back()=='\0')wrapped.pop_back();
            const std::regex signature(R"(\bPS_OUTPUT\s+AFWDepthOriginalMain\s*\(\s*PS_INPUT\s+input\s*(,\s*bool\s+frontFace\s*:\s*SV_IsFrontFace\s*)?\))");
            std::smatch match;if(!std::regex_search(wrapped,match,signature))throw std::runtime_error("unsupported depth slice signature");
            const bool front=match[1].matched;D3D11_SHADER_DESC nd{};nativeReflection->GetDesc(&nd);bool depth=false;
            for(UINT i=0;i<nd.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};nativeReflection->GetOutputParameterDesc(i,&p);
                if(p.SystemValueType==D3D_NAME_DEPTH)depth=true;
                else if(p.SystemValueType!=D3D_NAME_TARGET)throw std::runtime_error("unsupported depth slice output");
            }
            std::string field;
            if(depth){const std::regex member(R"(\bfloat\s+(\w+)\s*:\s*SV_Depth\s*;)");std::smatch m;
                if(!std::regex_search(wrapped,m,member))throw std::runtime_error("depth slice output field");field=m[1];}
            wrapped+="\n"+std::string(depth?"float":"void")+" main(PS_INPUT input"+
                (front?", bool frontFace : SV_IsFrontFace":"")+")"+(depth?" : SV_Depth":"")+" { "+
                (depth?"return ":"")+"AFWDepthOriginalMain(input"+(front?", frontFace":"")+")"+
                (depth?"."+field:"")+"; }\n";
        }
        const void* text=depthOnly?static_cast<const void*>(wrapped.data()):static_cast<const void*>(source->second.data());
        const auto hr = compile(text,depthOnly?wrapped.size():source->second.size(), ("Data/Shaders/" + path).c_str(),
            depthOnly?nullptr:macros.data(), depthOnly?nullptr:&includes, entry.c_str(), profile.c_str(), flags, 0, &code, &errors);
        JSON result = {{"eye", eye}, {"compiled", SUCCEEDED(hr)}, {"compatibleABI", false}};
        if (FAILED(hr)) {
            result["error"] = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : "D3DCompile failed";
            return result;
        }
        if (!utility && !(flags & D3DCOMPILE_DEBUG)) {
            Ptr<ID3DBlob> stripped;
            if (FAILED(D3DStripShader(code->GetBufferPointer(), code->GetBufferSize(), D3DCOMPILER_STRIP_DEBUG_INFO |
                D3DCOMPILER_STRIP_TEST_BLOBS | D3DCOMPILER_STRIP_PRIVATE_DATA, &stripped))) throw std::runtime_error("camera strip");
            code = stripped;
        }
        const std::span bytes(static_cast<const uint8_t*>(code->GetBufferPointer()), code->GetBufferSize());
        result["sha256"] = Hash(bytes); result["bytes"] = bytes.size();
        Ptr<ID3D11ShaderReflection> reflection;
        const auto stage = profile == "vs_5_0" ? afw_compact_shader::Stage::Vertex : profile == "ps_5_0" ?
            afw_compact_shader::Stage::Pixel : afw_compact_shader::Stage::Compute;
        if (!afw_compact_shader::Reflection(bytes, stage, reflection)) throw std::runtime_error("camera reflection");
        // No new CB/SRV owner is silently granted here. Actual feature owners
        // must be connected separately before a shader needing them is usable.
        result["compatibleABI"] = afw_compact_shader::Compatible(nativeReflection, reflection.Get());
        if(depthOnly){
            const auto originalFile=record.at("nativeBytecodeFile").get<std::string>();
            std::ifstream in(afw_compact_shader::LongPath(originalFile),std::ios::binary);Bytes original((std::istreambuf_iterator<char>(in)),{});
            result["depthOnlyCompatible"]=afw_compact_shader::DepthOnlyCompatible(original,bytes);
            D3D11_SHADER_DESC nd{},sd{};nativeReflection->GetDesc(&nd);reflection->GetDesc(&sd);
            result["nativeInstructions"]=nd.InstructionCount;result["sliceInstructions"]=sd.InstructionCount;
            result["nativeTextureInstructions"]=nd.TextureNormalInstructions+nd.TextureLoadInstructions+nd.TextureCompInstructions+nd.TextureBiasInstructions+nd.TextureGradientInstructions;
            result["sliceTextureInstructions"]=sd.TextureNormalInstructions+sd.TextureLoadInstructions+sd.TextureCompInstructions+sd.TextureBiasInstructions+sd.TextureGradientInstructions;
        }
        if(!codeOutput.empty()){
            const auto path=afw_compact_shader::LongPath(codeOutput/(result["sha256"].get<std::string>()+".dxbc"));
            std::lock_guard lock(codeWrite);
            if(std::filesystem::exists(path)){
                std::ifstream in(path,std::ios::binary);Bytes old((std::istreambuf_iterator<char>(in)),{});
                if(Hash(old)!=result["sha256"].get<std::string>())throw std::runtime_error("changed offline camera bytecode");
            }else{
                std::ofstream out(path,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
                if(!out)throw std::runtime_error("offline camera bytecode write");
            }
            result["bytecodeFile"]=path.string();
        }
        D3D11_SHADER_DESC desc{}; if (FAILED(reflection->GetDesc(&desc))) throw std::runtime_error("camera reflection description");
        result["resources"] = JSON::array();
        for (UINT i = 0; i < desc.BoundResources; ++i) {
            D3D11_SHADER_INPUT_BIND_DESC binding{}; if (FAILED(reflection->GetResourceBindingDesc(i, &binding))) throw std::runtime_error("camera binding");
            result["resources"].push_back({{"name", binding.Name}, {"slot", binding.BindPoint}, {"type", unsigned(binding.Type)}, {"dimension", unsigned(binding.Dimension)}});
        }
        return result;
    }
};
}

int main(int argc, char** argv) try {
    using namespace afw_native_replay;
    if (argc != 6) throw std::runtime_error("usage: cameraReplay frozenRoot overlayRoot jobJSON manifestJSON outputJSONL");
    std::ifstream jobFile(argv[3]), manifestFile(argv[4]);
    const auto job = JSON::parse(jobFile), manifest = JSON::parse(manifestFile);
    const auto module = GetModuleHandleW(L"D3DCompiler_47.dll");
    const auto compile = module ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(module, "D3DCompile")) : nullptr;
    std::array<wchar_t, 32768> compilerPath{};
    if (!compile || !GetModuleFileNameW(module, compilerPath.data(), DWORD(compilerPath.size()))) throw std::runtime_error("camera compiler identity path");
    std::ifstream compilerFile(std::filesystem::path(compilerPath.data()), std::ios::binary);
    Bytes compilerBytes((std::istreambuf_iterator<char>(compilerFile)), {});
    if (Hash(compilerBytes) != job.at("compilerSHA256").get<std::string>()) throw std::runtime_error("camera compiler identity mismatch");
    const auto nativeRoot = std::filesystem::absolute(argv[1]), overlayRoot = std::filesystem::absolute(argv[2]);
    const FrozenSources native(nativeRoot, job.at("sources"));
    const CameraSources cameras(nativeRoot, overlayRoot, job, manifest);
    std::unique_ptr<CameraSources> cameraReference;
    if(job.value("compactDepthOnly",false)){
        auto referenceJob=job;referenceJob["depthOnly"]=false;referenceJob["compactDepthOnly"]=false;
        cameraReference=std::make_unique<CameraSources>(nativeRoot,overlayRoot,referenceJob,manifest);
    }
    std::ofstream output(afw_compact_shader::LongPath(std::filesystem::absolute(argv[5])), std::ios::binary | std::ios::trunc);
    if (!output) throw std::runtime_error("camera replay output");
    const auto& requests = job.at("requests");
    std::atomic<size_t> next{}, matched{}, compiled{}, compatible{}; std::mutex write;
    std::vector<std::thread> workers;
    for (unsigned i = 0; i < (std::min)(4u, (std::max)(1u, std::thread::hardware_concurrency())); ++i) workers.emplace_back([&] {
        for (;;) {
            const auto index = next.fetch_add(1); if (index >= requests.size()) return;
            const auto& record = requests[index];
            JSON result = {{"ordinal", record.at("ordinal")}, {"recipe", record.at("recipe")}, {"variants", JSON::array()}, {"liveReady", false}};
            try {
                result["native"] = native.Reproduce(record, compile);
                if (!result["native"].at("matched")) throw std::runtime_error("unqualified native recipe");
                ++matched;
                // Reflection comes from the captured native DXBC, whose hash
                // was reproduced above; no inferred descriptor is substituted.
                const auto codeFile = record.at("nativeBytecodeFile").get<std::string>();
                std::ifstream f(afw_compact_shader::LongPath(std::filesystem::path(codeFile)), std::ios::binary);
                Bytes bytes((std::istreambuf_iterator<char>(f)), {});
                if (!f || Hash(bytes) != record.at("nativeSHA256").get<std::string>()) throw std::runtime_error("native camera reference identity");
                Ptr<ID3D11ShaderReflection> reflection;
                if (FAILED(D3DReflect(bytes.data(), bytes.size(), IID_PPV_ARGS(&reflection)))) throw std::runtime_error("native camera reference reflection");
                for (unsigned eye = 0; eye < (job.value("depthOnly",false)&&!cameraReference?1u:2u); ++eye) {
                    // A compact slice is qualified against the exact existing
                    // camera shader, not just a similarly named source tree.
                    if(cameraReference){
                        const auto reference=cameraReference->Compile(record,eye,compile,reflection.Get());
                        if(!reference.value("compiled",false)||!reference.value("compatibleABI",false)||
                            reference.at("sha256")!=record.at("cameraSHA256").at(eye))
                            throw std::runtime_error("compact depth source does not reproduce camera shader");
                        result["cameraReferences"].push_back(reference);
                    }
                    auto variant = cameras.Compile(record, eye, compile, reflection.Get());
                    if (variant.at("compiled")) ++compiled;
                    if (variant.at("compatibleABI")) ++compatible;
                    result["variants"].push_back(std::move(variant));
                }
            } catch (const std::exception& e) { result["error"] = e.what(); }
            std::lock_guard lock(write); output << result.dump(-1, ' ', false, JSON::error_handler_t::replace) << '\n'; output.flush();
        }
    });
    for (auto& worker : workers) worker.join();
    if (!output) throw std::runtime_error("camera replay output write");
    std::cout << "CAMERA REPLAY requests=" << requests.size() << " nativeMatched=" << matched << " variantsCompiled=" << compiled
              << " compatibleABI=" << compatible << " compactAllocated=0 readinessMask=0 gameLaunched=0\n";
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
