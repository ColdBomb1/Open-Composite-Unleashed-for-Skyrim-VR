#pragma once
#include "AFWCompactShaderBank.h"
#include <bit>
#include <cmath>

// An immutable, code-identity-specific dimension recipe. Fields are qualified
// from actual CPU upload/ABI evidence, never found by scanning for numbers
// resembling a screen width. Matrix, material and other bytes are preserved.
// The caller must supply registered source/output view extents from the same
// compact resource epoch. A failure cannot authorize native work on compact
// allocations. This helper does not own whole-pipeline readiness.
namespace afw_compact_constants {
enum class Encoding { UInt32,Int32,Float32 };
enum class Quantity { InputWidth,InputHeight,OutputWidth,OutputHeight,InputInverseWidth,InputInverseHeight,
    OutputWidthMinusOne,OutputHeightMinusOne,SourceOriginX,SourceOriginY,DestinationOriginX,DestinationOriginY,
    InputMaximumU,InputMaximumV };
struct Field {uint32_t offset=0;Encoding encoding{};Quantity quantity{};};
struct Image {uint32_t width=0,height=0;int32_t originX=0,originY=0;};
struct Domains {Image input{},output{};};
class Recipe {
    afw_compact_shader::Digest code_{};uint32_t bytes_=0;std::vector<Field> fields_;
    static bool Valid(const Domains& d){return d.input.width&&d.input.height&&d.output.width&&d.output.height&&
        d.input.width<=16384&&d.input.height<=16384&&d.output.width<=16384&&d.output.height<=16384&&
        d.input.originX>=0&&d.input.originY>=0&&d.output.originX>=0&&d.output.originY>=0&&
        d.input.originX<=16384&&d.input.originY<=16384&&d.output.originX<=16384&&d.output.originY<=16384;}
    static double Value(Quantity q,const Domains& d){
        switch(q){
        case Quantity::InputWidth:return d.input.width;case Quantity::InputHeight:return d.input.height;
        case Quantity::OutputWidth:return d.output.width;case Quantity::OutputHeight:return d.output.height;
        case Quantity::InputInverseWidth:return 1.f/float(d.input.width);case Quantity::InputInverseHeight:return 1.f/float(d.input.height);
        case Quantity::OutputWidthMinusOne:return d.output.width-1;case Quantity::OutputHeightMinusOne:return d.output.height-1;
        case Quantity::SourceOriginX:return d.input.originX;case Quantity::SourceOriginY:return d.input.originY;
        case Quantity::DestinationOriginX:return d.output.originX;case Quantity::DestinationOriginY:return d.output.originY;
        // The native Gaussian/bilateral ABI clamps normalized coordinates to
        // 1 - reciprocal size, rather than the last pixel center. Preserve its
        // arithmetic exactly; an inverse-size-only rewrite leaves a stale edge.
        case Quantity::InputMaximumU:return 1.f-1.f/float(d.input.width);
        case Quantity::InputMaximumV:return 1.f-1.f/float(d.input.height);
        }return NAN;
    }
    static uint32_t Bits(const Field& field,const Domains& d){
        const auto v=Value(field.quantity,d);
        return field.encoding==Encoding::Float32?std::bit_cast<uint32_t>(float(v)):
               field.encoding==Encoding::Int32?std::bit_cast<uint32_t>(int32_t(v)):uint32_t(v);
    }
    bool Matches(const afw_compact_shader::Digest& code,const Domains& native,const Domains& compact,
                 std::span<const uint8_t> original)const{
        if(!Valid()||code!=code_||original.size()!=bytes_||!Valid(native)||!Valid(compact)||
           compact.input.originX||compact.input.originY||compact.output.originX||compact.output.originY)return false;
        for(const auto& field:fields_){uint32_t actual=0;memcpy(&actual,original.data()+field.offset,4);
            if(actual!=Bits(field,native))return false;}
        return true;
    }
    void Apply(const Domains& compact,std::span<uint8_t> output)const{
        for(const auto& field:fields_){const auto bits=Bits(field,compact);memcpy(output.data()+field.offset,&bits,4);}
    }
public:
    static Recipe Prepare(const afw_compact_shader::Digest& nativeCode,uint32_t logicalCBBytes,std::span<const Field> fields){
        Recipe result;
        if(!logicalCBBytes||logicalCBBytes>65536||logicalCBBytes%16||fields.empty()||fields.size()>64||
           std::ranges::all_of(nativeCode,[](uint8_t b){return b==0;}))return result;
        std::set<uint32_t> used;
        for(const auto& f:fields){
            if(f.offset%4||f.offset>logicalCBBytes-4||!used.insert(f.offset).second||
               unsigned(f.encoding)>unsigned(Encoding::Float32)||unsigned(f.quantity)>unsigned(Quantity::InputMaximumV))return {};
            if((f.quantity==Quantity::InputInverseWidth||f.quantity==Quantity::InputInverseHeight||
                f.quantity==Quantity::InputMaximumU||f.quantity==Quantity::InputMaximumV)&&f.encoding!=Encoding::Float32)return {};
        }
        result.code_=nativeCode;result.bytes_=logicalCBBytes;result.fields_.assign(fields.begin(),fields.end());return result;
    }
    bool Valid()const{return bytes_!=0;}
    uint32_t LogicalBytes()const{return bytes_;}
    bool Rewrite(const afw_compact_shader::Digest& boundNativeCode,const Domains& native,const Domains& compact,
                 std::span<const uint8_t> original,std::span<uint8_t> output)const{
        if(output.size()!=bytes_||!Matches(boundNativeCode,native,compact,original))return false;
        // Validate every field before writing anything, including when output
        // aliases the source. A changed provider/code/layout leaves it intact.
        memmove(output.data(),original.data(),bytes_);
        Apply(compact,output);
        return true;
    }
    // A shader may use two vectors in a much larger shared engine CB. Respect
    // the bound D3D11.1 range, patch only that logical prefix, and retain every
    // other byte (including bytes outside the range). No allocation-size guess
    // or native shared-buffer mutation is needed at a compact dispatch.
    bool RewriteUpload(const afw_compact_shader::Digest& code,const Domains& native,const Domains& compact,
                       uint32_t firstConstant,uint32_t constantCount,
                       std::span<const uint8_t> original,std::span<uint8_t> output)const{
        const uint64_t first=uint64_t(firstConstant)*16, boundBytes=uint64_t(constantCount)*16;
        if(!Valid()||original.empty()||original.size()>65536||original.size()%16||output.size()!=original.size()||
           first>original.size()||bytes_>original.size()-first||boundBytes<bytes_||constantCount>4096)return false;
        // Validate all source fields before moving the complete upload. Patching
        // the destination afterwards supports overlapping spans without a heap
        // allocation in the dispatch path.
        if(!Matches(code,native,compact,original.subspan(size_t(first),bytes_)))return false;
        memmove(output.data(),original.data(),original.size());
        Apply(compact,output.subspan(size_t(first),bytes_));return true;
    }
};
}
