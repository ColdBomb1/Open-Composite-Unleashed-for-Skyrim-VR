#include "../src/AFWNativeRuntimeLifecycle.h"
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
unsigned checks=0;
void Check(bool v,const char* message){++checks;if(!v)throw std::runtime_error(message);}
using Life=afw_probe::NativeRuntimeLifecycle;
using State=Life::State;
}
int main()try{
    Life l;
    Check(!l.Configured()&&!l.Live()&&!l.Active()&&l.Phase()==State::Disabled,"default opt-out");
    l.Tick(1,false,true,100,0);Check(l.Phase()==State::Disabled,"eligible alone does not opt in");
    l.Tick(2,true,false,100,0);Check(l.Configured()&&!l.Live()&&l.Phase()==State::Waiting,"ineligible waits without observers");
    l.Tick(3,true,true,0,0);Check(l.Phase()==State::Waiting,"missing identity waits");
    l.Tick(4,true,true,100,1000);Check(l.Live()&&l.Phase()==State::Warmup&&!l.HooksReady(),"initial warmup");
    l.Tick(5,true,true,100,10999);Check(l.Phase()==State::Warmup,"ten-second warmup boundary");
    l.Tick(6,true,true,100,11000);Check(l.Phase()==State::Priming&&l.HooksReady()&&!l.Active(),"hook priming starts after warmup");
    l.Tick(7,true,true,100,18999);Check(l.Phase()==State::Priming,"eight-second priming boundary");
    l.Tick(8,true,true,100,19000);Check(l.Active()&&l.HooksReady(),"eighteen seconds activates");
    const auto generation=l.Generation();
    for(unsigned i=9;i<100000;++i)l.Tick(i,true,true,100,19000ull+i*1000ull);
    Check(l.Active()&&l.Generation()==generation,"continuous lifetime has no timed completion");
    l.Tick(99999,true,false,100,100000000);Check(l.Phase()==State::Waiting&&!l.Live()&&!l.HooksReady()&&l.Generation()!=generation,"duplicate sequence menu suspends");
    l.Tick(100000,true,true,100,100000001);Check(l.Phase()==State::Warmup,"resume requires new warmup");
    l.Tick(100001,true,true,100,100018000);Check(!l.Active(),"resume cannot skip priming");
    l.Tick(100002,true,true,100,100018001);Check(l.Active(),"qualified resume active");
    l.Tick(100002,true,true,101,100018002);Check(l.Phase()==State::Warmup,"same-frame depth identity change requalifies");
    l.Tick(100003,true,true,101,100036002);Check(l.Active(),"new identity qualifies");
    l.Tick(100004,false,true,101,100036003);Check(!l.Live()&&!l.Configured()&&l.Phase()==State::Disabled,"opt-out suspends");
    l.Tick(100005,true,true,101,100036004);Check(l.Phase()==State::Warmup,"re-enable does not reuse qualification");
    l.Tick(100006,true,true,101,100054004);Check(l.Active(),"re-enable qualifies");
    l.Tick(100007,true,true,101,1);Check(l.Phase()==State::Warmup,"clock reversal requalifies");
    l.Tick(100007,true,true,101,999999);Check(l.Phase()==State::Warmup,"duplicate control cannot advance qualification");
    l.Tick(100008,true,true,101,18001);Check(l.Active(),"new sequence advances qualification");
    l.Fault("coverage_failed");Check(l.Faulted()&&!l.Live()&&!l.Active()&&std::strcmp(l.FaultReason(),"coverage_failed")==0,"functional failure is sticky");
    l.Fault("later_fault");Check(std::strcmp(l.FaultReason(),"coverage_failed")==0,"preserve first failure");
    l.Tick(100009,false,false,0,19000);Check(l.Phase()==State::Faulted&&!l.Configured(),"disable does not reset fault");
    l.Tick(100010,true,true,102,1000000);Check(l.Phase()==State::Faulted&&!l.Active()&&l.Configured(),"enable does not reset fault");
    Life wrapping;
    wrapping.Tick(0xffffffff,true,true,9,0);wrapping.Tick(0,true,true,9,18000);
    Check(wrapping.Active(),"sequence wrap is supported");
    wrapping.Suspend();Check(!wrapping.Active()&&wrapping.Phase()==State::Waiting,"asynchronous domain observation revokes immediately");
    wrapping.Tick(1,true,true,9,18001);Check(wrapping.Phase()==State::Warmup,"suspended domain must requalify");
    Life faultLength;char longReason[150];std::memset(longReason,'x',sizeof(longReason));longReason[149]=0;
    faultLength.Fault(longReason);Check(std::strlen(faultLength.FaultReason())==95,"fault reason is bounded and terminated");
    Life menu;uint32_t seq=1;uint64_t now=1000000;
    auto tick=[&](bool eligible,uint64_t epoch,uint32_t recovery,uint32_t evidence){
        menu.Tick(seq++,true,eligible,100,now++,epoch,recovery,evidence);
    };
    tick(true,7,2,Life::Complete);
    Check(!menu.Active()&&!menu.HooksReady(),"new domain cannot accept stale readiness or menu certificate");
    for(int i=0;i<5;++i){now+=1000000;tick(true,7,0,0);}
    Check(!menu.HooksReady(),"elapsed time never certifies V2 renderer");
    tick(true,7,0,Life::Renderer);
    Check(menu.HooksReady()&&!menu.Active(),"renderer evidence permits hook priming only");
    tick(true,7,0,Life::Complete);
    menu.Tick(seq-1,true,true,100,now,7,0,Life::Complete);
    Check(!menu.Active(),"duplicate frame cannot count twice");
    tick(true,7,0,Life::Complete&~Life::Depth);
    tick(true,7,0,Life::Complete);
    Check(!menu.Active(),"missing depth resets consecutive complete frames");
    tick(true,7,0,Life::Complete);
    Check(menu.Active(),"two complete pipeline frames activate without a time threshold");
    for(int i=0;i<20;++i){
        tick(false,7,1,0);Check(!menu.Live(),"menu revokes frame ownership immediately");
        tick(true,7,2,0);Check(menu.Active(),"certified same-domain menu resume preserves initialization");
    }
    seq+=3;tick(true,7,2,Life::Complete);
    Check(!menu.Active()&&!menu.HooksReady(),"sequence gap invalidates ready evidence and resume certificate");
    tick(true,7,0,Life::Renderer);tick(true,7,0,Life::Complete);tick(true,7,0,Life::Complete);
    Check(menu.Active(),"gap requalifies on fresh events");
    tick(false,7,0,0);tick(true,7,2,Life::Complete);
    Check(!menu.Active(),"loading suspension discards initialization");
    tick(true,7,0,Life::Renderer);tick(true,7,0,Life::Complete);tick(true,7,0,Life::Complete);
    tick(false,7,1,0);tick(true,8,2,Life::Complete);
    Check(!menu.Active(),"new renderer epoch cannot use old evidence");
    tick(true,8,0,Life::Renderer);tick(true,8,0,Life::Complete);tick(true,8,0,Life::Complete);
    menu.Suspend();tick(true,8,2,Life::Complete);
    Check(!menu.Active(),"asynchronous domain invalidation clears initialization");
    tick(true,8,0,Life::Renderer);tick(true,8,0,Life::Complete);tick(true,8,0,Life::Complete);
    menu.Fault("readiness_fault");tick(true,8,2,Life::Complete);
    Check(menu.Faulted()&&!menu.Active(),"readiness cannot clear a functional fault");
    Life readyWrap;
    readyWrap.Tick(0xfffffffd,true,true,9,0,1);
    readyWrap.Tick(0xfffffffe,true,true,9,0,1,0,Life::Renderer);
    readyWrap.Tick(0xffffffff,true,true,9,0,1,0,Life::Complete);
    readyWrap.Tick(0,true,true,9,0,1,0,Life::Complete);
    Check(readyWrap.Active(),"ready frames support sequence wrap without elapsed milliseconds");
    std::printf("AFWNativeRuntimeLifecycleTests: PASS (%u checks)\n",checks);return 0;
}catch(const std::exception& e){std::fprintf(stderr,"FAIL after %u checks: %s\n",checks,e.what());return 1;}
