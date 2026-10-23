#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>

namespace afw_engine {
// A scene controller owns only its active accumulator. Other world helpers
// must keep the existing qualified-eye path; selecting the scene policy for
// the frame is not evidence that it encloses the current draw.
inline bool SceneOwnsHelper(bool scenePolicy,bool active){return scenePolicy&&active;}
// In scene mode helper entry is only an observation boundary. The legacy
// wrapper uses the same flag only while its actual EyeScope is installed.
inline bool LegacyHelperMono(bool scenePolicy,bool active,bool inHelper){return inHelper&&!SceneOwnsHelper(scenePolicy,active);}
// A lease on native renderer state, shared by ALL engine draw helpers. Shader
// qualification happens after the existing CS state-update chain has selected
// its actual shaders. Changing mono also dirties native input-layout selection:
// instanced meshes require a mono layout, not just a smaller instance count.
class SceneEye {
    template<class T> using Com=Microsoft::WRL::ComPtr<T>;
    ID3D11DeviceContext* context_=nullptr;
    bool* stereo_=nullptr;
    uint8_t* cached_=nullptr;
    uint32_t* dirty_=nullptr;
    ID3D11Buffer* selected_=nullptr;
    UINT slot_=7;
    Com<ID3D11Buffer> savedVS_,savedPS_;
    bool candidate_=false,mono_=false,qualified_=false,entryStereo_=true;
    uint64_t serial_=0,recorded_=0;
    void RestoreBindings() {
        Com<ID3D11Buffer> vs,ps;
        context_->VSGetConstantBuffers(slot_,1,&vs);context_->PSGetConstantBuffers(slot_,1,&ps);
        // A pass can replace b7 while we own a lease. Never overwrite that
        // newer binding with the value saved at the preceding material.
        if(vs.Get()==selected_){auto p=savedVS_.Get();context_->VSSetConstantBuffers(slot_,1,&p);}
        if(ps.Get()==selected_){auto p=savedPS_.Get();context_->PSSetConstantBuffers(slot_,1,&p);}
        savedVS_.Reset();savedPS_.Reset();
    }
    void Bind() {
        Com<ID3D11Buffer> vs,ps;
        context_->VSGetConstantBuffers(slot_,1,&vs);context_->PSGetConstantBuffers(slot_,1,&ps);
        if(vs.Get()!=selected_){savedVS_=vs;context_->VSSetConstantBuffers(slot_,1,&selected_);}
        if(ps.Get()!=selected_){savedPS_=ps;context_->PSSetConstantBuffers(slot_,1,&selected_);}
    }
public:
    struct Counts {
        uint64_t scopes=0,flushes=0,qualified=0,mono=0,retained=0,transitions=0;
        uint64_t indexed=0,instanced=0,confirmed=0,computeSuspends=0;
        uint64_t bindingRepairs=0,stateFailures=0;
    } counts;
    bool Active()const{return context_!=nullptr;}
    bool Mono()const{return Active()&&mono_;}
    bool Qualified()const{return Active()&&qualified_;}
    bool BindingsCurrent()const {
        if(!Mono())return true;
        Com<ID3D11Buffer> vs,ps;
        context_->VSGetConstantBuffers(slot_,1,&vs);context_->PSGetConstantBuffers(slot_,1,&ps);
        return vs.Get()==selected_&&ps.Get()==selected_;
    }
    // The native/CS refresh runs AFTER AfterFlush when mono/layout changes.
    // Verify its result and re-apply our approved pair's eye binding if that
    // refresh rebound b7. Bind saves newer external buffers for later release.
    bool FinalizeFlush(bool checkBindings=true) {
        if(!Mono())return true;
        if(*stereo_||*cached_!=0){++counts.stateFailures;return false;}
        if(checkBindings&&!BindingsCurrent()){++counts.bindingRepairs;Bind();}
        return true;
    }
    bool Begin(ID3D11DeviceContext* c,bool* stereo,uint8_t* cached,uint32_t* dirty,
        ID3D11Buffer* selected,bool candidate) {
        if(Active()||!c||!stereo||!*stereo||!cached||!dirty||!selected)return false;
        context_=c;stereo_=stereo;cached_=cached;dirty_=dirty;selected_=selected;
        candidate_=candidate;entryStereo_=*stereo;qualified_=mono_=false;slot_=7;
        ++counts.scopes;return true;
    }
    // Return true when native state needs another flush. The caller invokes
    // its original chain with a recursion guard, then verifies shader identity.
    bool AfterFlush(bool eligible,UINT slot=7,bool reduce=true) {
        if(!Active())return false;
        ++serial_;++counts.flushes;
        qualified_=eligible&&(slot==7||slot==9)&&(*stereo_||mono_);
        if(qualified_)++counts.qualified;else ++counts.retained;
        if(candidate_&&qualified_&&reduce){
            ++counts.mono;
            // Grass owns b7/b8. Move the lease, restoring the preceding
            // shader's slot before binding the new pair's reflected contract.
            if(slot_!=slot){if(mono_)RestoreBindings();slot_=slot;}
            Bind();
            const bool changed=*stereo_||*cached_!=0;
            if(!mono_)++counts.transitions;
            mono_=true;*stereo_=false;
            if(changed)*dirty_|=0x400;
            return changed;
        }
        return Release(false);
    }
    bool Release(bool clearQualified=true) {
        if(clearQualified)qualified_=false;
        if(!Mono())return false;
        RestoreBindings();*stereo_=entryStereo_;*dirty_|=0x400;
        mono_=false;++counts.transitions;return true;
    }
    void BeforeCompute() {
        if(Mono()){++counts.computeSuspends;Release();}
        qualified_=false;
    }
    void Record(bool indexed,bool verifyState=false) {
        if(!Active()||recorded_==serial_)return;
        recorded_=serial_;
        if(Mono()){
            if(verifyState&&(*stereo_||*cached_!=0||!BindingsCurrent()))++counts.stateFailures;
            ++counts.confirmed;if(indexed)++counts.indexed;else ++counts.instanced;
        }
    }
    bool End() {
        if(!Active())return false;
        const bool changed=Release();
        context_=nullptr;stereo_=nullptr;cached_=nullptr;dirty_=nullptr;selected_=nullptr;
        qualified_=false;return changed;
    }
};

// Native subregions save/restore the engine stereo flag themselves. Release
// our temporary value BEFORE their save, and keep state-flush qualification
// paused until they have restored it. Otherwise they can save our false flag,
// outlive a lease release, then restore that stale false into later world work.
class NativeSceneRegion {
    bool& paused_;
    bool previous_;
public:
    bool released;
    template<class Flush> NativeSceneRegion(SceneEye& scene,bool& paused,Flush flush):
        paused_(paused),previous_(paused),released(scene.Mono()) {
        paused_=true;
        if(scene.Release())flush(false);
    }
    ~NativeSceneRegion(){paused_=previous_;}
    NativeSceneRegion(const NativeSceneRegion&)=delete;
    NativeSceneRegion& operator=(const NativeSceneRegion&)=delete;
};
}
