#pragma once
#include "AFWCompactDepthStream.h"
// The engine headers expose Windows min/max macros in the DLL translation
// unit; preserve them while parsing the shared CPU dispatch helper.
#pragma push_macro("min")
#pragma push_macro("max")
#undef min
#undef max
#include "AFWCompactShadowDispatch.h"
#pragma pop_macro("max")
#pragma pop_macro("min")

namespace afw_compact_trial {
// Source-verified LEFT/RIGHT Bend programs already enforce disjoint eye
// reads/writes. Keep their arithmetic, constants and dispatches unchanged;
// substitute only independently produced depth and independently cleared R8.
class NativeScreenShadows {
public:
    struct Program {UINT eye=0;std::vector<uint8_t> code;};
    using Programs=std::map<std::string,Program>;
private:
    UINT width_=0,height_=0,clears_=0,reads_=0,clearCalls_=0;
    uint64_t allocationBytes_=0;
    bool sharedAtlas_=false;
    afw_compact_work::Eyes eyes_;
    std::array<UINT,2> dispatches_{};
    Ptr<ID3D11Texture2D> source_;
    std::array<Ptr<ID3D11Texture2D>,2> images_;
    std::array<Ptr<ID3D11UnorderedAccessView>,2> outputs_;
    std::map<ID3D11ShaderResourceView*,std::array<Ptr<ID3D11ShaderResourceView>,2>> inputs_;
    std::vector<Ptr<ID3D11ShaderResourceView>> identities_;
    std::map<std::string,UINT> programs_,materialInputs_;
    std::string failure_;
    bool audit_=false,materialControl_=false;
    UINT controlReads_=0;
    uint64_t auditBytes_=0;
    std::array<UINT,2> auditCounts_{};
    Ptr<ID3D11Texture2D> repeatA_,repeatB_;
    JSON pendingAudit_;
    static JSON CompareEye(ID3D11DeviceContext* c,ID3D11Texture2D* a,ID3D11Texture2D* b,UINT eye){
        if(!a||!b)return {{"available",false}};
        D3D11_TEXTURE2D_DESC td{};a->GetDesc(&td);td.Width/=2;
        td.BindFlags=td.MiscFlags=td.CPUAccessFlags=0;td.Usage=D3D11_USAGE_DEFAULT;
        Ptr<ID3D11Device> d;c->GetDevice(&d);Ptr<ID3D11Texture2D> x,y;
        if(FAILED(d->CreateTexture2D(&td,nullptr,&x))||FAILED(d->CreateTexture2D(&td,nullptr,&y))||
           !Crop(c,a,x.Get(),eye)||!Crop(c,b,y.Get(),eye))return {{"available",false}};
        return SceneComparison::Compare(c,x.Get(),y.Get());
    }
    bool Fail(const char* why){if(failure_.empty())failure_=why;return false;}
    bool Allocate(ID3D11DeviceContext* c,ID3D11UnorderedAccessView* view){
        auto texture=Texture(view);if(!texture)return Fail("screen_shadow_output_type");
        D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);
        D3D11_UNORDERED_ACCESS_VIEW_DESC vd{};view->GetDesc(&vd);
        if(td.Width!=width_||td.Height!=height_||td.Format!=DXGI_FORMAT_R8_UNORM||td.MipLevels!=1||
           td.ArraySize!=1||td.SampleDesc.Count!=1||td.SampleDesc.Quality||vd.Format!=DXGI_FORMAT_R8_UNORM||
           vd.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D||vd.Texture2D.MipSlice)return Fail("screen_shadow_descriptor");
        if(source_)return source_==texture||Fail("screen_shadow_multiple_sources");
        source_=texture;td.BindFlags=D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE;
        td.Usage=D3D11_USAGE_DEFAULT;td.CPUAccessFlags=td.MiscFlags=0;
        Ptr<ID3D11Device> d;c->GetDevice(&d);
        for(UINT eye=0;eye<(sharedAtlas_?1u:2u);++eye)if(FAILED(d->CreateTexture2D(&td,nullptr,&images_[eye]))||
            FAILED(d->CreateUnorderedAccessView(images_[eye].Get(),&vd,&outputs_[eye])))return Fail("screen_shadow_allocation");
        if(sharedAtlas_){images_[1]=images_[0];outputs_[1]=outputs_[0];}
        allocationBytes_=uint64_t(td.Width)*td.Height*(sharedAtlas_?1:2);
        return true;
    }
public:
    void Begin(UINT width,UINT height,bool audit=false,bool materialControl=false,bool sharedAtlas=false,afw_compact_work::Eyes eyes={}){
        *this=NativeScreenShadows();eyes_=eyes;width_=width;height_=height;audit_=audit;materialControl_=materialControl;sharedAtlas_=sharedAtlas;
        if(!eyes_.Valid()||(eyes_.Size()!=2&&(!sharedAtlas||materialControl)))Fail("screen_shadow_eye_domain");
        if(materialControl&&!audit)Fail("screen_shadow_control_requires_audit");
    }
    // A bounded diagnostic. Repeat outputs are never consumed by rendering.
    // Finish after the original dispatch, before another command or mutation.
    JSON FinishAudit(ID3D11DeviceContext* c,bool imageComparisons=true){
        if(pendingAudit_.is_null())return nullptr;
        auto result=std::move(pendingAudit_);pendingAudit_=nullptr;
        const UINT eye=result.at("eye");
        if(repeatA_){
            if(imageComparisons){
                result["repeatA_vs_repeatB"]=CompareEye(c,repeatA_.Get(),repeatB_.Get(),eye);
                result["native_vs_repeatA"]=CompareEye(c,source_.Get(),repeatA_.Get(),eye);
            }
            repeatA_.Reset();repeatB_.Reset();
        }
        result["imageComparisons"]=imageComparisons;
        return result;
    }
    bool Failed()const{return !failure_.empty();}
    ID3D11Texture2D* Source()const{return source_.Get();}
    uint64_t WriteSerial()const{return Failed()?0:uint64_t(dispatches_[0])+dispatches_[1];}
    bool Operation(ID3D11DeviceContext* c,const afw_native_resource::Operation& op){
        if(Failed())return false;using K=afw_native_resource::Kind;
        Ptr<ID3D11Resource> target=op.destination;if(op.view)op.view->GetResource(&target);
        if(op.kind==K::ClearFloat&&op.view){
            auto t=Texture(op.view);if(t){D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);
                if(td.Width==width_&&td.Height==height_&&td.Format==DXGI_FORMAT_R8_UNORM){
                    Ptr<ID3D11UnorderedAccessView> view;if(FAILED(op.view->QueryInterface(IID_PPV_ARGS(&view)))||!op.data)
                        return Fail("screen_shadow_clear_view");
                    if(!Allocate(c,view.Get()))return false;
                    for(UINT eye=0;eye<(sharedAtlas_?1u:2u);++eye){
                        c->ClearUnorderedAccessViewFloat(outputs_[eye].Get(),static_cast<const float*>(op.data));++clearCalls_;}
                    ++clears_;dispatches_={};return true;
                }}}
        if(target&&target==source_&&op.kind!=K::Unmap&&!(op.kind==K::Map&&op.map==D3D11_MAP_READ))
            return Fail("screen_shadow_external_write");
        return true;
    }
    template<class PrepareDepth,class ResolveDepth>
    bool Dispatch(ID3D11DeviceContext* c,const Programs& contracts,const JSON& state,const JSON& command,
                  const UploadReader& reader,PrepareDepth prepareDepth,ResolveDepth resolveDepth){
        if(Failed())return false;
        const auto name=state.contains("cs")&&state["cs"].is_object()?state["cs"].value("sha256",std::string()):std::string();
        const auto it=contracts.find(name);
        Ptr<ID3D11UnorderedAccessView> output;c->CSGetUnorderedAccessViews(0,1,&output);
        if(it==contracts.end()){
            for(UINT slot=0;slot<8&&source_;++slot){Ptr<ID3D11UnorderedAccessView> v;c->CSGetUnorderedAccessViews(slot,1,&v);
                if(Texture(v.Get())==source_)return Fail("screen_shadow_unknown_writer");}
            return true;
        }
        if(it->second.eye>1)return Fail("screen_shadow_eye");
        if(!eyes_.Contains(it->second.eye))return true;
        if(!clears_||!output||Texture(output.Get())!=source_)return Fail("screen_shadow_before_clear");
        if(command.value("kind",std::string())!="Dispatch"||!command.contains("groups")||command["groups"].size()!=3||
           afw_native_mirror::QueryGuard::Inspect(c).Blocked())return Fail("screen_shadow_dispatch_contract");
        Ptr<ID3D11Predicate> predicate;c->GetPredication(&predicate,nullptr);if(predicate)return Fail("screen_shadow_predication");
        Ptr<ID3D11ComputeShader> shader;UINT classes=0;c->CSGetShader(&shader,nullptr,&classes);
        if(!shader||classes||!afw_compact_shader::NoteCreation(shader.Get(),afw_compact_shader::Stage::Compute,it->second.code))
            return Fail("screen_shadow_program_identity");
        Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
        if(c1)c1->CSGetConstantBuffers1(1,1,&cb,&first,&count);else c->CSGetConstantBuffers(1,1,&cb);
        const auto data=cb?reader(cb.Get()):nullptr;
        if(!data||data->size()!=128||first||count<8)return Fail("screen_shadow_constants");
        afw_compact_shadow::Constants constants{};memcpy(constants.data(),data->data(),constants.size());
        const std::array<UINT,3> groups=command["groups"].get<std::array<UINT,3>>();
        if(!afw_compact_shadow::Near(afw_compact_shadow::Read<float>(constants,32),2.f/width_)||
           !afw_compact_shadow::Near(afw_compact_shadow::Read<float>(constants,36),1.f/height_)||
           !afw_compact_shadow::MatchesNativeCommand(constants,{width_/2,height_},groups))return Fail("screen_shadow_native_coordinates");
        Ptr<ID3D11ShaderResourceView> input;c->CSGetShaderResources(0,1,&input);
        if(!input||!prepareDepth(input.Get()))return Fail("screen_shadow_owned_depth");
        auto replacement=resolveDepth(input.Get(),it->second.eye);if(!replacement)return Fail("screen_shadow_depth_view");
        if(audit_){
            const UINT eye=it->second.eye;
            if(!pendingAudit_.is_null()||auditCounts_[eye]>=6)return Fail("screen_shadow_audit_sequence");
            const bool repeats=auditCounts_[eye]==0;
            const uint64_t cost=uint64_t(width_)*height_*(4+(repeats?2:0));
            if(cost>2ull*1024*1024*1024-auditBytes_)return Fail("screen_shadow_audit_budget");
            auditBytes_+=cost;
            pendingAudit_={{"eye",eye},{"shader",name},{"groups",groups},{"ordinal",auditCounts_[eye]++},
                {"depth",CompareEye(c,Texture(input.Get()).Get(),Texture(replacement).Get(),eye)},
                {"repeats",repeats},{"resultsUsedForRendering",false}};
            if(repeats){
                Ptr<ID3D11Device> d;c->GetDevice(&d);D3D11_TEXTURE2D_DESC td{};source_->GetDesc(&td);
                D3D11_UNORDERED_ACCESS_VIEW_DESC vd{};output->GetDesc(&vd);
                std::array<Ptr<ID3D11UnorderedAccessView>,2> views;
                std::array<Ptr<ID3D11Texture2D>*,2> repeatTextures{&repeatA_,&repeatB_};
                for(UINT i=0;i<2;++i)if(FAILED(d->CreateTexture2D(&td,nullptr,repeatTextures[i]->GetAddressOf()))||
                    FAILED(d->CreateUnorderedAccessView(repeatTextures[i]->Get(),&vd,&views[i])))return Fail("screen_shadow_audit_allocation");
                for(UINT i=0;i<2;++i){
                    // Native pre-write contents and all native inputs are held
                    // identical. These copies are diagnostic evidence only.
                    c->CopyResource(repeatTextures[i]->Get(),source_.Get());auto target=views[i].Get();
                    c->CSSetUnorderedAccessViews(0,1,&target,nullptr);c->Dispatch(groups[0],groups[1],groups[2]);
                }
                auto target=output.Get();c->CSSetUnorderedAccessViews(0,1,&target,nullptr);
            }
        }
        auto destination=outputs_[it->second.eye].Get();
        c->CSSetShaderResources(0,1,&replacement);c->CSSetUnorderedAccessViews(0,1,&destination,nullptr);
        c->Dispatch(groups[0],groups[1],groups[2]);
        destination=output.Get();replacement=input.Get();
        c->CSSetUnorderedAccessViews(0,1,&destination,nullptr);c->CSSetShaderResources(0,1,&replacement);
        ++dispatches_[it->second.eye];++programs_[name];return true;
    }
    bool PrepareInput(ID3D11DeviceContext* c,ID3D11ShaderResourceView* view,const std::string& binding){
        if(Failed()||!clears_||!eyes_.All([&](auto e){return dispatches_[e]>0;})||!view||Texture(view)!=source_)return Fail("screen_shadow_material_before_producer");
        if(!inputs_.contains(view)){
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{};view->GetDesc(&vd);
            if(inputs_.size()>=8||vd.Format!=DXGI_FORMAT_R8_UNORM||vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
               vd.Texture2D.MostDetailedMip||vd.Texture2D.MipLevels!=1)return Fail("screen_shadow_material_descriptor");
            Ptr<ID3D11Device> d;c->GetDevice(&d);std::array<Ptr<ID3D11ShaderResourceView>,2> eyes;
            for(UINT eye=0;eye<(sharedAtlas_?1u:2u);++eye)if(FAILED(d->CreateShaderResourceView(images_[eye].Get(),&vd,&eyes[eye])))return Fail("screen_shadow_material_allocation");
            if(sharedAtlas_)eyes[1]=eyes[0];
            inputs_.emplace(view,std::move(eyes));identities_.emplace_back(view);
        }++reads_;++materialInputs_[binding];if(materialControl_)++controlReads_;return true;
    }
    ID3D11ShaderResourceView* Resolve(ID3D11ShaderResourceView* view,UINT eye)const{
        const auto it=inputs_.find(view);return !Failed()&&eyes_.Contains(eye)&&it!=inputs_.end()?
            (materialControl_?view:it->second[eye].Get()):nullptr;
    }
    JSON Report()const{return {{"failure",failure_},{"clears",clears_},{"dispatches",dispatches_},{"programs",programs_},
        {"activeEyeMask",eyes_.Mask()},{"sharedAtlas",sharedAtlas_},{"physicalImages",images_[0]?(sharedAtlas_?1:2):0},{"allocationBytes",allocationBytes_},{"clearCalls",clearCalls_},
        {"materialReads",reads_},{"materialInputBindings",materialInputs_},{"nativeColorSeeds",0},{"originalComputeShader",true},
        {"auditEnabled",audit_},{"auditReadbackBytes",auditBytes_},{"auditDispatches",auditCounts_},
        {"diagnosticNativeMaterialControl",materialControl_},{"nativeMaterialControlReads",controlReads_}};}
    JSON Compare(ID3D11DeviceContext* c)const{
        JSON result=JSON::array();if(Failed()||!source_||!eyes_.All([&](auto e){return dispatches_[e]>0;}))return result;
        Ptr<ID3D11Device> d;c->GetDevice(&d);D3D11_TEXTURE2D_DESC td{};source_->GetDesc(&td);
        td.Width/=2;td.BindFlags=td.MiscFlags=td.CPUAccessFlags=0;td.Usage=D3D11_USAGE_DEFAULT;
        for(auto eye:eyes_){Ptr<ID3D11Texture2D> a,b;
            if(FAILED(d->CreateTexture2D(&td,nullptr,&a))||FAILED(d->CreateTexture2D(&td,nullptr,&b))||
               !Crop(c,source_.Get(),a.Get(),eye)||!Crop(c,images_[eye].Get(),b.Get(),eye))result.push_back({{"eye",eye},{"available",false}});
            else result.push_back({{"eye",eye},{"comparison",SceneComparison::Compare(c,a.Get(),b.Get())}});
        }return result;
    }
};
}
