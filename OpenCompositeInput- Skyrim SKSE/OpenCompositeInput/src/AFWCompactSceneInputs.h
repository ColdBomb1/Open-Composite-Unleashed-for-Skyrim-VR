#pragma once
#include "AFWCompactRasterPass.h"
#include "AFWNativeMirror.h"
#include "AFWCompactSceneComparison.h"
#include "AFWNativeTargetWitness.h"
#include "AFWCompactHDR.h"
#include <functional>
#include <memory>

// Joins the production camera/IA, dimensions, target and binding adapters on
// real scene draws. A bounded trial seeds each isolated draw from native eye
// inputs; it is NOT a connected frame, temporal history, or timing benchmark.
// Nothing produced here can be submitted or written into a native resource.
namespace afw_compact_trial {
using JSON=nlohmann::json;
using afw_compact_shader::Ptr;
using Bytes=afw_compact_shader::Bytes;
using Digest=afw_compact_shader::Digest;
using UploadReader=std::function<const Bytes*(ID3D11Buffer*)>;
// Retained images span the entire frame, not one eight-attachment draw.
inline constexpr size_t MaxRetainedColorTargets=16;
// Stripped shaders can expose executable declarations without reflection.
// The capture deliberately leaves their exact D3D input type null; use the
// declared binding class without inventing a texture/structured-buffer type.
inline bool ShaderResourceBinding(const JSON& binding){
    const auto type=binding.value("type",JSON());
    return type==1||type==2||type==5||type==7||
        (type.is_null()&&binding.value("source","")=="executable_declaration"&&
         binding.value("bindingClass","")=="shader_resource");
}
inline bool UnorderedAccessBinding(const JSON& binding){
    const auto type=binding.value("type",JSON());
    return type==4||type==6||type==8||type==9||type==10||type==11||
        (type.is_null()&&binding.value("source","")=="executable_declaration"&&
         binding.value("bindingClass","")=="unordered_access");
}
inline Digest Parse(const std::string& s){
    if(s.size()!=64||s.find_first_not_of("0123456789abcdef")!=std::string::npos)throw std::runtime_error("trial_digest");
    Digest d{};for(size_t i=0;i<32;++i)d[i]=uint8_t(std::stoul(s.substr(i*2,2),nullptr,16));return d;
}
inline Bytes Binary(const JSON& asset){
    std::ifstream f(afw_compact_shader::LongPath(asset.at("path").get<std::string>()),std::ios::binary|std::ios::ate);
    if(!f||f.tellg()<4||f.tellg()>std::streamoff(afw_compact_shader::MaximumCodeBytes))throw std::runtime_error("trial_asset_size");
    Bytes bytes(size_t(f.tellg()));f.seekg(0);f.read(reinterpret_cast<char*>(bytes.data()),bytes.size());Digest hash{};
    if(!f||!afw_compact_shader::Hash(bytes,hash)||hash!=Parse(asset.at("sha256")))throw std::runtime_error("trial_asset_hash");return bytes;
}
struct Program {Bytes original;std::array<afw_compact_shader::Code,2> cameras;bool probeRasterPhase=false;
    bool nativeBurleyCoordinates=false;
    bool nativeRasterCoordinates=false;
    // Source-reviewed full-image kernels only. Not inferred from dimensions.
    std::string connectedCompute;
    // Source-reviewed image-space PS paired with the unchanged passthrough VS.
    std::string connectedRaster;
    // Explicit offline-qualified material experiment; never used by the
    // connected stream or accepted as an ordinary ABI-compatible camera.
    std::array<Bytes,2> nativeStores;
    // Compact water math with SV_Position recentered from native raster addresses.
    std::array<Bytes,2> nativeRasterPixels;
    // Optional offline source-derived PS retaining discard/SV_Depth only.
    // Its native-coordinate depth owner validates the reduced input ABI.
    Bytes depthOnly;
    // Same discard/depth calculation as each qualified compact camera PS,
    // without its color outputs. Used only for the remaining geometry DSV.
    std::array<Bytes,2> residualDepthCameras;
};
struct Rules {
    std::map<std::pair<unsigned,UINT>,DXGI_FORMAT> keys;
    UINT width=0,height=0;
    afw_compact_work::Eyes eyes;
    bool followRealEyeHistory=false;
    bool hdrReduction=false,bloomFilters=false,reflections=false,waterInputs=false,waterMaterials=false;
    // Only an explicitly reviewed native key, exact format and root geometry
    // admit an allocation. An identically sized provider texture is not a key.
    bool Resolve(std::span<const afw_native_targets::Slot> slots,ID3D11Texture2D* t,
                 afw_compact_resources::Allocation& a,bool reductionPass=false)const{
        if(!t)return false;D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        if(!width||(width&1)||d.MipLevels!=1||d.ArraySize!=1||
           d.SampleDesc.Count!=1||d.SampleDesc.Quality||d.Usage!=D3D11_USAGE_DEFAULT||d.CPUAccessFlags||d.MiscFlags)return false;
        for(const auto& s:slots)if(s.texture.Get()==t){
            auto key=std::pair(unsigned(s.kind),s.id);auto found=keys.find(key);
            if(found!=keys.end()&&found->second==d.Format){
                UINT expectedWidth=width,expectedHeight=height;
                const bool hdr=hdrReduction&&reductionPass&&key.first==0&&((key.second>=26&&key.second<=31)||key.second==33);
                if(hdr&&!HDRSize(width,height,key.second,expectedWidth,expectedHeight))return false;
                const bool bloom=bloomFilters&&reductionPass&&key.first==0&&(key.second==22||key.second==24);
                if(bloom&&!BloomSize(width,height,key.second,expectedWidth,expectedHeight))return false;
                const bool reflection=reflections&&reductionPass&&key.first==0&&
                    (key.second==6||key.second==109||key.second==110||key.second==111);
                if(reflection){
                    expectedWidth=width/2;expectedHeight=height/2;
                    if(d.Format!=(key.second==6?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_R16G16B16A16_FLOAT))return false;
                }
                if(d.Width!=expectedWidth||d.Height!=expectedHeight||
                    ((hdr||bloom)&&d.Format!=DXGI_FORMAT_R11G11B10_FLOAT))return false;
                a.native=t;a.rule.key={afw_compact_targets::Kind(key.first),key.second};
                a.rule.storage=afw_compact_work::Storage::CompactScene;a.rule.native=a.rule.compact=d;
                a.rule.compact.Width=(expectedWidth+1)/2;return afw_compact_targets::Valid(a.rule);
            }
        }return false;
    }
};
inline Ptr<ID3D11Texture2D> Texture(ID3D11View* v){Ptr<ID3D11Resource> r;Ptr<ID3D11Texture2D> t;if(v){v->GetResource(&r);r.As(&t);}return t;}
inline bool ShadowInput(const Program& pixel,UINT slot,ID3D11ShaderResourceView* view,const Rules& rules,
                        afw_compact_resources::Allocation& a){
    // A READ-only input contract, not ownership of the shadow producer. The
    // source-verified consumer uses pixel-position Load(t45), so this isolated
    // draw needs the selected native eye's existing mask. No private CS ABI.
    if(slot!=45||!view)return false;Ptr<ID3D11ShaderReflection> reflection;
    if(!afw_compact_shader::Reflection(pixel.original,afw_compact_shader::Stage::Pixel,reflection))return false;
    D3D11_SHADER_INPUT_BIND_DESC binding{};
    if(FAILED(reflection->GetResourceBindingDescByName("ScreenSpaceShadows::ScreenSpaceShadowsTexture",&binding))||
       binding.Type!=D3D_SIT_TEXTURE||binding.BindPoint!=45||binding.BindCount!=1||binding.Dimension!=D3D_SRV_DIMENSION_TEXTURE2D)return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC v{};view->GetDesc(&v);auto t=Texture(view);if(!t)return false;
    D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
    if(v.Format!=DXGI_FORMAT_R8_UNORM||v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||v.Texture2D.MostDetailedMip||v.Texture2D.MipLevels!=1||
       d.Width!=rules.width||d.Height!=rules.height||d.MipLevels!=1||d.ArraySize!=1||d.Format!=DXGI_FORMAT_R8_UNORM||
       d.SampleDesc.Count!=1||d.SampleDesc.Quality||d.MiscFlags||d.CPUAccessFlags||d.Usage!=D3D11_USAGE_DEFAULT)return false;
    a.native=t.Get();a.rule.key={afw_compact_targets::Kind::Provider,45};a.rule.storage=afw_compact_work::Storage::CompactScene;
    a.rule.native=a.rule.compact=d;a.rule.compact.Width=rules.width/2;return afw_compact_targets::Valid(a.rule);
}
inline bool Crop(ID3D11DeviceContext* c,ID3D11Texture2D* native,ID3D11Texture2D* compact,unsigned eye,bool hdrOddWidth=false){
    if(!c||!native||!compact||eye>1)return false;D3D11_TEXTURE2D_DESC a{},b{};native->GetDesc(&a);compact->GetDesc(&b);
    const bool reviewedOddFormat=a.Format==DXGI_FORMAT_R11G11B10_FLOAT||a.Format==DXGI_FORMAT_R8G8B8A8_UNORM||a.Format==DXGI_FORMAT_R16G16B16A16_FLOAT;
    if((a.Width!=b.Width*2&&!(hdrOddWidth&&a.Width+1==b.Width*2&&reviewedOddFormat))||a.Height!=b.Height||a.Format!=b.Format||a.MipLevels!=1||b.MipLevels!=1||a.ArraySize!=1||b.ArraySize!=1||
       a.SampleDesc.Count!=1||b.SampleDesc.Count!=1)return false;
    const UINT origin=eye*(a.Width/2);
    D3D11_BOX box{origin,0,0,origin+b.Width,b.Height,1};
    // D3D11 forbids partial copies involving a DEPTH_STENCIL allocation.
    // Preserve depth AND stencil bits through unbound typeless intermediates.
    // This bridge is solely for the trial's native-eye oracle/seeding, never a
    // recurring copy in the eventual compact-only rendering pipeline.
    if((a.BindFlags|b.BindFlags)&D3D11_BIND_DEPTH_STENCIL){
        Ptr<ID3D11Device> device;c->GetDevice(&device);Ptr<ID3D11Texture2D> full,part;
        a.BindFlags=a.MiscFlags=a.CPUAccessFlags=0;a.Usage=D3D11_USAGE_DEFAULT;
        b.BindFlags=b.MiscFlags=b.CPUAccessFlags=0;b.Usage=D3D11_USAGE_DEFAULT;
        if(FAILED(device->CreateTexture2D(&a,nullptr,&full))||FAILED(device->CreateTexture2D(&b,nullptr,&part)))return false;
        c->CopyResource(full.Get(),native);c->CopySubresourceRegion(part.Get(),0,0,0,0,full.Get(),0,&box);
        c->CopyResource(compact,part.Get());
    }else c->CopySubresourceRegion(compact,0,0,0,0,native,0,&box);
    return true;
}
inline Ptr<ID3D11Texture2D> Scratch(ID3D11Device* d,ID3D11Texture2D* t){
    D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);desc.BindFlags=desc.MiscFlags=desc.CPUAccessFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
    Ptr<ID3D11Texture2D> out;if(FAILED(d->CreateTexture2D(&desc,nullptr,&out)))return {};return out;
}

}
