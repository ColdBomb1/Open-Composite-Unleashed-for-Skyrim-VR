// Included by the GPU pipeline fixture; tests the actual query implementation.
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeCompare.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativeReference.h"
static void NativeReferenceSchedule(){
    using afw_native_reference::Schedule;Schedule s;
    s.Source(1,0,false);s.Source(1,1,true);
    Check(!s.Upload(1,0,true)&&!s.Upload(1,1,true)&&!s.Frames(),"native reference counts ineligible source");
    s.Source(2,0,true);
    Check(!s.Upload(2,1,true),"native reference accepts partner before original zero");
    s.Source(3,1,true);Check(!s.Upload(2,0,true)&&!s.Frames(),"native reference mixes frame identities");
    for(UINT i=0;i<Schedule::Block*Schedule::Phases;++i){
        const UINT sequence=10+i;
        Check(s.Phase()==i/Schedule::Block,"native reference phase boundary");
        s.Source(sequence,0,true);Check(!s.Upload(sequence,0,true),"native reference counted first upload only");
        s.Source(sequence,1,true);Check(s.Upload(sequence,1,true),"native reference complete stereo upload missing");
        Check(!s.Upload(sequence,1,true)&&s.Frames()==i+1,"native reference duplicated upload");
        s.Source(sequence,0,true);s.Source(sequence,1,true);
        Check(!s.Upload(sequence,0,true)&&!s.Upload(sequence,1,true),"native reference duplicated entire pair");
    }
    Check(s.Complete()&&s.Phase()==2,"native reference does not stop after original pairs");
    s.Source(3000,0,true);s.Source(3000,1,true);
    Check(!s.Upload(3000,0,true)&&!s.Upload(3000,1,true),"native reference continued after completion");
    std::cout<<"NATIVE REFERENCE PASS completePairs=1024 originalStereo=1 bothSourcesAndUploads=1 identityAndOrder=1 duplicateRejected=1 observationOnly=1\n";
}
static void FinishedCompareSchedule(){
    using afw_finished_compare::Schedule;Schedule s;UINT seq=1;
    Check(!s.Advance(0,true)&&!s.Advance(seq,false)&&s.Frames()==0,"comparison counts ineligible submissions");
    for(UINT i=0;i<Schedule::Block*Schedule::Phases;++i){
        Check(s.Phase()==i/Schedule::Block&&s.CurrentAFW()==Schedule::AFWPhase(i/Schedule::Block),"comparison current phase");
        Check(s.UpcomingAFW()==Schedule::AFWPhase((i+1)/Schedule::Block),"comparison next-depth reservation");
        Check(s.Advance(seq,true)&&!s.Advance(seq,true),"comparison duplicate pair");
        Check(!s.Advance(++seq,false)&&s.Frames()==i+1,"comparison menu must pause count");
    }
    Check(s.Complete()&&!s.CurrentAFW()&&!s.UpcomingAFW()&&!s.Advance(seq,true),"comparison completion");
    std::cout<<"COMPARE SCHEDULE PASS ABBA=1 completePairs=2048 nextDepthReserved=1 duplicateRejected=1 menusPause=1 stopsNative=1\n";
}
static void FinishedFrameTiming(ID3D11Device* device){
    FinishedCompareSchedule();NativeReferenceSchedule();
    using namespace afw_finished_timing;
    Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);Timer timer;
    D3D11_TEXTURE2D_DESC desc{};desc.Width=desc.Height=512;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    Ptr<ID3D11Texture2D> texture,copy;Ptr<ID3D11RenderTargetView> color;
    Check(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&texture))&&SUCCEEDED(device->CreateRenderTargetView(texture.Get(),nullptr,&color)),"timer GPU workload");
    Check(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&copy)),"timer copy workload");
    std::vector<Timer::Result> results;
    const auto poll=[&]{timer.Poll([&](const auto& r){results.push_back(r);});};
    const auto finish=[&](UINT sequence,UINT mode){
        const FLOAT value[]{.1f,.3f,.7f,1};c->ClearRenderTargetView(color.Get(),value);
        for(UINT i=0;i<8;++i)c->CopyResource(copy.Get(),texture.Get());
        Check(timer.Mark(Op::BeforeWarp,c.Get(),sequence),"timer render boundary");
        Check(timer.Mark(Op::AfterWarp,c.Get(),sequence,mode),"timer reconstruction boundary");
        Check(timer.Mark(Op::Upload,c.Get(),sequence,0)&&timer.Mark(Op::Upload,c.Get(),sequence,1),"timer ordered uploads");
        Check(!timer.Open(),"timer remains open after pair");
    };
    Check(timer.Begin(c.Get(),1),"timer begin finished");
    Check(timer.Mark(Op::WorldCopyBegin,c.Get())&&timer.Mark(Op::WorldCopyEnd,c.Get()),"timer world copies");
    Check(timer.Mark(Op::UICopyBegin,c.Get())&&timer.Mark(Op::UICopyEnd,c.Get()),"timer UI copies");
    finish(100,1);
    Check(timer.Begin(c.Get(),0),"timer begin native");finish(101,0);
    Check(timer.Begin(c.Get(),1),"timer mismatch begin");finish(102,0);
    Check(timer.Begin(c.Get(),1),"timer duplicate begin");
    Check(timer.Mark(Op::WorldCopyBegin,c.Get()),"timer first world begin");
    Check(!timer.Mark(Op::WorldCopyBegin,c.Get()),"timer duplicate marker accepted");
    Check(timer.Mark(Op::WorldCopyEnd,c.Get()),"timer world end");finish(103,1);
    Check(timer.Begin(c.Get(),1),"timer missing pair begin");
    Check(timer.Mark(Op::BeforeWarp,c.Get(),104)&&timer.Mark(Op::AfterWarp,c.Get(),104,1),"timer incomplete markers");
    Check(!timer.Mark(Op::Upload,c.Get(),104,1),"timer unordered upload accepted");
    Check(timer.Mark(Op::Cancel,c.Get()),"timer incomplete cancellation");
    // Fill unread slots. Device completion alone cannot allow overwriting them.
    for(UINT i=5;i<16;++i){Check(timer.Begin(c.Get(),0),"timer pending slot begin");finish(100+i,0);}
    Check(!timer.Begin(c.Get(),0),"timer overwrote unread slot");c->Flush();
    const auto deadline=GetTickCount64()+10000;
    while(results.size()<16&&GetTickCount64()<deadline){poll();if(results.size()<16)Sleep(1);}
    Check(results.size()==16,"timer results lost");
    UINT valid=0,invalid=0;
    for(const auto& r:results){
        if(!r.valid){++invalid;
            if(r.sequence!=102&&r.sequence!=103&&r.sequence!=104)
                std::cerr<<"unexpected timer rejection sequence="<<r.sequence<<" mode="<<r.mode<<" bits="<<r.bits<<" reason="<<r.reason<<" disjoint="<<r.disjoint<<" total="<<r.total<<" engine="<<r.engine<<"\n";
            Check(r.sequence==102||r.sequence==103||r.sequence==104,"valid frame rejected");continue;}
        ++valid;Check(r.total>0&&std::abs(r.total-r.engine-r.boundaryCopies-r.reconstruction-r.uploads)<1e-8,"timer categories do not sum to total");
        if(r.mode==0)Check(r.boundaryCopies==0,"native timing includes absent copies");
        Check(r.sequence!=102&&r.sequence!=103&&r.sequence!=104,"invalid interval accepted");
    }
    Check(valid==13&&invalid==3,"timer validity accounting");
    timer.ResetSettle();
    Check(timer.Begin(c.Get(),0,3),"timer did not retire pending slots");finish(200,0);
    c->Flush();const auto retired=results.size();
    while(results.size()==retired&&GetTickCount64()<deadline){poll();if(results.size()==retired)Sleep(1);}
    Check(results.size()==17&&results.back().valid&&results.back().phase==3&&results.back().ordinal==1,"timer reprime/settle result lost");
    std::cout<<"FRAME TIMING PASS completeIntervals=14 invalidIntervalsRejected=3 noUnreadOverwrite=1 sumsExact=1 nativeCopiesAbsent=1 asynchronousPoll=1 reprime=1\n";
}
