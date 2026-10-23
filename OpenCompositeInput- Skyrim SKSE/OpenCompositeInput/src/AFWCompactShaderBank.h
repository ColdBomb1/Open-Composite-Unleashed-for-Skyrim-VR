#pragma once
#include <Windows.h>
#include <bcrypt.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <span>
#include <string>
#include <vector>

// A storage domain is not a camera index. A compact material needs TWO cached
// camera variants, even though it writes to ONE image. This bank is deliberately
// disconnected from live hooks until the other creation readiness domains pass.
namespace afw_compact_shader {
template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
using Digest=std::array<uint8_t,32>;
using Bytes=std::vector<uint8_t>;
enum class Stage:uint32_t { Vertex=0, Pixel=1, Compute=2 };
enum class TargetDomain { CompactScene, IndependentNative };
inline constexpr uint32_t Revision=1;
inline constexpr size_t MaximumCodeBytes=16*1024*1024;
inline bool Valid(Stage stage){return stage==Stage::Vertex||stage==Stage::Pixel||stage==Stage::Compute;}
inline bool Nonzero(const Digest& value){return std::any_of(value.begin(),value.end(),[](auto x){return x!=0;});}
inline bool Hash(std::span<const uint8_t> bytes,Digest& result){
    result={};BCRYPT_ALG_HANDLE alg=nullptr;
    if(bytes.size()>ULONG_MAX||BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return false;
    // BCryptHash's one-shot declaration requires a Windows 10 target. CS's
    // universal build targets an older SDK ABI; streaming SHA-256 is identical.
    ULONG objectBytes=0,returned=0;BCRYPT_HASH_HANDLE hash=nullptr;
    auto status=BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&objectBytes),sizeof(objectBytes),&returned,0);
    Bytes object(objectBytes,0);
    if(status>=0)status=BCryptCreateHash(alg,&hash,object.data(),objectBytes,nullptr,0,0);
    if(status>=0)status=BCryptHashData(hash,const_cast<PUCHAR>(bytes.data()),ULONG(bytes.size()),0);
    if(status>=0)status=BCryptFinishHash(hash,result.data(),ULONG(result.size()),0);
    if(hash)BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg,0);if(status<0){result={};return false;}return true;
}
inline std::string Hex(const Digest& d){
    const char* digits="0123456789abcdef";std::string s;for(auto b:d){s+=digits[b>>4];s+=digits[b&15];}return s;
}
inline void U32(Bytes& bytes,uint32_t value){for(unsigned n=0;n<4;++n)bytes.push_back(uint8_t(value>>(8*n)));}
inline void Append(Bytes& bytes,const Digest& d){bytes.insert(bytes.end(),d.begin(),d.end());}
inline void Text(Bytes& bytes,const std::string& value){U32(bytes,uint32_t(value.size()));bytes.insert(bytes.end(),value.begin(),value.end());}
inline std::filesystem::path LongPath(const std::filesystem::path& path){
    if(path.empty())return {};
    const auto absolute=std::filesystem::absolute(path).lexically_normal().make_preferred().wstring();
    if(absolute.starts_with(L"\\\\?\\"))return absolute;
    if(absolute.starts_with(L"\\\\"))return L"\\\\?\\UNC\\"+absolute.substr(2);
    return L"\\\\?\\"+absolute;
}

struct Key {
    Digest nativeCode{},sourceTree{},compiler{},recipe{};
    Stage stage=Stage::Vertex;
    uint32_t revision=Revision;
    auto operator<=>(const Key&)const=default;
    bool Valid()const{return revision==Revision&&afw_compact_shader::Valid(stage)&&Nonzero(nativeCode)&&Nonzero(sourceTree)&&Nonzero(compiler)&&Nonzero(recipe);}
    Bytes Encode(unsigned eye)const{
        Bytes b;Text(b,"AFW.compact.camera.shader");U32(b,revision);U32(b,uint32_t(stage));U32(b,eye);
        Append(b,nativeCode);Append(b,sourceTree);Append(b,compiler);Append(b,recipe);return b;
    }
};
// All caller macros, including feature/global settings, belong in the recipe.
// Do not use CS's descriptor-only memory key or its local-defines-only key.
// The producer adds AFW_COMPACT_EYE itself, never from an ambiguous caller macro.
inline bool Recipe(const std::string& path,const std::string& entry,const std::string& profile,
                   uint32_t flags,std::vector<std::pair<std::string,std::string>> defines,Digest& digest){
    digest={};if(path.empty()||entry.empty()||profile.empty()||path.find('\\')!=std::string::npos)return false;
    std::sort(defines.begin(),defines.end());
    for(size_t i=0;i<defines.size();++i){
        const auto& [name,value]=defines[i];
        if(name.empty()||name=="AFW_COMPACT_EYE"||(i&&name==defines[i-1].first))return false;
        if(name.find('\0')!=std::string::npos||value.find('\0')!=std::string::npos)return false;
    }
    Bytes b;Text(b,path);Text(b,entry);Text(b,profile);U32(b,flags);U32(b,uint32_t(defines.size()));
    for(const auto& [name,value]:defines){Text(b,name);Text(b,value);}return Hash(b,digest);
}
// Fingerprint the complete frozen include tree (overlay takes precedence).
// Content changes invalidate caches even when mtimes are preserved. Paths are
// relative, sorted and length-delimited; native and overlay bytes stay separate
// at staging but the fingerprint describes the effective compilation tree.
inline bool SourceTree(const std::filesystem::path& native,const std::filesystem::path& overlay,Digest& result){
    result={};std::map<std::string,std::filesystem::path> files;
    for(const auto& root:{native,overlay}){
        if(!std::filesystem::is_directory(root))return false;
        for(const auto& f:std::filesystem::recursive_directory_iterator(root))if(f.is_regular_file()){
            auto ext=f.path().extension().string();if(ext!=".hlsl"&&ext!=".hlsli")continue;
            files[f.path().lexically_relative(root).generic_string()]=f.path();
        }
    }
    if(files.empty())return false;Bytes b;
    for(const auto& [name,path]:files){
        std::ifstream stream(path,std::ios::binary);if(!stream)return false;
        Bytes data((std::istreambuf_iterator<char>(stream)),{});Digest d{};if(!Hash(data,d))return false;
        Text(b,name);Append(b,d);
    }
    return Hash(b,result);
}
struct Code {Key key;unsigned eye=2;Bytes bytes;};

// Workspace-owned persistent cache; never reads/writes the installed CS cache.
// A key includes native DXBC, source contents, compiler DLL contents, all macros,
// flags, entry/profile, domain revision and physical camera. No time delay and
// no timestamp-based validity. Cache miss is handled BEFORE a compact epoch.
class DiskCache {
    std::filesystem::path root_;
public:
    explicit DiskCache(std::filesystem::path root):root_(LongPath(root)){}
    std::filesystem::path Path(const Key& key,unsigned eye)const{
        Digest hash{};if(root_.empty()||!key.Valid()||eye>1||!Hash(key.Encode(eye),hash))return {};
        return root_/(Hex(hash)+".afwshader");
    }
    bool Load(const Key& key,unsigned eye,Code& output)const{
        output={};const auto path=Path(key,eye);if(path.empty())return false;
        std::ifstream f(path,std::ios::binary|std::ios::ate);if(!f)return false;
        const auto header=key.Encode(eye);const auto size=f.tellg();
        if(size<std::streamoff(header.size()+32+4)||size>std::streamoff(header.size()+32+4+MaximumCodeBytes))return false;
        f.seekg(0);Bytes bytes(size_t(size),0);if(!f.read(reinterpret_cast<char*>(bytes.data()),size))return false;
        if(!std::equal(header.begin(),header.end(),bytes.begin()))return false;
        Digest expected{};std::copy_n(bytes.begin()+header.size(),32,expected.begin());
        const size_t offset=header.size()+32;uint32_t length=0;
        for(unsigned n=0;n<4;++n)length|=uint32_t(bytes[offset+n])<<(8*n);
        if(length<4||length>MaximumCodeBytes||bytes.size()!=offset+4+length)return false;
        Bytes code(bytes.begin()+offset+4,bytes.end());Digest actual{};
        if(!Hash(code,actual)||actual!=expected)return false;
        output={key,eye,std::move(code)};return true;
    }
    bool Save(const Code& code)const{
        const auto path=Path(code.key,code.eye);if(path.empty()||code.bytes.size()<4||code.bytes.size()>MaximumCodeBytes)return false;
        Digest hash{};if(!Hash(code.bytes,hash))return false;
        auto data=code.key.Encode(code.eye);Append(data,hash);U32(data,uint32_t(code.bytes.size()));data.insert(data.end(),code.bytes.begin(),code.bytes.end());
        std::error_code ec;std::filesystem::create_directories(root_,ec);if(ec)return false;
        // Unique temporary file and atomic rename; readers never see half a blob.
        const auto temp=std::filesystem::path(path.wstring()+L"."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetCurrentThreadId())+L".tmp");
        {std::ofstream f(temp,std::ios::binary|std::ios::trunc);if(!f)return false;
         f.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));f.flush();if(!f)return false;}
        if(!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
            std::filesystem::remove(temp,ec);return false;}return true;
    }
};

inline bool ReflectUncached(std::span<const uint8_t> code,Stage stage,Ptr<ID3D11ShaderReflection>& reflection){
    if(code.size()<4||code.size()>MaximumCodeBytes||!Valid(stage)||FAILED(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflection))))return false;
    D3D11_SHADER_DESC desc{};if(FAILED(reflection->GetDesc(&desc)))return false;
    const auto expected=stage==Stage::Vertex?D3D11_SHVER_VERTEX_SHADER:stage==Stage::Pixel?D3D11_SHVER_PIXEL_SHADER:D3D11_SHVER_COMPUTE_SHADER;
    return D3D11_SHVER_GET_TYPE(desc.Version)==uint32_t(expected);
}
// Reflection describes immutable bytecode, never live bindings or resources.
// A pointer is only a lookup hint: every hit compares the full byte sequence.
// Saturation uses the uncached path; retained entries are never evicted while
// callers may hold reflection interfaces. Each render thread owns its cache.
class ReflectionCache {
    struct Entry {Bytes code;const uint8_t* hint=nullptr;Stage stage;Digest identity;Ptr<ID3D11ShaderReflection> reflection;};
    std::vector<Entry> entries_;
    size_t maxEntries_,maxBytes_;
public:
    struct Stats {uint64_t hits=0,preparations=0,uncached=0,failures=0,entries=0,bytes=0;};
private:
    Stats stats_;
public:
    explicit ReflectionCache(size_t maxEntries=512,size_t maxBytes=32*1024*1024):maxEntries_(maxEntries),maxBytes_(maxBytes){}
    void Clear(){entries_.clear();stats_={};}
    Stats Report()const{return stats_;}
    bool Load(std::span<const uint8_t> code,Stage stage,Ptr<ID3D11ShaderReflection>& output,Digest* identity=nullptr){
        if(code.size()<4||code.size()>MaximumCodeBytes||!Valid(stage)){++stats_.failures;return false;}
        auto match=[&](Entry& e){return e.stage==stage&&e.code.size()==code.size()&&std::equal(code.begin(),code.end(),e.code.begin());};
        Entry* hit=nullptr;
        for(auto& e:entries_)if(e.hint==code.data()&&match(e)){hit=&e;break;}
        if(!hit)for(auto& e:entries_)if(match(e)){hit=&e;break;}
        if(hit){++stats_.hits;hit->hint=code.data();output=hit->reflection;if(identity)*identity=hit->identity;return true;}
        Entry e;e.stage=stage;e.hint=code.data();e.code.assign(code.begin(),code.end());
        ++stats_.preparations;
        if(!ReflectUncached(e.code,stage,e.reflection)||!Hash(e.code,e.identity)){++stats_.failures;return false;}
        output=e.reflection;if(identity)*identity=e.identity;
        if(entries_.size()<maxEntries_&&e.code.size()<=maxBytes_-stats_.bytes){
            stats_.bytes+=e.code.size();entries_.push_back(std::move(e));stats_.entries=entries_.size();
        }else ++stats_.uncached;
        return true;
    }
};
struct ReflectionThread {bool enabled=false;ReflectionCache cache;};
inline thread_local ReflectionThread reflectionThread;
class ReflectionScope {
    bool previous_;
public:
    explicit ReflectionScope(bool enabled):previous_(reflectionThread.enabled){reflectionThread.enabled=enabled;}
    ~ReflectionScope(){reflectionThread.enabled=previous_;}
    ReflectionScope(const ReflectionScope&)=delete;ReflectionScope& operator=(const ReflectionScope&)=delete;
};
inline bool Reflection(std::span<const uint8_t> code,Stage stage,Ptr<ID3D11ShaderReflection>& reflection){
    return reflectionThread.enabled?reflectionThread.cache.Load(code,stage,reflection):ReflectUncached(code,stage,reflection);
}
inline bool ObjectStage(ID3D11DeviceChild* object,Stage stage){
    if(!object||!Valid(stage))return false;
    if(stage==Stage::Vertex){Ptr<ID3D11VertexShader> p;return SUCCEEDED(object->QueryInterface(IID_PPV_ARGS(&p)));}
    if(stage==Stage::Pixel){Ptr<ID3D11PixelShader> p;return SUCCEEDED(object->QueryInterface(IID_PPV_ARGS(&p)));}
    Ptr<ID3D11ComputeShader> p;return SUCCEEDED(object->QueryInterface(IID_PPV_ARGS(&p)));
}
inline constexpr GUID CreationTag={0xc3b4c0a1,0x728e,0x4f02,{0x8f,0x49,0x47,0xfa,0x55,0x81,0x60,0x05}};
struct Creation {uint32_t version=Revision,stage=0;Digest nativeCode{};};
static_assert(sizeof(Creation)==40);
// Call on a successful Create*Shader observation with its actual input DXBC.
// A COM object's retained reference prevents address reuse being mistaken for
// the same native shader. No material name, timestamp or FNV-only match suffices.
inline bool NoteCreation(ID3D11DeviceChild* object,Stage stage,std::span<const uint8_t> code){
    Ptr<ID3D11ShaderReflection> reflection;Creation tag{};tag.stage=uint32_t(stage);
    if(!ObjectStage(object,stage))return false;
    if(reflectionThread.enabled){if(!reflectionThread.cache.Load(code,stage,reflection,&tag.nativeCode))return false;}
    else if(!Reflection(code,stage,reflection)||!Hash(code,tag.nativeCode))return false;
    Creation previous{};UINT size=sizeof(previous);
    if(SUCCEEDED(object->GetPrivateData(CreationTag,&size,&previous)))
        return size==sizeof(previous)&&previous.version==tag.version&&previous.stage==tag.stage&&previous.nativeCode==tag.nativeCode;
    return SUCCEEDED(object->SetPrivateData(CreationTag,sizeof(tag),&tag));
}

inline bool SameType(ID3D11ShaderReflectionType* a,ID3D11ShaderReflectionType* b,unsigned depth=0){
    D3D11_SHADER_TYPE_DESC x{},y{};
    if(depth>16||FAILED(a->GetDesc(&x))||FAILED(b->GetDesc(&y))||x.Class!=y.Class||x.Type!=y.Type||
       x.Rows!=y.Rows||x.Columns!=y.Columns||x.Elements!=y.Elements||x.Members!=y.Members||x.Offset!=y.Offset)return false;
    for(UINT i=0;i<x.Members;++i){
        const char* an=a->GetMemberTypeName(i),*bn=b->GetMemberTypeName(i);
        if(!an||!bn||std::strcmp(an,bn)||!SameType(a->GetMemberTypeByIndex(i),b->GetMemberTypeByIndex(i),depth+1))return false;
    }
    return true;
}

// Extra pass-local data needs an explicit owner and exact reflected ABI. This
// does not grant arbitrary new slots to material/camera variants. The producer
// must bind these buffers for this pass and include their source in the key.
struct OwnedField {
    const char* name;UINT offset,size;
    D3D_SHADER_VARIABLE_CLASS storage;D3D_SHADER_VARIABLE_TYPE type;
    UINT rows,columns,elements=0;
};
struct OwnedBuffer {const char* name;UINT slot,size;std::span<const OwnedField> fields;};
struct OwnedResource {
    const char* name;D3D_SHADER_INPUT_TYPE type;UINT slot;
    D3D_SRV_DIMENSION dimension;D3D_RESOURCE_RETURN_TYPE returnType;UINT samples;
};
inline bool OwnedABI(ID3D11ShaderReflection* native,ID3D11ShaderReflection* compact,
                     const D3D11_SHADER_INPUT_BIND_DESC& binding,const OwnedBuffer& owner){
    if(binding.Type!=D3D_SIT_CBUFFER||binding.BindPoint!=owner.slot||binding.BindCount!=1||
       std::strcmp(binding.Name,owner.name)||owner.slot>=D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT)return false;
    D3D11_SHADER_DESC nd{};if(FAILED(native->GetDesc(&nd)))return false;
    for(UINT i=0;i<nd.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC n{};
        if(FAILED(native->GetResourceBindingDesc(i,&n)))return false;
        if(n.Type==D3D_SIT_CBUFFER&&owner.slot>=n.BindPoint&&owner.slot<n.BindPoint+n.BindCount)return false;
    }
    auto cb=compact->GetConstantBufferByName(binding.Name);D3D11_SHADER_BUFFER_DESC desc{};
    if(FAILED(cb->GetDesc(&desc))||desc.Type!=D3D_CT_CBUFFER||desc.Size!=owner.size||desc.Variables!=owner.fields.size())return false;
    for(const auto& field:owner.fields){auto var=cb->GetVariableByName(field.name);D3D11_SHADER_VARIABLE_DESC vd{};D3D11_SHADER_TYPE_DESC td{};
        if(FAILED(var->GetDesc(&vd))||FAILED(var->GetType()->GetDesc(&td))||vd.StartOffset!=field.offset||vd.Size!=field.size||
           td.Class!=field.storage||td.Type!=field.type||td.Rows!=field.rows||td.Columns!=field.columns||
           td.Elements!=field.elements||td.Members!=0)return false;
    }
    return true;
}
// Existing bindings and every active native CB field retain their ABI. Only
// explicitly owned CBs/resources are permitted. A source-declared but native
// compiler-eliminated SRV still needs an owner when a compact pass activates it.
inline bool Compatible(ID3D11ShaderReflection* native,ID3D11ShaderReflection* compact,
                       std::span<const OwnedBuffer> owners={},std::span<const OwnedResource> resources={}){
    if(!native||!compact)return false;
    for(size_t i=0;i<owners.size();++i){const auto& a=owners[i];
        if(!a.name||!a.size||(a.size&15)||a.fields.empty())return false;
        std::set<std::string> names;
        for(const auto& f:a.fields)if(!f.name||!names.insert(f.name).second||uint64_t(f.offset)+f.size>a.size)return false;
        for(size_t j=0;j<i;++j)if(a.slot==owners[j].slot||!std::strcmp(a.name,owners[j].name))return false;
        D3D11_SHADER_INPUT_BIND_DESC n{},c{};
        if(SUCCEEDED(native->GetResourceBindingDescByName(a.name,&n))||FAILED(compact->GetResourceBindingDescByName(a.name,&c))||
           !OwnedABI(native,compact,c,a))return false;
    }
    for(size_t i=0;i<resources.size();++i){const auto& a=resources[i];D3D11_SHADER_INPUT_BIND_DESC n{},c{};
        if(!a.name||a.type!=D3D_SIT_TEXTURE||a.slot>=D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT||
           SUCCEEDED(native->GetResourceBindingDescByName(a.name,&n))||FAILED(compact->GetResourceBindingDescByName(a.name,&c))||
           c.Type!=a.type||c.BindPoint!=a.slot||c.BindCount!=1||c.Dimension!=a.dimension||c.ReturnType!=a.returnType||c.NumSamples!=a.samples)return false;
        for(size_t j=0;j<i;++j)if(a.slot==resources[j].slot||!std::strcmp(a.name,resources[j].name))return false;
        D3D11_SHADER_DESC nd{};if(FAILED(native->GetDesc(&nd)))return false;
        for(UINT j=0;j<nd.BoundResources;++j){if(FAILED(native->GetResourceBindingDesc(j,&n)))return false;
            const bool srv=n.Type==D3D_SIT_TEXTURE||n.Type==D3D_SIT_TBUFFER||n.Type==D3D_SIT_STRUCTURED||n.Type==D3D_SIT_BYTEADDRESS;
            if(srv&&a.slot>=n.BindPoint&&a.slot<n.BindPoint+n.BindCount)return false;}
    }
    D3D11_SHADER_DESC desc{};if(FAILED(compact->GetDesc(&desc)))return false;
    for(UINT i=0;i<desc.BoundResources;++i){
        D3D11_SHADER_INPUT_BIND_DESC c{},n{};if(FAILED(compact->GetResourceBindingDesc(i,&c)))return false;
        if(FAILED(native->GetResourceBindingDescByName(c.Name,&n))){
            auto owner=std::find_if(owners.begin(),owners.end(),[&](const auto& o){return !std::strcmp(o.name,c.Name);});
            auto resource=std::find_if(resources.begin(),resources.end(),[&](const auto& o){return !std::strcmp(o.name,c.Name);});
            if(owner==owners.end()&&resource==resources.end())return false;
            continue;
        }
        if(c.Type!=n.Type||c.BindPoint!=n.BindPoint||
            c.BindCount!=n.BindCount||c.Dimension!=n.Dimension||c.ReturnType!=n.ReturnType||c.NumSamples!=n.NumSamples)return false;
        if(c.Type!=D3D_SIT_CBUFFER)continue;
        auto cb=compact->GetConstantBufferByName(c.Name),nb=native->GetConstantBufferByName(c.Name);
        D3D11_SHADER_BUFFER_DESC cd{},nd{};if(FAILED(cb->GetDesc(&cd))||FAILED(nb->GetDesc(&nd))||cd.Size!=nd.Size)return false;
        for(UINT j=0;j<cd.Variables;++j){
            D3D11_SHADER_VARIABLE_DESC cv{},nv{};if(FAILED(cb->GetVariableByIndex(j)->GetDesc(&cv)))return false;
            if(!(cv.uFlags&D3D_SVF_USED))continue;
            auto var=nb->GetVariableByName(cv.Name);
            if(FAILED(var->GetDesc(&nv))||cv.StartOffset!=nv.StartOffset||cv.Size!=nv.Size||
               !SameType(cb->GetVariableByIndex(j)->GetType(),var->GetType()))return false;
        }
    }
    return true;
}

class Bank {
    struct Entry {Key key;Ptr<ID3D11DeviceChild> native;std::array<Ptr<ID3D11DeviceChild>,2> compact;std::array<Digest,2> codeHashes;};
    Ptr<ID3D11Device> device_;
    std::map<ID3D11DeviceChild*,Entry> entries_;
    std::set<Key> required_;
    uint64_t generation_=0;
    uint32_t sequence_=0,eye_=2,eyeMask_=3;
    bool ready_=false,frame_=false,previousFrame_=false;
    std::string failure_;
    bool Fail(const char* reason){ready_=frame_=false;eye_=2;failure_=reason;return false;}
    bool Device(ID3D11DeviceChild* object)const{Ptr<ID3D11Device> device;if(object)object->GetDevice(&device);return device&&device==device_;}
    bool Create(const Code& code,Ptr<ID3D11DeviceChild>& object){
        HRESULT hr=E_FAIL;
        if(code.key.stage==Stage::Vertex){Ptr<ID3D11VertexShader> p;hr=device_->CreateVertexShader(code.bytes.data(),code.bytes.size(),nullptr,&p);object=p;}
        if(code.key.stage==Stage::Pixel){Ptr<ID3D11PixelShader> p;hr=device_->CreatePixelShader(code.bytes.data(),code.bytes.size(),nullptr,&p);object=p;}
        if(code.key.stage==Stage::Compute){Ptr<ID3D11ComputeShader> p;hr=device_->CreateComputeShader(code.bytes.data(),code.bytes.size(),nullptr,&p);object=p;}
        return SUCCEEDED(hr);
    }
public:
    explicit Bank(ID3D11Device* device):device_(device){}
    // Preparation metadata/naming only. Never a substitute for Select's
    // qualified frame and catalog checks; unavailable once an epoch is sealed.
    ID3D11DeviceChild* Prepared(ID3D11DeviceChild* native,unsigned eye)const{
        if(ready_||frame_||eye>1)return nullptr;
        const auto found=entries_.find(native);
        return found==entries_.end()?nullptr:found->second.compact[eye].Get();
    }
    bool Install(ID3D11DeviceChild* native,std::span<const uint8_t> original,const Code& left,const Code& right,
                 std::span<const OwnedBuffer> owners={},std::span<const OwnedResource> resources={}){
        if(ready_||frame_)return Fail("install_during_epoch");
        if(!device_||!left.key.Valid()||left.key!=right.key||left.eye!=0||right.eye!=1||!Device(native)||!ObjectStage(native,left.key.stage))return false;
        Creation tag{};UINT size=sizeof(tag);Digest hash{};
        if(FAILED(native->GetPrivateData(CreationTag,&size,&tag))||size!=sizeof(tag)||tag.version!=Revision||
           tag.stage!=uint32_t(left.key.stage)||tag.nativeCode!=left.key.nativeCode||!Hash(original,hash)||hash!=tag.nativeCode)return false;
        Ptr<ID3D11ShaderReflection> n,a,b;
        if(!Reflection(original,left.key.stage,n)||!Reflection(left.bytes,left.key.stage,a)||!Reflection(right.bytes,left.key.stage,b)||
           !Compatible(n.Get(),a.Get(),owners,resources)||!Compatible(n.Get(),b.Get(),owners,resources))return false;
        Entry e{left.key,native,{},{}};if(!Hash(left.bytes,e.codeHashes[0])||!Hash(right.bytes,e.codeHashes[1]))return false;
        auto old=entries_.find(native);if(old!=entries_.end())return old->second.key==left.key&&old->second.codeHashes==e.codeHashes;
        if(!Create(left,e.compact[0])||!Create(right,e.compact[1]))return false;
        entries_.emplace(native,std::move(e));return true;
    }
    // Caller must enumerate every shader it permits in the compact epoch. This
    // readiness is shader-bank readiness only, never full-pipeline readiness.
    bool BeginEpoch(uint64_t generation,std::span<const Key> required,uint32_t eyeMask=3){
        if(!eyeMask||eyeMask>3||frame_||ready_||!device_||!generation||generation<=generation_||required.empty())return false;
        std::set<Key> expected(required.begin(),required.end());if(expected.size()!=required.size())return false;
        for(const auto& key:expected){
            if(!key.Valid())return false;bool found=false;
            for(const auto& [object,entry]:entries_)if(entry.key==key)found=true;
            if(!found)return false;
        }
        required_=std::move(expected);eyeMask_=eyeMask;generation_=generation;ready_=true;previousFrame_=false;failure_.clear();return true;
    }
    bool BeginFrame(uint64_t generation,uint32_t sequence,unsigned eye){
        if(!ready_||frame_||generation!=generation_||eye>1||!(eyeMask_&(1u<<eye))||eye!=(sequence&1u)||
            (previousFrame_&&sequence!=uint32_t(sequence_+(eyeMask_==3?1:2))))return Fail("frame_identity");
        sequence_=sequence;eye_=eye;frame_=true;return true;
    }
    ID3D11DeviceChild* Select(ID3D11DeviceChild* native,Stage stage,TargetDomain domain){
        if(!ready_||!frame_||!Device(native)||!ObjectStage(native,stage)){Fail("bind_identity");return nullptr;}
        if(domain==TargetDomain::IndependentNative)return native;
        if(domain!=TargetDomain::CompactScene){Fail("target_domain");return nullptr;}
        const auto it=entries_.find(native);
        if(it==entries_.end()||it->second.key.stage!=stage||!required_.contains(it->second.key)){
            Fail("unqualified_compact_shader");return nullptr;}
        return it->second.compact[eye_].Get();
    }
    bool EndFrame(){if(!ready_||!frame_)return false;frame_=false;previousFrame_=true;eye_=2;return true;}
    void Suspend(){ready_=frame_=previousFrame_=false;eye_=2;required_.clear();}
    bool Ready()const{return ready_;}
    const std::string& Failure()const{return failure_;}
};
}
