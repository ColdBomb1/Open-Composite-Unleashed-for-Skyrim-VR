#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactCopyTargets.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static D3D11_TEXTURE2D_DESC Desc(const JSON& a){
    Check(a.size()==11,"descriptor");D3D11_TEXTURE2D_DESC d{};
    d.Width=a[0];d.Height=a[1];d.MipLevels=a[2];d.ArraySize=a[3];d.Format=DXGI_FORMAT(a[4].get<UINT>());
    d.SampleDesc={a[5],a[6]};d.Usage=D3D11_USAGE(a[7].get<UINT>());d.BindFlags=a[8];d.CPUAccessFlags=a[9];d.MiscFlags=a[10];return d;
}
static Ptr<ID3D11Texture2D> Make(ID3D11Device* d,const D3D11_TEXTURE2D_DESC& desc){
    Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&desc,nullptr,&t),"texture");return t;
}
static std::vector<uint8_t> Pixels(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t){
    D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);auto stride=desc.Format==DXGI_FORMAT_R8_UNORM?1u:4u;
    desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    auto stage=Make(d,desc);c->CopyResource(stage.Get(),t);D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(stage.Get(),0,D3D11_MAP_READ,0,&m),"read");
    std::vector<uint8_t> result(size_t(desc.Width)*desc.Height*stride);
    for(UINT y=0;y<desc.Height;++y)memcpy(result.data()+size_t(y)*desc.Width*stride,static_cast<uint8_t*>(m.pData)+size_t(y)*m.RowPitch,size_t(desc.Width)*stride);
    c->Unmap(stage.Get(),0);return result;
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage hardware|warp copy-targets.json report");bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");auto job=JSON::parse(Read(argv[2]));Check(job["passed"],"qualified allocation inputs");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug");
    size_t cases=0,pixels=0,negative=0,copiesIssued=0;
    for(const auto& target:job["nativeCopies"])for(const auto& run:target["runs"]){
        if(run["eyeExtent"][0].get<UINT>()>256)continue;++cases;
        const UINT id=target["target"];auto nd=Desc(run["native"]["allocations"][0]["descriptor"]);
        auto cd=Desc(run["compact"]["allocations"][0]["descriptor"]);
        auto nativeCopy=Desc(run["native"]["allocations"][1]["descriptor"]),copyDesc=Desc(run["compact"]["allocations"][1]["descriptor"]);
        Check(afw_compact_work::Same(afw_compact_copy::CopyDescriptor(cd),copyDesc),"original allocator copy description");
        auto parent=Make(d.Get(),cd),child=Make(d.Get(),copyDesc),wrong=Make(d.Get(),nativeCopy),unrelated=Make(d.Get(),copyDesc);
        afw_compact_targets::Rule pr{{afw_compact_targets::Kind::Color,id},afw_compact_work::Storage::CompactScene,false,nd,cd};
        afw_compact_targets::Registry roots;Check(roots.Prepare(d.Get(),151,{&pr,1})&&roots.Collect(pr.key,parent.Get())&&roots.Commit(),"root transaction");
        afw_compact_copy::Rule rule{id,nd,cd};afw_compact_copy::Set cache;
        Check(cache.Prepare(d.Get(),151,roots,{&rule,1}),"prepare copy ownership");
        afw_compact_copy::Binding b{id,parent.Get(),wrong.Get()};Check(!cache.Publish({&b,1}),"stereo-sized copy rejected");++negative;
        b={id,unrelated.Get(),child.Get()};Check(!cache.Publish({&b,1}),"equal size wrong parent rejected");++negative;
        b={id,parent.Get(),parent.Get()};Check(!cache.Publish({&b,1}),"source alias rejected");++negative;
        b={id,parent.Get(),child.Get()};Check(cache.Publish({&b,1})&&cache.Find(id)==child.Get(),"publish exact parent/copy pair");
        Check(!cache.Publish({&b,1}),"duplicate publication rejected");++negative;
        const UINT stride=cd.Format==DXGI_FORMAT_R8_UNORM?1:4;
        for(unsigned eye=0;eye<2;++eye){
            std::vector<uint8_t> input(size_t(cd.Width)*cd.Height*stride);
            for(size_t i=0;i<input.size();++i)input[i]=uint8_t((i*11+eye*37)%127);
            c->UpdateSubresource(parent.Get(),0,nullptr,input.data(),cd.Width*stride,0);
            Check(!cache.Copy(c.Get(),id,child.Get(),unrelated.Get()),"wrong copy source rejected");++negative;
            Check(!cache.Copy(c.Get(),id,unrelated.Get(),parent.Get()),"wrong copy destination rejected");++negative;
            Check(cache.Copy(c.Get(),id,child.Get(),parent.Get()),"issued owned copy");++copiesIssued;
            Check(Pixels(d.Get(),c.Get(),child.Get())==input,"copy is bit-exact for alternating source content");pixels+=size_t(cd.Width)*cd.Height;
        }
        roots.Reset();Check(!cache.Find(id)&&!cache.Copy(c.Get(),id,child.Get(),parent.Get()),"root reset revokes copy use");++negative;
        cache.Reset();UINT n=0;Check(child->GetPrivateData(afw_compact_work::ResourceTag,&n,nullptr)==DXGI_ERROR_NOT_FOUND,"cache reset revokes child tag");++negative;
    }
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T bytes=0;queue->GetMessage(i,nullptr,&bytes);std::vector<char> data(bytes);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(queue->GetMessage(i,m,&bytes),"message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"cases",cases},{"copiesIssued",copiesIssued},
        {"pixelsCompared",pixels},{"negativeChecks",negative},{"debugWarnings",0},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
