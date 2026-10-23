#include "AFWCompactFeatureFixture.h"
#include <nlohmann/json.hpp>
#include "../src/AFWCommandReplacement.h"
#include "../src/AFWComputeReadObserver.h"
using namespace afw_replacement;
using JSON=nlohmann::json;
using Observer=afw_probe::BasicComputeReadObserver<struct ReplacementTest>;
static Observer::Ownership choice=Observer::Ownership::Native;
static ID3D11UnorderedAccessView* privateView=nullptr;
static UINT owners=0,policies=0,before=0,after=0;
static bool throwOwner=false;
static Frame* liveFrame=nullptr;
static Observer::Ownership Own(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch& dispatch){
    ++owners;if(throwOwner)throw std::runtime_error("injected failure");
    auto produce=[&]{
        Ptr<ID3D11UnorderedAccessView> saved;c->CSGetUnorderedAccessViews(0,1,&saved);
        c->CSSetUnorderedAccessViews(0,1,&privateView,nullptr);
        if(dispatch.indirect)c->DispatchIndirect(reinterpret_cast<ID3D11Buffer*>(dispatch.arguments),dispatch.offset);
        else c->Dispatch(dispatch.x,dispatch.y,dispatch.z);
        auto* restore=saved.Get();c->CSSetUnorderedAccessViews(0,1,&restore,nullptr);
    };
    if(liveFrame){
        const std::array<Resource,1> output{1};
        auto route=liveFrame->Execute({{},output,choice==Observer::Ownership::Owned,true,false},[&]{produce();return Receipt{output,true,true};});
        return route==Route::Native?Observer::Ownership::Native:route==Route::Owned?Observer::Ownership::Owned:Observer::Ownership::Abort;
    }
    if(choice!=Observer::Ownership::Owned)return choice;
    produce();
    return choice;
}
static void Ledger(){
    Frame frame;std::array<Resource,1> a{1},b{2},out{3};
    std::array<afw_replacement::Read,1> ra{{{1,Domain::Native}}},rb{{{2,Domain::Private}}},stale{{{2,Domain::Native}}};
    auto unused=[]()->Receipt{throw std::runtime_error("native must not call private producer");};
    Check(frame.Begin(1,1),"begin qualified epoch");
    Check(frame.Execute({{},a,false,true,false},unused)==Route::Native,"shared producer remains native");
    Check(frame.Execute({ra,b,true,true,false},[&]{return Receipt{b,true,true};})==Route::Owned,"own first command");
    Check(!frame.NativeCurrent(2),"native version becomes stale");
    Check(frame.Execute({rb,out,true,true,false},[&]{return Receipt{out,true,true};})==Route::Owned,"private chain consumes private input");
    Check(frame.End(true)&&frame.Begin(1,2),"continue frame with retained private history");
    Check(frame.Execute({stale,{},false,true,true},unused)==Route::Abort,"native query cannot read stale depth");
    Check(frame.Execute({{},a,false,true,false},unused)==Route::Abort,"failure never falls through mid frame");
    Check(!frame.End(true)&&frame.RequiresRecovery()&&!frame.Begin(1,3),"invalid frame cannot publish or resume");
    Check(!frame.Recover(2,false)&&!frame.Recover(1,true)&&frame.Recover(2,true),"recovery requires restored resources and new epoch");
    Check(frame.Begin(2,1)&&frame.NativeCurrent(2),"recovery restores native provenance");
    Check(frame.Execute({ra,b,true,true,false},[&]{return Receipt{out,true,true};})==Route::Abort,"mismatched output receipt rejected");
    Check(!frame.End(false)&&frame.Recover(3,true)&&frame.Begin(3,1),"next fixture epoch");
    Check(frame.Execute({ra,b,true,true,false},[&]{return Receipt{b,true,true};})==Route::Owned,"own again");
    Check(frame.Execute({{},b,false,true,false},unused)==Route::Abort,"partial native overwrite does not repair stale resource");
    Check(!frame.End(false)&&frame.Recover(4,true)&&frame.Begin(4,1),"publication epoch");
    Check(frame.Execute({ra,b,true,true,false},[&]{return Receipt{b,true,true};})==Route::Owned,"private write");
    Check(frame.PublishNative(b)&&frame.Execute({stale,{},false,true,true},unused)==Route::Native,"explicit complete publication permits native query");
    Check(frame.End(true),"complete pair published");
    for(unsigned fault=0;fault<5;++fault){
        Frame bad;Check(bad.Begin(1,1),"fault begin");
        Command command{ra,b,true,true,false};std::array<Resource,2> duplicate{2,2};
        if(fault==0)command.complete=false;
        if(fault==1)command.sideEffects=true;
        if(fault==2)command.writes=duplicate;
        Check(bad.Execute(command,[&]()->Receipt{if(fault==3)throw std::runtime_error("producer");return {b,true,fault!=4};})==Route::Abort,"unsafe command rejected");
        Check(!bad.End(true),"fault cannot submit");
    }
}
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp output.json");Ledger();
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Includes inc;auto code=Compile(inc,"RWTexture2D<uint> output:register(u0);[numthreads(1,1,1)] void main(){InterlockedAdd(output[uint2(0,0)],1);}",-1,{});
    Ptr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader),"shader");
    D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R32_UINT;td.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    Ptr<ID3D11Texture2D> native,owned,staging;Ptr<ID3D11UnorderedAccessView> nv,pv;
    HR(d->CreateTexture2D(&td,nullptr,&native),"native output");HR(d->CreateTexture2D(&td,nullptr,&owned),"owned output");
    HR(d->CreateUnorderedAccessView(native.Get(),nullptr,&nv),"native view");HR(d->CreateUnorderedAccessView(owned.Get(),nullptr,&pv),"owned view");
    td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;HR(d->CreateTexture2D(&td,nullptr,&staging),"readback");
    UINT zero[4]{};c->ClearUnorderedAccessViewUint(nv.Get(),zero);c->ClearUnorderedAccessViewUint(pv.Get(),zero);
    c->CSSetShader(shader.Get(),nullptr,0);auto* view=nv.Get();c->CSSetUnorderedAccessViews(0,1,&view,nullptr);privateView=pv.Get();
    UINT groups[]{1,1,1};D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(groups);bd.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
    D3D11_SUBRESOURCE_DATA initial{groups};Ptr<ID3D11Buffer> args;HR(d->CreateBuffer(&bd,&initial,&args),"arguments");
    Check(Observer::AttachProfiler(c.Get(),+[](ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++before;},
        +[](ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++after;}),"profiler");
    Check(Observer::AttachPolicy(c.Get(),+[](ID3D11DeviceContext*,const afw_probe::ObservedDispatch&,UINT&,UINT&,UINT&){++policies;return true;},
        +[](ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){}),"legacy policy");
    Check(Observer::AttachOwner(c.Get(),Own),"replacement owner");
    auto counts=[&](UINT n,UINT p){
        auto read=[&](ID3D11Texture2D* t){c->CopyResource(staging.Get(),t);D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"map");auto value=*static_cast<UINT*>(m.pData);c->Unmap(staging.Get(),0);return value;};
        Check(read(native.Get())==n&&read(owned.Get())==p,"actual GPU issuance counts");
    };
    choice=Observer::Ownership::Native;c->Dispatch(1,1,1);c->DispatchIndirect(args.Get(),0);counts(2,0);
    choice=Observer::Ownership::Owned;c->Dispatch(1,1,1);c->DispatchIndirect(args.Get(),0);counts(2,2);
    Check(policies==1&&owners==4&&before==4&&after==4,"no nested owner, duplicate profiler or legacy policy on replacement");
    choice=Observer::Ownership::Abort;c->Dispatch(1,1,1);c->DispatchIndirect(args.Get(),0);counts(2,2);
    Check(!Observer::OwnerActiveFor(c.Get(),Own),"explicit abort latches across later dispatches");
    Observer::DetachOwner();Check(Observer::AttachOwner(c.Get(),Own),"new isolated fault fixture");
    Observer::Pause();Observer::PauseObserver();Observer::PauseProfiler();
    Check(Observer::OwnerActiveFor(c.Get(),Own),"diagnostic pause retains ownership");
    throwOwner=true;c->Dispatch(1,1,1);throwOwner=false;choice=Observer::Ownership::Native;c->DispatchIndirect(args.Get(),0);counts(2,2);
    Check(!Observer::OwnerActiveFor(c.Get(),Own),"throw latches abort, never silently resumes native");
    Observer::DetachOwner();Observer::PausePolicy();c->Dispatch(1,1,1);counts(3,2);
    // Exercise the frame transaction through the real hooked GPU entry point.
    // After replacing a write, a later native write is blocked until recovery.
    Frame frame;liveFrame=&frame;Check(frame.Begin(1,1)&&Observer::AttachOwner(c.Get(),Own),"live frame attach");
    choice=Observer::Ownership::Owned;c->DispatchIndirect(args.Get(),0);counts(3,3);
    choice=Observer::Ownership::Native;c->Dispatch(1,1,1);counts(3,3);
    Check(frame.RequiresRecovery()&&!frame.End(true)&&frame.Recover(2,true)&&frame.Begin(2,1),"live frame recovery");
    Observer::DetachOwner();Check(Observer::AttachOwner(c.Get(),Own),"reattach only after explicit recovery");
    c->Dispatch(1,1,1);counts(4,3);Check(frame.End(true),"recovered frame complete");
    liveFrame=nullptr;Observer::DetachOwner();
    c->ClearState();privateView=nullptr;Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug queue");UINT warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"D3D warnings");std::ofstream(argv[2])<<JSON({{"passed",true},{"debugWarnings",warnings},{"directAndIndirectReplacement",true},
        {"nativeGPUExecutions",4},{"ownedGPUExecutions",3},{"staleNativeReadsRejected",true},{"crossFrameHistoryGuard",true},{"abortLatched",true},{"transactionRoutedThroughLiveHook",true}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
