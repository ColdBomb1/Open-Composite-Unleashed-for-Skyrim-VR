#define NOMINMAX
#include "../src/AFWCompactBindingScope.h"
#include "../src/AFWCompactTransfers.h"
#include "../src/AFWCompactRasterPass.h"
#include <d3d11sdklayers.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace afw_compact_resources;
using JSON=nlohmann::json;
static void Check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
static void HR(HRESULT h,const char* why){Check(SUCCEEDED(h),why);}
static D3D11_TEXTURE2D_DESC Desc(UINT w,UINT h,UINT mips=1){
    D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=mips;d.ArraySize=1;
    d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;
    d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET|D3D11_BIND_UNORDERED_ACCESS;return d;
}
static Ptr<ID3D11Texture2D> Texture(ID3D11Device* d,D3D11_TEXTURE2D_DESC desc){
    Ptr<ID3D11Texture2D> r;HR(d->CreateTexture2D(&desc,nullptr,&r),"texture");return r;
}
static Ptr<ID3D11ShaderResourceView> SRV(ID3D11Device* d,ID3D11Texture2D* t){
    Ptr<ID3D11ShaderResourceView> r;HR(d->CreateShaderResourceView(t,nullptr,&r),"srv");return r;
}
static Ptr<ID3D11RenderTargetView> RTV(ID3D11Device* d,ID3D11Texture2D* t){
    Ptr<ID3D11RenderTargetView> r;HR(d->CreateRenderTargetView(t,nullptr,&r),"rtv");return r;
}
static Ptr<ID3D11UnorderedAccessView> UAV(ID3D11Device* d,ID3D11Texture2D* t){
    Ptr<ID3D11UnorderedAccessView> r;HR(d->CreateUnorderedAccessView(t,nullptr,&r),"uav");return r;
}
static Allocation Rule(ID3D11Texture2D* t,UINT width,UINT id,bool full=false){
    Allocation a;a.native=t;t->GetDesc(&a.rule.native);a.rule.compact=a.rule.native;
    a.rule.key={afw_compact_targets::Kind::Provider,id};a.rule.compact.Width=width;
    a.rule.storage=Storage::CompactScene;a.rule.fullMipChain=full;
    if(full)a.rule.compact.MipLevels=afw_compact_targets::MipCount(width,a.rule.native.Height);
    return a;
}
static std::vector<float> Read(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t){
    D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);auto staging=desc;
    staging.Usage=D3D11_USAGE_STAGING;staging.BindFlags=0;staging.MiscFlags=0;staging.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    auto s=Texture(d,staging);c->CopyResource(s.Get(),t);D3D11_MAPPED_SUBRESOURCE m{};
    HR(c->Map(s.Get(),0,D3D11_MAP_READ,0,&m),"read");std::vector<float> p(desc.Width*desc.Height*4);
    for(UINT y=0;y<desc.Height;++y)memcpy(p.data()+y*desc.Width*4,(char*)m.pData+y*m.RowPitch,desc.Width*16);
    c->Unmap(s.Get(),0);return p;
}
static Ptr<ID3DBlob> Compile(const char* code,const char* entry,const char* profile){
    Ptr<ID3DBlob> r,e;auto hr=D3DCompile(code,strlen(code),nullptr,nullptr,nullptr,entry,profile,D3DCOMPILE_ENABLE_STRICTNESS,0,&r,&e);
    if(FAILED(hr)&&e)std::cerr<<(const char*)e->GetBufferPointer();HR(hr,"compile");return r;
}
static const char* Program=R"(
Texture2D<float4> source:register(t0);
RWTexture2D<float4> result:register(u0);
struct Vertex {float4 pos:SV_Position;};
Vertex vs(uint id:SV_VertexID){Vertex v;float2 uv=float2((id<<1)&2,id&2);v.pos=float4(uv*float2(2,-2)+float2(-1,1),0,1);return v;}
float4 scene(Vertex v):SV_Target{return float4(v.pos.xy,7,1);}
[numthreads(8,8,1)]void post(uint3 id:SV_DispatchThreadID){uint w,h;result.GetDimensions(w,h);if(id.x<w&&id.y<h)result[id.xy]=source.Load(int3(id.xy,0))+float4(3,5,11,0);}
float4 final(Vertex v):SV_Target{return source.Load(int3(v.pos.xy,0))*float4(2,3,4,1);}
)";
static size_t Transfers(ID3D11Device* d,ID3D11DeviceContext* c){
    using K=afw_native_resource::Kind;using Op=afw_native_resource::Operation;
    c->ClearState();size_t checked=0;
    // The visibility result and its CPU staging copy retain their native byte
    // size, but the offscreen path must not change native visibility decisions.
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=64;bd.Usage=D3D11_USAGE_DEFAULT;
    bd.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;bd.StructureByteStride=4;
    std::array<UINT,16> zero{},values;for(UINT i=0;i<16;++i)values[i]=13*i+7;
    D3D11_SUBRESOURCE_DATA initial{zero.data(),0,0};Ptr<ID3D11Buffer> native,staging;
    HR(d->CreateBuffer(&bd,&initial,&native),"native visibility");auto sd=bd;sd.BindFlags=0;sd.Usage=D3D11_USAGE_STAGING;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    HR(d->CreateBuffer(&sd,&initial,&staging),"native visibility readback");
    const std::array<BufferAllocation,2> buffers{{{native.Get(),bd},{staging.Get(),sd}}};Map map;
    Check(map.Prepare(d,105,{},buffers),"buffer map");
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};ud.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;ud.Buffer.NumElements=16;
    Ptr<ID3D11UnorderedAccessView> nv,mv;HR(d->CreateUnorderedAccessView(native.Get(),&ud,&nv),"native visibility view");
    Check(map.Resolve(nv.Get(),mv),"buffer UAV map");
    UINT clear[4]={0,0,0,0};Op clearOp{K::ClearUint};clearOp.view=nv.Get();clearOp.data=clear;
    Check(MirrorTransfer(c,map,clearOp)==Transfer::Issued,"buffer clear");++checked;
    Op update{K::Update};update.destination=native.Get();update.data=values.data();
    Check(MirrorTransfer(c,map,update)==Transfer::Issued,"buffer upload");++checked;
    Op copy{K::Copy};copy.source=native.Get();copy.destination=staging.Get();
    Check(MirrorTransfer(c,map,copy)==Transfer::Issued,"buffer staging copy");++checked;
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(map.Resource(staging.Get()),0,D3D11_MAP_READ,0,&m),"owned readback");
    Check(!memcmp(m.pData,values.data(),64),"owned visibility values");c->Unmap(map.Resource(staging.Get()),0);
    HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"native readback");
    Check(!memcmp(m.pData,zero.data(),64),"native visibility unchanged");c->Unmap(staging.Get(),0);
    Op cpu{K::Map};cpu.destination=staging.Get();cpu.map=D3D11_MAP_READ;
    Check(MirrorTransfer(c,map,cpu)==Transfer::CPUReadback,"explicit native CPU boundary");++checked;
    auto counterDesc=ud;counterDesc.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_COUNTER;Ptr<ID3D11UnorderedAccessView> counter;
    HR(d->CreateUnorderedAccessView(native.Get(),&counterDesc,&counter),"counter view");
    Check(!map.Resolve(counter.Get(),mv),"unowned counter rejected");++checked;
    map.Reset();
    // Cube face/mip copies preserve subresource identity. GenerateMips runs on
    // the independent-size companion, not on the game's cube history.
    auto td=Desc(32,32,6);td.ArraySize=6;td.MiscFlags=D3D11_RESOURCE_MISC_TEXTURECUBE|D3D11_RESOURCE_MISC_GENERATE_MIPS;
    auto cube=Texture(d,td),other=Texture(d,td);auto ar=Rule(cube.Get(),32,1);ar.rule.storage=Storage::IndependentNative;
    auto br=Rule(other.Get(),32,2);br.rule.storage=Storage::IndependentNative;
    std::array<Allocation,2> cubes{ar,br};Check(map.Prepare(d,106,cubes),"cube map");
    D3D11_RENDER_TARGET_VIEW_DESC rd{};rd.Format=td.Format;rd.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2DARRAY;rd.Texture2DArray.ArraySize=1;
    const float color[4]={2,4,8,1};
    for(UINT face=0;face<6;++face){rd.Texture2DArray.FirstArraySlice=face;Ptr<ID3D11RenderTargetView> rt;
        HR(d->CreateRenderTargetView(cube.Get(),&rd,&rt),"face RTV");Op op{K::ClearColor};op.view=rt.Get();op.data=color;
        Check(MirrorTransfer(c,map,op)==Transfer::Issued,"cube clear");++checked;
        Op cp{K::CopyRegion};cp.source=cube.Get();cp.destination=other.Get();cp.sourceSubresource=cp.subresource=face*6;
        Check(MirrorTransfer(c,map,cp)==Transfer::Issued,"face copy");++checked;
    }
    auto whole=SRV(d,other.Get());Op mip{K::Mips};mip.view=whole.Get();Check(MirrorTransfer(c,map,mip)==Transfer::Issued,"cube mips");++checked;
    auto ct=td;ct.Usage=D3D11_USAGE_STAGING;ct.BindFlags=ct.MiscFlags=0;ct.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    auto cubeReadback=Texture(d,ct);c->CopyResource(cubeReadback.Get(),map.Texture(other.Get()));
    for(UINT face=0;face<6;++face)for(UINT level=0;level<6;++level){UINT sub=face*6+level;
        HR(c->Map(cubeReadback.Get(),sub,D3D11_MAP_READ,0,&m),"cube result");Check(!memcmp(m.pData,color,16),"cube face/mip contents");c->Unmap(cubeReadback.Get(),sub);}
    Op partial{K::CopyRegion};partial.source=cube.Get();partial.destination=other.Get();partial.x=1;
    Check(MirrorTransfer(c,map,partial)==Transfer::Rejected,"partial unqualified copy");++checked;
    map.Reset();
    // BC6H compression produces uint4 blocks in a texture with quarter the
    // pixel dimensions. This is a bit copy, not a stereo-size error.
    auto blocksDesc=Desc(8,8,4);blocksDesc.Format=DXGI_FORMAT_R32G32B32A32_UINT;blocksDesc.ArraySize=6;blocksDesc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    auto bcDesc=Desc(32,32,4);bcDesc.Format=DXGI_FORMAT_BC6H_UF16;bcDesc.ArraySize=6;bcDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;bcDesc.MiscFlags=D3D11_RESOURCE_MISC_TEXTURECUBE;
    auto blocks=Texture(d,blocksDesc),bc=Texture(d,bcDesc);auto blockRule=Rule(blocks.Get(),8,3);blockRule.rule.storage=Storage::IndependentNative;
    auto bcRule=Rule(bc.Get(),32,4);bcRule.rule.storage=Storage::IndependentNative;
    std::array<Allocation,2> bcAllocations{blockRule,bcRule};Check(map.Prepare(d,107,bcAllocations),"BC6H map");
    for(UINT face=0;face<6;++face)for(UINT level=0;level<4;++level){UINT size=8>>level;std::vector<UINT> bytes(size*size*4,face*16+level);
        c->UpdateSubresource(map.Texture(blocks.Get()),face*4+level,nullptr,bytes.data(),size*16,0);}
    copy.source=blocks.Get();copy.destination=bc.Get();Check(MirrorTransfer(c,map,copy)==Transfer::Issued,"block compression copy");++checked;
    auto bcStageDesc=bcDesc;bcStageDesc.Usage=D3D11_USAGE_STAGING;bcStageDesc.BindFlags=bcStageDesc.MiscFlags=0;bcStageDesc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    auto bcStage=Texture(d,bcStageDesc);c->CopyResource(bcStage.Get(),map.Texture(bc.Get()));
    for(UINT face=0;face<6;++face)for(UINT level=0;level<4;++level){UINT size=8>>level,sub=face*4+level;
        HR(c->Map(bcStage.Get(),sub,D3D11_MAP_READ,0,&m),"block result");
        for(UINT y=0;y<size;++y)for(UINT x=0;x<size*4;++x)Check(reinterpret_cast<UINT*>((char*)m.pData+y*m.RowPitch)[x]==face*16+level,"BC6H byte preservation");
        c->Unmap(bcStage.Get(),sub);}
    map.Reset();
    return checked;
}
static JSON ProducerStorage(ID3D11Device* d,ID3D11DeviceContext* c){
    c->ClearState();constexpr UINT w=32,h=19;auto native=Texture(d,Desc(2*w,h));auto rule=Rule(native.Get(),w,0);
    const auto bytes=TextureStorage::Cost(rule.rule.compact);auto storage=std::make_shared<TextureStorage>(bytes*2,2);
    Map first,second;Check(first.Prepare(d,1,{&rule,1},{},storage),"pooled map begins");
    auto one=first.Texture(native.Get());std::vector<float> pixels(w*h*4,7);c->UpdateSubresource(one,0,nullptr,pixels.data(),w*16,0);
    Check(first.Acquire(1)&&!first.Reset(),"pooled active binding cannot reset");first.Release();
    auto token=first.Detach(native.Get(),one);Check(token.Texture()==one&&first.Reset(),"pooled image detached");
    Check(second.Prepare(d,2,{&rule,1},{},storage)&&second.Texture(native.Get())!=one,"detached reader prevents overwrite");
    Map exhausted;Check(!exhausted.Prepare(d,3,{&rule,1},{},storage)&&!exhausted.Generation(),"pinned pool capacity rejects atomically");
    auto held=token.Take();Check(held.image.Get()==one&&held.lease&&!token.Texture(),"detached ownership retains pool lease");
    Check(Read(d,c,held.image.Get())==pixels,"detached pixels survive map reset and pressure");
    Check(second.Reset(),"other pooled map resets");const auto allocations=storage->Allocations();
    for(UINT frame=4;frame<68;++frame){Map map;Check(map.Prepare(d,frame,{&rule,1},{},storage),"repeated pooled generation");
        Check(map.Texture(native.Get())!=one,"held previous image excluded every frame");
        afw_compact_work::Identity id{};UINT size=sizeof(id);HR(map.Texture(native.Get())->GetPrivateData(afw_compact_work::ResourceTag,&size,&id),"pooled generation tag");
        Check(id.generation==frame,"reused image receives new generation");
        Check(storage->Allocations()==allocations,"steady producer allocates no new textures");
    }
    Check(Read(d,c,held.image.Get())==pixels,"long-lived detached reader unchanged");held={};
    Check(storage->Pinned()==0&&storage->Reuses()==64,"pool leases release");
    auto resized=Texture(d,Desc(2*(w+1),h));auto changed=Rule(resized.Get(),w+1,1);
    Map sizeChange;Check(sizeChange.Prepare(d,100,{&changed,1},{},storage),"resize retires only unused pool storage");
    D3D11_TEXTURE2D_DESC actual{};sizeChange.Texture(resized.Get())->GetDesc(&actual);Check(actual.Width==w+1,"resize exact descriptor");
    auto tooSmall=std::make_shared<TextureStorage>(bytes-1,1);Map over;
    Check(!over.Prepare(d,101,{&rule,1},{},tooSmall)&&!over.Images(),"pool byte limit enforced");
    auto wrongFormat=rule.rule.compact;wrongFormat.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
    Check(TextureStorage::Cost(wrongFormat)==bytes/2,"pool accounts format size");
    return {{"passed",true},{"steadyFrames",64},{"steadyAllocations",allocations},{"detachedReaderProtected",true},
        {"pressureRejected",true},{"resizeTested",true},{"byteBudgetTested",true}};
}
int main(int argc,char** argv)try{
    Check(argc==3,"usage: hardware|warp report.json");bool warp=std::string(argv[1])=="warp";
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level;
    const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        levels,2,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    auto vb=Compile(Program,"vs","vs_5_0"),pb=Compile(Program,"scene","ps_5_0"),fb=Compile(Program,"final","ps_5_0"),cb=Compile(Program,"post","cs_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> scene,final;Ptr<ID3D11ComputeShader> post;
    HR(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs),"vs");
    HR(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&scene),"scene ps");
    HR(d->CreatePixelShader(fb->GetBufferPointer(),fb->GetBufferSize(),nullptr,&final),"final ps");
    HR(d->CreateComputeShader(cb->GetBufferPointer(),cb->GetBufferSize(),nullptr,&post),"post cs");
    size_t pixels=0,negative=0,cases=0;
    for(auto [w,h]:{std::pair{48u,32u},{49u,27u},{65u,39u}}){
        c->ClearState();Map map;const uint64_t generation=23+cases;
        auto a=Texture(d.Get(),Desc(2*w,h)),b=Texture(d.Get(),Desc(2*w,h));
        auto copy=Texture(d.Get(),Desc(2*w,h)),out=Texture(d.Get(),Desc(2*w,h));
        auto readOnly=Texture(d.Get(),Desc(2*w,h)); // same dimensions deliberately not owned
        const std::array<Allocation,5> allocations{Rule(a.Get(),w,0),Rule(b.Get(),w,1),Rule(copy.Get(),w,2),Rule(out.Get(),w,3),Rule(a.Get(),w,4)};
        Check(map.Prepare(d.Get(),generation,allocations)&&map.Images()==4,"atomic allocations and aliases");
        Check(!map.ReadOnly(a.Get()),"owned cannot become borrowed");++negative;
        Check(map.ReadOnly(readOnly.Get()),"explicit shared input");
        auto ar=RTV(d.Get(),a.Get()),br=RTV(d.Get(),b.Get()),cr=RTV(d.Get(),copy.Get()),fr=RTV(d.Get(),out.Get());
        auto as=SRV(d.Get(),a.Get()),bs=SRV(d.Get(),b.Get()),cs=SRV(d.Get(),copy.Get()),rs=SRV(d.Get(),readOnly.Get());
        auto bu=UAV(d.Get(),b.Get());const float marker[4]={91,92,93,94};
        for(auto v:{ar,br,cr,fr})c->ClearRenderTargetView(v.Get(),marker);
        auto rr=RTV(d.Get(),readOnly.Get());c->ClearRenderTargetView(rr.Get(),marker);
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(scene.Get(),nullptr,0);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D11_VIEWPORT vp{0,0,float(2*w),float(h),0,1};c->RSSetViewports(1,&vp);
        auto rt=ar.Get();c->OMSetRenderTargets(1,&rt,nullptr);
        auto stale=rs.Get();for(unsigned slot=0;slot<2;++slot)c->PSSetShaderResources(60+slot,1,&stale);
        Inputs noReads;BindingScope scope;
        Check(!scope.Begin(c.Get(),map,generation+1,noReads,false),"stale generation rejected");++negative;
        Check(scope.Begin(c.Get(),map,generation,noReads,false),"scene bindings");
        Check(!map.Retire(a.Get()),"active map cannot retire");++negative;
        Check(!map.Reset()&&!map.ReadOnly(readOnly.Get()),"active map immutable");negative+=2;
        BindingScope nested;Check(!nested.Begin(c.Get(),map,generation,noReads,false),"nested lease rejected");++negative;
        afw_compact_raster::GeometryLease geometry;afw_compact_work::Extent extent;
        Check(geometry.Begin(c.Get(),{generation,0,0},{2*w,h},extent)&&extent.width==w,"compact raster geometry");
        c->Draw(3,0);geometry.End();scope.End();
        Ptr<ID3D11RenderTargetView> restored;c->OMGetRenderTargets(1,&restored,nullptr);Check(restored==ar,"RTV restored");
        Ptr<ID3D11ShaderResourceView> staleRestored;c->PSGetShaderResources(61,1,&staleRestored);Check(staleRestored==rs,"unused SRV restored");
        c->OMSetRenderTargets(0,nullptr,nullptr);c->CSSetShader(post.Get(),nullptr,0);
        auto input=as.Get();auto output=bu.Get();c->CSSetShaderResources(0,1,&input);c->CSSetUnorderedAccessViews(0,1,&output,nullptr);
        Inputs computeReads;computeReads.stage[2].set(0);
        Check(scope.Begin(c.Get(),map,generation,computeReads,true),"compute bindings");c->Dispatch((w+7)/8,(h+7)/8,1);scope.End();
        Ptr<ID3D11UnorderedAccessView> restoredUav;c->CSGetUnorderedAccessViews(0,1,&restoredUav);Check(restoredUav==bu,"UAV restored");
        Check(map.Copy(c.Get(),copy.Get(),b.Get()),"compact copy");
        Check(!map.Copy(c.Get(),readOnly.Get(),b.Get())&&!map.Copy(c.Get(),copy.Get(),readOnly.Get()),"copy boundary rejected");negative+=2;
        ID3D11UnorderedAccessView* nilUav=nullptr;c->CSSetUnorderedAccessViews(0,1,&nilUav,nullptr);
        c->PSSetShader(final.Get(),nullptr,0);rt=fr.Get();c->OMSetRenderTargets(1,&rt,nullptr);input=cs.Get();c->PSSetShaderResources(0,1,&input);
        Inputs finalReads;finalReads.stage[1].set(0);
        Check(scope.Begin(c.Get(),map,generation,finalReads,false),"final bindings");
        Check(geometry.Begin(c.Get(),{generation,1,1},{2*w,h},extent),"right eye remains origin zero");
        c->Draw(3,0);geometry.End();scope.End();
        auto p=Read(d.Get(),c.Get(),map.Texture(out.Get()));
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){auto i=(y*w+x)*4;
            Check(p[i]==(float(x)+3.5f)*2&&p[i+1]==(float(y)+5.5f)*3&&p[i+2]==72&&p[i+3]==1,"scene-compute-copy-final result");++pixels;}
        for(auto t:{a,b,copy,out,readOnly}){auto original=Read(d.Get(),c.Get(),t.Get());
            for(size_t i=0;i<original.size();++i)Check(original[i]==marker[i%4],"native or shared image overwritten");}
        // An unclassified input/output must fail without even changing stale slots.
        auto unknown=Texture(d.Get(),Desc(2*w,h));auto us=SRV(d.Get(),unknown.Get());auto ur=RTV(d.Get(),unknown.Get());
        input=us.Get();c->PSSetShaderResources(0,1,&input);
        Check(!scope.Begin(c.Get(),map,generation,finalReads,false),"unknown input rejected");++negative;
        input=nullptr;c->PSSetShaderResources(0,1,&input);
        rt=ur.Get();c->OMSetRenderTargets(1,&rt,nullptr);
        Check(!scope.Begin(c.Get(),map,generation,noReads,false),"unknown output rejected");++negative;
        c->OMGetRenderTargets(1,&restored,nullptr);Check(restored==ur,"failed transaction preserves output");
        c->ClearState();Ptr<ID3D11Texture2D> oldImage=map.Texture(a.Get());Ptr<ID3D11ShaderResourceView> oldView;Check(map.Resolve(as.Get(),oldView),"cached view before retire");
        Check(map.Retire(a.Get())&&!map.Contains(a.Get()),"retire idle companion");
        auto again=Rule(a.Get(),w,0);Check(map.Extend(std::span(&again,1)),"reallocate retired identity");
        Ptr<ID3D11ShaderResourceView> newView;Check(map.Resolve(as.Get(),newView)&&newView!=oldView&&map.Texture(a.Get())!=oldImage.Get(),"retired cached views not reused");
        UINT oldTag=0;Check(oldImage->GetPrivateData(afw_compact_work::ResourceTag,&oldTag,nullptr)==DXGI_ERROR_NOT_FOUND,"retired image tag revoked");
        Ptr<ID3D11Texture2D> retained=map.Texture(out.Get());
        Check(map.Reset(),"reset");UINT tagBytes=0;
        Check(retained->GetPrivateData(afw_compact_work::ResourceTag,&tagBytes,nullptr)==DXGI_ERROR_NOT_FOUND,"old tag revoked");++negative;
        ++cases;
    }
    // Full-chain views shorten only at their end. Alias views retain mip and
    // format, and an explicit now-missing mip does not silently become mip 0.
    {Map map;auto original=Texture(d.Get(),Desc(256,64,9));auto rule=Rule(original.Get(),128,0,true);
        Check(map.Prepare(d.Get(),88,std::span{&rule,1}),"mip map");auto full=SRV(d.Get(),original.Get());
        Ptr<ID3D11ShaderResourceView> mapped;Check(map.Resolve(full.Get(),mapped),"full mip view");
        D3D11_SHADER_RESOURCE_VIEW_DESC md{};mapped->GetDesc(&md);Check(md.Texture2D.MipLevels==8,"full mip chain shortened");
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};full->GetDesc(&vd);vd.Texture2D.MostDetailedMip=8;vd.Texture2D.MipLevels=1;
        Ptr<ID3D11ShaderResourceView> last;HR(d->CreateShaderResourceView(original.Get(),&vd,&last),"last native mip");
        Check(!map.Resolve(last.Get(),mapped),"missing mip rejected");++negative;
        auto conflicting=rule;conflicting.rule.compact.Width=64;conflicting.rule.compact.MipLevels=7;
        const std::array<Allocation,2> conflict{rule,conflicting};Map other;
        Check(!other.Prepare(d.Get(),99,conflict)&&!other.Images()&&!other.Generation(),"invalid aliases publish nothing");++negative;
    }
    size_t transfers=Transfers(d.Get(),c.Get());
    const auto producerStorage=ProducerStorage(d.Get(),c.Get());
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&n),"debug message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON result={{"passed",true},{"device",warp?"warp":"hardware"},{"chains",cases},{"pixelsCompared",pixels},{"negativeChecks",negative},
        {"transferChecks",transfers},{"debugWarnings",0},{"nativeImagesUnchanged",true},{"retirementTested",true},{"wholePipelineReady",false},{"performanceMeasured",false}};
    result["producerStorage"]=producerStorage;
    std::ofstream(argv[2])<<result.dump(2)<<'\n';std::cout<<result.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
