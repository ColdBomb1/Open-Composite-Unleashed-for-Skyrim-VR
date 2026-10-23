#pragma once
#include "AFWFinishedFrameUI.h"
#include "AFWFinishedFrameCamera.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWCompactPresentation.h"

namespace afw_compact_trial {
// Publication only. The pair owns both completed images until the next Begin;
// it does not acquire, release or submit an OpenXR image. Optional diagnostic
// copies preserve the exact physical-eye bytes without another shader pass.
class FinishedFramePair {
    afw_compact_present::Pair pair_;
    std::array<afw_compact_present::FrameIdentity,2> identities_{};
    bool published_=false;
    FinishedFrameOutput::Lease sourceLease_;
    struct Saved {JSON record;std::array<Ptr<ID3D11Texture2D>,2> images;};
    std::vector<Saved> saved_;
    static Ptr<ID3D11Texture2D> Texture(ID3D11ShaderResourceView* view){
        Ptr<ID3D11Resource> resource;Ptr<ID3D11Texture2D> texture;
        if(view)view->GetResource(&resource);if(resource)resource.As(&texture);return texture;
    }
public:
    void Begin(){pair_.Reset();sourceLease_.reset();identities_={};published_=false;}
    void Cancel(){Begin();saved_.clear();}
    ID3D11Texture2D* View(ID3D11DeviceContext* c,UINT eye)const{
        return published_&&eye<2?pair_.View(c,identities_[eye]):nullptr;
    }
    FinishedFrameOutput::Lease Pin()const{return published_?sourceLease_:FinishedFrameOutput::Lease{};}
    JSON Publish(ID3D11DeviceContext* c,const FinishedFrameOutput& source,
        const std::array<afw_finished_world::Camera,2>& cameras,const FinishedFrameUI& ui,UINT selectedEye,bool keep){
        const auto report=source.Report();const UINT frame=report.at("frame"),eye=report.at("eye"),width=report.at("width"),height=report.at("height");
        const uint64_t generation=report.at("generation");
        if(published_||selectedEye>1||eye!=selectedEye||!report.value("ready",false)||
            !ui.Matches(frame,generation,eye,width,height))throw std::runtime_error("finished_pair_incomplete");
        std::array<afw_compact_present::NativeEye,2> reference;
        for(UINT i=0;i<2;++i){const auto& camera=cameras[i];
            if(camera.eye!=i||camera.sequence!=frame||camera.sourceWidth!=width||camera.sourceHeight!=height)
                throw std::runtime_error("finished_pair_camera_identity");
            reference[i]={width,height,camera.displayFov};identities_[i]=afw_compact_present::Identity(camera);
        }
        auto real=Texture(source.View(1,frame,generation)),target=Texture(ui.Result());
        if(!pair_.BeginSelected(c,cameras[eye],cameras[1-eye],reference,selectedEye)||
            !pair_.Publish({real.Get(),identities_[eye],afw_compact_present::Completion::SkyrimFinished},
                          {target.Get(),identities_[1-eye],afw_compact_present::Completion::WarpFinished}))
            throw std::runtime_error("finished_pair_publication");
        published_=true;
        sourceLease_=source.Pin(frame,generation);
        JSON result={{"event","finished_frame_pair"},{"frame",frame},{"generation",generation},
            {"sourceEye",eye},{"targetEye",1-eye},{"width",width},{"height",height},{"ready",true},{"readyEyeMask",3},
            {"sourceBoundary","sealed_post_ui"},{"targetBoundary","world_player_then_current_ui"},
            {"reference","observed_renderer_grid_and_projection"},{"fov",{reference[0].displayFov,reference[1].displayFov}},
            {"sceneEpoch",cameras[eye].sceneEpoch},{"cameraGeneration",cameras[eye].generation},
            {"displayTime",cameras[eye].displayTime},{"nativeTargetInputs",0},{"postPublicationShaderCalls",0},
            {"xrAcquired",false},{"xrReleased",false},{"displayed",false},{"performanceMeasured",false},{"filesPending",keep}};
        if(keep){
            if(saved_.size()>=2)throw std::runtime_error("finished_pair_save_limit");
            Saved saved{result,{}};Ptr<ID3D11Device> d;c->GetDevice(&d);
            for(UINT i=0;i<2;++i){auto* texture=View(c,i);if(!texture)throw std::runtime_error("finished_pair_view");
                D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);td.BindFlags=0;
                if(FAILED(d->CreateTexture2D(&td,nullptr,&saved.images[i])))throw std::runtime_error("finished_pair_snapshot");
                c->CopyResource(saved.images[i].Get(),texture);
            }saved_.push_back(std::move(saved));
        }return result;
    }
    JSON SavePending(ID3D11DeviceContext* c,const std::filesystem::path& folder,UINT afterFrame){
        std::filesystem::create_directories(folder);Ptr<ID3D11Device> d;c->GetDevice(&d);JSON events=JSON::array();
        for(auto& saved:saved_){JSON files=JSON::array();
            const UINT width=saved.record.at("width"),height=saved.record.at("height");
            for(UINT eye=0;eye<2;++eye){D3D11_TEXTURE2D_DESC td{};saved.images[eye]->GetDesc(&td);
                td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
                Ptr<ID3D11Texture2D> readback;if(FAILED(d->CreateTexture2D(&td,nullptr,&readback)))throw std::runtime_error("finished_pair_readback");
                c->CopyResource(readback.Get(),saved.images[eye].Get());D3D11_MAPPED_SUBRESOURCE m{};
                if(FAILED(c->Map(readback.Get(),0,D3D11_MAP_READ,0,&m)))throw std::runtime_error("finished_pair_map");
                Bytes bytes(size_t(width)*height*4);
                for(UINT y=0;y<height;++y)memcpy(bytes.data()+size_t(y)*width*4,static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch,size_t(width)*4);
                c->Unmap(readback.Get(),0);Digest hash{};if(!afw_compact_shader::Hash(bytes,hash))throw std::runtime_error("finished_pair_hash");
                const auto name=std::to_string(saved.record.at("frame").get<UINT>())+"-eye"+std::to_string(eye)+"-color.bin";
                std::ofstream file(folder/name,std::ios::binary);file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());file.close();
                if(!file)throw std::runtime_error("finished_pair_write");
                files.push_back({{"eye",eye},{"file",name},{"bytes",bytes.size()},{"sha256",afw_compact_shader::Hex(hash)},
                    {"format",28},{"width",width},{"height",height}});
            }auto event=saved.record;event["event"]="finished_frame_pair_files";event["afterCaptureFrame"]=afterFrame;event["planes"]=files;events.push_back(event);
        }saved_.clear();return events;
    }
};
}
