#pragma once
#include <d3d11.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <cstring>
#include "AFWTrialGpuTimer.h"
#include "AFWUILayerContract.h"
#include "AFWWorldSnapshot.h"

// Same-process original-copy boundary. No draw callback, replay, or permission
// is carried by the observation ABI. Only the normal render controller grants skip.
namespace afw_ui {
template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;

class Layers {
    Ptr<ID3D11Texture2D> world_,ui_,destination_,source_;
    afw_world::Pool worldPool_;
    afw_world::Lease worldSnapshot_;
    Ptr<ID3D11ShaderResourceView> uiView_;
    Ptr<ID3D11PixelShader> ps_;
    Ptr<ID3D11VertexShader> vs_;
    ID3D11DeviceContext* context_=nullptr;
    uint32_t sequence_=0,width_=0,height_=0,submitted_=0,sourceEye_=2;
    uint64_t depth_=0;
    bool pending_=false,complete_=false,valid_=false,nativeCoverage_=false;
    unsigned streak_=0;
    const char* failure_="not_observed";
    afw_scene_depth::TrialGpuTimer timer_;
    unsigned timingAttempts_=0;
public:
    unsigned timingSamples=0;double copyMs=0;
    uint64_t copiedBytes=0;
    void Reject(const char* why="invalid_boundary") {valid_=pending_=complete_=false;submitted_=0;streak_=0;failure_=why;}
    const char* Failure() const {return failure_;}
    bool Ready(uint32_t sequence) const {return !nativeCoverage_ && complete_ && valid_ && sequence_==sequence && submitted_==3 && streak_>=2;}
    bool Current(uint32_t sequence) const {return complete_ && valid_ && sequence_==sequence;}
    bool Submitted(uint32_t sequence) const {return Current(sequence) && submitted_==3;}
    ID3D11Texture2D* World() const {return world_.Get();}
    afw_world::Lease WorldSnapshot() const {return worldSnapshot_;}
    ID3D11ShaderResourceView* UI() const {return uiView_.Get();}
    unsigned Width() const {return width_;}
    unsigned Height() const {return height_;}
    // Full stereo captures serve both eyes. Selected captures contain only the
    // declared world eye and its partner UI; the other cache halves are stale.
    bool OwnsSource(uint32_t sequence,unsigned eye) const {
        return eye<2 && Current(sequence) && (sourceEye_==2 || sourceEye_==eye);
    }
    unsigned CapturedSourceEye() const {return sourceEye_;}
    // The final overlay uses the scene depth too. Depth identity alone cannot
    // distinguish its projected stereo mesh from world-color work. Qualify only
    // the exact retained UI color resource from the preceding complete frame.
    bool ProducerTarget(ID3D11DeviceContext* c,uint32_t sequence,uint64_t depthIdentity,UINT count,
        ID3D11RenderTargetView* const* views) const {
        if(c!=context_ || depthIdentity!=depth_ || sequence!=sequence_+1u || !Ready(sequence_) || !source_ ||
            !count || count>8 || !views || !views[0])return false;
        for(UINT i=1;i<count;++i)if(views[i])return false;
        Ptr<ID3D11Resource> resource;views[0]->GetResource(&resource);
        D3D11_RENDER_TARGET_VIEW_DESC view{};views[0]->GetDesc(&view);
        return resource.Get()==source_.Get() && view.Format==DXGI_FORMAT_R8G8B8A8_UNORM &&
            view.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D && view.Texture2D.MipSlice==0;
    }
    bool BeforeNative(ID3D11DeviceContext* c,uint32_t sequence,uint64_t depthIdentity) {
        return Before(c,sequence,depthIdentity,false,false,2,true);
    }
    bool Before(ID3D11DeviceContext* c,uint32_t sequence,uint64_t depthIdentity,bool measure=false,bool shareWorld=false,unsigned sourceEye=2,bool nativeCoverage=false) {
        // Shared snapshots promise a complete stereo image. Never publish a
        // partially initialized capture through that independent consumer ABI.
        if(sourceEye>2 || (shareWorld && sourceEye<2) || (nativeCoverage&&(shareWorld||sourceEye!=2))){Reject("capture_ownership");return false;}
        if(!c || !depthIdentity || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE ||
            (context_ && c!=context_) || (sequence_==sequence && (pending_ || complete_))){Reject("context_or_duplicate");return false;}
        if(sequence_+1!=sequence || submitted_!=3 || depthIdentity!=depth_ || nativeCoverage_!=nativeCoverage)streak_=0;
        nativeCoverage_=nativeCoverage;
        sequence_=sequence;submitted_=0;valid_=complete_=pending_=false;depth_=depthIdentity;
        worldSnapshot_.reset();
        if(!shareWorld)worldPool_.Reset();
        ID3D11RenderTargetView* raw[8]{};Ptr<ID3D11DepthStencilView> z;c->OMGetRenderTargets(8,raw,&z);
        std::array<Ptr<ID3D11RenderTargetView>,8> rt;for(unsigned i=0;i<8;++i)rt[i].Attach(raw[i]);
        if(!rt[0] || z){Reject("target_or_depth");return false;}for(unsigned i=1;i<8;++i)if(rt[i]){Reject("multiple_targets");return false;}
        Ptr<ID3D11Resource> output,input;rt[0]->GetResource(&output);
        Ptr<ID3D11ShaderResourceView> source;c->PSGetShaderResources(0,1,&source);
        if(!source){Reject("source_missing");return false;}source->GetResource(&input);
        Ptr<ID3D11Texture2D> out,in;if(FAILED(output.As(&out)) || FAILED(input.As(&in)) || out==in){Reject("source_alias_or_type");return false;}
        if(destination_!=out || source_!=in)streak_=0;
        D3D11_TEXTURE2D_DESC a{},b{};out->GetDesc(&a);in->GetDesc(&b);
        const auto single=[](const D3D11_TEXTURE2D_DESC& d){return d.Width && d.Height && d.MipLevels==1 &&
            d.ArraySize==1 && d.SampleDesc.Count==1 && d.Format==DXGI_FORMAT_R8G8B8A8_UNORM;};
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};source->GetDesc(&sv);D3D11_RENDER_TARGET_VIEW_DESC rv{};rt[0]->GetDesc(&rv);
        if(!single(a)||!single(b)||a.Width!=b.Width||a.Height!=b.Height||a.Width%2 ||
            sv.Format!=a.Format ||sv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||sv.Texture2D.MostDetailedMip||sv.Texture2D.MipLevels!=1 ||
            rv.Format!=a.Format ||rv.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||rv.Texture2D.MipSlice){Reject("format_or_grid");return false;}
        UINT n=16;D3D11_VIEWPORT vp[16]{};c->RSGetViewports(&n,vp);
        if(n!=1||vp[0].TopLeftX||vp[0].TopLeftY||vp[0].Width!=a.Width||vp[0].Height!=a.Height||vp[0].MinDepth||vp[0].MaxDepth!=1){Reject("viewport");return false;}
        Ptr<ID3D11RasterizerState> rs;c->RSGetState(&rs);D3D11_RASTERIZER_DESC rd{};if(rs)rs->GetDesc(&rd);
        if(nativeCoverage) {
            // Native protection needs an upper bound on visible UI, not a UI
            // layer that can replace the original draw. Culling and scissoring
            // can only REMOVE coverage from this validated full-screen copy.
            // Protecting those omitted source pixels is conservative. A null
            // raster state is the D3D11 default: solid, back-face culling.
            if(rs && rd.FillMode!=D3D11_FILL_SOLID){Reject("raster_fill");return false;}
        } else if(!rs||rd.ScissorEnable||rd.CullMode!=D3D11_CULL_NONE||rd.FillMode!=D3D11_FILL_SOLID){Reject("raster");return false;}
        Ptr<ID3D11BlendState> blend;FLOAT factors[4];UINT mask;c->OMGetBlendState(&blend,factors,&mask);
        D3D11_BLEND_DESC bd{};if(blend)blend->GetDesc(&bd);const auto& bt=bd.RenderTarget[0];
        if(!blend||bd.AlphaToCoverageEnable||mask!=UINT32_MAX||!bt.BlendEnable||bt.SrcBlend!=D3D11_BLEND_ONE||
            bt.DestBlend!=D3D11_BLEND_SRC_ALPHA||bt.BlendOp!=D3D11_BLEND_OP_ADD||bt.RenderTargetWriteMask!=15||
            bt.SrcBlendAlpha!=D3D11_BLEND_ONE||bt.DestBlendAlpha!=D3D11_BLEND_SRC_ALPHA||bt.BlendOpAlpha!=D3D11_BLEND_OP_ADD){Reject("blend");return false;}
        Ptr<ID3D11SamplerState> sampler;c->PSGetSamplers(0,1,&sampler);D3D11_SAMPLER_DESC sd{};if(sampler)sampler->GetDesc(&sd);
        if(!sampler||sd.Filter!=D3D11_FILTER_MIN_MAG_MIP_POINT||sd.AddressU!=D3D11_TEXTURE_ADDRESS_CLAMP||
            sd.AddressV!=D3D11_TEXTURE_ADDRESS_CLAMP||sd.AddressW!=D3D11_TEXTURE_ADDRESS_CLAMP){Reject("sampler");return false;}
        Ptr<ID3D11Predicate> pred;BOOL pv;c->GetPredication(&pred,&pv);if(pred){Reject("predication");return false;}
        Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
        if(gs||hs||ds){Reject("extra_shader_stage");return false;}
        Ptr<ID3D11PixelShader> ps;Ptr<ID3D11VertexShader> vs;c->PSGetShader(&ps,nullptr,nullptr);c->VSGetShader(&vs,nullptr,nullptr);
        if(!ps||!vs||(ps_&&ps_!=ps)||(vs_&&vs_!=vs)){Reject("shader_changed");return false;}
        Ptr<ID3D11Buffer> ib,vb;DXGI_FORMAT indexFormat;UINT offset,stride,vo;
        c->IAGetIndexBuffer(&ib,&indexFormat,&offset);c->IAGetVertexBuffers(0,1,&vb,&stride,&vo);
        D3D11_BUFFER_DESC id{},vd{};if(ib)ib->GetDesc(&id);if(vb)vb->GetDesc(&vd);
        D3D11_PRIMITIVE_TOPOLOGY topology;c->IAGetPrimitiveTopology(&topology);
        if(!ib||!vb||id.ByteWidth!=12||vd.ByteWidth!=80||stride!=20||vo||offset||indexFormat!=DXGI_FORMAT_R16_UINT||
            topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST){Reject("geometry");return false;}
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        if((!shareWorld&&!world_)||!ui_||!uiView_||width_!=a.Width||height_!=a.Height){
            world_.Reset();ui_.Reset();uiView_.Reset();streak_=0;
            auto desc=a;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.MiscFlags=desc.CPUAccessFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
            if((!shareWorld&&FAILED(device->CreateTexture2D(&desc,nullptr,&world_)))||FAILED(device->CreateTexture2D(&desc,nullptr,&ui_))||
                FAILED(device->CreateShaderResourceView(ui_.Get(),nullptr,&uiView_))){Reject("allocation");return false;}
        }
        context_=c;width_=a.Width;height_=a.Height;ps_=ps;vs_=vs;destination_=out;source_=in;failure_="none";
        // Bounded, nonblocking timing; no readback or whole-frame benchmark.
        if(measure && timingAttempts_<60)timer_.Init(device.Get());
        const auto time=timer_.BeginFrame(GetTickCount64(),measure && timingAttempts_<60);
        if(timer_.Open())++timingAttempts_;
        if(time.beginTick){++timingSamples;copyMs+=time.ms;}
        if(shareWorld){
            worldSnapshot_=worldPool_.Capture(c,sequence,out.Get());
            if(!worldSnapshot_){timer_.EndFrame();Reject("world_snapshot_unavailable");return false;}
            world_.Reset();
        }else if(sourceEye==2)c->CopyResource(world_.Get(),out.Get());
        else {
            const UINT half=width_/2;
            const D3D11_BOX worldBox{sourceEye*half,0,0,(sourceEye+1)*half,height_,1};
            c->CopySubresourceRegion(world_.Get(),0,worldBox.left,0,0,out.Get(),0,&worldBox);
        }
        if(sourceEye==2)c->CopyResource(ui_.Get(),in.Get());
        else {
            const UINT half=width_/2,partner=sourceEye^1u;
            const D3D11_BOX uiBox{partner*half,0,0,(partner+1)*half,height_,1};
            c->CopySubresourceRegion(ui_.Get(),0,uiBox.left,0,0,in.Get(),0,&uiBox);
        }
        timer_.EndFrame();sourceEye_=sourceEye;
        copiedBytes=uint64_t(width_)*height_*(sourceEye==2?8:4);pending_=valid_=true;return true;
    }
    void After(ID3D11DeviceContext* c,uint32_t sequence) {
        if(!pending_||!valid_||context_!=c||sequence_!=sequence){Reject("unpaired_after");return;}
        pending_=false;complete_=true;
    }
    bool Submit(ID3D11DeviceContext* c,uint32_t sequence,unsigned eye,uint64_t depthIdentity,
        ID3D11Texture2D* submitted,const D3D11_BOX& rect,bool flip) {
        if(nativeCoverage_||!Current(sequence)||c!=context_||eye>1||submitted!=destination_.Get()||depthIdentity!=depth_||flip||
            rect.left!=eye*(width_/2)||rect.right!=(eye+1)*(width_/2)||rect.top||rect.bottom!=height_||rect.front||rect.back!=1||
            submitted_!=(eye?1u:0u)){Reject("submit_identity_or_rect");return false;}
        submitted_|=1u<<eye;if(submitted_==3)++streak_;return true;
    }
    // Ordinary stereo may submit right first. This is deliberately separate
    // from AFW's ordered pair qualification and accepts only full stereo UI.
    bool SubmitNative(ID3D11DeviceContext* c,uint32_t sequence,unsigned eye,uint64_t depthIdentity,
        ID3D11Texture2D* submitted,const D3D11_BOX& rect,bool flip) {
        if(!Current(sequence)) {
            // Keep the producer's actual rejection instead of hiding it behind
            // a generic submission error (including a never-started observer).
            Reject(std::strcmp(failure_,"none")?failure_:"boundary_not_current");return false;
        }
        if(c!=context_||eye>1||sourceEye_!=2||submitted!=destination_.Get()||depthIdentity!=depth_||flip||
            rect.left!=eye*(width_/2)||rect.right!=(eye+1)*(width_/2)||rect.top||rect.bottom!=height_||rect.front||rect.back!=1){
            Reject("submit_identity_or_rect");return false;
        }
        if(submitted_&(1u<<eye)){Reject("duplicate_eye");return false;}
        nativeCoverage_=true;streak_=0;submitted_|=1u<<eye;return true;
    }
};

// Compose directly into independently owned output when typed RGBA8 UAV loads
// are supported. Other devices use scratch and copy. Neither path writes the
// original world cache or hand/depth history.
class Composer {
    Ptr<ID3D11ComputeShader> shader_;
    Ptr<ID3D11ComputeShader> directShader_;
    bool directChecked_=false,lastDirect_=false;
    std::array<Ptr<ID3D11Texture2D>,2> directTargets_;
    std::array<Ptr<ID3D11UnorderedAccessView>,2> directViews_;
    Ptr<ID3D11Buffer> constants_;
    std::array<Ptr<ID3D11Texture2D>,2> scratch_;
    std::array<Ptr<ID3D11UnorderedAccessView>,2> uav_;
    afw_scene_depth::TrialGpuTimer timer_;
    unsigned timingAttempts_=0;
public:
    unsigned timingSamples=0;double compositeMs=0;
    bool LastDirect() const {return lastDirect_;}
    bool Apply(ID3D11DeviceContext* c,ID3D11ShaderResourceView* ui,
        ID3D11Texture2D* const* world,ID3D11ShaderResourceView* const* worldViews,unsigned w,unsigned h,bool measure=false,bool preferDirect=true,
        ID3D11ShaderResourceView* const* initialWorld=nullptr) {
        lastDirect_=false;
        if(!c||!ui||!w||!h||!world||!worldViews||!world[0]||!world[1]||!worldViews[0]||!worldViews[1])return false;
        if(c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || world[0]==world[1])return false;
        Ptr<ID3D11Resource> uiResource;ui->GetResource(&uiResource);Ptr<ID3D11Texture2D> uiTexture;
        D3D11_SHADER_RESOURCE_VIEW_DESC uiDesc{};ui->GetDesc(&uiDesc);
        if(FAILED(uiResource.As(&uiTexture)))return false;
        D3D11_TEXTURE2D_DESC ud{};uiTexture->GetDesc(&ud);
        if(ud.Width!=2*w||ud.Height!=h||ud.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||ud.MipLevels!=1||ud.ArraySize!=1||ud.SampleDesc.Count!=1||
            uiDesc.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||uiDesc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
            uiDesc.Texture2D.MostDetailedMip||uiDesc.Texture2D.MipLevels!=1)return false;
        for(unsigned eye=0;eye<2;++eye) {
            Ptr<ID3D11Resource> resource;worldViews[eye]->GetResource(&resource);
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{};worldViews[eye]->GetDesc(&vd);
            if(resource.Get()!=world[eye]||resource==uiResource||vd.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||
                vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||vd.Texture2D.MostDetailedMip||vd.Texture2D.MipLevels!=1)return false;
        }
        // Optional immutable source fuses the identity color copy with UI.
        // Destinations remain independent; neither history nor another eye's
        // output may be modified through an aliased SRV/UAV binding.
        for(unsigned eye=0;initialWorld && eye<2;++eye)if(initialWorld[eye]) {
            Ptr<ID3D11Resource> resource;initialWorld[eye]->GetResource(&resource);
            Ptr<ID3D11Texture2D> texture;D3D11_TEXTURE2D_DESC td{};D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
            initialWorld[eye]->GetDesc(&vd);
            if(FAILED(resource.As(&texture)) || resource==uiResource || resource.Get()==world[0] || resource.Get()==world[1])return false;
            texture->GetDesc(&td);
            if(td.Width!=w || td.Height!=h || td.Format!=DXGI_FORMAT_R8G8B8A8_UNORM || td.MipLevels!=1 ||
                td.ArraySize!=1 || td.SampleDesc.Count!=1 || vd.Format!=td.Format ||
                vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || vd.Texture2D.MostDetailedMip || vd.Texture2D.MipLevels!=1)return false;
        }
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        // A typed RGBA8 UAV load is optional in D3D11. Query this exact format;
        // unsupported devices keep the existing scratch-and-copy implementation.
        if(!directChecked_){
            directChecked_=true;
            D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support{DXGI_FORMAT_R8G8B8A8_UNORM,0};
            if(SUCCEEDED(device->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&support,sizeof(support)))&&
                (support.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD)){
                constexpr char code[]="Texture2D<float4> U:register(t1);RWTexture2D<unorm float4> O:register(u0);cbuffer C:register(b0){uint width,height,eye,pad;}[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){if(p.x>=width||p.y>=height)return;float4 u=U.Load(int3(p.x+eye*width,p.y,0));float4 w=O[p.xy];O[p.xy]=u+w*u.a;}";
                Ptr<ID3DBlob> binary,error;
                if(SUCCEEDED(D3DCompile(code,sizeof(code)-1,"AFW direct same-eye UI",nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&binary,&error)))
                    device->CreateComputeShader(binary->GetBufferPointer(),binary->GetBufferSize(),nullptr,&directShader_);
            }
        }
        if(!shader_ || !constants_){
            shader_.Reset();constants_.Reset();
            constexpr char code[]="Texture2D<float4> W:register(t0);Texture2D<float4> U:register(t1);RWTexture2D<float4> O:register(u0);cbuffer C:register(b0){uint width,height,eye,pad;}[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){if(p.x>=width||p.y>=height)return;float4 u=U.Load(int3(p.x+eye*width,p.y,0));float4 w=W.Load(int3(p.xy,0));O[p.xy]=u+w*u.a;}";
            Ptr<ID3DBlob> binary,error;
            if(FAILED(D3DCompile(code,sizeof(code)-1,"AFW current same-eye UI",nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&binary,&error))||
                FAILED(device->CreateComputeShader(binary->GetBufferPointer(),binary->GetBufferSize(),nullptr,&shader_)))return false;
            D3D11_BUFFER_DESC cb{};cb.ByteWidth=16;cb.Usage=D3D11_USAGE_DEFAULT;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            if(FAILED(device->CreateBuffer(&cb,nullptr,&constants_)))return false;
        }
        bool direct=preferDirect&&bool(directShader_);
        for(unsigned eye=0;eye<2;++eye){D3D11_TEXTURE2D_DESC desc{};world[eye]->GetDesc(&desc);
            if(desc.Width!=w||desc.Height!=h||desc.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||desc.MipLevels!=1||desc.ArraySize!=1||desc.SampleDesc.Count!=1)return false;
            if(direct){
                if(!(desc.BindFlags&D3D11_BIND_UNORDERED_ACCESS))direct=false;
                else if(directTargets_[eye].Get()!=world[eye]||!directViews_[eye]){
                    directTargets_[eye].Reset();directViews_[eye].Reset();
                    if(SUCCEEDED(device->CreateUnorderedAccessView(world[eye],nullptr,&directViews_[eye])))directTargets_[eye]=world[eye];
                    else direct=false;
                }
            }
        }
        for(unsigned eye=0;!direct&&eye<2;++eye){D3D11_TEXTURE2D_DESC desc{};world[eye]->GetDesc(&desc);
            D3D11_TEXTURE2D_DESC old{};if(scratch_[eye])scratch_[eye]->GetDesc(&old);
            if(!scratch_[eye]||!uav_[eye]||old.Width!=w||old.Height!=h){scratch_[eye].Reset();uav_[eye].Reset();
                desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;desc.MiscFlags=desc.CPUAccessFlags=0;
                desc.Usage=D3D11_USAGE_DEFAULT;
                if(FAILED(device->CreateTexture2D(&desc,nullptr,&scratch_[eye]))||FAILED(device->CreateUnorderedAccessView(scratch_[eye].Get(),nullptr,&uav_[eye])))return false;}
        }
        Ptr<ID3D11ComputeShader> cs;std::array<Ptr<ID3D11ClassInstance>,256> classes;ID3D11ClassInstance* rawClasses[256]{};UINT count=256;
        c->CSGetShader(&cs,rawClasses,&count);for(unsigned i=0;i<count;++i)classes[i].Attach(rawClasses[i]);
        ID3D11ShaderResourceView* raw[2]{};c->CSGetShaderResources(0,2,raw);Ptr<ID3D11ShaderResourceView> old0,old1;old0.Attach(raw[0]);old1.Attach(raw[1]);
        Ptr<ID3D11UnorderedAccessView> oldU;c->CSGetUnorderedAccessViews(0,1,&oldU);
        Ptr<ID3D11Buffer> oldB;Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));UINT first=0,length=0;
        if(c1)c1->CSGetConstantBuffers1(0,1,&oldB,&first,&length);else c->CSGetConstantBuffers(0,1,&oldB);
        Ptr<ID3D11Predicate> predicate;BOOL predicateValue=FALSE;c->GetPredication(&predicate,&predicateValue);c->SetPredication(nullptr,FALSE);
        if(measure && timingAttempts_<60)timer_.Init(device.Get());
        const auto time=timer_.BeginFrame(GetTickCount64(),measure && timingAttempts_<60);
        if(timer_.Open())++timingAttempts_;
        if(time.beginTick){++timingSamples;compositeMs+=time.ms;}
        c->CSSetConstantBuffers(0,1,constants_.GetAddressOf());
        ID3D11UnorderedAccessView* noUAV=nullptr;c->CSSetUnorderedAccessViews(0,1,&noUAV,nullptr);
        for(unsigned eye=0;eye<2;++eye){const uint32_t cb[]{w,h,eye,0};c->UpdateSubresource(constants_.Get(),0,nullptr,cb,0,0);
            auto* initial=initialWorld?initialWorld[eye]:nullptr;
            c->CSSetShader(direct&&!initial?directShader_.Get():shader_.Get(),nullptr,0);
            ID3D11ShaderResourceView* inputs[]{initial?initial:direct?nullptr:worldViews[eye],ui};c->CSSetShaderResources(0,2,inputs);
            c->CSSetUnorderedAccessViews(0,1,direct?directViews_[eye].GetAddressOf():uav_[eye].GetAddressOf(),nullptr);c->Dispatch((w+7)/8,(h+7)/8,1);
            ID3D11ShaderResourceView* empty[2]{};ID3D11UnorderedAccessView* none=nullptr;c->CSSetShaderResources(0,2,empty);c->CSSetUnorderedAccessViews(0,1,&none,nullptr);
            if(!direct)c->CopyResource(world[eye],scratch_[eye].Get());}
        timer_.EndFrame();ID3D11ShaderResourceView* restore[]{old0.Get(),old1.Get()};c->CSSetShaderResources(0,2,restore);
        c->CSSetUnorderedAccessViews(0,1,oldU.GetAddressOf(),nullptr);
        if(c1)c1->CSSetConstantBuffers1(0,1,oldB.GetAddressOf(),&first,&length);else c->CSSetConstantBuffers(0,1,oldB.GetAddressOf());
        c->CSSetShader(cs.Get(),rawClasses,count);c->SetPredication(predicate.Get(),predicateValue);
        lastDirect_=direct;return true;
    }
};
}
