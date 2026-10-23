#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactSceneTrial.h"
#include "AFWWaterOutputFixture.h"
#include "AFWWaterBindingFixture.h"
#include "AFWWaterBlendCoverageFixture.h"
using afw_compact_trial::JSON;
using afw_compact_trial::Rules;
using afw_compact_trial::WaterInputs;
using afw_compact_trial::DepthStream;
using afw_compact_trial::SceneComparison;
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp report");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");
    auto make=[&](UINT w,UINT h,UINT bind,DXGI_FORMAT format=DXGI_FORMAT_R11G11B10_FLOAT){
        D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.BindFlags=bind;td.Format=format;
        Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,nullptr,&t),"image");return t;
    };
    auto srv=[&](ID3D11Texture2D* t){Ptr<ID3D11ShaderResourceView> v;HR(d->CreateShaderResourceView(t,nullptr,&v),"SRV");return v;};
    auto equal=[&](ID3D11Texture2D* a,ID3D11Texture2D* b){auto r=SceneComparison::Compare(c.Get(),a,b);return r.value("available",false)&&r["changedPixels"]==0;};
    JSON cases=JSON::array(),selectedCases=JSON::array();unsigned negatives=0;
    for(UINT w:{257u,3647u}){
        const UINT h=13,bind=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        Rules rules;rules.width=2*w;rules.height=h;rules.waterInputs=true;
        auto source=make(2*w,h,bind),destination=make(2*w,h,8),other=make(2*w,h,8),third=make(2*w,h,8);
        auto left=make(w,h,bind),right=make(w,h,bind),leftSaved=make(w,h,bind),rightSaved=make(w,h,bind);
        std::vector<afw_native_targets::Slot> slots{{afw_native_targets::Kind::Color,1,source}};
        std::vector<uint32_t> pattern(w*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)pattern[y*w+x]=((12u<<6)|(x%32))|(((11u<<6)|(y%32))<<11)|(((10u<<5)|(x%16))<<22);
        c->UpdateSubresource(left.Get(),0,nullptr,pattern.data(),w*4,0);c->CopyResource(leftSaved.Get(),left.Get());
        for(auto& value:pattern)value^=0x100;
        c->UpdateSubresource(right.Get(),0,nullptr,pattern.data(),w*4,0);c->CopyResource(rightSaved.Get(),right.Get());
        // Native scene deliberately differs from both owned inputs.
        Ptr<ID3D11RenderTargetView> nativeRT;HR(d->CreateRenderTargetView(source.Get(),nullptr,&nativeRT),"native RT");
        const float poison[]{12,6,3,0};c->ClearRenderTargetView(nativeRT.Get(),poison);c->CopyResource(destination.Get(),source.Get());
        afw_native_resource::Operation op{afw_native_resource::Kind::Copy};op.source=source.Get();op.destination=destination.Get();
        std::array<ID3D11Texture2D*,2> eyes{left.Get(),right.Get()};auto view=srv(destination.Get());WaterInputs water;water.Reset(2*w,h);
        Check(!water.Resolve(view.Get(),0),"no dimensional admission before copy");++negatives;
        Check(water.Capture(c.Get(),rules,slots,op,eyes),"copy from owned scene");
        Check(equal(water.Resolve(view.Get(),0),leftSaved.Get())&&equal(water.Resolve(view.Get(),1),rightSaved.Get()),"distinct owned eyes copied exactly");
        // Source changes after the copy must not alter its saved point in time.
        Ptr<ID3D11RenderTargetView> leftRT,rightRT;HR(d->CreateRenderTargetView(left.Get(),nullptr,&leftRT),"left RT");HR(d->CreateRenderTargetView(right.Get(),nullptr,&rightRT),"right RT");
        c->ClearRenderTargetView(leftRT.Get(),poison);c->ClearRenderTargetView(rightRT.Get(),poison);
        Check(equal(water.Resolve(view.Get(),0),leftSaved.Get())&&equal(water.Resolve(view.Get(),1),rightSaved.Get()),"snapshot survives source overwrite");
        auto comparisons=water.CompareSnapshot(c.Get(),view.Get());for(const auto& r:comparisons)Check(r["available"]&&r["comparison"]["changedPixels"].get<unsigned>()>0,"poisoned native never seeded");
        {
            c->PSSetShaderResources(1,1,view.GetAddressOf());
            WaterInputs::RefractionLease lease;
            Check(lease.Begin(c.Get(),water,view.Get(),1),"refraction lease");
            Ptr<ID3D11ShaderResourceView> current;c->PSGetShaderResources(1,1,&current);
            Check(afw_compact_trial::Texture(current.Get()).Get()==water.Resolve(view.Get(),1),"lease binds right owned snapshot");
            lease.End();current.Reset();c->PSGetShaderResources(1,1,&current);
            Check(current==view,"lease restores native binding");c->ClearState();
        }
        water.ObserveMaterial(view.Get(),true);Check(water.Report()["readyMaterialDraws"]==1,"consumer identity joined");
        for(unsigned eye=0;eye<2;++eye){
            WaterInputs selected;auto selectedRules=rules;selectedRules.eyes=afw_compact_work::Eyes(1u<<eye);
            selected.Reset(2*w,h,selectedRules.eyes);
            std::array<ID3D11Texture2D*,2> owned{};owned[eye]=eye?rightSaved.Get():leftSaved.Get();
            Check(selected.Capture(c.Get(),selectedRules,slots,op,owned),"selected refraction copied from owned eye");
            selected.ObserveMaterial(view.Get(),true);
            Check(!selected.Report()["failed"]&&selected.Report()["readyMaterialDraws"]==1,"selected water material accepts its active eye");
            Check(selected.Resolve(view.Get(),eye)&&!selected.Resolve(view.Get(),1-eye)&&equal(selected.Resolve(view.Get(),eye),owned[eye]),"selected refraction exact and inactive eye absent");
            c->PSSetShaderResources(1,1,view.GetAddressOf());
            {WaterInputs::RefractionLease lease;Check(lease.Begin(c.Get(),selected,view.Get(),eye),"selected refraction lease");
                Ptr<ID3D11ShaderResourceView> current;c->PSGetShaderResources(1,1,&current);
                Check(afw_compact_trial::Texture(current.Get()).Get()==selected.Resolve(view.Get(),eye),"selected lease uses active snapshot");}
            Ptr<ID3D11ShaderResourceView> restored;c->PSGetShaderResources(1,1,&restored);Check(restored==view,"selected lease restores binding");c->ClearState();
            auto invalidation=op;invalidation.kind=afw_native_resource::Kind::Update;selected.Invalidate(invalidation);
            Check(!selected.Resolve(view.Get(),eye),"selected snapshot invalidated by write");
            Check(selected.Capture(c.Get(),selectedRules,slots,op,owned),"selected snapshot recaptured");
            selected.ObserveMaterial(view.Get(),true);Check(selected.Report()["readyMaterialDraws"]==2&&!selected.Report()["failed"],"selected snapshot remains valid after recapture");
            Check(selected.Report()["snapshotImagesPerEye"][eye]==1&&selected.Report()["snapshotImagesPerEye"][1-eye]==0,"no inactive refraction snapshot allocated");
            selectedCases.push_back({{"width",w},{"eye",eye},{"report",selected.Report()}});
            selected.ObserveMaterial(view.Get(),false);Check(selected.Report()["failed"]&&!selected.Resolve(view.Get(),eye),"selected water still requires reflection input");++negatives;
            selected.Reset(2*w,h,selectedRules.eyes);owned[eye]=nullptr;
            Check(!selected.Capture(c.Get(),selectedRules,slots,op,owned),"selected water still requires owned active source");++negatives;
        }
        Check(!water.Resolve(srv(other.Get()).Get(),0)&&!water.Resolve(view.Get(),2),"wrong identity and eye rejected");negatives+=2;
        auto registered=slots;registered.push_back({afw_native_targets::Kind::Color,2,destination});Check(!water.Capture(c.Get(),rules,registered,op,eyes),"registered output excluded");++negatives;
        auto bad=op;bad.source=other.Get();Check(!water.Capture(c.Get(),rules,slots,bad,eyes),"wrong source rejected");++negatives;
        bad=op;bad.kind=afw_native_resource::Kind::CopyRegion;Check(!water.Capture(c.Get(),rules,slots,bad,eyes),"partial copy rejected");++negatives;
        bad=op;bad.destination=source.Get();Check(!water.Capture(c.Get(),rules,slots,bad,eyes),"alias rejected");++negatives;
        auto wrongSize=make(w,h,8),wrongFormat=make(2*w,h,8,DXGI_FORMAT_R8G8B8A8_UNORM),wrongBind=make(2*w,h,bind);
        for(auto t:{wrongSize.Get(),wrongFormat.Get(),wrongBind.Get()}){bad=op;bad.destination=t;Check(!water.Capture(c.Get(),rules,slots,bad,eyes),"descriptor excluded");++negatives;}
        Ptr<ID3D11DeviceContext> deferred;HR(d->CreateDeferredContext(0,&deferred),"deferred");Check(!water.Capture(deferred.Get(),rules,slots,op,eyes),"deferred excluded");++negatives;
        // Unsupported writes invalidate an earlier copy; another valid whole
        // copy re-establishes it. Read maps and unrelated writes do not.
        for(auto kind:{afw_native_resource::Kind::Update,afw_native_resource::Kind::CopyRegion,afw_native_resource::Kind::Resolve,
                       afw_native_resource::Kind::DiscardResource,afw_native_resource::Kind::CommandList,afw_native_resource::Kind::Map}){
            bad=op;bad.kind=kind;bad.map=D3D11_MAP_WRITE;water.Invalidate(bad);Check(!water.Resolve(view.Get(),0),"write invalidated");++negatives;
            Check(water.Capture(c.Get(),rules,slots,op,eyes),"new copy restores");
        }
        bad=op;bad.kind=afw_native_resource::Kind::Map;bad.map=D3D11_MAP_READ;water.Invalidate(bad);Check(water.Resolve(view.Get(),0),"read map preserves");
        bad.kind=afw_native_resource::Kind::Unmap;water.Invalidate(bad);Check(water.Resolve(view.Get(),0),"unmap preserves");
        bad.kind=afw_native_resource::Kind::Update;bad.destination=other.Get();water.Invalidate(bad);Check(water.Resolve(view.Get(),0),"unrelated write preserves");
        bad=op;bad.destination=other.Get();Check(water.Capture(c.Get(),rules,slots,bad,eyes),"second bounded candidate");
        bad.destination=third.Get();Check(!water.Capture(c.Get(),rules,slots,bad,eyes)&&!water.Resolve(view.Get(),0),"capacity fails closed");++negatives;
        water.Reset(2*w,h);Check(!water.Resolve(view.Get(),0),"reset invalidates");++negatives;
        Check(!water.Capture(c.Get(),rules,slots,op,{left.Get(),left.Get()}),"eyes cannot alias");++negatives;
        water.Reset(2*w,h);Check(!water.Capture(c.Get(),rules,slots,op,{nullptr,right.Get()}),"missing owned producer rejected");++negatives;
        {
            const char* shader="cbuffer PerTechnique:register(b0){float4 VPOSOffset;}; cbuffer PerMaterial:register(b1){float4 pad[8];float4 FogNearColor;float4 unused;float4 FogParam;float4 unused2;float4 SSRParams;}; float4 main():SV_Target{return VPOSOffset+SSRParams+FogNearColor+FogParam;}";
            Ptr<ID3DBlob> code,error;HR(D3DCompile(shader,strlen(shader),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&code,&error),"constant fixture shader");
            afw_compact_trial::Program program;program.original.assign(static_cast<const uint8_t*>(code->GetBufferPointer()),static_cast<const uint8_t*>(code->GetBufferPointer())+code->GetBufferSize());
            std::vector<uint8_t> a(16),b(208);const std::array<float,4> expected{1.f/(2*w),1.f/h,0,0},ssr{.7f,.2f,1.f/(2*w),1.f/h},fog{20,.01f,1200,1180},fogNear{.1f,.2f,.3f,3};
            memcpy(a.data(),expected.data(),16);memcpy(b.data()+192,ssr.data(),16);
            memcpy(b.data()+160,fog.data(),16);memcpy(b.data()+128,fogNear.data(),16);
            auto cb=[&](const auto& bytes){D3D11_BUFFER_DESC desc{};desc.ByteWidth=UINT(bytes.size());desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA init{bytes.data()};Ptr<ID3D11Buffer> value;HR(d->CreateBuffer(&desc,&init,&value),"fixture cb");return value;};
            auto ca=cb(a),cb1=cb(b);c->PSSetConstantBuffers(0,1,ca.GetAddressOf());c->PSSetConstantBuffers(1,1,cb1.GetAddressOf());
            WaterInputs probe;probe.Reset(2*w,h);probe.ObserveConstants(c.Get(),"fixture",program,[&](ID3D11Buffer* value)->const std::vector<uint8_t>*{return value==ca.Get()?&a:value==cb1.Get()?&b:nullptr;});
            auto constants=probe.Report()["materials"]["fixture"]["constants"];
            Check(constants.size()==4&&constants[0]["available"]&&constants[1]["available"]&&constants[0]["value"]==JSON(expected)&&constants[1]["value"]==JSON(ssr),"reflected water constants, current CPU contents");
            Check(constants[2]["available"]&&constants[3]["available"]&&constants[2]["value"]==JSON(fog)&&constants[3]["value"]==JSON(fogNear),"optical constants reported from current CPU upload");
            auto reader=[&](ID3D11Buffer* value)->const std::vector<uint8_t>*{return value==ca.Get()?&a:value==cb1.Get()?&b:nullptr;};
            Check(probe.SamplingContract(c.Get(),program,reader),"water sampling constants accepted");
            std::array<float,3> optical{};Check(probe.SamplingContract(c.Get(),program,reader,&optical)&&optical==std::array<float,3>{1200,1180,3},"current optical controls decoded");
            float nonfinite=std::numeric_limits<float>::quiet_NaN();memcpy(b.data()+160,&nonfinite,4);
            Check(probe.SamplingContract(c.Get(),program,reader,&optical)&&optical==std::array<float,3>{},"unavailable optics leave original material rendering valid");memcpy(b.data()+160,fog.data(),16);
            Ptr<ID3D11DeviceContext1> c1;HR(c.As(&c1),"optical subrange context");std::vector<uint8_t> padded(512);memcpy(padded.data()+256,b.data(),b.size());auto subrange=cb(padded);
            UINT first=16,count=16;c1->PSSetConstantBuffers1(1,1,subrange.GetAddressOf(),&first,&count);
            auto paddedReader=[&](ID3D11Buffer* value)->const std::vector<uint8_t>*{return value==ca.Get()?&a:value==subrange.Get()?&padded:nullptr;};
            Check(probe.SamplingContract(c.Get(),program,paddedReader,&optical)&&optical==std::array<float,3>{1200,1180,3},"current optical buffer subrange respected");
            c->PSSetConstantBuffers(1,1,cb1.GetAddressOf());
            Check(!probe.SamplingContract(c.Get(),program,[](auto*)->const std::vector<uint8_t>*{return nullptr;}),"unavailable current upload rejected");++negatives;
            float badValue=2.f/(2*w);memcpy(a.data(),&badValue,4);
            Check(!probe.SamplingContract(c.Get(),program,reader),"wrong VPOS width rejected");++negatives;memcpy(a.data(),expected.data(),16);
            badValue=.1f;memcpy(a.data()+8,&badValue,4);
            Check(!probe.SamplingContract(c.Get(),program,reader),"unsupported VPOS offset rejected");++negatives;memcpy(a.data(),expected.data(),16);
            badValue=std::numeric_limits<float>::quiet_NaN();memcpy(b.data()+192,&badValue,4);
            Check(!probe.SamplingContract(c.Get(),program,reader),"nonfinite constants rejected");++negatives;memcpy(b.data()+192,ssr.data(),16);
            D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=D3D11_TEXTURE_ADDRESS_WRAP;sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=FLT_MAX;
            Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"wrap sampler");c->PSSetSamplers(10,1,sampler.GetAddressOf());
            Check(!probe.SamplingContract(c.Get(),program,reader),"wrap sampler rejected");++negatives;
            c->ClearState();
        }
        // Independently specified water mask, including one pixel on the eye
        // boundary. Other RGB channels must not be interpreted as water.
        auto mask=make(2*w,h,bind,DXGI_FORMAT_R8G8B8A8_UNORM);std::vector<uint32_t> pixels(2*w*h,0xff00ffff);
        pixels[2*w*2+3]|=0x10000;pixels[2*w*3+w]|=0x10000;pixels[2*w*6+w+8]|=0xff0000;
        c->UpdateSubresource(mask.Get(),0,nullptr,pixels.data(),2*w*4,0);auto coverage=WaterInputs::Coverage(c.Get(),mask.Get());
        Check(coverage["available"]&&coverage["activeTexels"]==JSON::array({1,2})&&coverage["boundaryTexels"]==JSON::array({1,2}),"mask channel and eye attribution");
        Check(!WaterInputs::Coverage(c.Get(),source.Get())["available"].get<bool>(),"wrong mask format rejected");++negatives;
        {
            auto compactMask=make(w,h,bind,DXGI_FORMAT_R8G8B8A8_UNORM),partial=make(w,h,bind);
            Check(afw_compact_trial::Crop(c.Get(),mask.Get(),compactMask.Get(),0),"mask crop");c->CopyResource(partial.Get(),leftSaved.Get());
            auto intact=afw_compact_trial::WaterCoverage::Compare(c.Get(),leftSaved.Get(),partial.Get(),compactMask.Get());
            Check(intact["available"]&&intact["maskPixels"]==1&&intact["missingMaskedPixels"]==0&&intact["differentMaskedPixels"]==0,"partial coverage oracle");
            uint32_t nanPixel=0xffffffff;D3D11_BOX box{3,2,0,4,3,1};c->UpdateSubresource(partial.Get(),0,&box,&nanPixel,4,0);
            auto missing=afw_compact_trial::WaterCoverage::Compare(c.Get(),leftSaved.Get(),partial.Get(),compactMask.Get());
            Check(missing["maskPixels"]==1&&missing["missingMaskedPixels"]==1&&!missing["filteredCoverageCertified"].get<bool>(),"missing write cannot pass masked audit");++negatives;
            box={8,8,0,9,9,1};c->UpdateSubresource(partial.Get(),0,&box,&nanPixel,4,0);
            auto outside=afw_compact_trial::WaterCoverage::Compare(c.Get(),leftSaved.Get(),partial.Get(),compactMask.Get());
            Check(outside["missingMaskedPixels"]==1&&outside["writtenPixels"]==w*h-2,"unmasked poison remains partial");
        }
        // Production DepthStream routes only copies with an owned valid source.
        auto depth=make(2*w,h,D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE,DXGI_FORMAT_R24G8_TYPELESS);
        slots.push_back({afw_native_targets::Kind::Depth,0,depth});rules.keys[std::pair(1u,0u)]=DXGI_FORMAT_R24G8_TYPELESS;rules.keys[std::pair(0u,1u)]=DXGI_FORMAT_R11G11B10_FLOAT;
        DepthStream stream;const std::array<UINT,1> retained{1};Check(stream.Begin(c.Get(),rules,slots,100,retained),"stream begin");
        afw_native_resource::Operation clear{afw_native_resource::Kind::ClearColor};clear.view=nativeRT.Get();clear.data=poison;stream.Operation(c.Get(),rules,slots,clear);
        stream.Operation(c.Get(),rules,slots,op);Check(stream.Report()["waterInputs"]["copies"]==1,"stream copies owned producer");
        stream.Reset();Check(stream.Report()["waterInputs"]["copies"]==0,"stream resets proof");
        auto waterColor=make(2*w,h,bind);slots.push_back({afw_native_targets::Kind::Color,88,waterColor});
        rules.keys[{0,88}]=DXGI_FORMAT_R11G11B10_FLOAT;rules.reflections=rules.waterMaterials=true;
        Check(stream.Begin(c.Get(),rules,slots,101,retained),"partial water allocation");
        Check(!stream.Valid(waterColor.Get(),0)&&!stream.Get(waterColor.Get(),1),"partial water not promoted to general color");++negatives;
        Check(stream.Report()["waterMaterials"]["enabled"]&&stream.Report()["waterMaterials"]["draws"]==0,"partial water starts unwritten");
        stream.RecordColorWrite(waterColor.Get());
        Check(stream.ContentRevision(waterColor.Get())==0&&!stream.Valid(waterColor.Get(),0)&&!stream.Get(waterColor.Get(),1),
            "partial water draw accounting cannot create retained validity or throw on a missing entry");
        stream.Operation(c.Get(),rules,slots,clear);
        const auto revision=stream.ContentRevision(source.Get());
        stream.RecordColorWrite(source.Get());
        Check(stream.ContentRevision(source.Get())>revision&&stream.Valid(source.Get(),0)&&stream.Valid(source.Get(),1),
            "completed retained-color draw advances revision without losing valid content");
        stream.Reset();
        cases.push_back({{"width",w},{"snapshotComparison",comparisons},{"coverage",coverage},{"passed",true}});
    }
    auto outputMerger=WaterOutputFixture(d.Get(),c.Get());
    auto drawBindings=WaterBindingFixture(d.Get(),c.Get());
    auto filteredCoverage=WaterBlendCoverageFixture(d.Get(),c.Get());
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<uint8_t> b(size);auto* message=reinterpret_cast<D3D11_MESSAGE*>(b.data());info->GetMessage(i,message,&size);if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<message->pDescription<<'\n';}}
    JSON report={{"passed",warnings==0},{"debugWarnings",warnings},{"negativeCases",negatives},{"cases",cases},{"nativeInputsPoisoned",true},{"copyMomentVerified",true},{"performanceMeasured",false}};
    report["selectedEyes"]=selectedCases;
    report["outputMerger"]=outputMerger;
    report["drawBindings"]=drawBindings;
    report["filteredCoverage"]=filteredCoverage;
    report["partialWaterRevisionTested"]=true;
    std::ofstream(argv[2])<<report.dump(2);Check(warnings==0,"no D3D warnings");return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
