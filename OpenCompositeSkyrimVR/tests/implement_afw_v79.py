from pathlib import Path
import shutil

ROOT=Path(__file__).resolve().parents[2]
B=ROOT/'OpenCompositeSkyrimVR'
I=ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'
backup=B/'tests/artifacts/v79-retained-rendering/before'
def edit(path,old,new):
    data=path.read_bytes(); old=old.replace('\r\n','\n'); new=new.replace('\r\n','\n')
    text=data.decode().replace('\r\n','\n')
    assert old in text,(path,old[:80])
    dst=backup/path.relative_to(ROOT)
    if not dst.exists(): dst.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(path,dst)
    path.write_bytes(text.replace(old,new).encode())

p=B/'OpenOVR/Compositor/AFWRuntimeProfile.h'
edit(p,'BeginRenderStage, EndRenderStage };','BeginRenderStage, EndRenderStage, BeginRenderDetail, EndRenderDetail, ReportReady };')
edit(p,'GameWater, GameDeferred, GameBurley, GameShadowRaymarch, Count','GameWater, GameDeferred, GameBurley, GameShadowRaymarch,\n    GameOtherCompute, GameFinal, GameTransfers, GameNativeCapture, Count')
edit(p,'"game_water","game_deferred","game_burley","game_shadow_raymarch"};','"game_water","game_deferred","game_burley","game_shadow_raymarch",\n    "game_other_compute","game_final","game_transfers","game_native_capture"};')
p=B/'OpenOVR/Compositor/AFWRuntimeGpuTimer.h'
edit(p,'static constexpr uint32_t Capacity=96;','static constexpr uint32_t Capacity=2048;\n    static constexpr uint32_t DetailCapacity=256;\n    struct Detail {uint32_t stage=0,id=0,calls=0;double gpu=0,cpu=0;};\n    std::array<Detail,DetailCapacity> details_{};\n    uint32_t detailCount_=0;\n    std::array<uint32_t,16> detailStack_{};')
edit(p,'struct Event {uint32_t stage=Render;};','struct Event {uint32_t stage=Render,detail=UINT32_MAX;};')
edit(p,'std::array<Stage,8> stack_{};','std::array<Stage,16> stack_{};')
edit(p,'events_[size_].stage=stack_[depth_];','events_[size_].stage=stack_[depth_];\n        events_[size_].detail=detailStack_[depth_];')
edit(p,'bool workSample=false,workValid=false;','bool workSample=false,workValid=false;\n        uint32_t detailCount=0;std::array<Detail,DetailCapacity> details{};')
edit(p,'bool Pending()const{return pending_;}', '''bool RenderDetailMark(Stage stage,uint32_t id,bool enter){
        if(stage<CoreCount||stage>=Count||!RenderStagesActive())return false;
        if(!enter){
            if(!depth_||stack_[depth_]!=stage||detailStack_[depth_]>=detailCount_||
                details_[detailStack_[depth_]].id!=id){Fail(2048);return false;}
            --depth_;Stamp();return valid_;
        }
        uint32_t index=0;
        for(;index<detailCount_;++index)if(details_[index].stage==stage&&details_[index].id==id)break;
        if(index==detailCount_){if(detailCount_==DetailCapacity){Fail(4096);return false;}
            details_[detailCount_++]={uint32_t(stage),id,0,0,0};}
        if(depth_+1>=stack_.size()){Fail(256);return false;}
        stack_[++depth_]=stage;detailStack_[depth_]=index;
        ++calls_[stage];++details_[index].calls;Stamp();return valid_;
    }
    bool Pending()const{return pending_;}''')
edit(p,'const double scale=1000.0/d.Frequency;','r.detailCount=detailCount_;r.details=details_;\n        const double scale=1000.0/d.Frequency;')
edit(p,'r.cpuExclusive[events_[i-1].stage]+=cpuDt;','r.cpuExclusive[events_[i-1].stage]+=cpuDt;\n            if(events_[i-1].detail<r.detailCount){auto& detail=r.details[events_[i-1].detail];detail.gpu+=dt;detail.cpu+=cpuDt;}')
edit(p,'identity_.Clear();size_=depth_=playerEnd_=renderEnd_=0;calls_={};stack_[0]=Render;','identity_.Clear();size_=depth_=playerEnd_=renderEnd_=0;calls_={};stack_[0]=Render;\n        detailCount_=0;details_={};detailStack_.fill(UINT32_MAX);')
edit(p,'stack_[++depth_]=stage;++calls_[stage];','stack_[++depth_]=stage;detailStack_[depth_]=UINT32_MAX;++calls_[stage];')
edit(p,'stack_[0]=Compositor;Stamp();','stack_[0]=Compositor;detailStack_[0]=UINT32_MAX;Stamp();')
p=B/'OpenOVR/Compositor/AFWComparisonCapture.h'
edit(p,'build=V76','build=V79')
edit(p,'if(!r.workSample||!r.workValid)continue;', '''if(r.workSample)for(uint32_t i=0;i<r.detailCount;++i){const auto& detail=r.details[i];
                out<<"AFW Work render detail";identity();out<<" stage="<<Names[detail.stage]<<" id="<<detail.id
                    <<" exclusiveMs="<<detail.gpu<<" cpuExclusiveMs="<<detail.cpu<<" calls="<<detail.calls<<'\\n';
            }
            if(!r.workSample||!r.workValid)continue;''')
p=B/'DrvOpenXR/XrBackend.cpp'
edit(p,'V78 native-afw-abba','V79 native-afw-abba');edit(p,'build=V78','build=V79')
edit(p,'if(op==Op::Cancel)s_runtimeTimer.Fail();','''if(op==Op::BeginRenderDetail||op==Op::EndRenderDetail)
        return s_runtimeTimer.RenderDetailMark(static_cast<afw_runtime::Stage>(sequence),eye,op==Op::BeginRenderDetail);
    if(op==Op::ReportReady)return s_runtimeComparison.Started()&&!s_runtimeComparison.Active()&&!s_runtimeTimer.Pending();
    if(op==Op::Cancel)s_runtimeTimer.Fail();''')

# Share only a thread-local profiling callback; render policy never depends on it.
p=I/'src/AFWRenderDetail.h'
assert not p.exists()
p.write_text('''#pragma once
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWRuntimeProfile.h"
namespace afw_render_detail {
using Mark=bool(*)(ID3D11DeviceContext*,afw_runtime::Stage,uint32_t,bool);
inline thread_local Mark mark=nullptr;
class Scope {
    ID3D11DeviceContext* context_;afw_runtime::Stage stage_;uint32_t id_;Mark end_;
public:
    Scope(ID3D11DeviceContext* c,afw_runtime::Stage s,uint32_t id,bool enabled=true):
        context_(c),stage_(s),id_(id),end_(enabled&&mark&&mark(c,s,id,true)?mark:nullptr){}
    ~Scope(){if(end_)end_(context_,stage_,id_,false);}
    Scope(const Scope&)=delete;
};
// Transfers: 1 CopyResource, 2 CopySubresourceRegion, 3 clear UAV uint,
// 4 clear UAV float, 5 clear RTV, 6 clear DSV. Deferred command lists remain
// inside their enclosing semantic capture scope, not individual API timings.
// Native capture: 1 original player material, 2 private coverage replay and
// preparation, 3 coverage resolve, 4 material-depth snapshot.
}
''')
for name,scope in [('AFWColorClearObserver.h','5'),('AFWDepthClearObserver.h','6')]:
    p=I/'src'/name
    edit(p,'#include <d3d11.h>','#include <d3d11.h>\n#include "AFWRenderDetail.h"')
    needle='        reinterpret_cast<Callback>(records_[I].original)'
    edit(p,needle,'        afw_render_detail::Scope profile(c,afw_runtime::GameTransfers,'+scope+',outer&&c==context_.load());\n'+needle)

p=I/'src/AFWNativeMaterialTrial.h'
edit(p,'#pragma once','#pragma once\n#include "AFWRenderDetail.h"')
edit(p,'if(draw_(c,&r)!=S_OK){++ocRejected_;++rejected;return false;}','{afw_render_detail::Scope profile(c,afw_runtime::GameNativeCapture,1);\n            if(draw_(c,&r)!=S_OK){++ocRejected_;++rejected;return false;}}')
edit(p,'if(coverageDraw_){\n            call.coverage=true;','if(coverageDraw_){\n            afw_render_detail::Scope profile(c,afw_runtime::GameNativeCapture,2);\n            call.coverage=true;')
edit(p,'!coverage_.Resolve(c,sequence_)','![&]{afw_render_detail::Scope profile(c,afw_runtime::GameNativeCapture,3);return coverage_.Resolve(c,sequence_);}()')
edit(p,'!handVisibility_.Snapshot(c,sequence_,identity_,coverage_.Mask(sequence_),coverageDepth_.Get())','![&]{afw_render_detail::Scope profile(c,afw_runtime::GameNativeCapture,4);return handVisibility_.Snapshot(c,sequence_,identity_,coverage_.Mask(sequence_),coverageDepth_.Get());}()')

p=I/'src/AFWEngineEye.h'
edit(p,'#include "AFWComputeCatalog.h"','#include "AFWComputeCatalog.h"\n#include "AFWRenderDetail.h"\n#include "AFWTransferObserver.h"\n#include "AFWFinalColorHooks.h"')
edit(p,'static inline thread_local afw_runtime::Stage runtimeComputeStage_=afw_runtime::Count;','''static bool RuntimeDetail(ID3D11DeviceContext* c,afw_runtime::Stage s,uint32_t id,bool enter){
        if(!runtimeStageSample_||!inPlayer_||GetCurrentThreadId()!=owner_||c!=renderContext_.Get())return false;
        return RuntimeProfile(enter?afw_runtime::Op::BeginRenderDetail:afw_runtime::Op::EndRenderDetail,nullptr,s,id);
    }
    static void RuntimeFinal(ID3D11DeviceContext* c,const char* label,bool before){
        if(!runtimeStageSample_)return;
        for(size_t i=0;i<afw_probe::FinalColorHooks::StageCount;++i)
            if(!std::strcmp(label,afw_probe::FinalColorHooks::StageLabel(i))){RuntimeDetail(c,afw_runtime::GameFinal,uint32_t(i+1),before);return;}
    }
    static void RuntimeCatalog(){
        if(!RuntimeProfile(afw_runtime::Op::ReportReady))return;
        afw_compute_catalog::catalog.Prepare([](const afw_compute_catalog::Info& info){
            SKSE::log::info("AFW RenderCatalog V79 id={} bytes={} hash={} label={} name={} groups={},{},{} bindings={}",
                info.id,info.bytes,info.fingerprint,info.label,info.objectName,info.x,info.y,info.z,info.bindings);
        });
    }
    static inline thread_local uint32_t runtimeComputeId_=0;
    static inline thread_local afw_runtime::Stage runtimeComputeStage_=afw_runtime::Count;''')
edit(p,'        if(classes)return;','        // Dynamically linked or untagged shaders keep explicit unknown ID zero.')
edit(p,'afw_runtime::GameShadowRaymarch:afw_runtime::Count;','afw_runtime::GameShadowRaymarch:afw_runtime::GameOtherCompute;')
edit(p,'if(stage!=afw_runtime::Count&&RuntimeProfile(afw_runtime::Op::BeginRenderStage,nullptr,stage))runtimeComputeStage_=stage;','runtimeComputeId_=classes?0:afw_compute_catalog::Catalog::Read(shader.Get());\n        if(RuntimeDetail(c,stage,runtimeComputeId_,true))runtimeComputeStage_=stage;')
edit(p,'RuntimeProfile(afw_runtime::Op::EndRenderStage,nullptr,runtimeComputeStage_);','RuntimeProfile(afw_runtime::Op::EndRenderDetail,nullptr,runtimeComputeStage_,runtimeComputeId_);')
edit(p,'struct Leave {~Leave(){inPlayer_=false;runtimeStageSample_=false;}} leave;','struct Leave {~Leave(){inPlayer_=false;runtimeStageSample_=false;afw_render_detail::mark=nullptr;}} leave;')
edit(p,'const bool profiling=RuntimeProfile(afw_runtime::Op::BeginPlayer,context);','''// Learn mutable public entry variants outside the sampled interval.
            const bool transfers=runtimeProfile_&&afw_probe::TransferObserver::Attach(context);
            const bool profiling=RuntimeProfile(afw_runtime::Op::BeginPlayer,context);
            RuntimeCatalog();''')
edit(p,'runtimeStageSample_&&!afw_probe::ComputeReadObserver::ProfilerActiveFor(context,RuntimeComputeBefore,RuntimeComputeAfter)','runtimeStageSample_&&(!transfers||!afw_probe::FinalColorHooks::ProfilerActiveFor(context,RuntimeFinal)||\n                !afw_probe::ComputeReadObserver::ProfilerActiveFor(context,RuntimeComputeBefore,RuntimeComputeAfter))')
edit(p,'            if(++runtimePlayerEntries_<=2)','            afw_render_detail::mark=runtimeStageSample_?RuntimeDetail:nullptr;\n            if(++runtimePlayerEntries_<=2)')
edit(p,'catalogRequested_=attribution_&&!frameProfile_;','catalogRequested_=(attribution_&&!frameProfile_)||(runtime_&&runtimeProfile_);')
edit(p,'const bool ready=frameHooksReady_&&afw_probe::ComputeReadObserver::AttachProfiler(context,RuntimeComputeBefore,RuntimeComputeAfter);','const bool ready=frameHooksReady_&&afw_probe::ComputeReadObserver::AttachProfiler(context,RuntimeComputeBefore,RuntimeComputeAfter)&&\n                afw_probe::FinalColorHooks::AttachProfiler(true,context,RuntimeFinal)&&afw_probe::TransferObserver::Attach(context);')
edit(p,'AFW RenderPass V76 ready={} diagnosticOnly=1 coreMarkersUnchanged=1 policyChanges=0 coarse=depth_shadow_light_world_first_water compute=deferred_burley_shadow','AFW RenderPass V79 ready={} diagnosticOnly=1 coreMarkersUnchanged=1 policyChanges=0 computeIdentity=requested_shader coarse=depth_shadow_light_world_first_water compute=all final=22 transfers=6 nativeCapture=4')

# More markers are deliberately allowed only on excluded diagnostic samples.
p=B/'tests/AFWRuntimeGpuTests.cpp'
edit(p,'for(unsigned i=0;i<100;++i)','for(unsigned i=0;i<1100;++i)')
print('V79 edits applied; pre-edit sources frozen at',backup)
