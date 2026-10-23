#include "AFWCompactFeatureFixture.h"
#include "../src/AFWFinishedFrameOutput.h"
#include "../src/AFWFinishedWaterEvidence.h"
#include "../src/AFWNativeScreenPass.h"
#include "../src/AFWNativeScreenAudit.h"
#include <MinHook.h>
using afw_compact_trial::FinishedFrameOutput;
using JSON=nlohmann::json;
using AuditMapFn=HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT,D3D11_MAP,UINT,D3D11_MAPPED_SUBRESOURCE*);
static AuditMapFn originalAuditMap=nullptr;
static ID3D11DeviceContext* watchedAuditContext=nullptr;
static unsigned auditReadMaps=0;
static HRESULT STDMETHODCALLTYPE AuditMap(ID3D11DeviceContext* c,ID3D11Resource* resource,UINT subresource,
    D3D11_MAP mode,UINT flags,D3D11_MAPPED_SUBRESOURCE* mapped){
    if(c==watchedAuditContext&&mode==D3D11_MAP_READ)++auditReadMaps;
    return originalAuditMap(c,resource,subresource,mode,flags,mapped);
}
static void CheckAuditReadbackPolicy(ID3D11Device* d,ID3D11DeviceContext* c){
    // Count real D3D calls: a zero image-readback report previously concealed
    // blocking staging Maps in Begin/Check even with both diagnostics disabled.
    D3D11_BUFFER_DESC desc{};desc.ByteWidth=16;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    const std::array<float,4> constants{1,2,3,4};D3D11_SUBRESOURCE_DATA initial{constants.data()};
    Ptr<ID3D11Buffer> buffer;HR(d->CreateBuffer(&desc,&initial,&buffer),"audit CB");
    c->VSSetConstantBuffers(0,1,buffer.GetAddressOf());
    void* target=(*reinterpret_cast<void***>(c))[14];
    Check(MH_Initialize()==MH_OK,"audit Map hook initialize");
    Check(MH_CreateHook(target,reinterpret_cast<void*>(AuditMap),reinterpret_cast<void**>(&originalAuditMap))==MH_OK,"audit Map hook create");
    Check(MH_EnableHook(target)==MH_OK,"audit Map hook enable");watchedAuditContext=c;
    afw_compact_trial::NativeScreenAudit audit;
    Check(audit.Begin(c,"test"),"enabled state audit begins");audit.Check(c,"afterValidation");
    Check(auditReadMaps>=2,"enabled audit actually reads bound constant buffers");
    const auto emptyResolver=[](ID3D11Texture2D*){return afw_compact_trial::NativeScreenPass::OwnedImage{};};
    afw_compact_trial::NativeScreenPass earlier;
    for(bool readbacks:{true,false}){
        audit.Reset();audit.EnableReference(false);audit.EnableReadbacks(readbacks);auditReadMaps=0;
        Check(audit.Begin(c,"invalid"),"disabled audit begins without validating stage");
        audit.Check(c,"afterValidation");
        Check(audit.Repeat(c,"invalid",{},{},0,0,emptyResolver,UINT_MAX,earlier)&&audit.Capture(c,emptyResolver),"disabled audit bypasses all reference work");
        Check(auditReadMaps==0&&audit.Report()["stages"].empty()&&!audit.Report()["unfinished"].get<bool>(),"disabled reference audit issues no read Maps or partial results");
        audit.Reset();Check(!audit.Report()["stateAuditEnabled"].get<bool>(),"disabled policy survives reset");
    }
    audit.EnableReference(true);audit.EnableReadbacks(false);auditReadMaps=0;
    Check(audit.Begin(c,"test"),"reference without readbacks begins");audit.Check(c,"afterValidation");
    Check(auditReadMaps==0,"disabled readbacks also exclude constant state audit");
    audit.Reset();audit.EnableReadbacks(true);auditReadMaps=0;
    Check(audit.Begin(c,"test"),"state audit can be reenabled");audit.Check(c,"afterValidation");
    Check(auditReadMaps>=2,"reenabled audit reads constants again");audit.Reset();
    watchedAuditContext=nullptr;
    Check(MH_DisableHook(target)==MH_OK&&MH_RemoveHook(target)==MH_OK&&MH_Uninitialize()==MH_OK,"audit Map hook cleanup");
    ID3D11Buffer* empty=nullptr;c->VSSetConstantBuffers(0,1,&empty);
}
static Ptr<ID3D11Texture2D> Image(ID3D11Device* d,UINT width,UINT height,DXGI_FORMAT format,uint8_t value){
    D3D11_TEXTURE2D_DESC desc{};desc.Width=width;desc.Height=height;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=format;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;std::vector<uint8_t> data(width*height*4,value);
    D3D11_SUBRESOURCE_DATA initial{data.data(),width*4};Ptr<ID3D11Texture2D> image;
    HR(d->CreateTexture2D(&desc,&initial,&image),"finished image");return image;
}
static void Value(ID3D11DeviceContext* c,ID3D11Texture2D* image,uint8_t value){
    D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);std::vector<uint8_t> data(desc.Width*desc.Height*4,value);
    c->UpdateSubresource(image,0,nullptr,data.data(),desc.Width*4,0);
}
static void CheckValue(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11ShaderResourceView* view,uint8_t value){
    Check(view!=nullptr,"sealed view available");Ptr<ID3D11Resource> r;view->GetResource(&r);Ptr<ID3D11Texture2D> image;HR(r.As(&image),"view texture");
    D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&desc,nullptr,&staging),"finished readback");c->CopyResource(staging.Get(),image.Get());
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"finished map");
    for(UINT y=0;y<desc.Height;++y)for(UINT x=0;x<desc.Width*4;++x)Check(static_cast<uint8_t*>(m.pData)[y*m.RowPitch+x]==value,"sealed pixels");
    c->Unmap(staging.Get(),0);
}
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp report");Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");constexpr UINT w=17,h=9;
    const DXGI_FORMAT formats[]{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R24G8_TYPELESS,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R8G8B8A8_UNORM};
    std::array<Ptr<ID3D11Texture2D>,4> native,owned;
    for(unsigned i=0;i<4;++i){native[i]=Image(d.Get(),2*w,h,formats[i],uint8_t(80+i));owned[i]=Image(d.Get(),w,h,formats[i],uint8_t(10+i));}
    FinishedFrameOutput output;unsigned cases=0;std::vector<FinishedFrameOutput> savedFrames;
    for(unsigned eye:{0u,1u}){
        Check(output.Begin(c.Get(),100+eye,10+eye,eye,w,h),"begin finished frame");
        Value(c.Get(),owned[0].Get(),10);Check(output.Post(c.Get(),"tonemap",nullptr,nullptr,0),"tone before fullscreen");
        Check(output.Post(c.Get(),"fullscreen_vr",native[0].Get(),owned[0].Get(),5),"world before UI");
        Check(!output.View(0,100+eye,10+eye),"incomplete frame unavailable");
        Value(c.Get(),owned[0].Get(),20);Check(output.Post(c.Get(),"ui_composite",native[0].Get(),owned[0].Get(),6),"UI after world");
        Check(output.Seal(c.Get(),native[0].Get(),owned[0].Get(),6,native[1].Get(),owned[1].Get(),native[2].Get(),owned[2].Get(),native[3].Get(),owned[3].Get()),"seal all planes");
        Value(c.Get(),owned[0].Get(),99);Value(c.Get(),owned[1].Get(),99);Value(c.Get(),owned[2].Get(),99);Value(c.Get(),owned[3].Get(),99);
        const uint8_t expected[]{10,20,11,12,13};
        for(unsigned plane=0;plane<5;++plane)CheckValue(d.Get(),c.Get(),output.View(plane,100+eye,10+eye),expected[plane]);
        Check(!output.View(0,99,10+eye)&&!output.View(0,100+eye,9),"wrong frame/generation unavailable");
        auto saved=output.Save(c.Get(),std::filesystem::path(argv[2]).string()+".planes");
        Check(saved.size()==5,"all output planes saved");
        for(unsigned plane=0;plane<5;++plane){auto bytes=Read(std::filesystem::path(argv[2]).string()+".planes/"+saved[plane]["file"].get<std::string>());
            Check(bytes.size()==w*h*4&&std::all_of(bytes.begin(),bytes.end(),[&](char v){return uint8_t(v)==expected[plane];}),"exact saved bytes");}
        Check(output.Report()["snapshotBytes"]==w*h*4*5,"one-eye copy cost");savedFrames.push_back(std::move(output));output.Reset();
        Check(!output.View(0,100+eye,10+eye),"reset revokes view");
        for(unsigned i=0;i<4;++i)Value(c.Get(),owned[i].Get(),uint8_t(10+i));++cases;
    }
    for(unsigned eye=0;eye<2;++eye)CheckValue(d.Get(),c.Get(),savedFrames[eye].View(0,100+eye,10+eye),10);
    // Reuse the actual output API for a continuous alternating-eye sequence.
    // The previous lease must remain immutable while the current bank is written.
    auto storage=std::make_shared<afw_compact_trial::FinishedFrameStorage>();
    FinishedFrameOutput recycled;FinishedFrameOutput::Lease previous;
    Ptr<ID3D11ShaderResourceView> previousView;uint8_t previousValue=0;
    auto produce=[&](UINT frame,uint8_t value){
        Check(recycled.Begin(c.Get(),frame,40,frame%2,w,h,storage),"recycled frame begin");
        for(auto& image:owned)Value(c.Get(),image.Get(),value);
        Check(recycled.Post(c.Get(),"tonemap",nullptr,nullptr,0)&&
            recycled.Post(c.Get(),"fullscreen_vr",native[0].Get(),owned[0].Get(),1)&&
            recycled.Post(c.Get(),"ui_composite",native[0].Get(),owned[0].Get(),2)&&
            recycled.Seal(c.Get(),native[0].Get(),owned[0].Get(),2,native[1].Get(),owned[1].Get(),native[2].Get(),owned[2].Get(),native[3].Get(),owned[3].Get()),"recycled frame complete");
    };
    for(UINT i=0;i<64;++i){
        produce(300+i,uint8_t(30+i));
        if(previous)CheckValue(d.Get(),c.Get(),previousView.Get(),previousValue);
        for(UINT plane=0;plane<5;++plane)CheckValue(d.Get(),c.Get(),recycled.View(plane,300+i,40),uint8_t(30+i));
        Check(!recycled.Pin(299+i,40)&&!recycled.Pin(300+i,39),"stale output cannot acquire storage lease");
        Check(storage->Allocations()==(i?10:5)&&storage->Banks()==(i?2:1),"steady alternating frames allocate only two banks");
        Check(recycled.Report()["storageReused"]==(i>=2),"storage reuse explicitly reported");
        previous=recycled.Pin(300+i,40);previousView=recycled.View(0,300+i,40);previousValue=uint8_t(30+i);
        recycled.Reset();Check(!recycled.Pin(300+i,40),"reset revokes new lease acquisition");
        CheckValue(d.Get(),c.Get(),previousView.Get(),previousValue);
    }
    previous.reset();previousView.Reset();
    struct Pinned{FinishedFrameOutput::Lease lease;Ptr<ID3D11ShaderResourceView> view;uint8_t value;};
    std::vector<Pinned> pinned;
    for(UINT i=0;i<4;++i){produce(400+i,uint8_t(100+i));
        pinned.push_back({recycled.Pin(400+i,40),recycled.View(0,400+i,40),uint8_t(100+i)});recycled.Reset();}
    Check(storage->Banks()==4&&storage->Allocations()==20,"retained diagnostic frames have bounded extra storage");
    Check(!recycled.Begin(c.Get(),404,40,0,w,h,storage)&&!recycled.View(0,404,40)&&
        recycled.Report()["failure"]=="finished_output_storage_unavailable","exhaustion fails instead of overwriting leased history");
    for(auto& pin:pinned)CheckValue(d.Get(),c.Get(),pin.view.Get(),pin.value);
    pinned[0].lease.reset();produce(405,150);
    Check(storage->Allocations()==20&&recycled.Report()["storageReused"]==true,"released bank reused without allocation");
    for(UINT i=1;i<4;++i)CheckValue(d.Get(),c.Get(),pinned[i].view.Get(),pinned[i].value);
    auto moved=std::move(recycled);Check(!recycled.Pin(405,40)&&!recycled.Report().value("ready",true),"moved owner cannot expose a lease");
    CheckValue(d.Get(),c.Get(),moved.View(0,405,40),150);moved.Reset();
    Check(recycled.Begin(c.Get(),406,40,0,w+2,h,storage),"resize coexists with retained old-grid leases");
    Check(storage->Banks()==4&&storage->Allocations()==25,"resize replaces only an unused bank");
    for(UINT i=1;i<4;++i)CheckValue(d.Get(),c.Get(),pinned[i].view.Get(),pinned[i].value);
    recycled.Reset();pinned.clear();
    Check(recycled.Begin(c.Get(),407,40,0,w,h,storage)&&storage->Banks()==3&&storage->Allocations()==25,"unused incompatible storage retired");
    recycled.Reset();
    // At the proven final UI boundary the producer gives up its writable map.
    // Only the pre-UI world needs a copy; every other plane keeps its identity.
    auto transferStorage=std::make_shared<afw_compact_trial::FinishedFrameStorage>();
    FinishedFrameOutput transferredOutput;FinishedFrameOutput::Lease transferredPrevious;
    std::array<Ptr<ID3D11ShaderResourceView>,5> retainedViews;
    afw_compact_resources::Map colorMap,depthMap;
    std::array<afw_compact_resources::Allocation,3> colors;
    afw_compact_resources::Allocation sampledDepth;
    for(UINT i=0;i<4;++i){
        afw_compact_targets::Rule rule;rule.key={i==1?afw_compact_targets::Kind::Depth:afw_compact_targets::Kind::Color,i};
        rule.storage=afw_compact_work::Storage::CompactScene;
        native[i]->GetDesc(&rule.native);rule.compact=rule.native;rule.compact.Width=w;
        afw_compact_resources::Allocation allocation{native[i].Get(),rule};
        if(i==1)sampledDepth=allocation;else colors[i==0?0:i-1]=allocation;
    }
    Ptr<ID3D11ShaderResourceView> nativeView;
    HR(d->CreateShaderResourceView(native[0].Get(),nullptr,&nativeView),"native transfer view");
    auto producerStorage=std::make_shared<afw_compact_resources::TextureStorage>();uint64_t steadyProducerAllocations=0;
    for(UINT frame=0;frame<64;++frame){
        const auto value=uint8_t(40+frame);
        Check(colorMap.Prepare(d.Get(),80,colors,{},producerStorage)&&depthMap.Prepare(d.Get(),80,{&sampledDepth,1},{},producerStorage),"transfer maps prepared");
        Check(colorMap.ReadOnly(native[1].Get())&&!colorMap.Detach(native[1].Get(),native[1].Get()).Texture(),"read-only input cannot transfer ownership");
        std::array<ID3D11Texture2D*,4> source;
        for(UINT i=0;i<4;++i){source[i]=(i==1?depthMap:colorMap).Texture(native[i].Get());Value(c.Get(),source[i],value);}
        Check(!colorMap.Detach(native[0].Get(),native[0].Get()).Texture()&&!colorMap.Detach(nullptr,source[0]).Texture(),"foreign or native storage cannot transfer");
        Check(colorMap.Acquire(80)&&!colorMap.Detach(native[0].Get(),source[0]).Texture(),"active writable lease prevents detach");colorMap.Release();
        Ptr<ID3D11ShaderResourceView> cached;
        Check(colorMap.Resolve(nativeView.Get(),cached)&&colorMap.Views()==1,"producer view cached");
        Check(transferredOutput.Begin(c.Get(),500+frame,80,frame%2,w,h,transferStorage,true)&&
            transferredOutput.Post(c.Get(),"tonemap",nullptr,nullptr,0)&&
            transferredOutput.Post(c.Get(),"fullscreen_vr",native[0].Get(),source[0],1),"transferred world snapshot");
        Value(c.Get(),source[0],uint8_t(value+1));
        Check(transferredOutput.Post(c.Get(),"ui_composite",native[0].Get(),source[0],2),"transferred UI completes");
        std::array<afw_compact_resources::DetachedImage,4> tokens;
        for(UINT i=0;i<4;++i)tokens[i]=(i==1?depthMap:colorMap).Detach(native[i].Get(),source[i]);
        Check(colorMap.Images()==0&&depthMap.Images()==0&&colorMap.Views()==0&&!colorMap.Resolve(nativeView.Get(),cached),"detach revokes all producer mappings and cached views");
        Check(transferredOutput.Seal(c.Get(),native[0].Get(),source[0],2,native[1].Get(),source[1],native[2].Get(),source[2],native[3].Get(),source[3],&tokens),"adopt finished producer storage");
        for(auto& token:tokens)Check(!token.Texture()&&!token.Generation(),"ownership token consumed");
        for(UINT plane=1;plane<5;++plane){Ptr<ID3D11Resource> resource;
            transferredOutput.View(plane,500+frame,80)->GetResource(&resource);
            Check(resource.Get()==source[plane-1],"transferred texture identity unchanged");}
        Check(colorMap.Reset()&&depthMap.Reset(),"producer maps reset independently of retained frame");
        if(transferredPrevious)for(UINT plane=0;plane<5;++plane)CheckValue(d.Get(),c.Get(),retainedViews[plane].Get(),uint8_t(value-1+(plane==1)));
        for(UINT plane=0;plane<5;++plane)CheckValue(d.Get(),c.Get(),transferredOutput.View(plane,500+frame,80),uint8_t(value+(plane==1)));
        const auto report=transferredOutput.Report();
        Check(report["snapshotBytes"]==w*h*4&&report["transferredPlanes"]==4&&report["transferredBytes"]==w*h*16,"four full-eye copies eliminated");
        Check(transferStorage->Allocations()==(frame?2:1)&&report["storageOwnedBytes"]==w*h*4*(frame?2:1)&&
            report["storageBytes"]==w*h*20*(frame?2:1),"only world snapshot allocated; adopted memory still accounted");
        if(frame==3)steadyProducerAllocations=producerStorage->Allocations();
        if(frame>=3)Check(producerStorage->Allocations()==steadyProducerAllocations&&steadyProducerAllocations<=12,"transferred producer storage reuses a bounded working set");
        transferredPrevious=transferredOutput.Pin(500+frame,80);
        for(UINT plane=0;plane<5;++plane)retainedViews[plane]=transferredOutput.View(plane,500+frame,80);
        transferredOutput.Reset();
    }
    transferredPrevious.reset();for(auto& view:retainedViews)view.Reset();
    // Ownership mode, token presence and generation are checked before adoption.
    auto transferStart=[&](uint64_t generation){
        Check(transferredOutput.Begin(c.Get(),600,generation,0,w,h,transferStorage,true)&&
            transferredOutput.Post(c.Get(),"tonemap",nullptr,nullptr,0)&&
            transferredOutput.Post(c.Get(),"fullscreen_vr",native[0].Get(),owned[0].Get(),1)&&
            transferredOutput.Post(c.Get(),"ui_composite",native[0].Get(),owned[0].Get(),2),"invalid transfer fixture");};
    transferStart(80);
    Check(!transferredOutput.Seal(c.Get(),native[0].Get(),owned[0].Get(),2,native[1].Get(),owned[1].Get(),native[2].Get(),owned[2].Get(),native[3].Get(),owned[3].Get()),"transfer mode rejects borrowed images");
    transferStart(80);std::array<afw_compact_resources::DetachedImage,4> emptyTokens;
    Check(!transferredOutput.Seal(c.Get(),native[0].Get(),owned[0].Get(),2,native[1].Get(),owned[1].Get(),native[2].Get(),owned[2].Get(),native[3].Get(),owned[3].Get(),&emptyTokens),"missing ownership tokens rejected");
    Check(colorMap.Prepare(d.Get(),81,colors)&&depthMap.Prepare(d.Get(),81,{&sampledDepth,1}),"wrong-generation maps");
    std::array<afw_compact_resources::DetachedImage,4> staleTokens;
    std::array<ID3D11Texture2D*,4> staleSources;
    for(UINT i=0;i<4;++i){auto& map=i==1?depthMap:colorMap;staleSources[i]=map.Texture(native[i].Get());staleTokens[i]=map.Detach(native[i].Get(),staleSources[i]);}
    Check(transferredOutput.Begin(c.Get(),601,80,0,w,h,transferStorage,true)&&
        transferredOutput.Post(c.Get(),"tonemap",nullptr,nullptr,0)&&
        transferredOutput.Post(c.Get(),"fullscreen_vr",native[0].Get(),staleSources[0],1)&&
        transferredOutput.Post(c.Get(),"ui_composite",native[0].Get(),staleSources[0],2),"stale generation fixture");
    Check(!transferredOutput.Seal(c.Get(),native[0].Get(),staleSources[0],2,native[1].Get(),staleSources[1],native[2].Get(),staleSources[2],native[3].Get(),staleSources[3],&staleTokens)&&
        !transferredOutput.Pin(601,80)&&transferredOutput.Report()["failure"]=="finished_output_transfer_identity","wrong generation cannot publish");
    transferredOutput.Reset();
    afw_compact_trial::FinishedWaterEvidence water;
    auto waterColor=Image(d.Get(),w,h,DXGI_FORMAT_R11G11B10_FLOAT,7);
    auto nativeWater=Image(d.Get(),2*w,h,DXGI_FORMAT_R11G11B10_FLOAT,88);
    Check(water.Begin(700,90,0,w,h,false)&&water.Finish()["captured"]==false,"unselected water frames have no snapshot work");
    for(UINT frame=0;frame<2;++frame){
        const UINT eye=frame;Value(c.Get(),waterColor.Get(),uint8_t(7+frame));Value(c.Get(),owned[3].Get(),uint8_t(20+frame));
        Check(water.Begin(701+frame,90+frame,eye,w,h,true),"water evidence begin");
        Check(!water.Capture(c.Get(),1-eye,waterColor.Get(),owned[3].Get(),nativeWater.Get(),native[3].Get()),"water evidence rejects wrong eye");
        Check(!water.Capture(c.Get(),eye,waterColor.Get(),owned[3].Get(),waterColor.Get(),native[3].Get()),"water evidence rejects native alias");
        Check(!water.Capture(c.Get(),eye,owned[0].Get(),owned[3].Get(),nativeWater.Get(),native[3].Get()),"water evidence rejects wrong format");
        Ptr<ID3D11ShaderResourceView> bound;HR(d->CreateShaderResourceView(owned[3].Get(),nullptr,&bound),"water evidence bound view");
        c->PSSetShaderResources(4,1,bound.GetAddressOf());
        Check(water.Capture(c.Get(),eye,waterColor.Get(),owned[3].Get(),nativeWater.Get(),native[3].Get()),"water evidence captures qualified sources");
        Ptr<ID3D11ShaderResourceView> after;c->PSGetShaderResources(4,1,&after);Check(after==bound,"water evidence preserves bindings");c->ClearState();
        Check(!water.Capture(c.Get(),eye,waterColor.Get(),owned[3].Get(),nativeWater.Get(),native[3].Get()),"water evidence rejects duplicate blend");
        Check(water.Finish()["diagnosticCopyBytes"]==w*h*8,"water diagnostic copies counted separately");
        Value(c.Get(),waterColor.Get(),99);Value(c.Get(),owned[3].Get(),99);
    }
    auto waterDirectory=std::filesystem::path(std::string(argv[2])+".water");
    auto waterFiles=water.SavePending(c.Get(),waterDirectory,702);Check(waterFiles.size()==2,"two water frames saved after capture");
    for(UINT frame=0;frame<2;++frame)for(UINT plane=0;plane<2;++plane){const auto& item=waterFiles[frame]["planes"][plane];
        const auto data=Read(waterDirectory/item["file"].get<std::string>());const auto value=uint8_t((plane?20:7)+frame);
        Check(data.size()==w*h*4&&std::all_of(data.begin(),data.end(),[&](char x){return uint8_t(x)==value;}),"water evidence immutable after producer overwrite");}
    Check(water.Begin(703,92,0,w,h,true),"water required capture begin");
    bool incomplete=false;try{water.Finish();}catch(const std::runtime_error&){incomplete=true;}
    Check(incomplete,"missing water capture rejects incomplete evidence");water.Cancel();
    // Preserve both the pre-water opaque depth and color, independent of the
    // final water surface. The optional evidence never changes shader inputs.
    afw_compact_trial::FinishedWaterEvidence layers;
    Check(layers.Begin(704,93,0,w,h,false,true)&&!layers.WantsRefraction()&&layers.Finish()["diagnosticCopyBytes"]==0,"unselected layer frames do no work");
    for(UINT eye=0;eye<2;++eye){
        Value(c.Get(),waterColor.Get(),uint8_t(30+eye));Value(c.Get(),owned[1].Get(),uint8_t(40+eye));
        Check(layers.Begin(705+eye,94+eye,eye,w,h,true,true)&&layers.WantsRefraction(),"refraction capture requested");
        Check(!layers.Capture(c.Get(),eye,waterColor.Get(),owned[3].Get(),nativeWater.Get(),native[3].Get()),"blend capture requires earlier refraction snapshot");
        Check(!layers.CaptureRefraction(c.Get(),1-eye,waterColor.Get(),owned[1].Get(),nativeWater.Get(),native[1].Get()),"refraction rejects other eye");
        Check(!layers.CaptureRefraction(c.Get(),eye,waterColor.Get(),owned[1].Get(),waterColor.Get(),native[1].Get()),"refraction rejects native alias");
        Check(!layers.CaptureRefraction(c.Get(),eye,waterColor.Get(),owned[3].Get(),nativeWater.Get(),native[1].Get()),"refraction rejects wrong depth format");
        Ptr<ID3D11ShaderResourceView> colorView,depthView;
        HR(d->CreateShaderResourceView(waterColor.Get(),nullptr,&colorView),"refraction view");
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;vd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;vd.Texture2D.MipLevels=1;
        HR(d->CreateShaderResourceView(owned[1].Get(),&vd,&depthView),"opaque depth view");
        c->PSSetShaderResources(1,1,colorView.GetAddressOf());c->PSSetShaderResources(7,1,depthView.GetAddressOf());
        Check(layers.CaptureRefraction(c.Get(),eye,waterColor.Get(),owned[1].Get(),nativeWater.Get(),native[1].Get())&&!layers.WantsRefraction(),"capture actual owned refraction inputs once");
        Ptr<ID3D11ShaderResourceView> afterColor,afterDepth;c->PSGetShaderResources(1,1,&afterColor);c->PSGetShaderResources(7,1,&afterDepth);
        Check(afterColor==colorView&&afterDepth==depthView,"refraction capture preserves shader bindings");c->ClearState();
        Check(!layers.CaptureRefraction(c.Get(),eye,waterColor.Get(),owned[1].Get(),nativeWater.Get(),native[1].Get()),"duplicate refraction rejected");
        Value(c.Get(),waterColor.Get(),uint8_t(50+eye));Value(c.Get(),owned[3].Get(),uint8_t(60+eye));
        Check(layers.Capture(c.Get(),eye,waterColor.Get(),owned[3].Get(),nativeWater.Get(),native[3].Get()),"layer and material boundaries distinct");
        Check(layers.Finish()["diagnosticCopyBytes"]==w*h*16,"four diagnostic planes accounted");
        Value(c.Get(),waterColor.Get(),99);Value(c.Get(),owned[1].Get(),99);Value(c.Get(),owned[3].Get(),99);
    }
    auto layerDirectory=std::filesystem::path(std::string(argv[2])+".layers");
    auto layerFiles=layers.SavePending(c.Get(),layerDirectory,706);Check(layerFiles.size()==2,"both layered frames saved");
    for(UINT eye=0;eye<2;++eye){
        Check(layerFiles[eye]["planes"].size()==4,"all four layer planes saved");
        const uint8_t values[]{uint8_t(50+eye),uint8_t(60+eye),uint8_t(30+eye),uint8_t(40+eye)};
        for(UINT plane=0;plane<4;++plane){const auto& item=layerFiles[eye]["planes"][plane];
            auto data=Read(layerDirectory/item["file"].get<std::string>());
            Check(data.size()==w*h*4&&std::all_of(data.begin(),data.end(),[&](char x){return uint8_t(x)==values[plane];}),"layer snapshots retain original pixels and depth bits");}
    }
    for(unsigned i=0;i<4;++i)Value(c.Get(),owned[i].Get(),uint8_t(10+i));
    auto motion=afw_native_mirror::ImageComparison::FiniteMotion(c.Get(),owned[2].Get());
    Check(motion["available"]==true&&motion["nonfinitePixels"]==0,"finite motion without native image");
    std::vector<uint16_t> invalidMotion(w*h*2,0);invalidMotion[0]=0x7c00;invalidMotion[3]=0x7e00;
    c->UpdateSubresource(owned[2].Get(),0,nullptr,invalidMotion.data(),w*4,0);
    motion=afw_native_mirror::ImageComparison::FiniteMotion(c.Get(),owned[2].Get());
    Check(motion["nonfinitePixels"]==2&&motion["readbackBytes"]==w*h*4,"infinity and NaN motion rejected");
    Value(c.Get(),owned[2].Get(),12);
    afw_compact_trial::NativeScreenPass comparison;
    Check(comparison.Report()["imageComparisons"]==true,"full comparisons are default");comparison.EnableReadbacks(false);
    Check(comparison.Results(c.Get()).empty()&&comparison.CompareInputs(c.Get(),comparison)["available"]==false&&
        comparison.Report()["readbackBytes"]==0,"omitted comparisons never claim equivalence");
    Check(comparison.Report()["referenceEnabled"]==true,"reference renders are default");
    Check(comparison.EnableReference(false),"disable diagnostic reference only");
    const auto emptyResolver=[](ID3D11Texture2D*){
        return afw_compact_trial::NativeScreenPass::OwnedImage{};};
    Check(comparison.Replay(nullptr,"invalid",{}, {},{},0,0,0,emptyResolver)&&
        comparison.ReplayCompute(nullptr,"invalid","",{},0,0,emptyResolver)&&
        comparison.ReplayLighting(nullptr,"invalid","",{},0,0,emptyResolver,{})&&
        comparison.Capture(nullptr,"invalid",emptyResolver),"disabled references do no GPU work");
    Check(comparison.Stages().empty()&&comparison.Report()["allocatedBytes"]==0&&
        comparison.CompareInputs(nullptr,comparison)["available"]==false,"disabled references allocate nothing and never claim equality");
    comparison.Reset();Check(comparison.Report()["referenceEnabled"]==false,"reference policy survives per-stage reset");
    afw_compact_trial::NativeScreenPass producer(false);
    Check(!producer.EnableReference(false)&&producer.Report()["referenceEnabled"]==true,"producer cannot be disabled by diagnostic flag");
    Check(!producer.Replay(nullptr,"invalid",{},{},{},0,0,0,emptyResolver),"producer validation remains active");
    CheckAuditReadbackPolicy(d.Get(),c.Get());
    auto start=[&](){Check(output.Begin(c.Get(),200,30,0,w,h),"failure begin");Check(output.Post(c.Get(),"tonemap",nullptr,nullptr,0),"failure tone");};
    start();Check(!output.Post(c.Get(),"fullscreen_vr",owned[0].Get(),owned[0].Get(),5),"native alias rejected");
    start();Check(!output.Post(c.Get(),"ui_composite",native[0].Get(),owned[0].Get(),5),"missing world rejected");
    start();Check(!output.Post(c.Get(),"fullscreen_vr",native[0].Get(),native[0].Get(),5),"stereo output rejected");
    start();Check(output.Post(c.Get(),"fullscreen_vr",native[0].Get(),owned[0].Get(),5),"rewrite world");
    Check(output.Post(c.Get(),"ui_composite",native[0].Get(),owned[0].Get(),6),"rewrite UI");
    Check(!output.Seal(c.Get(),native[0].Get(),owned[0].Get(),7,native[1].Get(),owned[1].Get(),native[2].Get(),owned[2].Get(),native[3].Get(),owned[3].Get()),"post-UI writer rejected");
    start();Check(output.Post(c.Get(),"fullscreen_vr",native[0].Get(),owned[0].Get(),5),"alias world");
    Check(output.Post(c.Get(),"ui_composite",native[0].Get(),owned[0].Get(),6),"alias UI");
    Check(!output.Seal(c.Get(),native[0].Get(),owned[0].Get(),6,native[1].Get(),owned[1].Get(),native[2].Get(),owned[2].Get(),native[3].Get(),owned[0].Get()),"duplicate planes rejected");
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> b(size);
        auto message=reinterpret_cast<D3D11_MESSAGE*>(b.data());info->GetMessage(i,message,&size);if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<message->pDescription<<'\n';}}
    Check(!warnings,"finished frame warnings");std::ofstream(argv[2])<<JSON({{"passed",true},{"bothEyes",cases==2},{"separateWorldAndUI",true},
        {"immutableSnapshots",true},{"deferredSnapshots",true},{"leasedStorageTested",true},{"steadyFrames",64},{"steadyTextureAllocations",10},
        {"sourceTransferTested",true},{"transferredFrames",64},{"transferredTextureAllocations",2},{"transferredPlanesPerFrame",4},{"transferRejectionTested",true},
        {"producerStorageTested",true},{"steadyProducerTextureAllocations",steadyProducerAllocations},
        {"waterEvidenceTested",true},{"waterRefractionEvidenceTested",true},
        {"storageExhaustionTested",true},{"resizeWithLeasesTested",true},{"finiteMotionGate",true},{"readbackPolicy",true},{"referencePolicy",true},
        {"constantReadbackPolicyTested",true},{"lateWriterRejected",true},{"nativeAliasRejected",true},{"debugWarnings",warnings}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
