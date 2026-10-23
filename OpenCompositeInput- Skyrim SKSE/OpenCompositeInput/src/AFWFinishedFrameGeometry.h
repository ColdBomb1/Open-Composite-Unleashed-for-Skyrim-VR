#pragma once
#include "AFWCompactSceneInputs.h"
#include "AFWGeometryStream.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePlayer.h"

namespace afw_compact_trial {
// Classification comes from the live player trees, independently of AFW's
// legacy mask enablement. A restored or unrelated setup never inherits it.
class PlayerGeometryScope {
    bool player_=false;
public:
    void Reset(){player_=false;}
    template<class Node> void Enter(Node* node,Node* first,Node* third){
        Reset();
        for(unsigned depth=0;node&&depth<64;++depth,node=node->parent)
            if(node==first||node==third){player_=true;return;}
    }
    bool Player()const{return player_;}
};

// Retain the selected private draw's deformation, not the original stereo
// draw. No second material draw is issued. POSITION1/2 can subsequently drive
// player masks and reconstruction in either eye without rerunning skinning.
class FinishedFrameGeometry {
    afw_geometry::Stream stream_;
    ID3D11DeviceContext* context_=nullptr;
    UINT frame_=0,eye_=2,width_=0,height_=0;
    uint64_t generation_=0;
    JSON ranges_=JSON::array();
    bool active_=false;
    std::vector<afw_finished_player::Draw> draws_;
    struct Raster {D3D11_RASTERIZER_DESC desc;Ptr<ID3D11RasterizerState> state;};
    std::vector<Raster> rasters_;
    struct Saved {JSON record;Ptr<ID3D11Buffer> vertices;};
    std::vector<Saved> saved_;
    void Start(ID3D11DeviceContext* c,UINT eye,const Bytes& code,UINT count,UINT instances,
               const D3D11_VIEWPORT& viewport,ID3D11RasterizerState* raster,bool rasterize){
        if(!active_||c!=context_||eye!=eye_||instances!=1||ranges_.size()>=48||
            !std::isfinite(viewport.MinDepth)||!std::isfinite(viewport.MaxDepth)||
            viewport.MinDepth<0||viewport.MaxDepth>1||viewport.MinDepth>=viewport.MaxDepth)
            throw std::runtime_error("finished_player_draw_contract");
        Ptr<ID3D11VertexShader> vertex;c->VSGetShader(&vertex,nullptr,nullptr);
        Digest digest{};if(!afw_compact_shader::Hash(code,digest))throw std::runtime_error("finished_player_shader_hash");
        D3D11_RASTERIZER_DESC state{};
        if(raster)raster->GetDesc(&state);else{state.CullMode=D3D11_CULL_BACK;state.FillMode=D3D11_FILL_SOLID;state.DepthClipEnable=TRUE;}
        if(state.FillMode!=D3D11_FILL_SOLID)throw std::runtime_error("finished_player_fill");
        // Packed-eye scissor rectangles do not apply to this one-eye canvas.
        // All other raster semantics, including winding/culling, are retained.
        state.ScissorEnable=FALSE;
        auto found=std::find_if(rasters_.begin(),rasters_.end(),[&](const Raster& r){return memcmp(&r.desc,&state,sizeof(state))==0;});
        if(found==rasters_.end()){
            Ptr<ID3D11Device> device;c->GetDevice(&device);Ptr<ID3D11RasterizerState> copy;
            if(FAILED(device->CreateRasterizerState(&state,&copy)))throw std::runtime_error("finished_player_raster");
            rasters_.push_back({state,copy});found=std::prev(rasters_.end());
        }
        const UINT first=stream_.BeginDraw(vertex.Get(),code.data(),code.size(),count,instances,rasterize);
        draws_.push_back({stream_.Vertices(),found->state.Get(),first*afw_geometry::Stream::Stride,count,viewport.MinDepth,viewport.MaxDepth});
        ranges_.push_back({{"first",first},{"count",count},{"eye",eye},{"shader",afw_compact_shader::Hex(digest)},
            {"minDepth",viewport.MinDepth},{"maxDepth",viewport.MaxDepth},
            {"cullMode",UINT(state.CullMode)},{"frontCounterClockwise",bool(state.FrontCounterClockwise)},
            {"depthClip",bool(state.DepthClipEnable)}});
    }
public:
    class Lease {
        FinishedFrameGeometry* owner_=nullptr;
    public:
        Lease(FinishedFrameGeometry* owner,ID3D11DeviceContext* c,UINT eye,bool player,const Bytes& code,
              UINT count,UINT instances,const D3D11_VIEWPORT& viewport,ID3D11RasterizerState* raster,bool rasterize=true){
            if(owner&&player){owner->Start(c,eye,code,count,instances,viewport,raster,rasterize);owner_=owner;}
        }
        ~Lease(){if(owner_)owner_->stream_.EndDraw();}
        Lease(const Lease&)=delete;Lease& operator=(const Lease&)=delete;
    };
    void Begin(ID3D11DeviceContext* c,UINT frame,uint64_t generation,UINT eye,UINT width,UINT height){
        if(!c||!generation||eye>1||!width||!height||stream_.Bound())throw std::runtime_error("finished_player_begin");
        stream_.Begin(c);context_=c;frame_=frame;generation_=generation;eye_=eye;width_=width;height_=height;
        ranges_=JSON::array();draws_.clear();active_=true;
    }
    void Cancel(){stream_.EndDraw();context_=nullptr;active_=false;ranges_=JSON::array();saved_.clear();draws_.clear();rasters_.clear();}
    const auto& Draws(UINT frame,uint64_t generation,UINT eye)const{
        if(!active_||stream_.Bound()||frame!=frame_||generation!=generation_||eye!=eye_)throw std::runtime_error("finished_player_geometry_identity");
        return draws_;
    }
    JSON Finish(bool keep){
        if(!active_||stream_.Bound())throw std::runtime_error("finished_player_unfinished");
        JSON record={{"event","finished_player_geometry"},{"frame",frame_},{"generation",generation_},{"eye",eye_},
            {"width",width_},{"height",height_},{"draws",ranges_},{"vertices",stream_.Count()},{"stride",afw_geometry::Stream::Stride},
            {"source","selected_private_material_draw"},{"positionSpace","renderer_camera_relative"},
            {"nativePartnerInputs",0},{"additionalMaterialDraws",0},{"filesPending",keep},{"displayed",false}};
        if(keep){
            if(saved_.size()>=2)throw std::runtime_error("finished_player_save_limit");
            Saved saved{record,{}};
            if(stream_.Count()){
                Ptr<ID3D11Device> d;context_->GetDevice(&d);
                D3D11_BUFFER_DESC desc{};desc.ByteWidth=stream_.Count()*afw_geometry::Stream::Stride;
                if(FAILED(d->CreateBuffer(&desc,nullptr,&saved.vertices)))throw std::runtime_error("finished_player_snapshot");
                D3D11_BOX box{0,0,0,desc.ByteWidth,1,1};
                context_->CopySubresourceRegion(saved.vertices.Get(),0,0,0,0,stream_.Vertices(),0,&box);
            }saved_.push_back(std::move(saved));
        }
        active_=false;return record;
    }
    JSON SavePending(ID3D11DeviceContext* c,const std::filesystem::path& directory,UINT afterFrame){
        JSON events=JSON::array();std::filesystem::create_directories(directory);Ptr<ID3D11Device> device;c->GetDevice(&device);
        for(auto& saved:saved_){
            Bytes bytes;
            if(saved.vertices){
                D3D11_BUFFER_DESC desc{};saved.vertices->GetDesc(&desc);desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
                Ptr<ID3D11Buffer> staging;if(FAILED(device->CreateBuffer(&desc,nullptr,&staging)))throw std::runtime_error("finished_player_staging");
                c->CopyResource(staging.Get(),saved.vertices.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
                if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped)))throw std::runtime_error("finished_player_map");
                bytes.resize(desc.ByteWidth);memcpy(bytes.data(),mapped.pData,bytes.size());c->Unmap(staging.Get(),0);
            }
            Digest hash{};if(!afw_compact_shader::Hash(bytes,hash))throw std::runtime_error("finished_player_hash");
            const auto filename=std::to_string(saved.record.at("frame").get<UINT>())+"-eye"+std::to_string(saved.record.at("eye").get<UINT>())+"-positions.bin";
            std::ofstream file(directory/filename,std::ios::binary);file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());file.close();
            if(!file)throw std::runtime_error("finished_player_write");
            auto record=saved.record;record["event"]="finished_player_geometry_files";record["afterCaptureFrame"]=afterFrame;
            record["file"]=filename;record["bytes"]=bytes.size();record["sha256"]=afw_compact_shader::Hex(hash);events.push_back(record);
        }saved_.clear();return events;
    }
};
}
