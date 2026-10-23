#pragma once
#include "AFWCompactWorkDomain.h"
#include "vendor/AFWBendDispatch.h"
#include <cstring>

// Adapter for the source-verified Bend raymarch contract. The provider's
// pixel-space light belongs to its per-eye viewport, not the packed texture.
// Rebuild the wave tiling when that viewport differs from the compact image;
// dividing Dispatch.x or carrying old WaveOffset values is not equivalent.
namespace afw_compact_shadow {
using Constants=std::array<uint8_t,128>;
struct Viewport {uint32_t width=0,height=0;};
struct Command {Constants constants{};std::array<uint32_t,3> groups{};};
struct Plan {std::array<Command,8> commands{};uint32_t count=0;bool valid=false;};
template<class T>inline T Read(const Constants& bytes,size_t at){T value{};memcpy(&value,bytes.data()+at,sizeof(value));return value;}
template<class T>inline void Write(Constants& bytes,size_t at,const T& value){memcpy(bytes.data()+at,&value,sizeof(value));}
inline bool Valid(Viewport v){return v.width&&v.height&&v.width<=16384&&v.height<=16384;}
inline bool Near(float a,float b){return std::isfinite(a)&&std::abs(a-b)<=std::max(1e-7f,std::abs(b)*1e-5f);}
inline uint32_t Samples(const Constants& cb,Viewport v){
    const auto count=Read<uint32_t>(cb,112);const float base=Read<float>(cb,116);
    if(!count||count>4096||!std::isfinite(base)||base<1||base>4096||!Valid(v))return 0;
    const float result=std::round(count*base*std::sqrt((float(v.width)*v.height)/4500000.f));
    return result<=4096?std::max(1u,uint32_t(result)):0;
}
inline afw_bend::DispatchList NativeList(const Constants& cb,Viewport viewport){
    return afw_bend::FromPixelLight(Read<std::array<float,4>>(cb,0),{int(viewport.width),int(viewport.height)});
}
inline bool MatchesNativeCommand(const Constants& cb,Viewport viewport,const std::array<uint32_t,3>& groups){
    // A foveated provider may submit a smaller CPU rectangle. Until its bounds
    // producer is qualified, it cannot pass as a full-viewport native batch.
    if(!Valid(viewport)||Read<float>(cb,76)!=0)return false;
    auto list=NativeList(cb,viewport);const auto offset=Read<std::array<int,2>>(cb,16);
    for(int i=0;i<list.DispatchCount;++i){const auto& d=list.Dispatch[i];
        if(offset[0]==d.WaveOffset_Shader[0]&&offset[1]==d.WaveOffset_Shader[1]&&
           groups[0]==d.WaveCount[0]&&groups[1]==d.WaveCount[1]&&groups[2]==d.WaveCount[2])return true;
    }return false;
}
inline Plan Rebuild(const Constants& native,Viewport producer,Viewport render,
                    const afw_compact_work::Extent& image,uint32_t compiledSamples){
    Plan result{};
    if(!Valid(producer)||!Valid(render)||image.storage!=afw_compact_work::Storage::CompactScene||
       !image.generation||render.width>image.width||render.height>image.height||!compiledSamples)return result;
    if(!Near(Read<float>(native,32),1.f/producer.width)||!Near(Read<float>(native,36),1.f/producer.height)||
       Read<float>(native,24)!=1.f||Read<float>(native,28)!=0.f)return result;
    // Sample density is based on the true per-eye area, including dynamic
    // resolution. Never inherit the smaller count from a double-halved width.
    const auto samples=Samples(native,render);if(!samples||samples>compiledSamples)return result;
    auto light=Read<std::array<float,4>>(native,0);
    light[0]*=float(render.width)/producer.width;light[1]*=float(render.height)/producer.height;
    if(light[3]!=1.f&&light[3]!=-1.f)return result;
    const auto list=afw_bend::FromPixelLight(light,{int(render.width),int(render.height)});
    if(!list.DispatchCount||list.DispatchCount>8)return result;
    for(int i=0;i<list.DispatchCount;++i){auto& c=result.commands[i];const auto& d=list.Dispatch[i];
        for(int j=0;j<3;++j){if(d.WaveCount[j]<1||d.WaveCount[j]>65535)return {};c.groups[j]=d.WaveCount[j];}
        c.constants=native;Write(c.constants,0,light);
        Write(c.constants,16,std::array<int,2>{d.WaveOffset_Shader[0],d.WaveOffset_Shader[1]});
        Write(c.constants,32,std::array<float,2>{1.f/render.width,1.f/render.height});
        Write(c.constants,40,std::array<float,2>{float(render.width)/image.width,float(render.height)/image.height});
        Write(c.constants,48,samples);Write(c.constants,52,samples/64+2);
    }
    result.count=list.DispatchCount;result.valid=true;return result;
}
// A prepared pair keeps the physical camera choice distinct from RIGHT's
// packed-image offset. Callers use this before emitting a provider batch.
inline bool Selected(const afw_compact_work::Frame& frame,uint32_t providerEye){
    return frame.Valid()&&providerEye<2&&frame.physicalEye==providerEye;
}
}
