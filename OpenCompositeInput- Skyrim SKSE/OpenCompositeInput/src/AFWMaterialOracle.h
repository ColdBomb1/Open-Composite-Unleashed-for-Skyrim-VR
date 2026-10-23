#pragma once
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWMaterialOracleContract.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativePlayerProbeContract.h"
#include "AFWTechniqueObservation.h"
#include "AFWCallSiteProbe.h"
#include <wrl/client.h>
#include <d3d11_1.h>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>
#include <vector>
#include <cstring>
#include <algorithm>
#include <stdexcept>

namespace afw_probe {
// Native MATERIAL correspondence reference, not a new warp or native-layer
// producer. Copies original data before the observed SSS pass and at Submit.
// Two isolated native frames, one bundle in flight, no waits or live repair.
class MaterialOracle {
    // Reuse bounded staging/state serialization, never the material trial's
    // control, native-frame permission, coverage, or gameplay lifetime.
    friend class MenuBoundaryCapture;
    friend class HandGeometryCapture;
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    using Clock=std::chrono::steady_clock;
    struct Plane {
        std::string name;
        Ptr<ID3D11Resource> staging;
        UINT width{},height{},bpp{};
        std::vector<uint8_t> bytes;
    };
    std::vector<Plane> planes_;
    Ptr<ID3D11Query> ready_;
    std::array<Ptr<ID3D11Texture2D>,8> mrt_;
    Ptr<ID3D11Texture2D> depth_;
    Ptr<ID3D11Texture2D> motion_;
    ID3D11DeviceContext* context_=nullptr;
    std::future<bool> writer_;
    std::filesystem::path root_;
    std::ostringstream info_;
    Clock::time_point start_{};
    uint32_t sequence_=0,sourceEye_=0,lastControl_=0;
    uint64_t identity_=0,total_=0;
    uint64_t capturePayloadOverride_=0; // friend-only bounded UI producer capture
    unsigned capturePlaneOverride_=0; // friend-only bounded original geometry capture
    UINT width_=0,height_=0,submitted_=0;
    size_t mapped_=0;
    unsigned issued_=0;
    bool requestChecked_=false,warming_=false,haveControl_=false;
    bool selected_=false,material_=false,pending_=false,stopped_=false;
    bool candidate_=false;
    bool stages_=false,lighting_=false,wideStages_=false;unsigned firstSourceEye_=0,sssStages_=0,deferredStages_=0;
    bool coverageRequired_=false,coverageSaved_=false;
    unsigned lightingDraws_=0;
    Ptr<ID3D11Texture2D> lightingInput_;
    Ptr<ID3D11Texture2D> stageMain_,stageOutput_;
    Ptr<ID3D11ComputeShader> stageShader_;
    std::string stageName_;
    // A read-only provenance probe, not a repaired/replayed final pass. It
    // follows ORIGINAL post-deferred draws through to their Submit resources.
    bool finalColor_=false,finalDrawPending_=false,finalDispatchPending_=false;
    bool centerFinalCrop_=false;
    bool finalBoundaryOnly_=false;
    bool finalDrawOmitted_=false,finalUnscopedTruncated_=false;
    unsigned finalEvents_=0,finalImages_=0,finalPasses_=0;
    unsigned finalNested_=0,finalIssued_=0,finalIssuedDetails_=0;
    bool finalGapIssuedAttempted_=false;
    unsigned finalCurrentPass_=0;
    unsigned finalUnscopedSeen_=0,finalUnscopedRecorded_=0,finalUnscopedOmitted_=0;
    size_t finalUnscopedBytes_=0;
    // A separate, one-shot observation window survives a busy transparent/UI
    // prefix. These events remain UNNAMED: the phase is not a shader identity.
    bool finalGapOpen_=false,finalGapStarted_=false,finalGapClosed_=false,finalGapEvent_=false;
    unsigned finalGapSeen_=0,finalGapRecorded_=0,finalGapOmitted_=0,finalGapImages_=0,finalGapImageOmitted_=0;
    size_t finalGapBytes_=0,finalGapBefore_=0;
    bool finalCallSiteAttempted_=false,finalCallSiteCaptured_=false;
    TechniqueObservation finalTechnique_{};
    uint32_t finalTechniqueIndex_=0;
    Ptr<ID3D11PixelShader> finalTechniquePS_;
    std::string finalPass_,finalPrefix_;
    std::vector<std::string> finalPassStack_;
    std::vector<unsigned> finalPassIds_;
    Ptr<ID3D11Texture2D> finalDestination_;
    std::array<Ptr<ID3D11Texture2D>,2> finalSources_;
    Ptr<ID3D11ComputeShader> finalComputeShader_;
    std::vector<Ptr<IUnknown>> finalIdentities_;
    afw_native_probe::QueryRasterV1 finalRasterQuery_=nullptr;
    static constexpr unsigned FinalEventLimit=256,FinalIdentityLimit=2048;
    static constexpr uint64_t FinalMetadataBudget=256*1024;
    static constexpr unsigned FinalUnscopedLimit=48;
    static constexpr size_t FinalUnscopedMetadataBudget=64*1024;
    static constexpr unsigned FinalGapEventLimit=16,FinalGapImageLimit=4;
    static constexpr size_t FinalGapMetadataBudget=32*1024,FinalGapImageMetadataReserve=12*1024,FinalGapReturnReserve=1024;
    static constexpr size_t FinalGapIssuedMetadataLimit=4096;
    static constexpr uint64_t FinalGapPayloadHeadroom=32ull*1024*1024;
    static bool CopyGapBoundary(const std::string& label) {
        return label=="ISCopySubRegionCS" || label=="ISCopySubRegionCS/Dispatch";
    }
    static bool HdrGapBoundary(const std::string& label) {
        return label=="ISHDRTonemapBlendCinematic" || label=="ISHDRTonemapBlendCinematic/Dispatch" ||
            label=="ISHDRTonemapBlendCinematicFade" || label=="ISHDRTonemapBlendCinematicFade/Dispatch";
    }
    bool RecordGap() {
        ++finalGapSeen_;
        if(finalGapRecorded_>=FinalGapEventLimit || finalGapBytes_+FinalGapReturnReserve>=FinalGapMetadataBudget ||
           finalEvents_>=FinalEventLimit-FinalUnscopedLimit || info_.tellp()>std::streampos(FinalMetadataBudget-64*1024)) {
            ++finalGapOmitted_;return false;
        }
        finalGapEvent_=true;finalGapBefore_=size_t(info_.tellp());return true;
    }
    void FinishGap() {
        if(!finalGapEvent_)return;
        const size_t bytes=size_t(info_.tellp())-finalGapBefore_;
        // Nothing may be rolled back here: before/after staging has happened.
        // FinalImageDecision reserves the entire bounded suffix in advance.
        if(bytes>FinalGapMetadataBudget-finalGapBytes_)throw std::runtime_error("final_gap_reservation_exceeded");
        finalGapBytes_+=bytes;++finalGapRecorded_;finalGapEvent_=false;
    }
    bool GapPayloadFits(const std::array<Ptr<ID3D11Texture2D>,2>& inputs,ID3D11Texture2D* destination,bool compute) const {
        uint64_t bytes=uint64_t(compute?14:31)*65536;unsigned planes=compute?14:31;
        const auto add=[&](ID3D11Texture2D* t,unsigned copies){if(!t)return;D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
            const unsigned eyes=d.Width==width_*2?2:1;const auto b=FinalCrop(width_,height_,0);
            bytes+=uint64_t(b.right-b.left)*(b.bottom-b.top)*Bytes(d.Format)*eyes*copies;planes+=eyes*copies;};
        for(const auto& input:inputs)add(input.Get(),1);add(destination,2);
        return total_+bytes+FinalGapPayloadHeadroom<=FinalPayloadBudget && planes_.size()+planes+128<=512;
    }
    // Called after metadata-only getters, but BEFORE any event staging. A gap
    // quota miss can therefore discard metadata safely; it never erases the
    // manifest entries of already allocated/captured image planes.
    bool FinalImageDecision(bool domain,bool predicated,bool compute,
        const std::array<Ptr<ID3D11Texture2D>,2>& inputs,ID3D11Texture2D* destination,bool& images) {
        images=!finalPass_.empty() && domain;
        const char* omission=nullptr;
        if(finalGapEvent_) {
            const size_t base=size_t(info_.tellp())-finalGapBefore_;
            if(base+FinalGapReturnReserve+256>FinalGapMetadataBudget-finalGapBytes_) {
                auto text=info_.str();text.resize(finalGapBefore_);info_.str(text);info_.clear();info_.seekp(0,std::ios::end);
                --finalEvents_;++finalGapOmitted_;finalGapEvent_=false;return false;
            }
            if(domain) {
                if(finalGapImages_>=FinalGapImageLimit)omission="gap_image_limit";
                else if(predicated)omission="gap_predicated_event";
                else if(base+FinalGapImageMetadataReserve>FinalGapMetadataBudget-finalGapBytes_)omission="gap_image_metadata_reserve";
                else if(!GapPayloadFits(inputs,destination,compute))omission="gap_image_payload_reserve";
                else {images=true;++finalGapImages_;}
                if(!images)++finalGapImageOmitted_;
            }
        } else if(domain && finalPass_.empty())omission="unscoped_budget_policy_metadata_only";
        info_<<finalPrefix_<<"_image_domain="<<domain<<'\n'<<finalPrefix_<<"_images="<<images<<'\n';
        if(omission)info_<<finalPrefix_<<"_image_omission="<<omission<<'\n';
        return true;
    }
    bool RecordUnscoped() {
        ++finalUnscopedSeen_;
        // Preserve at least half the manifest budget for scoped final copies
        // and Submit, regardless of transparent/UI scene complexity.
        if(finalUnscopedRecorded_>=FinalUnscopedLimit || finalEvents_>=FinalEventLimit-FinalUnscopedLimit ||
           finalUnscopedTruncated_ || info_.tellp()>std::streampos(FinalMetadataBudget/2)) {
            ++finalUnscopedOmitted_;return false;
        }
        return true;
    }
    bool FinishUnscoped(size_t before) {
        const auto after=size_t(info_.tellp());
        if(after-before>FinalUnscopedMetadataBudget-finalUnscopedBytes_) {
            auto text=info_.str();text.resize(before);info_.str(text);info_.clear();info_.seekp(0,std::ios::end);
            finalUnscopedTruncated_=true;++finalUnscopedOmitted_;--finalEvents_;return false;
        }
        finalUnscopedBytes_+=after-before;++finalUnscopedRecorded_;return true;
    }
    static std::string DebugName(ID3D11DeviceChild* child) {
        if(!child)return {};
        const GUID id{0x429b8c22,0x9188,0x4b0c,{0x87,0x42,0xac,0xb0,0xbf,0x85,0xc2,0x00}};
        char bytes[512]{};UINT size=sizeof(bytes);std::string text;
        if(SUCCEEDED(child->GetPrivateData(id,&size,bytes)))
            for(UINT i=0;i<(std::min)(size,UINT(sizeof(bytes)));++i)
                if(static_cast<unsigned char>(bytes[i])>=32)text+=bytes[i];
        return text;
    }
    template<size_t N> static std::string ManifestText(const char (&bytes)[N]) {
        // Engine-provided names remain data, bounded even if the terminating
        // read failed. Preserve control/non-ASCII bytes without adding records.
        constexpr char hex[]="0123456789abcdef";std::string text;
        for(size_t i=0;i<N && bytes[i];++i) {
            const auto b=static_cast<unsigned char>(bytes[i]);
            if(b>=32 && b<=126 && b!='\\')text+=char(b);
            else {text+="\\x";text+=hex[b>>4];text+=hex[b&15];}
        }
        return text;
    }
    void KeepIdentity(IUnknown* object) {
        if(!object)return;
        // Keeping an identity alive prevents address reuse from masquerading
        // as the same image or shader later in the selected frame.
        for(const auto& known:finalIdentities_)if(known.Get()==object)return;
        if(finalIdentities_.size()>=FinalIdentityLimit)throw std::runtime_error("final_identity_budget");
        finalIdentities_.emplace_back(object);
    }
    void FinalMetadataBound() {
        if(info_.tellp()>std::streampos(FinalMetadataBudget-1024))throw std::runtime_error("final_metadata_budget");
    }
    void Describe(const std::string& key,ID3D11Resource* resource) {
        info_<<key<<"_identity="<<reinterpret_cast<uintptr_t>(resource)<<'\n';
        if(!resource)return;
        KeepIdentity(resource);info_<<key<<"_label="<<DebugName(resource)<<'\n';
        Ptr<ID3D11Texture2D> t;if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&t)))) {
            D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
            info_<<key<<"_texture="<<d.Width<<','<<d.Height<<','<<d.Format<<','<<d.MipLevels<<','<<d.ArraySize<<','
                 <<d.SampleDesc.Count<<','<<d.BindFlags<<'\n';
        }
    }
    bool FinalImageDomain(ID3D11Texture2D* t) const {
        if(!t)return false;D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        return Single(d) && d.Height==height_ && (d.Width==width_ || d.Width==width_*2) &&
            !(d.BindFlags&D3D11_BIND_DEPTH_STENCIL) && Bytes(d.Format)>=4;
    }
    void FinalImages(ID3D11DeviceContext* c,ID3D11Texture2D* t,const std::string& name) {
        D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        const unsigned eyes=d.Width==width_*2?2:1;
        for(unsigned eye=0;eye<eyes;++eye){const auto box=ObservedFinalCrop(eye);
            Texture(c,t,name+(eyes==2?"-eye"+std::to_string(eye):"-mono"),&box);}
        // A mono resource's actual eye is deliberately NOT inferred from the
        // current world-eye parity. Submit rectangles provide that identity.
    }
    // HDR blending reads the full-resolution scene from t1, with a smaller
    // bloom texture in t0. Never gate the scene snapshot on t0's dimensions.
    std::array<Ptr<ID3D11Texture2D>,2> FinalInputs(ID3D11DeviceContext* c,const std::string& prefix,bool compute) {
        std::array<Ptr<ID3D11Texture2D>,2> inputs;
        ID3D11ShaderResourceView* raw[3]{};
        if(compute)c->CSGetShaderResources(0,3,raw);else c->PSGetShaderResources(0,3,raw);
        std::array<Ptr<ID3D11ShaderResourceView>,3> owned;
        for(unsigned slot=0;slot<3;++slot)owned[slot].Attach(raw[slot]);
        for(unsigned slot=0;slot<3;++slot){const auto& srv=owned[slot];KeepIdentity(srv.Get());
            Ptr<ID3D11Resource> r;Ptr<ID3D11Texture2D> t;
            bool viewValid=false;
            if(srv){srv->GetResource(&r);r.As(&t);D3D11_SHADER_RESOURCE_VIEW_DESC v{};srv->GetDesc(&v);
                info_<<prefix<<"_t"<<slot<<"_view="<<v.Format<<','<<v.ViewDimension<<','<<v.Texture2D.MostDetailedMip<<','<<v.Texture2D.MipLevels<<'\n';
                viewValid=v.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2D && !v.Texture2D.MostDetailedMip && v.Texture2D.MipLevels==1;}
            Describe(prefix+"-t"+std::to_string(slot),r.Get());
            if(slot<2 && viewValid && FinalImageDomain(t.Get()))inputs[slot]=t;
        }
        return inputs;
    }
    void FinalSamplers(ID3D11DeviceContext* c,const std::string& prefix,bool compute) {
        ID3D11SamplerState* raw[3]{};
        if(compute)c->CSGetSamplers(0,3,raw);else c->PSGetSamplers(0,3,raw);
        std::array<Ptr<ID3D11SamplerState>,3> owned;
        for(unsigned slot=0;slot<3;++slot)owned[slot].Attach(raw[slot]);
        for(unsigned slot=0;slot<3;++slot){const auto& s=owned[slot];if(!s)continue;
            D3D11_SAMPLER_DESC d{};s->GetDesc(&d);info_<<prefix<<"_s"<<slot<<'='<<d.Filter<<','<<d.AddressU<<','<<d.AddressV<<','<<d.AddressW<<','
                <<d.MipLODBias<<','<<d.MaxAnisotropy<<','<<d.ComparisonFunc<<','<<d.MinLOD<<','<<d.MaxLOD;
            for(float x:d.BorderColor)info_<<','<<x;info_<<'\n';}
    }
    void FinalInputImages(ID3D11DeviceContext* c) {
        for(unsigned slot=0;slot<2;++slot)if(finalSources_[slot])
            FinalImages(c,finalSources_[slot].Get(),finalPrefix_+"-source-t"+std::to_string(slot)+"-before");
    }
    void FinalGeometryBuffer(ID3D11DeviceContext* c,ID3D11Buffer* buffer,const std::string& name) {
        info_<<name<<"_identity="<<reinterpret_cast<uintptr_t>(buffer)<<'\n';if(!buffer)return;
        KeepIdentity(buffer);D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);
        info_<<name<<"_byte_width="<<d.ByteWidth<<'\n';
        // Fullscreen quads usually have tiny dedicated buffers. Do not copy a
        // shared scene arena or infer an indexed range without its index data.
        if(!d.ByteWidth || d.ByteWidth>(capturePayloadOverride_?16u*1024*1024:65536u)){
            if(capturePayloadOverride_)throw std::runtime_error("ui_geometry_buffer_size_limit");
            info_<<name<<"_omission=geometry_buffer_size_limit\n";return;}
        if(!Reserve(d.ByteWidth))throw std::runtime_error("final_geometry_budget");
        Plane p;p.name=name;p.width=d.ByteWidth;p.height=p.bpp=1;
        info_<<name<<"_layout="<<d.ByteWidth<<",1,0,1\n";
        d.BindFlags=d.MiscFlags=d.StructureByteStride=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Ptr<ID3D11Device> dev;c->GetDevice(&dev);Ptr<ID3D11Buffer> staging;
        if(FAILED(dev->CreateBuffer(&d,nullptr,&staging)))throw std::runtime_error("final_geometry_allocation");
        p.staging=staging;planes_.push_back(std::move(p));c->CopyResource(staging.Get(),buffer);
    }
    void FinalGeometry(ID3D11DeviceContext* c,uint32_t slotBits=~0u) {
        Ptr<ID3D11InputLayout> layout;c->IAGetInputLayout(&layout);KeepIdentity(layout.Get());
        info_<<finalPrefix_<<"_input_layout_identity="<<reinterpret_cast<uintptr_t>(layout.Get())<<'\n';
        const unsigned slots=capturePayloadOverride_?32:2;
        ID3D11Buffer* raw[32]{};UINT strides[32]{},offsets[32]{};c->IAGetVertexBuffers(0,slots,raw,strides,offsets);
        std::array<Ptr<ID3D11Buffer>,32> owned;
        for(unsigned slot=0;slot<slots;++slot)owned[slot].Attach(raw[slot]);
        for(unsigned slot=0;slot<slots;++slot){if(!(slotBits&(1u<<slot)))continue;const auto& b=owned[slot];
            const auto name=finalPrefix_+"-vb"+std::to_string(slot);
            info_<<name<<"_binding="<<strides[slot]<<','<<offsets[slot]<<'\n';FinalGeometryBuffer(c,b.Get(),name);}
        Ptr<ID3D11Buffer> ib;DXGI_FORMAT format{};UINT offset{};c->IAGetIndexBuffer(&ib,&format,&offset);
        info_<<finalPrefix_<<"_index_binding="<<format<<','<<offset<<'\n';FinalGeometryBuffer(c,ib.Get(),finalPrefix_+"-ib");
    }
    std::string FinalEffectiveState(ID3D11DeviceContext* c,const std::string& key) {
        // Serialize before appending so optional gap issued-state metadata can
        // be omitted without rolling back any already staged image manifest.
        std::ostringstream state;
        Ptr<ID3D11RasterizerState> raster;c->RSGetState(&raster);KeepIdentity(raster.Get());D3D11_RASTERIZER_DESC rs{};
        if(raster)raster->GetDesc(&rs);else{rs.FillMode=D3D11_FILL_SOLID;rs.CullMode=D3D11_CULL_BACK;rs.DepthClipEnable=TRUE;}
        state<<key<<"_raster="<<rs.FillMode<<','<<rs.CullMode<<','<<rs.FrontCounterClockwise<<','<<rs.DepthBias<<','<<rs.DepthBiasClamp<<','
             <<rs.SlopeScaledDepthBias<<','<<rs.DepthClipEnable<<','<<rs.ScissorEnable<<','<<rs.MultisampleEnable<<','<<rs.AntialiasedLineEnable<<'\n';
        UINT n=16;D3D11_RECT rects[16]{};c->RSGetScissorRects(&n,rects);state<<key<<"_scissors="<<n;
        for(UINT i=0;i<n;++i)state<<';'<<rects[i].left<<','<<rects[i].top<<','<<rects[i].right<<','<<rects[i].bottom;state<<'\n';
        n=16;D3D11_VIEWPORT views[16]{};c->RSGetViewports(&n,views);state<<key<<"_viewports="<<n;
        for(UINT i=0;i<n;++i)state<<';'<<views[i].TopLeftX<<','<<views[i].TopLeftY<<','<<views[i].Width<<','<<views[i].Height<<','<<views[i].MinDepth<<','<<views[i].MaxDepth;state<<'\n';
        Ptr<ID3D11ShaderResourceView> source;c->PSGetShaderResources(0,1,&source);Ptr<ID3D11Resource> input;if(source)source->GetResource(&input);
        Ptr<ID3D11RenderTargetView> target;c->OMGetRenderTargets(1,&target,nullptr);Ptr<ID3D11Resource> output;if(target)target->GetResource(&output);
        KeepIdentity(input.Get());KeepIdentity(output.Get());
        state<<key<<"_t0_identity="<<reinterpret_cast<uintptr_t>(input.Get())<<'\n'<<key<<"_rt0_identity="<<reinterpret_cast<uintptr_t>(output.Get())<<'\n';
        // Changing destination inside an outer Draw callback would invalidate
        // the before/after image pair. Refuse to certify such an association.
        if(finalDestination_ && output.Get()!=finalDestination_.Get())throw std::runtime_error("final_nested_destination_changed");
        for(unsigned slot=0;slot<2;++slot)if(finalSources_[slot]){
            Ptr<ID3D11ShaderResourceView> s;c->PSGetShaderResources(slot,1,&s);Ptr<ID3D11Resource> r;if(s)s->GetResource(&r);
            if(r.Get()!=finalSources_[slot].Get())throw std::runtime_error("final_nested_source_changed");}
        return state.str();
    }
    void ValidateGapDrawBindings(ID3D11DeviceContext* c) {
        if(!finalGapEvent_ || !finalDestination_)return;
        Ptr<ID3D11RenderTargetView> target;c->OMGetRenderTargets(1,&target,nullptr);
        Ptr<ID3D11Resource> resource;if(target)target->GetResource(&resource);
        if(resource.Get()!=finalDestination_.Get())throw std::runtime_error("final_gap_destination_changed");
        for(unsigned slot=0;slot<2;++slot)if(finalSources_[slot]) {
            Ptr<ID3D11ShaderResourceView> source;c->PSGetShaderResources(slot,1,&source);resource.Reset();if(source)source->GetResource(&resource);
            if(resource.Get()!=finalSources_[slot].Get())throw std::runtime_error("final_gap_source_changed");
        }
    }
    void PrepareFinalDraw(ID3D11DeviceContext* c,const char* kind,UINT count,UINT instances,UINT start,INT base,UINT first) {
        if(c!=context_)throw std::runtime_error("final_draw_context");
        if(finalDrawPending_)throw std::runtime_error("final_draw_missing_after");
        if(++finalEvents_>FinalEventLimit)throw std::runtime_error("final_event_budget");
        finalPrefix_="final-draw"+std::to_string(finalEvents_);finalDrawPending_=true;finalNested_=finalIssued_=finalIssuedDetails_=0;finalGapIssuedAttempted_=false;
        info_<<finalPrefix_<<"_scope="<<finalPass_<<'\n'<<finalPrefix_<<"_kind="<<(kind?kind:"unknown")<<'\n'
             <<finalPrefix_<<"_args="<<count<<','<<instances<<','<<start<<','<<base<<','<<first<<'\n';
        if(finalGapEvent_)info_<<finalPrefix_<<"_phase=post_copy_pre_hdr\n";
        Ptr<ID3D11PixelShader> ps;Ptr<ID3D11VertexShader> vs;c->PSGetShader(&ps,nullptr,nullptr);c->VSGetShader(&vs,nullptr,nullptr);
        KeepIdentity(ps.Get());KeepIdentity(vs.Get());
        info_<<finalPrefix_<<"_ps="<<reinterpret_cast<uintptr_t>(ps.Get())<<'\n'<<finalPrefix_<<"_ps_label="<<DebugName(ps.Get())<<'\n'
             <<finalPrefix_<<"_vs="<<reinterpret_cast<uintptr_t>(vs.Get())<<'\n'<<finalPrefix_<<"_vs_label="<<DebugName(vs.Get())<<'\n';
        const auto inputs=FinalInputs(c,finalPrefix_,false);
        ID3D11RenderTargetView* raw[8]{};Ptr<ID3D11DepthStencilView> dsv;c->OMGetRenderTargets(8,raw,&dsv);
        std::array<Ptr<ID3D11RenderTargetView>,8> rt;unsigned targets=0;Ptr<ID3D11Texture2D> destination;bool targetView=false;
        for(unsigned slot=0;slot<8;++slot)rt[slot].Attach(raw[slot]);
        for(unsigned slot=0;slot<8;++slot){if(!rt[slot])continue;++targets;KeepIdentity(rt[slot].Get());
            Ptr<ID3D11Resource> r;rt[slot]->GetResource(&r);Describe(finalPrefix_+"-rt"+std::to_string(slot),r.Get());
            D3D11_RENDER_TARGET_VIEW_DESC v{};rt[slot]->GetDesc(&v);info_<<finalPrefix_<<"_rt"<<slot<<"_view="<<v.Format<<','<<v.ViewDimension<<','<<v.Texture2D.MipSlice<<'\n';
            if(!slot){r.As(&destination);targetView=v.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D && !v.Texture2D.MipSlice;}}
        Ptr<ID3D11Resource> depth;if(dsv){dsv->GetResource(&depth);KeepIdentity(dsv.Get());}Describe(finalPrefix_+"-dsv",depth.Get());
        UINT n=16;D3D11_VIEWPORT views[16]{};c->RSGetViewports(&n,views);info_<<finalPrefix_<<"_viewports="<<n;
        for(UINT i=0;i<n;++i)info_<<';'<<views[i].TopLeftX<<','<<views[i].TopLeftY<<','<<views[i].Width<<','<<views[i].Height<<','<<views[i].MinDepth<<','<<views[i].MaxDepth;info_<<'\n';
        n=16;D3D11_RECT scissors[16]{};c->RSGetScissorRects(&n,scissors);info_<<finalPrefix_<<"_scissors="<<n;
        for(UINT i=0;i<n;++i)info_<<';'<<scissors[i].left<<','<<scissors[i].top<<','<<scissors[i].right<<','<<scissors[i].bottom;info_<<'\n';
        Ptr<ID3D11RasterizerState> raster;c->RSGetState(&raster);D3D11_RASTERIZER_DESC rs{};
        if(raster)raster->GetDesc(&rs);else{rs.FillMode=D3D11_FILL_SOLID;rs.CullMode=D3D11_CULL_BACK;rs.DepthClipEnable=TRUE;}
        info_<<finalPrefix_<<"_raster="<<rs.FillMode<<','<<rs.CullMode<<','<<rs.FrontCounterClockwise<<','<<rs.DepthBias<<','<<rs.DepthBiasClamp<<','
             <<rs.SlopeScaledDepthBias<<','<<rs.DepthClipEnable<<','<<rs.ScissorEnable<<','<<rs.MultisampleEnable<<','<<rs.AntialiasedLineEnable<<'\n';
        afw_native_probe::RasterV1 gameRaster;gameRaster.sequence=sequence_;gameRaster.mainDepthIdentity=identity_;
        const HRESULT gameRasterResult=finalRasterQuery_?finalRasterQuery_(c,&gameRaster):E_NOINTERFACE;
        info_<<finalPrefix_<<"_game_raster_query="<<uint32_t(gameRasterResult)<<'\n';
        if(gameRasterResult==S_OK){Ptr<ID3D11RasterizerState> original;original.Attach(gameRaster.rasterizer);
            if(gameRaster.byteSize!=sizeof(gameRaster) || gameRaster.version!=1 || gameRaster.reserved || gameRaster.sequence!=sequence_ || gameRaster.mainDepthIdentity!=identity_ || gameRaster.worldEye>1 || gameRaster.scissorCount>16)
                throw std::runtime_error("final_game_raster_contract");
            D3D11_RASTERIZER_DESC gr{};if(original)original->GetDesc(&gr);else{gr.FillMode=D3D11_FILL_SOLID;gr.CullMode=D3D11_CULL_BACK;gr.DepthClipEnable=TRUE;}
            info_<<finalPrefix_<<"_game_raster="<<gr.FillMode<<','<<gr.CullMode<<','<<gr.FrontCounterClockwise<<','<<gr.DepthBias<<','<<gr.DepthBiasClamp<<','
                 <<gr.SlopeScaledDepthBias<<','<<gr.DepthClipEnable<<','<<gr.ScissorEnable<<','<<gr.MultisampleEnable<<','<<gr.AntialiasedLineEnable<<'\n';
            info_<<finalPrefix_<<"_game_scissors="<<gameRaster.scissorCount;
            for(UINT i=0;i<gameRaster.scissorCount;++i){const auto& b=gameRaster.scissors[i];info_<<';'<<b.left<<','<<b.top<<','<<b.right<<','<<b.bottom;}info_<<'\n';
            info_<<finalPrefix_<<"_game_world_eye="<<gameRaster.worldEye<<'\n';}
        Ptr<ID3D11DepthStencilState> depthState;UINT stencil{};c->OMGetDepthStencilState(&depthState,&stencil);D3D11_DEPTH_STENCIL_DESC ds{};
        if(depthState)depthState->GetDesc(&ds);else{ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;ds.DepthFunc=D3D11_COMPARISON_LESS;ds.StencilReadMask=ds.StencilWriteMask=255;}
        info_<<finalPrefix_<<"_depth_state="<<ds.DepthEnable<<','<<ds.DepthWriteMask<<','<<ds.DepthFunc<<','<<ds.StencilEnable<<','
             <<unsigned(ds.StencilReadMask)<<','<<unsigned(ds.StencilWriteMask)<<','<<stencil<<'\n';
        for(unsigned face=0;face<2;++face){const auto& f=face?ds.BackFace:ds.FrontFace;info_<<finalPrefix_<<"_stencil_face"<<face<<'='<<f.StencilFailOp<<','<<f.StencilDepthFailOp<<','<<f.StencilPassOp<<','<<f.StencilFunc<<'\n';}
        Ptr<ID3D11BlendState> blend;FLOAT factors[4]{};UINT sampleMask{};c->OMGetBlendState(&blend,factors,&sampleMask);D3D11_BLEND_DESC bs{};
        if(blend)blend->GetDesc(&bs);else{for(auto& b:bs.RenderTarget){b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_ZERO;b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=15;}}
        info_<<finalPrefix_<<"_blend="<<bs.AlphaToCoverageEnable<<','<<bs.IndependentBlendEnable<<','<<sampleMask;
        for(float f:factors)info_<<','<<f;info_<<'\n';
        for(unsigned slot=0;slot<8;++slot)if(rt[slot]){const auto& b=bs.RenderTarget[bs.IndependentBlendEnable?slot:0];info_<<finalPrefix_<<"_blend_rt"<<slot<<'='<<b.BlendEnable<<','<<b.SrcBlend<<','<<b.DestBlend<<','<<b.BlendOp<<','<<b.SrcBlendAlpha<<','<<b.DestBlendAlpha<<','<<b.BlendOpAlpha<<','<<unsigned(b.RenderTargetWriteMask)<<'\n';}
        Ptr<ID3D11Predicate> predicate;BOOL predicateValue{};c->GetPredication(&predicate,&predicateValue);
        info_<<finalPrefix_<<"_predicate="<<reinterpret_cast<uintptr_t>(predicate.Get())<<','<<predicateValue<<'\n';KeepIdentity(predicate.Get());
        D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);info_<<finalPrefix_<<"_topology="<<topology<<'\n';
        const bool imageDomain=targets==1 && targetView && (inputs[0] || inputs[1]) && FinalImageDomain(destination.Get());
        // One caller/technique snapshot per selected frame, only on the first
        // eligible original six-index draw in the unexplained copy-to-HDR gap.
        // This records provenance, NEVER grants a rendering exemption. All text
        // goes through the existing gap metadata preflight before GPU staging.
        const bool callSite=finalGapEvent_ && !finalCallSiteAttempted_ && finalPass_.empty() && imageDomain &&
            !predicate && kind && std::strcmp(kind,"DrawIndexed")==0 && count==6 && !instances && !start && !base && !first;
        if(callSite) {
            // Consume the attempt even if the metadata preflight later omits
            // this record. A full gap budget must never trigger repeated walks.
            finalCallSiteAttempted_=true;
            const auto trace=afw_call_site::CaptureCallSite();
            info_<<finalPrefix_<<"_callsite_version="<<trace.version<<'\n'
                 <<finalPrefix_<<"_callsite_frames="<<trace.recoveredFrameCount<<'\n'
                 <<finalPrefix_<<"_callsite_resolved="<<trace.resolvedFrameCount<<'\n'
                 <<finalPrefix_<<"_callsite_flags="<<trace.flags<<'\n';
            for(unsigned i=0;i<trace.recoveredFrameCount;++i) {
                const auto& frame=trace.frames[i];
                info_<<finalPrefix_<<"_callsite"<<i<<"_module="<<frame.module.data()<<'\n'
                     <<finalPrefix_<<"_callsite"<<i<<"_rva="<<frame.rva<<'\n'
                     <<finalPrefix_<<"_callsite"<<i<<"_flags="<<frame.flags<<'\n';
            }
            info_<<finalPrefix_<<"_technique_observation_index="<<finalTechniqueIndex_<<'\n'
                 <<finalPrefix_<<"_technique_owner_certified=0\n";
            if(finalTechniqueIndex_) {
                const auto& t=finalTechnique_;
                info_<<finalPrefix_<<"_technique_context="<<t.contextIdentity<<'\n'
                     <<finalPrefix_<<"_technique_shader_object="<<t.shaderObject<<'\n'
                     <<finalPrefix_<<"_technique_vtable="<<t.shaderVtable<<'\n'
                     <<finalPrefix_<<"_technique_type="<<t.shaderType<<'\n'
                     <<finalPrefix_<<"_technique_descriptors="<<t.vertexDescriptor<<','<<t.pixelDescriptor<<'\n'
                     <<finalPrefix_<<"_technique_skip_pixel="<<unsigned(t.skipPixelShader)<<'\n'
                     <<finalPrefix_<<"_technique_returned="<<unsigned(t.result)<<'\n'
                     <<finalPrefix_<<"_technique_read_status="<<unsigned(t.vtableRead)<<','<<unsigned(t.typeRead)<<','<<unsigned(t.nameRead)<<','<<unsigned(t.originalNameRead)<<'\n'
                     <<finalPrefix_<<"_technique_name="<<ManifestText(t.name)<<'\n'
                     <<finalPrefix_<<"_technique_original_name="<<ManifestText(t.originalShaderName)<<'\n'
                     <<finalPrefix_<<"_technique_names_truncated="<<unsigned(t.nameTruncated)<<','<<unsigned(t.originalNameTruncated)<<'\n'
                     <<finalPrefix_<<"_technique_return_ps="<<t.boundPixelShader<<'\n'
                     <<finalPrefix_<<"_technique_return_ps_matches_draw="<<(t.boundPixelShader && t.boundPixelShader==reinterpret_cast<uint64_t>(ps.Get()))<<'\n';
            }
        }
        bool images=false;
        if(!FinalImageDecision(imageDomain,bool(predicate),false,inputs,destination.Get(),images)){finalDrawOmitted_=true;return;}
        if(callSite){finalCallSiteCaptured_=true;KeepIdentity(finalTechniquePS_.Get());}
        FinalMetadataBound();
        if(images){if(predicate)throw std::runtime_error("final_predicated_image_draw");
            ++finalImages_;finalDestination_=destination;finalSources_=inputs;
            FinalInputImages(c);FinalImages(c,destination.Get(),finalPrefix_+"-destination-before");
            FinalSamplers(c,finalPrefix_,false);Constants(c,true,finalPrefix_+"-ps",false);
            Constants(c,false,finalPrefix_+"-vs",false,true);FinalGeometry(c);FinalMetadataBound();}
    }
    void PrepareStage(ID3D11DeviceContext* c,const std::string& label,UINT x,UINT y,UINT z) {
        const bool sss=label.find("SeparableSSSCS.hlsl")!=std::string::npos;
        const bool deferred=label.find("DeferredCompositeCS.hlsl")!=std::string::npos;
        if(!sss && !deferred)return;
        if(stageOutput_ || (sss && (sssStages_>=2 || deferredStages_)) || (deferred && (!sssStages_ || deferredStages_)))
            throw std::runtime_error("stage_order_or_limit");
        // These installed-source variants both use 8x8x1. Record the dispatch,
        // reject indirect/partial/unknown domains, never expand game dispatches.
        if(x!=(width_*2+7)/8 || y!=(height_+7)/8 || z!=1)throw std::runtime_error("stage_dispatch_domain");
        Ptr<ID3D11Predicate> pred;BOOL value{};c->GetPredication(&pred,&value);
        if(pred)throw std::runtime_error("predicated_stage");
        Ptr<ID3D11UnorderedAccessView> uav;c->CSGetUnorderedAccessViews(0,1,&uav);
        if(!uav)throw std::runtime_error("stage_output_missing");
        D3D11_UNORDERED_ACCESS_VIEW_DESC view{};uav->GetDesc(&view);
        Ptr<ID3D11Resource> resource;uav->GetResource(&resource);
        if(view.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D || view.Texture2D.MipSlice || FAILED(resource.As(&stageOutput_)))
            throw std::runtime_error("stage_output_view");
        D3D11_TEXTURE2D_DESC desc{};stageOutput_->GetDesc(&desc);
        if(!Single(desc) || desc.Width!=width_*2 || desc.Height!=height_ ||
           (desc.Format!=DXGI_FORMAT_R11G11B10_FLOAT && desc.Format!=DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT) ||
           view.Format!=desc.Format || (deferred && stageOutput_!=stageMain_))throw std::runtime_error("stage_output_domain");
        c->CSGetShader(&stageShader_,nullptr,nullptr);
        stageName_=sss?"post-sss-"+std::to_string(sssStages_+1):"post-deferred";
        info_<<stageName_<<"_label=";
        for(char ch:label)if(static_cast<unsigned char>(ch)>=32)info_<<ch;
        info_<<'\n'<<stageName_<<"_dispatch="<<x<<','<<y<<','<<z<<'\n';
    }
    void PrepareFinalDispatch(ID3D11DeviceContext* c,ID3D11ComputeShader* cs,UINT x,UINT y,UINT z) {
        if(++finalEvents_>FinalEventLimit)throw std::runtime_error("final_event_budget");
        finalPrefix_="final-dispatch"+std::to_string(finalEvents_);KeepIdentity(cs);
        info_<<finalPrefix_<<"_scope="<<finalPass_<<'\n'<<finalPrefix_<<"_shader="<<reinterpret_cast<uintptr_t>(cs)<<'\n'
             <<finalPrefix_<<"_label="<<DebugName(cs)<<'\n'<<finalPrefix_<<"_groups="<<x<<','<<y<<','<<z<<'\n';
        if(finalGapEvent_)info_<<finalPrefix_<<"_phase=post_copy_pre_hdr\n";
        const auto inputs=FinalInputs(c,finalPrefix_,true);
        ID3D11UnorderedAccessView* raw[8]{};c->CSGetUnorderedAccessViews(0,8,raw);
        unsigned targets=0;bool targetView=false;Ptr<ID3D11Texture2D> destination;
        std::array<Ptr<ID3D11UnorderedAccessView>,8> owned;
        for(unsigned slot=0;slot<8;++slot)owned[slot].Attach(raw[slot]);
        for(unsigned slot=0;slot<8;++slot){const auto& u=owned[slot];
            if(!u)continue;++targets;KeepIdentity(u.Get());Ptr<ID3D11Resource> r;u->GetResource(&r);
            Describe(finalPrefix_+"-u"+std::to_string(slot),r.Get());D3D11_UNORDERED_ACCESS_VIEW_DESC v{};u->GetDesc(&v);
            info_<<finalPrefix_<<"_u"<<slot<<"_view="<<v.Format<<','<<v.ViewDimension<<','<<v.Texture2D.MipSlice<<'\n';
            if(!slot){r.As(&destination);targetView=v.ViewDimension==D3D11_UAV_DIMENSION_TEXTURE2D && !v.Texture2D.MipSlice;}}
        Ptr<ID3D11Predicate> pred;BOOL value{};c->GetPredication(&pred,&value);KeepIdentity(pred.Get());
        info_<<finalPrefix_<<"_predicate="<<reinterpret_cast<uintptr_t>(pred.Get())<<','<<value<<'\n';
        const bool imageDomain=targets==1 && targetView && (inputs[0] || inputs[1]) && FinalImageDomain(destination.Get());
        bool images=false;
        if(!FinalImageDecision(imageDomain,bool(pred),true,inputs,destination.Get(),images))return;
        if(images){if(pred)throw std::runtime_error("final_predicated_image_dispatch");
            ++finalImages_;finalDestination_=destination;finalSources_=inputs;finalComputeShader_=cs;
            FinalInputImages(c);FinalImages(c,destination.Get(),finalPrefix_+"-destination-before");
            FinalSamplers(c,finalPrefix_,true);Constants(c,false,finalPrefix_+"-cs",false);}
        FinalMetadataBound();finalDispatchPending_=true;
    }
    struct PredicateGuard {
        ID3D11DeviceContext* c; Ptr<ID3D11Predicate> p; BOOL value{};
        bool enabled;
        explicit PredicateGuard(ID3D11DeviceContext* ctx,bool use=true):c(ctx),enabled(use) { if(enabled){c->GetPredication(&p,&value); c->SetPredication(nullptr,FALSE);} }
        ~PredicateGuard(){if(enabled)c->SetPredication(p.Get(),value);}
    };
    static bool Single(const D3D11_TEXTURE2D_DESC& d) {
        return d.Width && d.Height && d.MipLevels==1 && d.ArraySize==1 && d.SampleDesc.Count==1;
    }
    bool Reserve(uint64_t bytes) {
        if(!bytes || bytes>(capturePayloadOverride_?capturePayloadOverride_:finalColor_?FinalPayloadBudget:PayloadBudget)-total_ || planes_.size()>=(capturePlaneOverride_?capturePlaneOverride_:finalColor_?512u:lighting_?160u:coverageRequired_?50u:48u)) return false;
        total_+=bytes; return true;
    }
    void Texture(ID3D11DeviceContext* c,ID3D11Texture2D* src,const std::string& name,const D3D11_BOX* box=nullptr) {
        if(finalColor_)KeepIdentity(src);
        D3D11_TEXTURE2D_DESC d{}; src->GetDesc(&d);
        const auto bpp=Bytes(d.Format);
        if(!Single(d) || !bpp) throw std::runtime_error("texture_layout");
        const D3D11_BOX b=box?*box:D3D11_BOX{0,0,0,d.Width,d.Height,1};
        if(b.left>=b.right || b.top>=b.bottom || b.right>d.Width || b.bottom>d.Height || b.front || b.back!=1)
            throw std::runtime_error("texture_rect");
        // D3D11 depth-stencil resources require a full subresource copy.
        if((d.BindFlags&D3D11_BIND_DEPTH_STENCIL) && box) throw std::runtime_error("partial_depth");
        Ptr<ID3D11Device> dev,owner; c->GetDevice(&dev); src->GetDevice(&owner);
        if(dev!=owner) throw std::runtime_error("texture_device");
        Plane p; p.name=name; p.width=b.right-b.left; p.height=b.bottom-b.top; p.bpp=bpp;
        if(!Reserve(uint64_t(p.width)*p.height*bpp)) throw std::runtime_error("payload_budget");
        info_<<name<<"_layout="<<p.width<<','<<p.height<<','<<d.Format<<','<<bpp<<'\n'
             <<name<<"_source="<<d.Width<<','<<d.Height<<','<<reinterpret_cast<uintptr_t>(src)<<'\n'
             <<name<<"_rect="<<b.left<<','<<b.top<<','<<b.right<<','<<b.bottom<<'\n';
        d.Width=p.width; d.Height=p.height; d.BindFlags=d.MiscFlags=0;
        d.Usage=D3D11_USAGE_STAGING; d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Ptr<ID3D11Texture2D> staging;
        if(FAILED(dev->CreateTexture2D(&d,nullptr,&staging))) throw std::runtime_error("texture_allocation");
        p.staging=staging; planes_.push_back(std::move(p));
        if(box) c->CopySubresourceRegion(staging.Get(),0,0,0,0,src,0,&b);
        else c->CopyResource(staging.Get(),src);
    }
    void Constants(ID3D11DeviceContext* c,bool pixel=false,const std::string& prefix="cs",bool requireFrame=true,bool vertex=false) {
        ID3D11Buffer* raw[14]{};
        if(vertex)c->VSGetConstantBuffers(0,14,raw);else if(pixel)c->PSGetConstantBuffers(0,14,raw);else c->CSGetConstantBuffers(0,14,raw);
        std::array<Ptr<ID3D11Buffer>,14> buffers;
        for(unsigned i=0;i<14;++i) buffers[i].Attach(raw[i]);
        // Save the original byte layout, not guessed matrices from a different
        // pipeline stage. b12 is REQUIRED for this observed installed shader.
        if(requireFrame && !pixel && !buffers[12]) throw std::runtime_error("missing_frame_constants");
        Ptr<ID3D11Device> dev; c->GetDevice(&dev);
        Ptr<ID3D11DeviceContext1> c1; c->QueryInterface(IID_PPV_ARGS(&c1));
        for(unsigned i=0;i<14;++i) if(buffers[i]) {
            D3D11_BUFFER_DESC d{}; buffers[i]->GetDesc(&d);
            if(!d.ByteWidth || d.ByteWidth>65536 || !Reserve(d.ByteWidth)) throw std::runtime_error("constant_budget");
            if(requireFrame && !pixel && i==12 && d.ByteWidth<87*16) throw std::runtime_error("frame_constants_size");
            Plane p; p.name=prefix+"-b"+std::to_string(i); p.width=d.ByteWidth; p.height=1; p.bpp=1;
            info_<<p.name<<"_layout="<<d.ByteWidth<<",1,0,1\n";
            UINT first=0,count=d.ByteWidth/16;
            if(c1) {
                Ptr<ID3D11Buffer> bound;
                if(vertex)c1->VSGetConstantBuffers1(i,1,&bound,&first,&count);
                else if(pixel)c1->PSGetConstantBuffers1(i,1,&bound,&first,&count);
                else c1->CSGetConstantBuffers1(i,1,&bound,&first,&count);
                if(bound!=buffers[i]) throw std::runtime_error("constant_binding_changed");
            }
            info_<<p.name<<"_range="<<first<<','<<count<<'\n';
            d.BindFlags=d.MiscFlags=d.StructureByteStride=0; d.Usage=D3D11_USAGE_STAGING; d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            Ptr<ID3D11Buffer> staging;
            if(FAILED(dev->CreateBuffer(&d,nullptr,&staging))) throw std::runtime_error("constant_allocation");
            p.staging=staging; planes_.push_back(std::move(p)); c->CopyResource(staging.Get(),buffers[i].Get());
        }
    }
    void Save() {
        info_<<"payload_bytes="<<total_<<"\nplanes="<<planes_.size()<<"\nbundle_complete=1\n";
        auto file=root_/("sample-"+std::to_string(issued_));
        writer_=std::async(std::launch::async,[file,info=info_.str(),planes=std::move(planes_)] {
            for(const auto& p:planes) {
                std::ofstream out(file.string()+"-"+p.name+".bin",std::ios::binary);
                out.write(reinterpret_cast<const char*>(p.bytes.data()),p.bytes.size()); out.close();
                if(!out) return false;
            }
            std::ofstream out(file.string()+".txt"); out<<info; out.close(); return bool(out);
        });
        pending_=false; ready_.Reset();
    }
    void Poll(ID3D11DeviceContext* c) {
        if(writer_.valid()) {
            if(writer_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            if(!writer_.get()) throw std::runtime_error("writer_failed");
            ++saved;
        }
        if(!pending_ || c!=context_) return;
        auto hr=c->GetData(ready_.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if(hr==S_FALSE) return;
        if(FAILED(hr)) throw std::runtime_error("query_failed");
        // At most one plane is mapped/copied per frame. Do not copy 100+ MB
        // synchronously in a single render tick. No second bundle until saved.
        auto& p=planes_.at(mapped_);
        if(!p.staging){
            if(p.bytes.size()!=size_t(p.width)*p.height*p.bpp)throw std::runtime_error("CPU plane size mismatch");
            if(++mapped_==planes_.size())Save();return;
        }
        p.bytes.resize(size_t(p.width)*p.height*p.bpp); // before Map (exception-safe)
        D3D11_MAPPED_SUBRESOURCE m{};
        hr=c->Map(p.staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
        if(hr==DXGI_ERROR_WAS_STILL_DRAWING) return;
        if(FAILED(hr)) throw std::runtime_error("map_failed");
        for(UINT y=0;y<p.height;++y) memcpy(p.bytes.data()+size_t(y)*p.width*p.bpp,
            static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch,size_t(p.width)*p.bpp);
        c->Unmap(p.staging.Get(),0); p.staging.Reset();
        if(++mapped_==planes_.size()) Save();
    }
public:
    static constexpr uint64_t PayloadBudget=192ull*1024*1024; // <=384 MiB staging+CPU; typically <256 MiB combined
    static constexpr uint64_t FinalPayloadBudget=128ull*1024*1024;
    unsigned saved=0;
    std::string failure;
    static UINT Bytes(DXGI_FORMAT f) {
        switch(f) {
        case DXGI_FORMAT_R8_UINT:return 1;
        case DXGI_FORMAT_R16_UNORM: case DXGI_FORMAT_R16_FLOAT:return 2;
        case DXGI_FORMAT_R11G11B10_FLOAT: case DXGI_FORMAT_R16G16_FLOAT:
        case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_R32_FLOAT:
        case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_D24_UNORM_S8_UINT:
        case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT:return 4;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:return 8;
        case DXGI_FORMAT_R32G32B32A32_FLOAT:return 16;
        default:return 0;
        }
    }
    // Central/lower 1024-square ROI in each eye. No resizing. Full depth is
    // retained to validate visibility even when a correspondence leaves the ROI.
    static D3D11_BOX Crop(UINT w,UINT h,unsigned eye) {
        const UINT cw=(std::min)(w,1024u),ch=(std::min)(h,1024u);
        const UINT x=(w-cw)/2,y=(std::min)(h-ch,UINT(h*0.65)-ch/2);
        return {eye*w+x,y,0,eye*w+x+cw,y+ch,1};
    }
    static D3D11_BOX FinalCrop(UINT w,UINT h,unsigned eye) {
        if(!w || !h || eye>1 || w>16384 || h>16384)throw std::runtime_error("final_crop_domain");
        const UINT cw=(std::min)(w,512u),ch=(std::min)(h,512u);
        const UINT center=h*13/20,x=(w-cw)/2,y=(std::min)(h-ch,center>ch/2?center-ch/2:0u);
        return {eye*w+x,y,0,eye*w+x+cw,y+ch,1};
    }
    D3D11_BOX ObservedFinalCrop(unsigned eye) const {
        auto box=FinalCrop(width_,height_,eye);
        if(centerFinalCrop_) { const auto h=box.bottom-box.top;box.top=(height_-h)/2;box.bottom=box.top+h; }
        return box;
    }
    // Lighting-only capture trades late-stage copies for horizontal coverage.
    // Full eye width, 40%-height band starting at 45%; no stereo crop in X.
    // At 2578 square: full D24 + full RGBA shadow + four material bands =
    // 191,390,720 bytes, leaving >9 MiB for bounded original constants.
    static D3D11_BOX LightingCrop(UINT w,UINT h,unsigned eye) {
        const UINT ch=(std::max)(1u,h*2/5),y=(std::min)(h-ch,h*9/20);
        return {eye*w,y,0,(eye+1)*w,y+ch,1};
    }
    // Same maximum pixel count as the old square ROI, but no X crop that can
    // exclude the other eye's hand. Center the band at 65% of image height.
    // All material, post-dispatch and Submit planes use this SAME domain.
    static D3D11_BOX StageCrop(UINT w,UINT h,unsigned eye) {
        if(!w || !h || eye>1 || w>16384 || h>16384)throw std::runtime_error("stage_crop_domain");
        const UINT ch=(std::min)(h,(1024u*1024u)/w);
        const UINT center=h*13/20,y=(std::min)(h-ch,center>ch/2?center-ch/2:0u);
        return {eye*w,y,0,(eye+1)*w,y+ch,1};
    }
    static uint64_t StagePayloadEstimate(UINT w,UINT h,UINT materialBytes,UINT derivedBytes,UINT mainBytes,UINT motionBytes) {
        const auto box=StageCrop(w,h,0);
        // Full original D24, eight material planes, derived depth; at most two
        // RGBA16F SSS outputs, original deferred main, RGBA16F Submit color,
        // R32 Submit depth, original motion, and all 14 maximum-size CS CBs.
        return uint64_t(w)*2*h*4 + uint64_t(w)*2*(box.bottom-box.top)*
            (materialBytes+derivedBytes+16+mainBytes+8+4+motionBytes) + 14ull*65536;
    }
    D3D11_BOX MaterialCrop(unsigned eye) const {return finalColor_?FinalCrop(width_,height_,eye):lighting_?LightingCrop(width_,height_,eye):
        wideStages_?StageCrop(width_,height_,eye):Crop(width_,height_,eye);}
    bool Armed() const { return !root_.empty() && !stopped_ && saved<2; }
    bool Selected() const { return selected_ && !stopped_; }
    bool WantsFinalTechniqueObservation() const { return Selected() && finalColor_ && context_ && !finalCallSiteAttempted_; }
    void ObserveTechnique(const TechniqueObservation& observation) noexcept {
        if(!WantsFinalTechniqueObservation() || observation.contextIdentity!=reinterpret_cast<uint64_t>(context_))return;
        finalTechnique_=observation;++finalTechniqueIndex_;
        finalTechniquePS_=reinterpret_cast<ID3D11PixelShader*>(observation.boundPixelShader);
    }
    const auto& Directory() const {return root_;}
    void Arm(const std::filesystem::path& p) { root_=p; requestChecked_=true; std::filesystem::create_directories(p); }
    void ArmCandidate(const std::filesystem::path& p,bool stages=false) { Arm(p); candidate_=true;stages_=stages; }
    void ArmLightingCandidate(const std::filesystem::path& p) {ArmCandidate(p);lighting_=true;}
    void ArmStageCandidate(const std::filesystem::path& p) {ArmCandidate(p,true);wideStages_=true;}
    void ArmCoverageCandidate(const std::filesystem::path& p) {ArmStageCandidate(p);coverageRequired_=true;}
    void ArmFinalColorCandidate(const std::filesystem::path& p) {ArmCandidate(p,true);finalColor_=true;coverageRequired_=true;
        if(!finalRasterQuery_)if(const auto module=GetModuleHandleW(L"openvr_api.dll"))
            finalRasterQuery_=reinterpret_cast<afw_native_probe::QueryRasterV1>(GetProcAddress(module,afw_native_probe::RasterExport));}
    void SetFinalRasterQuery(afw_native_probe::QueryRasterV1 query) {finalRasterQuery_=query;}
    void CaptureCoverage(ID3D11DeviceContext* c,uint32_t seq,ID3D11Texture2D* mask,uint64_t draws) noexcept {
        if(!coverageRequired_||!Selected()||coverageSaved_)return;
        try{
            if(!mask||!draws||!material_||seq!=sequence_||c!=context_)throw std::runtime_error("coverage_not_current");
            D3D11_TEXTURE2D_DESC d{};mask->GetDesc(&d);
            if(!Single(d)||d.Width!=width_*2||d.Height!=height_||d.Format!=DXGI_FORMAT_R8_UINT)throw std::runtime_error("coverage_domain");
            PredicateGuard guard(c,!finalColor_);
            for(unsigned eye=0;eye<2;++eye){const auto box=MaterialCrop(eye);Texture(c,mask,"eye"+std::to_string(eye)+"-original-write-coverage",&box);}
            info_<<"original_write_coverage_version=1\ncoverage_sequence="<<seq<<"\ncoverage_draws="<<draws
                <<"\ncoverage_method=original_ps_finite_write_private_mrt0_nan_clear\ncoverage_final_visibility_certified=0\ncoverage_motion_endpoints_certified=0\n";
            coverageSaved_=true;
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("coverage_exception");}
    }
    void CandidateMetadata(const std::string& s) { if(candidate_ && Selected())info_<<s; }
    void Stop(const char* why) noexcept {
        // A later visible-trial shutdown must not label already saved samples
        // as failed captures. Completion and trial completion are independent.
        if(saved==2 && !selected_ && !pending_ && !writer_.valid())return;
        stopped_=true; selected_=false; pending_=false; planes_.clear(); ready_.Reset(); mrt_={}; depth_.Reset(); motion_.Reset();stageMain_.Reset();stageOutput_.Reset();stageShader_.Reset();lightingInput_.Reset();
        finalDestination_.Reset();finalSources_={};finalComputeShader_.Reset();finalIdentities_.clear();finalDrawPending_=finalDispatchPending_=false;
        finalTechniquePS_.Reset();finalTechnique_={};finalTechniqueIndex_=0;
        try { failure=why; if(!root_.empty()) {std::ofstream out(root_/"failure.txt"); out<<why<<'\n';
            if(finalColor_){std::ofstream meta(root_/("sample-"+std::to_string(issued_)+"-failure.txt"));
                const auto text=info_.str();meta.write(text.data(),(std::min)(text.size(),size_t(FinalMetadataBudget-1024)));
                meta<<"final_callsite_attempted="<<finalCallSiteAttempted_<<"\nfinal_callsite_retained="<<finalCallSiteCaptured_<<'\n';
                meta<<"final_unscoped_seen="<<finalUnscopedSeen_<<"\nfinal_unscoped_recorded="<<finalUnscopedRecorded_
                    <<"\nfinal_unscoped_omitted="<<finalUnscopedOmitted_<<"\nbundle_complete=0\nfailure="<<why<<'\n';}} } catch(...) {}
    }
    HRESULT Control(const afw_material::ControlV1& control,Clock::time_point now=Clock::now()) noexcept {
        if(!afw_material::Valid(control)) return E_INVALIDARG;
        try {
            if(!requestChecked_) {
                requestChecked_=true;
                const auto root=std::filesystem::current_path();
                const auto request=root/"AFWMaterialOracle.request";
                if(std::filesystem::exists(request)) {
                    for(const auto& entry:std::filesystem::directory_iterator(root))
                        if(entry.path().extension()==".request" && entry.path()!=request && entry.path().filename().string().starts_with("AFW"))
                            throw std::runtime_error("conflicting_capture_request");
                    root_=root/"AFWCaptures"/("MaterialOracle-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
                    std::filesystem::create_directories(root_); std::filesystem::rename(request,root_/"request-consumed.txt");
                }
            }
            if(!Armed()) return S_FALSE;
            if(haveControl_ && control.sequence==lastControl_) return S_FALSE; // not a persistent override
            haveControl_=true; lastControl_=control.sequence;
            if(selected_) { Stop("incomplete_native_frame"); return S_FALSE; }
            if(!control.eligible) { warming_=false; return S_FALSE; }
            if(!warming_) { start_=now; warming_=true; }
            if(now-start_>std::chrono::seconds(55)) { Stop("timeout"); return S_FALSE; }
            const unsigned delay=finalColor_?(issued_?12:10):candidate_?(issued_?44:36):(issued_?30:20);
            if(issued_>=2 || pending_ || writer_.valid() || now-start_<std::chrono::seconds(delay)) return S_FALSE;
            // Stage follow-up captures both AFW parities, without changing the
            // renderer's real-eye choice or asking the user to time one frame.
            if((stages_ || lighting_) && issued_ && control.sourceEye==firstSourceEye_)return S_FALSE;
            if(!issued_)firstSourceEye_=control.sourceEye;
            sequence_=control.sequence; sourceEye_=control.sourceEye;
            selected_=true; material_=false; submitted_=0; context_=nullptr; identity_=0;
            planes_.clear(); total_=0; mapped_=0; mrt_={}; depth_.Reset(); motion_.Reset(); ++issued_;
            sssStages_=deferredStages_=0;stageMain_.Reset();stageOutput_.Reset();stageShader_.Reset();stageName_.clear();
            lightingDraws_=0;lightingInput_.Reset();coverageSaved_=false;
            finalDrawPending_=finalDrawOmitted_=finalUnscopedTruncated_=finalDispatchPending_=false;
            finalUnscopedSeen_=finalUnscopedRecorded_=finalUnscopedOmitted_=0;finalUnscopedBytes_=0;
            finalGapOpen_=finalGapStarted_=finalGapClosed_=finalGapEvent_=false;
            finalGapSeen_=finalGapRecorded_=finalGapOmitted_=finalGapImages_=finalGapImageOmitted_=0;finalGapBytes_=finalGapBefore_=0;
            finalCallSiteAttempted_=finalCallSiteCaptured_=false;finalTechnique_={};finalTechniqueIndex_=0;finalTechniquePS_.Reset();
            finalEvents_=finalImages_=finalPasses_=finalCurrentPass_=0;finalPass_.clear();finalPrefix_.clear();finalPassStack_.clear();finalPassIds_.clear();
            finalDestination_.Reset();finalSources_={};finalComputeShader_.Reset();finalIdentities_.clear();
            info_.str(""); info_.clear();
            info_<<"material_oracle_version=1\nsequence="<<sequence_<<"\nsource_eye="<<sourceEye_
                 <<"\nnative_eye_bits="<<(candidate_?(1u<<sourceEye_):3u)
                 <<"\nfull_world_color_frames_limit="<<(candidate_?0:2)<<"\nproduction_input=0\n"
                 <<"candidate_player_materials="<<candidate_<<"\n"
                 <<"reference="<<(candidate_?"skipped_world_native_player_candidate_NOT_native_goal":"original_materials_before_sss_and_original_submitted_color")<<"\n"
                 <<"material_color_is_final_shading=0\nmotion_endpoints_certified=0\n";
            if(stages_)info_<<"stage_capture_version=1\npost_outputs_are_original_dispatches=1\n";
            if(wideStages_)info_<<"stage_crop_version=1\nmaterial_crop=full_eye_width_equal_area_lower_band\n"
                <<"submitted_candidate_isolated_player_layer=0\n";
            if(lighting_)info_<<"lighting_capture_version=1\nlighting_input_semantics=PS_t14_candidate_from_installed_source_NOT_reflected_usage\n"
                <<"lighting_input_snapshot_draw=0\nlighting_input_contents_certified_for_later_draws=0\n"
                <<"late_stage_color_captured=0\nmaterial_crop=full_eye_width_lower_band\n";
            if(finalColor_)info_<<"final_color_capture_version=2\nfinal_crop=lower_center_512_square_no_resizing\n"
                <<"final_original_draws_only=1\nfinal_shader_labels_required=0\nfinal_mono_eye_inferred=0\n"
                <<"final_payload_budget="<<FinalPayloadBudget<<"\nfinal_metadata_budget="<<FinalMetadataBudget<<"\n"
                <<"final_unscoped_image_policy=metadata_only_except_post_copy_pre_hdr\n"
                <<"final_unscoped_event_limit="<<FinalUnscopedLimit<<"\nfinal_unscoped_metadata_budget="<<FinalUnscopedMetadataBudget<<"\n"
                <<"final_gap_capture_version=1\nfinal_gap_phase=post_copy_pre_hdr\nfinal_gap_scope_inferred=0\n"
                <<"final_callsite_capture_version=1\nfinal_callsite_event_limit=1\nfinal_callsite_frame_limit=24\n"
                <<"final_technique_semantics=latest_returned_BeginTechnique_NOT_certified_draw_owner\n"
                <<"final_gap_event_limit="<<FinalGapEventLimit<<"\nfinal_gap_metadata_budget="<<FinalGapMetadataBudget
                <<"\nfinal_gap_image_limit="<<FinalGapImageLimit<<"\nfinal_gap_payload_headroom="<<FinalGapPayloadHeadroom<<"\n"
                <<"final_issued_details_scoped_only=0\nfinal_issued_details_policy=named_scope_or_explicit_gap_boundary\n"
                <<"final_gap_issued_details_limit=1\nfinal_gap_issued_metadata_limit="<<FinalGapIssuedMetadataLimit<<'\n'
                <<"final_scene_source_slots=0,1\nfinal_scoped_compute_images=1\nfinal_scoped_shader_constants=PS,VS,CS_bound_ranges\n"
                <<"final_geometry_buffer_limit=65536\nfinal_geometry_slots=VB0,VB1,IB\nfinal_input_layout_decoded=0\n"
                <<"final_original_gpu_events_only=1\nfinal_engine_fake_dispatch_hooked=0\nfinal_provenance_complete=0\n"
                <<"final_constant_geometry_snapshot_phase=outer_before_gpu_call\nfinal_issued_constant_geometry_certified=0\n"
                <<"final_copy_clear_api_events_observed=0\nfinal_current_color_freshness_certified=0\n";
            return S_OK;
        } catch(const std::exception& e) { Stop(e.what()); return E_FAIL; } catch(...) { Stop("control_exception"); return E_FAIL; }
    }
    void Tick(ID3D11DeviceContext* c,uint32_t sequence,uint64_t identity) noexcept {
        if(!Armed() || !c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
        try {
            Poll(c);
            if(Selected() && sequence==sequence_) {
                if((context_ && context_!=c) || (identity_ && identity && identity_!=identity)) throw std::runtime_error("domain_changed");
                context_=c; if(identity) identity_=identity;
            }
        } catch(const std::exception& e) { Stop(e.what()); } catch(...) {Stop("tick_exception");}
    }
    void BeforeDraw(ID3D11DeviceContext* c,const char* kind="unknown",UINT count=0,UINT instances=0,UINT start=0,INT base=0,UINT first=0) noexcept {
        if(Selected() && finalColor_ && (deferredStages_ || finalBoundaryOnly_)) {
            try {
                // The outer public Draw observer can forward through an SKSE
                // inline observer. Both surround the SAME original GPU draw.
                if(finalDrawPending_){if(c!=context_)throw std::runtime_error("final_nested_context");
                    ++finalNested_;ValidateGapDrawBindings(c);if(finalDrawOmitted_ || finalPass_.empty())return;
                    const auto key=finalPrefix_+"-nested"+std::to_string(finalNested_);
                    info_<<key<<"_kind="<<(kind?kind:"unknown")<<'\n'<<key<<"_args="<<count<<','<<instances<<','<<start<<','<<base<<','<<first<<'\n';
                    info_<<FinalEffectiveState(c,key);FinalMetadataBound();return;}
                if(c!=context_ || finalDispatchPending_)throw std::runtime_error("final_draw_context_or_dispatch_pending");
                finalDrawOmitted_=false;
                const bool unscoped=finalPass_.empty(),gap=unscoped&&finalGapOpen_;
                if(unscoped && !(gap?RecordGap():RecordUnscoped())){finalDrawOmitted_=finalDrawPending_=true;finalNested_=finalIssued_=finalIssuedDetails_=0;return;}
                const auto before=size_t(info_.tellp());PrepareFinalDraw(c,kind,count,instances,start,base,first);
                if(unscoped && !gap && !FinishUnscoped(before))finalDrawOmitted_=true;
            }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("final_draw_exception");}
            return;
        }
        if(!Selected() || material_ || c!=context_ || !identity_) return;
        try {
            Ptr<ID3D11DepthStencilView> ds; ID3D11RenderTargetView* raw[8]{}; c->OMGetRenderTargets(8,raw,&ds);
            std::array<Ptr<ID3D11RenderTargetView>,8> rt;
            for(unsigned i=0;i<8;++i) rt[i].Attach(raw[i]);
            Ptr<ID3D11Resource> r; if(ds) ds->GetResource(&r);
            if(reinterpret_cast<uintptr_t>(r.Get())!=identity_) return;
            for(const auto& t:rt) if(!t) return; // observed eight-MRT material domain only
            if(FAILED(r.As(&depth_))) return;
            D3D11_TEXTURE2D_DESC d{}; depth_->GetDesc(&d);
            if(!Single(d) || d.Width%2) throw std::runtime_error("depth_domain");
            width_=d.Width/2; height_=d.Height;
            for(unsigned i=0;i<8;++i) {
                D3D11_RENDER_TARGET_VIEW_DESC view{}; rt[i]->GetDesc(&view);
                if(view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || view.Texture2D.MipSlice) throw std::runtime_error("mrt_view");
                rt[i]->GetResource(&r); Ptr<ID3D11Texture2D> t;
                if(FAILED(r.As(&t))) throw std::runtime_error("mrt_resource");
                t->GetDesc(&d);
                if(!Single(d) || d.Width!=width_*2 || d.Height!=height_ || !Bytes(d.Format)) throw std::runtime_error("mrt_grid");
                if(mrt_[i] && mrt_[i]!=t) throw std::runtime_error("ambiguous_mrt_domain");
                if(!mrt_[i]) info_<<"mrt"<<i<<"_view_format="<<view.Format<<'\n';
                mrt_[i]=t;
            }
        } catch(const std::exception& e) { Stop(e.what()); } catch(...) {Stop("draw_exception");}
    }
    void AfterDraw(ID3D11DeviceContext* c) noexcept {
        if(!Selected() || !finalColor_ || !finalDrawPending_)return;
        try {
            if(c!=context_)throw std::runtime_error("final_after_draw_context");
            if(finalDrawOmitted_){finalDrawPending_=finalDrawOmitted_=false;return;}
            ValidateGapDrawBindings(c);
            if(finalDestination_)FinalImages(c,finalDestination_.Get(),finalPrefix_+"-destination-after");
            info_<<finalPrefix_<<"_original_draw_returned=1\n"<<finalPrefix_<<"_nested_observer="<<finalNested_<<'\n'
                 <<finalPrefix_<<"_issued_observations="<<finalIssued_<<'\n'
                 <<finalPrefix_<<"_issued_details="<<finalIssuedDetails_<<'\n'
                 <<finalPrefix_<<"_issued_details_omitted="<<(finalIssued_-finalIssuedDetails_)<<'\n';FinalMetadataBound();
            FinishGap();
            finalDestination_.Reset();finalSources_={};finalDrawPending_=false;
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("final_after_draw_exception");}
    }
    // Call immediately before the original draw, AFTER the existing AFW
    // instance-count/raster decision. Metadata only, never an extra draw/copy.
    void FinalIssuedDraw(ID3D11DeviceContext* c,UINT count,UINT instances,UINT start,INT base,UINT first,
        const char* kind="DrawIndexedInstanced",const char* boundary=nullptr) noexcept {
        if(!Selected() || !finalColor_ || !deferredStages_)return;
        try {
            if(c!=context_ || !finalDrawPending_)throw std::runtime_error("final_issued_draw_order");
            ++finalIssued_;ValidateGapDrawBindings(c);if(finalDrawOmitted_)return;
            const bool gap=finalPass_.empty() && finalGapEvent_;
            // Ordinary unscoped world draws still provide only a count. An
            // explicit lease boundary is observational data, not a fabricated
            // native Render scope or permission to alter original GPU state.
            if(finalPass_.empty() && (!gap || !boundary))return;
            if(!boundary)boundary="NamedRenderScope";
            if((std::strcmp(boundary,"BeginTechniqueLease") && std::strcmp(boundary,"NamedRenderScope")) ||
               (finalPass_.empty() && !std::strcmp(boundary,"NamedRenderScope")))
                throw std::runtime_error("final_issued_draw_boundary");
            if(gap && finalGapIssuedAttempted_)return; // one bounded attempt, even if metadata is omitted
            if(gap)finalGapIssuedAttempted_=true;
            const auto key=finalPrefix_+"-issued"+std::to_string(finalIssued_);
            if(!kind || (std::strcmp(kind,"DrawIndexed") && std::strcmp(kind,"DrawIndexedInstanced")))
                throw std::runtime_error("final_issued_draw_kind");
            std::ostringstream record;
            record<<key<<"_kind="<<kind<<'\n'<<key<<"_args="<<count<<','<<instances<<','<<start<<','<<base<<','<<first<<'\n'
                  <<key<<"_boundary="<<boundary<<'\n'<<FinalEffectiveState(c,key);
            const auto text=record.str();
            if(gap){const size_t used=size_t(info_.tellp())-finalGapBefore_;
                if(text.size()>FinalGapIssuedMetadataLimit ||
                   used+text.size()+FinalGapReturnReserve>FinalGapMetadataBudget-finalGapBytes_)return;}
            info_<<text;++finalIssuedDetails_;FinalMetadataBound();
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("final_issued_draw_exception");}
    }
    void BeforeFinalPass(ID3D11DeviceContext* c,const char* label) noexcept {
        if(!Selected() || !finalColor_)return;
        try {
            if(c!=context_ || !label || !*label || finalDrawPending_ || finalDispatchPending_ || finalPassStack_.size()>=8)throw std::runtime_error("final_pass_order");
            finalPassStack_.push_back(finalPass_);finalPassIds_.push_back(finalCurrentPass_);finalCurrentPass_=++finalPasses_;
            finalPass_=label;if(finalPass_.size()>256)throw std::runtime_error("final_pass_label_budget");
            if(finalGapOpen_ && HdrGapBoundary(finalPass_)) {
                finalGapOpen_=false;finalGapClosed_=true;info_<<"final_gap_end="<<finalPass_<<'\n';
            }
            info_<<"final_pass"<<finalCurrentPass_<<"_begin="<<finalPass_<<'\n';FinalMetadataBound();
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("final_pass_exception");}
    }
    void AfterFinalPass(ID3D11DeviceContext* c,const char* label) noexcept {
        if(!Selected() || !finalColor_)return;
        try {
            if(c!=context_ || !label || finalPass_!=label || finalDrawPending_ || finalDispatchPending_ || finalPassStack_.empty())throw std::runtime_error("final_pass_end_order");
            info_<<"final_pass"<<finalCurrentPass_<<"_end="<<finalPass_<<'\n';
            if(deferredStages_ && !finalGapStarted_ && CopyGapBoundary(finalPass_)) {
                finalGapOpen_=finalGapStarted_=true;info_<<"final_gap_begin_after="<<finalPass_<<'\n';
            }
            finalPass_=finalPassStack_.back();finalPassStack_.pop_back();
            finalCurrentPass_=finalPassIds_.back();finalPassIds_.pop_back();FinalMetadataBound();
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("final_pass_end_exception");}
    }
    // Invoked INSIDE the accepted OC original-draw callback, before that exact
    // player draw. Not setup-time PS state or an attempted/rejected replay.
    // First draw's t14 is copied full-size. Later draws record bindings and
    // constants, but same resource identity does NOT certify unchanged texels.
    void BeforePlayerMaterial(ID3D11DeviceContext* c,UINT count,UINT instances,UINT start,INT base,UINT first) noexcept {
        if(!Selected() || !lighting_)return;
        try {
            if(c!=context_ || material_ || !mrt_[0] || instances!=2 || first || !count || lightingDraws_>=8)
                throw std::runtime_error("lighting_draw_domain");
            Ptr<ID3D11Predicate> pred;BOOL pv{};c->GetPredication(&pred,&pv);
            if(pred)throw std::runtime_error("lighting_predicated_draw");
            Ptr<ID3D11PixelShader> ps;UINT classes=0;c->PSGetShader(&ps,nullptr,&classes);
            if(!ps || classes)throw std::runtime_error("lighting_shader_domain");
            const auto prefix="draw"+std::to_string(lightingDraws_);
            info_<<prefix<<"_args="<<count<<','<<instances<<','<<start<<','<<base<<','<<first<<'\n'
                 <<prefix<<"_ps="<<reinterpret_cast<uintptr_t>(ps.Get())<<'\n';
            char label[1024]{};UINT length=sizeof(label);
            const GUID nameId{0x429b8c22,0x9188,0x4b0c,{0x87,0x42,0xac,0xb0,0xbf,0x85,0xc2,0x00}};
            info_<<prefix<<"_ps_label=";
            if(SUCCEEDED(ps->GetPrivateData(nameId,&length,label)))
                for(UINT i=0;i<(std::min)(length,UINT(sizeof(label)));++i)if(static_cast<unsigned char>(label[i])>=32)info_<<label[i];
            info_<<'\n';
            ID3D11ShaderResourceView* raw[128]{};c->PSGetShaderResources(0,128,raw);
            std::array<Ptr<ID3D11ShaderResourceView>,128> srvs;
            for(unsigned i=0;i<128;++i)srvs[i].Attach(raw[i]);
            for(unsigned i=0;i<128;++i)if(srvs[i]) {
                Ptr<ID3D11Resource> r;srvs[i]->GetResource(&r);D3D11_SHADER_RESOURCE_VIEW_DESC v{};srvs[i]->GetDesc(&v);
                info_<<prefix<<"_t"<<i<<"_binding="<<reinterpret_cast<uintptr_t>(r.Get())<<','<<v.ViewDimension<<','<<v.Format;
                Ptr<ID3D11Texture2D> t;D3D11_TEXTURE2D_DESC td{};if(SUCCEEDED(r.As(&t))) {t->GetDesc(&td);info_<<','<<td.Width<<','<<td.Height<<','<<td.Format;}
                info_<<'\n';
                if(i!=14)continue;
                if(!t || !Single(td) || td.Width!=width_*2 || td.Height!=height_ || td.Format!=DXGI_FORMAT_R8G8B8A8_UNORM ||
                   v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || v.Texture2D.MostDetailedMip || v.Texture2D.MipLevels!=1 || v.Format!=td.Format)
                    throw std::runtime_error("lighting_t14_domain");
                if(!lightingDraws_) {
                    const auto crop=MaterialCrop(0);
                    uint64_t required=uint64_t(width_)*2*height_*8 + 126ull*65536;
                    for(unsigned slot:{0u,2u,3u,6u}) {D3D11_TEXTURE2D_DESC md{};mrt_[slot]->GetDesc(&md);
                        required+=uint64_t(width_)*2*(crop.bottom-crop.top)*Bytes(md.Format);}
                    if(required>PayloadBudget)throw std::runtime_error("lighting_payload_preflight");
                    lightingInput_=t;Texture(c,t.Get(),"lighting-first-t14");
                }
                else if(t!=lightingInput_)throw std::runtime_error("lighting_t14_resource_changed");
            }
            if(!srvs[14] || !lightingInput_)throw std::runtime_error("lighting_t14_missing");
            Ptr<ID3D11SamplerState> sampler;c->PSGetSamplers(14,1,&sampler);
            if(!sampler)throw std::runtime_error("lighting_sampler_missing");
            D3D11_SAMPLER_DESC sd{};sampler->GetDesc(&sd);
            info_<<prefix<<"_s14="<<sd.Filter<<','<<sd.AddressU<<','<<sd.AddressV<<','<<sd.AddressW<<','
                 <<sd.MipLODBias<<','<<sd.MaxAnisotropy<<','<<sd.ComparisonFunc<<','<<sd.MinLOD<<','<<sd.MaxLOD;
            for(float value:sd.BorderColor)info_<<','<<value;info_<<'\n';
            // All PS slots, original D3D11.1 ranges and bytes. No guessed
            // permutation, light strength or screen-space transform.
            Constants(c,true,prefix+"-ps");++lightingDraws_;
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("lighting_draw_exception");}
    }
    void BeforeDispatch(ID3D11DeviceContext* c,UINT x=0,UINT y=0,UINT z=0) noexcept {
        if(!Selected() || c!=context_ || (!finalBoundaryOnly_ && ((material_ && !stages_) || (!material_ && !depth_)))) return;
        try {
            Ptr<ID3D11ComputeShader> cs; c->CSGetShader(&cs,nullptr,nullptr);
            if(finalColor_ && (deferredStages_ || finalBoundaryOnly_)) {
                if(finalDrawPending_ || finalDispatchPending_)throw std::runtime_error("final_dispatch_inside_gpu_event");
                const bool unscoped=finalPass_.empty(),gap=unscoped&&finalGapOpen_;
                if(unscoped && !(gap?RecordGap():RecordUnscoped()))return;
                const auto before=size_t(info_.tellp());
                PrepareFinalDispatch(c,cs.Get(),x,y,z);
                if(unscoped && !gap && !FinishUnscoped(before))finalDispatchPending_=false;return;
            }
            const GUID nameId{0x429b8c22,0x9188,0x4b0c,{0x87,0x42,0xac,0xb0,0xbf,0x85,0xc2,0x00}};
            char name[512]{}; UINT size=sizeof(name);
            if(!cs || FAILED(cs->GetPrivateData(nameId,&size,name))) return;
            const std::string label(name,name+(std::min)(size,UINT(sizeof(name))));
            if(material_) {if(stages_)PrepareStage(c,label,x,y,z);return;}
            if(label.find("SubsurfaceScattering\\SeparableSSSCS.hlsl")==std::string::npos &&
               label.find("SubsurfaceScattering/SeparableSSSCS.hlsl")==std::string::npos) return;
            info_<<"boundary_label=";
            for(const char ch:label) if(static_cast<unsigned char>(ch)>=32) info_<<ch;
            info_<<"\nshader_semantics_source=observed_bindings_plus_installed_source_not_bytecode_reflection\n";
            Ptr<ID3D11Predicate> pred; BOOL predValue{}; c->GetPredication(&pred,&predValue);
            if(pred) throw std::runtime_error("predicated_material_boundary");
            if(lighting_ && !lightingDraws_)throw std::runtime_error("lighting_no_executed_draws");
            ID3D11ShaderResourceView* raw[5]{}; c->CSGetShaderResources(0,5,raw);
            std::array<Ptr<ID3D11ShaderResourceView>,5> srvs;
            std::array<Ptr<ID3D11Resource>,5> resources;
            for(unsigned i=0;i<5;++i) {
                srvs[i].Attach(raw[i]); if(!srvs[i]) throw std::runtime_error("sss_inputs");
                D3D11_SHADER_RESOURCE_VIEW_DESC v{}; srvs[i]->GetDesc(&v);
                if(v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || v.Texture2D.MostDetailedMip || v.Texture2D.MipLevels!=1)
                    throw std::runtime_error("sss_view");
                srvs[i]->GetResource(&resources[i]);
            }
            if(resources[0].Get()!=mrt_[0].Get() || resources[2].Get()!=mrt_[6].Get() ||
                resources[3].Get()!=mrt_[3].Get() || resources[4].Get()!=mrt_[2].Get()) throw std::runtime_error("sss_mapping");
            Ptr<ID3D11Texture2D> derived; if(FAILED(resources[1].As(&derived))) throw std::runtime_error("sss_depth");
            D3D11_TEXTURE2D_DESC d{}; derived->GetDesc(&d);
            if(d.Width!=width_*2 || d.Height!=height_) throw std::runtime_error("sss_depth_grid");
            if(wideStages_) {
                UINT materialBytes=0,mainBytes=0,motionBytes=0;
                for(unsigned slot=0;slot<8;++slot){D3D11_TEXTURE2D_DESC md{};mrt_[slot]->GetDesc(&md);
                    materialBytes+=Bytes(md.Format);if(slot==0)mainBytes=Bytes(md.Format);if(slot==1)motionBytes=Bytes(md.Format);}
                const auto box=StageCrop(width_,height_,0);
                const auto estimate=StagePayloadEstimate(width_,height_,materialBytes,Bytes(d.Format),mainBytes,motionBytes)+
                    (coverageRequired_?uint64_t(width_)*2*(box.bottom-box.top):0);
                info_<<"stage_payload_preflight_bytes="<<estimate<<'\n';
                if(estimate>PayloadBudget)throw std::runtime_error("stage_payload_preflight");
            }
            info_<<"main_depth_identity="<<identity_<<"\neye_dimensions="<<width_<<','<<height_<<'\n';
            PredicateGuard guard(c,!finalColor_);
            if(!finalColor_) {
                Texture(c,depth_.Get(),"main-depth");
                for(unsigned eye=0;eye<2;++eye) {
                    const auto box=MaterialCrop(eye);
                    for(unsigned slot=0;slot<8;++slot)if(!lighting_ || slot==0 || slot==2 || slot==3 || slot==6)
                        Texture(c,mrt_[slot].Get(),"eye"+std::to_string(eye)+"-mrt"+std::to_string(slot),&box);
                    if(!lighting_)Texture(c,derived.Get(),"eye"+std::to_string(eye)+"-sss-depth",&box);
                }
                Constants(c);
            }
            material_=true; motion_=mrt_[1];
            if(stages_){stageMain_=mrt_[0];PrepareStage(c,label,x,y,z);}
            mrt_={}; depth_.Reset();
        } catch(const std::exception& e) {Stop(e.what());} catch(...) {Stop("dispatch_exception");}
    }
    void AfterDispatch(ID3D11DeviceContext* c) noexcept {
        if(Selected() && finalColor_ && finalDispatchPending_){
            try {
                if(c!=context_)throw std::runtime_error("final_after_dispatch_context");
                if(finalDestination_){
                    Ptr<ID3D11ComputeShader> cs;c->CSGetShader(&cs,nullptr,nullptr);
                    Ptr<ID3D11UnorderedAccessView> u;c->CSGetUnorderedAccessViews(0,1,&u);Ptr<ID3D11Resource> r;if(u)u->GetResource(&r);
                    if(cs!=finalComputeShader_ || r.Get()!=finalDestination_.Get())throw std::runtime_error("final_dispatch_output_changed");
                    for(unsigned slot=0;slot<2;++slot)if(finalSources_[slot]){
                        Ptr<ID3D11ShaderResourceView> s;c->CSGetShaderResources(slot,1,&s);r.Reset();if(s)s->GetResource(&r);
                        if(r.Get()!=finalSources_[slot].Get())throw std::runtime_error("final_dispatch_source_changed");}
                    FinalImages(c,finalDestination_.Get(),finalPrefix_+"-destination-after");}
                info_<<finalPrefix_<<"_original_dispatch_returned=1\n";FinalMetadataBound();
                FinishGap();
                finalDestination_.Reset();finalSources_={};finalComputeShader_.Reset();finalDispatchPending_=false;
            }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("final_after_dispatch_exception");}
            return;
        }
        if(!Selected() || !stages_ || !stageOutput_ || c!=context_)return;
        try {
            Ptr<ID3D11ComputeShader> cs;c->CSGetShader(&cs,nullptr,nullptr);
            Ptr<ID3D11UnorderedAccessView> uav;c->CSGetUnorderedAccessViews(0,1,&uav);
            Ptr<ID3D11Resource> resource;if(uav)uav->GetResource(&resource);
            if(cs!=stageShader_ || resource.Get()!=stageOutput_.Get())throw std::runtime_error("stage_changed_during_dispatch");
            PredicateGuard guard(c,!finalColor_);
            for(unsigned eye=0;eye<2;++eye){const auto box=MaterialCrop(eye);
                Texture(c,stageOutput_.Get(),"eye"+std::to_string(eye)+"-"+stageName_,&box);}
            if(stageName_=="post-deferred")++deferredStages_;else ++sssStages_;
            stageOutput_.Reset();stageShader_.Reset();stageName_.clear();
        }catch(const std::exception& e){Stop(e.what());}catch(...){Stop("after_dispatch_exception");}
    }
    HRESULT Submit(ID3D11DeviceContext* c,const afw_capture::NativeFrameV1& frame) noexcept {
        if(!Selected()) return S_FALSE;
        try {
            if(finalColor_ && (finalDrawPending_ || finalDispatchPending_ || !finalPassStack_.empty() || !finalPass_.empty() || !finalImages_ || !finalPasses_))
                throw std::runtime_error("final_chain_incomplete_at_submit");
            if(coverageRequired_&&!coverageSaved_)throw std::runtime_error("coverage_missing_at_submit");
            if(stages_ && (!sssStages_ || deferredStages_!=1 || stageOutput_))throw std::runtime_error("stage_outputs_incomplete");
            if(!material_ || c!=context_ || frame.byteSize!=sizeof(frame) || frame.version!=1 || frame.eye>1 ||
                frame.sequence!=sequence_ || frame.mainDepthIdentity!=identity_ || !frame.color || !frame.depth || !motion_ ||
                (submitted_&(1u<<frame.eye))) throw std::runtime_error("submit_domain");
            const auto& rect=frame.colorRect;
            if(rect.right-rect.left!=width_ || rect.bottom-rect.top!=height_ || rect.front || rect.back!=1)
                throw std::runtime_error("submit_grid");
            auto box=MaterialCrop(0);
            if(frame.flags&afw_capture::ColorFlipV) {
                const auto top=box.top; box.top=height_-box.bottom; box.bottom=height_-top;
            }
            box.left+=rect.left; box.right+=rect.left; box.top+=rect.top; box.bottom+=rect.top;
            PredicateGuard guard(c,!finalColor_);
            if(!lighting_)Texture(c,frame.color,"eye"+std::to_string(frame.eye)+"-submitted",&box);
            const auto depthBox=MaterialCrop(frame.eye);
            D3D11_TEXTURE2D_DESC depthDesc{}; frame.depth->GetDesc(&depthDesc);
            const auto& dr=frame.depthRect;
            if(depthDesc.Format!=DXGI_FORMAT_R32_FLOAT || depthDesc.Width!=2*width_ || depthDesc.Height!=height_ ||
                dr.left!=frame.eye*width_ || dr.right!=(frame.eye+1)*width_ || dr.top || dr.bottom!=height_ || dr.front || dr.back!=1)
                throw std::runtime_error("submit_depth_grid");
            if(!lighting_) {
                Texture(c,frame.depth,"eye"+std::to_string(frame.eye)+"-submitted-depth",&depthBox);
                if(!finalColor_)Texture(c,motion_.Get(),"eye"+std::to_string(frame.eye)+"-submitted-motion",&depthBox);
            }
            info_<<"eye"<<frame.eye<<"_submit_flags="<<frame.flags<<"\neye"<<frame.eye<<"_color_space="<<frame.colorSpace
                 <<"\neye"<<frame.eye<<"_jitter="<<frame.jitterX<<','<<frame.jitterY<<'\n';
            if(frame.flags&afw_capture::ViewProjectionValid) {
                info_<<"eye"<<frame.eye<<"_submit_view_projection=";info_.precision(9);
                for(unsigned i=0;i<16;++i)info_<<(i?",":"")<<frame.viewProjection[i];info_<<'\n';
            }
            submitted_|=1u<<frame.eye;
            if(submitted_==3) {
                if(finalColor_){info_<<"final_events="<<finalEvents_<<"\nfinal_image_draws="<<finalImages_<<"\nfinal_image_gpu_events="<<finalImages_<<"\nfinal_passes="<<finalPasses_<<'\n';
                    info_<<"final_unscoped_seen="<<finalUnscopedSeen_<<"\nfinal_unscoped_recorded="<<finalUnscopedRecorded_
                         <<"\nfinal_unscoped_omitted="<<finalUnscopedOmitted_<<"\nfinal_unscoped_metadata_bytes="<<finalUnscopedBytes_<<'\n';
                    info_<<"final_callsite_attempted="<<finalCallSiteAttempted_<<"\nfinal_callsite_retained="<<finalCallSiteCaptured_
                         <<"\nfinal_callsite_omitted="<<(finalCallSiteAttempted_ && !finalCallSiteCaptured_)<<'\n';
                    info_<<"final_gap_started="<<finalGapStarted_<<"\nfinal_gap_closed_at_hdr="<<finalGapClosed_
                         <<"\nfinal_gap_seen="<<finalGapSeen_<<"\nfinal_gap_recorded="<<finalGapRecorded_<<"\nfinal_gap_omitted="<<finalGapOmitted_
                         <<"\nfinal_gap_image_events="<<finalGapImages_<<"\nfinal_gap_image_omitted="<<finalGapImageOmitted_
                         <<"\nfinal_gap_metadata_bytes="<<finalGapBytes_<<'\n';
                    if(finalGapOpen_){info_<<"final_gap_end=Submit_without_HDR\n";finalGapOpen_=false;}
                    FinalMetadataBound();finalIdentities_.clear();}
                if(stages_)info_<<"post_sss_passes="<<sssStages_<<"\npost_deferred_passes="<<deferredStages_<<'\n';
                if(lighting_)info_<<"lighting_draws="<<lightingDraws_<<'\n';
                Ptr<ID3D11Device> dev; c->GetDevice(&dev); D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
                if(FAILED(dev->CreateQuery(&q,&ready_))) throw std::runtime_error("query_allocation");
                c->End(ready_.Get()); selected_=false; pending_=true; motion_.Reset();stageMain_.Reset();lightingInput_.Reset();
            }
            return S_OK;
        } catch(const std::exception& e) {Stop(e.what());return E_FAIL;} catch(...) {Stop("submit_exception");return E_FAIL;}
    }
};
inline MaterialOracle materialOracle;
}
