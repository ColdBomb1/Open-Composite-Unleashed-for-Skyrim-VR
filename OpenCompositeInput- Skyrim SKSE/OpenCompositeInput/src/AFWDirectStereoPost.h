#pragma once
#include "AFWCompactShaderBank.h"
#include "AFWCompactPostContracts.h"
#include "AFWNativeTargetWitness.h"

namespace afw_direct_post {
using afw_compact_shader::Ptr;
using Contract=afw_compact_trial::PostContract;
inline constexpr GUID PixelIdentity{0x23143307,0x4271,0x4918,{0x91,0x31,0x89,0x25,0x55,0x67,0x41,0x10}};
// Creation-time SHA only: no retained pixel bytecode, frame-time hashing,
// shader replacement, constant rewrite, coordinate change, or image copy.
inline void NotePixel(ID3D11PixelShader* shader,const void* bytes,size_t size){
    if(!shader||!bytes||!size||size>512*1024)return;
    UINT n=0;if(SUCCEEDED(shader->GetPrivateData(PixelIdentity,&n,nullptr))&&n)return;
    afw_compact_shader::Digest hash{};
    if(afw_compact_shader::Hash({static_cast<const uint8_t*>(bytes),size},hash))
        shader->SetPrivateData(PixelIdentity,sizeof(hash),hash.data());
}
inline bool Allowed(std::string_view name){
    // HDR color also feeds shared exposure reductions. Retain that entire
    // chain, as well as UI. Clip only spatial image outputs for the real eye.
    return name=="normal_downsample"||name=="ssr_raytrace"||name=="bloom_vertical"||
        name=="bloom_horizontal"||name=="volumetric_apply"||name=="fog_reflections"||
        name=="water_blend"||name=="volumetric_composite"||name=="refraction"||
        name=="tonemap"||name=="fullscreen_vr";
}
inline const Contract* Find(ID3D11DeviceContext* c,bool observeUI=false){
    Ptr<ID3D11PixelShader> shader;UINT classes=0;c->PSGetShader(&shader,nullptr,&classes);
    if(!shader||classes)return nullptr;
    afw_compact_shader::Digest hash{};UINT n=sizeof(hash);
    if(FAILED(shader->GetPrivateData(PixelIdentity,&n,hash.data()))||n!=sizeof(hash))return nullptr;
    // Parse the small whitelist once; subsequent lookup is fixed-size bytes.
    static const auto hashes=[] {
        std::array<afw_compact_shader::Digest,std::size(afw_compact_trial::PostContracts)> result{};
        size_t i=0;for(const auto& p:afw_compact_trial::PostContracts){
            auto digit=[](char c){return c<='9'?c-'0':c-'a'+10;};
            for(size_t b=0;b<32;++b)result[i][b]=uint8_t((digit(p.hash[2*b])<<4)|digit(p.hash[2*b+1]));++i;
        }return result;
    }();
    for(size_t i=0;i<hashes.size();++i)if(hash==hashes[i]&&(Allowed(afw_compact_trial::PostContracts[i].name)||
        (observeUI&&afw_compact_trial::PostContracts[i].name=="ui_composite")))
        return &afw_compact_trial::PostContracts[i];
    return nullptr;
}
inline bool Texture(ID3D11Resource* resource,Ptr<ID3D11Texture2D>& texture,D3D11_TEXTURE2D_DESC& d){
    if(!resource||FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture))))return false;
    texture->GetDesc(&d);return d.Width>=2&&d.Height&&d.ArraySize==1&&d.MipLevels==1&&d.SampleDesc.Count==1;
}
inline bool Owned(void* renderer,afw_native_targets::Kind kind,UINT id,ID3D11Texture2D* texture){
    ID3D11Texture2D* actual=nullptr;D3D11_TEXTURE2D_DESC d{};
    return afw_native_targets::Borrow(renderer,kind,id,actual,d)&&actual==texture;
}
enum class AttachmentPurpose { Reduction, WaterSnapshot };
inline bool Attachments(ID3D11DeviceContext* c,void* renderer,const Contract& p,UINT& width,UINT& height,
    AttachmentPurpose purpose=AttachmentPurpose::Reduction){
    const bool waterSnapshot=purpose==AttachmentPurpose::WaterSnapshot;
    if(waterSnapshot&&p.name!="water_blend")return false;
    std::array<ID3D11RenderTargetView*,8> views{};Ptr<ID3D11DepthStencilView> ds;
    c->OMGetRenderTargets(UINT(views.size()),views.data(),&ds);
    std::array<Ptr<ID3D11RenderTargetView>,8> retained;
    for(size_t i=0;i<views.size();++i)retained[i].Attach(views[i]);
    auto& target=retained[0];if(!target)return false;
    D3D11_RENDER_TARGET_VIEW_DESC v{};target->GetDesc(&v);
    if(v.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||v.Texture2D.MipSlice)return false;
    Ptr<ID3D11Resource> output;target->GetResource(&output);Ptr<ID3D11Texture2D> out;D3D11_TEXTURE2D_DESC d{};
    if(!Texture(output.Get(),out,d))return false;
    UINT waterHistory=0;
    for(size_t i=1;i<retained.size();++i)if(retained[i]){
        // Water's secondary MRT is temporal history, alternating Color89/90.
        // Observing both consumers does NOT authorize reducing both history
        // producers. Preserve the measured reduction policy until their
        // previous-eye history continuity is handled explicitly.
        if(p.name!="water_blend"||i!=1)return false;
        D3D11_RENDER_TARGET_VIEW_DESC ev{};retained[i]->GetDesc(&ev);Ptr<ID3D11Resource> er;retained[i]->GetResource(&er);
        Ptr<ID3D11Texture2D> et;D3D11_TEXTURE2D_DESC ed{};
        if(ev.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||ev.Texture2D.MipSlice||!Texture(er.Get(),et,ed)||
            ed.Width!=d.Width||ed.Height!=d.Height)return false;
        if(Owned(renderer,afw_native_targets::Kind::Color,89,et.Get()))waterHistory=89;
        else if(waterSnapshot&&Owned(renderer,afw_native_targets::Kind::Color,90,et.Get()))waterHistory=90;
        else return false;
        if(waterSnapshot&&(ev.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT||ed.Format!=ev.Format))return false;
    }
    bool owned=false;for(UINT id=0;id<125;++id)if(afw_compact_trial::PostOutputTarget(p,id))
        owned|=Owned(renderer,afw_native_targets::Kind::Color,id,out.Get());
    if(!owned)return false;
    if(waterSnapshot){
        if(!waterHistory)return false;
        // Recorded native consumers read the opposite history target at t1
        // and either current normal/mask target at t4. Check actual resources,
        // not engine-frame parity: menu transitions can flip the pair.
        for(UINT slot:{1u,4u}){
            Ptr<ID3D11ShaderResourceView> view;c->PSGetShaderResources(slot,1,&view);if(!view)return false;
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{};view->GetDesc(&vd);
            const auto format=slot==1?DXGI_FORMAT_R16G16B16A16_FLOAT:DXGI_FORMAT_R8G8B8A8_UNORM;
            if(vd.Format!=format||vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
                vd.Texture2D.MostDetailedMip||vd.Texture2D.MipLevels!=1)return false;
            Ptr<ID3D11Resource> r;view->GetResource(&r);Ptr<ID3D11Texture2D> t;D3D11_TEXTURE2D_DESC td{};
            if(!Texture(r.Get(),t,td)||td.Width!=d.Width||td.Height!=d.Height||td.Format!=format)return false;
            if(slot==1){if(!Owned(renderer,afw_native_targets::Kind::Color,179-waterHistory,t.Get()))return false;}
            else if(!Owned(renderer,afw_native_targets::Kind::Color,4,t.Get())&&
                !Owned(renderer,afw_native_targets::Kind::Color,5,t.Get()))return false;
        }
    }
    Ptr<ID3D11ShaderResourceView> input;c->PSGetShaderResources(p.sourceSlot,1,&input);if(!input)return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};input->GetDesc(&sv);
    if(sv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||sv.Texture2D.MostDetailedMip||sv.Texture2D.MipLevels!=1)return false;
    Ptr<ID3D11Resource> source;input->GetResource(&source);Ptr<ID3D11Texture2D> in;D3D11_TEXTURE2D_DESC sd{};
    if(!Texture(source.Get(),in,sd)||in==out)return false;
    owned=false;for(UINT id=0;id<(p.sourceKind?21u:125u);++id)if(afw_compact_trial::PostSourceTarget(p,id))
        owned|=Owned(renderer,afw_native_targets::Kind(p.sourceKind),id,in.Get());
    if(!owned)return false;
    // Preserve any original depth/stencil semantics; only the selected raster
    // rectangle changes. Mismatched depth domains stay entirely native.
    if(ds){Ptr<ID3D11Resource> r;ds->GetResource(&r);Ptr<ID3D11Texture2D> z;D3D11_TEXTURE2D_DESC zd{};
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};ds->GetDesc(&dv);
        if(dv.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||dv.Texture2D.MipSlice||
            !Texture(r.Get(),z,zd)||zd.Width!=d.Width||zd.Height!=d.Height)return false;}
    width=d.Width;height=d.Height;return true;
}
class RasterHalf {
    struct Entry{Ptr<ID3D11RasterizerState> original,clipped;bool scissor=false;};
    std::map<ID3D11RasterizerState*,Entry> entries_;
    Ptr<ID3D11DeviceContext> context_;Entry* active_=nullptr;
    std::array<D3D11_RECT,16> saved_{};UINT count_=0;
public:
    // Prepared in native blocks too, excluding allocation from settled timing.
    bool Prepare(ID3D11DeviceContext* c,bool& created){
        created=false;if(!c||context_)return false;
        Ptr<ID3D11RasterizerState> rs;c->RSGetState(&rs);if(entries_.contains(rs.Get()))return true;
        if(entries_.size()>=64)return false;
        D3D11_RASTERIZER_DESC d{};if(rs)rs->GetDesc(&d);
        else{d.FillMode=D3D11_FILL_SOLID;d.CullMode=D3D11_CULL_BACK;d.DepthClipEnable=TRUE;}
        Entry e;e.original=rs;e.scissor=d.ScissorEnable!=FALSE;d.ScissorEnable=TRUE;
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        if(FAILED(device->CreateRasterizerState(&d,&e.clipped)))return false;
        entries_.emplace(rs.Get(),std::move(e));created=true;return true;
    }
    bool Begin(ID3D11DeviceContext* c,unsigned eye,UINT width,UINT height){
        if(context_||!c||eye>1||width<2||!height||width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||
            height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        Ptr<ID3D11RasterizerState> rs;c->RSGetState(&rs);auto found=entries_.find(rs.Get());if(found==entries_.end())return false;
        Ptr<ID3D11Device> device,owner;c->GetDevice(&device);found->second.clipped->GetDevice(&owner);if(device!=owner)return false;
        Ptr<ID3D11Predicate> predicate;c->GetPredication(&predicate,nullptr);if(predicate)return false;
        Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
        if(gs||hs||ds)return false;
        std::array<ID3D11Buffer*,4> so{};c->SOGetTargets(UINT(so.size()),so.data());bool sideEffects=false;
        for(auto* b:so)if(b){sideEffects=true;b->Release();}
        std::array<ID3D11UnorderedAccessView*,64> u{};UINT slots=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,slots,u.data());
        for(auto* v:u)if(v){sideEffects=true;v->Release();}if(sideEffects)return false;
        D3D11_VIEWPORT vp{};UINT n=1;c->RSGetViewports(&n,&vp);
        if(n!=1||vp.TopLeftX||vp.TopLeftY||vp.Width!=float(width)||vp.Height!=float(height))return false;
        count_=UINT(saved_.size());c->RSGetScissorRects(&count_,saved_.data());auto& entry=found->second;
        if(entry.scissor&&count_!=1)return false;
        // Odd downsampled atlases share their central pixel. Round outward,
        // retaining that sample instead of changing the native filter grid.
        D3D11_RECT selected{LONG(eye?width/2:0),0,LONG(eye?width:(width+1)/2),LONG(height)};
        if(entry.scissor){auto s=saved_[0];selected.left=(std::max)(selected.left,s.left);selected.right=(std::min)(selected.right,s.right);
            selected.top=(std::max)(selected.top,s.top);selected.bottom=(std::min)(selected.bottom,s.bottom);
            selected.left=(std::min)(selected.left,selected.right);selected.top=(std::min)(selected.top,selected.bottom);}
        c->RSSetState(entry.clipped.Get());c->RSSetScissorRects(1,&selected);context_=c;active_=&entry;return true;
    }
    void End(){if(context_){context_->RSSetState(active_->original.Get());context_->RSSetScissorRects(count_,saved_.data());context_.Reset();active_=nullptr;}}
    ~RasterHalf(){End();}
};
}
