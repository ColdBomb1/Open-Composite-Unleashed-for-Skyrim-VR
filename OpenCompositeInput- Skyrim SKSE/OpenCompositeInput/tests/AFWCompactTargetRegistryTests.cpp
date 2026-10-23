#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactTargetRegistry.h"
#include "../src/AFWCompactRasterPass.h"
#include "../src/AFWCompactNativePost.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
using afw_compact_targets::Rule; using afw_compact_targets::Key; using afw_compact_targets::Kind; using afw_compact_targets::Storage; using afw_compact_targets::Registry; using afw_compact_targets::Valid;
static D3D11_TEXTURE2D_DESC Description(const JSON& row){
    D3D11_TEXTURE2D_DESC d{};d.Width=row["width"];d.Height=row["height"];d.MipLevels=row["mips"];
    d.ArraySize=row["arraySize"];d.Format=DXGI_FORMAT(row["format"].get<UINT>());
    d.SampleDesc={row["samples"],row["quality"]};d.Usage=D3D11_USAGE(row["usage"].get<UINT>());
    d.BindFlags=row["bind"];d.MiscFlags=row["misc"];return d;
}
static Rule FixtureRule(Key key,Storage storage,ID3D11Texture2D* texture){
    Rule r{};r.key=key;r.storage=storage;texture->GetDesc(&r.compact);r.native=r.compact;
    if(storage==Storage::CompactScene)r.native.Width*=2;return r;
}
int main(int argc,char** argv)try{
    Check(argc==5,"usage hardware|warp ownedTargets codeManifest report");const bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");auto job=JSON::parse(Read(argv[2]));
    Check(job["nativeTargetCount"]==109&&job["unresolvedNativeSlots"].empty()&&!job["wholePipelineReady"].get<bool>(),"observed scoped ownership plan");
    std::vector<Rule> observed;size_t checks=0;
    for(const auto& row:job["rules"]){Rule r{};r.key={Kind(row["kind"].get<UINT>()),row["target"]};r.storage=Storage(row["storage"].get<UINT>());
        r.native=Description(row["native"]);r.compact=r.native;r.compact.Width=row["compactExtent"][0];r.compact.Height=row["compactExtent"][1];
        r.fullMipChain=row["fullMipChain"];r.compact.MipLevels=row["compactMips"];
        Check(Valid(r),"all actual native target descriptors form valid explicit rules");observed.push_back(r);
        auto bad=r;bad.compact.Format=DXGI_FORMAT_UNKNOWN;Check(!Valid(bad),"format change rejected");++checks;
        if(r.fullMipChain){bad=r;bad.compact.MipLevels+=1;Check(!Valid(bad),"stale full-chain mip count rejected");++checks;}
        if(r.storage==Storage::IndependentNative){bad=r;bad.compact.Width+=1;Check(!Valid(bad),"independent image cannot be resized");++checks;}
    }
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    Registry actualPlan;Check(actualPlan.Prepare(d.Get(),147,observed),"actual 109-rule plan prepares without allocation");
    Check(!actualPlan.Commit(),"uncollected observed objects cannot authorize rendering");++checks;
    std::vector<F4> pixels(97*53,{.25f,.5f,.75f,1});
    std::array<Texture,8> colors;colors[0]=Tex(d.Get(),97,53,1,&pixels);
    for(size_t i=1;i<colors.size();++i)colors[i]=Tex(d.Get(),97,53,1);
    auto copy=Tex(d.Get(),97,53,1),independent=Tex(d.Get(),97,53,1);
    D3D11_TEXTURE2D_DESC zd{};zd.Width=97;zd.Height=53;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;
    zd.Format=DXGI_FORMAT_D32_FLOAT;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL;Ptr<ID3D11Texture2D> z;
    HR(d->CreateTexture2D(&zd,nullptr,&z),"depth");Ptr<ID3D11DepthStencilView> dsv;HR(d->CreateDepthStencilView(z.Get(),nullptr,&dsv),"depth view");
    const std::array<UINT,8> targets{1,7,71,68,69,70,72,73};std::vector<Rule> rules;
    for(size_t i=0;i<colors.size();++i)rules.push_back(FixtureRule({Kind::Color,targets[i]},Storage::CompactScene,colors[i].texture.Get()));
    rules.push_back(FixtureRule({Kind::Color,2},Storage::CompactScene,copy.texture.Get()));
    rules.push_back(FixtureRule({Kind::Depth,0},Storage::CompactScene,z.Get()));
    rules.push_back(FixtureRule({Kind::Color,115},Storage::IndependentNative,independent.texture.Get()));
    rules.push_back(FixtureRule({Kind::Provider,100},Storage::CompactScene,colors[0].texture.Get()));
    Registry registry;Check(registry.Prepare(d.Get(),147,rules),"prepare fixture ownership transaction");
    Check(!registry.Collect({Kind::Color,124},colors[0].texture.Get()),"unregistered target rejected");++checks;
    for(size_t i=0;i<colors.size();++i)Check(registry.Collect({Kind::Color,targets[i]},colors[i].texture.Get()),"collect scene MRT");
    Check(!registry.Collect({Kind::Color,115},colors[0].texture.Get()),"same sized independent/scene alias conflict rejected");++checks;
    Check(registry.Collect({Kind::Provider,100},colors[0].texture.Get()),"same-domain alias retained");
    Check(registry.Collect({Kind::Depth,0},z.Get())&&registry.Collect({Kind::Color,2},copy.texture.Get()),"collect depth/post");
    afw_compact_work::Extent extent{};
    Check(!registry.Commit()&&!afw_compact_work::Query(colors[0].srv.Get(),147,extent),"partial transaction publishes no tags");++checks;
    Check(registry.Collect({Kind::Color,115},independent.texture.Get())&&registry.Commit(),"complete transaction publishes once");
    Check(registry.Targets()==12&&registry.Allocations()==11&&registry.Find({Kind::Provider,100})==registry.Find({Kind::Color,1}),"alias has one registered allocation");
    std::array<Ptr<ID3D11RenderTargetView>,8> views;std::array<ID3D11RenderTargetView*,8> raw{};
    for(size_t i=0;i<colors.size();++i){HR(d->CreateRenderTargetView(colors[i].texture.Get(),nullptr,&views[i]),"MRT view");raw[i]=views[i].Get();}
    c->OMSetRenderTargets(8,raw.data(),dsv.Get());D3D11_VIEWPORT native{0,0,194,53,0,.9999979734420776f};c->RSSetViewports(1,&native);
    afw_compact_raster::GeometryLease geometry;
    Check(geometry.Begin(c.Get(),{147,0,0},{194,53},extent)&&extent.width==97&&extent.height==53,"registry feeds complete eight-output compact raster");
    geometry.End();UINT count=1;D3D11_VIEWPORT restored{};c->RSGetViewports(&count,&restored);
    Check(!memcmp(&native,&restored,sizeof(native)),"native viewport and depth range restored");
    c->ClearState();const float sentinel[]{.1f,.2f,.3f,1};c->ClearUnorderedAccessViewFloat(independent.uavs[0].Get(),sentinel);
    const std::string identity="dc0fd6b7c9b85ee86edae933d8cfbd354b8cb2377311c53017003da9efee2ed8";
    auto manifest=JSON::parse(Read(argv[3]));auto blob=Read(manifest["bytecodeFiles"][identity].get<std::string>());
    std::span<const uint8_t> code(reinterpret_cast<const uint8_t*>(blob.data()),blob.size());afw_compact_shader::Digest hash{};
    Check(afw_compact_shader::Hash(code,hash)&&afw_compact_shader::Hex(hash)==identity,"original engine copy program identity");
    Ptr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(code.data(),code.size(),nullptr,&shader),"native post program");
    afw_compact_native_post::Program post;
    Check(post.Prepare(d.Get(),shader.Get(),code,{hash,afw_compact_native_post::Pass::CopyRegion},32),"prepare native post consumer");
    const std::array<UINT,8> cb{0,0,194,53,0,0,0,0};D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(cb);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{cb.data()};Ptr<ID3D11Buffer> buffer;HR(d->CreateBuffer(&bd,&initial,&buffer),"native copy CB");
    c->CSSetShader(shader.Get(),nullptr,0);auto b=buffer.Get();c->CSSetConstantBuffers(0,1,&b);
    auto srv=colors[0].srv.Get();auto uav=copy.uavs[0].Get();c->CSSetShaderResources(0,1,&srv);c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
    afw_compact_work::Dispatch dispatch;
    Check(post.Begin(c.Get(),{147,0,0},{{194,53},{194,53}},
        {buffer.Get(),0,4096,{reinterpret_cast<const uint8_t*>(cb.data()),sizeof(cb)}},dispatch),"registered scene-to-post transaction");
    Check(dispatch.x==13&&dispatch.y==7&&dispatch.z==1,"dispatch derives from compact output extent");
    c->Dispatch(dispatch.x,dispatch.y,dispatch.z);post.End();
    auto result=Readback(d.Get(),c.Get(),copy),ui=Readback(d.Get(),c.Get(),independent);
    for(size_t i=0;i<pixels.size();++i){Check(!memcmp(&result[i],&pixels[i],sizeof(F4)),"native post copies all compact pixels exactly");
        Near(ui[i].x,sentinel[0],"independent image x");Near(ui[i].y,sentinel[1],"independent image y");Near(ui[i].z,sentinel[2],"independent image z");}
    registry.Reset();Check(!afw_compact_work::Query(colors[0].srv.Get(),147,extent)&&!registry.Find({Kind::Color,1}),"reset revokes old generation");++checks;
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> data(size);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(queue->GetMessage(i,m,&size),"message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"actualDescriptorRules",observed.size()},
        {"fixtureMRTs",8},{"fixtureRegisteredTargets",12},{"fixtureAllocations",11},{"pixelsCompared",result.size()+ui.size()},
        {"nativePostDispatch",{dispatch.x,dispatch.y,dispatch.z}},{"negativeChecks",checks},{"debugWarnings",0},
        {"partialPublicationRejected",true},{"independentSameSizeImagePreserved",true},{"generationRevoked",true},
        {"wholePipelineReady",false},{"performanceMeasured",false},{"providerCreationQualified",false}};
    std::ofstream(argv[4])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
