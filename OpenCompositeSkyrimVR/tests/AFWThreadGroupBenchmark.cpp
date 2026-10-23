// Offline full-eye GPU replay: vary scheduling only, require byte-exact results.
// Uses V68 projection/border policy on saved captures; never writes game files.
#define main AFWUnusedRuntimeReplayMain
#include "AFWRuntimeReplay.cpp"
#undef main
#include "../DrvOpenXR/AFWProjectionDepth.h"
#include <regex>
#include <iomanip>
#include <d3d11sdklayers.h>

struct Variant {
    unsigned x,y;
    std::array<ComPtr<ID3D11ComputeShader>,4> cs;
};
ComPtr<ID3D11ComputeShader> GroupCompile(ID3D11Device* d,std::string source,const char* entry,unsigned x,unsigned y) {
    static const std::regex annotation(R"(\[numthreads\(\s*8\s*,\s*(?:8|16)\s*,\s*1\s*\)\])");
    if(!std::regex_search(source,annotation))throw std::runtime_error("Missing group annotation");
    source=std::regex_replace(source,annotation,"[numthreads("+std::to_string(x)+","+std::to_string(y)+",1)]");
    ComPtr<ID3DBlob> code,error;ComPtr<ID3D11ComputeShader> cs;
    auto hr=D3DCompile(source.data(),source.size(),entry,nullptr,nullptr,entry,"cs_5_0",
        D3DCOMPILE_PACK_MATRIX_ROW_MAJOR|D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<char*>(error->GetBufferPointer());Check(hr);
    ComPtr<ID3D11ShaderReflection> reflection;
    Check(D3DReflect(code->GetBufferPointer(),code->GetBufferSize(),IID_PPV_ARGS(&reflection)));
    UINT rx=0,ry=0,rz=0;reflection->GetThreadGroupSize(&rx,&ry,&rz);
    if(rx!=x||ry!=y||rz!=1)throw std::runtime_error("Shader/dispatch group mismatch");
    Check(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&cs));return cs;
}
int main(int argc,char** argv)try{
    if(argc<4)throw std::runtime_error("provider.cpp output.json [--candidate candidate.cpp] capture-root [capture-root ...]");
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;Check(dev.As(&messages));
    ComPtr<IDXGIDevice> dx;ComPtr<IDXGIAdapter> adapter;Check(dev.As(&dx));Check(dx->GetAdapter(&adapter));
    DXGI_ADAPTER_DESC ad{};Check(adapter->GetDesc(&ad));
    std::wcout<<L"Adapter: "<<ad.Description<<std::endl;
    const auto cpp=Read(argv[1]),warp=Embedded(cpp,"s_warpShaderHLSL"),stereo=Embedded(cpp,"s_stereoScatterShaderHLSL");
    const bool paired=argc>5&&std::string(argv[3])=="--candidate";
    const int firstRoot=paired?5:3;
    std::vector<Variant> variants=paired?std::vector<Variant>{{8,16},{8,16}}:
        std::vector<Variant>{{8,8},{16,8},{8,16},{16,16},{32,4},{32,8}};
    const auto candidate=paired?Read(argv[4]):cpp;
    const char* entries[]{"CSMain","CSDepth","CSColor","CSNativeHands"};
    for(unsigned vi=0;vi<variants.size();++vi){auto& v=variants[vi];
        const auto ws=paired&&vi?Embedded(candidate,"s_warpShaderHLSL"):warp;
        const auto ss=paired&&vi?Embedded(candidate,"s_stereoScatterShaderHLSL"):stereo;
        for(unsigned s=0;s<4;++s)v.cs[s]=GroupCompile(dev.Get(),s==1||s==2?ss:ws,s==0&&ws.find("void CSNativeWorld(")!=std::string::npos?"CSNativeWorld":entries[s],v.x,v.y);
        std::cout<<"Compiled variant="<<vi<<" "<<v.x<<"x"<<v.y<<std::endl;}
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD=D3D11_FLOAT32_MAX;ComPtr<ID3D11SamplerState> sampler;Check(dev->CreateSamplerState(&sd,&sampler));
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=512;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> wcb,scb;Check(dev->CreateBuffer(&bd,nullptr,&wcb));Check(dev->CreateBuffer(&bd,nullptr,&scb));
    constexpr unsigned repeats=64,rounds=24;
    struct Interval {ComPtr<ID3D11Query> disjoint,begin,end;unsigned variant=0;};
    std::vector<Interval> intervals(rounds*variants.size());
    for(auto& t:intervals){D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
        Check(dev->CreateQuery(&q,&t.disjoint));q.Query=D3D11_QUERY_TIMESTAMP;
        Check(dev->CreateQuery(&q,&t.begin));Check(dev->CreateQuery(&q,&t.end));}
    std::ofstream report(argv[2]);if(!report)throw std::runtime_error("Cannot open report");
    report<<std::setprecision(10)<<"{\"standaloneFixture\":true,\"notGameFps\":true,\"vendorId\":"<<ad.VendorId
        <<",\"deviceId\":"<<ad.DeviceId<<",\"samples\":[";bool first=true;uint64_t verifiedPixels=0;
    for(int root=firstRoot;root<argc;++root)for(unsigned sample=0;sample<4;++sample){
        auto name="sample-"+std::to_string(sample)+"-eye-"+std::to_string(sample%2);auto dir=fs::path(argv[root])/name;
        auto wc=Constants(dir/"warp-constants.bin"),sc=Constants(dir/"stereo-constants.bin");
        if(wc[31]!=0||wc[126]!=1||wc[127]!=1||sc[31]!=1||sc[38]!=2||sc[39]!=2||sc[29]!=0)
            throw std::runtime_error("Unsupported capture pipeline or uncaptured input required");
        unsigned w=unsigned(wc[16]),h=unsigned(wc[17]);
        auto current=Read(dir/"target-camera.bin"),history=Read(dir/"history-camera.bin");
        if(current.size()<64||history.size()<64)throw std::runtime_error("Short camera");
        std::array<float,16> cv{},hv{};memcpy(cv.data(),current.data(),64);memcpy(hv.data(),history.data(),64);
        if(!afw_projection::InfiniteDepth(cv.data(),wc[40])||!afw_projection::InfiniteDepth(hv.data(),wc[41]))
            throw std::runtime_error("Invalid game projection");
        wc[42]=ceilf(float(std::min(w,h))*.01f);wc[47]=-2;
        ctx->UpdateSubresource(wcb.Get(),0,nullptr,wc.data(),0,0);ctx->UpdateSubresource(scb.Get(),0,nullptr,sc.data(),0,0);
        auto input=[&](const char* label){auto d=Load(dir/(std::string(label)+".afw"));
            if(d.h.width!=w||d.h.height!=h)throw std::runtime_error("Grid mismatch");return Make(dev.Get(),w,h,DXGI_FORMAT(d.h.format),&d);};
        auto hc=input("history-color"),hd=input("history-depth"),hm=input("history-mask"),mv=input("history-motion"),cm=input("history-camera-motion");
        auto tc=input("target-color"),td=input("target-depth"),tm=input("target-mask"),tv=input("target-motion");
        auto oc=input("other-color"),od=input("other-depth"),om=input("other-mask");
        auto color=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM),motion=Make(dev.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT),depth=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT);
        auto atomic=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT);
        ID3D11ShaderResourceView* ws[13]{hc.srv.Get(),mv.srv.Get(),hd.srv.Get(),tc.srv.Get(),mv.srv.Get(),cm.srv.Get(),oc.srv.Get(),od.srv.Get(),hm.srv.Get(),om.srv.Get(),tm.srv.Get(),td.srv.Get(),tv.srv.Get()};
        ID3D11UnorderedAccessView* wu[4]{color.uav.Get(),nullptr,motion.uav.Get(),depth.uav.Get()};
        ID3D11ShaderResourceView* ss[13]{oc.srv.Get(),od.srv.Get(),depth.srv.Get(),nullptr,nullptr,mv.srv.Get(),cm.srv.Get(),hd.srv.Get(),om.srv.Get(),hm.srv.Get()};
        ID3D11UnorderedAccessView* su[4]{color.uav.Get(),atomic.uav.Get(),nullptr,nullptr};
        const UINT empty[]{~0u,~0u,~0u,~0u};
        auto dispatch=[&](const Variant& v,unsigned stage){
            const bool scatter=stage==1||stage==2;auto* cb=scatter?scb.Get():wcb.Get();auto* sam=sampler.Get();
            // Unbind before changing roles (history UAV depth becomes stereo SRV).
            ctx->ClearState();ctx->CSSetConstantBuffers(0,1,&cb);ctx->CSSetSamplers(0,1,&sam);
            ctx->CSSetShaderResources(0,13,scatter?ss:ws);ctx->CSSetUnorderedAccessViews(0,4,scatter?su:wu,nullptr);
            ctx->CSSetShader(v.cs[stage].Get(),nullptr,0);ctx->Dispatch((w+v.x-1)/v.x,(h+v.y-1)/v.y,1);
        };
        auto pipeline=[&](const Variant& v){dispatch(v,0);ctx->ClearUnorderedAccessViewUint(atomic.uav.Get(),empty);
            dispatch(v,1);dispatch(v,2);dispatch(v,3);ctx->ClearState();};
        // Each intermediate color stage, final MV/depth and atomic winners must match.
        std::array<Dump,7> baseline;
        for(unsigned vi=0;vi<variants.size();++vi){
            auto verify=[&](unsigned stage,Texture& t){auto d=Readback(dev.Get(),ctx.Get(),t,4);
                if(!vi)baseline[stage]=std::move(d);else if(d.bytes!=baseline[stage].bytes)
                    throw std::runtime_error("Non-exact output: "+name+" variant="+std::to_string(vi)+" stage="+std::to_string(stage));
                else verifiedPixels+=uint64_t(w)*h;};
            dispatch(variants[vi],0);verify(0,color);ctx->ClearUnorderedAccessViewUint(atomic.uav.Get(),empty);
            dispatch(variants[vi],1);verify(1,atomic);dispatch(variants[vi],2);verify(2,color);
            dispatch(variants[vi],3);ctx->ClearState();verify(3,color);verify(4,motion);verify(5,depth);
            for(unsigned warm=0;warm<8;++warm)pipeline(variants[vi]);
        }
        // Replay pre-recorded command batches so CPU API/debug-layer overhead cannot
        // starve the GPU between the kernels being compared. Queries remain on the
        // immediate context. This is a shader scheduling benchmark, not game timing.
        std::vector<ComPtr<ID3D11CommandList>> batches(variants.size());
        auto immediate=ctx;ComPtr<ID3D11DeviceContext> deferred;
        Check(dev->CreateDeferredContext(0,&deferred));ctx=deferred;
        for(unsigned vi=0;vi<variants.size();++vi){
            for(unsigned repeat=0;repeat<repeats;++repeat)pipeline(variants[vi]);
            Check(ctx->FinishCommandList(FALSE,&batches[vi]));
        }ctx=immediate;
        for(unsigned warm=0;warm<4;++warm)for(auto& batch:batches)ctx->ExecuteCommandList(batch.Get(),FALSE);
        // Rotating forward/reverse sweeps balance thermal/order effects. All inputs
        // and quality policy stay fixed, all variants perform exactly four kernels.
        std::vector<std::vector<double>> times(variants.size());
        for(unsigned round=0;round<rounds;++round)for(unsigned visit=0;visit<variants.size();++visit){
            unsigned vi=(round%2)?unsigned(variants.size()-1-visit):visit;
            auto& t=intervals[round*variants.size()+visit];t.variant=vi;
            ctx->Begin(t.disjoint.Get());ctx->End(t.begin.Get());
            ctx->ExecuteCommandList(batches[vi].Get(),FALSE);
            ctx->End(t.end.Get());ctx->End(t.disjoint.Get());
        }
        // Queue every balanced interval before waiting; no per-sample CPU sleeps.
        ctx->Flush();
        for(auto& t:intervals){
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT f{};HRESULT hr;
            while((hr=ctx->GetData(t.disjoint.Get(),&f,sizeof(f),0))==S_FALSE)Sleep(1);Check(hr);
            UINT64 a=0,b=0;Check(ctx->GetData(t.begin.Get(),&a,sizeof(a),0));Check(ctx->GetData(t.end.Get(),&b,sizeof(b),0));
            if(f.Disjoint||!f.Frequency||b<a)throw std::runtime_error("Invalid GPU timestamp interval");
            times[t.variant].push_back(double(b-a)*1000/f.Frequency/repeats);
        }
        if(!first)report<<",";first=false;report<<"{\"rootIndex\":"<<root-firstRoot<<",\"sample\":\""<<name<<"\",\"width\":"<<w<<",\"height\":"<<h<<",\"variants\":[";
        for(unsigned vi=0;vi<variants.size();++vi){
            auto sorted=times[vi];std::sort(sorted.begin(),sorted.end());auto med=(sorted[rounds/2-1]+sorted[rounds/2])/2;
            if(vi)report<<",";report<<"{\"x\":"<<variants[vi].x<<",\"y\":"<<variants[vi].y<<",\"medianMs\":"<<med<<",\"rawMs\":[";
            for(size_t j=0;j<times[vi].size();++j){if(j)report<<",";report<<times[vi][j];}report<<"]}";
            std::cout<<"root="<<root-firstRoot<<" "<<name<<" "<<variants[vi].x<<"x"<<variants[vi].y<<" medianMs="<<med<<std::endl;
        }report<<"]}";report.flush();
    }
    unsigned formatWarnings=0;
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());Check(messages->GetMessage(i,m,&size));const std::string desc=m->pDescription;
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING&&desc.find("(FLOAT)")!=std::string::npos&&desc.find("(UNORM)")!=std::string::npos&&desc.find("slot 0")!=std::string::npos){++formatWarnings;continue;}
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(desc);
    }
    report<<"],\"exact\":true,\"verifiedPixelComparisons\":"<<verifiedPixels<<",\"existingFloatUnormWarnings\":"<<formatWarnings<<"}\n";
    std::cout<<"PASS exact captured GPU replay, pixel comparisons="<<verifiedPixels<<std::endl;return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<std::endl;return 1;}
