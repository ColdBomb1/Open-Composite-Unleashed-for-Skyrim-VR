#include "../src/PCH.h"
#include "../src/AFWTechniqueProbe.h"
#include "../src/AFWFogTechniqueLease.h"
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <vector>

namespace afw_probe {
struct TechniqueProbeTestAccess {
    template<class Probe>static bool Attach(ID3D11DeviceContext* c,typename Probe::Enabled e,typename Probe::Callback cb,uintptr_t target,
        typename Probe::LifecycleCallbacks lifecycle={}){
        return Probe::AttachAt(c,e,cb,target,lifecycle);
    }
    template<size_t N>static void Name(uintptr_t p,char(&out)[N],uint8_t& read,uint8_t& truncated){TechniqueProbe::Name(p,out,read,truncated);}
};
}
namespace {
using Probe=afw_probe::TechniqueProbe;
using Record=afw_probe::TechniqueObservation;
using Access=afw_probe::TechniqueProbeTestAccess;
using Microsoft::WRL::ComPtr;
using Fast=afw_probe::BasicTechniqueProbe<struct FastTag>;
using FastFailure=afw_probe::BasicTechniqueProbe<struct FastFailureTag>;
using Startup=afw_probe::BasicTechniqueProbe<struct StartupTag>;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11DeviceContext> context;
ComPtr<ID3D11PixelShader> pixel;
std::vector<Record> records;
bool enabled=false,returnValue=true,pauseInside=false,disableInside=false,throwCallback=false,throwPredicate=false,recursive=false;
unsigned calls=0,priorCalls=0,predicateCalls=0,predicateEntryCalls=0;
RE::BSShader* actualShader=nullptr;
uint32_t actualVD=0,actualPD=0;
bool actualSkip=false;
unsigned checks=0;
afw_fog::TechniqueLease fastLease;
unsigned fastCalls=0,fastBegins=0,fastCompletes=0,fastInvalidations=0,fastFailureCalls=0;
bool fastNested=false,fastInsideNested=false,fastDispatch=false,fastPause=false,fastThrow=false;
afw_fog::TechniqueLease startupLease;
unsigned startupCalls=0,startupPredicates=0,startupRecords=0,startupBegins=0,startupCompletes=0;
Startup::AttachmentStatus startupInvalidationStatus;
void Require(bool value,const char* text){++checks;if(!value)throw std::runtime_error(text);}
void HR(HRESULT hr,const char* text){Require(SUCCEEDED(hr),text);}
bool Enabled(){++predicateCalls;if(throwPredicate)throw std::runtime_error("predicate failure");return enabled;}
bool PriorWrapper(RE::BSShader* s,uint32_t vd,uint32_t pd,bool skip){
    ++priorCalls;actualShader=s;actualVD=vd;actualPD=pd;actualSkip=skip;
    context->PSSetShader(pixel.Get(),nullptr,0);
    if(pauseInside)Probe::Pause();
    if(disableInside)enabled=false;
    return returnValue;
}
#pragma optimize("", off)
__declspec(noinline) bool Entry(RE::BSShader* s,uint32_t vd,uint32_t pd,bool skip){++calls;return PriorWrapper(s,vd,pd,skip);}
// Keep this target distinct from Entry even under release identical-code folding.
__declspec(noinline) bool PredicateEntry(RE::BSShader* s,uint32_t vd,uint32_t pd,bool skip){++predicateEntryCalls;++calls;return PriorWrapper(s,vd,pd,skip);}
__declspec(noinline) bool FastEntry(RE::BSShader* s,uint32_t vd,uint32_t pd,bool skip){
    ++fastCalls;context->PSSetShader(pixel.Get(),nullptr,0);
    if(fastNested&&!fastInsideNested){fastInsideNested=true;FastEntry(s,vd,pd,skip);fastInsideNested=false;}
    if(fastDispatch)fastLease.Invalidate(context.Get());
    if(fastPause)Fast::Pause();
    return returnValue;
}
__declspec(noinline) bool FastFailureEntry(RE::BSShader*,uint32_t,uint32_t,bool){++fastFailureCalls;return returnValue;}
__declspec(noinline) bool StartupEntry(RE::BSShader*,uint32_t,uint32_t,bool){++startupCalls;return returnValue;}
#pragma optimize("", on)
bool StartupEnabled(){++startupPredicates;return true;}
void StartupCallback(const Record&){++startupRecords;}
uint64_t StartupBegin(ID3D11DeviceContext* c){++startupBegins;return startupLease.Begin(c);}
void StartupComplete(ID3D11DeviceContext* c,uint64_t token,RE::BSShader* shader,uint32_t vd,uint32_t pd,bool skip,bool result){
    ++startupCompletes;
    startupLease.Complete(c,token,reinterpret_cast<uintptr_t>(shader),*reinterpret_cast<uintptr_t*>(shader),vd,pd,skip,result);
}
void StartupInvalidate(ID3D11DeviceContext* c){startupInvalidationStatus=Startup::Status();startupLease.CloseWindow(c);}
uint64_t FastBegin(ID3D11DeviceContext* c){++fastBegins;if(fastThrow)throw std::runtime_error("fast failure");return fastLease.Begin(c);}
void FastComplete(ID3D11DeviceContext* c,uint64_t token,RE::BSShader* shader,uint32_t vd,uint32_t pd,bool skip,bool result){
    ++fastCompletes;
    fastLease.Complete(c,token,reinterpret_cast<uintptr_t>(shader),*reinterpret_cast<uintptr_t*>(shader),vd,pd,skip,result);
}
void FastInvalidate(ID3D11DeviceContext* c){++fastInvalidations;fastLease.CloseWindow(c);}
void Callback(const Record& r){
    records.push_back(r);
    if(r.boundPixelShader){
        auto* p=reinterpret_cast<ID3D11PixelShader*>(r.boundPixelShader);p->AddRef();p->Release();
        Require(p==pixel.Get(),"actual post-return PS identity changed");
    }
    if(recursive)Entry(reinterpret_cast<RE::BSShader*>(1),5,6,false);
    if(throwCallback)throw std::runtime_error("callback failure");
}
void Arm(){enabled=true;Require(Access::Attach<Probe>(context.Get(),Enabled,Callback,reinterpret_cast<uintptr_t>(&Entry)),"local semantic hook attach failed");}
struct FakeShader {
    alignas(void*) std::array<std::byte,sizeof(RE::BSImagespaceShader)> bytes{};
    template<class T>void Set(size_t offset,const T& value){std::memcpy(bytes.data()+offset,&value,sizeof(value));}
    RE::BSShader* Get(){return reinterpret_cast<RE::BSShader*>(bytes.data());}
    FakeShader(uint32_t type,const char* name,const char* original){
        const uint64_t table=0x12345678;Set(0,table);Set(offsetof(RE::BSShader,shaderType),type);
        Set(offsetof(RE::BSImagespaceShader,name),name);Set(offsetof(RE::BSImagespaceShader,originalShaderName),original);
    }
};
}

int main()try{
    Require(!Probe::Attach(false,nullptr,nullptr,nullptr)&&!Probe::Installed(),"disabled request resolved/installed native hook");
    Require(Probe::Status().result==Probe::AttachResult::Disabled&&Probe::Status().callerThread==GetCurrentThreadId()&&
        !Probe::Status().ownerThread,"disabled attachment diagnostic wrong");
    HR(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context),"WARP device");
    const char* source="float4 main():SV_Target{return float4(1,0.5,0.25,1);}";ComPtr<ID3DBlob> blob,error;
    HR(D3DCompile(source,std::strlen(source),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&blob,&error),"compile PS");
    HR(device->CreatePixelShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&pixel),"create PS");
    using Bad=afw_probe::BasicTechniqueProbe<struct BadTag>;
    Require(!Access::Attach<Bad>(context.Get(),Enabled,Callback,0)&&Bad::Errors()==1&&!Bad::Installed(),"invalid target did not fail closed");
    Require(Bad::Status().result==Bad::AttachResult::MissingTarget&&Bad::Status().failed,"missing-target reason lost");
    Arm();Require(Probe::Installed()&&Probe::Errors()==0,"local MinHook install failed");
    Require(Probe::Status().result==Probe::AttachResult::Attached&&Probe::Status().capturePublished&&
        !Probe::Status().lifecyclePublished&&Probe::Status().ownerThread==GetCurrentThreadId(),"attached diagnostic wrong");
    using Conflict=afw_probe::BasicTechniqueProbe<struct ConflictTag>;
    Require(!Access::Attach<Conflict>(context.Get(),Enabled,Callback,reinterpret_cast<uintptr_t>(&Entry)),"existing hook overwritten");
    Require(Conflict::Status().result==Conflict::AttachResult::MinHookCreateFailed,"hook conflict reason lost");

    const char* name="BSImagespaceShaderISSAOCompositeFog",*original="ISSAOComposite";
    FakeShader shader(static_cast<uint32_t>(RE::BSShader::Type::ImageSpace),name,original);
    // Reproduce a warmup owner A followed by a different render caller B. Both
    // owners remain strict, while B can report its precise rejection without
    // clobbering A's last Attach result or issuing any capture/lifecycle query.
    const auto startupOwner=GetCurrentThreadId();
    startupLease.SetFrame(context.Get(),50,0x12345678,false);
    Startup::LifecycleCallbacks startupLifecycle{StartupBegin,StartupComplete,StartupInvalidate};
    Require(Access::Attach<Startup>(context.Get(),StartupEnabled,StartupCallback,reinterpret_cast<uintptr_t>(&StartupEntry),startupLifecycle),
        "startup initial attachment failed");
    Require(startupLease.OwnerThreadId()==startupOwner&&Startup::Status().ownerThread==startupOwner,
        "inactive startup owner not retained");
    Startup::AttachmentStatus foreignStatus;DWORD foreignThread=0;bool foreignAttached=true;
    std::thread startupForeign([&]{
        foreignThread=GetCurrentThreadId();
        startupLease.SetFrame(context.Get(),51,0x12345678,true);
        foreignAttached=Access::Attach<Startup>(context.Get(),StartupEnabled,StartupCallback,
            reinterpret_cast<uintptr_t>(&StartupEntry),startupLifecycle);
        foreignStatus=Startup::Status();
        StartupEntry(shader.Get(),0,0,false);
    });startupForeign.join();
    Require(!foreignAttached&&foreignStatus.result==Startup::AttachResult::ThreadMismatch&&
        foreignStatus.lastRejection==Startup::AttachResult::ThreadMismatch,"foreign resume rejection not identified");
    Require(foreignStatus.ownerThread==startupOwner&&foreignStatus.callerThread==foreignThread&&foreignThread!=startupOwner&&
        foreignStatus.retainedContext==reinterpret_cast<uintptr_t>(context.Get())&&
        foreignStatus.requestedContext==reinterpret_cast<uintptr_t>(context.Get()),"foreign attach identity diagnostic wrong");
    Require(foreignStatus.installed&&!foreignStatus.failed&&!foreignStatus.errors&&!foreignStatus.capturePublished&&
        !foreignStatus.lifecyclePublished,"foreign rejection status obscures installed-but-paused hook");
    Require(startupInvalidationStatus.result==Startup::AttachResult::ThreadMismatch&&
        startupInvalidationStatus.callerThread==foreignThread,"reject reason not recorded before Pause callback");
    Require(startupCalls==1&&!startupRecords&&!startupPredicates&&!startupBegins&&!startupCompletes,
        "foreign resume lost original or performed owner observation");
    Require(startupLease.OwnerThreadId()==startupOwner&&Startup::Status().result==Startup::AttachResult::Attached,
        "foreign caller migrated lease or clobbered owner diagnostic");
    Require(Access::Attach<Startup>(context.Get(),StartupEnabled,StartupCallback,reinterpret_cast<uintptr_t>(&StartupEntry),startupLifecycle),
        "same-owner resume failed");
    startupLease.SetFrame(context.Get(),52,0x12345678,true);
    Require(startupLease.OpenWindow(context.Get(),52),"same-owner lease did not resume");
    context->PSSetShader(pixel.Get(),nullptr,0);StartupEntry(shader.Get(),0,0,false);
    Require(startupCalls==2&&startupRecords==1&&startupBegins==1&&startupCompletes==1&&
        startupLease.ConsumeFirstDraw(context.Get(),52),"owner resume did not preserve original/capture/lease");
    ComPtr<ID3D11Device> secondDevice;ComPtr<ID3D11DeviceContext> secondContext;
    HR(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&secondDevice,nullptr,&secondContext),"second immediate context");
    Require(!Access::Attach<Startup>(secondContext.Get(),StartupEnabled,StartupCallback,reinterpret_cast<uintptr_t>(&StartupEntry),startupLifecycle),
        "different immediate context resumed");
    const auto mismatch=Startup::Status();
    Require(mismatch.result==Startup::AttachResult::ContextMismatch&&mismatch.ownerThread==startupOwner&&
        mismatch.retainedContext==reinterpret_cast<uintptr_t>(context.Get())&&
        mismatch.requestedContext==reinterpret_cast<uintptr_t>(secondContext.Get())&&!mismatch.errors&&!mismatch.failed,
        "context mismatch identity/reason wrong");
    Require(startupInvalidationStatus.result==Startup::AttachResult::ContextMismatch,"context reason not recorded before Pause");
    Require(Access::Attach<Startup>(context.Get(),StartupEnabled,StartupCallback,reinterpret_cast<uintptr_t>(&StartupEntry),startupLifecycle),
        "owner resume after context mismatch failed");
    Require(Startup::Status().result==Startup::AttachResult::Attached&&
        Startup::Status().lastRejection==Startup::AttachResult::ContextMismatch&&
        std::strcmp(Startup::ResultName(Startup::Status().lastRejection),"context_mismatch")==0,
        "successful resume lost prior rejection diagnostic");
    Startup::Pause();startupLease.Reset();
    const auto initialCalls=calls,initialPrior=priorCalls;
    Require(Entry(shader.Get(),0x12345678,0xfedcba98,true),"true return changed");
    Require(calls==initialCalls+1&&priorCalls==initialPrior+1,"original/prior chain did not run exactly once");
    Require(actualShader==shader.Get()&&actualVD==0x12345678&&actualPD==0xfedcba98&&actualSkip,"native ABI arguments changed");
    Require(records.size()==1,"one returned technique did not yield one record");
    const auto& r=records.back();
    Require(r.contextIdentity==reinterpret_cast<uint64_t>(context.Get())&&r.shaderObject==reinterpret_cast<uint64_t>(shader.Get()),"record identity wrong");
    Require(r.vtableRead&&r.shaderVtable==0x12345678&&r.typeRead&&r.shaderType==static_cast<uint32_t>(RE::BSShader::Type::ImageSpace),"safe object fields wrong");
    Require(r.vertexDescriptor==actualVD&&r.pixelDescriptor==actualPD&&r.skipPixelShader&&r.result,"record call values wrong");
    Require(r.nameRead&&r.originalNameRead&&!r.nameTruncated&&!r.originalNameTruncated&&
        std::strcmp(r.name,name)==0&&std::strcmp(r.originalShaderName,original)==0,"bounded image-space names wrong");
    returnValue=false;Require(!Entry(shader.Get(),7,8,false)&&records.size()==2&&!records.back().result,"false return/record changed");returnValue=true;
    enabled=false;const auto inactive=records.size();const auto inactiveCalls=calls;
    Require(Entry(reinterpret_cast<RE::BSShader*>(1),0,0,false)&&records.size()==inactive&&calls==inactiveCalls+1,"inactive original/record behavior wrong");
    Probe::Pause();enabled=true;const auto pausedPred=predicateCalls;Entry(shader.Get(),1,2,false);
    Require(records.size()==inactive&&predicateCalls==pausedPred,"paused hook ran predicate/observer");Arm();

    // Foreign render thread must execute the original but query no observation.
    const auto foreignRecords=records.size();const auto foreignCalls=calls,foreignPred=predicateCalls;
    std::thread other([&]{Entry(shader.Get(),4,5,true);});other.join();
    Require(records.size()==foreignRecords&&calls==foreignCalls+1&&predicateCalls==foreignPred,"foreign thread was observed or original lost");
    ComPtr<ID3D11DeviceContext> deferred;HR(device->CreateDeferredContext(0,&deferred),"deferred context");
    Require(!Access::Attach<Probe>(deferred.Get(),Enabled,Callback,reinterpret_cast<uintptr_t>(&Entry)),"deferred context attached");
    Require(Probe::Status().result==Probe::AttachResult::NotImmediateContext,"deferred context reason wrong");Arm();
    const auto mid=records.size();pauseInside=true;Entry(shader.Get(),0,0,false);pauseInside=false;
    Require(records.size()==mid,"pause inside original still recorded");Arm();
    disableInside=true;Entry(shader.Get(),0,0,false);disableInside=false;
    Require(records.size()==mid,"ended sample after original still recorded");Arm();

    Entry(reinterpret_cast<RE::BSShader*>(1),0,0,false);
    Require(!records.back().vtableRead&&!records.back().typeRead&&!records.back().nameRead,"invalid object was dereferenced");
    FakeShader nonImage(static_cast<uint32_t>(RE::BSShader::Type::Lighting),reinterpret_cast<const char*>(1),reinterpret_cast<const char*>(1));
    Entry(nonImage.Get(),0,0,false);Require(records.back().typeRead&&!records.back().nameRead&&!records.back().originalNameRead,"non-image names accessed");
    FakeShader badNames(static_cast<uint32_t>(RE::BSShader::Type::ImageSpace),reinterpret_cast<const char*>(1),nullptr);
    Entry(badNames.Get(),0,0,false);Require(!records.back().nameRead&&!records.back().originalNameRead,"invalid names accepted");
    std::array<char,200> longName;longName.fill('x');longName.back()=0;
    FakeShader longShader(static_cast<uint32_t>(RE::BSShader::Type::ImageSpace),longName.data(),longName.data());
    Entry(longShader.Get(),0,0,false);Require(records.back().nameRead&&records.back().nameTruncated&&records.back().name[159]==0,"long name not bounded");
    SYSTEM_INFO system{};GetSystemInfo(&system);const auto page=system.dwPageSize;
    auto* pages=static_cast<char*>(VirtualAlloc(nullptr,page*2,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));Require(pages!=nullptr,"allocate page fixture");
    DWORD old=0;Require(VirtualProtect(pages+page,page,PAGE_NOACCESS,&old)!=0,"protect string boundary");
    std::memcpy(pages+page-5,"FogX",5);char text[160]{};uint8_t readable=0,truncated=0;
    Access::Name(reinterpret_cast<uintptr_t>(pages+page-5),text,readable,truncated);
    Require(readable&&!truncated&&std::strcmp(text,"FogX")==0,"valid string at page boundary lost");
    Require(VirtualFree(pages,0,MEM_RELEASE)!=0,"free page fixture");

    const auto recurRecords=records.size();const auto recurCalls=calls;recursive=true;Entry(shader.Get(),1,2,false);recursive=false;
    Require(records.size()==recurRecords+1&&calls==recurCalls+2,"callback-induced recursion not suppressed/original lost");
    const auto beforeThrow=calls,errors=Probe::Errors();throwCallback=true;
    Require(Entry(shader.Get(),9,10,false)&&calls==beforeThrow+1&&Probe::Errors()==errors+1,"callback exception changed original return/count");
    throwCallback=false;const auto afterThrow=records.size();Entry(shader.Get(),0,0,false);
    Require(records.size()==afterThrow,"callback exception failed to pause");
    Require(!Access::Attach<Probe>(context.Get(),Enabled,Callback,reinterpret_cast<uintptr_t>(&Entry)),"sticky callback failure resumed");
    const auto sticky=Probe::Status();
    Require(sticky.result==Probe::AttachResult::StickyFailure&&sticky.installed&&sticky.failed&&sticky.errors==errors+1&&
        !sticky.capturePublished&&!sticky.lifecyclePublished&&sticky.ownerThread==GetCurrentThreadId(),"sticky failure diagnostic wrong");
    const auto rejectedCalls=calls;Entry(shader.Get(),0,0,false);
    Require(calls==rejectedCalls+1&&records.size()==afterThrow,"sticky resume rejection changed original forwarding");

    using Pred=afw_probe::BasicTechniqueProbe<struct PredicateTag>;
    Require(Access::Attach<Pred>(context.Get(),Enabled,Callback,reinterpret_cast<uintptr_t>(&PredicateEntry)),"predicate fixture install");
    throwPredicate=true;const auto predicateOriginal=calls;
    Require(PredicateEntry(shader.Get(),0,0,false)&&calls==predicateOriginal+1&&Pred::Errors()==1,"predicate exception blocked original");
    throwPredicate=false;Pred::Pause();

    // Production lifecycle is independent of capture predicate/safe name reads.
    fastLease.SetFrame(context.Get(),200,0x12345678,true);
    Fast::LifecycleCallbacks lifecycle{FastBegin,FastComplete,FastInvalidate};
    Require(Access::Attach<Fast>(context.Get(),nullptr,nullptr,reinterpret_cast<uintptr_t>(&FastEntry),lifecycle),"lifecycle-only attach failed");
    Require(fastLease.OpenWindow(context.Get(),200),"open fast window");
    const auto fastRecordCount=records.size();const auto fastPredicateCount=predicateCalls;
    Require(FastEntry(shader.Get(),0,0,false)&&fastCalls==1&&fastBegins==1&&fastCompletes==1,"fast lifecycle forwarding failed");
    Require(fastLease.ConsumeFirstDraw(context.Get(),200)&&records.size()==fastRecordCount&&predicateCalls==fastPredicateCount,"fast lifecycle ran capture channel");
    // Both channels attached, but capture explicitly inactive; bad name pointers
    // need not be queried at all by the lifecycle channel.
    enabled=false;
    Require(Access::Attach<Fast>(context.Get(),Enabled,Callback,reinterpret_cast<uintptr_t>(&FastEntry),lifecycle),"dual channel attach failed");
    FastEntry(badNames.Get(),0,0,false);
    Require(fastLease.ConsumeFirstDraw(context.Get(),200)&&records.size()==fastRecordCount,"inactive capture disabled lifecycle or read names");
    returnValue=false;Require(!FastEntry(shader.Get(),0,0,false)&&!fastLease.Armed(),"failed technique returned/armed incorrectly");returnValue=true;
    fastNested=true;const auto nestedCalls=fastCalls;FastEntry(shader.Get(),0,0,false);fastNested=false;
    Require(fastCalls==nestedCalls+2&&!fastLease.Armed(),"nested Begin rearmed outer lease");
    fastDispatch=true;FastEntry(shader.Get(),0,0,false);fastDispatch=false;
    Require(!fastLease.Armed(),"intervening dispatch rearmed lifecycle");
    FastEntry(shader.Get(),0,0,false);const auto foreignFastBegins=fastBegins,foreignFastCompletes=fastCompletes;
    const auto beforeForeignInvalidation=fastInvalidations;
    std::thread fastOther([&]{FastEntry(shader.Get(),0,0,false);});fastOther.join();
    Require(fastBegins==foreignFastBegins&&fastCompletes==foreignFastCompletes&&fastLease.Armed(),"foreign thread lifecycle callback ran");
    Require(fastInvalidations==beforeForeignInvalidation+1&&!fastLease.ConsumeFirstDraw(context.Get(),200)&&!fastLease.WindowOpen(),"foreign Begin did not revoke same-PS permission");
    Require(fastLease.OpenWindow(context.Get(),200),"window after foreign close");FastEntry(shader.Get(),0,0,false);
    const auto invalidationsBeforePause=fastInvalidations;
    Fast::Pause();Require(fastInvalidations==invalidationsBeforePause+1&&!fastLease.Armed()&&!fastLease.WindowOpen(),"Pause did not clear permission");
    Fast::Pause();Require(fastInvalidations==invalidationsBeforePause+1,"Pause invalidated twice");
    Require(Access::Attach<Fast>(context.Get(),nullptr,nullptr,reinterpret_cast<uintptr_t>(&FastEntry),lifecycle),"lifecycle resume failed");
    Require(fastLease.OpenWindow(context.Get(),200),"resume window");const auto beforeFastPause=fastCompletes;
    fastPause=true;FastEntry(shader.Get(),0,0,false);fastPause=false;
    Require(fastCompletes==beforeFastPause&&!fastLease.Armed(),"Pause inside original allowed completion");
    FastFailure::LifecycleCallbacks failureLifecycle{FastBegin,FastComplete,FastInvalidate};
    Require(Access::Attach<FastFailure>(context.Get(),nullptr,nullptr,reinterpret_cast<uintptr_t>(&FastFailureEntry),failureLifecycle),"failure lifecycle install");
    Require(fastLease.OpenWindow(context.Get(),200),"failure window");fastThrow=true;
    Require(FastFailureEntry(shader.Get(),0,0,false)&&fastFailureCalls==1&&FastFailure::Errors()==1&&!fastLease.WindowOpen(),"fast callback failure changed original or left permission");
    fastThrow=false;FastFailure::Pause();
    std::printf("AFW technique observation: %u checks passed; local MinHook forwarding and safe bounded reads.\n",checks);
    return 0;
}catch(const std::exception& e){std::fprintf(stderr,"FAILED: %s\n",e.what());return 1;}
