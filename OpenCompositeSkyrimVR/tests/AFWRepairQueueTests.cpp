// Compare production queued projection with the frozen dense shader on adversarial grids.
#define AFW_GATHER_HELPERS_ONLY
#include "AFWStereoGatherReplay.cpp"
int main(int argc,char** argv)try{
    Check(argc==4,"baseline.cpp candidate.cpp hardware|warp");
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    HR(D3D11CreateDevice(nullptr,std::string(argv[3])=="hardware"?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,
        nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;HR(dev.As(&messages));
    const auto baseline=Embedded(Read(argv[1]),"s_stereoScatterShaderHLSL"),source=Embedded(Read(argv[2]),"s_stereoScatterShaderHLSL");
    auto dense=Build(dev.Get(),baseline,"CSDepth"),build=Build(dev.Get(),source,"CSBuildRepairQueue"),queued=Build(dev.Get(),source,"CSQueuedDepth");
    auto arguments=Build(dev.Get(),source,"CSBuildQueueArgs");
    auto demand=Build(dev.Get(),R"(
RWTexture2D<float4> color:register(u0);RWTexture2D<uint> demand:register(u4);
groupshared uint gaps;
[numthreads(8,16,1)]void main(uint3 tid:SV_DispatchThreadID,uint3 gid:SV_GroupID,uint lane:SV_GroupIndex){
 if(lane==0)gaps=0;GroupMemoryBarrierWithGroupSync();uint w,h;color.GetDimensions(w,h);
 if(tid.x<w&&tid.y<h&&!(color[tid.xy].a>.5))InterlockedOr(gaps,1);
 GroupMemoryBarrierWithGroupSync();if(lane==0)demand[gid.xy]=gaps;
})","main");
    ComPtr<ID3D11Buffer> cb;D3D11_BUFFER_DESC bd{};bd.ByteWidth=512;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;HR(dev->CreateBuffer(&bd,nullptr,&cb));
    afw_repair::Queue queue;
    Check(!queue.Prepare(dev.Get(),0,37),"empty grid accepted");
    Check(queue.Prepare(dev.Get(),4096,4096),"high-resolution grid rejected");
    Check(!afw_repair::Queue::GroupCount(UINT_MAX,1),"dimension overflow");
    unsigned cases=0;uint32_t random=8124;
    for(auto size:{std::array<UINT,2>{1,1},{7,15},{8,16},{65,37},{129,67}}){
        const auto w=size[0],h=size[1];Check(queue.Prepare(dev.Get(),w,h),"valid grid rejected");
        Check(queue.Prepare(dev.Get(),w,h),"same-grid reuse failed");
        auto color=Make(dev.Get(),w,h,DXGI_FORMAT_R32G32B32A32_FLOAT),z=Make(dev.Get(),w,h,DXGI_FORMAT_R32_FLOAT);
        auto mask=Make(dev.Get(),w,h,DXGI_FORMAT_R8_UINT),atomic=Make(dev.Get(),w,h,DXGI_FORMAT_R32_UINT);
        for(unsigned pose=0;pose<12;++pose)for(unsigned coverage=0;coverage<6;++coverage){
            std::vector<std::array<float,4>> pixels(w*h);std::vector<float> depths(w*h);std::vector<uint8_t> masks(w*h);
            for(unsigned i=0;i<w*h;++i){random=random*1664525u+1013904223u;
                bool valid=coverage==0||(coverage==2&&i!=w*h-1)||(coverage==3&&(random%100)!=0)||(coverage==4&&i%3==0);
                pixels[i]={.2f,.4f,.8f,valid?1.f:0.f};
                const float options[]{0,.8699999f,.87f,.8700001f,.95f,.99999994f,1};
                depths[i]=pose<7?options[(i+pose)%7]:float(random&0xffffff)/16777215.f;
                masks[i]=(coverage==5&&i%11==0)?255:0;
            }
            ctx->UpdateSubresource(color.tex.Get(),0,nullptr,pixels.data(),w*16,0);
            ctx->UpdateSubresource(z.tex.Get(),0,nullptr,depths.data(),w*4,0);
            ctx->UpdateSubresource(mask.tex.Get(),0,nullptr,masks.data(),w,0);
            std::array<float,128> c{};c[0]=c[5]=c[10]=c[15]=1;c[16]=w;c[17]=h;c[18]=5;c[19]=100000;
            c[20]=-1.12f;c[21]=.94f;c[22]=1.06f;c[23]=-.93f;
            c[24]=-1.4f;c[25]=.67f;c[26]=1.11f;c[27]=-1.04f;
            c[28]=pose==8?.001f:pose==9?100.f:1;c[30]=coverage%2;c[31]=1;c[32]=w;c[33]=h;c[34]=pose%2;c[35]=(pose/2)%2;c[38]=c[39]=2;
            const float angle=pose==10?1.6f:pose==11?3.14f:float(int(pose)-4)*.04f;
            c[0]=c[10]=cosf(angle);c[2]=sinf(angle);c[8]=-sinf(angle);c[3]=float(int(pose)-6)*7;c[7]=pose%3-1.f;
            c[11]=pose==7?50.f:pose==8?.05f:0; // includes near-plane crossing and all-offscreen frusta
            ctx->UpdateSubresource(cb.Get(),0,nullptr,c.data(),0,0);auto* b=cb.Get();ctx->CSSetConstantBuffers(0,1,&b);
            auto* du=queue.DemandUAV();auto* cu=color.uav.Get();ctx->CSSetUnorderedAccessViews(0,1,&cu,nullptr);ctx->CSSetUnorderedAccessViews(4,1,&du,nullptr);
            ctx->CSSetShader(demand.cs.Get(),nullptr,0);ctx->Dispatch((w+7)/8,(h+15)/16,1);
            ID3D11UnorderedAccessView* empty=nullptr;ctx->CSSetUnorderedAccessViews(4,1,&empty,nullptr);
            ID3D11ShaderResourceView* ss[10]{nullptr,z.srv.Get(),z.srv.Get(),nullptr,nullptr,nullptr,nullptr,z.srv.Get(),mask.srv.Get(),mask.srv.Get()};
            ID3D11UnorderedAccessView* su[3]{color.uav.Get(),atomic.uav.Get(),nullptr};ctx->CSSetShaderResources(0,10,ss);ctx->CSSetUnorderedAccessViews(0,3,su,nullptr);
            const UINT clear[]{~0u,~0u,~0u,~0u};ctx->ClearUnorderedAccessViewUint(atomic.uav.Get(),clear);
            ctx->CSSetShader(dense.cs.Get(),nullptr,0);ctx->Dispatch((w+7)/8,(h+15)/16,1);
            auto expected=Readback(dev.Get(),ctx.Get(),atomic,4);
            ctx->ClearUnorderedAccessViewUint(atomic.uav.Get(),clear);queue.Dispatch(ctx.Get(),build.cs.Get(),arguments.cs.Get(),queued.cs.Get());
            Check(Readback(dev.Get(),ctx.Get(),atomic,4).bytes==expected.bytes,"queued projection changed depth winners");
            ctx->ClearState();++cases;
        }
    }
    // Exercise both dimensions of the indirect grid, exact boundary counts,
    // dense fallback, and reset-to-empty using small per-tile resources.
    auto targetBuild=Build(dev.Get(),source,"CSBuildTargetQueue");
    auto visit=Build(dev.Get(),R"(
StructuredBuffer<uint> queue:register(t14);ByteAddressBuffer args:register(t15);
RWTexture2D<uint> visits:register(u0);
[numthreads(1,1,1)]void main(uint3 group:SV_GroupID){
 uint w,h;visits.GetDimensions(w,h);
 uint entry=group.x+group.y*65535;
 if(!args.Load(16)&&entry>=args.Load(12))return;
 uint index=args.Load(16)?group.x+group.y*w:queue[entry];
 if(index<w*h)InterlockedAdd(visits[uint2(index%w,index/w)],1);
 else InterlockedAdd(visits[uint2(0,0)],99);
})","main");
    unsigned largeCases=0;
    for(auto size:{std::array<UINT,2>{2040,4112},{2048,4096},{3560,3560},{3647,3647},{16384,16384}}){
        const UINT w=size[0],h=size[1],columns=(w+7)/8,rows=(h+15)/16,total=columns*rows;
        Check(queue.Prepare(dev.Get(),w,h),"large supported grid rejected");
        auto visits=Make(dev.Get(),columns,rows,DXGI_FORMAT_R32_UINT);
        auto canary=Make(dev.Get(),1,1,DXGI_FORMAT_R32_UINT);
        ComPtr<ID3D11Resource> demandResource;queue.DemandUAV()->GetResource(&demandResource);
        // Dense, sparse (also >65535 at max grid), then empty after prior work.
        for(unsigned pattern:{1u,2u,0u}){
            std::vector<uint32_t> bits(total);for(unsigned i=0;i<total;++i)bits[i]=pattern==1?3:pattern==2&&i%3==0?1:0;
            ctx->UpdateSubresource(demandResource.Get(),0,nullptr,bits.data(),columns*4,0);
            std::array<float,128> values{};values[16]=w;values[17]=h;
            ctx->UpdateSubresource(cb.Get(),0,nullptr,values.data(),0,0);auto* b=cb.Get();ctx->CSSetConstantBuffers(0,1,&b);
            auto* sentinel=canary.srv.Get();
            // Use independent resources for caller UAV/SRVs, avoiding intentional hazards.
            ctx->CSSetShaderResources(10,1,&sentinel);ctx->CSSetShaderResources(14,1,&sentinel);ctx->CSSetShaderResources(15,1,&sentinel);
            auto* destination=visits.uav.Get();ctx->CSSetUnorderedAccessViews(4,1,&destination,nullptr);
            queue.Build(ctx.Get(),targetBuild.cs.Get(),arguments.cs.Get());
            ComPtr<ID3D11ShaderResourceView> restored;ctx->CSGetShaderResources(10,1,&restored);Check(restored.Get()==sentinel,"build lost caller t10");
            ComPtr<ID3D11UnorderedAccessView> restoredUAV;ctx->CSGetUnorderedAccessViews(4,1,&restoredUAV);Check(restoredUAV.Get()==destination,"build lost caller u4");
            ID3D11UnorderedAccessView* empty=nullptr;ctx->CSSetUnorderedAccessViews(4,1,&empty,nullptr);
            const UINT zero[4]{};ctx->ClearUnorderedAccessViewUint(destination,zero);ctx->CSSetUnorderedAccessViews(0,1,&destination,nullptr);
            queue.Run(ctx.Get(),visit.cs.Get());
            for(unsigned slot:{14u,15u}){restored.Reset();ctx->CSGetShaderResources(slot,1,&restored);Check(restored.Get()==sentinel,"run lost caller t14/t15");}
            ctx->ClearState();auto data=Readback(dev.Get(),ctx.Get(),visits,4);
            for(unsigned i=0;i<total;++i){uint32_t count;memcpy(&count,data.bytes.data()+i*4,4);Check(count==(bits[i]?1u:0u),"large queue missed, duplicated, or overran a tile");}
            ++largeCases;
        }
    }
    ctx->ClearState();queue.Reset();Check(queue.Prepare(dev.Get(),65,37),"resize/recreate failed");
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;HR(messages->GetMessage(i,nullptr,&n));std::vector<char> data(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(messages->GetMessage(i,m,&n));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS production queue cases="<<cases<<" largeCases="<<largeCases<<" exactDepthWinners=1 debugWarnings=0 checks="<<checks<<'\n';
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
