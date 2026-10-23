#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// Bounded diagnostic inputs, captured at the qualified water blend. Partial
// material color is meaningful only where mask.b is covered. These textures
// never feed rendering, and readback waits until all captured frames finish.
class FinishedWaterEvidence {
    struct Saved {JSON record;std::array<Ptr<ID3D11Texture2D>,4> images;};
    std::vector<Saved> saved_;
    std::array<Ptr<ID3D11Texture2D>,2> refraction_;
    UINT frame_=0,eye_=2,width_=0,height_=0;
    uint64_t generation_=0;
    bool active_=false,keep_=false,captured_=false,refractionRequested_=false,refractionCaptured_=false;
public:
    void Cancel(){saved_.clear();refraction_={};active_=keep_=captured_=refractionRequested_=refractionCaptured_=false;}
    bool Begin(UINT frame,uint64_t generation,UINT eye,UINT width,UINT height,bool keep,bool refraction=false){
        if(active_||!generation||eye>1||!width||!height||uint64_t(width)*height*(refraction?16:8)>512ull*1024*1024)return false;
        frame_=frame;generation_=generation;eye_=eye;width_=width;height_=height;
        active_=true;keep_=keep;captured_=false;refractionRequested_=refraction;refractionCaptured_=false;refraction_={};return true;
    }
    bool WantsRefraction()const{return active_&&keep_&&refractionRequested_&&!refractionCaptured_;}
    // Snapshot the actual owned t1/t7 inputs at the first qualified water
    // material draw, before any output can overwrite them. No shader bindings
    // change and these planes never become renderer inputs.
    bool CaptureRefraction(ID3D11DeviceContext* c,UINT eye,ID3D11Texture2D* color,ID3D11Texture2D* depth,
        ID3D11Texture2D* nativeColor,ID3D11Texture2D* nativeDepth){
        if(!WantsRefraction()||eye!=eye_||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||
            !color||!depth||!nativeColor||!nativeDepth||color==depth||
            color==nativeColor||color==nativeDepth||depth==nativeColor||depth==nativeDepth)return false;
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        std::array<Ptr<ID3D11Texture2D>,2> next;
        const std::array<ID3D11Texture2D*,2> sources{color,depth};
        for(UINT i=0;i<2;++i){
            D3D11_TEXTURE2D_DESC d{};sources[i]->GetDesc(&d);Ptr<ID3D11Device> owner;sources[i]->GetDevice(&owner);
            if(owner!=device||d.Width!=width_||d.Height!=height_||d.MipLevels!=1||d.ArraySize!=1||
                d.SampleDesc.Count!=1||d.SampleDesc.Quality||d.Usage!=D3D11_USAGE_DEFAULT||d.CPUAccessFlags||d.MiscFlags||
                (d.BindFlags&D3D11_BIND_DEPTH_STENCIL)||d.Format!=(i?DXGI_FORMAT_R24G8_TYPELESS:DXGI_FORMAT_R11G11B10_FLOAT))return false;
            d.BindFlags=0;if(FAILED(device->CreateTexture2D(&d,nullptr,&next[i])))return false;
        }
        for(UINT i=0;i<2;++i)c->CopyResource(next[i].Get(),sources[i]);
        refraction_=std::move(next);refractionCaptured_=true;return true;
    }
    bool Capture(ID3D11DeviceContext* c,UINT eye,ID3D11Texture2D* color,ID3D11Texture2D* mask,
        ID3D11Texture2D* nativeColor,ID3D11Texture2D* nativeMask){
        if(!active_||eye!=eye_)return false;
        if(!keep_)return true;
        if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||captured_||saved_.size()>=2||
            (refractionRequested_&&!refractionCaptured_)||
            !color||!mask||!nativeColor||!nativeMask||color==mask||color==nativeColor||mask==nativeMask)return false;
        Ptr<ID3D11Device> device;c->GetDevice(&device);Saved next;
        const std::array<ID3D11Texture2D*,2> sources{color,mask};
        for(UINT i=0;i<2;++i){
            D3D11_TEXTURE2D_DESC d{};sources[i]->GetDesc(&d);Ptr<ID3D11Device> owner;sources[i]->GetDevice(&owner);
            if(owner!=device||d.Width!=width_||d.Height!=height_||d.MipLevels!=1||d.ArraySize!=1||
                d.SampleDesc.Count!=1||d.SampleDesc.Quality||d.Usage!=D3D11_USAGE_DEFAULT||d.CPUAccessFlags||d.MiscFlags||
                d.Format!=(i?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_R11G11B10_FLOAT))return false;
            d.BindFlags=0;if(FAILED(device->CreateTexture2D(&d,nullptr,&next.images[i])))return false;
        }
        for(UINT i=0;i<2;++i)c->CopyResource(next.images[i].Get(),sources[i]);
        for(UINT i=0;i<2;++i)next.images[2+i]=std::move(refraction_[i]);
        captured_=true;next.record=Report();saved_.push_back(std::move(next));return true;
    }
    JSON Report()const{return {{"event","finished_water_evidence"},{"frame",frame_},{"generation",generation_},
        {"eye",eye_},{"width",width_},{"height",height_},{"requested",keep_},{"captured",captured_},
        {"source","private_material_before_water_blend"},{"coverageChannel",2},{"coverageThreshold",0.0001},
        {"nativeInputs",0},{"renderingChanged",false},{"readbackDeferred",true},
        {"refractionRequested",refractionRequested_},{"refractionCaptured",refractionCaptured_},
        {"refractionSource","owned_water_material_t1_t7"},
        {"diagnosticCopyBytes",uint64_t(width_)*height_*8*(unsigned(captured_)+unsigned(refractionCaptured_))}};}
    JSON Finish(){if(!active_||(keep_&&(!captured_||(refractionRequested_&&!refractionCaptured_))))throw std::runtime_error("finished_water_evidence_incomplete");
        auto result=Report();active_=false;return result;}
    JSON SavePending(ID3D11DeviceContext* c,const std::filesystem::path& directory,UINT afterFrame){
        if(!c||active_)throw std::runtime_error("finished_water_evidence_save_state");
        std::filesystem::create_directories(directory);JSON events=JSON::array();Ptr<ID3D11Device> device;c->GetDevice(&device);
        constexpr const char* names[]{"material","coverage","refraction","opaque-depth"};
        for(auto& saved:saved_){JSON planes=JSON::array();
            for(UINT i=0;i<4;++i){if(!saved.images[i])continue;D3D11_TEXTURE2D_DESC d{};saved.images[i]->GetDesc(&d);
                d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
                Ptr<ID3D11Texture2D> staging;if(FAILED(device->CreateTexture2D(&d,nullptr,&staging)))throw std::runtime_error("finished_water_evidence_staging");
                c->CopyResource(staging.Get(),saved.images[i].Get());D3D11_MAPPED_SUBRESOURCE m{};
                if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)))throw std::runtime_error("finished_water_evidence_map");
                Bytes bytes(size_t(d.Width)*d.Height*4);
                for(UINT y=0;y<d.Height;++y)memcpy(bytes.data()+size_t(y)*d.Width*4,static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch,size_t(d.Width)*4);
                c->Unmap(staging.Get(),0);Digest hash{};
                if(!afw_compact_shader::Hash(bytes,hash))throw std::runtime_error("finished_water_evidence_hash");
                const auto filename=std::to_string(saved.record.at("frame").get<UINT>())+"-eye"+
                    std::to_string(saved.record.at("eye").get<UINT>())+"-"+names[i]+".bin";
                std::ofstream file(directory/filename,std::ios::binary);file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());file.close();
                if(!file)throw std::runtime_error("finished_water_evidence_write");
                planes.push_back({{"plane",names[i]},{"file",filename},{"format",UINT(d.Format)},
                    {"width",d.Width},{"height",d.Height},{"bytes",bytes.size()},{"sha256",afw_compact_shader::Hex(hash)}});
            }
            auto event=saved.record;event["event"]="finished_water_evidence_files";event["afterCaptureFrame"]=afterFrame;
            event["planes"]=std::move(planes);events.push_back(std::move(event));
        }saved_.clear();return events;
    }
};
}
