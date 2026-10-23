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
    Ptr<ID3D11Buffer> queue_, args_;
    Ptr<ID3D11ShaderResourceView> demandSRV_, queueSRV_;
    Ptr<ID3D11UnorderedAccessView> demandUAV_, queueUAV_;
    UINT width_=0, height_=0, groups_=0;
public:
    void Reset(){*this=Queue{};}
    static UINT GroupCount(UINT width,UINT height){
        if(!width||!height||width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)return 0;
        const uint64_t count=uint64_t((width+7)/8)*((height+15)/16);
        return count<=D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION?UINT(count):0;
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
        bd={};bd.ByteWidth=12;bd.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
        const UINT initial[]{0,1,1};D3D11_SUBRESOURCE_DATA data{initial,0,0};
        return SUCCEEDED(device->CreateBuffer(&bd,&data,&args_));
    }
    ID3D11UnorderedAccessView* DemandUAV()const{return demandUAV_.Get();}
    void Dispatch(ID3D11DeviceContext* ctx,ID3D11ComputeShader* build,ID3D11ComputeShader* depth){
        auto* demand=demandSRV_.Get();auto* queue=queueUAV_.Get();const UINT reset=0;
        ctx->CSSetShaderResources(10,1,&demand);
        ctx->CSSetUnorderedAccessViews(4,1,&queue,&reset);
        ctx->CSSetShader(build,nullptr,0);ctx->Dispatch((groups_+63)/64,1,1);
        ID3D11UnorderedAccessView* emptyUAV=nullptr;ctx->CSSetUnorderedAccessViews(4,1,&emptyUAV,nullptr);
        ctx->CopyStructureCount(args_.Get(),0,queue);
        auto* source=queueSRV_.Get();ctx->CSSetShaderResources(11,1,&source);
        ctx->CSSetShader(depth,nullptr,0);ctx->DispatchIndirect(args_.Get(),0);
        ID3D11ShaderResourceView* emptySRV[2]{};ctx->CSSetShaderResources(10,2,emptySRV);
    }
};
}
