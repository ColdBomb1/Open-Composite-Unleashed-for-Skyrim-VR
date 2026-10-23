#pragma once
#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <nlohmann/json.hpp>
#include <array>
#include <map>
#include <vector>
#include <string>
#include <algorithm>
#include <chrono>
#include <thread>
#include <type_traits>
#include "AFWImageComparison.h"
#include "AFWGpuWorkObserver.h"

namespace afw_gpu_replay {
template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
using JSON=nlohmann::json;
// Freeze a complete GPU workload into independent resources and a deferred
// command list. Snapshot/reset traffic is outside the timed list. No timings
// are accepted unless replayed output bytes match the live frame.
class Recorder : public Observer {
    struct Image {Ptr<ID3D11Resource> original,copy,seed;bool initial=false,written=false;};
    using Key=std::pair<ID3D11Resource*,uint64_t>;
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11DeviceContext> immediate_,deferred_;
    Ptr<ID3D11DeviceContext1> source1_,deferred1_;
    Ptr<IDXGIAdapter3> memoryAdapter_;
    std::array<Ptr<ID3D11Buffer>,4> streamTargets_;
    std::array<UINT,4> streamOffsets_{};
    uint64_t memoryBudget_=0,memoryUsage_=0,streamDraws_=0;
    bool automaticBudget_=false;
    std::map<ID3D11Resource*,uint64_t> versions_;
    std::map<Key,Image> images_;
    uint64_t bytes_=0,limit_=0,draws_=0,dispatches_=0,operations_=0,snapshots_=0;
    std::string failure_;
    bool selectedProducer_=false,recording_=false;
    bool Fail(const char* why){if(failure_.empty())failure_=why;recording_=false;return false;}
    static uint64_t PixelBytes(DXGI_FORMAT f){
        switch(f){
        case DXGI_FORMAT_BC1_TYPELESS:case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC1_UNORM_SRGB:
        case DXGI_FORMAT_BC4_TYPELESS:case DXGI_FORMAT_BC4_UNORM:case DXGI_FORMAT_BC4_SNORM:return 0; // handled by blocks below
        case DXGI_FORMAT_BC2_TYPELESS:case DXGI_FORMAT_BC2_UNORM:case DXGI_FORMAT_BC2_UNORM_SRGB:
        case DXGI_FORMAT_BC3_TYPELESS:case DXGI_FORMAT_BC3_UNORM:case DXGI_FORMAT_BC3_UNORM_SRGB:
        case DXGI_FORMAT_BC5_TYPELESS:case DXGI_FORMAT_BC5_UNORM:case DXGI_FORMAT_BC5_SNORM:
        case DXGI_FORMAT_BC6H_TYPELESS:case DXGI_FORMAT_BC6H_UF16:case DXGI_FORMAT_BC6H_SF16:
        case DXGI_FORMAT_BC7_TYPELESS:case DXGI_FORMAT_BC7_UNORM:case DXGI_FORMAT_BC7_UNORM_SRGB:return 0;
        default:{auto b=afw_native_mirror::ImageComparison::Bytes(f);return b?b:16;}
        }
    }
    static uint64_t Size(UINT w,UINT h,UINT z,UINT mips,UINT arrays,DXGI_FORMAT f){
        uint64_t total=0;const auto b=PixelBytes(f);
        const bool smallBlock=f==DXGI_FORMAT_BC1_TYPELESS||f==DXGI_FORMAT_BC1_UNORM||f==DXGI_FORMAT_BC1_UNORM_SRGB||
            f==DXGI_FORMAT_BC4_TYPELESS||f==DXGI_FORMAT_BC4_UNORM||f==DXGI_FORMAT_BC4_SNORM;
        for(UINT m=0;m<mips;++m){total+=(b?uint64_t(w)*h*b:uint64_t((w+3)/4)*((h+3)/4)*(smallBlock?8:16))*z*arrays;
            w=(std::max)(1u,w/2);h=(std::max)(1u,h/2);z=(std::max)(1u,z/2);}
        return total;
    }
    bool Clone(ID3D11Resource* source,Ptr<ID3D11Resource>& out){
        D3D11_RESOURCE_DIMENSION kind{};source->GetType(&kind);HRESULT hr=E_FAIL;uint64_t cost=0;
        auto budget=[&]{
            if(!cost||cost>limit_-bytes_)return false;
            if(memoryAdapter_&&images_.size()%64==0){DXGI_QUERY_VIDEO_MEMORY_INFO info{};
                if(SUCCEEDED(memoryAdapter_->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info))&&info.Budget&&
                   (info.CurrentUsage>=info.Budget||cost+256ull*1024*1024>info.Budget-info.CurrentUsage))return false;}
            return true;
        };
        if(kind==D3D11_RESOURCE_DIMENSION_BUFFER){Ptr<ID3D11Buffer> b;source->QueryInterface(IID_PPV_ARGS(&b));D3D11_BUFFER_DESC d{};b->GetDesc(&d);
            cost=d.ByteWidth;d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;d.MiscFlags&=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED|D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS|D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
            if(!budget())return Fail("resource_budget");Ptr<ID3D11Buffer> copy;hr=device_->CreateBuffer(&d,nullptr,&copy);out=copy;
        }else if(kind==D3D11_RESOURCE_DIMENSION_TEXTURE2D){Ptr<ID3D11Texture2D> t;source->QueryInterface(IID_PPV_ARGS(&t));D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
            if(d.SampleDesc.Count!=1||d.SampleDesc.Quality)return Fail("multisample_resource");
            cost=Size(d.Width,d.Height,1,d.MipLevels,d.ArraySize,d.Format);d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;d.MiscFlags&=D3D11_RESOURCE_MISC_TEXTURECUBE|D3D11_RESOURCE_MISC_GENERATE_MIPS;
            if(!budget())return Fail("resource_budget");Ptr<ID3D11Texture2D> copy;hr=device_->CreateTexture2D(&d,nullptr,&copy);out=copy;
        }else if(kind==D3D11_RESOURCE_DIMENSION_TEXTURE3D){Ptr<ID3D11Texture3D> t;source->QueryInterface(IID_PPV_ARGS(&t));D3D11_TEXTURE3D_DESC d{};t->GetDesc(&d);
            cost=Size(d.Width,d.Height,d.Depth,d.MipLevels,1,d.Format);d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;d.MiscFlags&=D3D11_RESOURCE_MISC_GENERATE_MIPS;
            if(!budget())return Fail("resource_budget");Ptr<ID3D11Texture3D> copy;hr=device_->CreateTexture3D(&d,nullptr,&copy);out=copy;
        }else if(kind==D3D11_RESOURCE_DIMENSION_TEXTURE1D){Ptr<ID3D11Texture1D> t;source->QueryInterface(IID_PPV_ARGS(&t));D3D11_TEXTURE1D_DESC d{};t->GetDesc(&d);
            cost=Size(d.Width,1,1,d.MipLevels,d.ArraySize,d.Format);d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;d.MiscFlags&=D3D11_RESOURCE_MISC_GENERATE_MIPS;
            if(!budget())return Fail("resource_budget");Ptr<ID3D11Texture1D> copy;hr=device_->CreateTexture1D(&d,nullptr,&copy);out=copy;
        }else return Fail("resource_type");
        if(FAILED(hr)||!out)return Fail("resource_clone");bytes_+=cost;return true;
    }
    ID3D11Resource* Resource(ID3D11Resource* source,bool write=false,bool full=false){
        if(!source||!failure_.empty())return nullptr;
        const Key key{source,versions_[source]};auto found=images_.find(key);
        if(found==images_.end()){
            Image image;image.original=source;if(!Clone(source,image.copy))return nullptr;
            if(!full){immediate_->CopyResource(image.copy.Get(),source);image.initial=true;++snapshots_;}
            found=images_.emplace(key,std::move(image)).first;
        }
        auto& image=found->second;
        if(write&&!image.written){
            if(image.initial){if(!Clone(source,image.seed))return nullptr;immediate_->CopyResource(image.seed.Get(),image.copy.Get());++snapshots_;}
            image.written=true;
        }
        return image.copy.Get();
    }
    template<class T>Ptr<T> Buffer(ID3D11Resource* source){Ptr<T> out;if(auto r=Resource(source))r->QueryInterface(IID_PPV_ARGS(&out));return out;}
    template<class V>Ptr<V> View(V* original,bool write=false,bool full=false){
        Ptr<V> out;if(!original)return out;Ptr<ID3D11Resource> source;original->GetResource(&source);auto r=Resource(source.Get(),write,full);if(!r)return out;
        HRESULT hr=E_FAIL;
        if constexpr(std::is_same_v<V,ID3D11ShaderResourceView>){D3D11_SHADER_RESOURCE_VIEW_DESC d{};original->GetDesc(&d);hr=device_->CreateShaderResourceView(r,&d,&out);}
        if constexpr(std::is_same_v<V,ID3D11RenderTargetView>){D3D11_RENDER_TARGET_VIEW_DESC d{};original->GetDesc(&d);hr=device_->CreateRenderTargetView(r,&d,&out);}
        if constexpr(std::is_same_v<V,ID3D11DepthStencilView>){D3D11_DEPTH_STENCIL_VIEW_DESC d{};original->GetDesc(&d);hr=device_->CreateDepthStencilView(r,&d,&out);}
        if constexpr(std::is_same_v<V,ID3D11UnorderedAccessView>){D3D11_UNORDERED_ACCESS_VIEW_DESC d{};original->GetDesc(&d);
            if(d.ViewDimension==D3D11_UAV_DIMENSION_BUFFER&&d.Buffer.Flags&(D3D11_BUFFER_UAV_FLAG_APPEND|D3D11_BUFFER_UAV_FLAG_COUNTER)){Fail("hidden_uav_counter");return {};}
            hr=device_->CreateUnorderedAccessView(r,&d,&out);}
        if(FAILED(hr))Fail("resource_view");return out;
    }
    static bool WholeView(ID3D11View* view){
        if(!view)return false;Ptr<ID3D11Resource> r;view->GetResource(&r);Ptr<ID3D11Texture2D> t;
        if(FAILED(r.As(&t)))return false;D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        return d.MipLevels==1&&d.ArraySize==1;
    }
    template<class Shader>bool Stage(void (STDMETHODCALLTYPE ID3D11DeviceContext::*get)(Shader**,ID3D11ClassInstance**,UINT*),
        void (STDMETHODCALLTYPE ID3D11DeviceContext::*set)(Shader*,ID3D11ClassInstance*const*,UINT),unsigned stage){
        Ptr<Shader> shader;UINT classes=0;(immediate_.Get()->*get)(&shader,nullptr,&classes);
        if(classes)return Fail("shader_class_instances");(deferred_.Get()->*set)(shader.Get(),nullptr,0);
        std::array<ID3D11ShaderResourceView*,128> raw{};std::array<ID3D11SamplerState*,16> samplers{};
        std::array<ID3D11Buffer*,14> buffers{};std::array<UINT,14> first{},count{};count.fill(4096);
        #define AFW_REPLAY_STAGE_GET(N) case N: immediate_->N##SGetShaderResources(0,128,raw.data());break
        switch(stage){case 0:immediate_->VSGetShaderResources(0,128,raw.data());break;case 1:immediate_->PSGetShaderResources(0,128,raw.data());break;
            case 2:immediate_->CSGetShaderResources(0,128,raw.data());break;case 3:immediate_->GSGetShaderResources(0,128,raw.data());break;
            case 4:immediate_->HSGetShaderResources(0,128,raw.data());break;case 5:immediate_->DSGetShaderResources(0,128,raw.data());break;}
        std::array<Ptr<ID3D11ShaderResourceView>,128> owned,mapped;std::array<ID3D11ShaderResourceView*,128> views{};
        for(unsigned i=0;i<128;++i){owned[i].Attach(raw[i]);if(shader){mapped[i]=View(raw[i]);views[i]=mapped[i].Get();}}
        #define AFW_REPLAY_STAGE(N,I) case I: \
            immediate_->N##SGetSamplers(0,16,samplers.data()); \
            if(source1_)source1_->N##SGetConstantBuffers1(0,14,buffers.data(),first.data(),count.data());else immediate_->N##SGetConstantBuffers(0,14,buffers.data());break
        switch(stage){AFW_REPLAY_STAGE(V,0);AFW_REPLAY_STAGE(P,1);AFW_REPLAY_STAGE(C,2);AFW_REPLAY_STAGE(G,3);AFW_REPLAY_STAGE(H,4);AFW_REPLAY_STAGE(D,5);}
        #undef AFW_REPLAY_STAGE
        std::array<Ptr<ID3D11SamplerState>,16> samplerOwners;for(unsigned i=0;i<16;++i)samplerOwners[i].Attach(samplers[i]);
        std::array<Ptr<ID3D11Buffer>,14> bufferOwners,bufferCopies;std::array<ID3D11Buffer*,14> cb{};
        for(unsigned i=0;i<14;++i){bufferOwners[i].Attach(buffers[i]);if(shader){bufferCopies[i]=Buffer<ID3D11Buffer>(buffers[i]);cb[i]=bufferCopies[i].Get();}}
        #define AFW_REPLAY_STAGE(N,I) case I: deferred_->N##SSetShaderResources(0,128,views.data());deferred_->N##SSetSamplers(0,16,samplers.data()); \
            if(deferred1_)deferred1_->N##SSetConstantBuffers1(0,14,cb.data(),first.data(),count.data());else deferred_->N##SSetConstantBuffers(0,14,cb.data());break
        switch(stage){AFW_REPLAY_STAGE(V,0);AFW_REPLAY_STAGE(P,1);AFW_REPLAY_STAGE(C,2);AFW_REPLAY_STAGE(G,3);AFW_REPLAY_STAGE(H,4);AFW_REPLAY_STAGE(D,5);}
        #undef AFW_REPLAY_STAGE
        #undef AFW_REPLAY_STAGE_GET
        return failure_.empty();
    }
    bool State(bool compute){
        deferred_->ClearState();Ptr<ID3D11Predicate> predicate;immediate_->GetPredication(&predicate,nullptr);if(predicate)return Fail("predication");
        if(compute){if(!Stage(&ID3D11DeviceContext::CSGetShader,&ID3D11DeviceContext::CSSetShader,2))return false;
        }else{
            if(!Stage(&ID3D11DeviceContext::VSGetShader,&ID3D11DeviceContext::VSSetShader,0)||
                !Stage(&ID3D11DeviceContext::PSGetShader,&ID3D11DeviceContext::PSSetShader,1)||
                !Stage(&ID3D11DeviceContext::GSGetShader,&ID3D11DeviceContext::GSSetShader,3)||
                !Stage(&ID3D11DeviceContext::HSGetShader,&ID3D11DeviceContext::HSSetShader,4)||
                !Stage(&ID3D11DeviceContext::DSGetShader,&ID3D11DeviceContext::DSSetShader,5))return false;
            std::array<ID3D11Buffer*,4> so{};immediate_->SOGetTargets(4,so.data());
            std::array<Ptr<ID3D11Buffer>,4> owners,mappedStreams;std::array<ID3D11Buffer*,4> mappedSO{};UINT streamCount=0;
            for(UINT i=0;i<4;++i)owners[i].Attach(so[i]);
            for(UINT i=0;i<4;++i){if(!so[i])continue;
                if(streamTargets_[i].Get()!=so[i])return Fail("stream_output_untracked");
                if(streamOffsets_[i]==UINT(-1))return Fail("stream_output_append");
                D3D11_BUFFER_DESC desc{};so[i]->GetDesc(&desc);
                if(streamOffsets_[i]>desc.ByteWidth||streamOffsets_[i]%4)return Fail("stream_output_offset");
                if(auto copy=Resource(so[i],true))copy->QueryInterface(IID_PPV_ARGS(&mappedStreams[i]));
                mappedSO[i]=mappedStreams[i].Get();streamCount=i+1;
            }
            if(streamCount){if(!failure_.empty())return false;deferred_->SOSetTargets(streamCount,mappedSO.data(),streamOffsets_.data());++streamDraws_;}
            Ptr<ID3D11InputLayout> layout;immediate_->IAGetInputLayout(&layout);deferred_->IASetInputLayout(layout.Get());
            D3D11_PRIMITIVE_TOPOLOGY topology{};immediate_->IAGetPrimitiveTopology(&topology);deferred_->IASetPrimitiveTopology(topology);
            std::array<ID3D11Buffer*,32> vb{};std::array<UINT,32> stride{},offset{};immediate_->IAGetVertexBuffers(0,32,vb.data(),stride.data(),offset.data());
            std::array<Ptr<ID3D11Buffer>,32> originals,copies;std::array<ID3D11Buffer*,32> mapped{};
            for(unsigned i=0;i<32;++i){originals[i].Attach(vb[i]);copies[i]=Buffer<ID3D11Buffer>(vb[i]);mapped[i]=copies[i].Get();}deferred_->IASetVertexBuffers(0,32,mapped.data(),stride.data(),offset.data());
            Ptr<ID3D11Buffer> ib;DXGI_FORMAT format{};UINT start=0;immediate_->IAGetIndexBuffer(&ib,&format,&start);auto indices=Buffer<ID3D11Buffer>(ib.Get());deferred_->IASetIndexBuffer(indices.Get(),format,start);
            Ptr<ID3D11RasterizerState> rs;immediate_->RSGetState(&rs);deferred_->RSSetState(rs.Get());
            std::array<D3D11_VIEWPORT,16> vp{};std::array<D3D11_RECT,16> sc{};UINT nv=16,ns=16;immediate_->RSGetViewports(&nv,vp.data());immediate_->RSGetScissorRects(&ns,sc.data());deferred_->RSSetViewports(nv,vp.data());deferred_->RSSetScissorRects(ns,sc.data());
            Ptr<ID3D11BlendState> blend;std::array<FLOAT,4> factors{};UINT mask=0;immediate_->OMGetBlendState(&blend,factors.data(),&mask);deferred_->OMSetBlendState(blend.Get(),factors.data(),mask);
            Ptr<ID3D11DepthStencilState> ds;UINT ref=0;immediate_->OMGetDepthStencilState(&ds,&ref);deferred_->OMSetDepthStencilState(ds.Get(),ref);
        }
        const UINT slots=device_->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        std::array<ID3D11UnorderedAccessView*,64> uav{};
        std::array<ID3D11RenderTargetView*,8> rt{};Ptr<ID3D11DepthStencilView> ds;
        if(compute)immediate_->CSGetUnorderedAccessViews(0,slots,uav.data());
        else {immediate_->OMGetRenderTargets(8,rt.data(),&ds);immediate_->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,slots,uav.data());}
        std::array<Ptr<ID3D11UnorderedAccessView>,64> uavOwners,uavCopies;std::array<ID3D11UnorderedAccessView*,64> mappedU{};std::array<UINT,64> keep{};keep.fill(UINT(-1));
        for(UINT i=0;i<slots;++i){uavOwners[i].Attach(uav[i]);uavCopies[i]=View(uav[i],true);mappedU[i]=uavCopies[i].Get();}
        if(compute)deferred_->CSSetUnorderedAccessViews(0,slots,mappedU.data(),keep.data());
        else{std::array<Ptr<ID3D11RenderTargetView>,8> owners,copies;std::array<ID3D11RenderTargetView*,8> mapped{};UINT n=0;
            for(UINT i=0;i<8;++i){owners[i].Attach(rt[i]);copies[i]=View(rt[i],true);mapped[i]=copies[i].Get();if(mapped[i])n=i+1;}
            auto depth=View(ds.Get(),true);
            if(n==slots)deferred_->OMSetRenderTargets(n,mapped.data(),depth.Get());
            else deferred_->OMSetRenderTargetsAndUnorderedAccessViews(n,mapped.data(),depth.Get(),n,slots-n,mappedU.data()+n,keep.data()+n);
        }return failure_.empty();
    }
    void ExternalWrites(bool compute){
        auto touch=[&](ID3D11View* v){if(v){Ptr<ID3D11Resource> r;v->GetResource(&r);++versions_[r.Get()];v->Release();}};
        const UINT count=device_->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        std::array<ID3D11UnorderedAccessView*,64> u{};
        if(compute)immediate_->CSGetUnorderedAccessViews(0,count,u.data());
        else {std::array<ID3D11RenderTargetView*,8> rt{};Ptr<ID3D11DepthStencilView> ds;immediate_->OMGetRenderTargets(8,rt.data(),&ds);
            for(auto v:rt)touch(v);if(ds){D3D11_DEPTH_STENCIL_VIEW_DESC d{};ds->GetDesc(&d);if((d.Flags&3)!=3){Ptr<ID3D11Resource> r;ds->GetResource(&r);++versions_[r.Get()];}}
            immediate_->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,count,u.data());
            std::array<ID3D11Buffer*,4> so{};immediate_->SOGetTargets(4,so.data());
            for(auto b:so)if(b){++versions_[b];b->Release();}}
        for(UINT i=0;i<count;++i)touch(u[i]);
    }
public:
    void Cancel(){recording_=false;images_.clear();versions_.clear();streamTargets_={};memoryAdapter_.Reset();deferred1_.Reset();deferred_.Reset();source1_.Reset();immediate_.Reset();device_.Reset();}
    bool Matches(ID3D11DeviceContext* c)const{return c==immediate_.Get()||c==source1_.Get();}
    void Reject(const char* reason){Fail(reason);}
    bool Begin(ID3D11DeviceContext* c,bool selectedProducer,uint64_t limit=0){
        if(recording_||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        images_.clear();versions_.clear();streamTargets_={};streamOffsets_={};failure_.clear();
        bytes_=draws_=dispatches_=operations_=snapshots_=streamDraws_=0;memoryBudget_=memoryUsage_=0;memoryAdapter_.Reset();automaticBudget_=limit==0;
        immediate_=c;c->GetDevice(&device_);c->QueryInterface(IID_PPV_ARGS(&source1_));
        if(automaticBudget_){Ptr<IDXGIDevice> dxgi;Ptr<IDXGIAdapter> adapter;device_.As(&dxgi);
            if(dxgi&&SUCCEEDED(dxgi->GetAdapter(&adapter)))adapter.As(&memoryAdapter_);
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if(memoryAdapter_&&SUCCEEDED(memoryAdapter_->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info))&&info.Budget){
                memoryBudget_=info.Budget;memoryUsage_=info.CurrentUsage;const uint64_t reserve=512ull*1024*1024;
                limit=info.Budget>info.CurrentUsage+reserve?(std::min)(10ull*1024*1024*1024,info.Budget-info.CurrentUsage-reserve):0;
            }else limit=6ull*1024*1024*1024;
        }
        limit_=limit;
        if(!limit_)return Fail("resource_budget_unavailable");
        if(FAILED(device_->CreateDeferredContext(0,&deferred_)))return Fail("deferred_context");deferred_.As(&deferred1_);
        selectedProducer_=selectedProducer;recording_=true;return true;
    }
    bool Active()const{return recording_;}
    void StreamTargets(ID3D11DeviceContext* c,UINT count,ID3D11Buffer*const* buffers,const UINT* offsets) override{
        if(!recording_)return;
        if(!Matches(c)||count>4||(count&&(!buffers||!offsets))){Fail("stream_output_binding");return;}
        streamTargets_={};streamOffsets_={};for(UINT i=0;i<count;++i){streamTargets_[i]=buffers[i];streamOffsets_[i]=offsets[i];}
    }
    void DrawCommand(const Draw& d){
        if(!recording_)return;Internal guard;if(producer!=selectedProducer_){ExternalWrites(false);return;}
        if(!State(false))return;
        switch(d.kind){case 0:deferred_->DrawIndexed(d.count,d.start,d.base);break;case 1:deferred_->Draw(d.count,d.start);break;
            case 2:deferred_->DrawIndexedInstanced(d.count,d.instances,d.start,d.base,d.first);break;
            case 3:deferred_->DrawInstanced(d.count,d.instances,d.start,d.first);break;
            case 4:{auto b=Buffer<ID3D11Buffer>(d.arguments);deferred_->DrawIndexedInstancedIndirect(b.Get(),d.offset);break;}
            case 5:{auto b=Buffer<ID3D11Buffer>(d.arguments);deferred_->DrawInstancedIndirect(b.Get(),d.offset);break;}
            default:Fail("draw_kind");return;}
        ++draws_;
    }
    void Dispatch(UINT x,UINT y,UINT z,ID3D11Buffer* indirect=nullptr,UINT offset=0){
        if(!recording_)return;Internal guard;if(producer!=selectedProducer_){ExternalWrites(true);return;}if(!State(true))return;
        if(indirect){auto b=Buffer<ID3D11Buffer>(indirect);deferred_->DispatchIndirect(b.Get(),offset);}else deferred_->Dispatch(x,y,z);++dispatches_;
    }
    void Operation(unsigned kind,ID3D11Resource* dst,ID3D11Resource* src,ID3D11View* view,UINT sub,UINT sourceSub,
        UINT x,UINT y,UINT z,const D3D11_BOX* box,const void* data,UINT rowPitch,UINT depthPitch,UINT flags,DXGI_FORMAT format,
        const D3D11_RECT* rectangles=nullptr,UINT rectangleCount=0){
        if(!recording_)return;Internal guard;
        // An opaque list can mutate inputs in either domain. Its contents are
        // not observed here, so never accept a timing that silently omits it.
        if(kind==11){Fail("nested_command_list");return;}
        Ptr<ID3D11Resource> viewResource;if(view)view->GetResource(&viewResource);if(!dst)dst=viewResource.Get();
        if(kind==0)return;
        if(kind==1||producer!=selectedProducer_){if(dst)++versions_[dst];return;}
        if(kind==2){auto a=Resource(src),b=Resource(dst,true);if(a&&b)deferred_->CopySubresourceRegion(b,sub,x,y,z,a,sourceSub,box);}
        else if(kind==3){auto a=Resource(src),b=Resource(dst,true,true);if(a&&b)deferred_->CopyResource(b,a);}
        else if(kind==4){auto b=Resource(dst,true);if(b&&data){
            if(deferred1_)deferred1_->UpdateSubresource1(b,sub,box,data,rowPitch,depthPitch,0);
            else if(box&&(box->left||box->top||box->front))Fail("deferred_partial_update_requires_context1");
            else deferred_->UpdateSubresource(b,sub,box,data,rowPitch,depthPitch);
        }else Fail("update_data");}
        else if(kind==5){auto a=Resource(src),b=Resource(dst,true);if(a&&b)deferred_->ResolveSubresource(b,sub,a,sourceSub,format);}
        else if(kind==6){auto v=View(static_cast<ID3D11ShaderResourceView*>(view),true);if(v)deferred_->GenerateMips(v.Get());}
        else if(kind==7){auto v=View(static_cast<ID3D11RenderTargetView*>(view),true,WholeView(view));if(v&&data)deferred_->ClearRenderTargetView(v.Get(),static_cast<const FLOAT*>(data));}
        else if(kind==8){auto v=View(static_cast<ID3D11UnorderedAccessView*>(view),true,WholeView(view));if(v&&data)deferred_->ClearUnorderedAccessViewUint(v.Get(),static_cast<const UINT*>(data));}
        else if(kind==9){auto v=View(static_cast<ID3D11UnorderedAccessView*>(view),true,WholeView(view));if(v&&data)deferred_->ClearUnorderedAccessViewFloat(v.Get(),static_cast<const FLOAT*>(data));}
        else if(kind==10){auto v=View(static_cast<ID3D11DepthStencilView*>(view),true,(flags&3)==3&&WholeView(view));if(v&&data)deferred_->ClearDepthStencilView(v.Get(),flags,*static_cast<const FLOAT*>(data),UINT8(x));}
        else if(kind==12&&deferred1_){auto a=Resource(src),b=Resource(dst,true);if(a&&b)deferred1_->CopySubresourceRegion1(b,sub,x,y,z,a,sourceSub,box,flags);}
        else if(kind==13&&deferred1_){auto b=Resource(dst,true);if(b&&data)deferred1_->UpdateSubresource1(b,sub,box,data,rowPitch,depthPitch,flags);}
        else if(kind==14&&deferred1_){if(auto b=Resource(dst,true))deferred1_->DiscardResource(b);}
        else if((kind==15||kind==16||kind==17)&&deferred1_&&view){
            Ptr<ID3D11View> v;Ptr<ID3D11RenderTargetView> rt;Ptr<ID3D11DepthStencilView> ds;Ptr<ID3D11ShaderResourceView> sr;Ptr<ID3D11UnorderedAccessView> ua;
            if(SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&rt))))v=View(rt.Get(),true);
            else if(SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&ds))))v=View(ds.Get(),true);
            else if(SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&sr))))v=View(sr.Get(),true);
            else if(SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&ua))))v=View(ua.Get(),true);
            if(!v){Fail("extended_view");return;}
            if(kind==15)deferred1_->DiscardView(v.Get());
            else if(kind==17)deferred1_->DiscardView1(v.Get(),rectangles,rectangleCount);
            else if(data)deferred1_->ClearView(v.Get(),static_cast<const FLOAT*>(data),rectangles,rectangleCount);
        }
        else Fail("resource_operation");++operations_;
    }
    JSON Finish(const std::vector<ID3D11Texture2D*>& outputs,unsigned repeats=5){
        recording_=false;Internal guard;
        JSON r={{"complete",false},{"producer",selectedProducer_},{"draws",draws_},{"dispatches",dispatches_},{"operations",operations_},
            {"resourceBytes",bytes_},{"resources",images_.size()},{"snapshots",snapshots_},{"failure",failure_},
            {"resourceLimit",limit_},{"automaticResourceBudget",automaticBudget_},{"adapterBudget",memoryBudget_},{"adapterUsageAtStart",memoryUsage_},
            {"streamDraws",streamDraws_},{"streamReplayPolicy","owned_explicit_offsets"},
            {"snapshotTrafficTimed",false},{"cpuCaptureTimed",false},{"productionPerformanceMeasured",false},
            {"measurement","frozen GPU workload replay including recorded state application"},
            {"retainedSharedNativeWorkIncluded",!selectedProducer_},{"cpuUploadCostIncluded",false}};
        auto done=[&]{Cancel();return r;};
        if(!failure_.empty()||!draws_||outputs.empty())return done();
        Ptr<ID3D11CommandList> list;if(FAILED(deferred_->FinishCommandList(FALSE,&list))){r["failure"]="finish_command_list";return done();}
        std::vector<std::pair<Ptr<ID3D11Texture2D>,Ptr<ID3D11Texture2D>>> checks;
        for(auto output:outputs){auto it=images_.find({output,versions_[output]});if(!output||it==images_.end()){r["failure"]="output_not_recorded";return done();}
            Ptr<ID3D11Texture2D> copy;it->second.copy.As(&copy);if(!copy){r["failure"]="output_type";return done();}checks.emplace_back(output,copy);}
        auto reset=[&]{for(auto& [_,image]:images_)if(image.seed)immediate_->CopyResource(image.copy.Get(),image.seed.Get());};
        reset();immediate_->ExecuteCommandList(list.Get(),TRUE);JSON compare=JSON::array();bool equal=true;
        for(auto& [a,b]:checks){auto result=afw_native_mirror::ImageComparison::Compare(immediate_.Get(),a.Get(),b.Get());equal&=result.value("available",false)&&result.value("changedPixels",uint64_t(-1))==0;compare.push_back(result);}
        r["outputs"]=compare;if(!equal){r["failure"]="replay_pixels_differ";return done();}
        for(unsigned warm=0;warm<3;++warm){reset();immediate_->ExecuteCommandList(list.Get(),TRUE);}
        std::vector<double> times;
        for(unsigned iteration=0;iteration<repeats;++iteration){
            D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT,0};Ptr<ID3D11Query> disjoint,start,end;
            if(FAILED(device_->CreateQuery(&qd,&disjoint))){r["failure"]="query_creation";return done();}qd.Query=D3D11_QUERY_TIMESTAMP;
            if(FAILED(device_->CreateQuery(&qd,&start))||FAILED(device_->CreateQuery(&qd,&end))){r["failure"]="query_creation";return done();}
            reset();immediate_->Begin(disjoint.Get());immediate_->End(start.Get());immediate_->ExecuteCommandList(list.Get(),TRUE);immediate_->End(end.Get());immediate_->End(disjoint.Get());
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};UINT64 a=0,b=0;const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
            while(immediate_->GetData(disjoint.Get(),&clock,sizeof(clock),0)==S_FALSE&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
            if(clock.Disjoint||!clock.Frequency||immediate_->GetData(start.Get(),&a,sizeof(a),0)!=S_OK||immediate_->GetData(end.Get(),&b,sizeof(b),0)!=S_OK||b<a){r["failure"]="timestamp_unavailable";return done();}
            times.push_back(double(b-a)*1000.0/clock.Frequency);
        }
        for(auto& [a,b]:checks){auto result=afw_native_mirror::ImageComparison::Compare(immediate_.Get(),a.Get(),b.Get());
            if(!result.value("available",false)||result.value("changedPixels",uint64_t(-1))){r["failure"]="replay_drift";return done();}}
        r["gpuMs"]=times;auto sorted=times;std::sort(sorted.begin(),sorted.end());r["medianGpuMs"]=sorted[sorted.size()/2];r["complete"]=true;return done();
    }
};
}
