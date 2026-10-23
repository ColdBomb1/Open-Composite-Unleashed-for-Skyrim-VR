#pragma once
#include "AFWCompactSceneInputs.h"
#include "AFWQueryDrawEffects.h"
#include "AFWCompactHDR.h"
#include "AFWCompactPostContracts.h"
#include "AFWZeroTexture.h"
#include "AFWScreenAtlasCache.h"

namespace afw_compact_trial {
// Original screen-space shader math over independently owned images.
// Diagnostic and producer instances never share outputs. Odd-width outputs
// retain a separate center column for each eye.
class NativeScreenPass {
public:
    struct OwnedImage {
        std::array<Ptr<ID3D11Texture2D>,2> eyes;
        uint64_t revision=0;
        afw_compact_work::Eyes activeEyes;
    };
private:
    struct Input {
        Ptr<ID3D11Texture2D> source;
        std::array<Ptr<ID3D11Texture2D>,2> atlas;
        std::array<Ptr<ID3D11Texture2D>,2> eyes;
        uint64_t revision=0;
    };
    struct Output {
        Ptr<ID3D11Texture2D> native;
        std::array<Ptr<ID3D11Texture2D>,2> image,candidate;
        std::array<Ptr<ID3D11RenderTargetView>,2> view;
        std::array<Ptr<ID3D11UnorderedAccessView>,2> unordered;
        UINT slot=0;
    };
    struct Stage {std::vector<Output> outputs;UINT draws=0,exports=0,dispatches=0,referenceDispatches=0;bool captured=false;std::map<std::string,UINT> programs;};
    std::map<std::string,Stage> stages_;
    std::map<ID3D11Texture2D*,Input> inputs_;
    // Baseline packing also caches each source revision within a stage. Count
    // an avoided pack once per such revision, not once per binding/draw lookup.
    std::map<ID3D11Texture2D*,Input> accountedInputs_;
    struct DepthInputBridge {Ptr<ID3D11Texture2D> source,image;};
    std::map<ID3D11Texture2D*,DepthInputBridge> depthInputBridges_;
    Ptr<ID3D11Texture2D> depth_,terminalDepth_,terminalDepthPack_;
    UINT ownedStencilCopies_=0;uint64_t ownedStencilCopyBytes_=0;
    std::array<Ptr<ID3D11Texture2D>,2> depthSources_;
    uint64_t depthRevision_=0;
    std::string current_,failure_;
    const bool diagnostic_;
    bool readbacks_=true;
    bool referenceEnabled_=true;
    ScreenAtlasCache* atlasCache_=nullptr;
    uint64_t reusedInputs_=0,avoidedPackBytes_=0;
    afw_compact_work::Eyes eyes_;
    UINT copies_=0,depthCopies_=0,depthInputCopies_=0;
    uint64_t depthInputCopyBytes_=0;
    uint64_t copiedBytes_=0,readbackBytes_=0,allocatedBytes_=0;
    static constexpr uint64_t MemoryLimit=1536ull*1024*1024,ReadbackLimit=1024ull*1024*1024;
    uint64_t readbackLimit_=ReadbackLimit;
    afw_compact_resources::ZeroTexture zeroTextures_;
    bool Fail(const char* why){if(failure_.empty())failure_=why;return false;}
    static UINT PixelBytes(DXGI_FORMAT f){return f==DXGI_FORMAT_R24G8_TYPELESS||f==DXGI_FORMAT_R32_TYPELESS?4:afw_native_mirror::ImageComparison::Bytes(f);}
    static uint64_t Cost(ID3D11Texture2D* t){D3D11_TEXTURE2D_DESC d{};if(t)t->GetDesc(&d);return uint64_t(d.Width)*d.Height*PixelBytes(d.Format);}
    bool Allocate(ID3D11DeviceContext* c,ID3D11Texture2D* source,UINT bind,Ptr<ID3D11Texture2D>& target,bool fullyOverwritten=false){
        D3D11_TEXTURE2D_DESC d{};if(!source)return Fail("missing_allocation_source");source->GetDesc(&d);
        const auto bytes=Cost(source);
        if(!bytes||d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1||d.SampleDesc.Quality||allocatedBytes_+bytes>MemoryLimit)
            return Fail("allocation_contract_or_budget");
        d.BindFlags=bind;d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=d.MiscFlags=0;
        if(FAILED(zeroTextures_.Create(c,d,eyes_.Size()==1,target,fullyOverwritten,MemoryLimit-allocatedBytes_-bytes)))return Fail("allocation_failed");
        allocatedBytes_+=bytes;return true;
    }
    bool Pack(ID3D11DeviceContext* c,ID3D11Texture2D* destination,const OwnedImage& image,UINT preferred=1){
        D3D11_TEXTURE2D_DESC d{};if(!destination||image.activeEyes.Mask()!=eyes_.Mask())return Fail("missing_pack_destination");destination->GetDesc(&d);
        for(auto eye:eyes_){D3D11_TEXTURE2D_DESC s{};if(!image.eyes[eye])return Fail("missing_owned_eye");image.eyes[eye]->GetDesc(&s);
            if(s.Width!=(d.Width+1)/2||s.Height!=d.Height||s.Format!=d.Format||s.MipLevels!=1||s.ArraySize!=1||s.SampleDesc.Count!=1)
                return Fail("owned_extent");}
        // Reduced odd-width images overlap by one column in the existing
        // crop contract. Preserve the selected eye's texels in that column;
        // use distinct audit atlases for the two eye-scissored reference draws.
        for(UINT i=0;i<2;++i){const UINT eye=i?preferred:1-preferred;if(!eyes_.Contains(eye))continue;
            ID3D11Texture2D* source=image.eyes[eye].Get();D3D11_TEXTURE2D_DESC sd{};source->GetDesc(&sd);
            if(sd.BindFlags&D3D11_BIND_DEPTH_STENCIL){
                // D3D11 forbids a depth-bound half image being copied directly
                // into a differently sized atlas. Copy the whole owned depth
                // resource into a same-size unbound bridge first, preserving
                // both depth and stencil bits. Never read a native image here.
                auto& bridge=depthInputBridges_[source];
                if(!bridge.image){bridge.source=source;if(!Allocate(c,source,0,bridge.image,true))return false;}
                c->CopyResource(bridge.image.Get(),source);++depthInputCopies_;depthInputCopyBytes_+=Cost(source);
                source=bridge.image.Get();
            }
            c->CopySubresourceRegion(destination,0,eye*(d.Width/2),0,0,source,0,nullptr);++copies_;copiedBytes_+=Cost(source);}
        return true;
    }
    void SwitchStage(const std::string& name){
        if(current_==name)return;
        for(auto& [_,v]:inputs_){allocatedBytes_-=Cost(v.atlas[0].Get());if(v.atlas[1]!=v.atlas[0])allocatedBytes_-=Cost(v.atlas[1].Get());}
        inputs_.clear();accountedInputs_.clear();for(auto& [_,b]:depthInputBridges_)allocatedBytes_-=Cost(b.image.Get());depthInputBridges_.clear();current_=name;
    }
    template<class Resolver>
    bool PrepareInput(ID3D11DeviceContext* c,ID3D11ShaderResourceView* original,Resolver resolve,
        std::array<Ptr<ID3D11ShaderResourceView>,2>& mapped,UINT width,UINT height,bool requireOwned=false){
        auto source=Texture(original);if(!source)return Fail("missing_screen_input");
        auto owned=resolve(source.Get());D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);
        if(!owned.eyes[0]&&!owned.eyes[1]){
            if(requireOwned||(desc.Width==width&&desc.Height==height)||(desc.Width==width/2&&desc.Height==height/2))return Fail("unowned_screen_input");
            mapped={original,original};return true;
        }
        if(owned.activeEyes.Mask()!=eyes_.Mask())return Fail("owned_input_eye_mask");
        if(!diagnostic_&&atlasCache_){
            const auto existing=atlasCache_->Find(source.Get(),owned.eyes,owned.revision,eyes_.Mask());
            if(existing[eyes_.First()]){
                Ptr<ID3D11Device> device;c->GetDevice(&device);D3D11_SHADER_RESOURCE_VIEW_DESC vd{};original->GetDesc(&vd);
                for(auto eye:eyes_){D3D11_TEXTURE2D_DESC actual{};existing[eye]->GetDesc(&actual);
                    if(actual.Width!=desc.Width||actual.Height!=desc.Height||actual.Format!=desc.Format||
                        FAILED(device->CreateShaderResourceView(existing[eye].Get(),&vd,&mapped[eye])))return Fail("reused_input_view");
                }
                auto& accounted=accountedInputs_[source.Get()];
                if(!owned.revision||accounted.revision!=owned.revision||accounted.eyes!=owned.eyes){
                    const UINT packCount=(desc.Width&1)?eyes_.Size():1;
                    for(auto eye:eyes_)avoidedPackBytes_+=packCount*Cost(owned.eyes[eye].Get());
                }
                accounted.source=source;accounted.revision=owned.revision;accounted.eyes=owned.eyes;
                ++reusedInputs_;return true;
            }
        }
        auto& cached=inputs_[source.Get()];
        const auto first=eyes_.First();
        if(!cached.atlas[first]){
            cached.source=source;
            if(desc.Width&1){for(auto eye:eyes_)if(!Allocate(c,source.Get(),D3D11_BIND_SHADER_RESOURCE,cached.atlas[eye]))return false;}
            else {if(!Allocate(c,source.Get(),D3D11_BIND_SHADER_RESOURCE,cached.atlas[first]))return false;
                for(auto eye:eyes_)cached.atlas[eye]=cached.atlas[first];}
        }
        if(!owned.revision||cached.revision!=owned.revision||cached.eyes!=owned.eyes){
            for(auto eye:eyes_){if(eye!=first&&cached.atlas[eye]==cached.atlas[first])continue;
                if(!Pack(c,cached.atlas[eye].Get(),owned,eye))return false;}
            cached.revision=owned.revision;cached.eyes=owned.eyes;
            auto& accounted=accountedInputs_[source.Get()];
            accounted.source=source;accounted.revision=owned.revision;accounted.eyes=owned.eyes;
        }
        Ptr<ID3D11Device> device;c->GetDevice(&device);D3D11_SHADER_RESOURCE_VIEW_DESC vd{};original->GetDesc(&vd);
        for(auto eye:eyes_)if(FAILED(device->CreateShaderResourceView(cached.atlas[eye].Get(),&vd,&mapped[eye])))return Fail("input_view");
        return true;
    }
    template<class Resolver>
    bool PrepareOutput(ID3D11DeviceContext* c,ID3D11Texture2D* source,Output& out,UINT slot,bool seed,bool compute,Resolver resolve){
        out.native=source;out.slot=slot;D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);
        const bool shared=(desc.Width&1)==0;
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        for(auto eye:eyes_){
            if(shared&&eye!=eyes_.First())continue;
            if(!Allocate(c,source,(compute?D3D11_BIND_UNORDERED_ACCESS:D3D11_BIND_RENDER_TARGET)|D3D11_BIND_SHADER_RESOURCE,out.image[eye],!seed)||
                (diagnostic_&&!Allocate(c,source,0,out.candidate[eye])))return false;
            if(compute){if(FAILED(device->CreateUnorderedAccessView(out.image[eye].Get(),nullptr,&out.unordered[eye])))return Fail("output_uav");}
            else if(FAILED(device->CreateRenderTargetView(out.image[eye].Get(),nullptr,&out.view[eye])))return Fail("output_view");
            if(seed){if(!Pack(c,out.image[eye].Get(),resolve(source),eye))return Fail("output_seed");}
            else {const float zero[4]{};if(compute)c->ClearUnorderedAccessViewFloat(out.unordered[eye].Get(),zero);else c->ClearRenderTargetView(out.view[eye].Get(),zero);}
        }
        if(shared)for(auto eye:eyes_){const auto first=eyes_.First();out.image[eye]=out.image[first];out.candidate[eye]=out.candidate[first];out.view[eye]=out.view[first];out.unordered[eye]=out.unordered[first];}
        return true;
    }
    struct Restore {
        ID3D11DeviceContext* c;std::array<Ptr<ID3D11RenderTargetView>,8> rt;Ptr<ID3D11DepthStencilView> depth;
        Ptr<ID3D11RasterizerState> raster;std::array<D3D11_RECT,16> scissors{};UINT scissorCount=16;
        std::vector<std::pair<UINT,Ptr<ID3D11ShaderResourceView>>> inputs;
        explicit Restore(ID3D11DeviceContext* value):c(value){std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),&depth);for(UINT i=0;i<8;++i)rt[i].Attach(raw[i]);
            c->RSGetState(&raster);c->RSGetScissorRects(&scissorCount,scissors.data());}
        ~Restore(){c->OMSetRenderTargets(0,nullptr,nullptr);for(auto& [slot,view]:inputs)c->PSSetShaderResources(slot,1,view.GetAddressOf());
            std::array<ID3D11RenderTargetView*,8> raw{};for(UINT i=0;i<8;++i)raw[i]=rt[i].Get();c->OMSetRenderTargets(8,raw.data(),depth.Get());
            c->RSSetState(raster.Get());c->RSSetScissorRects(scissorCount,scissors.data());}
    };
public:
    static bool Terminal(std::string_view name){return name=="tonemap"||name=="fullscreen_vr"||name=="ui_composite";}
    void SetAtlasCache(ScreenAtlasCache* cache){atlasCache_=diagnostic_?nullptr:cache;accountedInputs_.clear();reusedInputs_=avoidedPackBytes_=0;}
    void EnableReadbacks(bool enabled){readbacks_=enabled;}
    bool EnableReference(bool enabled){if(!diagnostic_)return enabled;referenceEnabled_=enabled;return true;}
    static std::string StageKey(const std::string& name,UINT target){
        return name=="hdr_reduce"?name+"_"+std::to_string(target):name;
    }
    explicit NativeScreenPass(bool diagnostic=true):diagnostic_(diagnostic){}
    JSON ZeroInitialization()const{return zeroTextures_.Report();}
    void Reset(){reusedInputs_=avoidedPackBytes_=0;accountedInputs_.clear();zeroTextures_.Reset();terminalDepth_.Reset();terminalDepthPack_.Reset();ownedStencilCopies_=0;ownedStencilCopyBytes_=0;stages_.clear();inputs_.clear();depthInputBridges_.clear();depthInputCopies_=0;depthInputCopyBytes_=0;depth_.Reset();depthSources_={};depthRevision_=0;current_.clear();failure_.clear();copies_=depthCopies_=0;copiedBytes_=readbackBytes_=allocatedBytes_=0;readbackLimit_=ReadbackLimit;}
    bool SetEyes(afw_compact_work::Eyes eyes){if(!eyes.Valid()||!stages_.empty())return false;eyes_=eyes;return true;}
    bool LimitReadback(uint64_t remaining){if(!diagnostic_||readbackBytes_)return false;readbackLimit_=(std::min)(ReadbackLimit,remaining);return true;}
    // Resolve receives the original native identity. It must return owned
    // images or an empty pair. A full-size unowned input is always rejected.
    template<class Resolver>
    bool Replay(ID3D11DeviceContext* c,const std::string& name,const JSON& state,const JSON& command,
        const std::array<Ptr<ID3D11Texture2D>,2>& depths,uint64_t depthRevision,UINT width,UINT height,Resolver resolve,
        const std::function<bool(UINT)>& drawOneEye={},UINT postTarget=UINT_MAX){
        if(diagnostic_&&!referenceEnabled_)return true;
        const bool hdr=HDRPass(name)||BloomPass(name),terminal=Terminal(name);
        if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!width||(width&1)||!height||!failure_.empty()||
            (!hdr&&!terminal&&name!="water_material"&&name!="water_blend"&&name!="normal_downsample"&&name!="ssr_raytrace"&&name!="volumetric_apply"&&name!="volumetric_composite"))return Fail("stage_contract");
        const bool reflection=name=="normal_downsample"||name=="ssr_raytrace";
        UINT outputWidth=reflection?width/2:width,outputHeight=reflection?height/2:height;
        if(hdr){
            const auto contract=FindPostContract(name);
            if(!contract||!PostOutputTarget(*contract,postTarget)||
                !(HDRPass(name)?HDRSize(width,height,postTarget,outputWidth,outputHeight):BloomSize(width,height,postTarget,outputWidth,outputHeight)))
                return Fail("post_output_contract");
        }
        if(terminal){const auto contract=FindPostContract(name);
            if(!contract||!PostOutputTarget(*contract,postTarget))return Fail("terminal_output_contract");}
        const auto key=StageKey(name,postTarget);
        if(diagnostic_==bool(drawOneEye))return Fail("draw_role_contract");
        const auto effects=afw_native_mirror::QueryDrawEffects::Inspect(c);
        if(effects.depth||effects.stencil||effects.uav||effects.streamOutput)return Fail("write_side_effect");
        SwitchStage(key);
        auto& stage=stages_[key];if(stage.captured)return Fail("write_after_capture");
        Restore restore(c);c->OMSetRenderTargets(0,nullptr,nullptr);
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        std::array<std::array<ID3D11RenderTargetView*,8>,2> outputViews{};
        const UINT outputs=name=="water_blend"?2:1;
        for(UINT slot=0;slot<8;++slot){
            if(bool(restore.rt[slot])!=(slot<outputs))return Fail("output_layout");
            if(slot>=outputs)continue;auto source=Texture(restore.rt[slot].Get());
            D3D11_TEXTURE2D_DESC desc{};if(!source)return Fail("missing_output");source->GetDesc(&desc);
            if(desc.Width!=outputWidth||desc.Height!=outputHeight)return Fail("output_extent");
            if(!stage.draws){Output out;if(!PrepareOutput(c,source.Get(),out,slot,!(hdr||reflection||name=="volumetric_apply"||(terminal&&name!="ui_composite")),false,resolve))return false;
                stage.outputs.push_back(std::move(out));}
            if(stage.outputs[slot].native!=source)return Fail("changed_output_identity");
            if(atlasCache_)for(auto eye:eyes_)atlasCache_->Writing(stage.outputs[slot].image[eye].Get());
            for(auto eye:eyes_)outputViews[eye][slot]=stage.outputs[slot].view[eye].Get();
        }
        std::array<std::vector<std::pair<UINT,Ptr<ID3D11ShaderResourceView>>>,2> views;
        for(const auto& b:state.at("ps").at("bindings")){
            if(!ShaderResourceBinding(b))continue;const auto slot=b.at("slot").get<UINT>();if(slot>=128)return Fail("input_slot");
            Ptr<ID3D11ShaderResourceView> original;c->PSGetShaderResources(slot,1,&original);auto source=Texture(original.Get());if(!source)continue;
            std::array<Ptr<ID3D11ShaderResourceView>,2> mapped;
            if(!PrepareInput(c,original.Get(),resolve,mapped,width,height,hdr||terminal))return false;
            restore.inputs.emplace_back(slot,original);
            for(auto eye:eyes_)views[eye].emplace_back(slot,mapped[eye]);
        }
        Ptr<ID3D11DepthStencilView> auditDepth;
        if(restore.depth&&terminal){
            auto native=Texture(restore.depth.Get());D3D11_TEXTURE2D_DESC desc{};if(!native)return Fail("terminal_depth_source");native->GetDesc(&desc);
            if(desc.Width!=width||desc.Height!=height)return Fail("terminal_depth_extent");
            if(!terminalDepth_&&(!Allocate(c,native.Get(),D3D11_BIND_DEPTH_STENCIL,terminalDepth_,true)||
                !Allocate(c,native.Get(),0,terminalDepthPack_)))return false;
            D3D11_TEXTURE2D_DESC owned{};terminalDepth_->GetDesc(&owned);
            if(owned.Width!=desc.Width||owned.Height!=desc.Height||owned.Format!=desc.Format)return Fail("terminal_depth_identity");
            // Resolve the actually bound depth identity: tone mapping tests
            // current depth, while the final copy can test saved depth. Pack
            // their owned depth+stencil bits, never a native color/depth copy.
            if(!Pack(c,terminalDepthPack_.Get(),resolve(native.Get())))return Fail("terminal_depth_ownership");
            c->CopyResource(terminalDepth_.Get(),terminalDepthPack_.Get());++ownedStencilCopies_;ownedStencilCopyBytes_+=Cost(terminalDepth_.Get());
            D3D11_DEPTH_STENCIL_VIEW_DESC vd{};restore.depth->GetDesc(&vd);
            if(FAILED(device->CreateDepthStencilView(terminalDepth_.Get(),&vd,&auditDepth)))return Fail("terminal_depth_view");
        }else if(restore.depth){
            if(!eyes_.All([&](auto eye){return bool(depths[eye]);}))return Fail("missing_private_depth");
            if(eyes_.Size()==2&&depths[0]!=depths[1])return Fail("nonshared_private_depth");
            if(diagnostic_&&!depth_&&!Allocate(c,depths[eyes_.First()].Get(),D3D11_BIND_DEPTH_STENCIL,depth_,true))return false;
            if(diagnostic_&&(!depthRevision||depthSources_!=depths||depthRevision_!=depthRevision)){
                // D3D11 depth/stencil copies must cover the whole resource.
                // The audited renderer uses the shared private depth atlas.
                c->CopyResource(depth_.Get(),depths[eyes_.First()].Get());++depthCopies_;
                depthSources_=depths;depthRevision_=depthRevision;
            }
            D3D11_DEPTH_STENCIL_VIEW_DESC vd{};restore.depth->GetDesc(&vd);
            if(FAILED(device->CreateDepthStencilView(diagnostic_?depth_.Get():depths[eyes_.First()].Get(),&vd,&auditDepth)))return Fail("depth_view");
        }
        D3D11_RASTERIZER_DESC rd{};if(restore.raster)restore.raster->GetDesc(&rd);else{rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_BACK;rd.DepthClipEnable=TRUE;}
        const bool clipped=rd.ScissorEnable;rd.ScissorEnable=TRUE;Ptr<ID3D11RasterizerState> raster;
        if((clipped&&restore.scissorCount!=1)||FAILED(device->CreateRasterizerState(&rd,&raster)))return Fail("raster_contract");
        c->RSSetState(raster.Get());
        for(auto eye:eyes_){
            c->OMSetRenderTargets(outputs,outputViews[eye].data(),auditDepth.Get());
            D3D11_RECT sc{LONG(eye*(outputWidth/2)),0,LONG(eye*(outputWidth/2)+(outputWidth+1)/2),LONG(outputHeight)};
            if(clipped){const auto& old=restore.scissors[0];sc.left=(std::max)(sc.left,old.left);sc.right=(std::max)(sc.left,(std::min)(sc.right,old.right));
                sc.top=std::clamp(old.top,0L,LONG(outputHeight));sc.bottom=(std::max)(sc.top,(std::min)(LONG(outputHeight),old.bottom));}
            c->RSSetScissorRects(1,&sc);for(auto& [slot,view]:views[eye])c->PSSetShaderResources(slot,1,view.GetAddressOf());
            const auto kind=command.value("kind",99u);
            if(drawOneEye){if(!drawOneEye(eye))return Fail("single_camera_draw");}
            else if(kind==0)c->DrawIndexed(command.at("count"),command.at("start"),command.at("base"));
            else if(kind==2)c->DrawIndexedInstanced(command.at("count"),command.at("instances"),command.at("start"),command.at("base"),command.at("firstInstance"));
            else if(kind==3)c->DrawInstanced(command.at("count"),command.at("instances"),command.at("start"),command.at("firstInstance"));
            else return Fail("draw_kind");
        }
        ++stage.draws;++stage.programs[state.at("ps").at("sha256").get<std::string>()];return true;
    }
    template<class Resolver>
    bool ReplayCompute(ID3D11DeviceContext* c,const std::string& name,const std::string& hash,
        const JSON& command,UINT width,UINT height,Resolver resolve,const std::function<bool(UINT)>& dispatchOneEye={}){
        if(diagnostic_&&!referenceEnabled_)return true;
        if(diagnostic_==bool(dispatchOneEye)||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!failure_.empty()||
            (name!="ssr_blur_h"&&name!="ssr_blur_v"&&name!="volumetric_blur_h"&&name!="volumetric_blur_v")||command.value("kind",std::string())!="Dispatch")return Fail("compute_role_contract");
        const bool volume=name=="volumetric_blur_h"||name=="volumetric_blur_v";
        const UINT inputCount=volume?2:1;
        struct ComputeRestore {
            ID3D11DeviceContext* c;UINT count;std::array<Ptr<ID3D11ShaderResourceView>,2> source;Ptr<ID3D11UnorderedAccessView> target;
            explicit ComputeRestore(ID3D11DeviceContext* value,UINT n):c(value),count(n){
                for(UINT i=0;i<count;++i)c->CSGetShaderResources(i,1,&source[i]);c->CSGetUnorderedAccessViews(0,1,&target);}
            ~ComputeRestore(){ID3D11UnorderedAccessView* empty=nullptr;c->CSSetUnorderedAccessViews(0,1,&empty,nullptr);
                for(UINT i=0;i<count;++i)c->CSSetShaderResources(i,1,source[i].GetAddressOf());c->CSSetUnorderedAccessViews(0,1,target.GetAddressOf(),nullptr);}
        } restore(c,inputCount);
        SwitchStage(name);auto& stage=stages_[name];if(stage.captured||stage.dispatches)return Fail("compute_stage_repeated");
        auto output=Texture(restore.target.Get());D3D11_TEXTURE2D_DESC desc{};if(!output)return Fail("missing_compute_output");output->GetDesc(&desc);
        if(desc.Width!=(volume?width:width/2)||desc.Height!=(volume?height:height/2))return Fail("compute_output_extent");
        ID3D11UnorderedAccessView* empty=nullptr;c->CSSetUnorderedAccessViews(0,1,&empty,nullptr);
        Output out;if(!PrepareOutput(c,output.Get(),out,0,false,true,resolve))return false;
        stage.outputs.push_back(std::move(out));
        std::array<std::array<Ptr<ID3D11ShaderResourceView>,2>,2> mapped;
        for(UINT slot=0;slot<inputCount;++slot)if(!PrepareInput(c,restore.source[slot].Get(),resolve,mapped[slot],width,height))return false;
        const auto groups=command.value("groups",std::vector<UINT>{});
        if(groups.size()!=3||!groups[0]||!groups[1]||!groups[2])return Fail("compute_groups");
        for(auto eye:eyes_){
            for(UINT slot=0;slot<inputCount;++slot)c->CSSetShaderResources(slot,1,mapped[slot][eye].GetAddressOf());
            c->CSSetUnorderedAccessViews(0,1,stage.outputs[0].unordered[eye].GetAddressOf(),nullptr);
            if(dispatchOneEye){if(!dispatchOneEye(eye))return Fail("single_eye_dispatch");}
            else c->Dispatch(groups[0],groups[1],groups[2]);
            c->CSSetUnorderedAccessViews(0,1,&empty,nullptr);
        }
        ++stage.dispatches;if(diagnostic_)stage.referenceDispatches+=eyes_.Size();++stage.programs[hash];return true;
    }
    template<class Resolver> bool Capture(ID3D11DeviceContext* c,const std::string& name,Resolver resolve){
        if(diagnostic_&&!referenceEnabled_)return true;
        if(!diagnostic_)return Fail("producer_cannot_capture_reference");
        auto found=stages_.find(name);if(found==stages_.end()||found->second.captured||!failure_.empty())return Fail("capture_contract");
        Restore restore(c);c->OMSetRenderTargets(0,nullptr,nullptr);
        for(auto& out:found->second.outputs)for(auto eye:eyes_){
            if(eye!=eyes_.First()&&out.candidate[eye]==out.candidate[eyes_.First()])continue;
            if(!Pack(c,out.candidate[eye].Get(),resolve(out.native.Get()),eye))return false;
        }
        found->second.captured=true;return true;
    }
    // Full native dispatch used only as an independent matched-input oracle.
    // MAIN and motion preserve their owned prior contents; the normal mask and
    // SSS temporary are complete overwrites. No native output is copied in.
    template<class Resolver>
    bool ReplayLighting(ID3D11DeviceContext* c,const std::string& name,const std::string& hash,
        const JSON& command,UINT width,UINT height,Resolver resolve,const std::set<UINT>& activeInputs){
        if(diagnostic_&&!referenceEnabled_)return true;
        const bool sss=name=="burley_sss";
        if(!diagnostic_||(!sss&&name!="deferred_composite")||!c||!failure_.empty()||!width||(width&1)||!height||
            command.value("kind",std::string())!="Dispatch"||command.value("groups",std::vector<UINT>{})!=
                std::vector<UINT>{(width+7)/8,(height+7)/8,1})return Fail("lighting_control_contract");
        struct RestoreCS {
            ID3D11DeviceContext* c;std::array<Ptr<ID3D11ShaderResourceView>,128> inputs;
            std::array<Ptr<ID3D11UnorderedAccessView>,8> outputs;
            explicit RestoreCS(ID3D11DeviceContext* ctx):c(ctx){
                std::array<ID3D11ShaderResourceView*,128> srv{};std::array<ID3D11UnorderedAccessView*,8> uav{};
                c->CSGetShaderResources(0,128,srv.data());c->CSGetUnorderedAccessViews(0,8,uav.data());
                for(UINT i=0;i<128;++i)inputs[i].Attach(srv[i]);for(UINT i=0;i<8;++i)outputs[i].Attach(uav[i]);
            }
            ~RestoreCS(){
                std::array<ID3D11UnorderedAccessView*,8> uav{};c->CSSetUnorderedAccessViews(0,8,uav.data(),nullptr);
                std::array<ID3D11ShaderResourceView*,128> srv{};for(UINT i=0;i<128;++i)srv[i]=inputs[i].Get();c->CSSetShaderResources(0,128,srv.data());
                for(UINT i=0;i<8;++i)uav[i]=outputs[i].Get();c->CSSetUnorderedAccessViews(0,8,uav.data(),nullptr);
            }
        } restore(c);
        SwitchStage(name);auto& stage=stages_[name];if(stage.dispatches||stage.captured)return Fail("lighting_control_repeated");
        std::array<ID3D11UnorderedAccessView*,8> views{};c->CSSetUnorderedAccessViews(0,8,views.data(),nullptr);
        const UINT count=sss?1:3;
        for(UINT slot=0;slot<8;++slot){
            if(bool(restore.outputs[slot])!=(slot<count))return Fail("lighting_output_layout");
            if(slot>=count)continue;
            auto source=Texture(restore.outputs[slot].Get());D3D11_TEXTURE2D_DESC desc{};
            if(!source)return Fail("lighting_output_source");source->GetDesc(&desc);
            if(desc.Width!=width||desc.Height!=height)return Fail("lighting_output_extent");
            Output out;if(!PrepareOutput(c,source.Get(),out,slot,!sss&&slot!=1,true,resolve))return false;
            views[slot]=out.unordered[eyes_.First()].Get();stage.outputs.push_back(std::move(out));
        }
        const std::set<UINT> required=sss?std::set<UINT>{0,1,2,3,4}:std::set<UINT>{0,2,4,5};
        if(!std::includes(activeInputs.begin(),activeInputs.end(),required.begin(),required.end()))return Fail("lighting_input_layout");
        for(UINT slot:activeInputs){
            if(slot>=128)return Fail("lighting_input_slot");
            auto original=restore.inputs[slot];if(!original){if(required.contains(slot))return Fail("lighting_missing_input");continue;}
            // Cube/3D probes remain native read-only inputs. The owning compute
            // contract validates their names, types and non-screen identities.
            auto source=Texture(original.Get());if(!source)continue;
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};original->GetDesc(&desc);if(desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D)continue;
            std::array<Ptr<ID3D11ShaderResourceView>,2> mapped;
            if(!PrepareInput(c,original.Get(),resolve,mapped,width,height,required.contains(slot)))return false;
            c->CSSetShaderResources(slot,1,mapped[eyes_.First()].GetAddressOf());
        }
        c->CSSetUnorderedAccessViews(0,count,views.data(),nullptr);c->Dispatch((width+7)/8,(height+7)/8,1);
        ++stage.dispatches;++stage.referenceDispatches;++stage.programs[hash];return true;
    }
    template<class Resolver> bool Export(ID3D11DeviceContext* c,const std::string& name,Resolver resolve){
        auto found=stages_.find(name);
        if(diagnostic_||found==stages_.end()||(!found->second.draws&&!found->second.dispatches)||!failure_.empty())return Fail("export_role_contract");
        Restore restore(c);c->OMSetRenderTargets(0,nullptr,nullptr);
        for(auto& out:found->second.outputs){auto destination=resolve(out.native.Get());
            for(auto eye:eyes_)if(!destination.eyes[eye]||!Crop(c,out.image[eye].Get(),destination.eyes[eye].Get(),eye,true))return Fail("export_extent");
            if(atlasCache_)atlasCache_->Stage(out.native.Get(),destination.eyes,out.image,eyes_.Mask());}
        ++found->second.exports;return true;
    }
    JSON Stages()const{JSON result=JSON::array();for(auto& [name,s]:stages_)result.push_back({{"stage",name},{"draws",s.draws},
        {"cameraDraws",diagnostic_?0:eyes_.Size()*s.draws},{"referenceDraws",diagnostic_?eyes_.Size()*s.draws:0},{"dispatches",s.dispatches},{"cameraDispatches",diagnostic_?0:eyes_.Size()*s.dispatches},{"referenceDispatches",s.referenceDispatches},{"exports",s.exports},{"programs",s.programs}});return result;}
    // Diagnostic-to-diagnostic comparisons never feed the producer. Run before
    // either instance changes stage, while both immutable input atlases exist.
    JSON CompareInputs(ID3D11DeviceContext* c,const NativeScreenPass& earlier){
        if(!readbacks_||!referenceEnabled_)return {{"available",false},{"omitted","capture_without_image_comparisons"}};
        JSON rows=JSON::array();bool complete=diagnostic_&&earlier.diagnostic_&&current_==earlier.current_&&inputs_.size()==earlier.inputs_.size()&&eyes_.Mask()==earlier.eyes_.Mask();
        for(auto& [source,input]:inputs_){auto other=earlier.inputs_.find(source);
            if(other==earlier.inputs_.end()){complete=false;continue;}
            for(auto eye:eyes_){if(eye!=eyes_.First()&&input.atlas[eye]==input.atlas[eyes_.First()])continue;
                JSON row={{"eye",eye},{"source",uint64_t(reinterpret_cast<uintptr_t>(source))},{"revision",input.revision},{"earlierRevision",other->second.revision},{"available",false}};
                D3D11_TEXTURE2D_DESC desc{};input.atlas[eye]->GetDesc(&desc);
                row["width"]=desc.Width;row["height"]=desc.Height;row["format"]=unsigned(desc.Format);
                const auto bytes=Cost(input.atlas[eye].Get())+Cost(other->second.atlas[eye].Get());
                if(bytes&&readbackBytes_+bytes<=readbackLimit_){row["comparison"]=SceneComparison::Compare(c,other->second.atlas[eye].Get(),input.atlas[eye].Get());
                    row["available"]=row["comparison"].value("available",false);readbackBytes_+=bytes;}
                complete&=row["available"].get<bool>();rows.push_back(std::move(row));
            }
        }
        return {{"available",complete},{"stage",current_},{"results",rows}};
    }
    JSON CompareOutput(ID3D11DeviceContext* c,const std::string& name,const NativeScreenPass& earlier){
        if(!readbacks_||!referenceEnabled_)return JSON::array();
        JSON rows=JSON::array();auto a=stages_.find(name);auto b=earlier.stages_.find(name);
        if(!diagnostic_||!earlier.diagnostic_||eyes_.Mask()!=earlier.eyes_.Mask()||a==stages_.end()||b==earlier.stages_.end()||a->second.outputs.size()!=b->second.outputs.size())return rows;
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        for(size_t i=0;i<a->second.outputs.size();++i)for(auto eye:eyes_){
            auto& out=a->second.outputs[i];auto& other=b->second.outputs[i];D3D11_TEXTURE2D_DESC desc{};out.image[eye]->GetDesc(&desc);desc.Width=(desc.Width+1)/2;
            const auto bytes=uint64_t(desc.Width)*desc.Height*PixelBytes(desc.Format)*2;JSON row={{"eye",eye},{"output",out.slot},{"available",false}};
            if(readbackBytes_+bytes<=readbackLimit_){Ptr<ID3D11Texture2D> x,y;desc.BindFlags=desc.MiscFlags=desc.CPUAccessFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
                if(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&x))&&SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&y))&&
                    Crop(c,out.image[eye].Get(),x.Get(),eye,true)&&Crop(c,other.image[eye].Get(),y.Get(),eye,true)){
                    row["comparison"]=SceneComparison::Compare(c,y.Get(),x.Get());row["available"]=row["comparison"].value("available",false);readbackBytes_+=bytes;
                }
            }rows.push_back(std::move(row));
        }return rows;
    }
    JSON Results(ID3D11DeviceContext* c){
        JSON result=JSON::array();
        if(!diagnostic_||!readbacks_||!referenceEnabled_)return result;
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        for(auto& [name,stage]:stages_){JSON rows=JSON::array();
            if(stage.captured)for(auto& out:stage.outputs)for(auto eye:eyes_){
                D3D11_TEXTURE2D_DESC desc{};out.image[eye]->GetDesc(&desc);desc.Width=(desc.Width+1)/2;
                const auto bytes=uint64_t(desc.Width)*desc.Height*PixelBytes(desc.Format)*2;
                JSON row={{"eye",eye},{"output",out.slot},{"available",false}};
                if(readbackBytes_+bytes<=readbackLimit_){
                    auto a=out.candidate[eye],b=out.image[eye];Ptr<ID3D11Texture2D> x,y;
                    desc.BindFlags=desc.MiscFlags=desc.CPUAccessFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
                    if(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&x))&&SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&y))&&
                        Crop(c,a.Get(),x.Get(),eye,true)&&Crop(c,b.Get(),y.Get(),eye,true)){
                        row["comparison"]=SceneComparison::Compare(c,y.Get(),x.Get());row["available"]=row["comparison"].value("available",false);readbackBytes_+=bytes;
                    }
                }rows.push_back(std::move(row));
            }result.push_back({{"stage",name},{"draws",stage.draws},{"referenceDraws",eyes_.Size()*stage.draws},{"dispatches",stage.dispatches},{"referenceDispatches",stage.referenceDispatches},
                {"programs",stage.programs},{"captured",stage.captured},{"results",rows}});
        }return result;
    }
    JSON Report()const{return {{"atlasInputReuses",reusedInputs_},{"avoidedInputPackBytes",avoidedPackBytes_},{"zeroInitialization",zeroTextures_.Report()},{"activeEyeMask",eyes_.Mask()},{"ownedStencilCopies",ownedStencilCopies_},{"ownedStencilCopyBytes",ownedStencilCopyBytes_},{"failure",failure_},{"imageCopies",copies_},{"imageCopyBytes",copiedBytes_},{"depthCopies",depthCopies_},{"depthInputCopies",depthInputCopies_},{"depthInputCopyBytes",depthInputCopyBytes_},
        {"allocatedBytes",allocatedBytes_},{"memoryBudget",MemoryLimit},{"readbackBytes",readbackBytes_},{"readbackBudget",readbackLimit_},
        {"nativeColorSeeds",0},{"referenceUsedByProduction",false},{"diagnostic",diagnostic_},{"referenceEnabled",referenceEnabled_},{"imageComparisons",readbacks_},{"oneCameraPerDraw",!diagnostic_},{"performanceMeasured",false}};}
};
using NativeWaterPass=NativeScreenPass;
using NativeWaterControl=NativeScreenPass;
}
