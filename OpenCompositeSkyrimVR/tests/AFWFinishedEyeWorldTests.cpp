// Exercise the runtime component against the independent offline dispatcher,
// including hostile game state. Only the test harness maps/readbacks outputs.
#define AFW_FINISHED_EYE_HELPERS_ONLY
#include "AFWFinishedEyeReplay.cpp"
#include "../OpenOVR/Compositor/AFWFinishedEyeFrame.h"
#include "../OpenOVR/Compositor/AFWFinishedEyeLive.h"
#include "../../OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWPlayerMaskResolve.h"

struct WorldPrograms {
    ComPtr<ID3DBlob> scatter,gather,resolve,camera,historyScatter,historyGather;
    explicit WorldPrograms(const std::string& source,const fs::path& precompiled={}){
        auto compile=[&](const char* entry,ComPtr<ID3DBlob>& code){ComPtr<ID3DBlob> error;
            auto hr=D3DCompile(source.data(),source.size(),entry,nullptr,nullptr,entry,"cs_5_0",
                D3DCOMPILE_PACK_MATRIX_ROW_MAJOR|D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
            if(FAILED(hr)&&error)std::cerr<<static_cast<char*>(error->GetBufferPointer());HR(hr);};
        compile("ScatterSeeds",scatter);compile("GatherSeeds",gather);compile("Resolve",resolve);compile("BuildSourceCameraMotion",camera);
        if(!precompiled.empty()){
            auto load=[&](ComPtr<ID3DBlob>& blob,const char* file){auto bytes=Read(precompiled/file);
                Check(bytes.size()>=32&&!memcmp(bytes.data(),"DXBC",4),"bad precompiled shader");
                blob.Reset();HR(D3DCreateBlob(bytes.size(),&blob));memcpy(blob->GetBufferPointer(),bytes.data(),bytes.size());};
            load(scatter,"scatter.cso");load(gather,"gather.cso");load(resolve,"resolve.cso");load(camera,"camera.cso");
            if(fs::exists(precompiled/"history-scatter.cso")||fs::exists(precompiled/"history-gather.cso")){
                load(historyScatter,"history-scatter.cso");load(historyGather,"history-gather.cso");}
        }
    }
    afw_finished_world::Programs Get()const {
        auto b=[](ID3DBlob* p){return p?afw_finished_world::Bytecode{p->GetBufferPointer(),p->GetBufferSize()}:afw_finished_world::Bytecode{};};
        return {b(scatter.Get()),b(gather.Get()),b(resolve.Get()),b(historyScatter.Get()),b(historyGather.Get())};
    }
};
afw_finished_world::Images WorldImages(const SourceEye& e){return {e.depth.srv.Get(),e.color.srv.Get(),e.mask.srv.Get(),e.motion.srv.Get(),e.camera.srv.Get()};}
Texture Borrow(const afw_finished_world::Plane* p){Check(p!=nullptr,"runtime returned no output");Texture t;t.tex=p->texture;t.srv=p->srv;t.uav=p->uav;return t;}
Dump Readback(ID3D11Device* d,ID3D11DeviceContext* c,Texture&& t,unsigned bpp){return Readback(d,c,t,bpp);}
void Exact(ID3D11Device* d,ID3D11DeviceContext* c,Texture& expected,const afw_finished_world::Plane* actual,const char* why){
    Check(Readback(d,c,expected,4).bytes==Readback(d,c,Borrow(actual),4).bytes,why);
}

struct GameState {
    ID3D11DeviceContext* c;
    Texture srv,uav;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> cb,so,append;
    ComPtr<ID3D11UnorderedAccessView> appendUAV;
    ComPtr<ID3D11Predicate> predicate;
    Surface target;
    explicit GameState(ID3D11Device* d,ID3D11DeviceContext* context):c(context),srv(Make(d,4,4,DXGI_FORMAT_R32_FLOAT)),
        uav(Make(d,4,4,DXGI_FORMAT_R32_FLOAT)),target(d,4,4){
        shader=Build(d,"[numthreads(8,8,1)]void Sentinel(uint3 id:SV_DispatchThreadID){}","Sentinel").cs;
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=160;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;HR(d->CreateBuffer(&bd,nullptr,&cb));
        bd.BindFlags=D3D11_BIND_STREAM_OUTPUT|D3D11_BIND_VERTEX_BUFFER;HR(d->CreateBuffer(&bd,nullptr,&so));
        bd.ByteWidth=128;bd.BindFlags=D3D11_BIND_UNORDERED_ACCESS;bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;bd.StructureByteStride=4;
        HR(d->CreateBuffer(&bd,nullptr,&append));D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};uv.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
        uv.Buffer.NumElements=32;uv.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_APPEND;HR(d->CreateUnorderedAccessView(append.Get(),&uv,&appendUAV));
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        HR(d->CreateSamplerState(&sd,&sampler));D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE,0};HR(d->CreatePredicate(&q,&predicate));
        c->Begin(predicate.Get());c->End(predicate.Get());
    }
    void Bind(){
        c->ClearState();auto* s=srv.srv.Get();c->CSSetShaderResources(11,1,&s);c->PSSetShaderResources(3,1,&s);c->VSSetShaderResources(7,1,&s);
        auto* u=uav.uav.Get();c->CSSetUnorderedAccessViews(3,1,&u,nullptr);
        auto* app=appendUAV.Get();UINT initial=17;c->CSSetUnorderedAccessViews(7,1,&app,&initial);
        c->CSSetShader(shader.Get(),nullptr,0);auto* b=cb.Get();c->CSSetConstantBuffers(3,1,&b);c->VSSetConstantBuffers(2,1,&b);
        auto* sam=sampler.Get();c->CSSetSamplers(2,1,&sam);c->PSSetSamplers(5,1,&sam);
        auto* rt=target.rtv.Get();c->OMSetRenderTargets(1,&rt,target.dsv.Get());
        UINT offset=32;auto* stream=so.Get();c->SOSetTargets(1,&stream,&offset);
        D3D11_VIEWPORT vp{1,2,3,4,.1f,.9f};c->RSSetViewports(1,&vp);D3D11_RECT rect{1,2,3,4};c->RSSetScissorRects(1,&rect);
        c->SetPredication(predicate.Get(),TRUE);
    }
    void CheckState(){
        ComPtr<ID3D11ShaderResourceView> s;c->CSGetShaderResources(11,1,&s);Check(s==srv.srv,"lost CS SRV");
        s.Reset();c->PSGetShaderResources(3,1,&s);Check(s==srv.srv,"lost PS SRV");
        s.Reset();c->VSGetShaderResources(7,1,&s);Check(s==srv.srv,"lost VS SRV");
        ComPtr<ID3D11UnorderedAccessView> u;c->CSGetUnorderedAccessViews(3,1,&u);Check(u==uav.uav,"lost CS UAV");
        u.Reset();c->CSGetUnorderedAccessViews(7,1,&u);Check(u==appendUAV,"lost append UAV");
        ComPtr<ID3D11ComputeShader> cs;c->CSGetShader(&cs,nullptr,nullptr);Check(cs==shader,"lost CS");
        ComPtr<ID3D11Buffer> b;c->CSGetConstantBuffers(3,1,&b);Check(b==cb,"lost CS buffer");
        b.Reset();c->VSGetConstantBuffers(2,1,&b);Check(b==cb,"lost VS buffer");
        b.Reset();c->SOGetTargets(1,&b);Check(b==so,"lost SO buffer");
        ComPtr<ID3D11SamplerState> sam;c->CSGetSamplers(2,1,&sam);Check(sam==sampler,"lost CS sampler");
        sam.Reset();c->PSGetSamplers(5,1,&sam);Check(sam==sampler,"lost PS sampler");
        ComPtr<ID3D11RenderTargetView> rt;ComPtr<ID3D11DepthStencilView> z;c->OMGetRenderTargets(1,&rt,&z);
        Check(rt==target.rtv&&z==target.dsv,"lost OM targets");
        ComPtr<ID3D11Predicate> pred;BOOL value;c->GetPredication(&pred,&value);Check(pred==predicate&&value==TRUE,"lost predicate");
        UINT count=1;D3D11_VIEWPORT vp{};c->RSGetViewports(&count,&vp);Check(count==1&&vp.TopLeftX==1&&vp.TopLeftY==2&&vp.Width==3&&vp.Height==4&&vp.MinDepth==.1f&&vp.MaxDepth==.9f,"lost viewport");
        count=1;D3D11_RECT rect{};c->RSGetScissorRects(&count,&rect);Check(count==1&&rect.left==1&&rect.top==2&&rect.right==3&&rect.bottom==4,"lost scissor");
    }
    void Counter(ID3D11Device* d){
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=4;bd.Usage=D3D11_USAGE_STAGING;bd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;HR(d->CreateBuffer(&bd,nullptr,&staging));
        c->SetPredication(nullptr,FALSE);c->CopyStructureCount(staging.Get(),0,appendUAV.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));
        const auto value=*static_cast<const UINT*>(mapped.pData);c->Unmap(staging.Get(),0);Check(value==17,"append counter changed");
    }
};

void TestWorld(ID3D11Device* d,ID3D11DeviceContext* c,const std::string& code,const WorldPrograms& programs){
    constexpr unsigned w=41,h=35;
    auto z=MeshImage(w,h,DXGI_FORMAT_R32_FLOAT,4),rgb=MeshImage(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,4),mask=MeshImage(w,h,DXGI_FORMAT_R8_UINT,1),motion=MeshImage(w,h,DXGI_FORMAT_R16G16_FLOAT,4);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){const size_t p=size_t(y)*w+x;float depth=.6f;
        if(y<4)depth=1;if(x>=15&&x<=20&&y>8)depth=.3f;memcpy(z.bytes.data()+p*4,&depth,4);
        rgb.bytes[p*4]=char(x*5);rgb.bytes[p*4+1]=char(y*6);rgb.bytes[p*4+2]=char(180);rgb.bytes[p*4+3]=char(255);
        if(x>8&&x<13&&y>14&&y<23)mask.bytes[p]=char(255);}
    auto real=Upload(d,z,rgb,mask,motion,motion);
    MeshParams p;p.width=p.sourceWidth=w;p.height=p.sourceHeight=h;p.excludeCurrentPlayer=1;p.border=1;
    for(unsigned i=0;i<4;++i)p.transform[i*4+i]=1;
    p.sourceInfinity=p.targetInfinity=p.farZ/(p.farZ-p.nearZ);
    auto old=p;auto images=WorldImages(real);afw_finished_world::World runtime;
    Check(runtime.Prepare(d,programs.Get(),w,h),runtime.Failure());Check(!runtime.Valid()&&!runtime.Color(),"setup published unrendered output");
    Check(runtime.TextureBytes()==uint64_t(w)*h*28,"unexpected scratch allocation");
    FinishedEyeWarp oracle(d,c,w,h,code);GameState sentinel(d,c);
    for(unsigned i=0;i<4;++i){
        p.transform[3]=i==0?0:float(i);p.border=i==3?2:1;old=p;
        oracle.Run(p,old,real,real,true,true,true);
        sentinel.Bind();Check(runtime.Execute(p,images,&old,&images),runtime.Failure());sentinel.CheckState();sentinel.Counter(d);c->ClearState();
        Exact(d,c,oracle.output,runtime.Color(),"runtime color differs from validated replay");
        Exact(d,c,oracle.outputDepth,runtime.Depth(),"runtime depth differs from validated replay");
        Exact(d,c,oracle.computedCurrent,runtime.CurrentColor(),"runtime current coverage differs");
        Exact(d,c,oracle.computedHistory,runtime.HistoryColor(),"runtime history coverage differs");
    }
    Check(runtime.Executions()==4,"wrong execution count");
    auto reject=[&](const MeshParams& bad,const afw_finished_world::Images& input,const MeshParams* history,const afw_finished_world::Images* previous){
        const auto count=runtime.Executions();sentinel.Bind();Check(!runtime.Execute(bad,input,history,previous),"invalid request accepted");
        sentinel.CheckState();Check(!runtime.Valid()&&!runtime.Color()&&!runtime.Depth()&&runtime.Executions()==count,"rejected request exposed stale output");c->ClearState();
    };
    auto bad=p;bad.transform[0]=NAN;reject(bad,images,&old,&images);
    bad=p;bad.transform={};reject(bad,images,&old,&images);
    bad=p;bad.sourceWidth++;reject(bad,images,&old,&images);
    bad=p;bad.border=UINT32_MAX;reject(bad,images,&old,&images);
    bad=p;bad.gridPadding[0]=1;reject(bad,images,&old,&images);
    bad=p;bad.nearZ=0;reject(bad,images,&old,&images);
    bad=p;bad.source[0]=bad.source[1];reject(bad,images,&old,&images);
    reject(p,images,&old,nullptr);
    auto missing=images;missing.mask=nullptr;reject(p,missing,&old,&images);
    missing=images;missing.color=real.depth.srv.Get();reject(p,missing,&old,&images);
    bad=old;bad.target[0]-=.01f;reject(p,images,&bad,&images);
    missing=images;missing.motion=nullptr;reject(p,images,&old,&missing);
    Check(runtime.Execute(p,images),runtime.Failure());
    missing=images;missing.color=runtime.Color()->srv.Get();reject(p,missing,&old,&images);
    // A current-only frame clears all old history instead of retaining previous
    // successful output. It must have exactly the current projection's support.
    Check(runtime.Execute(p,images),runtime.Failure());
    auto history=Readback(d,c,Borrow(runtime.HistoryColor()),4),current=Readback(d,c,Borrow(runtime.CurrentColor()),4),output=Readback(d,c,Borrow(runtime.Color()),4);
    for(size_t k=0;k<history.bytes.size();++k)Check(history.bytes[k]==0,"history survived no-history frame");
    for(size_t k=0;k<output.bytes.size();k+=4){Check((output.bytes[k+3]!=0)==(current.bytes[k+3]!=0),"no-history coverage changed");
        if(current.bytes[k+3])for(unsigned channel=0;channel<3;++channel)Check(current.bytes[k+channel]==output.bytes[k+channel],"no-history color changed");}
    Check(!runtime.Prepare(d,programs.Get(),0,h)&&!runtime.Color(),"failed setup exposed output");
    Check(runtime.Prepare(d,programs.Get(),w+1,h+1)&&!runtime.Color(),"resize published old output");
    std::cout<<"WORLD STATE/REJECTION PASS checks="<<checks<<'\n';
}

std::array<afw_finished_world::Camera,3> TestFrame(const fs::path& directory,const MeshParams& now,const MeshParams& old){
    using namespace afw_finished_world;
    static_assert(sizeof(Camera)==304);
    auto load=[&](const char* file){auto data=Read(directory/file);Check(data.size()==sizeof(Camera),"camera fixture size");Camera camera;memcpy(&camera,data.data(),sizeof(camera));return camera;};
    const auto real=load("current.bin"),target=load("target.bin"),history=load("history.bin");FramePlan plan;
    // Capture-induced stalls are deliberately allowed only in this offline
    // formula comparison. Live history must use the owner's bounded interval.
    Check(Plan(real,target,&history,1000000000,plan),"captured current camera rejected");
    Check(plan.hasHistory,plan.historyReason);
    auto close=[](float a,float b,const char* why){Check(std::abs(a-b)<=3e-5f*std::max(1.f,std::abs(b)),why);};
    for(unsigned i=0;i<16;++i){close(plan.current.transform[i],now.transform[i],"renderer current transform differs");
        close(plan.history.transform[i],old.transform[i],"renderer history transform differs");}
    close(plan.current.nearZ,now.nearZ,"near plane differs");close(plan.current.farZ,now.farZ,"far plane differs");
    Check(plan.current.width==now.width&&plan.current.height==now.height&&plan.current.border==now.border,"crop/guard differs");
    Check(plan.history.sourceWidth==old.sourceWidth&&plan.history.sourceHeight==old.sourceHeight&&plan.history.border==old.border,"history grid differs");
    auto rejectHistory=[&](Camera previous,const char* reason){Check(Plan(real,target,&previous,1000000000,plan),"history rejection killed valid current frame");
        Check(!plan.hasHistory&&std::string(plan.historyReason)==reason,"history failed open");};
    auto bad=history;bad.sceneEpoch++;rejectHistory(bad,"generation_or_scene");
    bad=history;bad.generation++;rejectHistory(bad,"generation_or_scene");
    bad=history;bad.sequence--;rejectHistory(bad,"eye_or_sequence");
    bad=history;bad.eye=real.eye;rejectHistory(bad,"eye_or_sequence");
    bad=history;bad.displayTime=real.displayTime;rejectHistory(bad,"age");
    bad=history;bad.displayTime=real.displayTime+1;rejectHistory(bad,"age");
    bad=history;bad.vp[0]=NAN;rejectHistory(bad,"camera");
    bad=history;bad.previousVP={};rejectHistory(bad,"motion_camera");
    bad=history;bad.previousOrigin[0]=NAN;rejectHistory(bad,"motion_origin");
    Check(Plan(real,target,&history,1,plan)&&!plan.hasHistory&&std::string(plan.historyReason)=="age","stale history accepted");
    Check(Plan(real,target,nullptr,0,plan)&&!plan.hasHistory,"first frame needs warmup");
    bad=target;bad.sequence++;Check(!Plan(real,bad,&history,1000000000,plan)&&!plan.hasHistory,"different frame target accepted");
    bad=target;bad.eye=real.eye;Check(!Plan(real,bad,nullptr,0,plan),"same-eye target accepted");
    bad=target;bad.sceneEpoch++;Check(!Plan(real,bad,nullptr,0,plan),"different scene target accepted");
    bad=target;bad.crop[2]++;Check(!Plan(real,bad,nullptr,0,plan),"uncalibrated crop accepted");
    // Hold the projection fixed while changing orientation. Engine matrices
    // are float32; deriving far distance divides by (1 - projection[10]) and
    // magnifies their rounding error. Ordinary rotation must retain history.
    using namespace frame_detail;
    Matrix inverse;Check(Invert(Column(history.view),inverse),"precision fixture inverse");
    const auto projection=Multiply(Column(history.vp),inverse);
    unsigned lost=0;
    for(unsigned i=0;i<256;++i){
        const double yaw=i*.193,pitch=i*.137,roll=i*.071;
        auto y=Identity(),p=Identity(),r=Identity();
        y[0]=y[10]=cos(yaw);y[2]=sin(yaw);y[8]=-sin(yaw);
        p[5]=p[10]=cos(pitch);p[6]=-sin(pitch);p[9]=sin(pitch);
        r[0]=r[5]=cos(roll);r[1]=-sin(roll);r[4]=sin(roll);
        const auto view=Multiply(y,Multiply(p,r));auto rotated=history;
        for(unsigned row=0;row<4;++row)for(unsigned col=0;col<4;++col){
            rotated.view[col*4+row]=float(view[row*4+col]);float sum=0;
            for(unsigned k=0;k<4;++k)sum+=float(projection[row*4+k])*float(view[k*4+col]);
            rotated.vp[col*4+row]=sum;
        }
        Check(Plan(real,target,&rotated,1000000000,plan),"rotation invalidated current frame");
        lost+=!plan.hasHistory;
    }
    std::cout<<"PROJECTION PRECISION rotations=256 rejected="<<lost<<'\n';
    Check(lost==0,"unchanged float32 projection loses history during rotation");
    for(unsigned change=0;change<2;++change){auto changed=history;auto p=projection;
        const double n=-p[11]/p[10],f=p[11]/(1-p[10]);
        const double newNear=change?n*1.01:n,newFar=change?f:f*.5;
        p[10]=newFar/(newFar-newNear);p[11]=-newNear*p[10];
        const auto vp=Multiply(p,Column(history.view));
        for(unsigned row=0;row<4;++row)for(unsigned col=0;col<4;++col)changed.vp[col*4+row]=float(vp[row*4+col]);
        rejectHistory(changed,"projection_changed");
    }
    std::cout<<"FRAME PLAN PASS "<<directory.filename().string()<<'\n';
    return {real,target,history};
}

void TestLive(ID3D11Device* d,ID3D11DeviceContext* c,const WorldPrograms& programs,const std::string& code,
    const std::array<afw_finished_world::Camera,3>& cameras,SourceEye& real,SourceEye& previous){
    using namespace afw_finished_world;
    auto current=cameras[0],target=cameras[1],history=cameras[2],historyTarget=history;
    historyTarget.eye^=1;historyTarget.origin[0]+=4;
    const auto w=current.sourceWidth,h=current.sourceHeight;
    Live live;Check(live.Prepare(d,programs.Get(),{programs.camera->GetBufferPointer(),programs.camera->GetBufferSize()},w,h,target.crop[2],target.crop[3]),live.Failure());
    auto color=Make(d,w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM),depth=Make(d,w*2,h,DXGI_FORMAT_R32_FLOAT),motion=Make(d,w*2,h,DXGI_FORMAT_R16G16_FLOAT);
    auto coverage=Make(d,w*2,h,DXGI_FORMAT_R8_UINT),poisonMask=Make(d,w,h,DXGI_FORMAT_R8_UINT);
    const UINT occupied[]{255,255,255,255};c->ClearUnorderedAccessViewUint(poisonMask.uav.Get(),occupied);
    afw_probe::PlayerMaskResolve producer;ComPtr<ID3D11Texture2D> resolvedMask;
    auto pack=[&](const Camera& camera,SourceEye& source){
        const FLOAT pink[]{1,0,1,1},invalid[]{NAN,NAN,NAN,NAN};
        c->ClearUnorderedAccessViewFloat(color.uav.Get(),pink);c->ClearUnorderedAccessViewFloat(depth.uav.Get(),invalid);c->ClearUnorderedAccessViewFloat(motion.uav.Get(),invalid);
        c->CopySubresourceRegion(color.tex.Get(),0,camera.eye*w,0,0,source.color.tex.Get(),0,nullptr);
        c->CopySubresourceRegion(depth.tex.Get(),0,camera.eye*w,0,0,source.depth.tex.Get(),0,nullptr);
        c->CopySubresourceRegion(motion.tex.Get(),0,camera.eye*w,0,0,source.motion.tex.Get(),0,nullptr);
        c->ClearUnorderedAccessViewUint(coverage.uav.Get(),occupied);
        c->CopySubresourceRegion(coverage.tex.Get(),0,camera.eye*w,0,0,source.mask.tex.Get(),0,nullptr);
        afw_player::RequestV1 request;request.eye=camera.eye;request.sequence=camera.sequence;
        request.finalDepth=depth.tex.Get();request.rect={camera.eye*w,0,0,(camera.eye+1)*w,h,1};
        resolvedMask.Reset();HR(producer.Run(c,request,{coverage.tex.Get(),depth.tex.Get(),coverage.tex.Get(),depth.tex.Get()},&resolvedMask));
        D3D11_TEXTURE2D_DESC layout{};resolvedMask->GetDesc(&layout);
        Check(layout.Width==2*w&&layout.Height==h&&layout.Format==DXGI_FORMAT_R8_UINT,"producer mask must use full packed grid");
        // The export leaves the unrequested half undefined. Make it actively
        // wrong so selecting the wrong half cannot pass against the oracle.
        c->CopySubresourceRegion(resolvedMask.Get(),0,(camera.eye^1)*w,0,0,poisonMask.tex.Get(),0,nullptr);
    };
    auto execute=[&](const Camera& source,const Camera& destination){
        const bool ok=live.Execute(source,destination,color.tex.Get(),depth.tex.Get(),motion.tex.Get(),resolvedMask.Get(),1000000000);
        Check(ok,live.Failure());
    };
    pack(history,previous);execute(history,historyTarget);
    Check(std::string(live.HistoryReason())=="not_supplied","first live frame borrowed unknown history");
    pack(current,real);GameState sentinel(d,c);sentinel.Bind();
    execute(current,target);
    sentinel.CheckState();sentinel.Counter(d);c->ClearState();Check(std::string(live.HistoryReason())=="ready","live failed to retain adjacent source");
    FramePlan plan;Check(Plan(current,target,&history,1000000000,plan)&&plan.hasHistory,"live reference plan");
    FinishedEyeWarp oracle(d,c,plan.current.width,plan.current.height,code,w,h);
    oracle.SourceMotion(previous.depth,plan.historyCameraMotion,previous.camera);
    oracle.Run(plan.current,plan.history,real,previous,true,true,true);
    Exact(d,c,oracle.output,live.Color(),"live frame color mismatch");Exact(d,c,oracle.outputDepth,live.Depth(),"live frame depth mismatch");
    Check(!live.Execute(current,target,color.tex.Get(),depth.tex.Get(),motion.tex.Get(),resolvedMask.Get(),1000000000)&&!live.Color(),"duplicate live frame accepted");
    live.Invalidate();Check(!live.Color(),"reset retained output");
    Check(live.Execute(current,target,color.tex.Get(),depth.tex.Get(),motion.tex.Get(),resolvedMask.Get(),1000000000)&&std::string(live.HistoryReason())=="not_supplied","reset reused old scene");
    live.Invalidate();sentinel.Bind();
    Check(!live.Execute(current,target,color.tex.Get(),depth.tex.Get(),motion.tex.Get(),real.mask.tex.Get(),1000000000)&&
        std::string(live.Failure())=="player_mask_layout"&&!live.Color(),"cropped mask silently accepted for packed producer input");
    sentinel.CheckState();sentinel.Counter(d);c->ClearState();
    Check(!live.Execute(current,target,color.tex.Get(),depth.tex.Get(),motion.tex.Get(),depth.tex.Get(),1000000000)&&
        std::string(live.Failure())=="player_mask_layout"&&!live.Depth(),"wrong mask format accepted");
    execute(current,target);Check(std::string(live.HistoryReason())=="not_supplied","bad input retained history");
    std::cout<<"PACKED PLAYER PRODUCER PASS sourceEye="<<current.eye<<" oppositeEyePoisoned=1\n";
    std::cout<<"LIVE RETENTION PASS sourceEye="<<current.eye<<" textureBytes="<<live.TextureBytes()<<'\n';
}

int main(int argc,char** argv)try {
    Check(argc>=5&&argc<=7,"usage: synthetic|source-gpu-inputs output shader hardware|warp [camera-fixtures [precompiled-directory]]");
    const bool software=std::string(argv[4])=="warp";Check(software||std::string(argv[4])=="hardware","device");
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,software?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));ComPtr<ID3D11InfoQueue> messages;HR(d.As(&messages));
    const auto code=Read(argv[3])+Read(fs::path(argv[3]).parent_path()/"gather.hlsl");WorldPrograms programs(code,argc==7?fs::path(argv[6]):fs::path{});
    TestWorld(d.Get(),c.Get(),code,programs);
    SyntheticFinishedEyeVisibility(d.Get(),c.Get(),code);
    const fs::path root=argv[1],out=argv[2];fs::create_directories(out);
    unsigned cases=0;
    if(root!="synthetic"){
        std::ifstream list(root/"cases.txt");Check(bool(list),"case list missing");std::string name;
        while(std::getline(list,name)){
            if(!name.empty()&&name.back()=='\r')name.pop_back();Check(!name.empty()&&name.find_first_not_of("sample-eye0123456789-")==std::string::npos,"case name");
            auto dir=root/name,dest=out/name;fs::create_directories(dest);
            auto params=[&](const char* file){auto bytes=Read(dir/file);Check(bytes.size()==sizeof(MeshParams),"parameters");MeshParams p;memcpy(&p,bytes.data(),sizeof(p));return p;};
            auto now=params("source-canvas-params.bin"),old=params("source-inputs-history-params.bin");
            std::array<afw_finished_world::Camera,3> cameras;
            if(argc>=6)cameras=TestFrame(fs::path(argv[5])/name,now,old);
            auto load=[&](const char* label){return Load(dir/(std::string(label)+".afw"));};
            auto neutral=MeshImage(now.sourceWidth,now.sourceHeight,DXGI_FORMAT_R16G16_FLOAT,4);
            auto real=Upload(d.Get(),load("source-depth"),load("source-color"),load("source-player-mask"),neutral,neutral);
            auto previous=Upload(d.Get(),load("history-depth"),load("history-color"),load("history-player-mask"),load("history-motion"),neutral);
            previous.camera=Make(d.Get(),old.sourceWidth,old.sourceHeight,DXGI_FORMAT_R16G16_FLOAT);
            if(argc>=6)TestLive(d.Get(),c.Get(),programs,code,cameras,real,previous);
            FinishedEyeWarp oracle(d.Get(),c.Get(),now.width,now.height,code,now.sourceWidth,now.sourceHeight);
            auto cameraBytes=Read(dir/"history-camera-transform.bin");std::array<float,20> camera{};
            Check(cameraBytes.size()==sizeof(camera),"camera size");memcpy(camera.data(),cameraBytes.data(),sizeof(camera));
            oracle.SourceMotion(previous.depth,camera,previous.camera);oracle.Run(now,old,real,previous,true,true,true);
            afw_finished_world::World runtime;Check(runtime.Prepare(d.Get(),programs.Get(),now.width,now.height),runtime.Failure());
            auto inputs=WorldImages(real),history=WorldImages(previous);Check(runtime.Execute(now,inputs,&old,&history),runtime.Failure());
            Exact(d.Get(),c.Get(),oracle.output,runtime.Color(),"capture final color mismatch");Exact(d.Get(),c.Get(),oracle.outputDepth,runtime.Depth(),"capture final depth mismatch");
            Exact(d.Get(),c.Get(),oracle.computedCurrent,runtime.CurrentColor(),"capture current mismatch");Exact(d.Get(),c.Get(),oracle.computedHistory,runtime.HistoryColor(),"capture history mismatch");
            Save(dest/"finished-color.afw",Readback(d.Get(),c.Get(),Borrow(runtime.Color()),4));Save(dest/"finished-depth.afw",Readback(d.Get(),c.Get(),Borrow(runtime.Depth()),4));
            std::cout<<"EXACT "<<name<<" textureBytes="<<runtime.TextureBytes()<<" currentNativePartnerInputs=0\n";++cases;
        }
    }
    c->ClearState();
    for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T size=0;HR(messages->GetMessage(i,nullptr,&size));
        std::vector<char> data(size);auto* m=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(messages->GetMessage(i,m,&size));
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    std::ofstream report(out/"result.json");report<<"{\"complete\":true,\"cases\":"<<cases<<",\"checks\":"<<checks<<",\"runtimeComponent\":true,\"deployed\":false,\"performanceRepresentative\":false}\n";
    std::cout<<"PASS checks="<<checks<<" cases="<<cases<<" runtimeComponent=1 deployed=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
