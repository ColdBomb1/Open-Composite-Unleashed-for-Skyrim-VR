#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>

namespace afw_repair {
// Private, GPU-only scratch. Failure/unsupported grids retain the dense repair.
// No CPU readback, output ownership change, or persistent image history.
class Queue {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11Texture2D> demand_;
    Ptr<ID3D11Buffer> queue_, args_, legacyArgs_;
    Ptr<ID3D11ShaderResourceView> demandSRV_, queueSRV_, argsSRV_;
    Ptr<ID3D11UnorderedAccessView> demandUAV_, queueUAV_, argsUAV_;
    UINT width_=0, height_=0, groups_=0;
    bool legacy_=false;
public:
    void Reset(){*this=Queue{};}
    static UINT GroupCount(UINT width,UINT height){
        if(!width||!height||width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)return 0;
        const uint64_t count=uint64_t((width+7)/8)*((height+15)/16);
        // Queue construction has 64 entries per group; execution uses a 2-D
        // indirect grid. A one-dimensional cap disabled repair at VR resolutions.
        return count<=uint64_t(D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION)*64?UINT(count):0;
    }
    bool Prepare(ID3D11Device* device,UINT width,UINT height){
        if(width==width_&&height==height_)return args_!=nullptr;
        Reset();width_=width;height_=height;groups_=GroupCount(width,height);
        if(!device||!groups_)return false;
        D3D11_TEXTURE2D_DESC td{};td.Width=(width+7)/8;td.Height=(height+15)/16;
        td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R32_UINT;
        td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        if(FAILED(device->CreateTexture2D(&td,nullptr,&demand_))||
           FAILED(device->CreateShaderResourceView(demand_.Get(),nullptr,&demandSRV_))||
           FAILED(device->CreateUnorderedAccessView(demand_.Get(),nullptr,&demandUAV_)))return false;
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=groups_*4;bd.StructureByteStride=4;
        bd.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};uv.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
        uv.Buffer.NumElements=groups_;uv.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_APPEND;
        if(FAILED(device->CreateBuffer(&bd,nullptr,&queue_))||
           FAILED(device->CreateShaderResourceView(queue_.Get(),nullptr,&queueSRV_))||
           FAILED(device->CreateUnorderedAccessView(queue_.Get(),&uv,&queueUAV_)))return false;
        bd={};bd.ByteWidth=32;bd.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS|D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        // xyz dispatch, executed count, dense flag, queued count, spare.
        const UINT initial[]{0,1,1,0,0,0,0,0};D3D11_SUBRESOURCE_DATA data{initial,0,0};
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=DXGI_FORMAT_R32_TYPELESS;
        sv.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;sv.BufferEx.NumElements=8;sv.BufferEx.Flags=D3D11_BUFFEREX_SRV_FLAG_RAW;
        uv={};uv.Format=DXGI_FORMAT_R32_TYPELESS;uv.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
        uv.Buffer.NumElements=8;uv.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;
        if(FAILED(device->CreateBuffer(&bd,&data,&args_)) ||
           FAILED(device->CreateShaderResourceView(args_.Get(),&sv,&argsSRV_)) ||
           FAILED(device->CreateUnorderedAccessView(args_.Get(),&uv,&argsUAV_))){Reset();return false;}
        bd={};bd.ByteWidth=12;bd.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
        if(FAILED(device->CreateBuffer(&bd,&data,&legacyArgs_))){Reset();return false;}
        return true;
    }
    ID3D11UnorderedAccessView* DemandUAV()const{return demandUAV_.Get();}
    ID3D11ShaderResourceView* DemandSRV()const{return demandSRV_.Get();}
    // Build once, then reuse the target list for color resolve and final hands.
    // Slot 4 / 10 belong to the caller outside this scope; append counters on a
    // restored caller UAV are kept. No GPU readback or CPU-visible count.
    void Build(ID3D11DeviceContext* ctx,ID3D11ComputeShader* build,ID3D11ComputeShader* arguments,
        ID3D11ShaderResourceView* demand=nullptr){
        Ptr<ID3D11ShaderResourceView> oldDemand;Ptr<ID3D11UnorderedAccessView> oldUAV;
        ctx->CSGetShaderResources(10,1,&oldDemand);ctx->CSGetUnorderedAccessViews(4,1,&oldUAV);
        if(!demand)demand=demandSRV_.Get();auto* queue=queueUAV_.Get();const UINT reset=0;
        ctx->CSSetShaderResources(10,1,&demand);
        ctx->CSSetUnorderedAccessViews(4,1,&queue,&reset);
        ctx->CSSetShader(build,nullptr,0);ctx->Dispatch((groups_+63)/64,1,1);
        ID3D11UnorderedAccessView* emptyUAV=nullptr;ctx->CSSetUnorderedAccessViews(4,1,&emptyUAV,nullptr);
        legacy_=arguments==nullptr;
        if(arguments){
            ctx->CopyStructureCount(args_.Get(),20,queue);
            auto* args=argsUAV_.Get();ctx->CSSetUnorderedAccessViews(4,1,&args,nullptr);
            ctx->CSSetShader(arguments,nullptr,0);ctx->Dispatch(1,1,1);
        }else{
            // The original one-dimensional route remains cheapest on small
            // grids. Only its legacy kernel may consume this argument layout.
            ctx->CopyStructureCount(legacyArgs_.Get(),0,queue);
        }
        auto* restoreUAV=oldUAV.Get();auto* restoreDemand=oldDemand.Get();
        ctx->CSSetUnorderedAccessViews(4,1,&restoreUAV,nullptr);
        ctx->CSSetShaderResources(10,1,&restoreDemand);
    }
    void Run(ID3D11DeviceContext* ctx,ID3D11ComputeShader* shader){
        ID3D11ShaderResourceView* old[2]{};ctx->CSGetShaderResources(14,2,old);
        ID3D11ShaderResourceView* source[]{queueSRV_.Get(),argsSRV_.Get()};ctx->CSSetShaderResources(14,2,source);
        ctx->CSSetShader(shader,nullptr,0);ctx->DispatchIndirect(legacy_?legacyArgs_.Get():args_.Get(),0);
        ctx->CSSetShaderResources(14,2,old);for(auto* view:old)if(view)view->Release();
    }
    void Dispatch(ID3D11DeviceContext* ctx,ID3D11ComputeShader* build,ID3D11ComputeShader* arguments,ID3D11ComputeShader* depth){
        Build(ctx,build,arguments);Run(ctx,depth);
    }
};
}
