#pragma once
#include "AFWFinishedFrameGeometry.h"
#include "AFWFinishedFrameCamera.h"
#include "AFWFinishedFrameOutput.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePlayerMask.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePlayerFrame.h"

namespace afw_compact_trial {
// Source-only player layer. Original geometry is skinned once by the private
// material draw. Two mask slots preserve the immediately preceding real eye.
class FinishedFramePlayer {
    std::array<Bytes,4> codes_;
    Bytes backgroundCode_,edgeComposeCode_,edgeBackgroundCode_,packedComposeCode_;
    std::array<afw_finished_player::Mask,2> masks_;
    afw_finished_player::Player player_;
    std::array<afw_finished_world::Camera,2> cameras_;
    afw_finished_world::Camera previousCamera_;
    std::array<Ptr<ID3D11ShaderResourceView>,2> current_,previous_;
    FinishedFrameOutput::Lease currentLease_,previousLease_;
    std::vector<afw_finished_player::Draw> draws_;
    std::array<float,4> depthRange_{};
    afw_finished_player::DepthRanges currentRanges_{},previousRanges_{};
    bool depthRanges_=false;
    uint64_t mixedRangeFrames_=0;
    bool enabled_=false,prepared_=false,sourceReady_=false,havePrevious_=false;
    UINT width_=0,height_=0,slot_=0,frame_=0,eye_=2;uint64_t generation_=0;
    struct Saved {JSON record;std::array<Ptr<ID3D11Texture2D>,4> planes;};
    std::vector<Saved> saved_;
public:
    void ClearHistory(){previous_={};current_={};previousLease_.reset();currentLease_.reset();havePrevious_=sourceReady_=false;}
    void Enable(std::array<Bytes,4> codes,Bytes background={}){codes_=std::move(codes);backgroundCode_=std::move(background);enabled_=true;}
    void EnableBackground(Bytes background){if(prepared_)throw std::runtime_error("background_already_prepared");backgroundCode_=std::move(background);}
    void EnableEdge(Bytes compose,Bytes background){if(prepared_)throw std::runtime_error("edge_already_prepared");edgeComposeCode_=std::move(compose);edgeBackgroundCode_=std::move(background);}
    void EnablePacked(Bytes compose){if(prepared_)throw std::runtime_error("packed_already_prepared");packedComposeCode_=std::move(compose);}
    void EnableDepthRanges(){if(prepared_)throw std::runtime_error("ranges_already_prepared");depthRanges_=true;}
    bool Enabled()const{return enabled_;}
    uint64_t MixedDepthFrames()const{return mixedRangeFrames_;}
    void Reset(){masks_={};player_={};current_={};previous_={};draws_.clear();saved_.clear();
        currentLease_.reset();previousLease_.reset();
        width_=height_=slot_=0;mixedRangeFrames_=0;prepared_=sourceReady_=havePrevious_=false;}
    bool Prepare(ID3D11DeviceContext* c,UINT w,UINT h){
        if(prepared_&&w==width_&&h==height_)return true;
        Reset();if(!enabled_||!c)return false;Ptr<ID3D11Device> d;c->GetDevice(&d);
        afw_finished_player::Programs p{{codes_[0].data(),codes_[0].size()},{codes_[2].data(),codes_[2].size()},{codes_[3].data(),codes_[3].size()},{backgroundCode_.data(),backgroundCode_.size()}};
        p.edgeCompose={edgeComposeCode_.data(),edgeComposeCode_.size()};p.edgeBackground={edgeBackgroundCode_.data(),edgeBackgroundCode_.size()};
        p.packedCompose={packedComposeCode_.data(),packedComposeCode_.size()};
        p.depthRanges=depthRanges_;
        for(auto& mask:masks_)if(!mask.Prepare(d.Get(),p.vertex,{codes_[1].data(),codes_[1].size()},w,h))return false;
        if(!player_.Prepare(d.Get(),p,w,h,w,h))return false;
        width_=w;height_=h;prepared_=true;return true;
    }
    static afw_finished_world::Camera GeometryCamera(afw_finished_world::Camera camera,const std::array<float,2>& range){
        // Frame cameras bake in the observed viewport range for depth warping.
        // Geometry rasterization applies each draw's viewport range itself.
        // Remove the baked range first, avoiding applying it twice.
        for(auto* m:{&camera.vp,&camera.previousVP})for(UINT col=0;col<4;++col)
            (*m)[col*4+2]=((*m)[col*4+2]-(*m)[col*4+3]*range[0])/(range[1]-range[0]);
        return camera;
    }
    ID3D11ShaderResourceView* Source(const FinishedFrameOutput& output,const FinishedFrameCamera& camera,const FinishedFrameGeometry& geometry){
        sourceReady_=false;auto record=output.Report();frame_=record.at("frame");generation_=record.at("generation");eye_=record.at("eye");
        if(!prepared_||!record.value("ready",false)||!camera.Ready()||eye_>1||record.at("width")!=width_||record.at("height")!=height_)
            throw std::runtime_error("finished_player_source");
        current_={output.View(0,frame_,generation_),output.View(2,frame_,generation_)};
        currentLease_=output.Pin(frame_,generation_);
        if(!current_[0]||!current_[1])throw std::runtime_error("finished_player_source_planes");
        draws_=geometry.Draws(frame_,generation_,eye_);
        const auto range=camera.DepthRange();depthRange_={range[0],range[1],havePrevious_?depthRange_[0]:range[0],havePrevious_?depthRange_[1]:range[1]};
        currentRanges_={};
        if(depthRanges_){
            // Encode the producing draw's depth range in the existing mask.
            // Previous positions sample the previous mask/table, independent
            // of draw order or a viewport change between physical-eye frames.
            if(draws_.size()>currentRanges_.size())throw std::runtime_error("finished_player_range_count");
            for(size_t i=0;i<draws_.size();++i){auto& draw=draws_[i];draw.rangeIndex=UINT(i+1);
                currentRanges_[i]={draw.minDepth,draw.maxDepth,0,0};}
        }else if(!draws_.empty()){
            depthRange_[0]=draws_[0].minDepth;depthRange_[1]=draws_[0].maxDepth;
            for(const auto& draw:draws_)if(draw.minDepth!=depthRange_[0]||draw.maxDepth!=depthRange_[1])throw std::runtime_error("finished_player_mixed_viewport");
        }
        for(UINT eye=0;eye<2;++eye)cameras_[eye]=GeometryCamera(camera.Cameras()[eye],range);
        afw_finished_player::Projection projection;
        for(UINT y=0;y<4;++y)for(UINT x=0;x<4;++x)projection.values[y*4+x]=cameras_[eye_].vp[x*4+y];
        if(!masks_[slot_].Execute(projection,draws_.data(),UINT(draws_.size()),current_[1].Get()))
            throw std::runtime_error(std::string("finished_player_mask:")+masks_[slot_].Failure());
        if(!draws_.empty()&&std::any_of(draws_.begin(),draws_.end(),[&](const auto& draw){
            return draw.minDepth!=draws_[0].minDepth||draw.maxDepth!=draws_[0].maxDepth;}))++mixedRangeFrames_;
        sourceReady_=true;return masks_[slot_].Image()->srv.Get();
    }
    JSON Complete(ID3D11DeviceContext* c,const afw_finished_world::Plane* world,const afw_finished_world::Plane* depth,bool keep,int64_t historyInterval=60000000000ll,float maxJitterPixels=0,const afw_finished_world::EdgeEvidence* edge=nullptr,const afw_finished_player::PackedTarget* packed=nullptr){
        if(!sourceReady_||!world||!depth)throw std::runtime_error("finished_player_world");
        if(keep&&packed)throw std::runtime_error("finished_player_packed_snapshot");
        afw_finished_player::Projection projection;afw_finished_player::ColorParameters params;afw_finished_player::Crop crop;
        if(!afw_finished_player::Build(cameras_[eye_],cameras_[1-eye_],havePrevious_?&previousCamera_:nullptr,depthRange_,projection,params,crop,historyInterval,maxJitterPixels))
            throw std::runtime_error("finished_player_camera");
        crop.ui=0; // Target-eye UI is a later, separately owned layer.
        const afw_finished_world::Images source{current_[1].Get(),current_[0].Get(),masks_[slot_].Image()->srv.Get()};
        const afw_finished_world::Images history{previous_[1].Get(),previous_[0].Get(),havePrevious_?masks_[1-slot_].Image()->srv.Get():nullptr};
        if(!player_.Execute(projection,params,crop,draws_.data(),UINT(draws_.size()),source,havePrevious_?&history:nullptr,world->srv.Get(),depth->srv.Get(),nullptr,edge,packed,depthRanges_?&previousRanges_:nullptr))
            throw std::runtime_error(std::string("finished_player_reconstruct:")+player_.Failure());
        JSON record={{"event","finished_frame_player"},{"frame",frame_},{"generation",generation_},{"sourceEye",eye_},{"targetEye",1-eye_},
            {"width",width_},{"height",height_},{"draws",draws_.size()},{"historyUsed",bool(params.history)},{"ready",true},
            {"nativeTargetInputs",0},{"additionalMaterialDraws",0},{"worldPlayerSeparated",true},{"postProcessingAfterWarp",false},
            {"uiInputs",packed?1:0},{"finalPackedComposition",bool(packed)},{"displayed",false},{"filesPending",keep},{"performanceMeasured",false}};
        record["worldBackgroundEstimated"]=!backgroundCode_.empty();
        if(keep){
            if(saved_.size()>=2)throw std::runtime_error("finished_player_save_limit");Saved saved{record,{}};Ptr<ID3D11Device> d;c->GetDevice(&d);
            const afw_finished_world::Plane* planes[]{masks_[slot_].Image(),player_.PlayerColor(),player_.Color(),player_.Depth()};
            for(UINT i=0;i<4;++i){D3D11_TEXTURE2D_DESC desc{};planes[i]->texture->GetDesc(&desc);desc.BindFlags=0;
                if(FAILED(d->CreateTexture2D(&desc,nullptr,&saved.planes[i])))throw std::runtime_error("finished_player_snapshot");
                c->CopyResource(saved.planes[i].Get(),planes[i]->texture.Get());}saved_.push_back(std::move(saved));
        }
        previous_=current_;previousLease_=std::move(currentLease_);previousCamera_=cameras_[eye_];previousRanges_=currentRanges_;havePrevious_=true;sourceReady_=false;slot_=1-slot_;return record;
    }
    const afw_finished_world::Plane* Color()const{return player_.Color();}
    const afw_finished_world::Plane* Depth()const{return player_.Depth();}
    JSON SavePending(ID3D11DeviceContext* c,const std::filesystem::path& directory,UINT afterFrame){
        JSON events=JSON::array();std::filesystem::create_directories(directory);Ptr<ID3D11Device> d;c->GetDevice(&d);
        const char* names[]{"source-mask","player","combined","depth"};
        for(auto& saved:saved_){JSON files=JSON::array();for(UINT i=0;i<4;++i){D3D11_TEXTURE2D_DESC desc{};saved.planes[i]->GetDesc(&desc);
            const UINT bpp=i?4:1;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            Ptr<ID3D11Texture2D> staging;if(FAILED(d->CreateTexture2D(&desc,nullptr,&staging)))throw std::runtime_error("finished_player_staging");
            c->CopyResource(staging.Get(),saved.planes[i].Get());D3D11_MAPPED_SUBRESOURCE mapped{};
            if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped)))throw std::runtime_error("finished_player_map");
            Bytes bytes(size_t(width_)*height_*bpp);for(UINT y=0;y<height_;++y)memcpy(bytes.data()+size_t(y)*width_*bpp,static_cast<const uint8_t*>(mapped.pData)+size_t(y)*mapped.RowPitch,size_t(width_)*bpp);c->Unmap(staging.Get(),0);
            Digest hash{};if(!afw_compact_shader::Hash(bytes,hash))throw std::runtime_error("finished_player_hash");
            const auto filename=std::to_string(saved.record.at("frame").get<UINT>())+"-"+names[i]+".bin";std::ofstream out(directory/filename,std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();if(!out)throw std::runtime_error("finished_player_write");
            files.push_back({{"plane",names[i]},{"file",filename},{"width",width_},{"height",height_},{"format",unsigned(desc.Format)},{"bytes",bytes.size()},{"sha256",afw_compact_shader::Hex(hash)}});
        }auto record=saved.record;record["event"]="finished_frame_player_files";record["afterCaptureFrame"]=afterFrame;record["planes"]=files;events.push_back(record);}
        saved_.clear();return events;
    }
};
}
