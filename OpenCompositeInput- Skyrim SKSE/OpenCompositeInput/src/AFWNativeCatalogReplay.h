#pragma once
#include "AFWCompactShaderBank.h"
#include <nlohmann/json.hpp>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

// Offline reproduction of captured native compiler requests. No device,
// native cache mutation, compact allocation or camera macro is involved.
namespace afw_native_replay {
using JSON = nlohmann::json;
using Bytes = afw_compact_shader::Bytes;
template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
inline std::string PathKey(const std::filesystem::path& path) {
    auto value = path.lexically_normal().generic_string();
    for (auto& c : value) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return value;
}
inline std::string Hash(std::span<const uint8_t> bytes) {
    afw_compact_shader::Digest value{};
    if (!afw_compact_shader::Hash(bytes, value)) throw std::runtime_error("replay hash");
    return afw_compact_shader::Hex(value);
}
class FrozenSources {
    std::map<std::string, Bytes> files;
    class Includes final : public ID3DInclude {
        const std::map<std::string, Bytes>& files;
        std::filesystem::path base;
    public:
        std::set<std::string> opened;
        Includes(const std::map<std::string, Bytes>& files, std::filesystem::path base) : files(files), base(std::move(base)) {}
        HRESULT Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* size) override {
            try {
                const auto key = PathKey(base / name);
                const auto entry = files.find(key);
                if (entry == files.end() || entry->second.empty() || entry->second.size() > UINT_MAX) return E_FAIL;
                *data = entry->second.data(); *size = UINT(entry->second.size()); opened.insert(key);
                return S_OK;
            } catch (...) { return E_FAIL; }
        }
        HRESULT Close(LPCVOID) override { return S_OK; }
    };
public:
    FrozenSources(const std::filesystem::path& root, const JSON& manifest) {
        if (!root.is_absolute() || !manifest.is_object() || manifest.empty()) throw std::runtime_error("frozen source manifest");
        for (auto it = manifest.begin(); it != manifest.end(); ++it) {
            const std::filesystem::path relative(it.key());
            const auto key = PathKey(relative);
            if (relative.is_absolute() || key.starts_with("../") || files.contains(key)) throw std::runtime_error("frozen source path");
            std::ifstream f(afw_compact_shader::LongPath(root / relative), std::ios::binary);
            Bytes bytes((std::istreambuf_iterator<char>(f)), {});
            if (!f || bytes.empty() || bytes.size() > afw_compact_shader::MaximumCodeBytes || Hash(bytes) != it.value().get<std::string>())
                throw std::runtime_error("frozen source identity");
            files.emplace(key, std::move(bytes));
        }
    }
    JSON Reproduce(const JSON& record, decltype(&D3DCompile) compile) const {
        const auto& recipe = record.at("recipe");
        const auto path = recipe.at("path").get<std::string>();
        const auto source = files.find(PathKey(path));
        if (source == files.end()) throw std::runtime_error("replay source missing");
        const auto entry = recipe.at("entry").get<std::string>(), profile = recipe.at("profile").get<std::string>();
        const auto flags = recipe.at("flags").get<UINT>();
        std::vector<std::pair<std::string, std::optional<std::string>>> owned;
        bool utility = false;
        for (const auto& macro : recipe.at("macros")) {
            owned.emplace_back(macro.at("name").get<std::string>(), macro.at("value").is_null() ?
                std::nullopt : std::optional(macro.at("value").get<std::string>()));
            if (owned.back().first == "WINPC" && owned.back().second == "") utility = true;
        }
        std::vector<D3D_SHADER_MACRO> macros;
        for (const auto& [name, value] : owned) macros.push_back({name.c_str(), value ? value->c_str() : nullptr});
        macros.push_back({nullptr, nullptr});
        // Match both native include handlers: utility uses Data/Shaders root;
        // material includes resolve against the top-level source's directory.
        Includes includes(files, utility ? std::filesystem::path{} : std::filesystem::path(path).parent_path());
        Ptr<ID3DBlob> code, errors;
        const auto hr = compile(source->second.data(), source->second.size(), ("Data/Shaders/" + path).c_str(),
            macros.data(), &includes, entry.c_str(), profile.c_str(), flags, 0, &code, &errors);
        JSON result = {{"ordinal", record.at("ordinal")}, {"path", path}, {"profile", profile}, {"origin", record.at("origin")},
            {"nativeSHA256", record.at("nativeSHA256")}, {"includePolicy", utility ? "utility_root" : "material_source_directory"},
            {"compiled", SUCCEEDED(hr)}, {"matched", false}, {"includes", includes.opened}};
        if (FAILED(hr)) {
            result["error"] = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : "D3DCompile failed";
            return result;
        }
        // Native material CompileShader strips these chunks in normal mode.
        // Utility CompileShader retains the original D3DCompile result.
        if (!utility && !(flags & D3DCOMPILE_DEBUG)) {
            Ptr<ID3DBlob> stripped;
            if (FAILED(D3DStripShader(code->GetBufferPointer(), code->GetBufferSize(), D3DCOMPILER_STRIP_DEBUG_INFO |
                D3DCOMPILER_STRIP_TEST_BLOBS | D3DCOMPILER_STRIP_PRIVATE_DATA, &stripped))) throw std::runtime_error("replay native strip");
            code = stripped;
        }
        const auto hash = Hash({static_cast<const uint8_t*>(code->GetBufferPointer()), code->GetBufferSize()});
        result["reproducedSHA256"] = hash;
        result["matched"] = hash == record.at("nativeSHA256").get<std::string>();
        result["reproducedBytes"] = code->GetBufferSize();
        return result;
    }
};
}
