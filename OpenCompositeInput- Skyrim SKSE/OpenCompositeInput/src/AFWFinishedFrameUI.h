#pragma once
#include "AFWRetainedUIDraw.h"
#include "AFWFinishedFrameOutput.h"

namespace afw_compact_trial {
// UI shading runs after reconstruction, against the reconstructed target
// depth. The diagnostic real-eye replay independently checks retained state.
class FinishedFrameUI {
    std::array<Bytes,3> codes_;
    std::vector<std::unique_ptr<RetainedUIDraw>> draws_;
    Ptr<ID3D11Texture2D> nativeUI_;
    std::array<float,4> clear_{};
    bool enabled_=false,clearSeen_=false,ready_=false,valid_=false;
    UINT width_=0,height_=0,frame_=0,realEye_=2;uint64_t generation_=0,copyBytes_=0;
    Ptr<ID3D11DeviceContext1> c_;Ptr<ID3DDeviceContextState> state_;
    Ptr<ID3D11VertexShader> depthVertex_;Ptr<ID3D11PixelShader> depthPixel_;
    Ptr<ID3D11ComputeShader> compose_;
    Ptr<ID3D11Buffer> origin_;
    Ptr<ID3D11Texture2D> depth_;Ptr<ID3D11DepthStencilView> dsv_;
    Ptr<ID3D11DepthStencilState> depthWrite_;Ptr<ID3D11RasterizerState> raster_;
    // One atlas retains the native pixel origin. Only one half is rasterized
    // per replay; the other replay is a diagnostic source-eye control.
    Ptr<ID3D11Texture2D> ui_;
    Ptr<ID3D11RenderTargetView> rtv_;
    Ptr<ID3D11ShaderResourceView> srv_;
    Ptr<ID3D11Texture2D> result_;Ptr<ID3D11ShaderResourceView> resultView_;Ptr<ID3D11UnorderedAccessView> resultOutput_;
    struct Saved {JSON record;std::array<Ptr<ID3D11Texture2D>,3> images;};
    std::vector<Saved> saved_;
    void Origin(UINT eye){const std::array<UINT,4> offset{eye*width_,0,0,0};c_->UpdateSubresource(origin_.Get(),0,nullptr,offset.data(),0,0);}
    void Render(UINT eye,ID3D11ShaderResourceView* depth){
        c_->ClearState();Origin(eye);c_->PSSetConstantBuffers(0,1,origin_.GetAddressOf());
        c_->OMSetRenderTargets(0,nullptr,dsv_.Get());c_->OMSetDepthStencilState(depthWrite_.Get(),0);c_->RSSetState(raster_.Get());
        D3D11_VIEWPORT viewport{float(eye*width_),0,float(width_),float(height_),0,1};c_->RSSetViewports(1,&viewport);
        c_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c_->VSSetShader(depthVertex_.Get(),nullptr,0);c_->PSSetShader(depthPixel_.Get(),nullptr,0);
        c_->PSSetShaderResources(0,1,&depth);c_->Draw(3,0);c_->ClearState();
        for(auto& draw:draws_){c_->ClearState();c_->OMSetRenderTargets(1,rtv_.GetAddressOf(),dsv_.Get());draw->Replay(c_.Get(),eye,width_,height_);}
        c_->ClearState();
    }
    void CheckView(ID3D11ShaderResourceView* view,bool depth)const{
        if(!view)throw std::runtime_error("ui_source_missing");Ptr<ID3D11Device> owner,device;view->GetDevice(&owner);c_->GetDevice(&device);
        if(owner!=device)throw std::runtime_error("ui_source_device");
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};view->GetDesc(&sv);
        if(sv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||sv.Texture2D.MipLevels!=1||sv.Texture2D.MostDetailedMip||
            (depth?(sv.Format!=DXGI_FORMAT_R32_FLOAT&&sv.Format!=DXGI_FORMAT_R24_UNORM_X8_TYPELESS):sv.Format!=DXGI_FORMAT_R8G8B8A8_UNORM))throw std::runtime_error("ui_source_view");
        Ptr<ID3D11Resource> r;view->GetResource(&r);if(r.Get()==result_.Get()||r.Get()==ui_.Get()||r.Get()==depth_.Get())throw std::runtime_error("ui_source_alias");
        Ptr<ID3D11Texture2D> t;if(FAILED(r.As(&t)))throw std::runtime_error("ui_source_dimension");D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);
        if(td.Width!=width_||td.Height!=height_||td.SampleDesc.Count!=1||td.MipLevels!=1||td.ArraySize!=1)throw std::runtime_error("ui_source_extent");
    }
public:
    void Enable(std::array<Bytes,3> codes){codes_=std::move(codes);enabled_=true;}
    bool Enabled()const{return enabled_;}
    void Reset(){draws_.clear();nativeUI_.Reset();saved_.clear();ui_.Reset();rtv_.Reset();srv_.Reset();depth_.Reset();dsv_.Reset();result_.Reset();resultView_.Reset();resultOutput_.Reset();
        c_.Reset();state_.Reset();depthVertex_.Reset();depthPixel_.Reset();compose_.Reset();origin_.Reset();depthWrite_.Reset();raster_.Reset();width_=height_=0;ready_=valid_=false;}
    bool Prepare(ID3D11DeviceContext* c,UINT w,UINT h){
        if(ready_&&w==width_&&h==height_)return true;Reset();if(!enabled_||!c||w<2||h<2||w>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION/2||h>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)return false;
        Ptr<ID3D11Device> d;c->GetDevice(&d);Ptr<ID3D11Device1> d1;if(FAILED(d.As(&d1))||FAILED(c->QueryInterface(IID_PPV_ARGS(&c_))))return false;
        const auto level=d->GetFeatureLevel();if(FAILED(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&state_)))return false;
        if(FAILED(d->CreateVertexShader(codes_[0].data(),codes_[0].size(),nullptr,&depthVertex_))||FAILED(d->CreatePixelShader(codes_[1].data(),codes_[1].size(),nullptr,&depthPixel_))||
            FAILED(d->CreateComputeShader(codes_[2].data(),codes_[2].size(),nullptr,&compose_)))return false;
        D3D11_BUFFER_DESC cb{};cb.ByteWidth=16;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;if(FAILED(d->CreateBuffer(&cb,nullptr,&origin_)))return false;
        D3D11_TEXTURE2D_DESC td{};td.Width=w*2;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(d->CreateTexture2D(&td,nullptr,&ui_))||FAILED(d->CreateRenderTargetView(ui_.Get(),nullptr,&rtv_))||FAILED(d->CreateShaderResourceView(ui_.Get(),nullptr,&srv_)))return false;
        td.Width=w;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        if(FAILED(d->CreateTexture2D(&td,nullptr,&result_))||FAILED(d->CreateShaderResourceView(result_.Get(),nullptr,&resultView_))||FAILED(d->CreateUnorderedAccessView(result_.Get(),nullptr,&resultOutput_)))return false;
        td.Width=w*2;td.Format=DXGI_FORMAT_R32_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_D32_FLOAT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;dd.DepthFunc=D3D11_COMPARISON_ALWAYS;
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
        if(FAILED(d->CreateTexture2D(&td,nullptr,&depth_))||FAILED(d->CreateDepthStencilView(depth_.Get(),&vd,&dsv_))||
            FAILED(d->CreateDepthStencilState(&dd,&depthWrite_))||FAILED(d->CreateRasterizerState(&rd,&raster_)))return false;
        width_=w;height_=h;ready_=true;return true;
    }
    void Begin(std::span<const afw_native_targets::Slot> slots,UINT frame,uint64_t generation,UINT eye){
        draws_.clear();nativeUI_.Reset();clearSeen_=valid_=false;copyBytes_=0;frame_=frame;generation_=generation;realEye_=eye;
        if(!ready_||eye>1)throw std::runtime_error("ui_begin");
        for(const auto& slot:slots)if(slot.kind==afw_native_targets::Kind::Color&&slot.id==14)nativeUI_=slot.texture;
        if(!nativeUI_)throw std::runtime_error("ui_target_unobserved");
    }
    void Operation(const afw_native_resource::Operation& op){
        if(!nativeUI_)return;Ptr<ID3D11Resource> target=op.destination;if(op.view)op.view->GetResource(&target);
        if(target.Get()!=nativeUI_.Get())return;
        if(op.kind==afw_native_resource::Kind::ClearColor&&op.data){
            memcpy(clear_.data(),op.data,16);for(float f:clear_)if(!std::isfinite(f))throw std::runtime_error("ui_clear_nonfinite");
            draws_.clear();copyBytes_=0;clearSeen_=true;
        }
    }
    void Capture(ID3D11DeviceContext* c,const Program& vertex,const Bytes& pixel,const JSON& state,const JSON& command,const UploadReader& reader){
        if(!clearSeen_||draws_.size()>=16)throw std::runtime_error("ui_capture_sequence");
        auto draw=std::make_unique<RetainedUIDraw>();draw->Capture(c,vertex,pixel,state,command,reader,width_*2,height_,generation_);
        copyBytes_+=draw->SnapshotBytes();if(copyBytes_>320ull*1024*1024)throw std::runtime_error("ui_frame_snapshot_budget");draws_.push_back(std::move(draw));
    }
    JSON Complete(ID3D11DeviceContext* c,const FinishedFrameOutput& source,ID3D11ShaderResourceView* color,ID3D11ShaderResourceView* depth,bool keep){
        valid_=false;auto record=source.Report();if(!ready_||!clearSeen_||record.at("frame")!=frame_||record.at("generation")!=generation_||record.at("eye")!=realEye_)throw std::runtime_error("ui_frame_identity");
        auto* sourceDepth=source.View(2,frame_,generation_);CheckView(sourceDepth,true);CheckView(color,false);CheckView(depth,true);
        Ptr<ID3DDeviceContextState> previous;c_->SwapDeviceContextState(state_.Get(),&previous);
        struct Restore{ID3D11DeviceContext1* c;Ptr<ID3DDeviceContextState> state;~Restore(){c->ClearState();c->SwapDeviceContextState(state.Get(),nullptr);}} restore{c_.Get(),previous};
        c_->ClearState();c_->ClearRenderTargetView(rtv_.Get(),clear_.data());
        Render(realEye_,sourceDepth);Render(1-realEye_,depth);
        Origin(1-realEye_);c_->CSSetConstantBuffers(0,1,origin_.GetAddressOf());
        ID3D11ShaderResourceView* inputs[]{color,srv_.Get()};c_->CSSetShaderResources(0,2,inputs);c_->CSSetUnorderedAccessViews(0,1,resultOutput_.GetAddressOf(),nullptr);c_->CSSetShader(compose_.Get(),nullptr,0);
        c_->Dispatch((width_+7)/8,(height_+7)/8,1);c_->ClearState();
        JSON result={{"event","finished_frame_ui"},{"frame",frame_},{"generation",generation_},{"sourceEye",realEye_},{"targetEye",1-realEye_},
            {"width",width_},{"height",height_},{"draws",draws_.size()},{"retainedInputBytes",copyBytes_},{"ready",true},{"nativeTargetInputs",0},
            {"currentTargetUI",true},{"nativeRasterCoordinates",true},{"rasterWidth",width_*2},{"shadedEyesPerReplay",1},
            {"worldPostProcessingAfterWarp",false},{"referenceRealEyeUIDraws",draws_.size()},{"filesPending",keep},{"displayed",false},{"performanceMeasured",false}};
        if(keep){if(saved_.size()>=2)throw std::runtime_error("ui_save_limit");Saved saved{result,{}};Ptr<ID3D11Device> d;c->GetDevice(&d);
            for(UINT i=0;i<3;++i){D3D11_TEXTURE2D_DESC td{};result_->GetDesc(&td);td.BindFlags=0;
                if(FAILED(d->CreateTexture2D(&td,nullptr,&saved.images[i])))throw std::runtime_error("ui_snapshot");
                if(i<2){const UINT eye=i?1-realEye_:realEye_;D3D11_BOX box{eye*width_,0,0,(eye+1)*width_,height_,1};
                    c->CopySubresourceRegion(saved.images[i].Get(),0,0,0,0,ui_.Get(),0,&box);}
                else c->CopyResource(saved.images[i].Get(),result_.Get());}saved_.push_back(std::move(saved));}
        valid_=true;return result;
    }
    ID3D11ShaderResourceView* Result()const{return valid_?resultView_.Get():nullptr;}
    bool Matches(UINT frame,uint64_t generation,UINT sourceEye,UINT width,UINT height)const{
        return valid_&&frame_==frame&&generation_==generation&&realEye_==sourceEye&&width_==width&&height_==height;
    }
    JSON SavePending(ID3D11DeviceContext* c,const std::filesystem::path& folder,UINT afterFrame){
        std::filesystem::create_directories(folder);Ptr<ID3D11Device> d;c->GetDevice(&d);JSON events=JSON::array();const char* names[]{"source-control","target-ui","final"};
        for(auto& saved:saved_){JSON files=JSON::array();for(UINT i=0;i<3;++i){D3D11_TEXTURE2D_DESC td{};saved.images[i]->GetDesc(&td);td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            Ptr<ID3D11Texture2D> readback;if(FAILED(d->CreateTexture2D(&td,nullptr,&readback)))throw std::runtime_error("ui_readback");c->CopyResource(readback.Get(),saved.images[i].Get());D3D11_MAPPED_SUBRESOURCE m{};
            if(FAILED(c->Map(readback.Get(),0,D3D11_MAP_READ,0,&m)))throw std::runtime_error("ui_map");Bytes bytes(size_t(width_)*height_*4);
            for(UINT y=0;y<height_;++y)memcpy(bytes.data()+size_t(y)*width_*4,static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch,size_t(width_)*4);c->Unmap(readback.Get(),0);
            Digest hash{};if(!afw_compact_shader::Hash(bytes,hash))throw std::runtime_error("ui_hash");const auto name=std::to_string(saved.record.at("frame").get<UINT>())+"-"+names[i]+".bin";
            std::ofstream file(folder/name,std::ios::binary);file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());file.close();if(!file)throw std::runtime_error("ui_write");
            files.push_back({{"plane",names[i]},{"file",name},{"bytes",bytes.size()},{"sha256",afw_compact_shader::Hex(hash)},{"format",28},{"width",width_},{"height",height_}});
        }auto row=saved.record;row["event"]="finished_frame_ui_files";row["afterCaptureFrame"]=afterFrame;row["planes"]=files;events.push_back(row);}saved_.clear();return events;
    }
};
}
