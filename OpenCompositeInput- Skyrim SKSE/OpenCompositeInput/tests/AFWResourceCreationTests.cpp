#include "AFWCompactFeatureFixture.h"
#include "../src/AFWResourceCreationWitness.h"
using JSON=nlohmann::json;
int main(int argc,char** argv)try{
    Check(argc==3,"usage hardware|warp report");bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug");
    auto before=Tex(d.Get(),37,19,1);Check(!afw_resource_creation::Describe(before.texture.Get())["available"].get<bool>(),"creation before observer remains unknown");
    Check(MH_Initialize()==MH_OK,"initialize observer hooks");afw_resource_creation::enabled=true;
    Check(afw_resource_creation::Hooks::Attach(d.Get())&&afw_resource_creation::Hooks::Attach(d.Get()),"attach/reuse actual public entries");
    Ptr<ID3D11Device3> newer;HR(d.As(&newer),"Device3 fixture support");
    Check(afw_resource_creation::Hooks::Entries()==4,"one hook per legacy and Device3 texture entry");
    std::vector<F4> pattern(37*19);for(size_t i=0;i<pattern.size();++i)pattern[i]={float(i%17)/17,float(i%13)/13,.125f,1};
    auto image=Tex(d.Get(),37,19,1,&pattern);auto copy=Tex(d.Get(),37,19,1);
    auto a=afw_resource_creation::Describe(image.texture.Get());Check(a["available"].get<bool>()&&a["kind"]==3&&a["initialData"].get<bool>(),"2D original creation witnessed");
    Check(a["requestedDescriptor"].size()==11&&a["requestedDescriptor"][0]==37&&a["requestedDescriptor"][1]==19,"exact creation dimensions");
    Check(a["stack"].size()>1,"creator stack retained");for(const auto& f:a["stack"])Check(f.contains("module")&&f.contains("rva"),"module-relative frame");
    c->CopyResource(copy.texture.Get(),image.texture.Get());auto pixels=Readback(d.Get(),c.Get(),copy);
    Check(pixels.size()==pattern.size()&&!memcmp(pixels.data(),pattern.data(),pixels.size()*sizeof(F4)),"initial pixels and resource copies unchanged");
    D3D11_TEXTURE2D_DESC original{};image.texture->GetDesc(&original);
    D3D11_TEXTURE2D_DESC cacheDesc=original;cacheDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    Ptr<ID3D11Texture2D> cache;HR(d->CreateTexture2D(&cacheDesc,nullptr,&cache),"copy-only cache");
    auto cacheOrigin=afw_resource_creation::Describe(cache.Get());
    Check(cacheOrigin["available"].get<bool>()&&!cacheOrigin["initialData"].get<bool>()&&cacheOrigin["requestedDescriptor"][8]==D3D11_BIND_SHADER_RESOURCE,"copy-only cache origin retained");
    c->CopyResource(cache.Get(),image.texture.Get());c->CopyResource(copy.texture.Get(),cache.Get());
    auto cachedPixels=Readback(d.Get(),c.Get(),copy);
    Check(!memcmp(cachedPixels.data(),pattern.data(),pattern.size()*sizeof(F4)),"copy-only cache pixels preserved");
    D3D11_SUBRESOURCE_DATA initial{};initial.pSysMem=pattern.data();initial.SysMemPitch=37*sizeof(F4);
    Ptr<ID3D11Texture2D> asset;cacheDesc.Usage=D3D11_USAGE_IMMUTABLE;
    HR(d->CreateTexture2D(&cacheDesc,&initial,&asset),"immutable asset");
    Check(!afw_resource_creation::Describe(asset.Get())["available"].get<bool>(),"initialized immutable asset excluded");
    cacheDesc.Usage=D3D11_USAGE_DEFAULT;Ptr<ID3D11Texture2D> defaultAsset;
    HR(d->CreateTexture2D(&cacheDesc,&initial,&defaultAsset),"initialized default asset");
    Check(!afw_resource_creation::Describe(defaultAsset.Get())["available"].get<bool>(),"initialized SRV-only asset excluded");
    D3D11_TEXTURE2D_DESC1 desc1{};memcpy(&desc1,&original,sizeof(original));
    desc1.TextureLayout=D3D11_TEXTURE_LAYOUT_UNDEFINED;Ptr<ID3D11Texture2D1> texture21;
    HR(newer->CreateTexture2D1(&desc1,&initial,&texture21),"Device3 2D");
    auto e=afw_resource_creation::Describe(texture21.Get());D3D11_TEXTURE2D_DESC1 actual1{};texture21->GetDesc1(&actual1);
    Check(e["available"].get<bool>()&&e["apiVersion"]==1&&e["textureLayout"]==desc1.TextureLayout&&
        !memcmp(&desc1,&actual1,sizeof(desc1)),"Device3 descriptor/layout preserved");
    c->CopyResource(copy.texture.Get(),texture21.Get());auto extendedPixels=Readback(d.Get(),c.Get(),copy);
    Check(!memcmp(extendedPixels.data(),pattern.data(),pattern.size()*sizeof(F4)),"Device3 initial pixels preserved");
    afw_resource_creation::Store(image.texture.Get(),3,&original,sizeof(original),false);
    Check(afw_resource_creation::Describe(image.texture.Get())==a&&afw_resource_creation::duplicates==1,"same object cannot overwrite its origin");
    Check(afw_resource_creation::Describe(copy.texture.Get())["ordinal"]!=a["ordinal"],"equal size independent images retain different origins");
    D3D11_TEXTURE2D_DESC full=original;full.MipLevels=0;full.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
    Ptr<ID3D11Texture2D> mips;HR(d->CreateTexture2D(&full,nullptr,&mips),"full mip chain");D3D11_TEXTURE2D_DESC allocated{};mips->GetDesc(&allocated);
    Check(allocated.MipLevels==6&&afw_resource_creation::Describe(mips.Get())["requestedDescriptor"][2]==0,"requested full-chain sentinel preserved separately from actual descriptor");
    D3D11_TEXTURE3D_DESC volume{};volume.Width=11;volume.Height=7;volume.Depth=5;volume.MipLevels=1;volume.Format=DXGI_FORMAT_R32_FLOAT;
    volume.Usage=D3D11_USAGE_DEFAULT;volume.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    Ptr<ID3D11Texture3D> texture3;HR(d->CreateTexture3D(&volume,nullptr,&texture3),"volume");auto v=afw_resource_creation::Describe(texture3.Get());
    Check(v["available"].get<bool>()&&v["requestedDescriptor"].size()==9&&v["requestedDescriptor"][2]==5,"3D producer stays explicitly 3D");
    D3D11_TEXTURE3D_DESC1 volume1{};memcpy(&volume1,&volume,sizeof(volume));Ptr<ID3D11Texture3D1> texture31;
    HR(newer->CreateTexture3D1(&volume1,nullptr,&texture31),"Device3 3D");auto v1=afw_resource_creation::Describe(texture31.Get());
    Check(v1["available"].get<bool>()&&v1["apiVersion"]==1&&v1["kind"]==4&&v1["requestedDescriptor"][2]==5,"Device3 volume origin retained");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=64;bd.StructureByteStride=16;bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.BindFlags=D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE;Ptr<ID3D11Buffer> buffer;HR(d->CreateBuffer(&bd,nullptr,&buffer),"structured buffer");
    afw_resource_creation::Buffer(buffer.Get(),&bd,false);auto b=afw_resource_creation::Describe(buffer.Get());
    Check(b["available"].get<bool>()&&b["kind"]==1&&b["requestedDescriptor"].size()==6,"shared work buffer provenance");
    afw_resource_creation::enabled=false;auto disabled=Tex(d.Get(),37,19,1);Check(!afw_resource_creation::Describe(disabled.texture.Get())["available"].get<bool>(),"disabled capture produces no new metadata");
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> data(size);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(queue->GetMessage(i,m,&size),"message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"pixelsUnchanged",pixels.size()},
        {"hookEntries",afw_resource_creation::Hooks::Entries()},{"retained",afw_resource_creation::retained.load()},
        {"rejected",afw_resource_creation::rejected.load()},{"requestedAndActualMipCountsSeparate",true},
        {"sameSizeOriginsDistinct",true},{"unknownOriginsExplicit",true},{"bufferAnd3DProvenance",true},{"debugWarnings",0},
        {"copyOnlyCachePreserved",true},{"initializedAssetsExcluded",true},{"device3DescriptorsAndPixelsPreserved",true},
        {"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[2])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';MH_Uninitialize();return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
