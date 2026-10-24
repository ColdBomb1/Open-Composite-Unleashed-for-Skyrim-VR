#pragma once
#include "AFWFinishedFrameOutput.h"
#include "AFWFinishedFrameCamera.h"
#include "AFWFinishedWaterSource.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeWater.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeMaterialMotion.h"

namespace afw_compact_trial {
// First direct consumer of sealed one-eye outputs. This bounded diagnostic
// produces a source-only stereo warp; it does not publish to OpenXR, read a
// native partner, or substitute composited/UI color for the world snapshot.
class FinishedFrameWarp {
    afw_finished_world::World world_;
    afw_finished_water::Detail water_;
    afw_finished_material::Motion material_;
    Bytes materialCode_,waterResolveCode_;bool cacheUsability_=false,cooperativeMaterial_=false;
    afw_finished_world::Plane waterColor_;
    Bytes waterCode_;UINT waterModel_=0,appearanceMode_=0;bool waterApplied_=false,staticAppearance_=false;
    Ptr<ID3D11Texture2D> zeroMask_;
    Ptr<ID3D11ShaderResourceView> zeroMaskView_;
    std::array<Bytes,4> codes_;
    std::array<Bytes,2> historyCodes_;
    Bytes edgeResolve_;
    Ptr<ID3D11ComputeShader> cameraShader_;Ptr<ID3D11Buffer> cameraConstants_;
    Ptr<ID3D11Texture2D> cameraMotion_;Ptr<ID3D11ShaderResourceView> cameraMotionView_;Ptr<ID3D11UnorderedAccessView> cameraMotionOutput_;
    Ptr<ID3D11DeviceContext1> context_;Ptr<ID3DDeviceContextState> state_;
    std::array<Ptr<ID3D11ShaderResourceView>,4> previous_;
    Ptr<ID3D11ShaderResourceView> previousWater_;
    FinishedFrameOutput::Lease previousLease_;
    afw_finished_world::Camera previousCamera_{};bool havePrevious_=false;
    struct Saved {uint32_t frame,eye;uint64_t generation;std::array<Ptr<ID3D11Texture2D>,2> images;};
    std::vector<Saved> saved_;
    UINT width_=0,height_=0;bool enabled_=false,valid_=false;
    struct WaterFilter {
        afw_finished_water::Detail* pass;
        const afw_finished_water::Parameters* parameters;
        afw_finished_water::Images inputs;
        const afw_finished_water::History* history=nullptr;
        const afw_finished_water::Appearance* appearance=nullptr;
        static ID3D11ShaderResourceView* Apply(void* data,const afw_finished_world::Plane& color,const afw_finished_world::Plane& depth){
            auto& f=*static_cast<WaterFilter*>(data);
            f.inputs.warped=color.srv.Get();f.inputs.warpedDepth=depth.srv.Get();
            return f.pass->Execute(*f.parameters,f.inputs,f.history,f.appearance)?f.pass->Color():nullptr;
        }
        static bool Resolve(void* data,const afw_finished_world::Plane& color,const afw_finished_world::Plane& depth,
            const afw_finished_world::Plane& old,const afw_finished_world::Plane& oldDepth,
            const afw_finished_world::Plane& target,const afw_finished_world::Plane& targetDepth,const afw_finished_world::Plane& confidence){
            auto& f=*static_cast<WaterFilter*>(data);f.inputs.warped=color.srv.Get();f.inputs.warpedDepth=depth.srv.Get();
            afw_finished_water::Resolved output{old.srv.Get(),oldDepth.srv.Get(),target.uav.Get(),targetDepth.uav.Get(),confidence.uav.Get()};
            return f.pass->Execute(*f.parameters,f.inputs,f.history,f.appearance,&output);
        }
    };
    const afw_finished_world::Plane* FinalColor()const{return waterApplied_&&waterModel_<2?&waterColor_:world_.Color();}
public:
    void Enable(std::array<Bytes,4> codes){codes_=std::move(codes);enabled_=true;}
    void EnableHistory(std::array<Bytes,2> codes){historyCodes_=std::move(codes);}
    void EnableEdge(Bytes code){edgeResolve_=std::move(code);}
    void ClearHistory(){previous_={};previousWater_.Reset();previousLease_.reset();havePrevious_=valid_=false;}
    void EnableWater(Bytes code,UINT model=0){waterCode_=std::move(code);waterModel_=model;}
    void EnableStaticAppearance(UINT mode=1){staticAppearance_=true;appearanceMode_=mode;}
    void EnableMaterialMotion(Bytes code,bool cooperative=false){materialCode_=std::move(code);cooperativeMaterial_=cooperative;}
    void EnableWaterResolve(Bytes code){waterResolveCode_=std::move(code);}
    void EnableUsabilityCache(){cacheUsability_=true;}
    bool WaterEnabled()const{return !waterCode_.empty();}
    ID3D11ShaderResourceView* PreviousPlane(UINT i)const{return havePrevious_&&i<4?previous_[i].Get():nullptr;}
    ID3D11ShaderResourceView* PreviousWater()const{return havePrevious_?previousWater_.Get():nullptr;}
    const auto& PreviousCamera()const{return previousCamera_;}
    bool Enabled()const{return enabled_;}
    void Reset(){saved_.clear();water_=afw_finished_water::Detail{};material_=afw_finished_material::Motion{};waterColor_={};waterApplied_=false;world_=afw_finished_world::World{};zeroMask_.Reset();zeroMaskView_.Reset();width_=height_=0;
        previous_={};previousWater_.Reset();previousLease_.reset();havePrevious_=valid_=false;cameraShader_.Reset();cameraConstants_.Reset();cameraMotion_.Reset();cameraMotionView_.Reset();cameraMotionOutput_.Reset();context_.Reset();state_.Reset();}
    bool Prepare(ID3D11DeviceContext* c,UINT width,UINT height){
        if(width_==width&&height_==height&&zeroMask_)return true;
        if(!enabled_||!c)return false;Reset();Ptr<ID3D11Device> d;c->GetDevice(&d);
        afw_finished_world::Programs p{{codes_[0].data(),codes_[0].size()},{codes_[1].data(),codes_[1].size()},{codes_[2].data(),codes_[2].size()}};
        if(!edgeResolve_.empty())p.edgeResolve={edgeResolve_.data(),edgeResolve_.size()};
        if(!historyCodes_[0].empty()||!historyCodes_[1].empty()){
            p.historyScatter={historyCodes_[0].data(),historyCodes_[0].size()};p.historyGather={historyCodes_[1].data(),historyCodes_[1].size()};}
        p.cacheUsability=cacheUsability_;
        if(!world_.Prepare(d.Get(),p,width,height))return false;
        if(WaterEnabled()&&!water_.Prepare(d.Get(),waterCode_.data(),waterCode_.size(),width,height,waterResolveCode_.empty()))return false;
        if(!waterResolveCode_.empty()&&!water_.PrepareResolve(waterResolveCode_.data(),waterResolveCode_.size()))return false;
        if(!materialCode_.empty()&&!material_.Prepare(d.Get(),{materialCode_.data(),materialCode_.size()},width,height,cooperativeMaterial_))return false;
        D3D11_TEXTURE2D_DESC desc{};desc.Width=width;desc.Height=height;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R8_UINT;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.Usage=D3D11_USAGE_IMMUTABLE;
        std::vector<uint8_t> zeros(size_t(width)*height);D3D11_SUBRESOURCE_DATA data{zeros.data(),width};
        if(FAILED(d->CreateTexture2D(&desc,&data,&zeroMask_))||FAILED(d->CreateShaderResourceView(zeroMask_.Get(),nullptr,&zeroMaskView_)))return false;
        Ptr<ID3D11Device1> d1;if(FAILED(d.As(&d1))||FAILED(c->QueryInterface(IID_PPV_ARGS(&context_))))return false;
        const auto level=d->GetFeatureLevel();if(FAILED(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&state_)))return false;
        if(FAILED(d->CreateComputeShader(codes_[3].data(),codes_[3].size(),nullptr,&cameraShader_)))return false;
        D3D11_BUFFER_DESC cb{};cb.ByteWidth=80;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;if(FAILED(d->CreateBuffer(&cb,nullptr,&cameraConstants_)))return false;
        desc.Format=DXGI_FORMAT_R16G16_FLOAT;desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        if(FAILED(d->CreateTexture2D(&desc,nullptr,&cameraMotion_))||FAILED(d->CreateShaderResourceView(cameraMotion_.Get(),nullptr,&cameraMotionView_))||
            FAILED(d->CreateUnorderedAccessView(cameraMotion_.Get(),nullptr,&cameraMotionOutput_)))return false;
        width_=width;height_=height;return true;
    }
    JSON Execute(ID3D11DeviceContext* c,const FinishedFrameOutput& source,const FinishedFrameCamera& camera,bool keep,ID3D11ShaderResourceView* playerMask=nullptr,const FinishedWaterSource* waterSource=nullptr,int64_t historyInterval=60000000000ll,float maxJitterPixels=0){
        valid_=false;waterApplied_=false;afw_finished_water::Parameters waterParameters;
        const auto record=source.Report();const UINT frame=record.at("frame"),eye=record.at("eye");const uint64_t generation=record.at("generation");
        if(!enabled_||!camera.Ready()||!record.value("ready",false)||eye>1||record.at("width")!=width_||record.at("height")!=height_)
            throw std::runtime_error("finished_warp_source");
        auto* color=source.View(0,frame,generation);auto* depth=source.View(2,frame,generation);
        if(!color||!depth)throw std::runtime_error("finished_warp_planes");
        afw_finished_world::FramePlan plan;const auto& cameras=camera.Cameras();
        // Capture pauses stretch wall time. This finite diagnostic only allows
        // its immediately preceding recorded frame; it grants no live age policy.
        if(cameras[eye].sequence!=frame||!afw_finished_world::Plan(cameras[eye],cameras[1-eye],havePrevious_?&previousCamera_:nullptr,historyInterval,plan,maxJitterPixels))
            throw std::runtime_error("finished_warp_camera");
        // A supplied mask owns player pixels in both current and old sources.
        // The caller retains each mask until the next Execute has finished.
        plan.current.excludeCurrentPlayer=playerMask?1:0;
        afw_finished_world::Images previous;
        if(plan.hasHistory){
            Ptr<ID3DDeviceContextState> original;context_->SwapDeviceContextState(state_.Get(),&original);
            context_->UpdateSubresource(cameraConstants_.Get(),0,nullptr,plan.historyCameraMotion.data(),0,0);
            auto* b=cameraConstants_.Get();context_->CSSetConstantBuffers(2,1,&b);
            auto* d=previous_[1].Get();context_->CSSetShaderResources(0,1,&d);auto* u=cameraMotionOutput_.Get();context_->CSSetUnorderedAccessViews(7,1,&u,nullptr);
            context_->CSSetShader(cameraShader_.Get(),nullptr,0);context_->Dispatch((width_+7)/8,(height_+7)/8,1);
            ID3D11ShaderResourceView* noView=nullptr;ID3D11UnorderedAccessView* noOutput=nullptr;context_->CSSetShaderResources(0,1,&noView);context_->CSSetUnorderedAccessViews(7,1,&noOutput,nullptr);
            context_->SwapDeviceContextState(original.Get(),nullptr);
            previous={previous_[1].Get(),previous_[0].Get(),previous_[3].Get(),previous_[2].Get(),cameraMotionView_.Get()};
        }
        const bool applyWater=WaterEnabled()&&waterSource&&waterSource->View(0,frame,generation,eye)&&waterSource->View(1,frame,generation,eye)&&
            (waterModel_==0||waterModel_==3||waterSource->OpticsReady());
        WaterFilter filter{&water_,&waterParameters,{}};
        afw_finished_water::History waterHistory;
        afw_finished_water::Appearance appearance;
        if(applyWater){
            auto& p=waterParameters;p.model=waterModel_;p.width=width_;p.height=height_;p.nearZ=plan.current.nearZ;p.farZ=plan.current.farZ;
            p.transform=plan.current.transform;if(!afw_finished_world::Inverse(p.transform,p.inverse))throw std::runtime_error("finished_water_inverse");
            std::copy_n(plan.current.source,4,p.source);std::copy_n(plan.current.target,4,p.target);
            // Geometric thin-layer tuning for this bounded quality experiment,
            // not inferred game fog parameters or a complete refraction model.
            p.fogEnd=p.fogRange=256;p.fogPower=1;
            if(waterModel_>=1&&waterSource->OpticsReady()){const auto& optics=waterSource->Optics();p.fogEnd=optics[0];p.fogRange=optics[1];p.fogPower=optics[2];}
            if(waterModel_==3)p.enabled=waterSource->OpticsReady()?1:0;
            filter.inputs={depth,color,waterSource->View(1,frame,generation,eye),waterSource->View(0,frame,generation,eye)};
            if(waterModel_==3&&plan.hasHistory&&previousWater_){
                auto& hp=waterHistory.parameters;hp.transform=plan.history.transform;
                if(!afw_finished_world::Inverse(hp.transform,hp.inverse))throw std::runtime_error("finished_water_history_inverse");
                hp.enabled=1;hp.confidence=std::clamp(float(100000000ll-(cameras[eye].displayTime-previousCamera_.displayTime))/50000000.f,0.f,1.f);
                waterHistory.color=previous_[0].Get();waterHistory.depth=previous_[1].Get();waterHistory.water=previousWater_.Get();
                waterHistory.motion=previous_[2].Get();waterHistory.cameraMotion=cameraMotionView_.Get();waterHistory.player=previous_[3].Get();
                filter.history=&waterHistory;
                if(staticAppearance_&&playerMask){
                    namespace fd=afw_finished_world::frame_detail;
                    auto previousSourceCamera=cameras[eye];previousSourceCamera.vp=previousSourceCamera.previousVP;previousSourceCamera.origin=previousSourceCamera.previousOrigin;
                    fd::Matrix motion{};
                    if(!fd::ClipTransform(cameras[eye],previousSourceCamera,motion)||!fd::Floats(motion,appearance.parameters.cameraMotion))
                        throw std::runtime_error("finished_appearance_camera");
                    auto& ap=appearance.parameters;ap.enabled=appearanceMode_;
                    if(appearanceMode_==2){
                        fd::Matrix bridge{};
                        if(!fd::ClipTransform(previousSourceCamera,previousCamera_,bridge)||!fd::Floats(bridge,ap.previousSourceToHistory)||
                            !afw_finished_world::Inverse(ap.previousSourceToHistory,ap.historyToPreviousSource))throw std::runtime_error("finished_history_primary_camera");
                        ap.sourceInfinity=plan.current.sourceInfinity;ap.historyInfinity=plan.history.sourceInfinity;
                    }
                    appearance.motion=source.View(3,frame,generation);appearance.player=playerMask;
                    filter.appearance=&appearance;
                }
            }
        }
        const bool beforeResolve=applyWater&&waterModel_>=2;
        afw_finished_world::PrimaryEvidence primary;
        if(filter.appearance&&appearanceMode_==2){primary.historyFirst=true;primary.cameraToPrevious=appearance.parameters.cameraMotion;
            primary.motion=appearance.motion;primary.player=appearance.player;primary.water=filter.inputs.mask;}
        bool materialApplied=false;
        if(!materialCode_.empty()&&primary.motion&&plan.hasHistory&&previousWater_){
            namespace fd=afw_finished_world::frame_detail;
            fd::Matrix bridge{};std::array<float,16> transform{};
            if(!fd::ClipTransform(previousCamera_,cameras[eye],bridge)||!fd::Floats(bridge,transform))
                throw std::runtime_error("finished_material_camera");
            if(!material_.Execute(transform,{previous.depth,previous.color,previous.mask,previousWater_.Get(),
                depth,color,playerMask,filter.inputs.mask}))throw std::runtime_error("finished_material_execute");
            primary.historyWater=previousWater_.Get();primary.materialMotion=material_.View();materialApplied=true;
        }
        if(!world_.Execute(plan.current,{depth,color,playerMask?playerMask:zeroMaskView_.Get()},plan.hasHistory?&plan.history:nullptr,plan.hasHistory?&previous:nullptr,
            beforeResolve?WaterFilter::Apply:nullptr,beforeResolve?&filter:nullptr,primary.motion?&primary:nullptr,beforeResolve&&!waterResolveCode_.empty()?WaterFilter::Resolve:nullptr))
            throw std::runtime_error(std::string("finished_warp_execute:")+world_.Failure());
        if(applyWater&&!beforeResolve){
            filter.inputs.warped=world_.Color()->srv.Get();filter.inputs.warpedDepth=world_.Depth()->srv.Get();
            if(!water_.Execute(waterParameters,filter.inputs))
                throw std::runtime_error("finished_water_execute");
            waterColor_.texture=water_.Texture();waterColor_.srv=water_.Color();
        }
        waterApplied_=applyWater;
        if(keep){
            if(saved_.size()>=2)throw std::runtime_error("finished_warp_save_limit");
            Saved entry{frame,1-eye,generation,{}};Ptr<ID3D11Device> d;c->GetDevice(&d);UINT i=0;
            for(const auto* plane:{FinalColor(),world_.Depth()}){
                D3D11_TEXTURE2D_DESC desc{};plane->texture->GetDesc(&desc);desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                if(FAILED(d->CreateTexture2D(&desc,nullptr,&entry.images[i])))throw std::runtime_error("finished_warp_snapshot");
                c->CopyResource(entry.images[i++].Get(),plane->texture.Get());
            }saved_.push_back(std::move(entry));
        }
        const uint32_t historyFrame=havePrevious_?previousCamera_.sequence:0;
        previous_={color,depth,source.View(3,frame,generation),playerMask?playerMask:zeroMaskView_.Get()};previousCamera_=cameras[eye];havePrevious_=true;
        previousWater_=waterSource?waterSource->View(1,frame,generation,eye):nullptr;
        previousLease_=source.Pin(frame,generation);
        valid_=true;
        return {{"event","finished_frame_warp"},{"frame",frame},{"generation",generation},{"sourceEye",eye},{"targetEye",1-eye},
            {"ready",true},{"width",width_},{"height",height_},{"worldRevision",record.at("worldRevision")},
            {"sourceLayout","private_single_eye"},{"sourceDepthFormat",unsigned(DXGI_FORMAT_R24_UNORM_X8_TYPELESS)},
            {"nativeTargetInputs",0},{"compositedColorInputs",0},{"uiInputs",0},{"historyUsed",plan.hasHistory},{"historyReason",plan.historyReason},{"historyFrame",historyFrame},
            {"playerMode",playerMask?"retained_player_separated":"current_source_unsegmented"},{"cachedSourceUsability",cacheUsability_},{"fusedWaterResolve",beforeResolve&&!waterResolveCode_.empty()},{"postProcessingAfterWarp",false},{"displayed",false},
            {"materialMotion",{{"enabled",!materialCode_.empty()},{"applied",materialApplied},{"nativeTargetInputs",0},{"cooperative",cooperativeMaterial_},
                {"gridStride",16},{"fieldBytes",materialCode_.empty()?0ull:uint64_t((width_+15)/16)*((height_+15)/16)*8},
                {"depthChanged",false},{"coverageChanged",false},{"pixelAcceptanceMeasured",false}}},
            {"waterDetail",{{"enabled",WaterEnabled()},{"applied",waterApplied_},{"source",waterSource?waterSource->Report():JSON()},
                {"staticAppearanceEnabled",staticAppearance_},{"appearanceMode",appearanceMode_},{"staticAppearanceAvailable",filter.appearance!=nullptr},
                {"model",waterModel_},{"mode",waterModel_==3?"same_eye_native_water_with_current_fallback":waterModel_>=1?"current_optically_visible_coherent_lookup":"current_thin_layer_displacement_axis_detail"},
                {"beforeHistoryResolve",beforeResolve},{"sameEyeHistoryAvailable",filter.history!=nullptr&&waterHistory.parameters.confidence>0},
                {"historyConfidence",filter.history?waterHistory.parameters.confidence:0.f},{"historyPixelAcceptanceMeasured",false},
                {"opticalFallbackEnabled",waterApplied_&&waterParameters.enabled!=0},
                {"opticalControlsFromCurrentMaterial",waterModel_>=1&&waterSource&&waterSource->OpticsReady()},{"cutoffGameUnits",waterApplied_?JSON(waterParameters.fogEnd):JSON()},
                {"rangeGameUnits",waterApplied_?JSON(waterParameters.fogRange):JSON()},{"power",waterApplied_?JSON(waterParameters.fogPower):JSON()},
                {"refractionScale",.75},{"radiusPixels",3},
                {"nativeDraws",0},{"depthChanged",false},{"gamePostProcessing",false},{"qualityCertified",false}}},
            {"filesPending",keep},{"parameters",{{"source",plan.current.source},{"target",plan.current.target},
                {"transform",plan.current.transform},{"nearZ",plan.current.nearZ},{"farZ",plan.current.farZ}}},
            {"camera",camera.Report()},{"performanceMeasured",false}};
    }
    const auto* Color()const{return valid_?FinalColor():nullptr;}
    const auto* Depth()const{return valid_?world_.Depth():nullptr;}
    auto Edge()const{return valid_?world_.Edge():afw_finished_world::EdgeEvidence{};}
    JSON SavePending(ID3D11DeviceContext* c,const std::filesystem::path& directory,uint32_t afterFrame){
        JSON events=JSON::array();std::filesystem::create_directories(directory);Ptr<ID3D11Device> device;c->GetDevice(&device);
        for(const auto& saved:saved_){JSON files=JSON::array();UINT index=0;
            for(auto& image:saved.images){const char* plane=index++?"depth":"world";D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);
                desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
                Ptr<ID3D11Texture2D> staging;if(FAILED(device->CreateTexture2D(&desc,nullptr,&staging)))throw std::runtime_error("finished_warp_staging");
                c->CopyResource(staging.Get(),image.Get());D3D11_MAPPED_SUBRESOURCE m{};
                if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)))throw std::runtime_error("finished_warp_map");
                Bytes bytes(size_t(width_)*height_*4);for(UINT y=0;y<height_;++y)memcpy(bytes.data()+size_t(y)*width_*4,static_cast<const uint8_t*>(m.pData)+y*m.RowPitch,size_t(width_)*4);
                c->Unmap(staging.Get(),0);Digest hash{};if(!afw_compact_shader::Hash(bytes,hash))throw std::runtime_error("finished_warp_hash");
                auto file=directory/(std::to_string(saved.frame)+"-eye"+std::to_string(saved.eye)+"-"+plane+".bin");
                std::ofstream stream(file,std::ios::binary);stream.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());stream.close();
                if(!stream)throw std::runtime_error("finished_warp_write");
                files.push_back({{"plane",plane},{"file",file.filename().string()},{"bytes",bytes.size()},{"sha256",afw_compact_shader::Hex(hash)},
                    {"format",unsigned(desc.Format)},{"width",width_},{"height",height_}});
            }
            events.push_back({{"event","finished_frame_warp_files"},{"frame",saved.frame},{"targetEye",saved.eye},
                {"generation",saved.generation},{"afterCaptureFrame",afterFrame},{"planes",files}});
        }saved_.clear();return events;
    }
};
}
