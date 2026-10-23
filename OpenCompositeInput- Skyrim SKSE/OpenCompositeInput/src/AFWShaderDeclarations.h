#pragma once
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <charconv>
#include <cstdint>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// RDEF can be stripped from otherwise valid engine DXBC. The public
// disassembler still exposes executable register declarations. These identify
// which D3D binding slots to query, NOT variable names/layouts or a compatible
// constant-buffer ABI. Prepare once per code identity, never per draw.
namespace afw_shader_declarations {
enum class Kind { ConstantBuffer, ShaderResource, UnorderedAccess, Sampler };
struct Binding {
    Kind kind{};
    unsigned slot=0,constantVectors=0;
    bool operator==(const Binding&)const=default;
};
struct Program {
    bool valid=false;
    std::string error;
    std::vector<Binding> bindings;
    std::array<unsigned,3> threads{};
    std::string assembly;
};
inline bool Number(std::string_view word,unsigned& value) {
    const auto [end,error]=std::from_chars(word.data(),word.data()+word.size(),value);
    return error==std::errc{}&&end==word.data()+word.size();
}
inline Program Prepare(std::span<const uint8_t> code) {
    Program result;
    auto fail=[&](const char* error){result.error=error;return result;};
    if(code.empty()||code.size()>16*1024*1024)return fail("code_size");
    Microsoft::WRL::ComPtr<ID3DBlob> disassembly;
    if(FAILED(D3DDisassemble(code.data(),code.size(),0,nullptr,&disassembly)))return fail("disassemble");
    result.assembly.assign(static_cast<const char*>(disassembly->GetBufferPointer()),disassembly->GetBufferSize());
    std::istringstream input(result.assembly);std::string line;
    bool profile=false;
    while(std::getline(input,line)) {
        const auto begin=line.find_first_not_of(" \t\r");
        if(begin==std::string::npos)continue;
        std::string_view text(line);text.remove_prefix(begin);
        if(text.starts_with("//"))continue;
        if(!profile) {
            // SM 5.1 register spaces/arrays require a different parser. Do not
            // silently interpret them as ordinary SM 5.0 slots.
            const auto end=text.find_first_of(" \t\r\0");
            const auto version=text.substr(0,end);
            if(version.size()<3)return fail("shader_profile");
            const auto type=version.substr(0,3),model=version.substr(3);
            profile=(type=="vs_"||type=="ps_"||type=="cs_"||type=="gs_"||type=="hs_"||type=="ds_")&&
                    (model=="5_0"||model=="4_0"||model=="4_1");
            if(!profile)return fail("shader_profile");
            continue;
        }
        const auto operationEnd=text.find_first_of(" \t\r");
        const auto operation=text.substr(0,operationEnd);
        if(operation=="dcl_thread_group") {
            if(operationEnd==std::string_view::npos)return fail("thread_group");
            std::string numbers(text.substr(operationEnd));
            for(char& c:numbers)if(c==',')c=' ';
            std::istringstream values(numbers);unsigned x=0,y=0,z=0;std::string trailing;
            if(!(values>>x>>y>>z)||values>>trailing||!x||!y||!z||x>1024||y>1024||z>1024||uint64_t(x)*y*z>1024)
                return fail("thread_group");
            result.threads={x,y,z};continue;
        }
        Kind kind;std::string_view prefix;
        if(operation=="dcl_constantbuffer"){kind=Kind::ConstantBuffer;prefix="CB";}
        else if(operation.starts_with("dcl_resource")){kind=Kind::ShaderResource;prefix="t";}
        else if(operation.starts_with("dcl_uav")){kind=Kind::UnorderedAccess;prefix="u";}
        else if(operation=="dcl_sampler"){kind=Kind::Sampler;prefix="s";}
        else continue;
        if(operationEnd==std::string_view::npos)return fail("binding_operand");
        auto operands=text.substr(operationEnd);
        // Split whitespace/comma separated operands; typed resources have a
        // parenthesized return-type list before the register.
        bool found=false;
        while(!operands.empty()) {
            const auto start=operands.find_first_not_of(" \t,\r");
            if(start==std::string_view::npos)break;
            operands.remove_prefix(start);
            const auto stop=operands.find_first_of(" \t,\r\0");
            auto word=operands.substr(0,stop);
            if(word.starts_with(prefix)&&word.size()>prefix.size()&&
               word[prefix.size()]>='0'&&word[prefix.size()]<='9') {
                word.remove_prefix(prefix.size());
                Binding binding{kind};
                if(kind==Kind::ConstantBuffer) {
                    const auto bracket=word.find('[');
                    if(bracket==std::string_view::npos||!word.ends_with("]")||
                       !Number(word.substr(0,bracket),binding.slot)||
                       !Number(word.substr(bracket+1,word.size()-bracket-2),binding.constantVectors)||
                       !binding.constantVectors||binding.constantVectors>4096)return fail("constant_declaration");
                }else if(!Number(word,binding.slot))return fail("register_declaration");
                const unsigned limit=kind==Kind::ConstantBuffer?14:kind==Kind::ShaderResource?128:
                                     kind==Kind::Sampler?16:64;
                if(binding.slot>=limit)return fail("register_limit");
                for(const auto& previous:result.bindings)
                    if(previous.kind==kind&&previous.slot==binding.slot)return fail("duplicate_binding");
                result.bindings.push_back(binding);found=true;break;
            }
            if(stop==std::string_view::npos)break;
            operands.remove_prefix(stop+1);
        }
        if(!found)return fail("binding_operand");
    }
    if(!profile)return fail("shader_profile");
    result.valid=true;return result;
}
}
