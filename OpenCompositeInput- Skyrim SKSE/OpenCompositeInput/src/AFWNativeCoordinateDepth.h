#pragma once
#include "AFWCompactDepthStream.h"
#include "AFWDepthOnlyProgram.h"
#include "AFWNativeDepthInputs.h"
#include "AFWNativeShadowMask.h"
#include "AFWNativeScreenShadows.h"
#include "AFWFinishedFrameGeometry.h"

namespace afw_compact_trial {
using NativeMaterialViews=std::array<std::array<Ptr<ID3D11RenderTargetView>,8>,2>;
// Isolated ownership experiment: native raster addresses, one camera's
// geometry, source-derived alpha/discard PS, and private hardware depth. Full-width
// addressing is deliberate; it does NOT imply a second camera is drawn.
// The buffers start at observed clears, never from native scene depth.
class NativeCoordinateDepth {
    FinishedFrameGeometry* playerGeometry_=nullptr;
    struct Prepared {
        afw_compact_shader::Bank bank;
        afw_compact_scene::DrawLease draw;
        afw_compact_shared::Dimensions dimensions;
        UINT sequence=0;
        explicit Prepared(ID3D11Device* d):bank(d){}
    };
    using Key=std::pair<ID3D11VertexShader*,ID3D11InputLayout*>;
    std::map<Key,std::unique_ptr<Prepared>> prepared_;
    struct Pixel {Ptr<ID3D11PixelShader> native,slice;std::vector<UINT> inputs;};
    std::map<ID3D11PixelShader*,Pixel> pixels_;
    Ptr<ID3D11Texture2D> native_,root_;
    Ptr<ID3D11ShaderResourceView> rootView_;
    std::array<Ptr<ID3D11Texture2D>,2> images_;
    std::array<Ptr<ID3D11DepthStencilView>,2> views_;
    UINT width_=0,height_=0,clears_=0,draws_=0,clearCalls_=0;
    UINT depthWritingDraws_=0,depthReadOnlyDraws_=0;
    bool sharedAtlas_=false;
    afw_compact_work::Eyes eyes_;
    uint64_t generation_=0,instances_=0;
    std::map<std::string,UINT> screenInputs_;
    std::map<std::string,UINT> pixelDraws_;
    std::map<std::string,UINT> materialInputs_,materialPrograms_;
    UINT materialDraws_=0,waterMaskDraws_=0,uiDraws_=0,forwardDraws_=0;
    std::map<std::string,UINT> forwardPrograms_,forwardOwnedInputs_,forwardNativeInputs_;
    std::map<std::string,UINT> uiPrograms_;
    std::map<std::string,UINT> waterMaskPrograms_;
    NativeDepthInputs depthInputs_;
    bool ownedMaterialDepthInputs_=false,ownedShadowMask_=false;
    NativeShadowMask shadow_;
    NativeScreenShadows screenShadows_;bool ownedScreenShadows_=false;
    std::map<UINT,std::array<Ptr<ID3D11DepthStencilView>,2>> depthViews_;
    std::map<std::string,UINT> shadowPrograms_,shadowDepthInputs_,materialShadowInputs_;
    std::map<std::string,UINT> ownedMaterialInputs_;
    bool depthOnly_=false;
    bool pruneInactiveInputs_=false;
    std::map<ID3D11Texture2D*,UINT> materialAliases_;
    std::map<std::pair<std::string,UINT>,InactiveMaterialInput> inactiveInputs_;
    std::map<std::string,UINT> prunedInputs_;
    std::map<std::string,UINT> retainedInputs_;
    std::map<std::string,JSON> retainedInputProofs_;
    bool ready_=false;
    std::string failure_;
    JSON failureContext_;
    void Fail(const char* reason){if(failure_.empty())failure_=reason;ready_=false;}
    static bool MayWritePrivateDepth(ID3D11DeviceContext* c){
        // Non-shadow draws use our writable DSV, so the original view's
        // READ_ONLY flags cannot prove that the private image stays unchanged.
        Ptr<ID3D11DepthStencilState> state;c->OMGetDepthStencilState(&state,nullptr);
        if(!state)return true; // D3D11's default state writes depth.
        D3D11_DEPTH_STENCIL_DESC ds{};state->GetDesc(&ds);
        if(ds.DepthEnable&&ds.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ZERO)return true;
        auto modifies=[](const D3D11_DEPTH_STENCILOP_DESC& f){return f.StencilFailOp!=D3D11_STENCIL_OP_KEEP||
            f.StencilDepthFailOp!=D3D11_STENCIL_OP_KEEP||f.StencilPassOp!=D3D11_STENCIL_OP_KEEP;};
        return ds.StencilEnable&&ds.StencilWriteMask&&(modifies(ds.FrontFace)||modifies(ds.BackFace));
    }
    struct RasterRestore {
        ID3D11DeviceContext* c;
        std::array<Ptr<ID3D11RenderTargetView>,8> targets;
        Ptr<ID3D11DepthStencilView> depth;
        Ptr<ID3D11RasterizerState> raster;
        std::array<D3D11_VIEWPORT,16> vp{};UINT nv=16;
        std::array<D3D11_RECT,16> sc{};UINT ns=16;
        explicit RasterRestore(ID3D11DeviceContext* context):c(context){
            std::array<ID3D11RenderTargetView*,8> raw{};c->OMGetRenderTargets(8,raw.data(),&depth);
            for(UINT i=0;i<8;++i)targets[i].Attach(raw[i]);
            c->RSGetState(&raster);c->RSGetViewports(&nv,vp.data());c->RSGetScissorRects(&ns,sc.data());
        }
        ~RasterRestore(){std::array<ID3D11RenderTargetView*,8> raw{};
            for(UINT i=0;i<8;++i)raw[i]=targets[i].Get();c->OMSetRenderTargets(8,raw.data(),depth.Get());
            c->RSSetState(raster.Get());c->RSSetViewports(nv,vp.data());c->RSSetScissorRects(ns,sc.data());}
    };
    struct PixelRestore {
        ID3D11DeviceContext* c;Ptr<ID3D11PixelShader> previous;
        ~PixelRestore(){c->PSSetShader(previous.Get(),nullptr,0);}
    };
public:
    void PruneInactiveInputs(bool enabled,std::span<const afw_native_targets::Slot> slots){
        pruneInactiveInputs_=enabled;materialAliases_.clear();inactiveInputs_.clear();prunedInputs_.clear();retainedInputs_.clear();retainedInputProofs_.clear();
        if(enabled)for(const auto& s:slots)if(s.kind==afw_native_targets::Kind::Color&&(s.id==31||s.id==33||s.id==109))materialAliases_[s.texture.Get()]=s.id;
    }
    void Reset(){PruneInactiveInputs(false,{});playerGeometry_=nullptr;prepared_.clear();pixels_.clear();native_.Reset();root_.Reset();rootView_.Reset();images_={};views_={};sharedAtlas_=false;clearCalls_=0;
        depthInputs_.Reset();shadow_.Reset();screenShadows_.Begin(0,0);ownedScreenShadows_=false;depthViews_.clear();ownedMaterialDepthInputs_=ownedShadowMask_=false;ownedMaterialInputs_.clear();
        shadowPrograms_.clear();shadowDepthInputs_.clear();materialShadowInputs_.clear();forwardOwnedInputs_.clear();forwardNativeInputs_.clear();
        width_=height_=clears_=draws_=depthWritingDraws_=depthReadOnlyDraws_=materialDraws_=waterMaskDraws_=uiDraws_=forwardDraws_=0;forwardPrograms_.clear();uiPrograms_.clear();waterMaskPrograms_.clear();generation_=instances_=0;ready_=depthOnly_=false;failure_.clear();failureContext_=JSON();screenInputs_.clear();pixelDraws_.clear();materialInputs_.clear();materialPrograms_.clear();}
    void RetainPlayerGeometry(FinishedFrameGeometry* capture){playerGeometry_=capture;}
    bool Begin(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,uint64_t generation,bool depthOnly=false,bool ownedMaterialDepthInputs=false,bool ownedShadowMask=false,bool ownedScreenShadows=false,bool screenAudit=false,bool screenMaterialControl=false,bool sharedAtlas=false){
        Reset();eyes_=rules.eyes;if(!eyes_.Valid()||(eyes_.Size()!=2&&!sharedAtlas)){Fail("depth_eye_domain");return false;}width_=rules.width;height_=rules.height;generation_=generation;depthOnly_=depthOnly;ownedMaterialDepthInputs_=ownedMaterialDepthInputs;ownedShadowMask_=ownedShadowMask;sharedAtlas_=sharedAtlas;
        if(ownedShadowMask_&&!shadow_.Begin(c,rules,slots,sharedAtlas_)){Fail("shadow_mask_begin");return false;}
        ownedScreenShadows_=ownedScreenShadows;if(ownedScreenShadows_)screenShadows_.Begin(width_,height_,screenAudit,screenMaterialControl,sharedAtlas_,eyes_);
        for(const auto& slot:slots)if(slot.kind==afw_native_targets::Kind::Depth&&slot.id==0)native_=slot.texture;
        if(!native_||!generation_||!width_||(width_&1)){Fail("depth_root");return false;}
        D3D11_TEXTURE2D_DESC desc{};native_->GetDesc(&desc);
        if(desc.Width!=width_||desc.Height!=height_||desc.MipLevels!=1||desc.ArraySize!=1||desc.SampleDesc.Count!=1||
            desc.SampleDesc.Quality||desc.Format!=DXGI_FORMAT_R24G8_TYPELESS){Fail("depth_descriptor");return false;}
        Ptr<ID3D11Device> d;c->GetDevice(&d);desc.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;desc.MiscFlags=desc.CPUAccessFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
        D3D11_DEPTH_STENCIL_VIEW_DESC view{};view.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;view.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        for(UINT eye=0;eye<(sharedAtlas_?1u:2u);++eye)if(FAILED(d->CreateTexture2D(&desc,nullptr,&images_[eye]))||
            FAILED(d->CreateDepthStencilView(images_[eye].Get(),&view,&views_[eye]))){Fail("depth_allocation");return false;}
        // Each camera still draws separately inside its disjoint scissor.
        // Depth/stencil tests and writes address the same native pixels.
        if(sharedAtlas_){images_[1]=images_[0];views_[1]=views_[0];}
        // Only its tagged extent is consumed by the shared-dimension lease.
        desc.Width/=2;desc.Format=DXGI_FORMAT_R8_UNORM;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(d->CreateTexture2D(&desc,nullptr,&root_))||
            !afw_compact_work::Tag(root_.Get(),afw_compact_work::Storage::CompactScene,generation_)||
            FAILED(d->CreateShaderResourceView(root_.Get(),nullptr,&rootView_))){Fail("depth_dimension_root");return false;}
        return true;
    }
    void Operation(ID3D11DeviceContext* c,const afw_native_resource::Operation& op){
        if(!native_||!failure_.empty())return;
        using K=afw_native_resource::Kind;
        if(op.kind==K::CommandList){Fail("depth_command_list");return;}
        Ptr<ID3D11Resource> destination=op.destination;if(op.view)op.view->GetResource(&destination);
        if(ownedMaterialDepthInputs_){depthInputs_.Operation(c,op,native_.Get(),images_,Revision(),ready_);
            if(depthInputs_.Failed()){Fail("material_depth_copy");return;}}
        if(ownedShadowMask_&&!shadow_.Operation(c,op)){Fail("shadow_mask_operation");return;}
        if(ownedScreenShadows_&&!screenShadows_.Operation(c,op)){Fail("screen_shadow_operation");return;}
        if(destination!=native_)return;
        if(op.kind==K::Unmap||(op.kind==K::Map&&op.map==D3D11_MAP_READ))return;
        if(op.kind!=K::ClearDepth||!op.data){Fail("depth_external_write");return;}
        // Partial clears preserve the other hardware plane; both planes must
        // have an observed initialization before any geometry is accepted.
        if(!ready_&&(op.flags&(D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL))!=(D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL)){
            Fail("depth_partial_initial_clear");return;}
        for(UINT eye=0;eye<(sharedAtlas_?1u:2u);++eye){
            c->ClearDepthStencilView(views_[eye].Get(),op.flags,*static_cast<const float*>(op.data),UINT8(op.x));++clearCalls_;}
        ready_=true;++clears_;
    }
    void Draw(ID3D11DeviceContext* c,const Rules& rules,const std::map<std::string,Program>& programs,
              const JSON& state,const JSON& command,const UploadReader& reader,const NativeMaterialViews* material=nullptr,
              const NativeScreenShadows::Programs* screenPrograms=nullptr,bool waterMask=false,bool ui=false,bool forward=false){
        if(!native_||!failure_.empty())return;
        if(waterMask&&!material){Fail("water_mask_missing_outputs");return;}
        if(ui&&(!material||waterMask)){Fail("ui_missing_outputs");return;}
        if(forward&&(!material||waterMask||ui)){Fail("forward_missing_outputs");return;}
        if(state.value("kind","")=="compute"&&ownedScreenShadows_){
            if(!screenPrograms||!screenShadows_.Dispatch(c,*screenPrograms,state,command,reader,
                [&](ID3D11ShaderResourceView* view){return ready_&&depthInputs_.Prepare(c,view,native_.Get(),images_,Revision(),true);},
                [&](ID3D11ShaderResourceView* view,UINT eye){return depthInputs_.Resolve(view,eye);}))Fail("screen_shadow_dispatch");
            return;
        }
        if(state.value("kind","")!="raster")return;
        struct CaptureFailure {
            const JSON& state;const JSON& command;const std::string& failure;JSON& context;
            ~CaptureFailure(){if(!failure.empty()&&context.is_null())context={
                {"vs",state.contains("vs")&&state["vs"].is_object()?state["vs"].value("sha256",std::string()):std::string()},
                {"ps",state.contains("ps")&&state["ps"].is_object()?state["ps"].value("sha256",std::string()):std::string()},
                {"command",command}};}
        } capture{state,command,failure_,failureContext_};
        Ptr<ID3D11DepthStencilView> depth;c->OMGetRenderTargets(0,nullptr,&depth);
        if(Texture(depth.Get())!=native_)return;
        const auto effects=afw_native_mirror::QueryDrawEffects::Inspect(c);
        const bool shadow=ownedShadowMask_&&shadow_.IsOutput(c);
        NativeMaterialViews shadowOutputs;
        if(shadow){
            if(material||effects.depth||effects.stencil||!effects.color||!shadow_.PrepareOutput(c)){Fail("shadow_mask_draw_contract");return;}
            D3D11_DEPTH_STENCIL_VIEW_DESC vd{};depth->GetDesc(&vd);
            if(vd.Flags!=(D3D11_DSV_READ_ONLY_DEPTH|D3D11_DSV_READ_ONLY_STENCIL)){Fail("shadow_mask_readonly_depth");return;}
            if(!depthViews_.contains(vd.Flags)){
                Ptr<ID3D11Device> d;c->GetDevice(&d);std::array<Ptr<ID3D11DepthStencilView>,2> views;
                for(auto eye:eyes_)if(FAILED(d->CreateDepthStencilView(images_[eye].Get(),&vd,&views[eye]))){Fail("shadow_mask_depth_view");return;}
                depthViews_.emplace(vd.Flags,std::move(views));
            }
            for(auto eye:eyes_)shadowOutputs[eye][0]=shadow_.Output(eye);
        }
        const auto* outputs=shadow?&shadowOutputs:material;
        if(!effects.depth&&!effects.stencil&&!outputs)return;
        const bool writesDepth=!shadow&&MayWritePrivateDepth(c);
        if(material&&!effects.color){Fail("material_without_color");return;}
        if(!ready_){Fail("depth_missing_clear");return;}
        Ptr<ID3D11GeometryShader> geometry;Ptr<ID3D11HullShader> hull;Ptr<ID3D11DomainShader> domain;
        c->GSGetShader(&geometry,nullptr,nullptr);c->HSGetShader(&hull,nullptr,nullptr);c->DSGetShader(&domain,nullptr,nullptr);
        if(geometry||hull||domain){Fail("depth_extra_shader_stage");return;}
        if(effects.uav||effects.streamOutput||afw_native_mirror::QueryGuard::Inspect(c).Blocked()){
            Fail("depth_side_effect_or_query");return;}
        Ptr<ID3D11Predicate> predicate;c->GetPredication(&predicate,nullptr);if(predicate){Fail("depth_predication");return;}
        const UINT kind=command.value("kind",0u),count=command.value("instances",0u);
        if((kind!=2&&kind!=3)||count<2||(count&1)||!state.contains("vs")||!state["vs"].is_object()){
            Fail("depth_draw_contract");return;}
        auto found=programs.find(state["vs"].value("sha256",std::string()));
        if(found==programs.end()||!found->second.nativeRasterCoordinates||!NativeRasterPlacement(c,found->second,reader)){
            Fail("depth_vertex_contract");return;}
        const auto& vs=found->second;
        Ptr<ID3D11PixelShader> pixel;UINT pixelClasses=0;c->PSGetShader(&pixel,nullptr,&pixelClasses);
        if(pixelClasses){Fail("depth_pixel_classes");return;}
        PixelRestore pixelRestore{c,pixel};Ptr<ID3D11PixelShader> selected=pixel;
        std::array<InactiveMaterialLease,2> inactiveLeases;
        struct DepthBinding {UINT slot;Ptr<ID3D11ShaderResourceView> original;};
        std::vector<DepthBinding> depthBindings,shadowBindings,screenShadowBindings;
        if(pixel){
            auto name=state.contains("ps")&&state["ps"].is_object()?state["ps"].value("sha256",std::string()):std::string();
            auto program=programs.find(name);
            if(program==programs.end()||!afw_compact_shader::NoteCreation(pixel.Get(),afw_compact_shader::Stage::Pixel,program->second.original)){
                Fail("depth_pixel_identity");return;}
            std::vector<UINT> inputs;
            if(depthOnly_&&!outputs){
                auto found=pixels_.find(pixel.Get());
                if(found==pixels_.end()){
                    const auto& code=program->second.depthOnly;
                    if(code.empty()||!afw_compact_shader::DepthOnlyCompatible(program->second.original,code)){
                        Fail("depth_slice_abi");return;}
                    Pixel value;value.native=pixel;Ptr<ID3D11Device> device;c->GetDevice(&device);
                    if(FAILED(device->CreatePixelShader(code.data(),code.size(),nullptr,&value.slice))){Fail("depth_slice_creation");return;}
                    Ptr<ID3D11ShaderReflection> reflection;
                    if(!afw_compact_shader::Reflection(code,afw_compact_shader::Stage::Pixel,reflection)){Fail("depth_slice_reflection");return;}
                    D3D11_SHADER_DESC sd{};reflection->GetDesc(&sd);
                    for(UINT i=0;i<sd.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};reflection->GetResourceBindingDesc(i,&b);
                        if(b.Type==D3D_SIT_TEXTURE||b.Type==D3D_SIT_TBUFFER||b.Type==D3D_SIT_STRUCTURED||b.Type==D3D_SIT_BYTEADDRESS)
                            for(UINT j=0;j<b.BindCount;++j)value.inputs.push_back(b.BindPoint+j);
                    }
                    found=pixels_.emplace(pixel.Get(),std::move(value)).first;
                }
                selected=found->second.slice;inputs=found->second.inputs;
            }else for(const auto& binding:state["ps"].value("bindings",JSON::array()))
                if(ShaderResourceBinding(binding))inputs.push_back(binding.at("slot"));
            for(UINT slot:inputs){
                if(slot>=128){Fail("depth_pixel_slot");return;}
                Ptr<ID3D11ShaderResourceView> view;c->PSGetShaderResources(slot,1,&view);auto image=Texture(view.Get());
                if(material&&pruneInactiveInputs_&&image&&materialAliases_.contains(image.Get())){
                    const auto target=materialAliases_.at(image.Get());
                    if(!((slot==6&&target==109)||(slot==11&&(target==31||target==33)))){Fail("material_alias_slot");return;}
                    const auto key=std::make_pair(name,slot);auto [it,created]=inactiveInputs_.try_emplace(key);
                    if(created)it->second.PrepareNative(program->second.original,slot);
                    JSON proof;const auto input=name+":"+std::to_string(slot);
                    if(inactiveLeases[slot==6?0:1].TryBegin(c,slot,it->second,reader,proof)){
                        ++prunedInputs_[input];continue;
                    }
                    // Leave the SRV intact. The actual issued-read audit must
                    // retain this dependency until it has a private provider.
                    ++retainedInputs_[input];retainedInputProofs_.try_emplace(input,std::move(proof));
                }
                if(image){D3D11_TEXTURE2D_DESC td{};image->GetDesc(&td);
                    if(td.Width==width_&&td.Height==height_){
                        const auto key=name+":"+std::to_string(slot);
                        if((material||shadow)&&ownedMaterialDepthInputs_&&td.Format==DXGI_FORMAT_R24G8_TYPELESS){
                            if(!depthInputs_.Prepare(c,view.Get(),native_.Get(),images_,Revision(),shadow)){Fail("material_depth_input");return;}
                            depthBindings.push_back({slot,view});++(shadow?shadowDepthInputs_:forward?forwardOwnedInputs_:ownedMaterialInputs_)[key];
                        }else if(material&&ownedShadowMask_&&image.Get()==shadow_.Source()){
                            if(!shadow_.PrepareInput(c,view.Get())){Fail("material_shadow_input");return;}
                            shadowBindings.push_back({slot,view});++materialShadowInputs_[key];
                        }else if(material&&ownedScreenShadows_&&image.Get()==screenShadows_.Source()){
                            if(!screenShadows_.PrepareInput(c,view.Get(),key)){Fail("material_screen_shadow_input");return;}
                            screenShadowBindings.push_back({slot,view});
                        }else if(shadow){Fail("shadow_mask_unowned_screen_input");return;}
                        else ++(forward?forwardNativeInputs_:material?materialInputs_:screenInputs_)[key];
                    }}
            }
            ++(forward?forwardPrograms_:ui?uiPrograms_:waterMask?waterMaskPrograms_:shadow?shadowPrograms_:material?materialPrograms_:pixelDraws_)[name];
        }
        Ptr<ID3D11VertexShader> vertex;Ptr<ID3D11InputLayout> layout;UINT classes=0;
        c->VSGetShader(&vertex,nullptr,&classes);c->IAGetInputLayout(&layout);
        if(!vertex||classes||!layout){Fail("depth_vertex_binding");return;}
        afw_compact_shared::Upload upload;
        if(!SharedUpload(c,false,vs,reader,upload)){Fail("depth_vertex_upload");return;}
        Ptr<ID3D11Device> d;c->GetDevice(&d);const Key key{vertex.Get(),layout.Get()};auto item=prepared_.find(key);
        if(item==prepared_.end()){
            if(prepared_.size()>=128||!afw_compact_shader::NoteCreation(vertex.Get(),afw_compact_shader::Stage::Vertex,vs.original)){
                Fail("depth_vertex_identity");return;}
            std::array<afw_input_layout::Element,32> metadata{};UINT bytes=sizeof(metadata);
            if(FAILED(layout->GetPrivateData(afw_input_layout::Layout,&bytes,metadata.data()))||!bytes||bytes%sizeof(metadata[0])||bytes>sizeof(metadata)){
                Fail("depth_input_metadata");return;}
            std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
            for(UINT i=0;i<bytes/sizeof(metadata[0]);++i){const auto& e=metadata[i];
                if(!memchr(e.semantic,0,sizeof(e.semantic))){Fail("depth_input_semantic");return;}
                elements.push_back({e.semantic,e.index,DXGI_FORMAT(e.format),e.slot,e.offset,D3D11_INPUT_CLASSIFICATION(e.classification),e.step});}
            auto p=std::make_unique<Prepared>(d.Get());p->sequence=eyes_.First();
            if(!p->draw.Prepare(p->bank,d.Get(),vertex.Get(),layout.Get(),elements,vs.original,vs.cameras[0],vs.cameras[1],generation_)||
                !p->dimensions.Prepare(d.Get(),afw_compact_shader::Stage::Vertex,vs.original,UINT(upload.bytes.size()))||
                !p->bank.BeginEpoch(generation_,std::array{vs.cameras[0].key},eyes_.Mask())){Fail("depth_prepare");return;}
            item=prepared_.emplace(key,std::move(p)).first;
        }
        RasterRestore restore(c);
        if(restore.nv!=1||restore.vp[0].TopLeftX||restore.vp[0].TopLeftY||restore.vp[0].Width!=float(width_)||restore.vp[0].Height!=float(height_)){
            Fail("depth_viewport");return;}
        D3D11_RASTERIZER_DESC rd{};if(restore.raster)restore.raster->GetDesc(&rd);else{
            rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_BACK;rd.DepthClipEnable=TRUE;}
        const bool clipped=rd.ScissorEnable;rd.ScissorEnable=TRUE;Ptr<ID3D11RasterizerState> raster;
        if((clipped&&restore.ns!=1)||FAILED(d->CreateRasterizerState(&rd,&raster))){Fail("depth_scissor");return;}
        auto& p=*item->second;
        for(auto eye:eyes_){
            if(!p.bank.BeginFrame(generation_,p.sequence,eye)){Fail("depth_bank_frame");return;}
            const afw_compact_work::Frame frame{generation_,p.sequence,eye};
            if(!p.dimensions.Begin(c,frame,rootView_.Get(),{rules.width,rules.height},upload)){
                p.bank.EndFrame();Fail("depth_dimensions");return;}
            const afw_compact_work::Extent extent{width_/2,height_,0,afw_compact_work::Storage::CompactScene,generation_};
            auto plan=p.draw.Begin(c,p.bank,extent,eye,{count,command.at("firstInstance")},true);
            if(!plan.valid){p.dimensions.End();p.bank.EndFrame();Fail("depth_instance_plan");return;}
            D3D11_RECT sc{LONG(eye*(width_/2)),0,LONG((eye+1)*(width_/2)),LONG(height_)};
            if(clipped){sc.left=(std::max)(sc.left,restore.sc[0].left);sc.right=(std::max)(sc.left,(std::min)(sc.right,restore.sc[0].right));
                sc.top=std::clamp(restore.sc[0].top,0L,LONG(height_));sc.bottom=(std::max)(sc.top,(std::min)(LONG(height_),restore.sc[0].bottom));}
            std::array<ID3D11RenderTargetView*,8> rt{};
            if(outputs)for(UINT i=0;i<8;++i)rt[i]=(*outputs)[eye][i].Get();
            auto* dsv=shadow?depthViews_.at(D3D11_DSV_READ_ONLY_DEPTH|D3D11_DSV_READ_ONLY_STENCIL)[eye].Get():views_[eye].Get();
            c->OMSetRenderTargets(outputs?8:0,outputs?rt.data():nullptr,dsv);c->RSSetState(raster.Get());
            for(const auto& binding:depthBindings){auto view=depthInputs_.Resolve(binding.original.Get(),eye);c->PSSetShaderResources(binding.slot,1,&view);}
            for(const auto& binding:shadowBindings){auto view=shadow_.Resolve(binding.original.Get(),eye);c->PSSetShaderResources(binding.slot,1,&view);}
            for(const auto& binding:screenShadowBindings){auto view=screenShadows_.Resolve(binding.original.Get(),eye);c->PSSetShaderResources(binding.slot,1,&view);}
            c->PSSetShader(selected.Get(),nullptr,0);
            c->RSSetViewports(1,restore.vp.data());c->RSSetScissorRects(1,&sc);
            {
                FinishedFrameGeometry::Lease retain(playerGeometry_,c,eye,
                    material&&!waterMask&&!ui&&!forward&&command.value("localPlayer",false),vs.cameras[eye].bytes,
                    command.at("count"),plan.compact.instances,restore.vp[0],restore.raster.Get());
                if(kind==2)c->DrawIndexedInstanced(command.at("count"),plan.compact.instances,command.at("start"),command.at("base"),plan.compact.firstInstance);
                else c->DrawInstanced(command.at("count"),plan.compact.instances,command.at("start"),plan.compact.firstInstance);
            }
            for(const auto& binding:depthBindings){auto view=binding.original.Get();c->PSSetShaderResources(binding.slot,1,&view);}
            for(const auto& binding:shadowBindings){auto view=binding.original.Get();c->PSSetShaderResources(binding.slot,1,&view);}
            for(const auto& binding:screenShadowBindings){auto view=binding.original.Get();c->PSSetShaderResources(binding.slot,1,&view);}
            p.draw.End();p.dimensions.End();if(!p.bank.EndFrame()){Fail("depth_bank_end");return;}p.sequence+=eyes_.Size()==2?1:2;
            instances_+=plan.compact.instances;
        }
        if(shadow)shadow_.Commit();else {++draws_;++(writesDepth?depthWritingDraws_:depthReadOnlyDraws_);}
        if(material&&!waterMask&&!ui&&!forward)++materialDraws_;if(waterMask)++waterMaskDraws_;if(ui)++uiDraws_;if(forward)++forwardDraws_;
    }
    ID3D11DepthStencilView* Get(UINT eye)const{return ready_&&failure_.empty()&&eyes_.Contains(eye)?views_[eye].Get():nullptr;}
    ID3D11Texture2D* Source()const{return native_.Get();}
    ID3D11Texture2D* Image(UINT eye)const{return Get(eye)?images_[eye].Get():nullptr;}
    bool SharedAtlas()const{return sharedAtlas_;}
    JSON ScreenShadowReport()const{return screenShadows_.Report();}
    uint64_t ScreenWriteSerial(ID3D11Resource* resource)const{return !Failed()&&ownedScreenShadows_&&resource==screenShadows_.Source()?screenShadows_.WriteSerial():0;}
    JSON FlushScreenShadowAudit(ID3D11DeviceContext* c,bool imageComparisons=true){return screenShadows_.FinishAudit(c,imageComparisons);}
    JSON CompareScreenShadows(ID3D11DeviceContext* c)const{return screenShadows_.Compare(c);}
    uint64_t Revision()const{return (uint64_t(clears_)<<32)|depthWritingDraws_;}
    JSON ShadowReport()const{auto r=shadow_.Report();r["programs"]=shadowPrograms_;r["depthInputBindings"]=shadowDepthInputs_;r["materialInputBindings"]=materialShadowInputs_;return r;}
    ID3D11Texture2D* ShadowSource()const{return ownedShadowMask_?shadow_.Source():nullptr;}
    ID3D11Texture2D* ShadowImage(UINT eye)const{return !Failed()&&ownedShadowMask_?shadow_.Image(eye):nullptr;}
    bool SharedShadowAtlas()const{return ownedShadowMask_&&shadow_.SharedAtlas();}
    uint64_t ShadowRevision()const{return !Failed()&&ownedShadowMask_?shadow_.Revision():0;}
    bool IsShadowOutput(ID3D11DeviceContext* c)const{return ownedShadowMask_&&shadow_.IsOutput(c);}
    JSON CompareShadow(ID3D11DeviceContext* c)const{return shadow_.Compare(c);}
    bool Failed()const{return !failure_.empty();}
    UINT MaterialDrawCount()const{return materialDraws_;}
    UINT UIDrawCount()const{return uiDraws_;}
    UINT ForwardDrawCount()const{return forwardDraws_;}
    JSON Report()const{return {{"ready",ready_&&failure_.empty()},{"failure",failure_},{"failureContext",failureContext_},{"clears",clears_},{"draws",draws_},
        {"depthWritingDraws",depthWritingDraws_},{"depthReadOnlyDraws",depthReadOnlyDraws_},
        {"depthRevision",Revision()},{"depthRevisionPolicy","possible_depth_or_stencil_write"},
        {"activeEyeMask",eyes_.Mask()},{"sharedDepthAtlas",sharedAtlas_},{"mainDepthAllocations",images_[0]?(sharedAtlas_?1:2):0},
        {"mainDepthBytes",images_[0]?uint64_t(width_)*height_*4*(sharedAtlas_?1:2):0},{"depthClearCalls",clearCalls_},
        {"cameraInstances",instances_},{"nativeDepthImports",0},{"rasterAddressWidth",width_},{"activeEyeWidth",width_/2},
        {"nativeScreenInputBindings",screenInputs_},{"pixelPrograms",pixelDraws_},{"depthOnlyShaders",depthOnly_},
        {"materialDraws",materialDraws_},{"materialPrograms",materialPrograms_},{"materialNativeScreenInputBindings",materialInputs_},
        {"waterMaskDraws",waterMaskDraws_},{"waterMaskPrograms",waterMaskPrograms_},
        {"uiDraws",uiDraws_},{"uiPrograms",uiPrograms_},
        {"forwardDraws",forwardDraws_},{"forwardPrograms",forwardPrograms_},
        {"prunedInactiveMaterialInputs",prunedInputs_},
        {"retainedNativeMaterialInputs",retainedInputs_},{"retainedNativeMaterialInputProofs",retainedInputProofs_},
        {"forwardOwnedDepthInputBindings",forwardOwnedInputs_},{"forwardNativeScreenInputBindings",forwardNativeInputs_},
        {"ownedScreenShadows",ownedScreenShadows_},{"screenShadows",ScreenShadowReport()},{"ownedShadowMask",ownedShadowMask_},{"shadowMask",ShadowReport()},{"ownedMaterialDepthInputs",ownedMaterialDepthInputs_},{"materialOwnedDepthInputBindings",ownedMaterialInputs_},{"materialDepthInputs",depthInputs_.Report()},
        {"hardwareDepth",true},{"performanceMeasured",false}};}
    JSON Compare(ID3D11DeviceContext* c)const{
        JSON result=JSON::array();if(!Get(eyes_.First()))return result;Ptr<ID3D11Device> d;c->GetDevice(&d);
        D3D11_TEXTURE2D_DESC desc{};native_->GetDesc(&desc);desc.Width/=2;desc.BindFlags=desc.MiscFlags=desc.CPUAccessFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
        for(auto eye:eyes_){Ptr<ID3D11Texture2D> a,b;
            if(FAILED(d->CreateTexture2D(&desc,nullptr,&a))||FAILED(d->CreateTexture2D(&desc,nullptr,&b))||
                !Crop(c,native_.Get(),a.Get(),eye)||!Crop(c,images_[eye].Get(),b.Get(),eye)){
                result.push_back({{"eye",eye},{"available",false}});continue;}
            result.push_back({{"eye",eye},{"comparison",SceneComparison::Compare(c,a.Get(),b.Get())}});
        }return result;
    }
};
}
