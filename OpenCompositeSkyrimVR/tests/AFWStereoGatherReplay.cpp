// Offline current-frame-first reconstruction. Never linked into the game DLLs.
// Replays complete world/hand chains, with the current target WORLD color poisoned.
#define main AFWUnusedRuntimeReplayMain
#include "AFWRuntimeReplay.cpp"
#undef main
#include <d3d11sdklayers.h>
#include "../DrvOpenXR/AFWProjectionDepth.h"
#include "../DrvOpenXR/AFWRepairQueue.h"
static uint64_t checks=0;
void Check(bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);}
void HR(HRESULT hr){Check(hr);}
#include "AFWBandwidthBenchmark.h"

struct Kernel {ComPtr<ID3D11ComputeShader> cs;UINT x=0,y=0,z=0;};
std::array<float,16> Invert(const std::array<float,128>& values){
    double a[4][8]{};for(int y=0;y<4;++y)for(int x=0;x<4;++x){a[y][x]=values[y*4+x];a[y][x+4]=x==y;}
    for(int x=0;x<4;++x){int pivot=x;for(int y=x+1;y<4;++y)if(std::abs(a[y][x])>std::abs(a[pivot][x]))pivot=y;
        Check(std::abs(a[pivot][x])>1e-10,"singular stereo transform");for(int k=0;k<8;++k)std::swap(a[x][k],a[pivot][k]);
        double f=a[x][x];for(auto& v:a[x])v/=f;
        for(int y=0;y<4;++y)if(y!=x){f=a[y][x];for(int k=0;k<8;++k)a[y][k]-=f*a[x][k];}}
    std::array<float,16> r{};for(int y=0;y<4;++y)for(int x=0;x<4;++x)r[y*4+x]=float(a[y][x+4]);return r;
}
Kernel Build(ID3D11Device* dev,const std::string& source,const char* entry){
    Kernel k;ComPtr<ID3DBlob> code,error;ComPtr<ID3D11ShaderReflection> reflection;
    auto hr=D3DCompile(source.data(),source.size(),entry,nullptr,nullptr,entry,"cs_5_0",
        D3DCOMPILE_PACK_MATRIX_ROW_MAJOR|D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<char*>(error->GetBufferPointer());
    HR(hr);HR(D3DReflect(code->GetBufferPointer(),code->GetBufferSize(),IID_PPV_ARGS(&reflection)));
    reflection->GetThreadGroupSize(&k.x,&k.y,&k.z);Check(k.x&&k.y&&k.z==1,"unsupported workgroup");
    HR(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&k.cs));return k;
}

#ifndef AFW_GATHER_HELPERS_ONLY
int main(int argc,char** argv)try{
    Check(argc==6||argc==7,"usage: capture-root output-dir provider.cpp candidate.hlsl hardware|warp [benchmark|fused|benchmark-fused|quality|benchmark-quality]");
    fs::path root=argv[1],out=argv[2];const std::string option=argc==7?argv[6]:"";
    const bool quality=option=="quality"||option=="benchmark-quality";
    const bool benchmark=option=="benchmark"||option=="benchmark-fused"||option=="benchmark-quality";
    const bool fusedDemand=option=="fused"||option=="benchmark-fused"||quality;
    Check(option.empty()||benchmark||fusedDemand,"unknown option");const bool software=std::string(argv[5])=="warp";
    Check(software||std::string(argv[5])=="hardware","unknown device");
    fs::create_directories(out);ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    HR(D3D11CreateDevice(nullptr,software?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        benchmark?0:D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<IDXGIDevice> dxgi;HR(dev.As(&dxgi));ComPtr<IDXGIAdapter> adapter;HR(dxgi->GetAdapter(&adapter));
    DXGI_ADAPTER_DESC adapterDesc{};HR(adapter->GetDesc(&adapterDesc));std::wcout<<L"adapter="<<adapterDesc.Description<<'\n';
    ComPtr<ID3D11InfoQueue> messages;if(!benchmark)HR(dev.As(&messages));
    const auto source=Read(argv[3]);auto warp=Embedded(source,"s_warpShaderHLSL"),stereo=Embedded(source,"s_stereoScatterShaderHLSL");
    auto extension=Read(argv[4]);const bool production=extension.find("static const char* s_warpShaderHLSL")!=std::string::npos;
    Check(!quality||production,"quality mode requires complete production provider");
    const bool queuedRepair=extension.find("CSBuildRepairQueue")!=std::string::npos;
    const auto productionWarp=production?Embedded(extension,"s_warpShaderHLSL"):warp;
    const auto productionStereo=production?Embedded(extension,"s_stereoScatterShaderHLSL"):stereo;
    if(queuedRepair&&!production)extension=Read(fs::path(argv[4]).parent_path()/"tiled-repair.hlsl")+extension;
    const bool inverseRepair=extension.find("CSInverseDepth")!=std::string::npos;
    const bool tiledRepair=production||extension.find("CSTiledDepth")!=std::string::npos;
    Check(!fusedDemand||tiledRepair,"fused demand requires tiled repair");
    const bool exactRepair=inverseRepair||tiledRepair;
    auto history=Build(dev.Get(),warp,"CSNativeWorld"),hands=Build(dev.Get(),warp,"CSNativeHands");
    Kernel baselineDemand;if(quality)baselineDemand=Build(dev.Get(),warp,"CSNativeWorldDemand");
    auto scatterDepth=Build(dev.Get(),stereo,"CSDepth"),scatterColor=Build(dev.Get(),stereo,"CSColor");
    auto candidateHands=Build(dev.Get(),productionWarp,"CSNativeHands"),candidateColor=Build(dev.Get(),productionStereo,"CSColor");
    auto candidateSource=exactRepair?stereo:warp;
    candidateSource.erase(std::remove(candidateSource.begin(),candidateSource.end(),'\r'),candidateSource.end());
    if(tiledRepair&&!production)ReplaceOne(candidateSource,"[numthreads(8,16,1)]\nvoid CSDepth(uint3 tid : SV_DispatchThreadID)","void OriginalDepth(uint3 tid : SV_DispatchThreadID)");
    candidateSource=production?productionStereo:candidateSource+extension;if(fusedDemand&&!production)candidateSource="#define DEMAND_WIDTH 8\n"+candidateSource;
    auto gather=Build(dev.Get(),candidateSource,queuedRepair?"CSQueuedDepth":tiledRepair?"CSTiledDepth":inverseRepair?"CSInverseDepth":"CSCurrentFirst");
    Kernel buildQueue;if(queuedRepair)buildQueue=Build(dev.Get(),candidateSource,"CSBuildRepairQueue");
    Kernel queueArguments;if(queuedRepair&&production)queueArguments=Build(dev.Get(),candidateSource,"CSBuildQueueArgs");
    Kernel demand;if(tiledRepair&&!production)demand=Build(dev.Get(),candidateSource,"CSRepairDemand");
    Kernel fusedHistory;
    if(production){Check(fusedDemand,"production replay requires fused mode");fusedHistory=Build(dev.Get(),productionWarp,"CSNativeWorldDemand");}
    else if(fusedDemand){auto combined=warp;combined.erase(std::remove(combined.begin(),combined.end(),'\r'),combined.end());
        ReplaceOne(combined,"void WriteNativeWorld(uint3 tid, float2 uv)","bool WriteNativeWorld(uint3 tid, float2 uv)");
        ReplaceOne(combined,"warpedDepthOutput[tid.xy]=nativeHandsDepth[tid.xy];\n    return;","warpedDepthOutput[tid.xy]=nativeHandsDepth[tid.xy];\n    return valid;");
        combined+=Read(fs::path(argv[4]).parent_path()/"fused-demand.hlsl");fusedHistory=Build(dev.Get(),combined,"CSNativeWorldDemand");}
    Kernel audit;if(!exactRepair)audit=Build(dev.Get(),"#define GATHER_AUDIT 1\n"+warp+extension,"CSCurrentFirst");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=512;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> cb;HR(dev->CreateBuffer(&bd,nullptr,&cb));
    bd.ByteWidth=64;ComPtr<ID3D11Buffer> inverseCB;HR(dev->CreateBuffer(&bd,nullptr,&inverseCB));
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;HR(dev->CreateSamplerState(&sd,&sampler));
    std::ofstream report(out/"metrics.json");report<<"{\"oracle\":false,\"deployed\":false,\"samples\":[";
    for(unsigned n=0;n<4;++n){
        const auto name="sample-"+std::to_string(n)+"-eye-"+std::to_string(n%2);auto dir=root/name,dest=out/name;fs::create_directories(dest);
        auto wc=Constants(dir/"warp-constants.bin"),sc=Constants(dir/"stereo-constants.bin");
        auto current=Read(dir/"target-camera.bin"),previous=Read(dir/"history-camera.bin");
        Check(current.size()>=64&&previous.size()>=64,"missing camera");
        std::array<float,16> a{},b{};memcpy(a.data(),current.data(),64);memcpy(b.data(),previous.data(),64);
        Check(afw_projection::InfiniteDepth(a.data(),wc[40])&&afw_projection::InfiniteDepth(b.data(),wc[41]),"unsupported projection");
        wc[42]=ceilf(std::min(wc[16],wc[17])*.01f);wc[47]=-2; // accepted V68 quality policy
        Check(wc[126]==1&&wc[127]==1&&sc[31]==1&&sc[38]==2&&sc[39]==2&&sc[29]==0,"unsupported captured pipeline");
        auto inverse=Invert(sc);ctx->UpdateSubresource(inverseCB.Get(),0,nullptr,inverse.data(),0,0);
        auto* inverseBuffer=inverseCB.Get();ctx->CSSetConstantBuffers(1,1,&inverseBuffer);
        unsigned w=unsigned(wc[16]),h=unsigned(wc[17]);
        auto dump=[&](const char* label){auto d=Load(dir/(std::string(label)+".afw"));Check(d.h.width==w&&d.h.height==h,"wrong grid");return d;};
        auto input=[&](const char* label){auto d=dump(label);return Make(dev.Get(),w,h,DXGI_FORMAT(d.h.format),&d);};
        auto hc=input("history-color"),hd=input("history-depth"),hm=input("history-mask"),mv=input("history-motion"),cm=input("history-camera-motion");
        auto target=dump("target-color"),mask=dump("target-mask"),targetDepth=dump("target-depth"),targetMotion=dump("target-motion");
        // No withheld native partner world color is made available to either pipeline.
        auto poison=target;for(size_t p=0;p<mask.bytes.size();++p)if(uint8_t(mask.bytes[p])!=255){
            poison.bytes[p*4]=char(255);poison.bytes[p*4+1]=0;poison.bytes[p*4+2]=char(255);poison.bytes[p*4+3]=char(255);}
        auto tc=Make(dev.Get(),w,h,DXGI_FORMAT(poison.h.format),&poison);
        auto td=Make(dev.Get(),w,h,DXGI_FORMAT(targetDepth.h.format),&targetDepth),tm=Make(dev.Get(),w,h,DXGI_FORMAT(mask.h.format),&mask);
        auto tv=Make(dev.Get(),w,h,DXGI_FORMAT(targetMotion.h.format),&targetMotion);
        auto oc=input("other-color"),od=input("other-depth"),om=input("other-mask");
        auto color=Make(dev.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM),motion=Make(dev.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT),depth=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT);
        auto atomic=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT),owner=Make(dev.Get(),w,h,DXGI_FORMAT_R8_UINT);
        const unsigned tileW=fusedDemand?8:16;
        auto demandMap=Make(dev.Get(),(w+tileW-1)/tileW,(h+15)/16,DXGI_FORMAT_R32_UINT);
        const unsigned sourceGroups=((w+7)/8)*((h+15)/16);Check(sourceGroups<=65535,"queue dispatch exceeds X limit");
        afw_repair::Queue productionQueue;if(production)Check(productionQueue.Prepare(dev.Get(),w,h),"production queue allocation");
        ComPtr<ID3D11Buffer> queue,args;ComPtr<ID3D11ShaderResourceView> queueSRV;ComPtr<ID3D11UnorderedAccessView> queueUAV;
        if(queuedRepair){D3D11_BUFFER_DESC qd{};qd.ByteWidth=sourceGroups*4;qd.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
            qd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;qd.StructureByteStride=4;HR(dev->CreateBuffer(&qd,nullptr,&queue));
            D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};uv.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;uv.Buffer.NumElements=sourceGroups;uv.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_APPEND;
            HR(dev->CreateUnorderedAccessView(queue.Get(),&uv,&queueUAV));HR(dev->CreateShaderResourceView(queue.Get(),nullptr,&queueSRV));
            qd={};qd.ByteWidth=12;qd.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;const UINT values[]{0,1,1};D3D11_SUBRESOURCE_DATA init{values,0,0};HR(dev->CreateBuffer(&qd,&init,&args));}
        ID3D11ShaderResourceView* ws[13]{hc.srv.Get(),mv.srv.Get(),hd.srv.Get(),tc.srv.Get(),mv.srv.Get(),cm.srv.Get(),oc.srv.Get(),od.srv.Get(),hm.srv.Get(),om.srv.Get(),tm.srv.Get(),td.srv.Get(),tv.srv.Get()};
        ID3D11UnorderedAccessView* wu[5]{color.uav.Get(),nullptr,motion.uav.Get(),depth.uav.Get(),nullptr};
        ID3D11ShaderResourceView* ss[12]{oc.srv.Get(),od.srv.Get(),depth.srv.Get(),nullptr,nullptr,mv.srv.Get(),cm.srv.Get(),hd.srv.Get(),om.srv.Get(),hm.srv.Get(),nullptr,nullptr};
        ID3D11UnorderedAccessView* su[3]{color.uav.Get(),atomic.uav.Get(),nullptr};
        auto dispatch=[&](const Kernel& k,const std::array<float,128>& c,ID3D11ShaderResourceView** s,unsigned ns,ID3D11UnorderedAccessView** u,unsigned nu,unsigned gx=0,ID3D11Buffer* indirect=nullptr){
            ctx->UpdateSubresource(cb.Get(),0,nullptr,c.data(),0,0);auto* b=cb.Get();auto* sam=sampler.Get();
            ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetSamplers(0,1,&sam);ctx->CSSetShaderResources(0,ns,s);ctx->CSSetUnorderedAccessViews(0,nu,u,nullptr);
            ctx->CSSetShader(k.cs.Get(),nullptr,0);
            if(indirect)ctx->DispatchIndirect(indirect,0);else ctx->Dispatch(gx?gx:(w+k.x-1)/k.x,gx?1:(h+k.y-1)/k.y,1);
            ID3D11ShaderResourceView* nulls[13]{};ID3D11UnorderedAccessView* nuavs[5]{};
            ctx->CSSetShaderResources(0,13,nulls);ctx->CSSetUnorderedAccessViews(0,5,nuavs,nullptr);ctx->CSSetShader(nullptr,nullptr,0);
        };
        const auto baselineWC=wc,baselineSC=sc;
        bool recordQualityStages=quality&&!benchmark;
        auto chain=[&](bool candidate){
            wc=baselineWC;sc=baselineSC;
            if(candidate&&quality){
                wc[42]=ceilf(std::min(wc[16],wc[17])*.02f);
                wc[43]=ceilf(std::min(wc[16],wc[17])*.01f);wc[47]=-3;
                sc[40]=wc[42];
            }
            if((candidate||quality)&&fusedDemand){wu[4]=production?productionQueue.DemandUAV():demandMap.uav.Get();dispatch(candidate?fusedHistory:baselineDemand,wc,ws,13,wu,5);wu[4]=nullptr;}
            else dispatch(candidate&&!exactRepair?gather:history,wc,ws,13,wu,4);
            if(candidate&&recordQualityStages)Save(dest/"candidate-history.afw",Readback(dev.Get(),ctx.Get(),color,4));
            if(candidate&&inverseRepair)dispatch(gather,sc,ss,10,su,3);
            else if(!candidate||tiledRepair){const UINT empty[]{~0u,~0u,~0u,~0u};ctx->ClearUnorderedAccessViewUint(atomic.uav.Get(),empty);
                if((candidate||quality)&&tiledRepair){
                    if(production){
                        ctx->UpdateSubresource(cb.Get(),0,nullptr,sc.data(),0,0);
                        auto* b=cb.Get();auto* sam=sampler.Get();ctx->CSSetConstantBuffers(0,1,&b);ctx->CSSetSamplers(0,1,&sam);
                        ctx->CSSetShaderResources(0,10,ss);ctx->CSSetUnorderedAccessViews(0,3,su,nullptr);
                        productionQueue.Dispatch(ctx.Get(),buildQueue.cs.Get(),queueArguments.cs.Get(),gather.cs.Get());
                        ID3D11ShaderResourceView* ns[12]{};ID3D11UnorderedAccessView* nu[5]{};
                        ctx->CSSetShaderResources(0,12,ns);ctx->CSSetUnorderedAccessViews(0,5,nu,nullptr);
                    }else{
                    ID3D11UnorderedAccessView* du[4]{color.uav.Get(),nullptr,nullptr,demandMap.uav.Get()};
                    if(!fusedDemand)dispatch(demand,sc,ss,10,du,4);
                    ss[10]=demandMap.srv.Get();
                    if(queuedRepair){auto* q=queueUAV.Get();const UINT reset=0;ctx->CSSetUnorderedAccessViews(4,1,&q,&reset);
                        ID3D11UnorderedAccessView* qu[5]{nullptr,nullptr,nullptr,nullptr,q};
                        dispatch(buildQueue,sc,ss,11,qu,5,(sourceGroups+63)/64);ctx->CopyStructureCount(args.Get(),0,q);
                        ss[11]=queueSRV.Get();dispatch(gather,sc,ss,12,su,3,0,args.Get());ss[11]=nullptr;
                    }else dispatch(gather,sc,ss,11,su,3);
                    ss[10]=nullptr;
                    }
                }else dispatch(scatterDepth,sc,ss,10,su,3);}
            if(!candidate||exactRepair)dispatch(candidate?candidateColor:scatterColor,sc,ss,10,su,3);
            if(candidate&&recordQualityStages)Save(dest/"candidate-stereo.afw",Readback(dev.Get(),ctx.Get(),color,4));
            dispatch(candidate?candidateHands:hands,wc,ws,13,wu,4);
            if(candidate)recordQualityStages=false;
        };
        chain(false);auto baseline=Readback(dev.Get(),ctx.Get(),color,4);Save(dest/"baseline.afw",baseline);
        auto baselineWinners=Readback(dev.Get(),ctx.Get(),atomic,4);
        auto baselineDepth=Readback(dev.Get(),ctx.Get(),depth,4),baselineMotion=Readback(dev.Get(),ctx.Get(),motion,4);
        chain(true);auto result=Readback(dev.Get(),ctx.Get(),color,4),resultDepth=Readback(dev.Get(),ctx.Get(),depth,4),resultMotion=Readback(dev.Get(),ctx.Get(),motion,4);
        Save(dest/"candidate.afw",result);Preview(dest/"baseline.bmp",baseline);Preview(dest/"candidate.bmp",result);
        if(exactRepair&&!quality){
            auto winners=Readback(dev.Get(),ctx.Get(),atomic,4);
            Check(winners.bytes==baselineWinners.bytes,"inverse search changed forward depth winners");
            Check(result.bytes==baseline.bytes,"inverse repair changed final color");
            Check(resultDepth.bytes==baselineDepth.bytes,"repair changed final depth");
            Check(resultMotion.bytes==baselineMotion.bytes,"repair changed final motion");
        }
        uint64_t native=0,changed=0,skyBlackBefore=0,skyBlackAfter=0;double mae=RGBMAE(baseline,result);
        for(size_t p=0;p<mask.bytes.size();++p){const auto offset=p*4;
            changed+=memcmp(result.bytes.data()+offset,baseline.bytes.data()+offset,3)!=0;
            float z;memcpy(&z,targetDepth.bytes.data()+offset,4);
            auto black=[&](const Dump& d){return d.bytes[offset]==0&&d.bytes[offset+1]==0&&d.bytes[offset+2]==0;};
            if(z==1){skyBlackBefore+=black(baseline);skyBlackAfter+=black(result);}
            if(uint8_t(mask.bytes[p])==255){++native;
                Check(memcmp(result.bytes.data()+offset,target.bytes.data()+offset,3)==0,"native hand RGB changed");
                Check(memcmp(resultDepth.bytes.data()+offset,targetDepth.bytes.data()+offset,4)==0,"native hand depth changed");
                Check(memcmp(resultMotion.bytes.data()+offset,targetMotion.bytes.data()+offset,4)==0,"native hand motion changed");}
        }
        // Perturb forbidden target-world color again; a stable result proves
        // that poisoning did not merely select one plausible-looking substitute.
        for(size_t p=0;p<mask.bytes.size();++p)if(uint8_t(mask.bytes[p])!=255)memset(poison.bytes.data()+p*4,0,4);
        ctx->UpdateSubresource(tc.tex.Get(),0,nullptr,poison.bytes.data(),poison.h.rowBytes,0);chain(true);
        Check(Readback(dev.Get(),ctx.Get(),color,4).bytes==result.bytes,"target world color leaked");
        std::array<uint64_t,4> counts{};
        if(!exactRepair){wu[4]=owner.uav.Get();dispatch(audit,wc,ws,13,wu,5);wu[4]=nullptr;auto ownership=Readback(dev.Get(),ctx.Get(),owner,1);
            for(auto v:ownership.bytes){Check(uint8_t(v)<4,"unknown owner");++counts[uint8_t(v)];}Save(dest/"ownership.afw",ownership);}
        if(n)report<<',';report<<"{\"name\":\""<<name<<"\",\"changedWorldOrBackgroundPixels\":"<<changed
            <<",\"baselineDifferenceRGBMAE\":"<<mae<<",\"handPixelsExact\":"<<native<<",\"currentPixels\":"<<(exactRepair?"null":std::to_string(counts[1]))
            <<",\"historyPixels\":"<<(exactRepair?"null":std::to_string(counts[2]))<<",\"gapPixelsBeforeFill\":"<<(exactRepair?"null":std::to_string(counts[0]))<<",\"repairExact\":"<<(exactRepair&&!quality?"true":"null")<<",\"skyBlackBefore\":"<<skyBlackBefore<<",\"skyBlackAfter\":"<<skyBlackAfter<<'}';
        std::cout<<"REPLAY "<<name<<" handPixelsExact="<<native<<" current="<<counts[1]<<" history="<<counts[2]<<" gaps="<<counts[0]
            <<" changed="<<changed<<" baselineDifferenceRGBMAE="<<mae<<" skyBlack="<<skyBlackBefore<<"->"<<skyBlackAfter<<'\n';
        if(benchmark)BandwidthBenchmark(dev.Get(),ctx.Get(),name.c_str(),chain,true);
    }
    ctx->ClearState();ctx->Flush();unsigned existingWarnings=0;
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;HR(messages->GetMessage(i,nullptr,&size));std::vector<char> bytes(size);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(messages->GetMessage(i,m,&size));std::string description=m->pDescription;
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING&&description.find("(FLOAT)")!=std::string::npos&&description.find("(UNORM)")!=std::string::npos&&description.find("slot 0")!=std::string::npos){++existingWarnings;continue;}
        Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);
    }
    report<<"],\"existingFloatUnormWarnings\":"<<existingWarnings<<",\"checks\":"<<checks<<"}\n";
    std::cout<<"PASS checks="<<checks<<" existingFloatUnormWarnings="<<existingWarnings<<" worldQualityNotCertified=1\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
#endif
