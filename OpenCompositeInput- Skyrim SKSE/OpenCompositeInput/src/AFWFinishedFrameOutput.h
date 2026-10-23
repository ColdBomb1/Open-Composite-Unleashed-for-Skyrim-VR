#pragma once
#include "AFWCompactSceneInputs.h"
#include "AFWFinishedFrameStorage.h"
#include "AFWCompactResourceMap.h"

namespace afw_compact_trial {
// Bounded offscreen handoff from the one-eye renderer. World color is frozen
// after FullScreenVR, before UI blending. Seal freezes the associated final
// color, UI, depth and motion by copy or by detaching the completed producer.
// None alias native storage; leases keep the entire finished frame alive.
class FinishedFrameOutput {
    inline static constexpr const char* Names[]{"world","composite","depth","motion","ui"};
    std::shared_ptr<FinishedFrameStorage> storage_;
    std::shared_ptr<FinishedFrameStorage::Bank> bank_;
    bool reused_=false,transfer_=false,nativeWorldOnly_=false;
    UINT transferred_=0;
    Ptr<ID3D11Device> device_;
    ID3D11Texture2D* nativeFinal_=nullptr;
    ID3D11Texture2D* privateFinal_=nullptr;
    uint32_t frame_=0,eye_=2,width_=0,height_=0;
    uint64_t generation_=0,worldRevision_=0,compositeRevision_=0,copyBytes_=0;
    unsigned tone_=0,world_=0,ui_=0;
    bool requested_=false,sealed_=false;
    std::string failure_;
    bool Fail(const char* reason){failure_=reason;sealed_=false;return false;}
    bool Source(unsigned index,ID3D11Texture2D* native,ID3D11Texture2D* source){
        if(!source||source==native)return Fail("finished_output_source");
        D3D11_TEXTURE2D_DESC d{};source->GetDesc(&d);Ptr<ID3D11Device> device;source->GetDevice(&device);
        if(!bank_||device!=device_||d.Width!=width_||d.Height!=height_||d.Format!=FinishedFrameStorage::Formats[index]||d.MipLevels!=1||d.ArraySize!=1||
            d.SampleDesc.Count!=1||d.SampleDesc.Quality||d.Usage!=D3D11_USAGE_DEFAULT||d.CPUAccessFlags||d.MiscFlags)
            return Fail("finished_output_layout");
        for(auto& image:bank_->images)if(image.Get()==source)return Fail("finished_output_storage_alias");
        return true;
    }
    bool Snapshot(ID3D11DeviceContext* c,unsigned index,ID3D11Texture2D* native,ID3D11Texture2D* source){
        if(!c)return Fail("finished_output_snapshot");
        if(!Source(index,native,source))return false;
        if(!bank_->images[index])return Fail("finished_output_snapshot");
        c->CopyResource(bank_->images[index].Get(),source);copyBytes_+=uint64_t(width_)*height_*4;return true;
    }
public:
    // Live native-atlas adapter. Ownership is supplied by the direct renderer;
    // only the selected half is copied, never the omitted eye's scene color.
    // This deliberately shares the existing immutable storage/consumer ABI.
    bool NativePlane(ID3D11DeviceContext* c,unsigned plane,ID3D11Texture2D* atlas,UINT eye){
        if(!requested_||sealed_||!bank_||!c||!atlas||plane>=FinishedFrameStorage::PlaneCount||eye>1||!bank_->images[plane])
            return Fail("native_plane_state");
        D3D11_TEXTURE2D_DESC d{};atlas->GetDesc(&d);Ptr<ID3D11Device> device;atlas->GetDevice(&device);
        if(device!=device_||d.Width!=width_*2||d.Height!=height_||d.Format!=FinishedFrameStorage::Formats[plane]||
            d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||(d.BindFlags&D3D11_BIND_DEPTH_STENCIL)||
            atlas==bank_->images[plane].Get())return Fail("native_plane_layout");
        const D3D11_BOX box{eye*width_,0,0,(eye+1)*width_,height_,1};
        c->CopySubresourceRegion(bank_->images[plane].Get(),0,0,0,0,atlas,0,&box);
        copyBytes_+=uint64_t(width_)*height_*4;return true;
    }
    bool NativeWorld(ID3D11DeviceContext* c,ID3D11Texture2D* world){
        if(world_||!NativePlane(c,0,world,eye_))return Fail("native_world_order");
        tone_=world_=1;worldRevision_=1;nativeFinal_=world;return true;
    }
    bool NativeUI(ID3D11DeviceContext* c,ID3D11Texture2D* ui){
        if(world_!=1||ui_||!NativePlane(c,4,ui,1-eye_))return Fail("native_ui_boundary");
        ui_=1;return true;
    }
    bool NativeSeal(ID3D11DeviceContext* c,ID3D11Texture2D* final,ID3D11Texture2D* depth,
        ID3D11Texture2D* motion){
        if(world_!=1||ui_!=1||final!=nativeFinal_||(!nativeWorldOnly_&&!NativePlane(c,1,final,eye_))||!NativePlane(c,2,depth,eye_)||
            !NativePlane(c,3,motion,eye_))return Fail("native_seal_planes");
        compositeRevision_=2;sealed_=true;return true;
    }
    FinishedFrameOutput()=default;
    FinishedFrameOutput(const FinishedFrameOutput&)=delete;
    FinishedFrameOutput& operator=(const FinishedFrameOutput&)=delete;
    FinishedFrameOutput(FinishedFrameOutput&&)=default;
    FinishedFrameOutput& operator=(FinishedFrameOutput&&)=default;
    using Lease=FinishedFrameStorage::Lease;
    void Reset(){bank_.reset();device_.Reset();nativeFinal_=privateFinal_=nullptr;reused_=transfer_=nativeWorldOnly_=false;transferred_=0;
        requested_=sealed_=false;failure_.clear();tone_=world_=ui_=0;copyBytes_=worldRevision_=compositeRevision_=0;}
    bool Begin(ID3D11DeviceContext* c,uint32_t frame,uint64_t generation,uint32_t eye,uint32_t width,uint32_t height,
        std::shared_ptr<FinishedFrameStorage> storage={},bool transfer=false,bool nativeWorldOnly=false){
        Reset();if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!generation||eye>1||!width||!height||
            uint64_t(width)*height*4*FinishedFrameStorage::PlaneCount>1024ull*1024*1024)return Fail("finished_output_frame");
        if(storage)storage_=std::move(storage);if(!storage_)storage_=std::make_shared<FinishedFrameStorage>();
        if(transfer&&nativeWorldOnly)return Fail("finished_output_ownership_mode");
        transfer_=transfer;nativeWorldOnly_=nativeWorldOnly;c->GetDevice(&device_);
        // Direct reconstruction reads frozen world + target UI separately.
        // The UI-composited real image is never a reconstruction input.
        bank_=storage_->Acquire(device_.Get(),width,height,reused_,transfer?1u:nativeWorldOnly?29u:31u);
        if(!bank_)return Fail("finished_output_storage_unavailable");
        frame_=frame;generation_=generation;eye_=eye;width_=width;height_=height;requested_=true;return true;
    }
    bool Requested()const{return requested_;}
    bool TransfersSources()const{return transfer_;}
    bool Post(ID3D11DeviceContext* c,std::string_view stage,ID3D11Texture2D* native,ID3D11Texture2D* image,uint64_t revision){
        if(!requested_||!failure_.empty()||sealed_)return Fail("finished_output_stage_lifetime");
        if(stage=="tonemap"){
            if(tone_||world_||ui_)return Fail("finished_output_tone_order");++tone_;return true;
        }
        if(stage=="fullscreen_vr"){
            if(tone_!=1||world_||ui_||!revision)return Fail("finished_output_world_order");
            if(!Snapshot(c,0,native,image))return false;
            nativeFinal_=native;privateFinal_=image;worldRevision_=revision;++world_;return true;
        }
        if(stage=="ui_composite"){
            if(tone_!=1||world_!=1||!native||native!=nativeFinal_||image!=privateFinal_||revision<=worldRevision_)
                return Fail("finished_output_ui_order");
            compositeRevision_=revision;++ui_;return true;
        }
        return Fail("finished_output_unknown_stage");
    }
    bool Seal(ID3D11DeviceContext* c,ID3D11Texture2D* nativeFinal,ID3D11Texture2D* composite,uint64_t revision,
        ID3D11Texture2D* nativeDepth,ID3D11Texture2D* depth,ID3D11Texture2D* nativeMotion,ID3D11Texture2D* motion,
        ID3D11Texture2D* nativeUI,ID3D11Texture2D* ui,std::array<afw_compact_resources::DetachedImage,4>* transferred=nullptr){
        if(!c||!requested_||!failure_.empty()||sealed_||tone_!=1||world_!=1||!ui_||nativeFinal!=nativeFinal_||
            composite!=privateFinal_||revision!=compositeRevision_)return Fail("finished_output_incomplete_or_rewritten");
        if(transfer_!=(transferred!=nullptr))return Fail("finished_output_ownership_mode");
        std::array<ID3D11Texture2D*,4> sources{composite,depth,motion,ui},native{nativeFinal,nativeDepth,nativeMotion,nativeUI};
        for(unsigned i=0;i<sources.size();++i){
            if(!sources[i]||std::find(sources.begin(),sources.begin()+i,sources[i])!=sources.begin()+i)
                return Fail("finished_output_plane_alias");
            if(std::find(native.begin(),native.end(),sources[i])!=native.end())return Fail("finished_output_native_alias");
            if(!Source(i+1,native[i],sources[i]))return false;
            if(transferred&&((*transferred)[i].Texture()!=sources[i]||(*transferred)[i].Generation()!=generation_))
                return Fail("finished_output_transfer_identity");
        }
        for(unsigned i=0;i<sources.size();++i){
            if(!transferred){if(!Snapshot(c,i+1,native[i],sources[i]))return false;continue;}
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};view.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;
            view.Format=FinishedFrameStorage::Formats[i+1];if(view.Format==DXGI_FORMAT_R24G8_TYPELESS)view.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            if(FAILED(device_->CreateShaderResourceView(sources[i],&view,&bank_->views[i+1])))return Fail("finished_output_transfer_view");
            auto owned=(*transferred)[i].Take();bank_->images[i+1]=std::move(owned.image);bank_->producerLeases[i+1]=std::move(owned.lease);++transferred_;
        }
        sealed_=true;return true;
    }
    ID3D11ShaderResourceView* View(unsigned plane,uint32_t frame,uint64_t generation)const{
        return sealed_&&bank_&&plane<FinishedFrameStorage::PlaneCount&&frame==frame_&&generation==generation_?bank_->views[plane].Get():nullptr;
    }
    Lease Pin(uint32_t frame,uint64_t generation)const{return sealed_&&frame==frame_&&generation==generation_?bank_:Lease{};}
    JSON Report()const{return {{"ready",sealed_&&bool(bank_)},{"requested",requested_},{"failure",failure_},{"frame",frame_},
        {"generation",generation_},{"eye",eye_},{"width",width_},{"height",height_},{"tonePasses",tone_},
        {"worldPasses",world_},{"uiPasses",ui_},{"worldRevision",worldRevision_},{"compositeRevision",compositeRevision_},
        {"snapshotBytes",copyBytes_},{"nativeAliases",false},{"postprocessAfterSeal",false},
        {"compositeSnapshotOmitted",nativeWorldOnly_},
        {"transferredPlanes",transferred_},{"transferredBytes",uint64_t(transferred_)*width_*height_*4},
        {"storageBank",bank_?bank_->serial:0},{"storageReused",reused_},
        {"storageTextureAllocations",storage_?storage_->Allocations():0},{"storageBanks",storage_?storage_->Banks():0},
        {"storageBytes",storage_?storage_->Bytes():0},
        {"storageOwnedBytes",storage_?storage_->OwnedBytes():0},
        {"scope","private finished-eye output; no submission or performance claim"}};}
    JSON Save(ID3D11DeviceContext* c,const std::filesystem::path& directory){
        JSON result=JSON::array();if(!sealed_||!bank_)throw std::runtime_error("finished_output_save_unsealed");
        std::filesystem::create_directories(directory);
        for(UINT i=0;i<FinishedFrameStorage::PlaneCount;++i){
            if(!bank_->images[i])continue;
            D3D11_TEXTURE2D_DESC d{};bank_->images[i]->GetDesc(&d);d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            Ptr<ID3D11Texture2D> staging;if(FAILED(device_->CreateTexture2D(&d,nullptr,&staging)))throw std::runtime_error("finished_output_readback_allocation");
            c->CopyResource(staging.Get(),bank_->images[i].Get());D3D11_MAPPED_SUBRESOURCE m{};
            if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)))throw std::runtime_error("finished_output_readback_map");
            struct Unmap {ID3D11DeviceContext* c;ID3D11Texture2D* t;~Unmap(){c->Unmap(t,0);}} unmap{c,staging.Get()};
            Bytes bytes(size_t(width_)*height_*4);
            for(UINT y=0;y<height_;++y)memcpy(bytes.data()+size_t(y)*width_*4,static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch,size_t(width_)*4);
            Digest digest{};if(!afw_compact_shader::Hash(bytes,digest))throw std::runtime_error("finished_output_hash");
            const auto file=directory/(std::to_string(frame_)+"-eye"+std::to_string(eye_)+"-"+Names[i]+".bin");
            std::ofstream out(file,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();
            if(!out)throw std::runtime_error("finished_output_write");
            result.push_back({{"plane",Names[i]},{"file",file.filename().string()},{"width",width_},{"height",height_},
                {"format",unsigned(FinishedFrameStorage::Formats[i])},{"bytes",bytes.size()},{"sha256",afw_compact_shader::Hex(digest)}});
        }
        return result;
    }
};
}
