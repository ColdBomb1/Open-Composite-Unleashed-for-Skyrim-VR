#pragma once
#include "AFWFinishedEyeWorld.h"

namespace afw_finished_player {
// A quarter-resolution hierarchy of observed world color. No full-size copy,
// readback, allocation or shader compilation during Execute.
class Background {
    using Plane=afw_finished_world::Plane;
    template<class T>using Ptr=afw_finished_world::Ptr<T>;
    Ptr<ID3D11ComputeShader> shader_,edgeShader_;
    Ptr<ID3D11Buffer> size_;
    std::array<Plane,7> color_,depth_;
    std::array<std::array<UINT,2>,7> dimensions_{};
    UINT count_=0,width_=0,height_=0;
    static bool Make(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,Plane& p){
        D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=format;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        return SUCCEEDED(d->CreateTexture2D(&td,nullptr,&p.texture))&&SUCCEEDED(d->CreateShaderResourceView(p.texture.Get(),nullptr,&p.srv))&&SUCCEEDED(d->CreateUnorderedAccessView(p.texture.Get(),nullptr,&p.uav));
    }
public:
    bool Prepare(ID3D11Device* device,afw_finished_world::Bytecode code,UINT width,UINT height,afw_finished_world::Bytecode edgeCode={}){
        *this=Background{};if(!code.data&&!code.size)return true;
        if(!device||!code.data||!code.size||width<2||height<2||width>8192||height>16384)return false;
        if(FAILED(device->CreateComputeShader(code.data,code.size,nullptr,&shader_)))return false;
        if((edgeCode.data||edgeCode.size)&&(!edgeCode.data||!edgeCode.size||FAILED(device->CreateComputeShader(edgeCode.data,edgeCode.size,nullptr,&edgeShader_))))return false;
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(device->CreateBuffer(&bd,nullptr,&size_)))return false;
        width_=width;height_=height;
        do{width=(width+3)/4;height=(height+3)/4;dimensions_[count_]={width,height};
            if(!Make(device,width,height,DXGI_FORMAT_R8G8B8A8_UNORM,color_[count_])||!Make(device,width,height,DXGI_FORMAT_R32_FLOAT,depth_[count_]))return false;
            ++count_;
        }while((width>1||height>1)&&count_<7);
        return width==1&&height==1;
    }
    void Execute(ID3D11DeviceContext* c,ID3D11ShaderResourceView* color,ID3D11ShaderResourceView* depth,const afw_finished_world::EdgeEvidence* edge=nullptr){
        if(!shader_)return;
        UINT w=width_,h=height_;
        c->CSSetShader(shader_.Get(),nullptr,0);c->CSSetConstantBuffers(0,1,size_.GetAddressOf());
        for(UINT i=0;i<count_;++i){
            const bool guided=i==0&&edge&&edgeShader_;
            c->CSSetShader(guided?edgeShader_.Get():shader_.Get(),nullptr,0);
            ID3D11ShaderResourceView* evidence=guided?edge->confidence:nullptr;
            c->CSSetShaderResources(12,1,&evidence);
            const std::array<UINT,4> size{w,h,dimensions_[i][0],dimensions_[i][1]};
            c->UpdateSubresource(size_.Get(),0,nullptr,size.data(),0,0);
            ID3D11ShaderResourceView* inputs[]{color,depth};c->CSSetShaderResources(0,2,inputs);
            ID3D11UnorderedAccessView* outputs[]{color_[i].uav.Get(),depth_[i].uav.Get()};c->CSSetUnorderedAccessViews(0,2,outputs,nullptr);
            c->Dispatch((size[2]+7)/8,(size[3]+7)/8,1);
            ID3D11ShaderResourceView* noViews[2]{};ID3D11UnorderedAccessView* noOutputs[2]{};
            c->CSSetShaderResources(0,2,noViews);c->CSSetUnorderedAccessViews(0,2,noOutputs,nullptr);
            color=color_[i].srv.Get();depth=depth_[i].srv.Get();w=size[2];h=size[3];
        }
    }
    void Bind(ID3D11DeviceContext* c)const{
        std::array<ID3D11ShaderResourceView*,7> views{};for(UINT i=0;i<count_;++i)views[i]=color_[i].srv.Get();
        c->CSSetShaderResources(5,7,views.data());
    }
};
}
