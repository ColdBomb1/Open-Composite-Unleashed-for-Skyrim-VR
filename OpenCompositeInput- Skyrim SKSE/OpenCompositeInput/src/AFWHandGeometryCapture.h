#pragma once
#include "AFWMaterialOracle.h"
#include "AFWUIShaderCapture.h"
#include "AFWDrawObserver.h"
#include "AFWGeometryStream.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWHandGeometryCaptureContract.h"
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <memory>
#include <map>

namespace afw_probe {
// One-shot capture of ORIGINAL player LIGHTING draws. V101 observes inputs;
// opt-in V102 temporarily adds a rasterizing passthrough GS to retain animated
// vertices, then restores it after the original draw. Neither mode replays game
// draws or changes geometry ownership or the game/AFW rendering policy.
class HandGeometryCapture {
    std::filesystem::path root_;
    std::unique_ptr<MaterialOracle> selected_;
    std::vector<std::unique_ptr<MaterialOracle>> pending_;
    std::atomic<DWORD> owner_=0;
    unsigned issued_=0,draws_=0,saved_=0;
    bool checked_=false,complete_=false;
    bool streamCapture_=false;
    afw_geometry::Stream stream_;
    struct StreamStats {Microsoft::WRL::ComPtr<ID3D11Query> query;UINT vertices=0;};
    Microsoft::WRL::ComPtr<ID3D11Query> streamQuery_;
    std::map<MaterialOracle*,StreamStats> pendingStats_;
    bool streamQueryActive_=false;
    void EndStreamQuery()noexcept{
        if(streamQueryActive_&&selected_){selected_->context_->End(streamQuery_.Get());streamQueryActive_=false;}
    }
    std::string failure_;
    void Stop(const char* why) noexcept {
        stream_.EndDraw();
        EndStreamQuery();
        try{failure_=why;
            if(!root_.empty()&&selected_){std::ofstream state(root_/"failure-state.txt");
                state<<selected_->info_.str()<<"failure="<<why<<"\ncomplete=0\n"
                    <<"vertex_metadata_bytes="<<afw_ui_capture::vertexStored.load()<<'\n'
                    <<"pixel_metadata_bytes="<<afw_ui_capture::stored.load()<<'\n'
                    <<"layout_metadata_bytes="<<afw_ui_capture::layoutStored.load()<<'\n'
                    <<"shader_metadata_rejections="<<afw_ui_capture::shaderRejected.load()<<'\n';}
            selected_.reset();for(auto& p:pending_)p->Stop(why);
            if(!root_.empty()){std::ofstream out(root_/"failure.txt");out<<why<<'\n';}}
        catch(...){}
    }
    static void Metadata(MaterialOracle& d,ID3D11DeviceChild* object,const GUID& key,const std::string& name){
        UINT size=0;
        if(!object||FAILED(object->GetPrivateData(key,&size,nullptr))||!size||size>512*1024)
            throw std::runtime_error("hand_geometry_creation_metadata_missing:"+name);
        MaterialOracle::Plane p;p.name=name;p.width=size;p.height=p.bpp=1;p.bytes.resize(size);
        if(FAILED(object->GetPrivateData(key,&size,p.bytes.data()))||size!=p.width||!d.Reserve(size))
            throw std::runtime_error("hand_geometry_metadata_read:"+name);
        d.info_<<name<<"_layout="<<size<<",1,0,1\n";d.planes_.push_back(std::move(p));
    }
    void TryRequest(){
        if(checked_)return;checked_=true;wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);
        const auto parent=std::filesystem::path(exe).parent_path();const auto marker=parent/"HandGeometryCapture.request";
        if(!std::filesystem::exists(marker))return;
        const auto streamMarker=parent/"GeometryStreamCapture.request";
        const bool stream=std::filesystem::exists(streamMarker);
        ArmDirectory(parent/"AFWCaptures"/((stream?"HandGeometryV102-":"HandGeometryV101-")+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64())),stream);
        std::filesystem::rename(marker,root_/"request-consumed.txt");
        if(stream)std::filesystem::rename(streamMarker,root_/"stream-request-consumed.txt");
    }
public:
    const auto& Failure()const{return failure_;}
    const auto& Directory()const{return root_;}
    unsigned Saved()const{return saved_;}
    void ArmDirectory(const std::filesystem::path& path,bool stream=false){
        if(!root_.empty())throw std::runtime_error("hand_geometry_rearm");
        std::filesystem::create_directories(path);root_=path;checked_=true;streamCapture_=stream;
    }
    HRESULT Control(const afw_hand_geometry::ControlV1& v)noexcept{
        if(!afw_hand_geometry::Valid(v))return E_INVALIDARG;
        try{
            TryRequest();if(root_.empty())return S_FALSE;if(!failure_.empty())return E_FAIL;
            if(v.context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)throw std::runtime_error("hand_geometry_deferred_context");
            // Only original Submit may establish this owner, never a loading
            // worker observing a similarly sized DSV.
            if(owner_!=GetCurrentThreadId()){
                if(selected_)return E_ACCESSDENIED;
                for(const auto& p:pending_)if(p->context_!=v.context)return E_ACCESSDENIED;
                owner_=GetCurrentThreadId();
            }
            using Op=afw_hand_geometry::Operation;
            if(v.operation==Op::Poll){
                for(auto it=pending_.begin();it!=pending_.end();){
                    auto stats=pendingStats_.find(it->get());
                    if(stats!=pendingStats_.end()){
                        D3D11_QUERY_DATA_SO_STATISTICS counts{};
                        const auto hr=v.context->GetData(stats->second.query.Get(),&counts,sizeof(counts),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                        if(hr==S_FALSE){++it;continue;}
                        if(FAILED(hr)||counts.NumPrimitivesWritten*3!=stats->second.vertices||counts.NumPrimitivesWritten!=counts.PrimitivesStorageNeeded)
                            throw std::runtime_error("hand_geometry_stream_gpu_count");
                        (*it)->info_<<"stream_gpu_vertices="<<counts.NumPrimitivesWritten*3<<"\nstream_gpu_overflow=0\n";
                        pendingStats_.erase(stats);
                    }
                    (*it)->Poll(v.context);
                    if((*it)->saved){++saved_;it=pending_.erase(it);}else ++it;
                }
                if(saved_==8&&!complete_){std::ofstream out(root_/"complete.txt");out<<"frames=8\noriginal_draws_only=1\nrender_policy_changed=0\n";
                    if(!out.good())throw std::runtime_error("hand_geometry_receipt_write");complete_=true;}
                return S_OK;
            }
            if(v.operation==Op::Cancel){stream_.EndDraw();EndStreamQuery();selected_.reset();return S_OK;}
            if(v.operation==Op::Arm){
                if(selected_||issued_>=8||pending_.size()>=4)throw std::runtime_error("hand_geometry_selection_budget");
                D3D11_TEXTURE2D_DESC desc{};v.mainDepth->GetDesc(&desc);
                if(!MaterialOracle::Single(desc)||desc.Width%2)throw std::runtime_error("hand_geometry_main_depth_layout");
                MEMORYSTATUSEX mem{};mem.dwLength=sizeof(mem);std::error_code ec;auto disk=std::filesystem::space(root_,ec);
                if(!GlobalMemoryStatusEx(&mem)||ec||mem.ullAvailPhys<(3ull<<30)||disk.available<(2ull<<30))
                    throw std::runtime_error("hand_geometry_memory_disk_budget");
                selected_=std::make_unique<MaterialOracle>();auto& d=*selected_;d.Arm(root_);
                d.context_=v.context;d.sequence_=v.sequence;d.identity_=reinterpret_cast<uint64_t>(v.mainDepth);
                d.KeepIdentity(v.mainDepth);d.width_=desc.Width/2;d.height_=desc.Height;
                d.capturePayloadOverride_=128ull*1024*1024;d.capturePlaneOverride_=1024;
                d.selected_=true;d.issued_=++issued_;draws_=0;
                if(streamCapture_){
                    stream_.Begin(v.context);streamQuery_.Reset();
                    MaterialOracle::Ptr<ID3D11Device> dev;v.context->GetDevice(&dev);D3D11_QUERY_DESC q{D3D11_QUERY_SO_STATISTICS,0};
                    if(FAILED(dev->CreateQuery(&q,&streamQuery_)))throw std::runtime_error("hand_geometry_stream_query");
                    v.context->Begin(streamQuery_.Get());streamQueryActive_=true;
                }
                d.info_<<"hand_geometry_version="<<(streamCapture_?102:101)<<"\nsequence="<<v.sequence<<"\nmain_depth_identity="<<d.identity_
                    <<"\nwidth="<<d.width_<<"\nheight="<<d.height_<<"\nowner_thread="<<owner_
                    <<"\noriginal_draws_only=1\nrender_policy_changed=0\ncoverage=observed_player_lighting\n"
                    <<"pixel_shading_replay=0\ncurrent_target_gpu_inputs=0\nretained_original_vertices="<<streamCapture_<<'\n';
                return S_OK;
            }
            if(!selected_)return S_FALSE;
            auto& d=*selected_;
            if(d.context_!=v.context||d.sequence_!=v.sequence||d.identity_!=reinterpret_cast<uint64_t>(v.mainDepth))
                throw std::runtime_error("hand_geometry_submit_domain_changed");
            if(!draws_)throw std::runtime_error("hand_geometry_no_observed_draws");
            if(streamCapture_&&(stream_.Bound()||stream_.Draws()!=draws_))throw std::runtime_error("hand_geometry_stream_incomplete");
            EndStreamQuery();
            if(v.operation==Op::Ready)return S_OK;
            if(streamCapture_){
                d.FinalGeometryBuffer(v.context,stream_.Vertices(),"stream-vertices");
                d.info_<<"stream_vertices="<<stream_.Count()<<"\nstream_stride="<<afw_geometry::Stream::Stride
                    <<"\nstream_shaders="<<stream_.Shaders()<<"\nstream_original_rasterization=1\n";
                pendingStats_[&d]={streamQuery_,stream_.Count()};streamQuery_.Reset();
            }
            d.info_<<"draws="<<draws_<<"\nsource_pair_committed=1\n";
            MaterialOracle::Ptr<ID3D11Device> dev;v.context->GetDevice(&dev);D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};
            if(FAILED(dev->CreateQuery(&query,&d.ready_)))throw std::runtime_error("hand_geometry_fence");
            v.context->End(d.ready_.Get());d.selected_=false;d.pending_=true;d.finalIdentities_.clear();
            pending_.push_back(std::move(selected_));return S_OK;
        }catch(const std::exception& e){Stop(e.what());return E_FAIL;}catch(...){Stop("hand_geometry_exception");return E_FAIL;}
    }
    void Observe(ID3D11DeviceContext* c,uint32_t sequence,uint64_t depth,bool player,uintptr_t geometry,const ObservedDraw& draw)noexcept{
        // Check the published Submit owner before touching its capture state.
        if(owner_.load()!=GetCurrentThreadId()||!player||!selected_||!failure_.empty())return;
        try{
            auto& d=*selected_;if(c!=d.context_||sequence!=d.sequence_)return;
            if(depth!=d.identity_||!geometry)throw std::runtime_error("hand_geometry_scope_domain");
            MaterialOracle::Ptr<ID3D11DepthStencilView> ds;c->OMGetRenderTargets(0,nullptr,&ds);
            MaterialOracle::Ptr<ID3D11Resource> actual;if(ds)ds->GetResource(&actual);
            if(actual.Get()!=reinterpret_cast<ID3D11Resource*>(depth))return; // e.g. original shadow draw
            if(++draws_>48)throw std::runtime_error("hand_geometry_draw_budget");
            if(draw.kind!=ObservedDraw::Kind::Indexed&&draw.kind!=ObservedDraw::Kind::IndexedInstanced)
                throw std::runtime_error("hand_geometry_unsupported_draw_kind");
            MaterialOracle::Ptr<ID3D11GeometryShader> gs;MaterialOracle::Ptr<ID3D11HullShader> hs;MaterialOracle::Ptr<ID3D11DomainShader> domain;
            c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&domain,nullptr,nullptr);
            MaterialOracle::Ptr<ID3D11Predicate> predicate;BOOL pred{};c->GetPredication(&predicate,&pred);
            if(gs||hs||domain||predicate){
                // Keep the rejected call, not just the preceding accepted one.
                // A live stream lease distinguishes hook reentry from a game
                // geometry stage. Unsupported game stages still fail closed.
                d.info_<<"rejected_draw="<<draws_<<"\nrejected_geometry="<<geometry
                    <<"\nrejected_args="<<uint32_t(draw.kind)<<','<<draw.count<<','<<draw.instances<<','<<draw.start<<','<<draw.base<<','<<draw.firstInstance
                    <<"\nrejected_stages="<<bool(gs)<<','<<bool(hs)<<','<<bool(domain)<<','<<bool(predicate)
                    <<"\nrejected_predicate_value="<<pred<<"\nrejected_stream_bound="<<stream_.Bound()
                    <<"\nrejected_observer_depth="<<drawObserverDepth<<'\n';
                throw std::runtime_error("hand_geometry_unsupported_stage_or_predication");
            }
            d.finalPrefix_="draw"+std::to_string(draws_);const auto& prefix=d.finalPrefix_;
            D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);
            if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST)throw std::runtime_error("hand_geometry_topology");
            d.info_<<prefix<<"_geometry="<<geometry<<'\n'<<prefix<<"_kind="<<uint32_t(draw.kind)<<'\n'
                <<prefix<<"_args="<<draw.count<<','<<draw.instances<<','<<draw.start<<','<<draw.base<<','<<draw.firstInstance<<'\n';
            d.info_<<d.FinalEffectiveState(c,prefix);
            d.Constants(c,false,prefix+"-vs",false,true);
            MaterialOracle::Ptr<ID3D11VertexShader> vs;MaterialOracle::Ptr<ID3D11PixelShader> ps;MaterialOracle::Ptr<ID3D11InputLayout> layout;
            UINT classes=0;c->VSGetShader(&vs,nullptr,&classes);if(classes)throw std::runtime_error("hand_geometry_dynamic_linkage");
            c->PSGetShader(&ps,nullptr,nullptr);c->IAGetInputLayout(&layout);
            Metadata(d,vs.Get(),afw_ui_capture::Bytecode,prefix+"-vs-bytecode");
            // Full PS bytecode is optional classification evidence, not a vertex
            // deformation input. Large pixel permutations can exhaust their
            // separate quota without invalidating the exact vertex capture.
            UINT psSize=0;const bool psAvailable=ps&&SUCCEEDED(ps->GetPrivateData(afw_ui_capture::Bytecode,&psSize,nullptr))&&psSize;
            d.info_<<prefix<<"_ps_metadata_available="<<psAvailable<<'\n';
            if(psAvailable)Metadata(d,ps.Get(),afw_ui_capture::Bytecode,prefix+"-ps-bytecode");
            else d.info_<<prefix<<"_ps_metadata_omission=optional_classification_only\n";
            afw_ui_capture::ShaderIdentity psIdentity;UINT identitySize=sizeof(psIdentity);
            if(ps&&SUCCEEDED(ps->GetPrivateData(afw_ui_capture::Identity,&identitySize,&psIdentity))&&identitySize==sizeof(psIdentity))
                Metadata(d,ps.Get(),afw_ui_capture::Identity,prefix+"-ps-identity");
            Metadata(d,layout.Get(),afw_ui_capture::Layout,prefix+"-layout-elements");
            UINT layoutSize=0;layout->GetPrivateData(afw_ui_capture::Layout,&layoutSize,nullptr);
            if(!layoutSize||layoutSize%sizeof(afw_ui_capture::Element)||layoutSize>32*sizeof(afw_ui_capture::Element))
                throw std::runtime_error("hand_geometry_layout_size");
            std::vector<afw_ui_capture::Element> elements(layoutSize/sizeof(afw_ui_capture::Element));
            if(FAILED(layout->GetPrivateData(afw_ui_capture::Layout,&layoutSize,elements.data())))throw std::runtime_error("hand_geometry_layout_read");
            uint32_t slots=0;for(const auto& e:elements){if(e.slot>=32)throw std::runtime_error("hand_geometry_layout_slot");slots|=1u<<e.slot;}
            d.FinalGeometry(c,slots);
            UINT size=0;vs->GetPrivateData(afw_ui_capture::Bytecode,&size,nullptr);std::vector<char> bytes(size);
            if(FAILED(vs->GetPrivateData(afw_ui_capture::Bytecode,&size,bytes.data())))throw std::runtime_error("hand_geometry_vs_metadata");
            MaterialOracle::Ptr<ID3D11ShaderReflection> reflection;
            if(FAILED(D3DReflect(bytes.data(),bytes.size(),IID_PPV_ARGS(&reflection))))throw std::runtime_error("hand_geometry_vs_reflection");
            D3D11_SHADER_DESC shader{};if(FAILED(reflection->GetDesc(&shader)))throw std::runtime_error("hand_geometry_vs_description");
            for(UINT i=0;i<shader.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC binding{};
                if(FAILED(reflection->GetResourceBindingDesc(i,&binding)))throw std::runtime_error("hand_geometry_vs_binding");
                d.info_<<prefix<<"_vs_resource="<<binding.Name<<','<<binding.Type<<','<<binding.BindPoint<<','<<binding.BindCount<<'\n';
                const UINT limit=binding.Type==D3D_SIT_CBUFFER?14u:binding.Type==D3D_SIT_SAMPLER?16u:128u;
                if(!binding.BindCount||binding.BindPoint>=limit||binding.BindCount>limit-binding.BindPoint)
                    throw std::runtime_error("hand_geometry_vs_binding_range");
                if(binding.Type==D3D_SIT_CBUFFER)continue;
                for(UINT slot=binding.BindPoint;slot<binding.BindPoint+binding.BindCount;++slot){
                    const auto name=prefix+"-vs-t"+std::to_string(slot);
                    if(binding.Type==D3D_SIT_SAMPLER){
                        if(slot>=16)throw std::runtime_error("hand_geometry_vs_sampler_slot");
                        MaterialOracle::Ptr<ID3D11SamplerState> sampler;c->VSGetSamplers(slot,1,&sampler);
                        if(!sampler)throw std::runtime_error("hand_geometry_vs_sampler_missing");
                        D3D11_SAMPLER_DESC s{};sampler->GetDesc(&s);
                        d.info_<<prefix<<"_vs_sampler"<<slot<<'='<<s.Filter<<','<<s.AddressU<<','<<s.AddressV<<','<<s.AddressW<<','
                            <<s.MipLODBias<<','<<s.MaxAnisotropy<<','<<s.ComparisonFunc<<','<<s.BorderColor[0]<<','<<s.BorderColor[1]<<','
                            <<s.BorderColor[2]<<','<<s.BorderColor[3]<<','<<s.MinLOD<<','<<s.MaxLOD<<'\n';continue;
                    }
                    if(slot>=128||(binding.Type!=D3D_SIT_TEXTURE&&binding.Type!=D3D_SIT_STRUCTURED&&binding.Type!=D3D_SIT_BYTEADDRESS))
                        throw std::runtime_error("hand_geometry_vs_resource_type");
                    MaterialOracle::Ptr<ID3D11ShaderResourceView> srv;c->VSGetShaderResources(slot,1,&srv);
                    if(!srv)throw std::runtime_error("hand_geometry_vs_resource_missing");
                    D3D11_SHADER_RESOURCE_VIEW_DESC view{};srv->GetDesc(&view);
                    MaterialOracle::Ptr<ID3D11Resource> resource;srv->GetResource(&resource);d.KeepIdentity(srv.Get());
                    d.Describe(name,resource.Get());d.info_<<name<<"_view="<<view.Format<<','<<view.ViewDimension;
                    MaterialOracle::Ptr<ID3D11Buffer> buffer;MaterialOracle::Ptr<ID3D11Texture2D> texture;
                    if(SUCCEEDED(resource.As(&buffer))&&(view.ViewDimension==D3D11_SRV_DIMENSION_BUFFER||view.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX)){
                        D3D11_BUFFER_DESC desc{};buffer->GetDesc(&desc);
                        d.info_<<','<<view.BufferEx.FirstElement<<','<<view.BufferEx.NumElements<<','
                            <<(view.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX?view.BufferEx.Flags:0)<<'\n'
                            <<name<<"_structure="<<desc.StructureByteStride<<','<<desc.MiscFlags<<'\n';
                        d.FinalGeometryBuffer(c,buffer.Get(),name);
                    }else if(SUCCEEDED(resource.As(&texture))&&view.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2D){
                        D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
                        if(!MaterialOracle::Single(desc)||!MaterialOracle::Bytes(desc.Format)||view.Texture2D.MostDetailedMip)
                            throw std::runtime_error("hand_geometry_vs_texture_layout");
                        d.info_<<','<<view.Texture2D.MostDetailedMip<<','<<view.Texture2D.MipLevels<<'\n';d.Texture(c,texture.Get(),name);
                    }else throw std::runtime_error("hand_geometry_vs_resource_layout");
                }
            }
            d.FinalMetadataBound();
            if(streamCapture_){
                const UINT instances=draw.kind==ObservedDraw::Kind::Indexed?1:draw.instances;
                const UINT first=stream_.BeginDraw(vs.Get(),bytes.data(),bytes.size(),draw.count,instances);
                d.info_<<prefix<<"_stream="<<first<<','<<draw.count<<','<<instances<<'\n';
            }
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("hand_geometry_draw_exception");}
    }
    void AfterDraw(ID3D11DeviceContext* c)noexcept{
        if(owner_.load()!=GetCurrentThreadId()||!stream_.Bound())return;
        if(!selected_||c!=selected_->context_){Stop("hand_geometry_stream_after_context");return;}
        // Restore before the body-mask and other observer replay draws run.
        stream_.EndDraw();
    }
};
inline HandGeometryCapture handGeometryCapture;
}
