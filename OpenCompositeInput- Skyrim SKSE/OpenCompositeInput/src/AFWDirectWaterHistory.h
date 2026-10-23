#pragma once
#include "AFWDirectStereoConstants.h"
#include "AFWCompactWaterHistory.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeFrame.h"

namespace afw_direct {
// Native water temporal history belongs to a physical eye, not to the engine's
// alternating history target. Keep only native produced pixels, never AFW color.
class NativeWaterHistory {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    using Camera=afw_finished_world::Camera;
    struct Control {std::array<float,16> old{},previous{};std::array<float,4> info{};};
    afw_compact_shader::Bytes code_;
    Ptr<ID3D11Texture2D> history_,depth_;Ptr<ID3D11ShaderResourceView> historyView_,depthView_;
    Ptr<ID3D11PixelShader> shader_,savedShader_;Ptr<ID3D11Buffer> control_,savedControl_;
    Ptr<ID3D11ShaderResourceView> savedHistory_,savedDepth_;
    Ptr<ID3D11DeviceContext1> bound_;Ptr<ID3D11Texture2D> output_;
    std::array<Camera,2> cameras_{};std::array<UINT,2> frames_{};
    Camera current_;Control currentControl_{};
    UINT width_=0,height_=0,frame_=0,eye_=0,first_=0,count_=0;
    bool reduced_=false,seen_=false;
    uint64_t applied_=0,reused_=0,copies_=0,rejected_=0,bytes_=0;
    std::string reason_="disabled";
    bool Reject(const char* why){++rejected_;reason_=why;frames_={};return false;}
    static Ptr<ID3D11Texture2D> Texture(ID3D11View* v){Ptr<ID3D11Resource> r;Ptr<ID3D11Texture2D> t;
        if(v)v->GetResource(&r);if(r)r.As(&t);return t;}
public:
    void Enable(afw_compact_shader::Bytes code){code_=std::move(code);reason_="preparing";}
    bool Enabled()const{return !code_.empty();}
    void Begin(UINT frame,UINT eye,bool reduced){
        if(!Enabled())return;
        if(!reduced||!reduced_||frame!=frame_+1)frames_={};
        frame_=frame;eye_=eye;reduced_=reduced;seen_=false;
    }
    bool Prepare(ID3D11DeviceContext* c,ID3D11Texture2D* surfaceDepth,UINT w,UINT h,bool& created){
        created=false;if(!Enabled()||!surfaceDepth)return false;
        if(history_&&historyView_&&depthView_&&shader_&&control_&&width_==w&&height_==h&&depth_.Get()==surfaceDepth)return true;
        frames_={};history_.Reset();historyView_.Reset();depthView_.Reset();shader_.Reset();control_.Reset();
        D3D11_TEXTURE2D_DESC z{};surfaceDepth->GetDesc(&z);
        if(!w||(w&1)||!h||z.Width!=w||z.Height!=h||z.MipLevels!=1||z.ArraySize!=1||z.SampleDesc.Count!=1||
            z.Format!=DXGI_FORMAT_R24G8_TYPELESS||!(z.BindFlags&D3D11_BIND_SHADER_RESOURCE))return Reject("surface_depth_contract");
        Ptr<ID3D11Device> d;c->GetDevice(&d);Ptr<ID3D11Device> owner;surfaceDepth->GetDevice(&owner);if(owner!=d)return Reject("device");
        D3D11_TEXTURE2D_DESC desc{};desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        Ptr<ID3D11RenderTargetView> rt;D3D11_SHADER_RESOURCE_VIEW_DESC zv{};zv.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        zv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;zv.Texture2D.MipLevels=1;
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(Control);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(d->CreateTexture2D(&desc,nullptr,&history_))||FAILED(d->CreateShaderResourceView(history_.Get(),nullptr,&historyView_))||
            FAILED(d->CreateRenderTargetView(history_.Get(),nullptr,&rt))||FAILED(d->CreateShaderResourceView(surfaceDepth,&zv,&depthView_))||
            FAILED(d->CreatePixelShader(code_.data(),code_.size(),nullptr,&shader_))||FAILED(d->CreateBuffer(&bd,nullptr,&control_)))
            return Reject("native_water_history_allocation");
        const float zero[4]{};c->ClearRenderTargetView(rt.Get(),zero);depth_=surfaceDepth;width_=w;height_=h;created=true;return true;
    }
    bool Bind(ID3D11DeviceContext* c,const Constants& constants,const Camera* camera){
        if(!reduced_||!Enabled())return false;
        if(bound_||seen_||!camera||!history_||eye_>1||camera->eye!=eye_||camera->sequence!=frame_)return Reject("frame_or_camera");
        seen_=true;
        // This initial path is full resolution. Do not silently reinterpret
        // DLSS/dynamic-resolution or temporally jittered camera coordinates.
        Ptr<ID3D11DeviceContext1> c1;if(FAILED(c->QueryInterface(IID_PPV_ARGS(&c1))))return Reject("context1");
        Ptr<ID3D11Buffer> cb;UINT first=0,count=0;c1->PSGetConstantBuffers1(12,1,&cb,&first,&count);
        const auto* data=cb?constants.Bytes(cb.Get()):nullptr;
        const size_t start=size_t(first)*16;
        if(!data||count*16<1392||start+1392>data->size())return Reject("frame_upload");
        std::array<float,4> dr{};memcpy(dr.data(),data->data()+start+1360,16);
        for(float x:dr)if(!std::isfinite(x)||std::abs(x-1)>1e-6f)return Reject("dynamic_resolution");
        // Actual render and unjittered VP must agree for depth reprojection.
        for(UINT i=0;i<32;++i){float a=0,b=0;memcpy(&a,data->data()+start+256+i*4,4);memcpy(&b,data->data()+start+384+i*4,4);
            if(!std::isfinite(a)||!std::isfinite(b)||std::abs(a-b)>1e-5f*(1+std::abs(a)))return Reject("jittered_camera");}
        ID3D11RenderTargetView* views[2]{};Ptr<ID3D11DepthStencilView> ds;c->OMGetRenderTargets(2,views,&ds);
        Ptr<ID3D11RenderTargetView> out[2];for(UINT i=0;i<2;++i)out[i].Attach(views[i]);
        output_=Texture(out[1].Get());D3D11_TEXTURE2D_DESC od{};if(output_)output_->GetDesc(&od);
        if(!output_||od.Width!=width_||od.Height!=height_||od.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT||
            !afw_compact_trial::WaterHistory::OutputContract(c,out[1].Get()).value("valid",false))return Reject("history_output");
        if(ds&&Texture(ds.Get())==depth_){D3D11_DEPTH_STENCIL_VIEW_DESC d{};ds->GetDesc(&d);
            if(!(d.Flags&D3D11_DSV_READ_ONLY_DEPTH))return Reject("surface_depth_writable");}
        Control value{};value.info={float(width_/2),float(height_),float(eye_),0};
        const bool ready=frames_[eye_]&&frame_==frames_[eye_]+2;
        if(ready){using namespace afw_finished_world::frame_detail;afw_finished_world::frame_detail::Matrix old{},previous{};
            auto prev=*camera;prev.vp=camera->previousVP;prev.origin=camera->previousOrigin;
            if(!ClipTransform(*camera,cameras_[eye_],old)||!ClipTransform(*camera,prev,previous)||
                !Floats(old,value.old)||!Floats(previous,value.previous))return Reject("camera_transform");
            value.info[3]=2;
        }
        current_=*camera;currentControl_=value;
        UINT classes=0;c->PSGetShader(&savedShader_,nullptr,&classes);if(classes)return Reject("shader_classes");
        c->PSGetShaderResources(1,1,&savedHistory_);c->PSGetShaderResources(15,1,&savedDepth_);
        c1->PSGetConstantBuffers1(10,1,&savedControl_,&first_,&count_);
        c->UpdateSubresource(control_.Get(),0,nullptr,&value,0,0);c->PSSetConstantBuffers(10,1,control_.GetAddressOf());
        c->PSSetShaderResources(1,1,historyView_.GetAddressOf());c->PSSetShaderResources(15,1,depthView_.GetAddressOf());
        c->PSSetShader(shader_.Get(),nullptr,0);bound_=c1;++applied_;if(ready)++reused_;reason_=ready?"same_eye_two_frame_history":"first_real_eye_frame";return true;
    }
    void End(bool produced){
        if(!bound_)return;auto* c=bound_.Get();
        c->PSSetShader(savedShader_.Get(),nullptr,0);c->PSSetShaderResources(1,1,savedHistory_.GetAddressOf());
        c->PSSetShaderResources(15,1,savedDepth_.GetAddressOf());c->PSSetConstantBuffers1(10,1,savedControl_.GetAddressOf(),&first_,&count_);
        if(produced){const D3D11_BOX box{eye_*width_/2,0,0,(eye_+1)*width_/2,height_,1};
            c->CopySubresourceRegion(history_.Get(),0,box.left,0,0,output_.Get(),0,&box);
            frames_[eye_]=frame_;cameras_[eye_]=current_;++copies_;bytes_+=uint64_t(width_/2)*height_*8;
        }else frames_={};
        bound_.Reset();output_.Reset();savedShader_.Reset();savedHistory_.Reset();savedDepth_.Reset();savedControl_.Reset();
    }
    nlohmann::json Evidence()const{return {{"policy","same_physical_eye_native_water"},{"sourceFrame",currentControl_.info[3]==2?frame_-2:0},
        {"age",currentControl_.info[3]},{"currentToHistory",currentControl_.old},{"currentToNativePrevious",currentControl_.previous}};}
    nlohmann::json Report()const{return {{"enabled",Enabled()},{"applied",applied_},{"reused",reused_},{"copies",copies_},
        {"copyBytes",bytes_},{"storageBytes",uint64_t(width_)*height_*8},{"rejected",rejected_},{"reason",reason_},
        {"additionalNativeDraws",0},{"nativePartnerInput",false}};}
};
}
