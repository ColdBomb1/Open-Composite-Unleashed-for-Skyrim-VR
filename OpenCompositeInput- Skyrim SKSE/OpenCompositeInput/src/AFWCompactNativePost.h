#pragma once
#include "AFWCompactConstantDomain.h"
#include "AFWCompactWorkDomain.h"
#include "AFWShaderDeclarations.h"
#include <d3d11_1.h>

// Input-owned adapter for qualified native image-space compute programs. The
// original bytecode runs unchanged. Prepare before allocating a compact epoch;
// Begin leases an owned CB for one original dispatch and End restores its exact
// prior buffer/range. The engine's reused upload buffer is never rewritten.
//
// This is deliberately not a public-hook installer or a whole-graph readiness
// grant. The allocation/camera/provider owner must register all images and
// supply fresh CPU bytes for the bound CB. Unknown/GPU-written data cannot be
// used; failure cannot authorize packed native work on compact allocations.
namespace afw_compact_native_post {
using afw_compact_shader::Ptr;
using afw_compact_shader::Digest;
using afw_compact_constants::Domains;
enum class Pass { GaussianH,GaussianV,CopyRegion,NativeBilateralH,NativeBilateralV,TiledBilateralH,TiledBilateralV };
struct Contract {Digest nativeCode{};Pass pass{};};
struct Upload {
    ID3D11Buffer* buffer=nullptr;
    uint32_t firstConstant=0,constantCount=0;
    std::span<const uint8_t> bytes{}; // whole current buffer, not an assumed layout
};
class Program {
    Ptr<ID3D11ComputeShader> native_;
    Ptr<ID3D11Buffer> owned_;
    afw_compact_work::Kernel kernel_;
    afw_compact_constants::Recipe dimensions_;
    std::vector<uint8_t> rewritten_;
    uint32_t slot_=0;
    bool depth_=false,valid_=false,active_=false;
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11DeviceContext1> context1_;
    Ptr<ID3D11Buffer> previous_;
    UINT first_=0,count_=0;
    static bool SameSize(const afw_compact_work::Extent& a,const afw_compact_work::Extent& b){
        return a.width==b.width&&a.height==b.height&&a.storage==afw_compact_work::Storage::CompactScene&&
            b.storage==afw_compact_work::Storage::CompactScene&&a.generation==b.generation;
    }
public:
    Program()=default;Program(const Program&)=delete;Program& operator=(const Program&)=delete;
    bool Prepare(ID3D11Device* device,ID3D11ComputeShader* native,std::span<const uint8_t> bytecode,
                 const Contract& contract,uint32_t nativeBufferBytes){
        if(valid_||active_||!device||!native||nativeBufferBytes>65536||nativeBufferBytes%16||
           unsigned(contract.pass)>unsigned(Pass::TiledBilateralV))return false;
        Digest code{};if(!afw_compact_shader::Hash(bytecode,code)||code!=contract.nativeCode)return false;
        Ptr<ID3D11Device> owner;native->GetDevice(&owner);if(owner.Get()!=device)return false;
        using namespace afw_compact_constants;
        const bool tiled=contract.pass==Pass::TiledBilateralH||contract.pass==Pass::TiledBilateralV;
        const bool copy=contract.pass==Pass::CopyRegion;
        const bool depth=tiled||contract.pass==Pass::NativeBilateralH||contract.pass==Pass::NativeBilateralV;
        const bool horizontal=contract.pass==Pass::GaussianH||contract.pass==Pass::NativeBilateralH||contract.pass==Pass::TiledBilateralH;
        const uint32_t logical=tiled?16:32, slot=tiled?1:0;
        if(nativeBufferBytes<logical)return false;
        const std::vector<Field> fields=tiled?std::vector<Field>{
            {0,Encoding::Int32,Quantity::OutputWidth},{4,Encoding::Int32,Quantity::OutputHeight},
            {8,Encoding::Int32,Quantity::OutputWidthMinusOne},{12,Encoding::Int32,Quantity::OutputHeightMinusOne}}:
            copy?std::vector<Field>{
            {0,Encoding::UInt32,Quantity::SourceOriginX},{4,Encoding::UInt32,Quantity::SourceOriginY},
            {8,Encoding::UInt32,Quantity::OutputWidth},{12,Encoding::UInt32,Quantity::OutputHeight},
            {16,Encoding::UInt32,Quantity::DestinationOriginX},{20,Encoding::UInt32,Quantity::DestinationOriginY}}:
            std::vector<Field>{
            {0,Encoding::Float32,Quantity::InputInverseWidth},{4,Encoding::Float32,Quantity::InputInverseHeight},
            {16,Encoding::Float32,Quantity::InputMaximumU},{20,Encoding::Float32,Quantity::InputMaximumV}};
        const afw_compact_work::OutputFootprint footprint=copy?afw_compact_work::OutputFootprint{8,8}:
            horizontal?afw_compact_work::OutputFootprint{tiled?232u:960u,1}:
                       afw_compact_work::OutputFootprint{1,tiled?232u:540u};
        const auto declarations=afw_shader_declarations::Prepare(bytecode);
        const std::array<uint32_t,3> threads=copy?std::array<uint32_t,3>{8,8,1}:
            horizontal?std::array<uint32_t,3>{tiled?256u:depth?990u:978u,1,1}:
                       std::array<uint32_t,3>{1,tiled?256u:depth?570u:558u,1};
        std::set<std::pair<unsigned,unsigned>> expected{{0,slot},{1,0},{2,0}};
        if(depth)expected.insert({1,1});
        if(!tiled&&!copy){expected.insert({3,0});if(depth)expected.insert({3,1});}
        std::set<std::pair<unsigned,unsigned>> actual;
        for(const auto& b:declarations.bindings){
            actual.insert({unsigned(b.kind),b.slot});
            if(b.kind==afw_shader_declarations::Kind::ConstantBuffer&&b.constantVectors*16!=logical)return false;
        }
        if(!declarations.valid||declarations.threads!=threads||actual!=expected)return false;
        const auto kernel=afw_compact_work::Kernel::PrepareExact(bytecode,footprint);
        const auto recipe=Recipe::Prepare(code,logical,fields);
        if(!kernel.Valid()||!recipe.Valid())return false;
        D3D11_BUFFER_DESC desc{};desc.ByteWidth=nativeBufferBytes;desc.Usage=D3D11_USAGE_DYNAMIC;
        desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        Ptr<ID3D11Buffer> owned;if(FAILED(device->CreateBuffer(&desc,nullptr,&owned)))return false;
        native_=native;owned_=owned;kernel_=kernel;dimensions_=recipe;slot_=slot;depth_=depth;
        rewritten_.resize(nativeBufferBytes);valid_=true;return true;
    }
    bool Valid()const{return valid_;}
    uint32_t ConstantSlot()const{return slot_;}
    const afw_compact_work::Kernel& Kernel()const{return kernel_;}
    bool Begin(ID3D11DeviceContext* context,const afw_compact_work::Frame& frame,
               const Domains& nativeDomain,const Upload& upload,afw_compact_work::Dispatch& plan){
        plan={};if(!valid_||active_||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!frame.Valid()||
           !upload.buffer||upload.bytes.size()!=rewritten_.size()||
           nativeDomain.input.originX||nativeDomain.input.originY||nativeDomain.output.originX||nativeDomain.output.originY||
           nativeDomain.input.width!=nativeDomain.output.width||nativeDomain.input.height!=nativeDomain.output.height)return false;
        Ptr<ID3D11Device> device;context->GetDevice(&device);Ptr<ID3D11Device> owner;owned_->GetDevice(&owner);
        if(device.Get()!=owner.Get())return false;
        Ptr<ID3D11ComputeShader> bound;UINT classes=0;context->CSGetShader(&bound,nullptr,&classes);
        if(bound.Get()!=native_.Get()||classes)return false;
        D3D11_BUFFER_DESC desc{};upload.buffer->GetDesc(&desc);
        if(desc.ByteWidth!=upload.bytes.size()||!(desc.BindFlags&D3D11_BIND_CONSTANT_BUFFER))return false;
        Ptr<ID3D11DeviceContext1> c1;context->QueryInterface(IID_PPV_ARGS(&c1));
        Ptr<ID3D11Buffer> old;UINT first=0,count=4096;
        if(c1)c1->CSGetConstantBuffers1(slot_,1,&old,&first,&count);else context->CSGetConstantBuffers(slot_,1,&old);
        if(old.Get()!=upload.buffer||first!=upload.firstConstant||count!=upload.constantCount)return false;
        Ptr<ID3D11ShaderResourceView> source,depth;Ptr<ID3D11UnorderedAccessView> output;
        context->CSGetShaderResources(0,1,&source);context->CSGetUnorderedAccessViews(0,1,&output);
        afw_compact_work::Extent input{},out{},z{};
        if(!afw_compact_work::Query(source.Get(),frame.generation,input)||
           !afw_compact_work::Query(output.Get(),frame.generation,out)||!SameSize(input,out))return false;
        if(depth_){context->CSGetShaderResources(1,1,&depth);
            if(!afw_compact_work::Query(depth.Get(),frame.generation,z)||!SameSize(input,z))return false;}
        const Domains compact{{input.width,input.height},{out.width,out.height}};
        const auto dispatch=afw_compact_work::PlanDispatch(frame,output.Get(),kernel_);
        if(!dispatch.valid||!dimensions_.RewriteUpload(kernel_.CodeIdentity(),nativeDomain,compact,
            first,count,upload.bytes,rewritten_))return false;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(context->Map(owned_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))return false;
        memcpy(mapped.pData,rewritten_.data(),rewritten_.size());context->Unmap(owned_.Get(),0);
        // Everything has been qualified before changing a pipeline binding.
        context_=context;context1_=c1;previous_=old;first_=first;count_=count;active_=true;
        auto raw=owned_.Get();if(context1_&&(first_||count_!=4096))context1_->CSSetConstantBuffers1(slot_,1,&raw,&first_,&count_);
        else context_->CSSetConstantBuffers(slot_,1,&raw);
        plan=dispatch;return true;
    }
    void End(){
        if(active_){auto raw=previous_.Get();
            if(context1_&&(first_||count_!=4096))context1_->CSSetConstantBuffers1(slot_,1,&raw,&first_,&count_);
            else context_->CSSetConstantBuffers(slot_,1,&raw);
            active_=false;context_.Reset();context1_.Reset();previous_.Reset();}
    }
    ~Program(){End();}
};
}
