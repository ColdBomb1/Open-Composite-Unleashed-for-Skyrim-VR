#include "AFWCompactFeatureFixture.h"
#include "../src/AFWZeroTexture.h"
using JSON=nlohmann::json;
using afw_compact_resources::ZeroTexture;

static D3D11_TEXTURE2D_DESC Desc(DXGI_FORMAT format,UINT width=15,UINT bind=D3D11_BIND_SHADER_RESOURCE){
    D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=7;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
    d.Format=format;d.BindFlags=bind;d.Usage=D3D11_USAGE_DEFAULT;return d;
}
static void Equal(ID3D11DeviceContext* c,ID3D11Texture2D* a,ID3D11Texture2D* b){
    const auto r=afw_native_mirror::ImageComparison::Compare(c,a,b);
    Check(r.value("available",false)&&r.value("changedPixels",uint64_t(-1))==0,"zero initialization exact pixels");
}
static void Exercise(ID3D11Device* d,ID3D11DeviceContext* c,DXGI_FORMAT f,UINT w,UINT bind,ZeroTexture& init){
    auto desc=Desc(f,w,bind);const auto bytes=afw_native_mirror::ImageComparison::Bytes(f);
    std::vector<uint8_t> data(size_t(w)*desc.Height*bytes);D3D11_SUBRESOURCE_DATA source{data.data(),w*bytes,0};
    Ptr<ID3D11Texture2D> reference,image;HR(d->CreateTexture2D(&desc,&source,&reference),"CPU zero baseline");
    HR(init.Create(c,desc,true,image),"GPU zero allocation");Equal(c,reference.Get(),image.Get());
    D3D11_TEXTURE2D_DESC actual{};image->GetDesc(&actual);
    Check(actual.Width==w&&actual.Height==desc.Height&&actual.Format==f&&actual.MipLevels==1&&actual.ArraySize==1&&
        actual.SampleDesc.Count==1&&actual.SampleDesc.Quality==0&&actual.Usage==desc.Usage&&
        actual.CPUAccessFlags==0&&actual.MiscFlags==0&&(actual.BindFlags&bind)==bind,"allocation contract preserved");
    if(f==DXGI_FORMAT_R24G8_TYPELESS||f==DXGI_FORMAT_R32_TYPELESS||f==DXGI_FORMAT_R16_TYPELESS)
        Check(actual.BindFlags==bind,"depth and unbound bridge bindings exact");
    if(bind&D3D11_BIND_DEPTH_STENCIL)return;
    // Both eye choices and an odd-width overlap: only the selected region may
    // change. The other half must stay bitwise zero across fresh generations.
    for(UINT eye=0;eye<2;++eye){
        HR(init.Create(c,desc,true,image),"next generation zero");
        auto half=desc;half.Width=(w+1)/2;half.BindFlags=0;
        std::vector<uint8_t> payload(size_t(half.Width)*half.Height*bytes,0x25);
        D3D11_SUBRESOURCE_DATA seed{payload.data(),half.Width*bytes,0};Ptr<ID3D11Texture2D> owned;
        HR(d->CreateTexture2D(&half,&seed,&owned),"owned eye seed");
        std::fill(data.begin(),data.end(),0);
        for(UINT y=0;y<desc.Height;++y)memcpy(data.data()+(size_t(y)*w+eye*(w/2))*bytes,payload.data()+size_t(y)*half.Width*bytes,half.Width*bytes);
        c->UpdateSubresource(reference.Get(),0,nullptr,data.data(),w*bytes,0);
        c->CopySubresourceRegion(image.Get(),0,eye*(w/2),0,0,owned.Get(),0,nullptr);Equal(c,reference.Get(),image.Get());
    }
}
static std::vector<uint32_t> DepthStorage(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* image){
    D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);const auto width=desc.Width,height=desc.Height;
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&desc,nullptr,&staging),"depth storage readback");c->CopyResource(staging.Get(),image);
    D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map),"depth storage map");
    std::vector<uint32_t> result(size_t(width)*height);
    for(UINT y=0;y<height;++y)memcpy(result.data()+size_t(y)*width,static_cast<const uint8_t*>(map.pData)+size_t(y)*map.RowPitch,width*4);
    c->Unmap(staging.Get(),0);return result;
}
static unsigned DepthAndOverwrite(ID3D11Device* d,ID3D11DeviceContext* c,ZeroTexture& init){
    unsigned cases=0;
    for(UINT eye=0;eye<2;++eye){
        auto half=Desc(DXGI_FORMAT_R24G8_TYPELESS,7,D3D11_BIND_DEPTH_STENCIL);auto full=half;full.Width=14;full.BindFlags=0;
        Ptr<ID3D11Texture2D> depth,bridge,atlas;HR(init.Create(c,half,true,depth),"GPU depth zero");
        D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        Ptr<ID3D11DepthStencilView> view;HR(d->CreateDepthStencilView(depth.Get(),&vd,&view),"owned depth view");
        c->ClearDepthStencilView(view.Get(),D3D11_CLEAR_DEPTH,.25f,0);
        for(auto pixel:DepthStorage(d,c,depth.Get()))Check((pixel>>24)==0&&(pixel&0xffffff)!=0,"depth-only clear retains zero stencil");
        c->ClearDepthStencilView(view.Get(),D3D11_CLEAR_STENCIL,0,173);
        for(auto pixel:DepthStorage(d,c,depth.Get()))Check((pixel>>24)==173&&(pixel&0xffffff)!=0,"stencil-only clear retains depth");
        half.BindFlags=0;HR(init.Create(c,half,true,bridge,true),"fully overwritten depth bridge");
        c->CopyResource(bridge.Get(),depth.Get());Equal(c,depth.Get(),bridge.Get());
        HR(init.Create(c,full,true,atlas),"zero depth atlas with unbound descriptor");
        c->CopySubresourceRegion(atlas.Get(),0,eye*7,0,0,bridge.Get(),0,nullptr);
        const auto pixels=DepthStorage(d,c,atlas.Get());
        for(UINT y=0;y<full.Height;++y)for(UINT x=0;x<full.Width;++x){const auto p=pixels[size_t(y)*full.Width+x];
            if(x>=eye*7&&x<eye*7+7)Check((p>>24)==173&&(p&0xffffff)!=0,"selected depth and stencil survive partial copy");
            else Check(p==0,"inactive depth and stencil stay zero");}
        ++cases;
    }
    for(auto format:{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R24G8_TYPELESS}){
        auto desc=Desc(format,14,format==DXGI_FORMAT_R24G8_TYPELESS?D3D11_BIND_DEPTH_STENCIL:D3D11_BIND_RENDER_TARGET);
        std::vector<uint8_t> payload(14*7*4,37);D3D11_SUBRESOURCE_DATA source{payload.data(),14*4,0};
        Ptr<ID3D11Texture2D> original,target;HR(d->CreateTexture2D(&desc,&source,&original),"overwrite seed");
        const auto before=init.Report();HR(init.Create(c,desc,true,target,true),"full overwrite allocation");c->CopyResource(target.Get(),original.Get());
        Equal(c,original.Get(),target.Get());Check(init.Report()["fullyOverwrittenImages"].get<uint64_t>()==before["fullyOverwrittenImages"].get<uint64_t>()+1,"redundant initialization avoided");++cases;
    }
    return cases;
}
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp report");Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug info");ZeroTexture init;unsigned cases=0;
    const DXGI_FORMAT formats[]={DXGI_FORMAT_R32G32B32A32_FLOAT,DXGI_FORMAT_R16G16B16A16_TYPELESS,
        DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R16G16B16A16_UNORM,DXGI_FORMAT_R32G32_FLOAT,
        DXGI_FORMAT_R10G10B10A2_UNORM,DXGI_FORMAT_R10G10B10A2_TYPELESS,DXGI_FORMAT_R11G11B10_FLOAT,
        DXGI_FORMAT_R8G8B8A8_TYPELESS,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
        DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R32_TYPELESS,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R24G8_TYPELESS,
        DXGI_FORMAT_R16_TYPELESS,DXGI_FORMAT_R16_FLOAT,DXGI_FORMAT_R16_UNORM,DXGI_FORMAT_R8G8_UNORM,
        DXGI_FORMAT_R8_TYPELESS,DXGI_FORMAT_R8_UNORM,DXGI_FORMAT_R8_UINT};
    // Leave unrelated pipeline bindings active; initialization must not bind
    // its RTV or change viewports/scissors/targets.
    auto boundDesc=Desc(DXGI_FORMAT_R8G8B8A8_UNORM,14,D3D11_BIND_RENDER_TARGET);Ptr<ID3D11Texture2D> bound;
    HR(d->CreateTexture2D(&boundDesc,nullptr,&bound),"bound target");Ptr<ID3D11RenderTargetView> rtv;
    HR(d->CreateRenderTargetView(bound.Get(),nullptr,&rtv),"bound view");c->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
    D3D11_VIEWPORT viewport{1,2,8,4,0,1};D3D11_RECT scissor{2,1,7,5};c->RSSetViewports(1,&viewport);c->RSSetScissorRects(1,&scissor);
    for(auto format:formats)for(UINT width:{14u,15u}){Exercise(d.Get(),c.Get(),format,width,D3D11_BIND_SHADER_RESOURCE,init);++cases;}
    for(auto format:{DXGI_FORMAT_R24G8_TYPELESS,DXGI_FORMAT_R32_TYPELESS})for(UINT bind:{0u,UINT(D3D11_BIND_DEPTH_STENCIL)}){
        Exercise(d.Get(),c.Get(),format,14,bind,init);++cases;
    }
    for(UINT bind:{UINT(D3D11_BIND_RENDER_TARGET),UINT(D3D11_BIND_UNORDERED_ACCESS),UINT(D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS)}){
        Exercise(d.Get(),c.Get(),DXGI_FORMAT_R16G16B16A16_FLOAT,14,bind,init);++cases;
    }
    const auto depthCases=DepthAndOverwrite(d.Get(),c.Get(),init);
    Ptr<ID3D11RenderTargetView> after;c->OMGetRenderTargets(1,&after,nullptr);UINT count=1;D3D11_VIEWPORT vp{};c->RSGetViewports(&count,&vp);
    count=1;D3D11_RECT rect{};c->RSGetScissorRects(&count,&rect);
    Check(after==rtv&&memcmp(&viewport,&vp,sizeof(vp))==0&&memcmp(&scissor,&rect,sizeof(rect))==0,"pipeline bindings untouched");
    // An active false occlusion predicate would suppress ClearRenderTargetView.
    // The initializer must use its CPU fallback and preserve that predicate.
    D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION_PREDICATE,0};Ptr<ID3D11Predicate> pred;
    HR(d->CreatePredicate(&qd,&pred),"predicate");c->Begin(pred.Get());c->End(pred.Get());BOOL value=TRUE;
    while(c->GetData(pred.Get(),&value,sizeof(value),0)==S_FALSE){}Check(!value,"empty predicate false");
    c->SetPredication(pred.Get(),FALSE);const auto before=init.Report();Ptr<ID3D11Texture2D> predicated;
    HR(init.Create(c.Get(),boundDesc,true,predicated,true),"predicated overwrite CPU fallback");
    Ptr<ID3D11Predicate> still;BOOL stillValue=TRUE;c->GetPredication(&still,&stillValue);
    Check(still==pred&&!stillValue&&init.Report()["cpuImages"].get<uint64_t>()==before["cpuImages"].get<uint64_t>()+1,"predicate preserved with CPU initialization");
    c->SetPredication(nullptr,FALSE);std::vector<uint8_t> zeros(14*7*4);D3D11_SUBRESOURCE_DATA seed{zeros.data(),14*4,0};Ptr<ID3D11Texture2D> reference;
    HR(d->CreateTexture2D(&boundDesc,&seed,&reference),"predicate reference");Equal(c.Get(),reference.Get(),predicated.Get());
    c->SetPredication(pred.Get(),TRUE);auto depthDesc=Desc(DXGI_FORMAT_R24G8_TYPELESS,14,0);Ptr<ID3D11Texture2D> predicatedDepth;
    const auto beforeDepth=init.Report();HR(init.Create(c.Get(),depthDesc,true,predicatedDepth),"predicated depth CPU fallback");
    c->GetPredication(&still,&stillValue);Check(still==pred&&stillValue&&init.Report()["cpuImages"].get<uint64_t>()==beforeDepth["cpuImages"].get<uint64_t>()+1,"depth predicate preserved");
    c->SetPredication(nullptr,FALSE);for(auto pixel:DepthStorage(d.Get(),c.Get(),predicatedDepth.Get()))Check(pixel==0,"predicated depth fallback zero");
    const auto beforeBudget=init.Report();Ptr<ID3D11Texture2D> limited;
    HR(init.Create(c.Get(),depthDesc,true,limited,false,0),"scratch-budget CPU fallback");
    Check(init.Report()["cpuImages"].get<uint64_t>()==beforeBudget["cpuImages"].get<uint64_t>()+1&&
        init.Report()["depthBridgeImages"]==beforeBudget["depthBridgeImages"],"scratch allocation respects budget");
    for(auto pixel:DepthStorage(d.Get(),c.Get(),limited.Get()))Check(pixel==0,"scratch-budget fallback pixels exact");
    const auto counters=init.Report();Check(counters["gpuImages"].get<uint64_t>()>0&&counters["cpuImages"].get<uint64_t>()>0,"both initialization paths covered");
    auto invalid=boundDesc;invalid.MipLevels=2;Ptr<ID3D11Texture2D> invalidImage;
    Check(FAILED(init.Create(c.Get(),invalid,true,invalidImage))&&!invalidImage,"unsupported descriptor rejected");
    init.Reset();Check(init.Report()["gpuImages"]==0&&init.Report()["cpuBytes"]==0,"frame counters reset");
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);
        std::vector<char> bytes(size);auto message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,message,&size);
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<message->pDescription<<'\n';}}
    Check(!warnings,"D3D zero initialization warnings");
    std::ofstream(argv[2])<<JSON({{"passed",true},{"formatCases",cases},{"initialization",counters},
        {"depthAndOverwriteCases",depthCases},{"depthStencilPartialCopies",true},{"redundantInitializationAvoided",true},
        {"scratchBudgetPreserved",true},
        {"exactPixels",true},{"bothEyesAndOddExtents",true},{"depthBindingsPreserved",true},{"predicationPreserved",true},
        {"pipelineStatePreserved",true},{"debugWarnings",warnings},{"performanceMeasured",false}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
