#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactDerivedTargets.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static D3D11_TEXTURE2D_DESC Desc(const JSON& words){
    Check(words.size()==11,"descriptor words");D3D11_TEXTURE2D_DESC d{};
    d.Width=words[0];d.Height=words[1];d.MipLevels=words[2];d.ArraySize=words[3];d.Format=DXGI_FORMAT(words[4].get<UINT>());
    d.SampleDesc={words[5],words[6]};d.Usage=D3D11_USAGE(words[7].get<UINT>());d.BindFlags=words[8];d.CPUAccessFlags=words[9];d.MiscFlags=words[10];return d;
}
struct Image {
    Ptr<ID3D11Texture2D> texture;Ptr<ID3D11ShaderResourceView> srv;
    Ptr<ID3D11RenderTargetView> rtv;Ptr<ID3D11UnorderedAccessView> uav;
};
static Image Make(ID3D11Device* d,const D3D11_TEXTURE2D_DESC& desc){
    Image i;HR(d->CreateTexture2D(&desc,nullptr,&i.texture),"texture");
    HR(d->CreateShaderResourceView(i.texture.Get(),nullptr,&i.srv),"SRV");
    if(desc.BindFlags&D3D11_BIND_RENDER_TARGET)HR(d->CreateRenderTargetView(i.texture.Get(),nullptr,&i.rtv),"RTV");
    if(desc.BindFlags&D3D11_BIND_UNORDERED_ACCESS)HR(d->CreateUnorderedAccessView(i.texture.Get(),nullptr,&i.uav),"UAV");return i;
}
static void Clear(ID3D11DeviceContext* c,const Image& i){
    const float color[]{.25f,.5f,.75f,1};
    if(i.rtv)c->ClearRenderTargetView(i.rtv.Get(),color);else c->ClearUnorderedAccessViewFloat(i.uav.Get(),color);
}
static UINT Stride(DXGI_FORMAT f){
    switch(f){case DXGI_FORMAT_R8_UNORM:return 1;case DXGI_FORMAT_R16_UNORM:return 2;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:return 8;default:return 4;}
}
static std::vector<uint8_t> Pixels(ID3D11Device* d,ID3D11DeviceContext* c,const Image& i){
    D3D11_TEXTURE2D_DESC desc{};i.texture->GetDesc(&desc);const auto stride=Stride(desc.Format);
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> stage;HR(d->CreateTexture2D(&desc,nullptr,&stage),"readback");
    c->CopyResource(stage.Get(),i.texture.Get());D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(stage.Get(),0,D3D11_MAP_READ,0,&map),"map");
    std::vector<uint8_t> pixels(size_t(desc.Width)*desc.Height*stride);
    for(UINT y=0;y<desc.Height;++y)memcpy(pixels.data()+size_t(y)*desc.Width*stride,static_cast<const char*>(map.pData)+size_t(y)*map.RowPitch,size_t(desc.Width)*stride);
    c->Unmap(stage.Get(),0);return pixels;
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage hardware|warp allocationReplay report");const bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");const auto job=JSON::parse(Read(argv[2]));
    Check(job["passed"]&&job["liveDescriptorsMatched"]==10,"observed creation replay");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug");
    size_t pixels=0,checks=0,cases=0;
    for(const auto& sample:job["cases"]){
        if(sample["eyeExtent"][0].get<UINT>()>256)continue; // full-size descriptors proven without allocating gigabytes
        ++cases;std::vector<afw_compact_derived::Rule> rules;std::vector<Image> parents,outputs,natives;
        std::vector<afw_compact_targets::Rule> rootRules;std::vector<afw_compact_derived::Binding> bindings;
        for(size_t group=0;group<sample["native"].size();++group){
            auto np=Desc(sample["native"][group]["parentReads"][0]["descriptor"]);
            auto cp=Desc(sample["compact"][group]["parentReads"][0]["descriptor"]);
            parents.push_back(Make(d.Get(),cp));
            afw_compact_targets::Rule root{};root.key={afw_compact_targets::Kind::Provider,UINT(group)};
            root.storage=afw_compact_work::Storage::CompactScene;root.native=np;root.compact=cp;rootRules.push_back(root);
            for(const auto& allocation:sample["native"][group]["allocations"]){
                afw_compact_derived::Rule r{UINT(rules.size()+1),np,Desc(allocation["descriptor"]),cp};
                Check(afw_compact_derived::Valid(r),"explicit descriptor inheritance");rules.push_back(r);
                outputs.push_back(Make(d.Get(),afw_compact_derived::Output(r)));natives.push_back(Make(d.Get(),r.nativeOutput));
                bindings.push_back({r.role,parents.back().texture.Get(),outputs.back().texture.Get()});
            }
        }
        afw_compact_targets::Registry roots;Check(roots.Prepare(d.Get(),149,rootRules),"prepare parent registry");
        for(size_t i=0;i<parents.size();++i)Check(roots.Collect(rootRules[i].key,parents[i].texture.Get()),"collect root");
        Check(roots.Commit(),"commit roots");afw_compact_derived::Set derived;
        Check(derived.Prepare(d.Get(),149,rules),"prepare lazy outputs");
        Check(!derived.Refresh(std::span(bindings).first(bindings.size()-1)),"partial group rejected");++checks;
        auto bad=bindings;bad[0].parent=nullptr;Check(!derived.Refresh(bad),"unknown parent rejected");++checks;
        bad=bindings;bad[0].role=999;Check(!derived.Refresh(bad),"unknown semantic role rejected");++checks;
        bad=bindings;bad[0].output=natives[0].texture.Get();Check(!derived.Refresh(bad),"full stereo child rejected");++checks;
        auto independent=Make(d.Get(),afw_compact_derived::Output(rules[0]));
        Check(afw_compact_work::Tag(independent.texture.Get(),afw_compact_work::Storage::IndependentNative,149),"independent owner");
        bad=bindings;bad[0].output=independent.texture.Get();Check(!derived.Refresh(bad),"equal-size unrelated image rejected");++checks;
        for(const auto& image:outputs){afw_compact_work::Extent e{};Check(!afw_compact_work::Query(image.srv.Get(),149,e),"rejection publishes no tags");++checks;}
        Check(derived.Refresh(bindings)&&derived.Refresh(bindings),"publish and reuse group without retagging");
        for(size_t i=0;i<outputs.size();++i){
            Check(derived.Find(rules[i].role)==outputs[i].texture.Get(),"registered output");
            afw_compact_work::Extent e{};Check(afw_compact_work::Query(outputs[i].srv.Get(),149,e),"query lazy view");
            Clear(c.Get(),outputs[i]);Clear(c.Get(),natives[i]);
            const auto compact=Pixels(d.Get(),c.Get(),outputs[i]),native=Pixels(d.Get(),c.Get(),natives[i]);
            const auto stride=Stride(rules[i].nativeOutput.Format);
            for(size_t p=0;p<compact.size();p+=stride)Check(!memcmp(compact.data()+p,native.data(),stride),"typed compact output equals native clear");
            pixels+=compact.size()/stride;
        }
        // Replace a lazy cache at the same root generation; stale views must
        // immediately lose their identity while unrelated outputs remain valid.
        auto replacement=Make(d.Get(),afw_compact_derived::Output(rules.back()));bad=bindings;
        bad.back().output=replacement.texture.Get();Check(derived.Refresh(bad),"lazy cache replacement");
        afw_compact_work::Extent e{};Check(!afw_compact_work::Query(outputs.back().srv.Get(),149,e),"retired cache tag revoked");++checks;
        Check(afw_compact_work::Query(replacement.srv.Get(),149,e),"replacement registered");
        roots.Reset();Check(!derived.Find(rules[0].role),"root reset invalidates children");++checks;
        Check(!derived.Refresh(bad),"cannot refresh against retired root");++checks;
        derived.Reset();Check(!afw_compact_work::Query(replacement.srv.Get(),149,e),"reset removes lazy tag");++checks;
        Check(afw_compact_work::Query(independent.srv.Get(),149,e)&&e.storage==afw_compact_work::Storage::IndependentNative,"independent owner untouched");
    }
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> data(size);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(queue->GetMessage(i,m,&size),"message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"cases",cases},{"allocationRoles",11},
        {"pixelsCompared",pixels},{"negativeChecks",checks},{"debugWarnings",0},{"lazyReplacementAndRootReset",true},
        {"independentOwnerPreserved",true},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
