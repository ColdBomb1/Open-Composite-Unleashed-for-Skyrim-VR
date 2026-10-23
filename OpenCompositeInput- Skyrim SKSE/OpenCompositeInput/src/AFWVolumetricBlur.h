#pragma once
#include "AFWDeferredEye.h"
#include "AFWVolumetricBlurBytecode.h"
#include <span>
namespace afw_blur {
using afw_deferred::Ptr;
inline constexpr GUID Replacement={0x71596757,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x57}};
inline constexpr GUID Axis={0x71596758,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x58}};
inline uint32_t BoundAxis(ID3D11DeviceContext* c){
    Ptr<ID3D11ComputeShader> shader;if(!c)return 2;c->CSGetShader(&shader,nullptr,nullptr);
    uint32_t axis=2;UINT bytes=4;
    return shader&&SUCCEEDED(shader->GetPrivateData(Axis,&bytes,&axis))&&bytes==4&&axis<2?axis:2;
}
inline uint32_t Identify(const void* code,size_t size){
    if(!code)return 2;
    if(size==sizeof(bytecode::NativeH)&&!memcmp(code,bytecode::NativeH,size))return 0;
    if(size==sizeof(bytecode::NativeV)&&!memcmp(code,bytecode::NativeV,size))return 1;
    return 2;
}
// Exact byte-for-byte qualification of the installed kernels. Other versions,
// group layouts, constants and shader permutations continue through native.
template<class Create,class Catalog> bool Tag(ID3D11Device* d,ID3D11ComputeShader* shader,const void* p,size_t n,Create create,Catalog catalog){
    const auto axis=Identify(p,n);if(!d||!shader||axis>1)return false;
    // Horizontal tiling was not consistently faster in offline measurements.
    // Observe its unchanged native dispatch as the pair's control.
    if(axis==0)return SUCCEEDED(shader->SetPrivateData(Axis,4,&axis));
    const std::span<const uint8_t> code=axis?std::span<const uint8_t>(bytecode::TiledV):std::span<const uint8_t>(bytecode::TiledH);
    Ptr<ID3D11ComputeShader> replacement;
    if(FAILED(create(d,code.data(),code.size(),nullptr,&replacement))||
       FAILED(shader->SetPrivateDataInterface(Replacement,replacement.Get()))||FAILED(shader->SetPrivateData(Axis,4,&axis)))return false;
    try{catalog(replacement.Get(),code.data(),code.size(),axis);}catch(...){/* Catalog failure is diagnostic only. */}return true;
}
class Router {
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11ComputeShader> previous_;
    bool open_=false;
public:
    enum Reject : uint32_t { None,Dispatch,MissingOutput,OutputView,OutputDomain,NativeGroups,MissingInput,InputView,InputDomain,MissingConstants,ConstantSize,MissingReplacement };
    struct Counts {
        uint64_t seen=0,qualified=0,replaced=0,rejected=0,pixels=0,nativeGroups=0,issuedGroups=0;
        UINT width=0,height=0,mainWidth=0,mainHeight=0,cbBytes=0,x=0,y=0,z=0;Reject reason=None;
    };
    std::array<Counts,2> counts{};
    void ResetCounts(){counts={};}
    bool Open()const{return open_;}
    bool Begin(ID3D11DeviceContext* c,UINT& x,UINT& y,UINT z,bool candidate,ID3D11Resource* main){
        if(!c||open_||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||(context_&&context_.Get()!=c))return false;
        Ptr<ID3D11ComputeShader> shader;UINT classes=0;c->CSGetShader(&shader,nullptr,&classes);
        uint32_t axis=2;UINT bytes=4;if(!shader||FAILED(shader->GetPrivateData(Axis,&bytes,&axis))||bytes!=4||axis>1)return false;
        auto& count=counts[axis];++count.seen;count.x=x;count.y=y;count.z=z;
        const auto reject=[&](Reject reason){++count.rejected;count.reason=reason;return false;};
        candidate=candidate&&axis==1;
        if(classes||z!=1||!x||!y||!main)return reject(Dispatch);
        Ptr<ID3D11UnorderedAccessView> uav;c->CSGetUnorderedAccessViews(0,1,&uav);if(!uav)return reject(MissingOutput);
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};uav->GetDesc(&uv);
        if(uv.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||uv.Texture2D.MipSlice||
            (uv.Format!=DXGI_FORMAT_R16_FLOAT&&uv.Format!=DXGI_FORMAT_R32_FLOAT))return reject(OutputView);
        Ptr<ID3D11Resource> target;uav->GetResource(&target);D3D11_TEXTURE2D_DESC td{},md{};
        if(!afw_deferred::TextureDesc(target.Get(),td)||!afw_deferred::TextureDesc(main,md))return reject(OutputDomain);
        count.width=td.Width;count.height=td.Height;count.mainWidth=md.Width;count.mainHeight=md.Height;
        if(td.Width!=md.Width||td.Height!=md.Height||td.SampleDesc.Count!=1||td.ArraySize!=1||!td.Width||!td.Height)return reject(OutputDomain);
        if(x!=(axis?td.Width:(td.Width+231)/232)||y!=(axis?(td.Height+231)/232:td.Height))return reject(NativeGroups);
        for(UINT slot=0;slot<2;++slot){
            Ptr<ID3D11ShaderResourceView> srv;c->CSGetShaderResources(slot,1,&srv);if(!srv)return reject(MissingInput);
            D3D11_SHADER_RESOURCE_VIEW_DESC sv{};srv->GetDesc(&sv);
            if(sv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||sv.Texture2D.MostDetailedMip)return reject(InputView);
            Ptr<ID3D11Resource> resource;srv->GetResource(&resource);D3D11_TEXTURE2D_DESC input{};
            if(resource==target||!afw_deferred::TextureDesc(resource.Get(),input)||input.Width!=td.Width||input.Height!=td.Height||input.ArraySize!=1||input.SampleDesc.Count!=1)return reject(InputDomain);
        }
        Ptr<ID3D11Buffer> cb;c->CSGetConstantBuffers(1,1,&cb);if(!cb)return reject(MissingConstants);
        D3D11_BUFFER_DESC bd{};cb->GetDesc(&bd);count.cbBytes=bd.ByteWidth;
        // Exact native DXBC reads the first 16 bytes. RC59 allocates 64 bytes
        // for VLData; allocation padding is not part of the shader contract.
        // Preserve the original binding and bytes, including all padding.
        if(bd.ByteWidth<16)return reject(ConstantSize);
        ++count.qualified;count.width=td.Width;count.height=td.Height;count.pixels+=uint64_t(td.Width)*td.Height;count.nativeGroups+=uint64_t(x)*y;
        if(candidate){
            Ptr<ID3D11ComputeShader> replacement;bytes=sizeof(ID3D11ComputeShader*);
            if(FAILED(shader->GetPrivateData(Replacement,&bytes,replacement.GetAddressOf()))||!replacement)return reject(MissingReplacement);
            context_=c;previous_=shader;open_=true;c->CSSetShader(replacement.Get(),nullptr,0);
            x=(td.Width+15)/16;y=(td.Height+15)/16;++count.replaced;
        }
        count.issuedGroups+=uint64_t(x)*y;return candidate;
    }
    void End(){if(!open_)return;context_->CSSetShader(previous_.Get(),nullptr,0);previous_.Reset();open_=false;}
};
// The world hook selects the experiment; image-space work can follow its
// return. Own that decision only inside the enclosing native player view.
// A new player entry clears it BEFORE any early passes, even if the backend
// still reports the previous compositor sequence until WaitGetPoses.
class FrameRouter {
    ID3D11DeviceContext* context_=nullptr;
    bool active_=false,bound_=false,enabled_=false,candidate_=false;
    uint32_t sequence_=0,eye_=0;
public:
    Router router;
    struct Observations {uint64_t observed=0,world=0,afterWorld=0,beforeWorld=0,identityRejected=0;};
    std::array<Observations,2> observations{};
    std::array<uint64_t,2> outsidePlayer{};
    void BeginPlayer(){router.End();router.ResetCounts();observations={};active_=true;bound_=false;context_=nullptr;}
    bool BindWorld(ID3D11DeviceContext* c,uint32_t sequence,uint32_t eye,bool candidate,bool enabled){
        if(!active_||bound_||!c||eye>1){bound_=false;return false;}
        context_=c;sequence_=sequence;eye_=eye;candidate_=candidate;enabled_=enabled&&candidate;bound_=true;return true;
    }
    bool Begin(ID3D11DeviceContext* c,UINT& x,UINT& y,UINT z,ID3D11Resource* main,
        bool valid,uint32_t sequence,uint32_t eye,bool candidate,bool inWorld){
        const auto axis=BoundAxis(c);if(axis>1)return false;
        if(!active_){++outsidePlayer[axis];return false;}
        auto& o=observations[axis];++o.observed;
        if(!bound_){++o.beforeWorld;return false;}
        if(!valid||c!=context_||sequence!=sequence_||eye!=eye_||candidate!=candidate_){++o.identityRejected;return false;}
        if(inWorld)++o.world;else ++o.afterWorld;
        return router.Begin(c,x,y,z,enabled_,main);
    }
    void End(){router.End();}
    void EndPlayer(){router.End();active_=bound_=false;context_=nullptr;}
    bool Bound()const{return active_&&bound_;}
};
}
