#pragma once
#include "AFWCompactShaderBank.h"
#include "AFWDirectStereoConstants.h"
#include "AFWDirectWaterMaterialEvidence.h"
#include <deque>
#include <future>
#include <chrono>
#include <fstream>

namespace afw_direct {
// Opt-in upstream evidence only. Read the actual retained-eye inputs/outputs;
// never replace a shader, upload a constant, or write a game-owned texture.
// Eight consecutive frames in each native/reduced/native window preserve eye
// and history-buffer alternation. Small raw crops retain high-frequency grain.
class SourceEvidence {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    using JSON=nlohmann::json;
    struct Plane {Ptr<ID3D11Texture2D> staging;JSON meta;std::vector<uint8_t> bytes;};
    struct Bundle {JSON meta;std::filesystem::path folder;std::vector<Plane> planes;Ptr<ID3D11Query> ready;size_t next=0;uint64_t bytes=0;};
    std::filesystem::path root_;std::string failure_;std::unique_ptr<Bundle> active_;
    std::deque<Bundle> pending_;std::future<JSON> writer_;JSON completed_=JSON::array();
    std::array<unsigned,6> queued_{};unsigned frame_=0,eye_=0,phase_=99;
    uint64_t total_=0;bool water_=false,after_=false;
    bool offcenterWater_=false;
    WaterMaterialEvidence material_;
    bool materialFrame_=false;
    // D3D11 requires a full subresource copy out of a depth-stencil allocation
    // before cropping. These diagnostic-only copies never replace game inputs.
    std::array<Ptr<ID3D11Texture2D>,2> depthCopies_;
    uint64_t Limit()const{return (material_.Enabled()?768ull:offcenterWater_?512ull:384ull)*1024*1024;}
    static UINT PixelBytes(DXGI_FORMAT f){switch(f){
        case DXGI_FORMAT_R16G16B16A16_FLOAT:return 8;
        case DXGI_FORMAT_R32G32B32A32_FLOAT:return 16;
        case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R11G11B10_FLOAT:case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R32_FLOAT:case DXGI_FORMAT_R24G8_TYPELESS:return 4;
        default:return 0;}}
    void Add(ID3D11DeviceContext* c,const char* name,ID3D11Texture2D* source,UINT viewFormat=0){
        if(!source)throw std::runtime_error("source_evidence_missing_image");
        D3D11_TEXTURE2D_DESC d{};source->GetDesc(&d);const auto bpp=PixelBytes(d.Format);
        if(!bpp||d.Width<2||(d.Width&1)||!d.Height||d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||
            (d.BindFlags&D3D11_BIND_DEPTH_STENCIL))throw std::runtime_error("source_evidence_image_contract");
        Ptr<ID3D11Device> device;c->GetDevice(&device);Ptr<ID3D11Device> owner;source->GetDevice(&owner);
        if(owner!=device)throw std::runtime_error("source_evidence_device");
        const UINT regions=offcenterWater_?1:3;
        for(UINT region=0;region<regions;++region){
            const auto box=Crop(d.Width,d.Height,eye_,region,offcenterWater_);
            const UINT x=box.left,y=box.top,w=box.right-box.left,h=box.bottom-box.top;
            const uint64_t bytes=uint64_t(w)*h*bpp;
            if(total_+active_->bytes+bytes>Limit())throw std::runtime_error("source_evidence_budget");
            Plane p;const auto label=std::string(name)+"-"+std::to_string(region);
            p.meta={{"name",label},{"file",label+".bin"},{"region",region},{"width",w},{"height",h},
                {"x",x},{"y",y},{"sourceWidth",d.Width},{"sourceHeight",d.Height},{"format",UINT(d.Format)},
                {"viewFormat",viewFormat?viewFormat:UINT(d.Format)},{"bytesPerPixel",bpp},{"bytes",bytes}};
            auto sd=d;sd.Width=w;sd.Height=h;sd.BindFlags=sd.MiscFlags=0;
            sd.Usage=D3D11_USAGE_STAGING;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(device->CreateTexture2D(&sd,nullptr,&p.staging)))throw std::runtime_error("source_evidence_staging");
            c->CopySubresourceRegion(p.staging.Get(),0,0,0,0,source,0,&box);
            active_->bytes+=bytes;active_->planes.push_back(std::move(p));
        }
    }
    void Depth(ID3D11DeviceContext* c,const char* name,ID3D11Texture2D* source,UINT bank){
        if(!source||bank>=depthCopies_.size())throw std::runtime_error("source_evidence_depth_missing");
        D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);
        if(desc.Format!=DXGI_FORMAT_R24G8_TYPELESS||desc.MipLevels!=1||desc.ArraySize!=1||desc.SampleDesc.Count!=1)
            throw std::runtime_error("source_evidence_depth_contract");
        if(!(desc.BindFlags&D3D11_BIND_DEPTH_STENCIL)){Add(c,name,source,UINT(DXGI_FORMAT_R24_UNORM_X8_TYPELESS));return;}
        auto& copy=depthCopies_[bank];D3D11_TEXTURE2D_DESC allocated{};if(copy)copy->GetDesc(&allocated);
        if(!copy||allocated.Width!=desc.Width||allocated.Height!=desc.Height){
            copy.Reset();desc.BindFlags=desc.CPUAccessFlags=desc.MiscFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
            Ptr<ID3D11Device> d;c->GetDevice(&d);
            if(FAILED(d->CreateTexture2D(&desc,nullptr,&copy)))throw std::runtime_error("source_evidence_depth_copy");
        }
        c->CopyResource(copy.Get(),source);Add(c,name,copy.Get(),UINT(DXGI_FORMAT_R24_UNORM_X8_TYPELESS));
    }
    static Ptr<ID3D11Texture2D> Texture(ID3D11View* v){Ptr<ID3D11Resource> r;Ptr<ID3D11Texture2D> t;
        if(v)v->GetResource(&r);if(r)r.As(&t);return t;}
    void Input(ID3D11DeviceContext* c,UINT slot,const char* name){
        Ptr<ID3D11ShaderResourceView> v;c->PSGetShaderResources(slot,1,&v);D3D11_SHADER_RESOURCE_VIEW_DESC d{};
        if(!v)throw std::runtime_error("source_evidence_missing_input");v->GetDesc(&d);
        if(d.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||d.Texture2D.MostDetailedMip||d.Texture2D.MipLevels!=1)
            throw std::runtime_error("source_evidence_input_view");
        auto t=Texture(v.Get());Add(c,name,t.Get(),UINT(d.Format));
    }
    void Output(ID3D11DeviceContext* c){
        ID3D11RenderTargetView* raw[2]{};c->OMGetRenderTargets(2,raw,nullptr);
        Ptr<ID3D11RenderTargetView> v[2];for(UINT i=0;i<2;++i)v[i].Attach(raw[i]);
        for(UINT i=0;i<2;++i){D3D11_RENDER_TARGET_VIEW_DESC d{};if(!v[i])throw std::runtime_error("source_evidence_missing_output");
            v[i]->GetDesc(&d);if(d.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||d.Texture2D.MipSlice)
                throw std::runtime_error("source_evidence_output_view");
            auto t=Texture(v[i].Get());Add(c,i?"history-output":"water-blended",t.Get(),UINT(d.Format));}
    }
    void PollImpl(ID3D11DeviceContext* c){
        if(writer_.valid()){
            if(writer_.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
            completed_.push_back(writer_.get());
        }
        if(pending_.empty())return;auto& b=pending_.front();
        auto hr=c->GetData(b.ready.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if(hr==S_FALSE)return;if(FAILED(hr))throw std::runtime_error("source_evidence_query");
        // Bounded CPU work: at most two small planes per game frame. No Flush,
        // blocking Map, wait loop, or render-thread file write.
        for(unsigned budget=0;budget<2&&b.next<b.planes.size();++budget){auto& p=b.planes[b.next];
            p.bytes.resize(p.meta.at("bytes").get<size_t>());D3D11_MAPPED_SUBRESOURCE m{};
            hr=c->Map(p.staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return;if(FAILED(hr))throw std::runtime_error("source_evidence_map");
            const auto row=p.meta.at("width").get<size_t>()*p.meta.at("bytesPerPixel").get<size_t>();
            for(UINT y=0;y<p.meta.at("height").get<UINT>();++y)
                memcpy(p.bytes.data()+y*row,static_cast<const uint8_t*>(m.pData)+y*m.RowPitch,row);
            c->Unmap(p.staging.Get(),0);p.staging.Reset();++b.next;
        }
        if(b.next!=b.planes.size())return;
        auto saved=std::move(b);pending_.pop_front();
        writer_=std::async(std::launch::async,[data=std::move(saved)]()mutable{
            std::filesystem::create_directories(data.folder);JSON files=JSON::array();
            for(auto& p:data.planes){afw_compact_shader::Digest digest{};
                if(!afw_compact_shader::Hash(p.bytes,digest))throw std::runtime_error("source_evidence_hash");
                std::ofstream f(data.folder/p.meta.at("file").get<std::string>(),std::ios::binary);
                f.write(reinterpret_cast<const char*>(p.bytes.data()),p.bytes.size());f.close();
                if(!f)throw std::runtime_error("source_evidence_write");
                p.meta["sha256"]=afw_compact_shader::Hex(digest);files.push_back(p.meta);
            }
            data.meta["files"]=files;data.meta["bytes"]=data.bytes;data.meta["complete"]=true;
            std::ofstream f(data.folder/"capture.json");f<<data.meta.dump(2);f.close();
            if(!f)throw std::runtime_error("source_evidence_metadata");
            return JSON{{"folder",data.folder.string()},{"frame",data.meta["frame"]},{"eye",data.meta["eye"]},
                {"phase",data.meta["phase"]},{"bytes",data.bytes},{"planes",files.size()}};
        });
    }
public:
    void MaterialProgram(const afw_compact_shader::Digest& native,afw_compact_shader::Bytes bytes){material_.Add(native,std::move(bytes));}
    bool WantsMaterial(ID3D11DeviceContext* c){return Active()&&materialFrame_&&material_.Matches(c);}
    std::unique_ptr<WaterMaterialEvidence::Lease> Material(ID3D11DeviceContext* c,const Constants& constants){
        if(!Active()||!materialFrame_)return {};
        try{return material_.Bind(c,constants);}catch(const std::exception& e){Fail(e.what());return {};}
    }
    static D3D11_BOX Crop(UINT width,UINT height,UINT eye,UINT region,bool offcenter){
        const UINT ew=width/2,w=(std::min)(offcenter?896u:384u,ew),h=(std::min)(offcenter?384u:256u,height);
        // The two physical eyes see the same marked water patch at different
        // x positions. Fixed diagnostic ROIs only; never a rendering mask.
        const UINT cx=offcenter?UINT(ew*(eye?.235:.45)):ew/2;
        const UINT cy=UINT(height*(offcenter?.41:.35+.15*region));
        const UINT x=eye*ew+(std::min)(cx>w/2?cx-w/2:0,ew-w);
        const UINT y=(std::min)(cy>h/2?cy-h/2:0,height-h);
        return {x,y,0,x+w,y+h,1};
    }
    void Enable(const std::filesystem::path& root,bool offcenterWater=false){root_=root;offcenterWater_=offcenterWater;std::filesystem::create_directories(root_);}
    void Camera(const JSON& camera){if(active_)active_->meta["camera"]=camera;}
    bool Enabled()const{return !root_.empty();}
    bool Active()const{return bool(active_);}
    void HistoryOverride(const JSON& info){if(active_){
        active_->meta["nativeHistoryInputTarget"]=active_->meta["historyInputTarget"];
        active_->meta["historyInputTarget"]=nullptr;active_->meta["historyOverride"]=info;}}
    bool Busy()const{return Active()||!pending_.empty()||writer_.valid();}
    void Fail(const char* why){if(failure_.empty())failure_=why;active_.reset();pending_.clear();}
    void Begin(ID3D11DeviceContext* c,UINT frame,UINT eye,UINT phase,bool eligible,bool reduced){
        if(!Enabled())return;
        try{PollImpl(c);if(active_)throw std::runtime_error("source_evidence_incomplete_frame");
            frame_=frame;eye_=eye;phase_=phase;water_=after_=false;
            if(!eligible||!failure_.empty()||eye>1||(phase!=0&&phase!=1&&phase!=5&&!(offcenterWater_&&phase==2))||queued_[phase]>=8)return;
            // Start a new consecutive burst only after the earlier window is
            // drained. Never mix old pending copies into its eight-frame cap.
            if(queued_[phase]==0&&(!pending_.empty()||writer_.valid()))return;
            if(pending_.size()>=8)throw std::runtime_error("source_evidence_queue_limit");
            active_=std::make_unique<Bundle>();
            active_->folder=root_/(std::to_string(phase)+"-"+std::to_string(frame)+"-eye"+std::to_string(eye));
            if(std::filesystem::exists(active_->folder))throw std::runtime_error("source_evidence_output_exists");
            active_->meta={{"schema",1},{"frame",frame},{"eye",eye},{"phase",phase},{"reduced",reduced},
                {"mode",reduced?(phase==2?"render_warp":"render_only"):"native"},{"performanceBenchmark",false},{"sourceWrites",0},
                {"gpuWaits",false},{"rawCrops",true},{"regionCount",offcenterWater_?1:3},
                {"layout",offcenterWater_?"offcenter_water":"central_vertical"},
                {"referencePolicy","different live windows; not same-state native truth"}};
            materialFrame_=material_.Enabled()&&queued_[phase]<2;
            if(materialFrame_){material_.Begin();active_->meta["materialEvidence"]=true;}
        }catch(const std::exception& e){Fail(e.what());}
    }
    void BeforeWater(ID3D11DeviceContext* c,const Constants& constants,UINT historyInput,UINT historyOutput,ID3D11Texture2D* surfaceDepth=nullptr){
        if(!Active())return;
        try{if(water_)throw std::runtime_error("source_evidence_duplicate_water");water_=true;
            active_->meta["historyInputTarget"]=historyInput;active_->meta["historyOutputTarget"]=historyOutput;
            if(materialFrame_){
                if(material_.Draws().empty())throw std::runtime_error("water_material_evidence_no_draws");
                for(UINT i=0;i<7;++i)Add(c,WaterMaterialEvidence::Names[i],material_.Texture(i));
                active_->meta["materialDraws"]=material_.Draws();
                active_->meta["materialNativeDrawsAdded"]=0;
                active_->meta["nativeTarget0ExpressionUnchanged"]=true;
            }
            Input(c,0,"water-current");Input(c,1,"history-input");Input(c,2,"motion");Input(c,4,"water-mask");
            // Depth-stencil allocations cannot be cropped with CopySubresourceRegion.
            // Record that limitation instead of issuing an invalid GPU operation.
            Ptr<ID3D11ShaderResourceView> dv;c->PSGetShaderResources(3,1,&dv);auto dt=Texture(dv.Get());
            D3D11_TEXTURE2D_DESC dd{};if(dt)dt->GetDesc(&dd);
            if(offcenterWater_){
                if(dt&&(dd.BindFlags&D3D11_BIND_DEPTH_STENCIL))Depth(c,"depth",dt.Get(),0);else Input(c,3,"depth");
                Depth(c,"surface-depth",surfaceDepth,1);active_->meta["depthCaptured"]=true;active_->meta["surfaceDepthCaptured"]=true;
            }
            else if(dt&&!(dd.BindFlags&D3D11_BIND_DEPTH_STENCIL)){Input(c,3,"depth");active_->meta["depthCaptured"]=true;}
            else active_->meta["depthCaptured"]=false;
            auto cb=JSON::array();Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
            for(UINT slot=0;slot<14;++slot){Ptr<ID3D11Buffer> b;UINT first=0,count=4096;
                if(c1)c1->PSGetConstantBuffers1(slot,1,&b,&first,&count);else c->PSGetConstantBuffers(slot,1,&b);
                if(!b)continue;const auto* bytes=constants.Bytes(b.Get());
                JSON item={{"slot",slot},{"firstConstant",first},{"constantCount",count},{"observed",bytes!=nullptr}};
                if(bytes)item["bytes"]=*bytes;cb.push_back(std::move(item));}
            active_->meta["pixelConstants"]=std::move(cb);
            if(offcenterWater_){JSON samplers=JSON::array();
                for(UINT slot=0;slot<5;++slot){Ptr<ID3D11SamplerState> sampler;c->PSGetSamplers(slot,1,&sampler);
                    JSON value={{"slot",slot},{"bound",bool(sampler)}};if(sampler){D3D11_SAMPLER_DESC s{};sampler->GetDesc(&s);
                        value.update({{"filter",UINT(s.Filter)},{"address",{UINT(s.AddressU),UINT(s.AddressV),UINT(s.AddressW)}},
                            {"bias",s.MipLODBias},{"anisotropy",s.MaxAnisotropy},{"comparison",UINT(s.ComparisonFunc)},
                            {"border",{s.BorderColor[0],s.BorderColor[1],s.BorderColor[2],s.BorderColor[3]}},{"minLOD",s.MinLOD},{"maxLOD",s.MaxLOD}});}
                    samplers.push_back(std::move(value));}active_->meta["samplers"]=std::move(samplers);}
        }catch(const std::exception& e){Fail(e.what());}
    }
    void AfterWater(ID3D11DeviceContext* c,bool reduced){
        if(!Active()||!water_)return;
        try{if(after_)throw std::runtime_error("source_evidence_duplicate_output");after_=true;
            active_->meta["waterDrawReduced"]=reduced;Output(c);
        }catch(const std::exception& e){Fail(e.what());}
    }
    void Submit(ID3D11DeviceContext* c,ID3D11Texture2D* native){
        if(!Active())return;
        try{if(!water_||!after_)throw std::runtime_error("source_evidence_missing_water");
            Add(c,"final",native);Ptr<ID3D11Device> d;c->GetDevice(&d);D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
            if(FAILED(d->CreateQuery(&q,&active_->ready)))throw std::runtime_error("source_evidence_query_create");
            c->End(active_->ready.Get());total_+=active_->bytes;++queued_[phase_];
            pending_.push_back(std::move(*active_));active_.reset();
        }catch(const std::exception& e){Fail(e.what());}
    }
    JSON Report()const{return {{"enabled",Enabled()},{"queuedByPhase",queued_},{"completed",completed_.size()},
        {"frames",completed_},{"busy",Busy()},{"failure",failure_},{"bytes",total_},{"budgetBytes",Limit()},
        {"expectedFrames",offcenterWater_?32:24},{"captureWindows",offcenterWater_?JSON::array({0,1,2,5}):JSON::array({0,1,5})},
        {"folder",root_.string()},{"performanceBenchmark",false},{"sourceWrites",0},{"gpuWaits",false}};}
};
}
