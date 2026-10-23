#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactColorTrace.h"
#include "../src/AFWCompactRasterPhaseStore.h"
#include "../src/AFWReplayQueryGuard.h"

int main(int argc,char** argv)try{
    Check(argc==3||argc==4,"hardware|warp report [dense|benchmark]");const bool warp=std::string(argv[1])=="warp";
    const bool dense=argc==4;const bool benchmark=dense&&std::string(argv[3])=="benchmark";
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"queue");
    Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"query observation");
    constexpr UINT w=127,h=65;
    auto native=Tex(d.Get(),w*2,h,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
    auto left=Tex(d.Get(),w,h,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
    auto right=Tex(d.Get(),w,h,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
    auto clear=[&](Texture& t,F4 value){Ptr<ID3D11RenderTargetView> v;HR(d->CreateRenderTargetView(t.texture.Get(),nullptr,&v),"RTV");c->ClearRenderTargetView(v.Get(),&value.x);return v;};
    auto nv=clear(native,{0,0,0,1}),lv=clear(left,{.25f,.5f,.75f,1}),rv=clear(right,{.75f,.5f,.25f,1});
    afw_compact_trial::RasterPhaseStore phase;
    D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};D3D11_RECT rect{0,0,LONG(w),LONG(h)};
    c->RSSetViewports(1,&vp);c->RSSetScissorRects(1,&rect);auto raw=rv.Get();c->OMSetRenderTargets(1,&raw,nullptr);
    afw_compact_trial::RasterPhaseStore::Pass pass;Check(pass.Begin(phase,c.Get(),w,h,1),"phase pass");
    pass.Commit();UINT origin=0;auto padded=phase.SampleSource(right.texture.Get(),origin);
    Check(origin==1&&padded!=right.texture.Get()&&phase.Flushes()==0,"sample dirty padded image without materializing");
    c->OMSetRenderTargets(0,nullptr,nullptr);
    auto poison=Tex(d.Get(),1,h,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);clear(poison,{20,20,20,1});
    c->CopySubresourceRegion(padded,0,0,0,0,poison.texture.Get(),0,nullptr);
    // Keep non-default native state across the private compute dispatches.
    raw=nv.Get();c->OMSetRenderTargets(1,&raw,nullptr);
    auto srv=left.srv.Get();c->PSSetShaderResources(19,1,&srv);c->CSSetShaderResources(8,1,&srv);
    auto nativeUav=right.uavs[0].Get();c->CSSetUnorderedAccessViews(1,1,&nativeUav,nullptr);
    afw_compact_trial::ColorTrace trace;Check(trace.Begin(c.Get(),dense),"trace begin");
    Check(trace.Queue(native.texture.Get(),left.texture.Get(),0,0,{{"step",0}}),"left queued");
    Check(trace.Queue(native.texture.Get(),padded,1,origin,{{"step",0}}),"right queued");
    // Queue precedes the original draw/copy. Flush must see its finished work.
    D3D11_BOX box{0,0,0,w,h,1};c->CopySubresourceRegion(native.texture.Get(),0,0,0,0,left.texture.Get(),0,&box);
    box.left=1;box.right=w+1;c->CopySubresourceRegion(native.texture.Get(),0,w,0,0,padded,0,&box);
    trace.Flush(c.Get());
    Ptr<ID3D11RenderTargetView> restored;c->OMGetRenderTargets(1,&restored,nullptr);Check(restored==nv,"native RTV restored");
    Ptr<ID3D11ShaderResourceView> ps,cs;c->PSGetShaderResources(19,1,&ps);c->CSGetShaderResources(8,1,&cs);Check(ps==left.srv&&cs==left.srv,"native SRVs restored");
    Ptr<ID3D11UnorderedAccessView> restoredUav;c->CSGetUnorderedAccessViews(1,1,&restoredUav);Check(restoredUav.Get()==nativeUav,"native UAV restored");
    UINT count=1;D3D11_VIEWPORT actual{};c->RSGetViewports(&count,&actual);Check(count==1&&!memcmp(&vp,&actual,sizeof(vp)),"viewport restored");
    c->ClearState();
    clear(left,{1,0,0,1});Check(trace.Queue(native.texture.Get(),left.texture.Get(),0,0,{{"step",1}}),"changed queued");trace.Flush(c.Get());
    clear(left,{.25f,.5f,.75f,1});Check(trace.Queue(native.texture.Get(),left.texture.Get(),0,0,{{"step",2}}),"recovered queued");
    Check(!trace.Queue(native.texture.Get(),left.texture.Get(),2,0,{}),"invalid eye rejected");
    Check(!trace.Queue(native.texture.Get(),left.texture.Get(),1,1,{}),"missing phase column rejected");
    auto wrong=Tex(d.Get(),w,h,1);Check(!trace.Queue(native.texture.Get(),wrong.texture.Get(),0,0,{}),"wrong format rejected");
    trace.Flush(c.Get());
    Check(trace.Queue(native.texture.Get(),left.texture.Get(),0,0,{{"step",3}}),"query-protected record queued");
    D3D11_QUERY_DESC qd{D3D11_QUERY_PIPELINE_STATISTICS};Ptr<ID3D11Query> active;HR(d->CreateQuery(&qd,&active),"active query");
    c->Begin(active.Get());trace.Flush(c.Get());c->End(active.Get());
    D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};const auto deadline=GetTickCount64()+10000;HRESULT done;
    while((done=c->GetData(active.Get(),&stats,sizeof(stats),0))==S_FALSE){Check(GetTickCount64()<deadline,"query deadline");SwitchToThread();}
    HR(done,"query result");Check(stats.CSInvocations==0,"trace does not contaminate native queries");
    auto report=trace.Finish(c.Get());Check(report["failures"]==4&&report["records"].size()==5,"all records and failures reported");
    Check(report["records"][4]["skippedQuery"]&&report["records"][4]["samples"]==0,"query skip remains explicit");
    const UINT samples=dense?w*h:4096;
    for(unsigned i:{0u,1u,3u})Check(report["records"][i]["samples"]==samples&&report["records"][i]["changedRGB"]==0,"correct eye and phase are exact");
    Check(report["records"][2]["over05"]==samples&&report["records"][2]["maxRGB"]==.75f,"first differing draw retained");
    Check(phase.Flushes()==0,"trace caused no full-size phase copies");
    const auto query=afw_native_mirror::QueryGuard::Inspect(c.Get());Check(!query.Blocked(),"query coverage survived scratch dispatches");
    if(dense){
        // Isolated errors at both image corners are missed by the old grid.
        // Test every accepted format, both origins, alpha-only errors, ties,
        // several scan-loop iterations, and a nonfinite HDR input.
        report["isolatedPixels"]=nlohmann::json::array();
        for(auto format:{DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R10G10B10A2_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R16_UNORM}){
            constexpr UINT fw=513,fh=97;
            auto n=Tex(d.Get(),fw*2,fh,1,nullptr,format),s=Tex(d.Get(),fw+1,fh,1,nullptr,format),one=Tex(d.Get(),1,1,1,nullptr,format);
            c->ClearState();clear(n,{0,0,0,0});clear(s,{0,0,0,0});clear(one,{1,1,1,1});
            c->CopySubresourceRegion(s.texture.Get(),0,1,0,0,one.texture.Get(),0,nullptr);
            c->CopySubresourceRegion(s.texture.Get(),0,fw,fh-1,0,one.texture.Get(),0,nullptr);
            // Column zero must not enter the comparison even with a huge value.
            clear(one,{20,20,20,1});c->CopySubresourceRegion(s.texture.Get(),0,0,0,0,one.texture.Get(),0,nullptr);
            Check(trace.Begin(c.Get(),true)&&trace.Queue(n.texture.Get(),s.texture.Get(),1,1,{}),"isolated trace");
            auto r=trace.Finish(c.Get());auto v=r["records"][0];
            Check(r["failures"]==0&&v["samples"]==fw*fh&&v["changedPixels"]==2&&v["changedRGB"]==2&&v["over05"]==2&&v["maxRGB"]==1.f,"dense isolated counts");
            Check(v["maxRGBPixel"]["x"]==0&&v["maxRGBPixel"]["y"]==0,"maximum tie uses lowest row-major coordinate");
            Check(v["maxRGBPixel"]["native"][0]==0&&v["maxRGBPixel"]["compact"][0]==1.f,"worst pixel values");
            const bool alpha=format==DXGI_FORMAT_R8G8B8A8_UNORM||format==DXGI_FORMAT_R10G10B10A2_UNORM;
            Check(v["changedAlpha"]==(alpha?2:0),"alpha format semantics");
            if(alpha){
                clear(s,{0,0,0,0});clear(one,{0,0,0,1});c->CopySubresourceRegion(s.texture.Get(),0,fw,fh-1,0,one.texture.Get(),0,nullptr);
                Check(trace.Begin(c.Get(),true)&&trace.Queue(n.texture.Get(),s.texture.Get(),1,1,{}),"alpha-only trace");
                auto a=trace.Finish(c.Get())["records"][0];
                Check(a["changedPixels"]==1&&a["changedRGB"]==0&&a["changedAlpha"]==1&&a["maxAlpha"]==1.f&&a["maxAlphaPixel"]["x"]==fw-1&&a["maxAlphaPixel"]["y"]==fh-1,"alpha-only last pixel");
            }
            if(format==DXGI_FORMAT_R11G11B10_FLOAT){
                const uint32_t infinity=31u<<6;c->UpdateSubresource(one.texture.Get(),0,nullptr,&infinity,4,0);c->CopySubresourceRegion(s.texture.Get(),0,fw,fh-1,0,one.texture.Get(),0,nullptr);
                Check(trace.Begin(c.Get(),true)&&trace.Queue(n.texture.Get(),s.texture.Get(),1,1,{}),"nonfinite trace");
                auto a=trace.Finish(c.Get())["records"][0];Check(a["nonfinite"]==1&&a["samples"]==fw*fh,"nonfinite input counted");
            }
            report["isolatedPixels"].push_back(v);
        }
        report["fullResolutionTested"]=true;
        {
            constexpr UINT pw=521,ph=67;const uint16_t values[]={0,1,65,66,655,656,3276,3277,65535};
            auto n=Tex(d.Get(),pw*2,ph,1,nullptr,DXGI_FORMAT_R16_UNORM),s=Tex(d.Get(),pw,ph,1,nullptr,DXGI_FORMAT_R16_UNORM);
            std::vector<uint16_t> data(pw*ph);std::array<UINT,4> expected{};
            for(UINT i=0;i<data.size();++i){data[i]=values[i%9];const float e=float(data[i])/65535.f;
                expected[0]+=e>0;expected[1]+=e>.001f;expected[2]+=e>.01f;expected[3]+=e>.05f;}
            clear(n,{0,0,0,0});c->UpdateSubresource(s.texture.Get(),0,nullptr,data.data(),pw*2,0);
            Check(trace.Begin(c.Get(),true)&&trace.Queue(n.texture.Get(),s.texture.Get(),0,0,{}),"threshold trace");
            const auto v=trace.Finish(c.Get())["records"][0];
            Check(v["changedRGB"]==expected[0]&&v["over001"]==expected[1]&&v["over01"]==expected[2]&&v["over05"]==expected[3],"all dense threshold counts match CPU reference");
            Check(v["maxRGBPixel"]["x"]==8&&v["maxRGBPixel"]["y"]==0,"first tied maximum across scan iterations");
            report["cpuThresholdReferenceTested"]=true;
        }
    }
    if(benchmark){
        Check(!warp,"benchmark hardware only");c->ClearState();constexpr UINT bw=3647,bh=3647,repeats=128;
        auto n=Tex(d.Get(),bw*2,bh,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT),s=Tex(d.Get(),bw,bh,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
        std::vector<uint32_t> noise(bw*bh);uint32_t seed=317;
        for(auto& v:noise){seed=seed*1664525u+1013904223u;v=(960u|(seed&63u))|((960u|((seed>>6)&63u))<<11)|((480u|((seed>>12)&31u))<<22);}
        c->UpdateSubresource(s.texture.Get(),0,nullptr,noise.data(),bw*4,0);c->CopySubresourceRegion(n.texture.Get(),0,0,0,0,s.texture.Get(),0,nullptr);c->CopySubresourceRegion(n.texture.Get(),0,bw,0,0,s.texture.Get(),0,nullptr);
        Check(trace.Begin(c.Get(),true),"benchmark begin");const auto start=GetTickCount64();
        for(UINT i=0;i<repeats;++i){Check(trace.Queue(n.texture.Get(),s.texture.Get(),i&1,0,{}),"benchmark queue");trace.Flush(c.Get());}
        auto result=trace.Finish(c.Get());const auto elapsed=GetTickCount64()-start;
        for(const auto& r:result["records"])Check(r["samples"]==bw*bh&&r["changedRGB"]==0,"benchmark exact count");
        report["benchmark"]={{"comparisons",repeats},{"width",bw},{"height",bh},{"wallMilliseconds",elapsed},{"estimated15120ComparisonSeconds",double(elapsed)*15120/repeats/1000}};
    }
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<uint8_t> bytes(n);auto msg=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,msg,&n);if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<msg->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    report["passed"]=true;report["device"]=warp?"warp":"hardware";report["debugWarnings"]=0;report["deferredOriginalTested"]=true;report["nativeStateRestored"]=true;
    report["paddedSourceWithoutCopies"]=true;report["queryCoveragePreserved"]=true;
    std::ofstream(argv[2])<<report.dump(2);std::cout<<(dense?"full":"sparse")<<" color trace passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
