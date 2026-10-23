// Compare the actual fused producer to the existing two runtime producers.
#define NOMINMAX
#include <Windows.h>
#include <d3d11_1.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <iostream>
#include <vector>
#include <stdexcept>
#include <cstring>
#include "../OpenOVR/Compositor/AFWNativeHands.h"
#include "../OpenOVR/Compositor/AFWDepthExtract.h"
using Microsoft::WRL::ComPtr;
static uint64_t checks=0,pixels=0;
static void Check(bool ok,const char* message){++checks;if(!ok)throw std::runtime_error(message);}
static void HR(HRESULT hr){if(FAILED(hr)){std::cerr<<"HRESULT="<<std::hex<<hr<<std::dec<<'\n';}Check(SUCCEEDED(hr),"D3D call failed");}
#include "AFWBandwidthBenchmark.h"
static std::vector<unsigned char> Read(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t,unsigned bpp){
    D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging));c->CopyResource(staging.Get(),t);
    D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
    std::vector<unsigned char> out(size_t(td.Width)*td.Height*bpp);
    for(UINT y=0;y<td.Height;++y)memcpy(out.data()+size_t(y)*td.Width*bpp,static_cast<char*>(map.pData)+size_t(y)*map.RowPitch,td.Width*bpp);
    c->Unmap(staging.Get(),0);return out;
}
int main(int argc,char**argv)try{
    const bool hardware=argc>1&&std::string(argv[1])=="--hardware",bench=argc>2&&std::string(argv[2])=="--benchmark";
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        bench?0:D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;if(!bench)HR(d.As(&messages));
    ComPtr<ID3DBlob> code,error;HR(D3DCompile(afw_depth_extract::Shader,sizeof(afw_depth_extract::Shader)-1,nullptr,nullptr,nullptr,
        "CS_DepthExtract","cs_5_0",0,0,&code,&error));ComPtr<ID3D11ComputeShader> extract;
    HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&extract));
#ifdef OCU_AFW_DEPTH_HANDS_BYTECODE
    ComPtr<ID3DBlob> fusedCode;
    HR(D3DCompile(afw_native_hands::ExtractShader,sizeof(afw_native_hands::ExtractShader)-1,nullptr,nullptr,nullptr,
        "main","cs_5_0",D3DCOMPILE_IEEE_STRICTNESS,0,&fusedCode,&error));
    Check(fusedCode->GetBufferSize()==sizeof(afw_depth_hands_bytecode::Code)&&
        !memcmp(fusedCode->GetBufferPointer(),afw_depth_hands_bytecode::Code,fusedCode->GetBufferSize()),"embedded shader stale");
#endif
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> bounds,prior;HR(d->CreateBuffer(&bd,nullptr,&bounds));bd.ByteWidth=1024;HR(d->CreateBuffer(&bd,nullptr,&prior));
    ComPtr<ID3D11DeviceContext1> c1;HR(c.As(&c1));
    afw_native_hands::Visibility visibility;
    for(UINT w:bench?std::vector<UINT>{5156}:std::vector<UINT>{34,66,5156}){
        const UINT h=bench?2578:19;const size_t n=size_t(w)*h;
        auto texture=[&](DXGI_FORMAT format,UINT bind,const void* data,UINT bpp){
            D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.Format=format;td.BindFlags=bind;
            td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;D3D11_SUBRESOURCE_DATA init{data,w*bpp,0};
            ComPtr<ID3D11Texture2D> result;HR(d->CreateTexture2D(&td,data?&init:nullptr,&result));return result;};
        std::vector<uint32_t> material(n),final(n);std::vector<uint8_t> coverage(n);
        for(size_t i=0;i<n;++i){uint32_t z=uint32_t((i*65537+17)%0x1000000);
            if(i%13==0)z=0xffffff;if(i%17==0)z=0;
            material[i]=z|((i%256)<<24);
            const int offset=int(i%9)-4;const uint32_t f=uint32_t(std::clamp(int(z)+offset,0,0xffffff));
            final[i]=f|(((i+17)%256)<<24);coverage[i]=i%4==0?255:(i%4==1?7:0);
        }
        auto main=texture(DXGI_FORMAT_R24G8_TYPELESS,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL,material.data(),4);
        auto finalCopy=texture(DXGI_FORMAT_R24G8_TYPELESS,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL,final.data(),4);
        auto mask=texture(DXGI_FORMAT_R8_UINT,D3D11_BIND_SHADER_RESOURCE,coverage.data(),1);
        auto intermediate=texture(DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,nullptr,4);
        ComPtr<ID3D11ShaderResourceView> rawView;D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;HR(d->CreateShaderResourceView(main.Get(),&sv,&rawView));
        ComPtr<ID3D11UnorderedAccessView> depthOut;HR(d->CreateUnorderedAccessView(intermediate.Get(),nullptr,&depthOut));
        const uint64_t identity=reinterpret_cast<uint64_t>(main.Get());
        Check(visibility.Snapshot(c.Get(),12,identity,mask.Get(),main.Get()),"snapshot failed");
        c->CopyResource(main.Get(),finalCopy.Get()); // changed final visibility after material boundary
        auto request=[&](UINT eye){afw_native_hands::ExtractRequestV1 r;r.sequence=12;r.eye=eye;r.mainDepthIdentity=identity;
            r.mainDepth=main.Get();r.rect={eye*w/2,0,0,(eye+1)*w/2,h,1};return r;};
        auto baseline=[&](UINT eye){const auto r=request(eye);afw_depth_extract::Bounds b;
            Check(afw_depth_extract::Select(w,h,&r.rect,b),"baseline bounds");
            Check(afw_depth_extract::Run(c.Get(),extract.Get(),rawView.Get(),depthOut.Get(),bounds.Get(),b),"baseline extraction");
            afw_native_hands::RequestV1 old;old.sequence=12;old.eye=eye;old.mainDepthIdentity=identity;old.finalDepth=intermediate.Get();old.rect=r.rect;
            afw_native_hands::ResultV1 out;HR(visibility.Resolve(c.Get(),old,out));Check(afw_native_hands::Usable(old,out),"baseline result");return out;};
        auto fused=[&](UINT eye){const auto r=request(eye);afw_native_hands::ExtractResultV1 out;
            Check(visibility.Extract(c.Get(),r,out)==S_OK,"fused extraction");Check(afw_native_hands::Usable(r,out),"fused result");return out;};
        // All state changes made by the fused producer must be private to its command list.
        UINT first=16,length=16;c1->CSSetConstantBuffers1(0,1,prior.GetAddressOf(),&first,&length);
        c->CSSetShader(extract.Get(),nullptr,0);c->CSSetShaderResources(0,1,rawView.GetAddressOf());
        c->CSSetUnorderedAccessViews(0,1,depthOut.GetAddressOf(),nullptr);
        std::vector<unsigned char> priorLeftDepth,priorLeftMask;
        for(UINT eye=0;eye<2;++eye){
            if(eye==1){
                // Prove the next submission reads changed live depth and does
                // not overwrite the other rectangle of the paired output.
                D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
                ComPtr<ID3D11DepthStencilView> dsv;HR(d->CreateDepthStencilView(main.Get(),&dv,&dsv));
                c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.375f,0);
            }
            auto old=baseline(eye);auto expectedZ=Read(d.Get(),c.Get(),intermediate.Get(),4),expectedM=Read(d.Get(),c.Get(),old.mask,1);old.mask->Release();
            auto out=fused(eye);auto actualZ=Read(d.Get(),c.Get(),out.depth,4),actualM=Read(d.Get(),c.Get(),out.mask,1);
            out.depth->Release();out.mask->Release();
            for(size_t i=0;i<n;++i)if(i%w>=eye*w/2&&i%w<(eye+1)*w/2){
                Check(!memcmp(actualZ.data()+i*4,expectedZ.data()+i*4,4),"depth differs");Check(actualM[i]==expectedM[i],"hand mask differs");++pixels;}
            if(!eye){priorLeftDepth=actualZ;priorLeftMask=actualM;}
            else for(UINT y=0;y<h;++y){const size_t offset=size_t(y)*w;
                Check(!memcmp(actualZ.data()+offset*4,priorLeftDepth.data()+offset*4,w/2*4),"second eye changed first depth");
                Check(!memcmp(actualM.data()+offset,priorLeftMask.data()+offset,w/2),"second eye changed first mask");}
            ComPtr<ID3D11ComputeShader> cs;c->CSGetShader(&cs,nullptr,nullptr);Check(cs==extract,"shader restoration");
            ComPtr<ID3D11Buffer> cb;UINT f=0,l=0;c1->CSGetConstantBuffers1(0,1,&cb,&f,&l);Check(cb==prior&&f==first&&l==length,"CB range restoration");
            ComPtr<ID3D11UnorderedAccessView> u;c->CSGetUnorderedAccessViews(0,1,&u);Check(u==depthOut,"UAV restoration");
            ComPtr<ID3D11ShaderResourceView> s;c->CSGetShaderResources(0,1,&s);Check(s==rawView,"SRV restoration");
        }
        c->ClearState();
        D3D11_DEPTH_STENCIL_VIEW_DESC incomingDesc{};incomingDesc.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;
        incomingDesc.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;ComPtr<ID3D11DepthStencilView> incomingDSV;
        HR(d->CreateDepthStencilView(main.Get(),&incomingDesc,&incomingDSV));c->OMSetRenderTargets(0,nullptr,incomingDSV.Get());
        auto withDSV=fused(0);withDSV.depth->Release();withDSV.mask->Release();
        ComPtr<ID3D11DepthStencilView> restoredDSV;c->OMGetRenderTargets(0,nullptr,&restoredDSV);
        Check(restoredDSV==incomingDSV,"source DSV binding not restored");c->ClearState();
        const auto before=visibility.resolves;
        for(UINT variant=0;variant<6;++variant){auto bad=request(0);
            if(variant==0)++bad.sequence;if(variant==1)bad.eye=2;if(variant==2)++bad.mainDepthIdentity;
            if(variant==3)++bad.rect.right;if(variant==4)--bad.byteSize;if(variant==5)bad.mainDepth=finalCopy.Get();
            afw_native_hands::ExtractResultV1 out;Check(visibility.Extract(c.Get(),bad,out)!=S_OK&&!out.mask&&!out.depth,"invalid request leaked result");}
        Check(visibility.resolves==before,"rejected extraction issued work");
        ComPtr<ID3D11DeviceContext> foreign;HR(d->CreateDeferredContext(0,&foreign));afw_native_hands::ExtractResultV1 rejected;
        Check(visibility.Extract(foreign.Get(),request(0),rejected)!=S_OK,"foreign context accepted");
        ComPtr<ID3D11Predicate> predicate;D3D11_QUERY_DESC pq{D3D11_QUERY_OCCLUSION_PREDICATE,0};HR(d->CreatePredicate(&pq,&predicate));
        c->Begin(predicate.Get());c->End(predicate.Get());c->SetPredication(predicate.Get(),TRUE);
        Check(visibility.Extract(c.Get(),request(0),rejected)!=S_OK,"predicated context accepted");c->SetPredication(nullptr,FALSE);
        if(bench)for(UINT density:{0u,1u,5u,25u,100u}){
            for(size_t i=0;i<n;++i)coverage[i]=(i%(w/2))<(w/2*density/100)?255:0;
            c->UpdateSubresource(mask.Get(),0,nullptr,coverage.data(),w,0);
            c->CopyResource(main.Get(),finalCopy.Get());
            for(UINT eye=0;eye<2;++eye){auto old=baseline(eye);
                auto expectedZ=Read(d.Get(),c.Get(),intermediate.Get(),4),expectedM=Read(d.Get(),c.Get(),old.mask,1);old.mask->Release();
                auto out=fused(eye);auto actualZ=Read(d.Get(),c.Get(),out.depth,4),actualM=Read(d.Get(),c.Get(),out.mask,1);out.depth->Release();out.mask->Release();
                for(UINT y=0;y<h;++y){const size_t offset=size_t(y)*w+eye*w/2;
                    Check(!memcmp(actualZ.data()+offset*4,expectedZ.data()+offset*4,w/2*4),"coverage fixture depth differs");
                    Check(!memcmp(actualM.data()+offset,expectedM.data()+offset,w/2),"coverage fixture mask differs");pixels+=w/2;}}
            const std::string label="depth-and-hands-coverage-"+std::to_string(density);
            BandwidthBenchmark(d.Get(),c.Get(),label.c_str(),[&](bool candidate){for(UINT eye=0;eye<2;++eye){
                if(candidate){auto out=fused(eye);out.depth->Release();out.mask->Release();}
                else{auto out=baseline(eye);out.mask->Release();}}});
        }
        visibility.Invalidate();afw_native_hands::ExtractResultV1 invalid;
        Check(visibility.Extract(c.Get(),request(0),invalid)!=S_OK&&!invalid.depth&&!invalid.mask,"invalidated snapshot accepted");
    }
    visibility.Release();c->ClearState();
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;HR(messages->GetMessage(i,nullptr,&size));std::vector<char> bytes(size);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(messages->GetMessage(i,m,&size));
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);}
    std::cout<<"PASS depth/hands exactPixels="<<pixels<<" checks="<<checks<<" hardware="<<hardware<<" debug="<<!bench<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
