#pragma once
#include "AFWLateColorIdentity.h"
#include <d3d11_1.h>
#include <wrl/client.h>
#include <array>
#include <vector>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <future>
#include <algorithm>
#include <stdexcept>

namespace afw_late_color {
using Microsoft::WRL::ComPtr;
// One-shot, opt-in observation of two actual late-color pairs, one per real eye.
// Original draws and all application bindings remain untouched. GPU copies are
// asynchronous; CPU readback is budgeted to 8 MiB per Tick, with no GPU waits.
class Capture {
    friend struct CaptureTestAccess;
    struct Plane {
        std::string name;ComPtr<ID3D11Resource> staging;
        UINT width=0,height=0,bpp=0,row=0;std::vector<uint8_t> bytes;
    };
    static constexpr uint64_t Budget=512ull*1024*1024;
    std::filesystem::path directory_;
    std::vector<Plane> planes_;
    std::ostringstream info_;
    ComPtr<ID3D11Query> ready_;
    ComPtr<ID3D11Resource> toneOutput_;
    ID3D11DeviceContext* context_=nullptr;
    DWORD owner_=0;
    uint64_t bytes_=0;
    uint32_t sequence_=0,eye_=2,saved_=0,eyeMask_=0;
    size_t mapped_=0;
    bool checked_=false,armed_=false,pair_=false,pending_=false,failed_=false;
    std::future<bool> writer_;
    static void Require(bool value,const char* why){if(!value)throw std::runtime_error(why);}
    static UINT Bytes(DXGI_FORMAT f){
        switch(f){
        case DXGI_FORMAT_R8_UINT:case DXGI_FORMAT_R8_UNORM:return 1;
        case DXGI_FORMAT_R16_FLOAT:case DXGI_FORMAT_R16_TYPELESS:return 2;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R24G8_TYPELESS:case DXGI_FORMAT_D24_UNORM_S8_UINT:case DXGI_FORMAT_R32_TYPELESS:
        case DXGI_FORMAT_R32_FLOAT:case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R11G11B10_FLOAT:return 4;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R32G8X24_TYPELESS:case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:return 8;
        case DXGI_FORMAT_R32G32B32A32_FLOAT:return 16;
        default:return 0;
        }
    }
    void Reserve(uint64_t n){Require(n&&n<=Budget-bytes_&&planes_.size()<128,"capture_budget");bytes_+=n;}
    template<class T> void Metadata(const std::string& name,const T& data){
        // D3D descriptors are also recorded as exact binary, with byte size.
        Plane p;p.name=name;p.width=sizeof(T);p.height=p.bpp=1;
        Reserve(sizeof(T));p.bytes.resize(sizeof(T));memcpy(p.bytes.data(),&data,sizeof(T));
        info_<<name<<"_layout="<<p.width<<",1,0,1\n";planes_.push_back(std::move(p));
    }
    void Texture(ID3D11DeviceContext* c,ID3D11Resource* resource,const std::string& name){
        ComPtr<ID3D11Texture2D> src;Require(resource&&SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&src))),"texture_missing");
        D3D11_TEXTURE2D_DESC d{};src->GetDesc(&d);const auto bpp=Bytes(d.Format);
        Require(bpp&&d.Width&&d.Height&&d.MipLevels==1&&d.ArraySize==1&&d.SampleDesc.Count==1,"texture_layout");
        Plane p;p.name=name;p.width=d.Width;p.height=d.Height;p.bpp=bpp;Reserve(uint64_t(d.Width)*d.Height*bpp);
        info_<<name<<"_layout="<<d.Width<<','<<d.Height<<','<<d.Format<<','<<bpp<<"\n"
            <<name<<"_identity="<<reinterpret_cast<uintptr_t>(resource)<<"\n";
        Metadata(name+"-desc",d);
        d.BindFlags=d.MiscFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Device> device;c->GetDevice(&device);ComPtr<ID3D11Texture2D> staging;
        Require(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&staging)),"texture_allocation");
        p.staging=staging;planes_.push_back(std::move(p));c->CopyResource(staging.Get(),src.Get());
    }
    void Buffer(ID3D11DeviceContext* c,ID3D11Buffer* src,const std::string& name){
        Require(src!=nullptr,"buffer_missing");D3D11_BUFFER_DESC d{};src->GetDesc(&d);
        Require(d.ByteWidth&&d.ByteWidth<=65536,"buffer_size");Reserve(d.ByteWidth);
        Plane p;p.name=name;p.width=d.ByteWidth;p.height=p.bpp=1;
        info_<<name<<"_layout="<<d.ByteWidth<<",1,0,1\n";
        Metadata(name+"-desc",d);
        d.BindFlags=d.MiscFlags=d.StructureByteStride=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Device> device;c->GetDevice(&device);ComPtr<ID3D11Buffer> staging;
        Require(SUCCEEDED(device->CreateBuffer(&d,nullptr,&staging)),"buffer_allocation");
        p.staging=staging;planes_.push_back(std::move(p));c->CopyResource(staging.Get(),src);
    }
    void Constants(ID3D11DeviceContext* c,const std::string& prefix,UINT slot,bool vertex=false){
        ComPtr<ID3D11Buffer> buffer;
        if(vertex)c->VSGetConstantBuffers(slot,1,&buffer);else c->PSGetConstantBuffers(slot,1,&buffer);
        ComPtr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
        UINT first=0,count=4096;
        if(c1){ComPtr<ID3D11Buffer> ranged;if(vertex)c1->VSGetConstantBuffers1(slot,1,&ranged,&first,&count);
            else c1->PSGetConstantBuffers1(slot,1,&ranged,&first,&count);Require(buffer==ranged,"constant_range_changed");}
        const auto name=prefix+(vertex?"-vs-b":"-ps-b")+std::to_string(slot);
        info_<<name<<"_range="<<first<<','<<count<<"\n";Buffer(c,buffer.Get(),name);
    }
    void Shader(ID3D11DeviceChild* shader,const std::string& name){
        UINT codeSize=0;Require(shader&&SUCCEEDED(shader->GetPrivateData(BytecodeId,&codeSize,nullptr))&&codeSize<=65536,"shader_code");
        Plane p;p.name=name;p.width=codeSize;p.height=p.bpp=1;p.bytes.resize(codeSize);
        Require(SUCCEEDED(shader->GetPrivateData(BytecodeId,&codeSize,p.bytes.data())),"shader_read");Reserve(codeSize);
        info_<<p.name<<"_layout="<<codeSize<<",1,0,1\n";planes_.push_back(std::move(p));
    }
    void State(ID3D11DeviceContext* c,uint32_t id,ID3D11PixelShader* ps,ID3D11Texture2D* coverage){
        const std::string prefix=id==1?"tone":"vr";
        ComPtr<ID3D11Predicate> predicate;BOOL predicateValue=FALSE;c->GetPredication(&predicate,&predicateValue);
        Require(!predicate,"predicated_draw");
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> domain;
        c->VSGetShader(&vs,nullptr,nullptr);c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&domain,nullptr,nullptr);
        Require(!gs&&!hs&&!domain,"extra_shader_stage");
        D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);
        Require(topology==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,"topology");
        Shader(ps,prefix+"-ps");Shader(vs.Get(),prefix+"-vs");
        ComPtr<ID3D11RenderTargetView> rt;ComPtr<ID3D11DepthStencilView> ds;
        std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),&ds);
        bool multiple=false;for(UINT i=0;i<8;++i)if(raw[i]){if(i)multiple=true;else rt.Attach(raw[i]);if(i)raw[i]->Release();}
        Require(rt&&ds&&!multiple,"output_bindings");
        ComPtr<ID3D11Resource> output,depth;rt->GetResource(&output);ds->GetResource(&depth);
        D3D11_RENDER_TARGET_VIEW_DESC rd{};rt->GetDesc(&rd);Metadata(prefix+"-rtv",rd);
        D3D11_DEPTH_STENCIL_VIEW_DESC dd{};ds->GetDesc(&dd);Metadata(prefix+"-dsv",dd);
        if(id==1)toneOutput_=output;
        for(UINT slot=0;slot<(id==1?3u:1u);++slot){
            ComPtr<ID3D11ShaderResourceView> srv;c->PSGetShaderResources(slot,1,&srv);
            Require(srv!=nullptr,"input_missing");ComPtr<ID3D11Resource> input;srv->GetResource(&input);
            if(id==2)Require(input==toneOutput_,"pair_resource_mismatch");
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};srv->GetDesc(&desc);Metadata(prefix+"-srv"+std::to_string(slot),desc);
            if(id==1)Texture(c,input.Get(),prefix+"-t"+std::to_string(slot));
            ComPtr<ID3D11SamplerState> sampler;c->PSGetSamplers(slot,1,&sampler);Require(sampler!=nullptr,"sampler_missing");
            D3D11_SAMPLER_DESC sd{};sampler->GetDesc(&sd);Metadata(prefix+"-sampler"+std::to_string(slot),sd);
        }
        Texture(c,output.Get(),prefix+"-output");Texture(c,depth.Get(),prefix+"-depth");
        if(id==1){Texture(c,coverage,"coverage");Constants(c,prefix,6);Constants(c,prefix,12);}
        Constants(c,prefix,2);
        ComPtr<ID3D11RasterizerState> raster;c->RSGetState(&raster);Require(raster!=nullptr,"raster_missing");
        D3D11_RASTERIZER_DESC rasterDesc{};raster->GetDesc(&rasterDesc);Metadata(prefix+"-raster",rasterDesc);
        UINT viewportCount=16,rectCount=16;std::array<D3D11_VIEWPORT,16> viewports{};std::array<D3D11_RECT,16> rects{};
        c->RSGetViewports(&viewportCount,viewports.data());c->RSGetScissorRects(&rectCount,rects.data());
        Require(viewportCount==1&&rectCount<=1,"raster_domain");Metadata(prefix+"-viewport",viewports[0]);Metadata(prefix+"-scissor",rects[0]);
        info_<<prefix<<"_scissor_count="<<rectCount<<"\n";
        ComPtr<ID3D11DepthStencilState> depthState;UINT stencil=0;c->OMGetDepthStencilState(&depthState,&stencil);
        Require(depthState!=nullptr,"depth_state_missing");D3D11_DEPTH_STENCIL_DESC dsd{};depthState->GetDesc(&dsd);Metadata(prefix+"-depth-state",dsd);
        info_<<prefix<<"_stencil_ref="<<stencil<<"\n";
        ComPtr<ID3D11BlendState> blend;FLOAT factors[4]{};UINT sampleMask=0;c->OMGetBlendState(&blend,factors,&sampleMask);
        D3D11_BLEND_DESC bd{};if(blend)blend->GetDesc(&bd);else for(auto& b:bd.RenderTarget){
            b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_ZERO;
            b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=15;}
        Metadata(prefix+"-blend",bd);Metadata(prefix+"-blend-factors",factors);info_<<prefix<<"_sample_mask="<<sampleMask<<"\n";
        ComPtr<ID3D11Buffer> vb,ib;UINT stride=0,offset=0,ibOffset=0;DXGI_FORMAT format{};
        c->IAGetVertexBuffers(0,1,&vb,&stride,&offset);c->IAGetIndexBuffer(&ib,&format,&ibOffset);
        Buffer(c,vb.Get(),prefix+"-vb");Buffer(c,ib.Get(),prefix+"-ib");
        info_<<prefix<<"_vb_binding="<<stride<<','<<offset<<"\n"<<prefix<<"_ib_binding="<<format<<','<<ibOffset<<"\n";
    }
    void Fail(const char* why)noexcept{
        failed_=true;armed_=pair_=pending_=false;planes_.clear();toneOutput_.Reset();ready_.Reset();
        try{std::ofstream(directory_/"status.txt")<<"failed="<<why<<"\nsaved="<<saved_<<"\n";}catch(...){}
    }
    void Poll(ID3D11DeviceContext* c){
        if(writer_.valid()){
            if(writer_.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
            Require(writer_.get(),"write_failed");++saved_;eyeMask_|=1u<<eye_;
            std::ofstream(directory_/"status.txt")<<"saved="<<saved_<<"\ncomplete="<<(eyeMask_==3)<<"\n";
            if(eyeMask_==3)armed_=false;
        }
        if(!pending_)return;
        const auto hr=c->GetData(ready_.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if(hr==S_FALSE)return;Require(SUCCEEDED(hr),"query_failed");
        while(mapped_<planes_.size()&&!planes_[mapped_].staging)++mapped_;
        if(mapped_<planes_.size()){
            auto& p=planes_[mapped_];if(p.bytes.empty())p.bytes.resize(size_t(p.width)*p.height*p.bpp);
            D3D11_MAPPED_SUBRESOURCE m{};const auto result=c->Map(p.staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
            if(result==DXGI_ERROR_WAS_STILL_DRAWING)return;Require(SUCCEEDED(result),"map_failed");
            const UINT rows=(std::max)(1u,8u*1024*1024/(p.width*p.bpp));const UINT end=(std::min)(p.height,p.row+rows);
            for(;p.row<end;++p.row)memcpy(p.bytes.data()+size_t(p.row)*p.width*p.bpp,
                static_cast<const uint8_t*>(m.pData)+size_t(p.row)*m.RowPitch,size_t(p.width)*p.bpp);
            c->Unmap(p.staging.Get(),0);if(p.row==p.height){p.staging.Reset();++mapped_;}return;
        }
        info_<<"payload_bytes="<<bytes_<<"\nbundle_complete=1\n";
        const auto prefix=directory_/("eye-"+std::to_string(eye_));
        writer_=std::async(std::launch::async,[prefix,info=info_.str(),planes=std::move(planes_)]{
            for(const auto& plane:planes){std::ofstream out(prefix.string()+"-"+plane.name+".bin",std::ios::binary);
                out.write(reinterpret_cast<const char*>(plane.bytes.data()),plane.bytes.size());out.close();if(!out)return false;}
            std::ofstream out(prefix.string()+".txt");out<<info;out.close();return bool(out);
        });pending_=false;ready_.Reset();toneOutput_.Reset();
    }
public:
    void Tick(ID3D11DeviceContext* c,const std::filesystem::path& root)noexcept{
        try{
            if(!checked_){checked_=true;const auto request=root/Request;
                if(!std::filesystem::exists(request))return;
                directory_=root/"AFWCaptures"/("LateColor-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
                std::filesystem::create_directories(directory_);std::filesystem::rename(request,directory_/"request.txt");
                Require(c&&c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE,"context_type");
                context_=c;owner_=GetCurrentThreadId();armed_=true;std::ofstream(directory_/"status.txt")<<"armed=1\n";
            }
            if(!armed_||failed_)return;
            Require(c==context_&&GetCurrentThreadId()==owner_,"context_owner");Poll(c);
        }catch(const std::exception& e){Fail(e.what());}catch(...){Fail("exception");}
    }
    bool Active()const{return armed_&&!failed_;}
    unsigned Saved()const{return saved_;}
    const auto& Directory()const{return directory_;}
    void Observe(ID3D11DeviceContext* c,uint32_t sequence,uint32_t eye,bool eligible,ID3D11Texture2D* coverage)noexcept{
        if(!Active()||pending_||writer_.valid()||!eligible||eye>1||c!=context_||owner_!=GetCurrentThreadId())return;
        try{
            ComPtr<ID3D11PixelShader> ps;c->PSGetShader(&ps,nullptr,nullptr);const auto id=Identity(ps.Get());
            if(!id)return;
            if(pair_&&sequence!=sequence_)throw std::runtime_error("missing_same_frame_pair");
            if(id==1){
                if(eyeMask_&(1u<<eye))return;Require(!pair_,"duplicate_tone");if(!coverage)return;
                sequence_=sequence;eye_=eye;bytes_=0;mapped_=0;planes_.clear();info_.str("");info_.clear();
                info_<<"version=87\nsequence="<<sequence<<"\neye="<<eye<<"\noriginal_draws_unchanged=1\n";
                State(c,id,ps.Get(),coverage);pair_=true;
            }else if(pair_){
                Require(sequence==sequence_&&eye==eye_,"pair_identity");State(c,id,ps.Get(),nullptr);
                ComPtr<ID3D11Device> d;c->GetDevice(&d);D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
                Require(SUCCEEDED(d->CreateQuery(&q,&ready_)),"query_allocation");c->End(ready_.Get());pair_=false;pending_=true;
            }
        }catch(const std::exception& e){Fail(e.what());}catch(...){Fail("exception");}
    }
};
inline Capture capture;
}
