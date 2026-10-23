#pragma once
#include "AFWDirectStereoPlans.h"
#include "AFWDirectStereoCompute.h"
#include <nlohmann/json.hpp>
namespace afw_direct {
using JSON=nlohmann::json;
inline afw_compact_shader::Digest Digest(const std::string& text){
    if(text.size()!=64)throw std::runtime_error("digest_size");afw_compact_shader::Digest d{};
    auto digit=[](char c)->unsigned{if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;throw std::runtime_error("digest_encoding");};
    for(unsigned i=0;i<32;++i)d[i]=uint8_t(digit(text[2*i])*16+digit(text[2*i+1]));return d;
}
inline afw_compact_shader::Bytes File(const std::filesystem::path& path){
    std::ifstream f(afw_compact_shader::LongPath(path),std::ios::binary|std::ios::ate);
    if(!f||f.tellg()<=0||f.tellg()>16*1024*1024)throw std::runtime_error("file_size_or_missing");
    afw_compact_shader::Bytes bytes(size_t(f.tellg()));f.seekg(0);f.read(reinterpret_cast<char*>(bytes.data()),bytes.size());
    if(!f)throw std::runtime_error("file_read");return bytes;
}
inline afw_compact_shader::Bytes VerifiedFile(const JSON& item){
    auto b=File(std::filesystem::path(item.at("path").get<std::string>()));afw_compact_shader::Digest d{};
    if(!afw_compact_shader::Hash(b,d)||d!=Digest(item.at("sha256")))throw std::runtime_error("file_digest");return b;
}
struct ProgramPack {
    std::vector<StereoPlans::Program> vertices,computes;
    std::string sha;
    static ProgramPack Load(const JSON& receipt){
        auto raw=VerifiedFile(receipt);auto j=JSON::parse(raw);ProgramPack pack;pack.sha=receipt.at("sha256");
        if(j.at("kind")!="native_coordinate_direct_selectors"||j.at("schema")!=1||j.at("passed")!=true||
            j.at("constantBuffersUnchanged")!=true||j.at("pixelShadersUnchanged")!=true||j.at("textureStorageUnchanged")!=true)
            throw std::runtime_error("wrong_program_domain");
        const auto& entries=j.at("programs");if(entries.empty()||entries.size()>256)throw std::runtime_error("program_count");
        for(const auto& p:entries){
            StereoPlans::Program program;program.native=VerifiedFile(p.at("original"));
            afw_compact_shader::Key key;key.nativeCode=Digest(p.at("original").at("sha256"));
            // The immutable compilation receipt contains every native/camera
            // digest and recipe; binding the complete receipt prevents mixing packs.
            key.sourceTree=Digest(pack.sha);key.compiler=Digest(j.at("compiler").at("sha256"));
            key.stage=afw_compact_shader::Stage(p.at("stage").get<unsigned>());
            if(key.stage!=afw_compact_shader::Stage::Vertex&&key.stage!=afw_compact_shader::Stage::Compute)throw std::runtime_error("stage");
            const auto& r=p.at("recipe");std::vector<std::pair<std::string,std::string>> macros;
            for(const auto& m:r.at("macros"))macros.emplace_back(m.at("name"),m.at("value").is_null()?"":m.at("value").get<std::string>());
            if(!afw_compact_shader::Recipe(r.at("path"),r.at("entry"),r.at("profile"),r.at("flags"),macros,key.recipe))throw std::runtime_error("recipe");
            if(p.at("cameras").size()!=2)throw std::runtime_error("camera_count");
            for(unsigned eye=0;eye<2;++eye)program.cameras[eye]={key,eye,VerifiedFile(p.at("cameras")[eye])};
            (key.stage==afw_compact_shader::Stage::Vertex?pack.vertices:pack.computes).push_back(std::move(program));
        }
        return pack;
    }
};
}
