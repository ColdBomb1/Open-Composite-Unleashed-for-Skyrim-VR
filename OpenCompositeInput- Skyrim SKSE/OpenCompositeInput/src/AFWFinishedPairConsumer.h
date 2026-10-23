#pragma once
#include "AFWGpuWorkObserver.h"
#include "AFWFinishedFramePair.h"

namespace afw_compact_trial {
// A submission-boundary validator of the completed images. Reference copies
// are optional diagnostics; pair routing uses the original completed images.
class FinishedPairConsumer {
    Ptr<ID3D11DeviceContext> context_;
    std::array<Ptr<ID3D11Texture2D>,2> source_,copied_,native_,boundary_;
    FinishedFrameOutput::Lease sourceLease_;
    UINT frame_=0,control_=0,sourceEye_=2,width_=0,height_=0,mask_=0,pending_=2;
    bool armed_=false,keep_=false,observe_=true;
    UINT observationAllocations_=0,observationCopies_=0;
    std::vector<JSON> receipts_;
    struct Saved{UINT frame,control,sourceEye;std::array<Ptr<ID3D11Texture2D>,2> images,native,boundary;};
    std::vector<Saved> saved_;
    static bool SameDevice(ID3D11DeviceContext* c,ID3D11Texture2D* t){
        Ptr<ID3D11Device>a,b;if(c)c->GetDevice(&a);if(t)t->GetDevice(&b);return a&&a==b;
    }
    static bool Color(DXGI_FORMAT f){return afw_compact_present::EncodedRGBA(f)||f==DXGI_FORMAT_R8G8B8A8_TYPELESS;}
    Ptr<ID3D11Texture2D> Empty(ID3D11DeviceContext* c,UINT w,UINT h){
        Ptr<ID3D11Device>d;c->GetDevice(&d);D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        Ptr<ID3D11Texture2D>t;if(FAILED(d->CreateTexture2D(&td,nullptr,&t)))throw std::runtime_error("submit_consumer_allocation");++observationAllocations_;return t;
    }
public:
    bool Armed()const{return armed_;}
    bool Complete()const{return armed_&&mask_==3&&pending_==2;}
    void Reset(){context_.Reset();sourceLease_.reset();source_={};copied_={};native_={};boundary_={};frame_=control_=width_=height_=mask_=0;sourceEye_=pending_=2;armed_=keep_=false;observe_=true;observationAllocations_=observationCopies_=0;receipts_.clear();saved_.clear();}
    bool Arm(ID3D11DeviceContext* c,UINT frame,UINT control,UINT eye,ID3D11Texture2D* left,ID3D11Texture2D* right,bool keep,ID3D11Texture2D* nativeBoundary=nullptr,FinishedFrameOutput::Lease sourceLease={},bool observe=true){
        if((armed_&&!Complete())||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||eye>1||left==right||(keep&&!observe))return false;
        std::array<ID3D11Texture2D*,2> sources{left,right};D3D11_TEXTURE2D_DESC first{};
        for(UINT i=0;i<2;++i){if(!SameDevice(c,sources[i]))return false;D3D11_TEXTURE2D_DESC td{};sources[i]->GetDesc(&td);
            if(!afw_compact_present::EncodedRGBA(td.Format)||td.MipLevels!=1||td.ArraySize!=1||td.SampleDesc.Count!=1||td.SampleDesc.Quality||td.Usage!=D3D11_USAGE_DEFAULT)return false;
            if(i==0)first=td;else if(td.Width!=first.Width||td.Height!=first.Height)return false;}
        if(nativeBoundary){
            D3D11_TEXTURE2D_DESC td{};nativeBoundary->GetDesc(&td);
            if(!SameDevice(c,nativeBoundary)||!Color(td.Format)||td.Width!=first.Width*2||td.Height!=first.Height||
                td.MipLevels!=1||td.ArraySize!=1||td.SampleDesc.Count!=1||td.SampleDesc.Quality||td.Usage!=D3D11_USAGE_DEFAULT)return false;
        }
        context_=c;frame_=frame;control_=control;sourceEye_=eye;width_=first.Width;height_=first.Height;mask_=0;pending_=2;keep_=keep;observe_=observe;receipts_.clear();copied_={};native_={};boundary_={};
        observationAllocations_=observationCopies_=0;
        sourceLease_=std::move(sourceLease);
        for(UINT i=0;i<2;++i){source_[i]=sources[i];if(observe_){copied_[i]=Empty(c,width_,height_);native_[i]=Empty(c,width_,height_);}}
        if(observe_&&nativeBoundary)for(UINT i=0;i<2;++i){
            afw_gpu_replay::DiagnosticScope diagnostic;
            boundary_[i]=Empty(c,width_,height_);const D3D11_BOX box{i*width_,0,0,(i+1)*width_,height_,1};
            c->CopySubresourceRegion(boundary_[i].Get(),0,0,0,0,nativeBoundary,0,&box);++observationCopies_;
        }
        armed_=true;return true;
    }
    bool Before(ID3D11DeviceContext* c,UINT frame,UINT control,UINT eye,ID3D11Texture2D* submitted,const D3D11_BOX& box,bool flip){
        if(!armed_||context_.Get()!=c||frame!=frame_||control!=control_||eye>1||pending_!=2||mask_!=(eye?1u:0u)||flip||!SameDevice(c,submitted))return false;
        D3D11_TEXTURE2D_DESC td{};submitted->GetDesc(&td);
        if(!Color(td.Format)||td.MipLevels!=1||td.ArraySize!=1||td.SampleDesc.Count!=1||td.SampleDesc.Quality||td.Usage!=D3D11_USAGE_DEFAULT||
            box.front||box.back!=1||box.right>td.Width||box.bottom>td.Height||box.left>=box.right||box.top>=box.bottom||
            box.right-box.left!=width_||box.bottom-box.top!=height_)return false;
        // Both packed stereo and separate per-eye native images are supported;
        // cropping an arbitrary interior rectangle is not a submission witness.
        if(box.top||td.Height!=height_||!((td.Width==width_&&box.left==0)||
            (td.Width==width_*2&&box.left==eye*width_)))return false;
        for(UINT i=0;i<2;++i)if(submitted==copied_[i].Get()||submitted==native_[i].Get())return false;
        if(observe_){afw_gpu_replay::DiagnosticScope diagnostic;c->CopyResource(copied_[eye].Get(),source_[eye].Get());
            c->CopySubresourceRegion(native_[eye].Get(),0,0,0,0,submitted,0,&box);observationCopies_+=2;}
        pending_=eye;
        receipts_.push_back({{"event","finished_pair_submit_eye"},{"frame",frame_},{"control",control_},{"eye",eye},
            {"sourceEye",sourceEye_},{"width",width_},{"height",height_},{"nativeWidth",td.Width},{"nativeHeight",td.Height},
            {"nativeFormat",td.Format},{"box",{box.left,box.top,box.right,box.bottom}},
            {"nativeBoundaryReference",bool(boundary_[eye])},{"copiedBeforeNativeSubmit",observe_},{"argumentsUnchanged",true},{"nativeResult",nullptr},
            {"observationCopies",observe_},{"observationTextureAllocations",observationAllocations_},{"observationCopyCommands",observationCopies_},
            {"displayed",false},{"xrProjectionValidated",false},{"performanceMeasured",false}});
        return true;
    }
    bool After(ID3D11DeviceContext* c,UINT frame,UINT control,UINT eye,int result,bool forwarded=false){
        if(!armed_||context_.Get()!=c||frame!=frame_||control!=control_||eye>1||pending_!=eye||result!=0)return false;
        receipts_.back()["nativeResult"]=result;
        receipts_.back()["argumentsUnchanged"]=!forwarded;
        receipts_.back()["submittedPrivatePair"]=forwarded;
        receipts_.back()["runtimeProjectionMatched"]=forwarded;
        mask_|=1u<<eye;pending_=2;
        if(Complete()&&keep_){if(saved_.size()>=2)throw std::runtime_error("submit_consumer_save_limit");saved_.push_back({frame_,control_,sourceEye_,copied_,native_,boundary_});}
        return true;
    }
    const std::vector<JSON>& Receipts()const{return receipts_;}
    JSON Observation()const{return {{"enabled",observe_},{"textureAllocations",observationAllocations_},{"copyCommands",observationCopies_}};}
    ID3D11Texture2D* Copy(UINT eye)const{return Complete()&&eye<2?copied_[eye].Get():nullptr;}
    ID3D11Texture2D* Native(UINT eye)const{return Complete()&&eye<2?native_[eye].Get():nullptr;}
    ID3D11Texture2D* Boundary(UINT eye)const{return Complete()&&eye<2?boundary_[eye].Get():nullptr;}
    void Close(){if(!Complete())throw std::runtime_error("submit_consumer_incomplete");armed_=false;sourceLease_.reset();source_={};context_.Reset();}
    JSON SavePending(ID3D11DeviceContext* c,const std::filesystem::path& folder,UINT afterFrame){
        std::filesystem::create_directories(folder);JSON rows=JSON::array();
        for(auto& saved:saved_){JSON planes=JSON::array();
            for(UINT eye=0;eye<2;++eye)for(UINT kind=0;kind<(saved.boundary[eye]?3u:2u);++kind){auto* image=(kind==2?saved.boundary:kind?saved.native:saved.images)[eye].Get();
                D3D11_TEXTURE2D_DESC td{};image->GetDesc(&td);const UINT w=td.Width,h=td.Height;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
                Ptr<ID3D11Device>d;c->GetDevice(&d);Ptr<ID3D11Texture2D>read;if(FAILED(d->CreateTexture2D(&td,nullptr,&read)))throw std::runtime_error("submit_consumer_staging");
                c->CopyResource(read.Get(),image);D3D11_MAPPED_SUBRESOURCE m{};if(FAILED(c->Map(read.Get(),0,D3D11_MAP_READ,0,&m)))throw std::runtime_error("submit_consumer_map");
                Bytes bytes(size_t(w)*h*4);for(UINT y=0;y<h;++y)memcpy(bytes.data()+size_t(y)*w*4,static_cast<uint8_t*>(m.pData)+size_t(y)*m.RowPitch,size_t(w)*4);c->Unmap(read.Get(),0);
                Digest hash{};if(!afw_compact_shader::Hash(bytes,hash))throw std::runtime_error("submit_consumer_hash");
                std::string role=kind==2?"native_boundary":kind?"native":"pair",name=std::to_string(saved.frame)+"-eye"+std::to_string(eye)+"-"+role+".bin";
                std::ofstream out(folder/name,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();if(!out)throw std::runtime_error("submit_consumer_write");
                planes.push_back({{"eye",eye},{"role",role},{"file",name},{"width",w},{"height",h},{"bytes",bytes.size()},{"sha256",afw_compact_shader::Hex(hash)}});
            }
            rows.push_back({{"event","finished_pair_submit_files"},{"frame",saved.frame},{"control",saved.control},{"sourceEye",saved.sourceEye},
                {"afterCaptureFrame",afterFrame},{"planes",planes},{"displayed",false},{"performanceMeasured",false}});
        }saved_.clear();return rows;
    }
};
}
