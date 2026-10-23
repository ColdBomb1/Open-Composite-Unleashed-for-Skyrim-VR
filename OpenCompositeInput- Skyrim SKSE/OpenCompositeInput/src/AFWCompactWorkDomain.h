#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>
#include <cstdint>
#include <span>
#include "AFWCompactShaderBank.h"

// Output geometry for a compact creation epoch. Physical camera 1 occupies
// image origin zero just like camera 0. Dimensions come from the actual view,
// including native mip rounding, never from half an old viewport/dispatch.
// This component is not yet attached to Skyrim's cached render state.
namespace afw_compact_work {
// Explicit execution ownership. An absent partner eye is never an implicitly
// valid image and must not be inferred from a null view or frame parity.
class Eyes {
    uint32_t mask_=3;
    std::array<unsigned,2> values_{0,1};
    unsigned count_=2;
public:
    constexpr Eyes()=default;
    explicit constexpr Eyes(uint32_t mask):mask_(mask),count_(0){
        if(mask>0&&mask<4)for(unsigned eye=0;eye<2;++eye)if(mask&(1u<<eye))values_[count_++]=eye;
    }
    constexpr bool Valid()const{return count_>0;}
    constexpr uint32_t Mask()const{return mask_;}
    constexpr unsigned Size()const{return count_;}
    constexpr unsigned First()const{return count_?values_[0]:2;}
    constexpr bool Contains(unsigned eye)const{return eye<2&&Valid()&&(mask_&(1u<<eye));}
    constexpr const unsigned* begin()const{return values_.data();}
    constexpr const unsigned* end()const{return values_.data()+count_;}
    template<class Predicate> bool All(Predicate predicate)const{
        if(!Valid())return false;
        for(auto eye:*this)if(!predicate(eye))return false;
        return true;
    }
};
enum class Storage : uint32_t { CompactScene=1, IndependentNative=2 };
inline constexpr GUID ResourceTag={0x1ec12527,0x79b4,0x4a11,{0xa9,0x31,0x65,0x27,0x90,0x71,0xbc,0x20}};
struct Identity {
    uint32_t version=1;
    Storage storage=Storage::CompactScene;
    uint64_t generation=0;
    D3D11_TEXTURE2D_DESC desc{};
};
inline bool Same(const D3D11_TEXTURE2D_DESC& a,const D3D11_TEXTURE2D_DESC& b){
    return a.Width==b.Width&&a.Height==b.Height&&a.MipLevels==b.MipLevels&&a.ArraySize==b.ArraySize&&
        a.Format==b.Format&&a.SampleDesc.Count==b.SampleDesc.Count&&a.SampleDesc.Quality==b.SampleDesc.Quality&&
        a.Usage==b.Usage&&a.BindFlags==b.BindFlags&&a.CPUAccessFlags==b.CPUAccessFlags&&a.MiscFlags==b.MiscFlags;
}
inline bool Tag(ID3D11Texture2D* texture,Storage storage,uint64_t generation){
    if(!texture||!generation||(storage!=Storage::CompactScene&&storage!=Storage::IndependentNative))return false;
    Identity old{};UINT bytes=sizeof(old);
    if(SUCCEEDED(texture->GetPrivateData(ResourceTag,&bytes,&old)))return false; // no retag/recycled pointer guess
    Identity id{};id.storage=storage;id.generation=generation;texture->GetDesc(&id.desc);
    if(!id.desc.Width||!id.desc.Height||!id.desc.MipLevels||
        (storage==Storage::CompactScene&&(id.desc.ArraySize!=1||id.desc.SampleDesc.Count!=1||
         id.desc.Usage!=D3D11_USAGE_DEFAULT||(id.desc.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE))))return false;
    return SUCCEEDED(texture->SetPrivateData(ResourceTag,sizeof(id),&id));
}
struct Extent {
    uint32_t width=0,height=0,mip=0;
    Storage storage=Storage::CompactScene;
    uint64_t generation=0;
};
inline bool Query(ID3D11View* view,uint32_t mip,uint64_t generation,Extent& out){
    out={};if(!view||!generation)return false;
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;view->GetResource(&resource);
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;if(!resource||FAILED(resource.As(&texture)))return false;
    Identity id{};UINT bytes=sizeof(id);D3D11_TEXTURE2D_DESC actual{};texture->GetDesc(&actual);
    if(FAILED(texture->GetPrivateData(ResourceTag,&bytes,&id))||bytes!=sizeof(id)||id.version!=1||
       id.generation!=generation||!Same(id.desc,actual)||mip>=actual.MipLevels||mip>=32||actual.SampleDesc.Count!=1||
       (id.storage!=Storage::CompactScene&&id.storage!=Storage::IndependentNative))return false;
    out={std::max(1u,actual.Width>>mip),std::max(1u,actual.Height>>mip),mip,id.storage,generation};return true;
}
inline bool Query(ID3D11RenderTargetView* view,uint64_t generation,Extent& out){
    out={};
    if(!view)return false;D3D11_RENDER_TARGET_VIEW_DESC vd{};view->GetDesc(&vd);
    if(vd.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D)
        return Query(view,vd.Texture2D.MipSlice,generation,out);
    // Cube/array targets remain native independent images. An array view
    // cannot qualify as the single compact scene even when it has one slice.
    return vd.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2DARRAY&&
        Query(view,vd.Texture2DArray.MipSlice,generation,out)&&out.storage==Storage::IndependentNative;
}
inline bool Query(ID3D11UnorderedAccessView* view,uint64_t generation,Extent& out){
    out={};
    if(!view)return false;D3D11_UNORDERED_ACCESS_VIEW_DESC vd{};view->GetDesc(&vd);
    if(vd.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D)return false;
    return Query(view,vd.Texture2D.MipSlice,generation,out);
}
inline bool Query(ID3D11ShaderResourceView* view,uint64_t generation,Extent& out){
    out={};if(!view)return false;D3D11_SHADER_RESOURCE_VIEW_DESC vd{};view->GetDesc(&vd);
    if(vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||!vd.Texture2D.MipLevels)return false;
    return Query(view,vd.Texture2D.MostDetailedMip,generation,out);
}
inline bool Query(ID3D11DepthStencilView* view,uint64_t generation,Extent& out){
    out={};
    if(!view)return false;D3D11_DEPTH_STENCIL_VIEW_DESC vd{};view->GetDesc(&vd);
    if(vd.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D)
        return Query(view,vd.Texture2D.MipSlice,generation,out);
    return vd.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2DARRAY&&
        Query(view,vd.Texture2DArray.MipSlice,generation,out)&&out.storage==Storage::IndependentNative;
}
struct Frame { uint64_t generation=0;uint32_t sequence=0,physicalEye=2;
    bool Valid()const{return generation&&physicalEye<2&&physicalEye==(sequence&1u);}
};
struct Raster {
    D3D11_VIEWPORT viewport{};D3D11_RECT scissor{};Extent extent{};bool valid=false;
};
inline bool BoundedScissor(const D3D11_RECT& r,UINT width,UINT height,UINT origin=0){
    return int64_t(r.left)>=origin&&r.top>=0&&r.right>=r.left&&r.bottom>=r.top&&
        int64_t(r.right)<=int64_t(origin)+width&&int64_t(r.bottom)<=height;
}
inline Raster PlanRaster(const Frame& frame,std::span<ID3D11RenderTargetView* const> views){
    Raster result{};if(!frame.Valid()||views.empty()||views.size()>D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT)return result;
    for(auto view:views){
        Extent e{};if(!Query(view,frame.generation,e)||e.storage!=Storage::CompactScene)return result;
        if(result.extent.width&&(e.width!=result.extent.width||e.height!=result.extent.height))return result;
        result.extent=e;
    }
    result.viewport={0,0,float(result.extent.width),float(result.extent.height),0,1};
    result.scissor={0,0,LONG(result.extent.width),LONG(result.extent.height)};result.valid=true;return result;
}
class RasterScope {
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    std::array<D3D11_VIEWPORT,D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> viewports_{};
    std::array<D3D11_RECT,D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> scissors_{};
    UINT viewportCount_=0,scissorCount_=0;
public:
    RasterScope()=default;RasterScope(const RasterScope&)=delete;RasterScope& operator=(const RasterScope&)=delete;
    bool Begin(ID3D11DeviceContext* context,const Raster& plan){
        if(context_||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!plan.valid)return false;
        context_=context;viewportCount_=UINT(viewports_.size());scissorCount_=UINT(scissors_.size());
        context_->RSGetViewports(&viewportCount_,viewports_.data());context_->RSGetScissorRects(&scissorCount_,scissors_.data());
        context_->RSSetViewports(1,&plan.viewport);context_->RSSetScissorRects(1,&plan.scissor);return true;
    }
    void End(){if(context_){context_->RSSetViewports(viewportCount_,viewports_.data());
        context_->RSSetScissorRects(scissorCount_,scissors_.data());context_.Reset();}}
    ~RasterScope(){End();}
};
// Explicit shader coverage is required in addition to reflected numthreads.
// For example GI prefilters use 8x8 lanes, each writing a 2x2 block and mips.
struct Coverage {uint32_t pixelsX=1,pixelsY=1;};
// Some tiled kernels spend lanes loading a halo. For example a 978-thread
// group writes 960 pixels. Multiplication of numthreads cannot describe that
// footprint; qualify the exact output span with the code/pass recipe offline.
struct OutputFootprint {uint32_t pixelsX=0,pixelsY=0;};
class Kernel {
    uint32_t blockX_=0,blockY_=0;
    afw_compact_shader::Digest code_{};
public:
    // Prepare with the exact compact DXBC and pass recipe while building the
    // shader bank. Reflection and hashing never belong in a live dispatch.
    static Kernel Prepare(std::span<const uint8_t> bytecode,Coverage coverage={}){
        Kernel result{};
        if(bytecode.empty()||!coverage.pixelsX||!coverage.pixelsY||coverage.pixelsX>16||coverage.pixelsY>16)return result;
        Microsoft::WRL::ComPtr<ID3D11ShaderReflection> r;
        if(FAILED(D3DReflect(bytecode.data(),bytecode.size(),IID_PPV_ARGS(&r))))return result;
        D3D11_SHADER_DESC desc{};UINT tx=0,ty=0,tz=0;
        if(FAILED(r->GetDesc(&desc))||D3D11_SHVER_GET_TYPE(desc.Version)!=D3D11_SHVER_COMPUTE_SHADER||
           !r->GetThreadGroupSize(&tx,&ty,&tz)||!tx||!ty||tz!=1||!afw_compact_shader::Hash(bytecode,result.code_))return result;
        result.blockX_=tx*coverage.pixelsX;result.blockY_=ty*coverage.pixelsY;return result;
    }
    static Kernel PrepareExact(std::span<const uint8_t> bytecode,OutputFootprint footprint){
        if(!footprint.pixelsX||!footprint.pixelsY||footprint.pixelsX>16384||footprint.pixelsY>16384)return {};
        auto result=Prepare(bytecode);if(!result.Valid())return {};
        result.blockX_=footprint.pixelsX;result.blockY_=footprint.pixelsY;return result;
    }
    bool Valid()const{return blockX_&&blockY_;}
    uint32_t BlockX()const{return blockX_;}uint32_t BlockY()const{return blockY_;}
    const afw_compact_shader::Digest& CodeIdentity()const{return code_;}
};
struct Dispatch {uint32_t x=0,y=0,z=0;Extent extent{};bool valid=false;};
inline Dispatch PlanDispatch(const Frame& frame,ID3D11UnorderedAccessView* baseOutput,
                             const Kernel& kernel){
    Dispatch result{};
    if(!frame.Valid()||!kernel.Valid()||!Query(baseOutput,frame.generation,result.extent)||
       result.extent.storage!=Storage::CompactScene)return result;
    const uint64_t blockX=kernel.BlockX(),blockY=kernel.BlockY();
    const uint64_t gx=(result.extent.width+blockX-1)/blockX,gy=(result.extent.height+blockY-1)/blockY;
    if(gx>D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION||gy>D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION)return result;
    result.x=uint32_t(gx);result.y=uint32_t(gy);result.z=1;result.valid=true;return result;
}
}
