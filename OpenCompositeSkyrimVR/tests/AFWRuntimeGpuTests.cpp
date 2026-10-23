#define NOMINMAX
#include "../OpenOVR/Compositor/AFWRuntimeGpuTimer.h"
#include "../OpenOVR/Compositor/AFWPerformanceCompare.h"
#include "../OpenOVR/Compositor/AFWComparisonCapture.h"
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <iostream>
#include <cmath>
#include <stdexcept>
#include <string>
#include <thread>
using namespace afw_runtime;
using Microsoft::WRL::ComPtr;
static unsigned checks=0;
static_assert(sizeof(GpuTimer)<65536,"Dense diagnostic storage must stay off the render-thread stack");
static void Check(bool value,const char* why){++checks;if(!value)throw std::runtime_error(why);}
static GpuTimer::Result Drain(GpuTimer& timer,ID3D11DeviceContext* c){
    // Tests explicitly submit their own work; production never calls Flush.
    c->Flush();const auto end=GetTickCount64()+5000;
    while(GetTickCount64()<end){auto r=timer.Poll();if(r.present)return r;Sleep(1);}
    throw std::runtime_error("query did not resolve");
}
int main(int argc,char** argv)try{
    const bool hardware=argc>1&&std::string(argv[1])=="hardware";
    RenderThreadOwner renderOwner;
    // A loader callback (101) must not own rendering. The first validated
    // world on 202 binds the owner; the following player scope may then open.
    Check(uint32_t(renderOwner)==0,"installer captured render ownership");
    Check(!renderOwner.ObserveWorld(101,0,0)&&uint32_t(renderOwner)==0,"unready loader acquired ownership");
    Check(!renderOwner.ObserveWorld(101,1,2)&&uint32_t(renderOwner)==0,"invalid eye acquired ownership");
    Check(!renderOwner.ObserveWorld(0,1,0)&&uint32_t(renderOwner)==0,"invalid thread acquired ownership");
    Check(renderOwner.ObserveWorld(202,1,0)&&uint32_t(renderOwner)==202,"validated world did not acquire ownership");
    Check(!renderOwner.ObserveWorld(101,2,1)&&uint32_t(renderOwner)==202,"loader stole rendering ownership");
    Check(renderOwner.ObserveWorld(202,2,1),"alternating eye lost rendering owner");
    Check(!renderOwner.ObserveWorld(202,0,0)&&renderOwner.ObserveWorld(202,3,0),"reload readiness/ownership");
    Identity identity;
    Check(!identity.Matches(1,0),"unbound identity accepted");
    Check(!identity.Bind(0,0)&&!identity.Bind(1,2),"invalid identity accepted");
    Check(identity.Bind(1,0)&&!identity.Bind(2,1),"duplicate world accepted");
    Check(!identity.Matches(2,0)&&!identity.Matches(1,1)&&identity.Matches(1,0),"stale/wrong eye");
    identity.Clear();Check(!identity.Matches(1,0)&&identity.Bind(2,1),"reload kept old identity");
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    const auto hr=D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c);
    Check(SUCCEEDED(hr),"D3D11 debug device");
    ComPtr<ID3D11InfoQueue> info;d.As(&info);
    ComPtr<ID3D11DeviceContext> deferred;Check(SUCCEEDED(d->CreateDeferredContext(0,&deferred)),"deferred context");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=2048;desc.Height=2048;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11UnorderedAccessView> view;
    Check(SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&texture))&&SUCCEEDED(d->CreateUnorderedAccessView(texture.Get(),nullptr,&view)),"output");
    const char shader[]="RWTexture2D<float4> outTex:register(u0);[numthreads(8,8,1)]void main(uint3 p:SV_DispatchThreadID){outTex[p.xy]=float4(sin(float2(p.xy)),0,1);}";
    ComPtr<ID3DBlob> code,error;ComPtr<ID3D11ComputeShader> cs;
    Check(SUCCEEDED(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error))&&
        SUCCEEDED(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&cs)),"compute workload");
    c->CSSetShader(cs.Get(),nullptr,0);c->CSSetUnorderedAccessViews(0,1,view.GetAddressOf(),nullptr);
    // Device/query creation can happen during setup on a different thread.
    // The first valid immediate-context Begin must acquire rendering ownership.
    GpuTimer timer;bool initialized=false;
    std::thread setup([&]{initialized=timer.Init(d.Get());});setup.join();
    Check(initialized,"timer pool on setup thread");
    Check(timer.Owner()==0,"query creation captured setup ownership");
    Check(!timer.Begin(deferred.Get())&&!timer.Begin(nullptr),"wrong context");
    Check(timer.Owner()==0,"invalid context acquired owner");
    const UINT clear[4]={1,2,3,4};
    unsigned disjointRetries=0;
    for(uint32_t frame=1;frame<=15;++frame){
        const auto eye=frame&1;Check(timer.Begin(c.Get()),"begin");
        Check(timer.Open()&&timer.Pending(),"ownership");
        c->ClearUnorderedAccessViewUint(view.Get(),clear);
        c->Dispatch(256,256,1);
        if(frame!=12)Check(timer.Bind(frame,eye),"bind after player entry");
        if(frame==9)Check(!timer.Begin(c.Get()),"recursive begin");
        if(frame==10)Check(!timer.Bind(frame,eye),"second world accepted");
        if(frame!=13&&frame!=15)timer.PlayerEnd();
        if(frame!=13)timer.RenderEnd();
        for(int i=0;i<2;++i){timer.StageMark(Cache,true);timer.StageMark(DepthExtract,true);c->ClearUnorderedAccessViewUint(view.Get(),clear);timer.StageMark(DepthExtract,false);timer.StageMark(Cache,false);}
        const Stage currentStage=frame==8?CurrentCopy:HistoryKernel;
        timer.StageMark(CurrentEye,true);timer.StageMark(currentStage,true);c->ClearUnorderedAccessViewUint(view.Get(),clear);
        timer.StageMark(currentStage,false);timer.StageMark(CurrentEye,false);
        timer.StageMark(TemporalEye,true);timer.StageMark(HistoryKernel,true);c->ClearUnorderedAccessViewUint(view.Get(),clear);
        timer.StageMark(HistoryKernel,false);timer.StageMark(StereoDepth,true);c->ClearUnorderedAccessViewUint(view.Get(),clear);
        timer.StageMark(StereoDepth,false);timer.StageMark(TemporalEye,false);
        timer.StageMark(UI,true);c->ClearUnorderedAccessViewUint(view.Get(),clear);timer.StageMark(UI,false);
        timer.StageMark(Output,true);c->ClearUnorderedAccessViewUint(view.Get(),clear);timer.StageMark(Output,false);
        if(frame==14)timer.StageMark(Output,false);
        timer.Submitted(frame,frame==11?1-eye:eye,true);timer.End();
        // Native player-view can contain both eye submissions and frame end.
        // Its return is not a required predecessor of the first Submit.
        if(frame==15)timer.PlayerEnd();
        Check(!timer.Open()&&timer.Pending()&&!timer.Begin(c.Get()),"pending sample overwritten");
        const auto r=Drain(timer,c.Get());
        if(r.disjoint&&frame<9){Check(disjointRetries++<32,"excessive disjoint timestamps");--frame;continue;}
        const bool expectedValid=frame<9||frame==15;
        if(r.valid!=expectedValid)std::cerr<<"frame="<<frame<<" reason="<<r.reason<<" seq="<<r.sequence<<" eye="<<r.eye<<" markers="<<r.markers<<" total="<<r.total<<" render="<<r.render<<" player="<<r.player<<"\n";
        Check(r.present&&r.valid==expectedValid,"invalid sample accepted / valid rejected");
        if(r.valid){
            double cpuTotal=0;for(auto x:r.cpuExclusive)cpuTotal+=x;
            Check(std::abs(cpuTotal-r.cpuTotal)<1e-6,"CPU stage sum");
            Check(r.cpuRender>=0&&r.cpuRender<=r.cpuTotal,"CPU endpoints");
            Check(r.cpuInclusive[TemporalEye]+1e-8>=r.cpuExclusive[TemporalEye]+r.cpuInclusive[StereoDepth],"CPU nesting");
            Check(!r.workSample&&!r.workValid,"ordinary timing used counters");
            double total=0;for(auto x:r.exclusive)total+=x;
            Check(std::abs(total-r.total)<1e-6,"exclusive stages do not sum to total");
            Check(r.inclusive[TemporalEye]>=r.exclusive[TemporalEye]+r.inclusive[StereoDepth],"nested stage inclusion");
            Check(r.calls[DepthExtract]==2&&r.calls[Cache]==2&&r.calls[HistoryKernel]==(frame==8?1:2)&&r.calls[CurrentCopy]==(frame==8?1:0)&&r.calls[CurrentEye]==1&&r.calls[TemporalEye]==1,"stage calls");
            Check(r.sequence==frame&&r.eye==eye&&r.player<=r.render&&r.render<=r.total,"sample identity/endpoints");
        }
        Check(!timer.Pending(),"drain");
    }
    Check(!timer.Complete(),"quota completed early");
    // Native stereo uses identical frame endpoints, with zero AFW stages.
    // Pacing remains visible but can be excluded from rendering comparisons.
    for(uint32_t test=0;test<5;++test){
        Check(timer.Begin(c.Get(),true,true,0),"native begin");
        timer.StageMark(Pacing,true);c->Dispatch(256,256,1);timer.StageMark(Pacing,false);
        c->Dispatch(256,256,1);Check(timer.Bind(100+test,0),"native bind");
        timer.RenderEnd();
        if(test==1){timer.StageMark(Cache,true);c->Dispatch(256,256,1);timer.StageMark(Cache,false);}
        if(test==3){timer.StageMark(CurrentCopy,true);c->Dispatch(256,256,1);timer.StageMark(CurrentCopy,false);}
        if(test==4){timer.StageMark(DepthExtract,true);c->Dispatch(256,256,1);timer.StageMark(DepthExtract,false);}
        if(test!=2)timer.Submitted(100+test,0,true);
        timer.End();timer.PlayerEnd();
        const auto r=Drain(timer,c.Get());
        Check(r.present&&r.native&&r.phase==0,"native result identity");
        if(!r.disjoint)Check(r.valid==(test==0),"native contamination/incomplete output accepted");
        if(r.valid)Check(r.inclusive[Pacing]<=r.render&&r.render<=r.total&&r.calls[Cache]==0,"native pacing endpoints");
    }
    Check(timer.WorkAvailable(),"pipeline counters unavailable on test device");
    for(unsigned test=0;test<6;++test){
        const bool work=test!=1;
        Check(timer.Begin(c.Get(),true,true,0,work,80,80),"render diagnostic begin");
        Check(timer.RenderStagesActive()==work,"render diagnostics leaked to timing frame");
        Check(!timer.RenderStageMark(Cache,true),"core stage accepted as render stage");
        const bool begin=timer.RenderStageMark(GameDepth,true);
        Check(begin==work,"early depth scope selection");
        c->Dispatch(1,1,1);
        if(begin)timer.RenderStageMark(GameDepth,false);
        Check(timer.Bind(400+test,0),"render diagnostic world bind");
        if(timer.RenderStageMark(GameWorld,true)){
            Check(timer.RenderStageMark(GameDeferred,true),"nested deferred scope");c->Dispatch(1,1,1);
            timer.RenderStageMark(test==2?GameBurley:GameDeferred,false);
            if(test!=3)timer.RenderStageMark(GameWorld,false);
        }
        if(test==4)for(unsigned i=0;i<9000;++i){timer.RenderStageMark(GameWater,true);timer.RenderStageMark(GameWater,false);}
        timer.RenderEnd();
        Check(!timer.RenderStageMark(GameWorld,true),"render stage accepted after render endpoint");
        if(test==5)timer.StageMark(GameWorld,true); // direct API misuse must fail closed
        c->Dispatch(1,1,1);timer.Submitted(400+test,0,true);timer.End();
        const auto r=Drain(timer,c.Get());
        if(r.disjoint){Check(disjointRetries++<32,"render diagnostic disjoint retries");--test;continue;}
        Check(r.valid==(test<2),"render diagnostic malformed boundaries accepted");
        if(test==0){
            Check(r.calls[GameDepth]==1&&r.calls[GameWorld]==1&&r.calls[GameDeferred]==1,"render diagnostic calls");
            double render=r.exclusive[Render]+r.exclusive[Pacing],cpu=r.cpuExclusive[Render]+r.cpuExclusive[Pacing];
            for(uint32_t i=CoreCount;i<Count;++i){render+=r.exclusive[i];cpu+=r.cpuExclusive[i];}
            Check(std::abs(render-r.render)<1e-6&&std::abs(cpu-r.cpuRender)<1e-6,"render diagnostic conservation");
            Check(r.inclusive[GameWorld]+1e-6>=r.inclusive[GameDeferred],"render child inclusion");
            ComparisonCapture<1> detail;Check(detail.Add(r),"render capture");const auto log=detail.FormatAndClear();
            Check(log.find("AFW Work render stage")!=std::string::npos&&log.find("stage=game_deferred")!=std::string::npos,"render capture format");
        }
        if(test==1){
            Check(r.markers==3&&r.calls[GameWorld]==0,"ordinary markers changed");
            ComparisonCapture<1> plain;plain.Add(r);const auto log=plain.FormatAndClear();
            Check(log.find("game_")==std::string::npos,"render detail contaminated timing log");
        }
    }
    // Detailed IDs conserve exclusive stage totals, including same-stage
    // nesting, and cannot leak into ordinary performance samples.
    for(unsigned test=0;test<4;++test){
        Check(timer.Begin(c.Get(),true,true,0,test!=3),"detail begin");
        Check(timer.Bind(600+test,0),"detail bind");
        c->Dispatch(16,16,1);
        if(test==3){
            Check(!timer.RenderDetailMark(GameTransfers,1,true),"ordinary frame accepted detailed timestamps");
        }else{
            Check(timer.RenderDetailMark(GameFinal,1,true),"outer detail");
            c->Dispatch(1,1,1);
            Check(timer.RenderDetailMark(GameFinal,2,true),"nested same-stage detail");
            c->Dispatch(1,1,1);
            timer.RenderDetailMark(GameFinal,test==1?3:2,false);
            timer.RenderDetailMark(GameFinal,1,false);
            if(test==0){
                Check(timer.RenderDetailMark(GameTransfers,1047,true),"resource copy ID begin");
                c->Dispatch(1,1,1);
                Check(timer.RenderDetailMark(GameTransfers,1047,false),"resource copy ID end");
            }
            if(test==2)for(unsigned id=0;id<1030;++id){timer.RenderDetailMark(GameTransfers,id,true);timer.RenderDetailMark(GameTransfers,id,false);}
        }
        timer.RenderEnd();if(test==0||test==3)Check(!timer.RenderStagesActive(),"copy ledger gate survived render endpoint");
        c->Dispatch(16,16,1);timer.Submitted(600+test,0,true);timer.End();
        const auto r=Drain(timer,c.Get());
        if(r.disjoint){Check(disjointRetries++<32,"detail disjoint retries");--test;continue;}
        if(r.valid!=(test==0||test==3))std::cerr<<"detail test="<<test<<" valid="<<r.valid<<" reason="<<r.reason<<" failures="<<r.failures<<" total="<<r.total<<" render="<<r.render<<" markers="<<r.markers<<"\n";
        Check(r.valid==(test==0||test==3),"detail mismatches/overflow accepted");
        if(test==0){
            Check(r.detailCount==3&&r.details[0].calls==1&&r.details[1].calls==1,"detail identities/calls");
            Check(r.details[2].id==1047&&r.details[2].calls==1&&r.details[2].stage==GameTransfers,"copy ID preserved");
            Check(std::abs(r.details[2].gpu-r.exclusive[GameTransfers])<1e-6,"copy GPU conservation");
            Check(std::abs(r.details[2].cpu-r.cpuExclusive[GameTransfers])<1e-6,"copy CPU conservation");
            Check(std::abs(r.details[0].gpu+r.details[1].gpu-r.exclusive[GameFinal])<1e-6,"detail GPU conservation");
            Check(std::abs(r.details[0].cpu+r.details[1].cpu-r.cpuExclusive[GameFinal])<1e-6,"detail CPU conservation");
            ComparisonCapture<1> capture;capture.Add(r);const auto log=capture.FormatAndClear();
            Check(log.find("AFW Work render detail")!=std::string::npos&&log.find("stage=game_final id=2")!=std::string::npos,"detail format");
            Check(log.find("stage=game_transfers id=1047")!=std::string::npos,"copy detail format");
        }
        if(test==3)Check(r.markers==3&&r.detailCount==0,"detail changed normal marker stream");
    }
    // V84 uses the top bit of the stage mask and more than the old marker/detail
    // capacities. Verify the complete dense draw sample, not only tiny fixtures.
    for(unsigned retry=0;;++retry){
        Check(retry<8,"dense draw disjoint retries");
        Check(timer.Begin(c.Get(),true,true,0,true),"dense draw begin");
        Check(timer.Bind(700+retry,0),"dense draw bind");
        for(unsigned i=0;i<1600;++i){
            Check(timer.RenderDetailMark(GameDraws,i%600+1,true),"dense draw start");
            if(i%64==0)c->Dispatch(1,1,1);
            Check(timer.RenderDetailMark(GameDraws,i%600+1,false),"dense draw end");
        }
        timer.RenderEnd();c->Dispatch(16,16,1);timer.Submitted(700+retry,0,true);timer.End();
        auto r=Drain(timer,c.Get());if(r.disjoint)continue;
        Check(r.valid&&r.detailCount==600&&r.markers>3200&&r.calls[GameDraws]==1600,"dense draw result");
        double gpu=0,cpu=0;for(unsigned i=0;i<r.detailCount;++i){gpu+=r.details[i].gpu;cpu+=r.details[i].cpu;}
        Check(std::abs(gpu-r.exclusive[GameDraws])<1e-6&&std::abs(gpu-r.inclusive[GameDraws])<1e-6,"draw top-bit GPU conservation");
        Check(std::abs(cpu-r.cpuExclusive[GameDraws])<1e-6,"draw CPU conservation");break;
    }
    ComparisonCapture<2> capture;
    unsigned diagnosticRetries=0;
    for(unsigned test=0;test<4;++test){
        const bool work=test!=1;
        Check(timer.Begin(c.Get(),true,true,0,work,65+test,765+test),"counter begin");
        Check(timer.Bind(200+test,0),"counter bind");
        timer.StageMark(Pacing,true);Sleep(3);timer.StageMark(Pacing,false);
        c->Dispatch(32,16,1);
        if(test!=2)timer.RenderEnd();
        c->Dispatch(16,8,1);
        timer.Submitted(200+test,0,true);timer.End();
        const auto r=Drain(timer,c.Get());
        if(r.disjoint){Check(diagnosticRetries++<32,"counter disjoint retries");--test;continue;}
        Check(r.valid==(test!=2),"counter sample validity");
        Check(r.phaseFrame==65+test&&r.modeFrame==765+test,"sample frame age");
        Check(r.workSample==work&&r.workValid==(work&&test!=2),"counter state leaked");
        if(r.valid){
            Check(r.cpuInclusive[Pacing]>=2&&r.cpuRender<=r.cpuTotal,"CPU wait missing");
            if(work){
                Check(r.renderWork.CSInvocations==32*16*64,"render work count");
                Check(r.compositorWork.CSInvocations==16*8*64,"compositor work count");
            }
        }
        if(test<2)Check(capture.Add(r),"capture append");
    }
    Check(!capture.Empty(),"capture prematurely cleared");
    const auto captured=capture.FormatAndClear();
    Check(capture.Empty(),"capture not drained");
    Check(captured.find("AFW Work frame seq=200")!=std::string::npos&&
        captured.find("AFW Compare frame seq=201")!=std::string::npos,"counter/timing families mixed");
    Check(captured.find("AFW Compare capture records=2 dropped=0 deferred=1")!=std::string::npos,"capture receipt");
    Check(captured.find("AFW Work counters seq=200 eye=0 phase=0 interval=render iaVertices=0")!=std::string::npos,"counter format");
    Check(capture.Add({})&&capture.Add({})&&!capture.Add({}),"bounded capture overflow");
    Check(capture.FormatAndClear().find("records=2 dropped=1")!=std::string::npos,"overflow hidden");
    // Reset must close both an un-ended render query and its disjoint interval.
    Check(timer.Begin(c.Get(),true,true,0,true),"reset begin");
    c->Dispatch(1,1,1);timer.Reset();
    Check(timer.Init(d.Get())&&timer.Begin(c.Get(),true,true,0,true),"reset recovery");
    timer.Bind(300,0);timer.RenderEnd();timer.Submitted(300,0,true);timer.End();
    Check(Drain(timer,c.Get()).present,"reset query did not resolve");
    Comparison comparison;Check(!comparison.Active()&&!comparison.Native(),"unarmed comparison");comparison.Start();
    for(uint32_t phase=0;phase<4;++phase){
        Check(comparison.Active()&&comparison.Phase()==phase,"comparison phase");
        Check(comparison.Native()==(phase==0||phase==3),"ABBA mode");
        for(uint32_t i=0;i<Comparison::Settle;++i){Check(!comparison.Due(),"transition sampled");comparison.Frame(true);}
        Check(!comparison.Advance(false),"short phase accepted");
        for(uint32_t eye=0;eye<2;++eye)for(uint32_t i=0;i<Comparison::Quota;++i)comparison.Accepted(phase,comparison.Native(),eye);
        while(comparison.Frames()<Comparison::MinimumFrames)comparison.Frame(true);
        Check(!comparison.Advance(true),"pending query crossed phase");
        Check(comparison.Advance(false),"complete phase not advanced");
        Check(comparison.ModeFrames()==(phase==1?Comparison::MinimumFrames:0),"mode age reset across continuous AFW");
    }
    Check(comparison.Complete()&&!comparison.Active()&&!comparison.Native(),"did not restore AFW after ABBA");
    Comparison three;three.Start(true);
    for(uint32_t phase=0;phase<6;++phase){
        Check(three.Active()&&three.Phase()==phase,"three-way phase");
        Check(three.Native()==(phase==0||phase==5),"three-way native");
        Check(three.DenseRepair()==(phase==1||phase==4),"three-way repair policy");
        for(uint32_t i=0;i<Comparison::Settle;++i){Check(!three.Due(),"three-way transition sampled");three.Frame(true);}
        for(uint32_t eye=0;eye<2;++eye)for(uint32_t i=0;i<Comparison::Quota;++i)three.Accepted(phase,three.Native(),eye);
        while(three.Frames()<Comparison::MinimumFrames)three.Frame(true);
        Check(!three.Advance(true)&&three.Advance(false),"three-way pending/advance");
        Check(three.ModeFrames()==(phase==2?Comparison::MinimumFrames:0),"three-way mode age");
    }
    Check(three.Complete()&&!three.Native()&&!three.DenseRepair(),"three-way restore");
    Comparison abortedThree;abortedThree.Start(true);abortedThree.Abort();
    Check(!abortedThree.DenseRepair()&&!abortedThree.Native(),"abort retained override");
    Comparison timeout;timeout.Start();
    for(uint32_t i=0;i<=Comparison::MaximumFrames;++i)timeout.Frame(false);
    Check(timeout.Aborted()&&!timeout.Native(),"unqualified benchmark stuck native");
    Comparison interruption;interruption.Start();
    for(uint32_t i=0;i<Comparison::Settle;++i)interruption.Frame(true);
    interruption.Frame(false);Check(interruption.Aborted()&&!interruption.Native(),"menu/reload retained native override");
    timer.Reset();Check(!timer.Open()&&!timer.Pending(),"reset");
    if(info)for(UINT64 i=0;i<info->GetNumStoredMessagesAllowedByRetrievalFilter();++i){
        SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::string storage(n,'\0');auto* m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());
        info->GetMessage(i,m,&n);Check(m->Severity>D3D11_MESSAGE_SEVERITY_ERROR,m->pDescription);
    }
    std::cout<<"PASS AFW runtime GPU timer and ABBA device="<<(hardware?"hardware":"warp")<<" checks="<<checks<<" disjointRetries="<<disjointRetries<<"\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
