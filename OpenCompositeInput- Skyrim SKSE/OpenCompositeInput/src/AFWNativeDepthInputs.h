#pragma once
#include "AFWCompactDepthStream.h"

namespace afw_compact_trial {
// Preserve native-address depth-copy timing without importing native pixels.
// These SRV-only snapshots are fed exclusively by the independent raster owner.
// Qualified read-only root consumers can instead borrow that owner's SRV.
class NativeDepthInputs {
    struct Snapshot {
        Ptr<ID3D11Texture2D> identity;
        std::array<Ptr<ID3D11Texture2D>,2> images;
        uint64_t revision=0;
        uint64_t imageBytes=0;
        bool awaitingProducer=false,sharedAtlas=false;
    };
    struct View {
        Ptr<ID3D11ShaderResourceView> identity;
        std::array<Ptr<ID3D11ShaderResourceView>,2> eyes;
        ID3D11Resource* source=nullptr;
        bool borrowedRoot=false;
    };
    std::map<ID3D11Resource*,Snapshot> snapshots_;
    std::map<ID3D11ShaderResourceView*,View> views_;
    std::string failure_;
    UINT copies_=0,rootRefreshes_=0,reads_=0,deferredCopies_=0,resolvedDeferredCopies_=0;
    UINT textureCopies_=0;
    UINT reusedCopies_=0;
    UINT borrowedRootReads_=0;
    uint64_t allocationBytes_=0,copiedBytes_=0;
    bool Fail(const char* reason){if(failure_.empty())failure_=reason;return false;}
    Snapshot* Store(ID3D11DeviceContext* c,ID3D11Texture2D* identity,ID3D11Texture2D* root,bool sharedAtlas,bool allocate=true){
        auto item=snapshots_.find(identity);
        if(item!=snapshots_.end()&&item->second.sharedAtlas!=sharedAtlas){Fail("input_depth_layout_changed");return nullptr;}
        if(item!=snapshots_.end()&&(!allocate||item->second.images[0]))return &item->second;
        D3D11_TEXTURE2D_DESC actual{},expected{};identity->GetDesc(&actual);root->GetDesc(&expected);
        if(actual.Width!=expected.Width||actual.Height!=expected.Height||actual.Format!=expected.Format||
           actual.MipLevels!=1||actual.ArraySize!=1||actual.SampleDesc.Count!=1||actual.SampleDesc.Quality){
            Fail("input_depth_copy_extent");return nullptr;}
        if(item==snapshots_.end()){
            if(snapshots_.size()>=8){Fail("input_depth_copy_budget");return nullptr;}
            Snapshot value;value.identity=identity;value.sharedAtlas=sharedAtlas;
            item=snapshots_.emplace(identity,std::move(value)).first;
        }
        if(!allocate)return &item->second;
        actual.BindFlags=D3D11_BIND_SHADER_RESOURCE;actual.Usage=D3D11_USAGE_DEFAULT;actual.MiscFlags=actual.CPUAccessFlags=0;
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        auto& snapshot=item->second;snapshot.imageBytes=uint64_t(actual.Width)*actual.Height*4;
        for(UINT eye=0;eye<(sharedAtlas?1u:2u);++eye)if(FAILED(device->CreateTexture2D(&actual,nullptr,&snapshot.images[eye]))){
            Fail("input_depth_copy_allocation");return nullptr;}
        if(sharedAtlas)snapshot.images[1]=snapshot.images[0];
        allocationBytes_+=snapshot.imageBytes*(sharedAtlas?1:2);
        return &item->second;
    }
    bool CopySnapshot(ID3D11DeviceContext* c,Snapshot& target,const std::array<Ptr<ID3D11Texture2D>,2>& source){
        if(!source[0]||!source[1]||target.sharedAtlas!=(source[0]==source[1]))return Fail("input_depth_source_layout");
        for(UINT eye=0;eye<(target.sharedAtlas?1u:2u);++eye){
            c->CopyResource(target.images[eye].Get(),source[eye].Get());++textureCopies_;copiedBytes_+=target.imageBytes;
        }return true;
    }
public:
    void Reset(){snapshots_.clear();views_.clear();failure_.clear();copies_=rootRefreshes_=reads_=deferredCopies_=resolvedDeferredCopies_=textureCopies_=reusedCopies_=borrowedRootReads_=0;allocationBytes_=copiedBytes_=0;}
    bool Failed()const{return !failure_.empty();}
    // The caller invokes this BEFORE the native copy. A later change to the
    // raster owner must not change an earlier shader-visible depth snapshot.
    void Operation(ID3D11DeviceContext* c,const afw_native_resource::Operation& op,
                   ID3D11Texture2D* root,const std::array<Ptr<ID3D11Texture2D>,2>& owned,uint64_t revision,bool ready){
        if(Failed()||!root)return;
        using K=afw_native_resource::Kind;
        Ptr<ID3D11Resource> destination=op.destination;if(op.view)op.view->GetResource(&destination);
        if(!destination||destination.Get()==root)return;
        if(op.kind==K::Unmap||(op.kind==K::Map&&op.map==D3D11_MAP_READ))return;
        auto source=snapshots_.find(op.source);
        const bool fromRoot=op.source==root,fromCopy=source!=snapshots_.end();
        if(!fromRoot&&!fromCopy){
            if(snapshots_.contains(destination.Get()))Fail("input_depth_external_write");
            return;
        }
        if(op.kind!=K::Copy){Fail("input_depth_copy_operation");return;}
        if(destination.Get()==op.source){Fail("input_depth_self_copy");return;}
        Ptr<ID3D11Texture2D> identity;if(FAILED(destination.As(&identity))){Fail("input_depth_copy_type");return;}
        const bool sharedAtlas=fromRoot?(owned[0]&&owned[0]==owned[1]):source->second.sharedAtlas;
        if((fromRoot&&(!ready||!revision))||(!fromRoot&&!source->second.revision)){
            // Skyrim copies last frame's root before this frame's clear. That
            // copy is not owned, but a later complete copy may replace it before
            // any material reads it. Keep it unreadable until that replacement;
            // never import native history or preserve a stale valid revision.
            auto* target=Store(c,identity.Get(),root,sharedAtlas,false);if(!target)return;
            target->revision=0;target->awaitingProducer=true;++deferredCopies_;return;
        }
        if(fromRoot&&(owned[0].Get()==root||owned[1].Get()==root)){Fail("input_depth_native_source");return;}
        auto* target=Store(c,identity.Get(),root,sharedAtlas);if(!target)return;
        const auto& sourceImages=fromRoot?owned:source->second.images;
        if(!sourceImages[0]||!sourceImages[1]||target->sharedAtlas!=(sourceImages[0]==sourceImages[1])){
            Fail("input_depth_source_layout");return;}
        const auto sourceRevision=fromRoot?revision:source->second.revision;
        // All snapshots share this owner's revision domain. A repeated copy
        // of the same version cannot change an already initialized target.
        if(!target->awaitingProducer&&target->revision==sourceRevision){++copies_;++reusedCopies_;return;}
        if(!CopySnapshot(c,*target,sourceImages))return;
        if(target->awaitingProducer){++resolvedDeferredCopies_;target->awaitingProducer=false;}
        target->revision=sourceRevision;++copies_;
    }
    bool Prepare(ID3D11DeviceContext* c,ID3D11ShaderResourceView* view,ID3D11Texture2D* root,
                 const std::array<Ptr<ID3D11Texture2D>,2>& owned,uint64_t revision,bool borrowRoot=false){
        if(Failed()||!view||!root)return false;
        auto identity=Texture(view);if(!identity)return Fail("input_depth_view_type");
        const bool borrowed=borrowRoot&&identity.Get()==root;
        auto item=snapshots_.find(identity.Get());
        if(identity.Get()==root){
            if(!revision)return Fail("input_depth_before_producer");
            if(!owned[0]||!owned[1]||owned[0].Get()==root||owned[1].Get()==root)return Fail("input_depth_native_source");
            auto* s=Store(c,root,root,owned[0]==owned[1],!borrowed);if(!s)return false;
            if(borrowed){
                D3D11_TEXTURE2D_DESC expected{};root->GetDesc(&expected);
                Ptr<ID3D11DepthStencilView> bound;c->OMGetRenderTargets(0,nullptr,&bound);
                for(const auto& image:owned){
                    D3D11_TEXTURE2D_DESC actual{};image->GetDesc(&actual);
                    if(actual.Width!=expected.Width||actual.Height!=expected.Height||actual.Format!=expected.Format||
                       actual.MipLevels!=1||actual.ArraySize!=1||actual.SampleDesc.Count!=1||actual.SampleDesc.Quality||
                       !(actual.BindFlags&D3D11_BIND_SHADER_RESOURCE))return Fail("input_depth_borrow_descriptor");
                    if(bound&&Texture(bound.Get())==image){
                        D3D11_DEPTH_STENCIL_VIEW_DESC binding{};bound->GetDesc(&binding);
                        D3D11_SHADER_RESOURCE_VIEW_DESC input{};view->GetDesc(&input);
                        const UINT readonly=input.Format==DXGI_FORMAT_X24_TYPELESS_G8_UINT?
                            D3D11_DSV_READ_ONLY_STENCIL:D3D11_DSV_READ_ONLY_DEPTH;
                        if(!(binding.Flags&readonly))return Fail("input_depth_borrow_writable_binding");
                    }
                }
            }else if(s->revision!=revision){
                if(!CopySnapshot(c,*s,owned))return false;
                s->revision=revision;++rootRefreshes_;
            }
            item=snapshots_.find(root);
        }
        if(item==snapshots_.end())return Fail("input_depth_unowned_source");
        if(!borrowed&&!item->second.revision)return Fail("input_depth_before_producer");
        if(auto previous=views_.find(view);previous!=views_.end()&&
           (previous->second.borrowedRoot!=borrowed||(borrowed&&
            (Texture(previous->second.eyes[0].Get())!=owned[0]||Texture(previous->second.eyes[1].Get())!=owned[1]))))views_.erase(previous);
        if(!views_.contains(view)){
            if(views_.size()>=32)return Fail("input_depth_view_budget");
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};view->GetDesc(&desc);
            if(desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||desc.Texture2D.MostDetailedMip||desc.Texture2D.MipLevels!=1||
               (desc.Format!=DXGI_FORMAT_R24_UNORM_X8_TYPELESS&&desc.Format!=DXGI_FORMAT_X24_TYPELESS_G8_UINT))
                return Fail("input_depth_view_descriptor");
            Ptr<ID3D11Device> device;c->GetDevice(&device);View value;value.identity=view;value.source=identity.Get();value.borrowedRoot=borrowed;
            const auto& images=borrowed?owned:item->second.images;
            for(UINT eye=0;eye<(item->second.sharedAtlas?1u:2u);++eye)if(FAILED(device->CreateShaderResourceView(images[eye].Get(),&desc,&value.eyes[eye])))
                return Fail("input_depth_view_allocation");
            if(item->second.sharedAtlas)value.eyes[1]=value.eyes[0];
            views_.emplace(view,std::move(value));
        }
        ++reads_;if(borrowed)++borrowedRootReads_;return true;
    }
    ID3D11ShaderResourceView* Resolve(ID3D11ShaderResourceView* view,UINT eye)const{
        auto i=views_.find(view);if(Failed()||eye>=2||i==views_.end())return nullptr;
        if(i->second.borrowedRoot)return i->second.eyes[eye].Get();
        auto source=snapshots_.find(i->second.source);
        return source!=snapshots_.end()&&source->second.revision?i->second.eyes[eye].Get():nullptr;
    }
    JSON Report()const{
        UINT allocated=0,shared=0,images=0;
        for(const auto& [identity,s]:snapshots_)if(s.images[0]){++allocated;shared+=s.sharedAtlas;images+=s.sharedAtlas?1:2;}
        return {{"failure",failure_},{"copyEvents",copies_},{"rootRefreshes",rootRefreshes_},
        {"borrowedRootReads",borrowedRootReads_},{"rootReadPolicy","qualified_readonly_borrow"},
        {"reusedCopyEvents",reusedCopies_},{"copyReusePolicy","same_owned_depth_revision"},
        {"deferredCopies",deferredCopies_},{"resolvedDeferredCopies",resolvedDeferredCopies_},
        {"pendingCopies",std::count_if(snapshots_.begin(),snapshots_.end(),[](const auto& item){return item.second.awaitingProducer;})},
        {"reads",reads_},{"snapshots",snapshots_.size()},{"views",views_.size()},
        {"allocatedSnapshots",allocated},{"sharedSnapshots",shared},{"physicalImages",images},
        {"allocationBytes",allocationBytes_},{"textureCopies",textureCopies_},{"copiedBytes",copiedBytes_},
        {"nativeDepthImports",0},{"performanceMeasured",false}};}
};
}
