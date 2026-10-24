static void AFWDiagnosticMark(const char*);
#define AFW_WORLD_STAGE_DIAGNOSTIC(name) AFWDiagnosticMark(name)
#include "AFWCompactFeatureFixture.h"
#include "AFWGpuCost.h"
#include "AFWWorldStageCost.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeWater.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeWorld.h"
#include <thread>
#include <nlohmann/json.hpp>
#include "../src/AFWFinishedWaterSource.h"
using JSON=nlohmann::json;
using Parameters=afw_finished_water::Parameters;
using Images=afw_finished_water::Images;
struct Image {Ptr<ID3D11Texture2D> texture;Ptr<ID3D11ShaderResourceView> view;};
static Image Make(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,const void* data,UINT pixelBytes=4){
    D3D11_TEXTURE2D_DESC t{};t.Width=w;t.Height=h;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;t.Format=format;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initial{data,w*pixelBytes,0};Image image;HR(d->CreateTexture2D(&t,data?&initial:nullptr,&image.texture),"water image");
    D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;v.Texture2D.MipLevels=1;v.Format=format==DXGI_FORMAT_R24G8_TYPELESS?DXGI_FORMAT_R24_UNORM_X8_TYPELESS:format;
    HR(d->CreateShaderResourceView(image.texture.Get(),&v,&image.view),"water view");return image;
}
static std::vector<uint8_t> Pixels(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t){
    D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> s;HR(d->CreateTexture2D(&desc,nullptr,&s),"water readback");c->CopyResource(s.Get(),t);
    const UINT bytes=desc.Format==DXGI_FORMAT_R8_UNORM||desc.Format==DXGI_FORMAT_R8_UINT?1:desc.Format==DXGI_FORMAT_R16G16B16A16_FLOAT?8:4;
    D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(s.Get(),0,D3D11_MAP_READ,0,&map),"water map");std::vector<uint8_t> result(size_t(desc.Width)*desc.Height*bytes);
    for(UINT y=0;y<desc.Height;++y)memcpy(result.data()+size_t(y)*desc.Width*bytes,static_cast<uint8_t*>(map.pData)+size_t(y)*map.RowPitch,size_t(desc.Width)*bytes);
    c->Unmap(s.Get(),0);return result;
}
static std::vector<uint8_t> Load(const JSON& file){auto data=Read(afw_compact_shader::LongPath(file.at("path").get<std::string>()));std::vector<uint8_t> bytes(data.begin(),data.end());
    afw_compact_shader::Digest digest{};Check(afw_compact_shader::Hash(bytes,digest)&&afw_compact_shader::Hex(digest)==file.at("sha256").get<std::string>(),"water fixture digest");return bytes;}
static Parameters Params(UINT w,UINT h){Parameters p;p.width=w;p.height=h;p.nearZ=1;p.farZ=100;p.fogEnd=p.fogRange=100;p.fogPower=1;
    for(UINT i=0;i<4;++i)p.inverse[i*4+i]=p.transform[i*4+i]=1;p.source[0]=p.target[0]=-1;p.source[1]=p.target[1]=1;p.source[2]=p.target[2]=1;p.source[3]=p.target[3]=-1;return p;}
static void SourceInputs(ID3D11Device* d){
    constexpr UINT w=41,h=29;
    auto nativeDepth=Make(d,w*2,h,DXGI_FORMAT_R24G8_TYPELESS,nullptr),nativeMask=Make(d,w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr);
    auto depth=Make(d,w,h,DXGI_FORMAT_R24G8_TYPELESS,nullptr),mask=Make(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr);
    for(UINT eye:{0u,1u}){
        afw_compact_trial::FinishedWaterSource source;source.Begin(d,w,h,eye,10,20);
        Check(!source.View(0,10,20,eye),"unsealed water unavailable");
        Check(source.Observe(0,nativeDepth.texture.Get(),depth.texture.Get(),3)&&source.Observe(1,nativeMask.texture.Get(),mask.texture.Get(),4),"water sources admitted");
        source.ObserveOptics({150,160,2.8f});source.ObserveOptics({150,160,2.8f});
        auto current=[&](ID3D11Texture2D* t){return t==nativeDepth.texture.Get()?std::pair{depth.texture.Get(),uint64_t(3)}:std::pair{mask.texture.Get(),uint64_t(4)};};
        Check(source.Seal(current)&&source.View(0,10,20,eye)&&source.View(1,10,20,eye),"current water sealed");
        Check(source.OpticsReady()&&source.Optics()==std::array<float,3>{150,160,2.8f},"current uniform optical uploads sealed");
        Check(!source.View(0,11,20,eye)&&!source.View(0,10,21,eye)&&!source.View(0,10,20,1-eye),"water frame generation and eye guarded");
        Check(!source.Seal([&](ID3D11Texture2D* t){auto p=current(t);++p.second;return p;})&&!source.View(0,10,20,eye),"water overwritten after producer rejected");
        source.Begin(d,w,h,eye,11,21);Check(!source.Observe(0,nativeDepth.texture.Get(),nativeDepth.texture.Get(),1),"native water alias rejected");
        source.Begin(d,w,h,eye,11,21);Check(!source.Observe(0,nativeDepth.texture.Get(),mask.texture.Get(),1),"water format rejected");
        source.Begin(d,w,h,eye,11,21);Check(source.Observe(0,nativeDepth.texture.Get(),depth.texture.Get(),3)&&!source.Seal(current),"missing water mask rejected");
        source.Begin(d,w,h,eye,11,21);Check(source.Observe(0,nativeDepth.texture.Get(),depth.texture.Get(),3)&&!source.Observe(0,nativeDepth.texture.Get(),depth.texture.Get(),4),"changing water producer rejected");
        for(UINT mode=0;mode<3;++mode){source.Begin(d,w,h,eye,12,22);
            Check(source.Observe(0,nativeDepth.texture.Get(),depth.texture.Get(),3)&&source.Observe(1,nativeMask.texture.Get(),mask.texture.Get(),4),"optical guard sources");
            if(mode==0){source.ObserveOptics({150,160,2.8f});source.ObserveOptics({150,180,2.8f});}
            if(mode==1)source.ObserveOptics({150,0,2.8f});
            Check(source.Seal(current)&&!source.OpticsReady(),"mixed invalid or missing optics cannot authorize coherent lookup");
        }
    }
}
static JSON Synthetic(ID3D11Device* d,ID3D11DeviceContext* c,const std::vector<uint8_t>& code,UINT model=0){
    constexpr UINT w=41,h=29;std::vector<uint8_t> colors(w*h*4),mask(w*h*4,0);std::vector<float> a(w*h,.8f),b(w*h,.95f);
    for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){auto i=(y*w+x)*4;colors[i]=uint8_t((x*43+y*29)%256);colors[i+1]=uint8_t((x*21+y*17)%256);colors[i+2]=uint8_t((x*13+y*41)%256);colors[i+3]=255;mask[i+2]=128;}
    auto source=Make(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,colors.data()),water=Make(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,mask.data());
    auto depth=Make(d,w,h,DXGI_FORMAT_R32_FLOAT,a.data()),opaque=Make(d,w,h,DXGI_FORMAT_R32_FLOAT,b.data());
    Images images{depth.view.Get(),source.view.Get(),water.view.Get(),opaque.view.Get(),source.view.Get(),depth.view.Get()};
    afw_finished_water::Detail pass;Check(pass.Prepare(d,code.data(),code.size(),w,h),"water prepare");auto p=Params(w,h);p.model=model;
    c->PSSetShaderResources(5,1,source.view.GetAddressOf());
    auto execute=[&](){Check(pass.Execute(p,images),"water execute");Ptr<ID3D11ShaderResourceView> restored;c->PSGetShaderResources(5,1,&restored);Check(restored==source.view,"water restores caller state");return Pixels(d,c,pass.Texture());};
    Check(execute()==colors,"identity preserves all color bytes");p.transform[3]=.25f;p.inverse[3]=-.25f;
    std::fill(mask.begin(),mask.end(),0);c->UpdateSubresource(water.texture.Get(),0,nullptr,mask.data(),w*4,0);
    Check(execute()==colors,"dry image unchanged");for(UINT i=0;i<w*h;++i)mask[i*4+2]=128;
    c->UpdateSubresource(water.texture.Get(),0,nullptr,mask.data(),w*4,0);p.fogEnd=p.fogRange=1;
    Check(execute()==colors,"opaque deep water unchanged");p.fogEnd=p.fogRange=100;
    auto foreground=std::vector<float>(w*h,.5f);c->UpdateSubresource(opaque.texture.Get(),0,nullptr,foreground.data(),w*4,0);
    Check(execute()==colors,"foreground depth cannot become underwater detail");c->UpdateSubresource(opaque.texture.Get(),0,nullptr,b.data(),w*4,0);
    for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)if(x>16&&x<24)mask[(y*w+x)*4+2]=0;
    c->UpdateSubresource(water.texture.Get(),0,nullptr,mask.data(),w*4,0);
    auto after=execute();UINT changes=0;
    for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){auto i=(y*w+x)*4;bool changed=memcmp(after.data()+i,colors.data()+i,4)!=0;changes+=changed;
        if(!mask[i+2]||x<5||y<5||x>=w-5||y>=h-5)Check(!changed,"non-water and peripheral filter footprints preserved");Check(after[i+3]==colors[i+3],"alpha unchanged");}
    Check(changes>0,"shallow water fine detail corrected");
    auto historical=colors;for(UINT i=0;i<w*h;++i)historical[i*4+3]=128;c->UpdateSubresource(source.texture.Get(),0,nullptr,historical.data(),w*4,0);
    if(model!=2)Check(execute()==historical,"history-owned pixels unchanged");
    else{const auto partial=execute();Check(partial!=historical,"current confidence is not historical ownership");
        for(UINT i=0;i<w*h;++i)Check(partial[i*4+3]==128,"partial current confidence unchanged");}
    c->UpdateSubresource(source.texture.Get(),0,nullptr,colors.data(),w*4,0);
    Check(Pixels(d,c,source.texture.Get())==colors&&Pixels(d,c,water.texture.Get())==mask,"water never changes source inputs");
    p.fogRange=0;Check(!pass.Execute(p,images)&&!pass.Color(),"invalid optical parameters invalidate output");p.fogRange=100;
    auto invalid=images;invalid.mask=depth.view.Get();Check(!pass.Execute(p,invalid),"wrong mask format rejected");
    p.model=4;Check(!pass.Execute(p,images)&&!pass.Color(),"unknown water model rejected");p.model=model;
    Check(Pixels(d,c,depth.texture.Get())==std::vector<uint8_t>(reinterpret_cast<uint8_t*>(a.data()),reinterpret_cast<uint8_t*>(a.data()+a.size())),"source depth unchanged");
    c->ClearState();return {{"passed",true},{"identityExact",true},{"dryExact",true},{"deepExact",true},{"nonWaterExact",true},{"historyExact",model!=2},{"inputsUnchanged",true},{"stateRestored",true},{"changedPixels",changes}};
}
#include "AFWDirectStereoWaterEdgeFixture.h"
#include "AFWDirectStereoAppearanceFixture.h"
#include "AFWDirectStereoHistoryFilterFixture.h"
#include "AFWDirectStereoMaterialFixture.h"
#include "AFWDirectStereoWaterStabilityFixture.h"
#include "AFWDirectStereoPlaneFixture.h"
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp job output");auto job=JSON::parse(Read(argv[2]));std::filesystem::create_directories(argv[3]);auto folder=std::filesystem::path(argv[3]);
    if(job.contains("compileSource")){auto source=Read(job["compileSource"].get<std::string>());Ptr<ID3DBlob> code,error;
        auto hr=D3DCompile(source.data(),source.size(),"finished-water",nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_PACK_MATRIX_ROW_MAJOR|D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
        if(FAILED(hr)&&error)std::cerr<<static_cast<char*>(error->GetBufferPointer());HR(hr,"compile water detail");auto data=Bytes(code.Get());afw_compact_shader::Digest hash{};Check(afw_compact_shader::Hash(data,hash),"water program hash");
        auto path=std::filesystem::absolute(folder/"water-detail.dxbc");std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<const char*>(data.data()),data.size());out.close();
        std::ofstream(folder/"program.json")<<JSON({{"path",path.string()},{"sha256",afw_compact_shader::Hex(hash)}}).dump(2);return 0;}
    auto code=Load(job.at("program"));Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    const bool benchmark=job.value("benchmark",false);
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,benchmark?0:D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"water device");
    Ptr<ID3D11InfoQueue> info;if(!benchmark)HR(d.As(&info),"water debug");SourceInputs(d.Get());JSON result=Synthetic(d.Get(),c.Get(),code);result["coherentModel"]=Synthetic(d.Get(),c.Get(),code,1);
    if(job.value("currentLayer",false)){result["currentLayer"]=Synthetic(d.Get(),c.Get(),code,2);result["edgeFade"]=WaterEdgeCases(d.Get(),c.Get(),code);
        result["ownership"]=WaterOwnershipCases(d.Get(),c.Get(),job.at("worldPrograms"));}
    if(job.value("temporal",false))result["temporal"]=WaterTemporalCases(d.Get(),c.Get(),code);
    if(job.value("appearance",false))result["appearance"]=AppearanceCases(d.Get(),c.Get(),code);
    if(job.value("historyPrimary",false))result["historyPrimary"]=HistoryPrimaryCases(d.Get(),c.Get(),code);
    if(job.value("historyPrimary",false))result["historyPrimaryWorld"]=HistoryPrimaryWorldCases(d.Get(),c.Get(),job.at("worldPrograms"));
    if(job.contains("historyFilterControl"))result["historyFilter"]=HistoryFilterCases(d.Get(),c.Get(),job.at("worldPrograms"),job.at("historyFilterControl"));
    if(job.contains("materialMotion"))result["materialMotion"]=MaterialMotionCases(d.Get(),c.Get(),job.at("materialMotion"),job.at("worldPrograms"),job.value("planarHistory",false),job.contains("referenceMaterialMotion")?&job.at("referenceMaterialMotion"):nullptr);
    if(job.value("waterStability",false))result["waterStability"]=WaterStabilityCases(d.Get(),c.Get(),job.at("worldPrograms"));
    if(job.value("planarHistory",false))result["planarHistory"]=PlanarHistoryCases(d.Get(),c.Get(),job.at("worldPrograms"));
    result["borrowedSourceGuardTested"]=true;result["materialOpticalGuardTested"]=true;JSON frames=JSON::array();
    for(const auto& f:job.value("frames",JSON::array())){
        const UINT w=f["width"],h=f["height"];std::array<Image,6> inputs;
        const char* names[]{"depth","world","mask","opaque","warped","warpedDepth"};
        const DXGI_FORMAT formats[]{DXGI_FORMAT_R24G8_TYPELESS,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R24G8_TYPELESS,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R32_FLOAT};
        for(UINT i=0;i<(job.value("reconstructCurrent",false)?4u:6u);++i){auto data=Load(f.at(names[i]));Check(data.size()==size_t(w)*h*4,"water plane size");inputs[i]=Make(d.Get(),w,h,formats[i],data.data());}
        auto p=Params(w,h);p.inverse=f.at("inverse").get<std::array<float,16>>();p.transform=f.at("transform").get<std::array<float,16>>();
        for(UINT i=0;i<4;++i){p.source[i]=f["source"][i];p.target[i]=f["target"][i];}p.nearZ=f["nearZ"];p.farZ=f["farZ"];
        p.fogEnd=job.value("fogEnd",256.f);p.fogRange=job.value("fogRange",256.f);p.fogPower=job.value("fogPower",1.f);p.refractionScale=job.value("refractionScale",.75f);p.radius=job.value("radius",3.f);
        p.model=job.value("model",0u);
        if(f.contains("optics")){const auto values=f.at("optics").get<std::array<float,3>>();p.fogEnd=values[0];p.fogRange=values[1];p.fogPower=values[2];}
        Images images{inputs[0].view.Get(),inputs[1].view.Get(),inputs[2].view.Get(),inputs[3].view.Get(),inputs[4].view.Get(),inputs[5].view.Get()};
        if(f.contains("history")){
            frames.push_back(ReplayWaterTemporal(d.Get(),c.Get(),code,job.at("worldPrograms"),p,images,f.at("history"),folder));continue;}
        if(job.value("reconstructCurrent",false)){
            const auto name=std::to_string(f["frame"].get<UINT>())+"-color.bin";
            auto report=ReplayWaterCurrent(d.Get(),c.Get(),code,job.at("worldPrograms"),p,images,folder/name);
            report["frame"]=f["frame"];report["file"]=name;frames.push_back(report);continue;}
        afw_finished_water::Detail pass;Check(pass.Prepare(d.Get(),code.data(),code.size(),w,h)&&pass.Execute(p,images),"captured water correction");
        auto bytes=Pixels(d.Get(),c.Get(),pass.Texture());const auto name=std::to_string(f["frame"].get<UINT>())+"-color.bin";std::ofstream out(folder/name,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();
        const auto cost=GpuCost(d.Get(),c.Get(),[&]{Check(pass.Execute(p,images),"timed water execute");},8,benchmark?9:1);
        Check(bytes==Pixels(d.Get(),c.Get(),pass.Texture()),"frozen water output changed");
        frames.push_back({{"frame",f["frame"]},{"file",name},{"gpuMs",cost["medianMs"]},{"iterations",8},{"timing",cost}});
    }
    c->ClearState();UINT warnings=0;for(UINT64 i=0;info&&i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> data(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"water D3D warnings");result["frames"]=frames;result["debugWarnings"]=warnings;result["productionReady"]=false;std::ofstream(folder/"result.json")<<result.dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
