#pragma once
#include "AFWDeferredEye.h"
#include <bcrypt.h>
#include <string>
#include <cstring>
#include <cmath>
#pragma comment(lib,"bcrypt.lib")

namespace afw_shadow {
using afw_deferred::Ptr;
inline std::string Digest(const void* data,size_t size){
    if(!data||size>ULONG_MAX)return {};
    BCRYPT_ALG_HANDLE algorithm=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;
    unsigned char bytes[32]{};bool ok=false;
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0){
        if(BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)>=0){
            ok=BCryptHashData(hash,(PUCHAR)data,ULONG(size),0)>=0&&BCryptFinishHash(hash,bytes,32,0)>=0;
            BCryptDestroyHash(hash);
        }BCryptCloseAlgorithmProvider(algorithm,0);
    }
    if(!ok)return {};std::string result;constexpr char hex[]="0123456789abcdef";
    for(auto b:bytes){result+=hex[b>>4];result+=hex[b&15];}return result;
}
inline constexpr GUID Contract={0x71596744,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x44}};
// Exact installed-source bytecode, independently recompiled and matched to V43.
// Narrow experiment: 53 samples, R24 depth, normal and skip-validation compiler
// modes. Any other shader/settings/compiler use the native per-eye routine.
inline bool TagShader(ID3D11ComputeShader* shader,const void* code,size_t size){
    if(!shader||(size!=23704&&size!=23836))return false;
    const auto hash=Digest(code,size);uint32_t tag=0;
    if(hash=="e2f724f73eaafc97ff2b12f0941fa311ff467275fe30516bbd606da43d6de2ea"||
       hash=="b6a6bfb2910b505dbd77351236bedcf4e5d99e6ebda5e8938fb8243ca3b2f0ef")tag=1;
    if(hash=="5d1664ba0531b9e860d2858f2a1f9c8e0d94113b1e8c45b66204cc1c68bdb7ce"||
       hash=="b26cca569a6fb07b9a1188f1fa141cbb4026eb1900e7c9fe4b168a4fbc14d0c1")tag=2;
    return tag&&SUCCEEDED(shader->SetPrivateData(Contract,4,&tag));
}
inline uint32_t ShaderEye(ID3D11ComputeShader* shader){
    uint32_t tag=0;UINT bytes=4;
    return shader&&SUCCEEDED(shader->GetPrivateData(Contract,&bytes,&tag))&&bytes==4&&tag>=1&&tag<=2?tag-1:UINT32_MAX;
}
// Installed RC59 PDB + disassembly, not the sibling checkout's C++ layout.
struct EyeCall {
    ID3D11DeviceContext** context;
    const int* viewport;
    const uint8_t* foveation;
    const float* dynamic;
    const uint32_t* sampleCount;
    const uint32_t* readCount;
    const uint8_t* self;
};
static_assert(sizeof(EyeCall)==56);
inline bool AuditedImage(const uint8_t* base){
    if(!base)return false;
    const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<=0||dos->e_lfanew>4096)return false;
    const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    if(nt->Signature!=IMAGE_NT_SIGNATURE||nt->FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64||
       nt->FileHeader.TimeDateStamp!=0x6a4b7f56||nt->OptionalHeader.SizeOfImage!=0x12d3000)return false;
    return Digest(base+0x34e0b0,0xf85)=="c0e48bba0956eba4ca8b4eac3c47a95db269d96be3ab4646de366e773ae0a4f5"&&
        Digest(base+0x34fa80,0x58d)=="8cdfaef19a4d4250896d396894edc4053b8c71c6b2f543c08793fad70044a6eb"&&
        Digest(base+0x34f410,0x624)=="a8414ff6d0b092fad23e4a376a68a9da91c73d2d4ae1250f381d00836d3912ca";
}
template<class T> inline T Read(const uint8_t* p,size_t offset){T v{};std::memcpy(&v,p+offset,sizeof(v));return v;}
class Router {
public:
    struct Counts{uint64_t seen=0,qualified=0,skipped=0,rejected=0,syncFallback=0,left=0,right=0;} counts;
    void ResetCounts(){counts={};}
    bool Skip(const EyeCall* call,ID3D11ComputeShader* shader,uint32_t sourceEye,float inverseX,float inverseY,
        ID3D11DeviceContext* owner,ID3D11Resource* main,uint32_t selectedEye,bool candidate,uintptr_t expectedVtable){
        ++counts.seen;
        const auto reject=[&](){++counts.rejected;return false;};
        if(!call||!call->context||!*call->context||*call->context!=owner||!owner||!main||sourceEye>1||selectedEye>1||
            owner->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!call->self||!call->viewport||!call->dynamic||
            !call->sampleCount||!call->readCount||!call->foveation||Read<uintptr_t>(call->self,0)!=expectedVtable)return reject();
        // Read the live setting for EACH eye, before omitting any work. Nothing
        // changes this setting or the native clear/copy/sync/consumer sequence.
        if(call->self[112]){++counts.syncFallback;return reject();}
        if(call->foveation[1]||call->dynamic[0]!=1.f||call->dynamic[1]!=1.f||
            !*call->sampleCount||*call->sampleCount>53||*call->readCount!=2||
            ShaderEye(shader)!=sourceEye)return reject();
        for(uint32_t eye=0;eye<2;++eye){
            auto s=Read<ID3D11ComputeShader*>(call->self,136+eye*8);
            if(ShaderEye(s)!=eye||(eye==sourceEye&&s!=shader))return reject();
        }
        D3D11_TEXTURE2D_DESC mainDesc{};
        if(!afw_deferred::TextureDesc(main,mainDesc)||mainDesc.Width<2||(mainDesc.Width&1)||!mainDesc.Height||
            call->viewport[0]!=int(mainDesc.Width/2)||call->viewport[1]!=int(mainDesc.Height)||
            inverseX!=1.f/call->viewport[0]||inverseY!=1.f/call->viewport[1])return reject();
        Ptr<ID3D11ShaderResourceView> depth;owner->CSGetShaderResources(0,1,&depth);
        Ptr<ID3D11UnorderedAccessView> output;owner->CSGetUnorderedAccessViews(0,1,&output);
        if(!depth||!output)return reject();
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};depth->GetDesc(&sv);
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};output->GetDesc(&uv);
        if(sv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||sv.Texture2D.MostDetailedMip||sv.Texture2D.MipLevels!=1||
            sv.Format!=DXGI_FORMAT_R24_UNORM_X8_TYPELESS||uv.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||
            uv.Texture2D.MipSlice||uv.Format!=DXGI_FORMAT_R8_UNORM)return reject();
        Ptr<ID3D11Resource> input,target;depth->GetResource(&input);output->GetResource(&target);
        if(input==target||input.Get()==main||target.Get()==main)return reject();
        for(auto r:{input.Get(),target.Get()}){D3D11_TEXTURE2D_DESC d{};
            if(!afw_deferred::TextureDesc(r,d)||d.Width!=mainDesc.Width||d.Height!=mainDesc.Height)return reject();}
        ++counts.qualified;if(sourceEye)++counts.right;else ++counts.left;
        if(candidate&&sourceEye!=selectedEye){++counts.skipped;return true;}
        return false;
    }
};
}
