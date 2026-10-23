#pragma once
#include "AFWCompactShaderBank.h"
#include "AFWReplayQueryGuard.h"
#include "AFWCompactColorTraceDense.h"
#include <d3d11_1.h>
#include <nlohmann/json.hpp>
#include <bit>

namespace afw_compact_trial {
// Cumulative color error after each original draw. GPU records are
// read once at frame end. This is a diagnostic, never an acceptance criterion.
class ColorTrace {
    template<class T>using Ptr=afw_compact_shader::Ptr<T>;
    using JSON=nlohmann::json;
    static constexpr UINT Limit=32768;
    static constexpr UINT RecordWords=32;
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11DeviceContext1> context_;
    Ptr<ID3DDeviceContextState> scratch_;
    Ptr<ID3D11ComputeShader> shader_;
    Ptr<ID3D11ComputeShader> denseScan_,denseReduce_;
    Ptr<ID3D11Buffer> groups_;
    Ptr<ID3D11UnorderedAccessView> groupUav_;
    Ptr<ID3D11Buffer> output_,readback_,constant_;
    Ptr<ID3D11UnorderedAccessView> uav_;
    std::map<std::pair<ID3D11Texture2D*,DXGI_FORMAT>,Ptr<ID3D11ShaderResourceView>> views_;
    struct Sample {Ptr<ID3D11ShaderResourceView> native,compact;std::array<UINT,8> cb;};
    std::vector<Sample> pending_;
    JSON records_=JSON::array();
    UINT failures_=0;
    bool dense_=false;
    Ptr<ID3D11ShaderResourceView> View(ID3D11Texture2D* t,DXGI_FORMAT format){
        const auto key=std::make_pair(t,format);if(auto i=views_.find(key);i!=views_.end())return i->second;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=format;sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MipLevels=1;
        Ptr<ID3D11ShaderResourceView> v;if(FAILED(device_->CreateShaderResourceView(t,&sd,&v)))return {};
        views_[key]=v;return v;
    }
public:
    void Reset(){pending_.clear();records_=JSON::array();views_.clear();failures_=0;}
    bool Begin(ID3D11DeviceContext* c,bool fullResolution=false){
        Reset();dense_=fullResolution;if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        if(context_) {if(context_.Get()!=c||!shader_||!uav_)return false;}
        else {
            c->GetDevice(&device_);Ptr<ID3D11Device1> d1;
            if(FAILED(c->QueryInterface(IID_PPV_ARGS(&context_)))||FAILED(device_.As(&d1)))return false;
            auto level=device_->GetFeatureLevel();D3D_FEATURE_LEVEL actual{};
            UINT flags=device_->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED?D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
            if(FAILED(d1->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),&actual,&scratch_)))return false;
            static const char* source=R"(
Texture2D<float4> Native:register(t0);Texture2D<float4> Compact:register(t1);
RWStructuredBuffer<uint> Result:register(u0);
cbuffer Probe:register(b0){uint2 Extent;uint NativeOrigin;uint CompactOrigin;uint Record;uint3 Padding;};
[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){
 uint2 q=min(((p.xy*2+1)*Extent)/128,Extent-1);
 float4 a=Native.Load(int3(q+uint2(NativeOrigin,0),0));
 float4 b=Compact.Load(int3(q+uint2(CompactOrigin,0),0));
 uint i=Record*32;InterlockedAdd(Result[i],1);
 if(any(!isfinite(a))||any(!isfinite(b))){InterlockedAdd(Result[i+7],1);return;}
 float4 delta=abs(a-b);float e=max(delta.x,max(delta.y,delta.z));
 if(e>0)InterlockedAdd(Result[i+1],1);
 if(e>.001)InterlockedAdd(Result[i+2],1);
 if(e>.01)InterlockedAdd(Result[i+3],1);
 if(e>.05)InterlockedAdd(Result[i+4],1);
 InterlockedMax(Result[i+5],asuint(e));
 if(delta.w>0)InterlockedAdd(Result[i+6],1);
})";
            Ptr<ID3DBlob> code,error;
            if(FAILED(D3DCompile(source,strlen(source),"AFW sparse color trace",nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error))||
               FAILED(device_->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader_)))return false;
            D3D11_BUFFER_DESC bd{};bd.ByteWidth=Limit*RecordWords*4;bd.BindFlags=D3D11_BIND_UNORDERED_ACCESS;bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;bd.StructureByteStride=4;
            if(FAILED(device_->CreateBuffer(&bd,nullptr,&output_))||FAILED(device_->CreateUnorderedAccessView(output_.Get(),nullptr,&uav_)))return false;
            bd.BindFlags=bd.MiscFlags=bd.StructureByteStride=0;bd.Usage=D3D11_USAGE_STAGING;bd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(device_->CreateBuffer(&bd,nullptr,&readback_)))return false;
            bd={};bd.ByteWidth=32;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            if(FAILED(device_->CreateBuffer(&bd,nullptr,&constant_)))return false;
        }
        if(dense_&&!denseReduce_){
            auto compile=[&](const char* entry,Ptr<ID3D11ComputeShader>& shader){
                Ptr<ID3DBlob> code,error;
                return SUCCEEDED(D3DCompile(DenseColorTraceSource,strlen(DenseColorTraceSource),"AFW full color trace",nullptr,nullptr,entry,"cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error))&&
                    SUCCEEDED(device_->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));
            };
            if(!compile("Scan",denseScan_)||!compile("Reduce",denseReduce_))return false;
            D3D11_BUFFER_DESC bd{};bd.ByteWidth=64*48;bd.BindFlags=D3D11_BIND_UNORDERED_ACCESS;bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;bd.StructureByteStride=48;
            if(FAILED(device_->CreateBuffer(&bd,nullptr,&groups_))||FAILED(device_->CreateUnorderedAccessView(groups_.Get(),nullptr,&groupUav_))){denseReduce_.Reset();return false;}
        }
        const UINT zero[4]{};c->ClearUnorderedAccessViewUint(uav_.Get(),zero);return true;
    }
    bool Queue(ID3D11Texture2D* native,ID3D11Texture2D* compact,UINT eye,UINT origin,JSON label){
        auto reject=[&](){++failures_;return false;};
        if(!uav_||!native||!compact||eye>1||origin>1||records_.size()>=Limit)return reject();
        D3D11_TEXTURE2D_DESC n{},s{};native->GetDesc(&n);compact->GetDesc(&s);
        if(!n.Width||(n.Width&1)||!n.Height||s.Width!=n.Width/2+origin||s.Height!=n.Height||
           n.Format!=s.Format||n.SampleDesc.Count!=1||s.SampleDesc.Count!=1||n.ArraySize!=1||s.ArraySize!=1||
           !(n.BindFlags&D3D11_BIND_SHADER_RESOURCE)||!(s.BindFlags&D3D11_BIND_SHADER_RESOURCE))return reject();
        if(n.Format!=DXGI_FORMAT_R11G11B10_FLOAT&&n.Format!=DXGI_FORMAT_R10G10B10A2_UNORM&&
           n.Format!=DXGI_FORMAT_R8G8B8A8_UNORM&&n.Format!=DXGI_FORMAT_R16_UNORM)return reject();
        auto a=View(native,n.Format),b=View(compact,s.Format);if(!a||!b)return reject();
        const UINT index=UINT(records_.size());label["eye"]=eye;label["format"]=UINT(n.Format);label["compactOrigin"]=origin;
        label["width"]=n.Width/2;label["height"]=n.Height;
        records_.push_back(std::move(label));pending_.push_back({a,b,{n.Width/2,n.Height,eye*(n.Width/2),origin,index,0,0,0}});return true;
    }
    void Flush(ID3D11DeviceContext* c){
        if(pending_.empty())return;
        if(c!=context_.Get()){failures_+=UINT(pending_.size());pending_.clear();return;}
        if(afw_native_mirror::QueryGuard::Inspect(c).Blocked()){
            for(const auto& p:pending_)records_[p.cb[4]]["skippedQuery"]=true;
            failures_+=UINT(pending_.size());pending_.clear();return;
        }
        Ptr<ID3DDeviceContextState> prior;context_->SwapDeviceContextState(scratch_.Get(),&prior);
        c->CSSetShader(shader_.Get(),nullptr,0);auto u=uav_.Get();auto cb=constant_.Get();
        c->CSSetUnorderedAccessViews(0,1,&u,nullptr);c->CSSetConstantBuffers(0,1,&cb);
        if(dense_){auto g=groupUav_.Get();c->CSSetUnorderedAccessViews(1,1,&g,nullptr);}
        for(const auto& p:pending_){c->UpdateSubresource(cb,0,nullptr,p.cb.data(),0,0);
            ID3D11ShaderResourceView* v[2]{p.native.Get(),p.compact.Get()};c->CSSetShaderResources(0,2,v);
            if(dense_){c->CSSetShader(denseScan_.Get(),nullptr,0);c->Dispatch(64,1,1);c->CSSetShader(denseReduce_.Get(),nullptr,0);c->Dispatch(1,1,1);}
            else c->Dispatch(8,8,1);}
        ID3D11ShaderResourceView* empty[2]{};c->CSSetShaderResources(0,2,empty);
        u=nullptr;c->CSSetUnorderedAccessViews(0,1,&u,nullptr);
        if(dense_)c->CSSetUnorderedAccessViews(1,1,&u,nullptr);
        context_->SwapDeviceContextState(prior.Get(),&scratch_);pending_.clear();
    }
    JSON Finish(ID3D11DeviceContext* c){
        Flush(c);JSON result={{"event","color_trace"},{"samplesPerComparison",dense_?JSON("width*height"):JSON(4096)},{"sparse",!dense_},{"performanceMeasured",false},
            {"failures",failures_},{"records",JSON::array()},{"readbackBytes",0}};
        if(records_.empty())return result;
        c->CopyResource(readback_.Get(),output_.Get());D3D11_MAPPED_SUBRESOURCE m{};
        if(FAILED(c->Map(readback_.Get(),0,D3D11_MAP_READ,0,&m))){result["readbackFailed"]=true;return result;}
        auto p=static_cast<const UINT*>(m.pData);
        for(size_t i=0;i<records_.size();++i){auto& r=records_[i];const auto v=p+i*RecordWords;
            r["samples"]=v[0];r["changedRGB"]=v[1];r["over001"]=v[2];r["over01"]=v[3];r["over05"]=v[4];
            r["maxRGB"]=std::bit_cast<float>(v[5]);r["changedAlpha"]=v[6];r["nonfinite"]=v[7];
            if(dense_)r["changedPixels"]=v[11];
            if(dense_&&v[0]&&!v[7]){
                auto pixel=[&](UINT index,UINT offset){
                    const UINT width=r["width"];JSON native=JSON::array(),compact=JSON::array();
                    for(UINT k=0;k<4;++k){native.push_back(std::bit_cast<float>(v[offset+k]));compact.push_back(std::bit_cast<float>(v[offset+4+k]));}
                    return JSON{{"x",index%width},{"y",index/width},{"native",native},{"compact",compact}};
                };
                r["maxRGBPixel"]=pixel(v[8],12);r["maxAlpha"]=std::bit_cast<float>(v[9]);r["maxAlphaPixel"]=pixel(v[10],20);
            }
        }
        c->Unmap(readback_.Get(),0);result["records"]=records_;result["readbackBytes"]=Limit*RecordWords*4;return result;
    }
};
}
