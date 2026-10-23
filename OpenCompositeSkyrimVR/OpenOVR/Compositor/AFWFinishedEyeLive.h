#pragma once
#include "AFWFinishedEyeFrame.h"

namespace afw_finished_world {
// Continuous GPU source ownership. Two fixed slots retain only the selected
// physical eye per frame. No target images, file I/O, Map, or readback. The live
// diagnostic deliberately leaves native rendering/submission unchanged until
// the player/UI consumers and remaining disocclusions are integrated.
class Live {
    struct Slot {Plane color,depth,mask,motion;Camera camera;};
    std::array<Slot,2> slots_;
    Plane cameraMotion_;
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11DeviceContext1> context_;
    Ptr<ID3DDeviceContextState> state_;
    Ptr<ID3D11ComputeShader> cameraShader_;
    Ptr<ID3D11Buffer> cameraConstants_;
    World world_;
    unsigned width_=0,height_=0,outputWidth_=0,outputHeight_=0;
    int previous_=-1;
    int historySlot_=-1;
    uint32_t lastSequence_=0;
    bool executed_=false,valid_=false,prepared_=false;
    const char* failure_="not_prepared";
    const char* historyReason_="not_supplied";
    bool Fail(const char* reason){valid_=false;previous_=-1;failure_=reason;return false;}
    bool Make(Plane& p,DXGI_FORMAT format,bool writable=false){
        D3D11_TEXTURE2D_DESC d{};d.Width=width_;d.Height=height_;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=format;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|(writable?D3D11_BIND_UNORDERED_ACCESS:0);
        return SUCCEEDED(device_->CreateTexture2D(&d,nullptr,&p.texture))&&
            SUCCEEDED(device_->CreateShaderResourceView(p.texture.Get(),nullptr,&p.srv))&&
            (!writable||SUCCEEDED(device_->CreateUnorderedAccessView(p.texture.Get(),nullptr,&p.uav)));
    }
    bool Source(ID3D11Texture2D* t,DXGI_FORMAT format,unsigned w,unsigned h)const{
        if(!t)return false;Ptr<ID3D11Device> owner;t->GetDevice(&owner);D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        if(owner!=device_||d.Width!=w||d.Height!=h||d.Format!=format||d.ArraySize!=1||d.MipLevels!=1||d.SampleDesc.Count!=1)return false;
        for(const auto& slot:slots_)for(const auto* p:{&slot.color,&slot.depth,&slot.mask,&slot.motion})if(t==p->texture.Get())return false;
        return true;
    }
public:
    bool Prepare(ID3D11Device* device,const Programs& programs,const Bytecode& camera,
        unsigned width,unsigned height,unsigned outputWidth,unsigned outputHeight){
        prepared_=valid_=false;previous_=-1;executed_=false;
        if(!device||width<2||height<2||width>8192||height>16384||!camera.data||!camera.size)return Fail("setup_grid");
        device_=device;width_=width;height_=height;outputWidth_=outputWidth;outputHeight_=outputHeight;
        slots_={};cameraMotion_={};state_.Reset();context_.Reset();cameraShader_.Reset();cameraConstants_.Reset();
        Ptr<ID3D11Device1> d;Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);
        if(FAILED(device->QueryInterface(IID_PPV_ARGS(&d)))||FAILED(c.As(&context_)))return Fail("context_state");
        const auto level=device->GetFeatureLevel();
        if(FAILED(d->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&state_))||
            FAILED(device->CreateComputeShader(camera.data,camera.size,nullptr,&cameraShader_)))return Fail("shader_setup");
        D3D11_BUFFER_DESC cb{};cb.ByteWidth=80;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(device->CreateBuffer(&cb,nullptr,&cameraConstants_))||!Make(cameraMotion_,DXGI_FORMAT_R16G16_FLOAT,true))return Fail("camera_allocation");
        for(auto& slot:slots_)if(!Make(slot.color,DXGI_FORMAT_R8G8B8A8_UNORM)||!Make(slot.depth,DXGI_FORMAT_R32_FLOAT)||
            !Make(slot.mask,DXGI_FORMAT_R8_UINT)||!Make(slot.motion,DXGI_FORMAT_R16G16_FLOAT))return Fail("source_allocation");
        if(!world_.Prepare(device,programs,outputWidth,outputHeight))return Fail(world_.Failure());
        prepared_=true;failure_="not_executed";return true;
    }
    bool Matches(ID3D11Device* device,unsigned width,unsigned height,unsigned outputWidth,unsigned outputHeight)const{
        return prepared_&&device_.Get()==device&&width_==width&&height_==height&&outputWidth_==outputWidth&&outputHeight_==outputHeight;
    }
    void Invalidate(){valid_=false;previous_=-1;executed_=false;historyReason_="reset";}
    // All producer textures use the full packed render grid. In particular the
    // player-mask export only initializes the requested eye rect, not a cropped
    // allocation. Retain that rect using the same eye origin as color/depth/MV;
    // never copy or sample the other half (it may contain stale/undefined data).
    bool Execute(const Camera& real,const Camera& target,ID3D11Texture2D* packedWorld,
        ID3D11Texture2D* packedDepth,ID3D11Texture2D* packedMotion,ID3D11Texture2D* packedMask,int64_t maxHistoryInterval){
        valid_=false;
        if(!state_||!Matches(device_.Get(),real.sourceWidth,real.sourceHeight,target.crop[2],target.crop[3]))return Fail("not_prepared");
        if(executed_&&real.sequence==lastSequence_)return Fail("duplicate_sequence");
        FramePlan plan;
        if(!Plan(real,target,previous_<0?nullptr:&slots_[previous_].camera,maxHistoryInterval,plan))return Fail("camera_plan");
        if(!Source(packedWorld,DXGI_FORMAT_R8G8B8A8_UNORM,width_*2,height_))return Fail("world_layout");
        if(!Source(packedDepth,DXGI_FORMAT_R32_FLOAT,width_*2,height_))return Fail("depth_layout");
        if(!Source(packedMotion,DXGI_FORMAT_R16G16_FLOAT,width_*2,height_))return Fail("motion_layout");
        if(!Source(packedMask,DXGI_FORMAT_R8_UINT,width_*2,height_))return Fail("player_mask_layout");
        const int next=previous_<0?0:1-previous_;auto& current=slots_[next];
        Ptr<ID3DDeviceContextState> original;context_->SwapDeviceContextState(state_.Get(),&original);
        const D3D11_BOX box{real.eye*width_,0,0,(real.eye+1)*width_,height_,1};
        context_->CopySubresourceRegion(current.color.texture.Get(),0,0,0,0,packedWorld,0,&box);
        context_->CopySubresourceRegion(current.depth.texture.Get(),0,0,0,0,packedDepth,0,&box);
        context_->CopySubresourceRegion(current.motion.texture.Get(),0,0,0,0,packedMotion,0,&box);
        context_->CopySubresourceRegion(current.mask.texture.Get(),0,0,0,0,packedMask,0,&box);
        Images previous;
        if(plan.hasHistory){const auto& old=slots_[previous_];
            context_->UpdateSubresource(cameraConstants_.Get(),0,nullptr,plan.historyCameraMotion.data(),0,0);
            auto* cb=cameraConstants_.Get();context_->CSSetConstantBuffers(2,1,&cb);
            auto* depth=old.depth.srv.Get();context_->CSSetShaderResources(0,1,&depth);
            auto* output=cameraMotion_.uav.Get();context_->CSSetUnorderedAccessViews(7,1,&output,nullptr);
            context_->CSSetShader(cameraShader_.Get(),nullptr,0);context_->Dispatch((width_+7)/8,(height_+7)/8,1);
            ID3D11ShaderResourceView* noSRV=nullptr;ID3D11UnorderedAccessView* noUAV=nullptr;
            context_->CSSetShaderResources(0,1,&noSRV);context_->CSSetUnorderedAccessViews(7,1,&noUAV,nullptr);context_->CSSetShader(nullptr,nullptr,0);
            previous={old.depth.srv.Get(),old.color.srv.Get(),old.mask.srv.Get(),old.motion.srv.Get(),cameraMotion_.srv.Get()};
        }
        context_->SwapDeviceContextState(original.Get(),nullptr);
        const Images inputs{current.depth.srv.Get(),current.color.srv.Get(),current.mask.srv.Get()};
        if(!world_.Execute(plan.current,inputs,plan.hasHistory?&plan.history:nullptr,plan.hasHistory?&previous:nullptr))return Fail(world_.Failure());
        current.camera=real;historySlot_=plan.hasHistory?previous_:-1;previous_=next;lastSequence_=real.sequence;executed_=valid_=true;failure_="none";historyReason_=plan.historyReason;return true;
    }
    const char* Failure()const{return failure_;}
    const char* HistoryReason()const{return historyReason_;}
    bool Valid()const{return valid_;}
    const Plane* Color()const{return valid_?world_.Color():nullptr;}
    const Plane* Depth()const{return valid_?world_.Depth():nullptr;}
    Images CurrentSource()const {if(!valid_)return {};const auto& s=slots_[previous_];return {s.depth.srv.Get(),s.color.srv.Get(),s.mask.srv.Get()};}
    Images HistorySource()const {if(!valid_||historySlot_<0)return {};const auto& s=slots_[historySlot_];return {s.depth.srv.Get(),s.color.srv.Get(),s.mask.srv.Get()};}
    const Camera* HistoryCamera()const{return valid_&&historySlot_>=0?&slots_[historySlot_].camera:nullptr;}
    uint64_t TextureBytes()const{return world_.TextureBytes()+uint64_t(width_)*height_*30;}
};
}
