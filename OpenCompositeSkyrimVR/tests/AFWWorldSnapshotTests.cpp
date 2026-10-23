// Offline copy ownership/complete-output test. Does not hook or install Skyrim.
#define main AFWUnusedLateReplayMain
#include "AFWLateColorReplay.cpp"
#undef main
#include "../OpenOVR/Compositor/AFWWorldSnapshot.h"
#include "../OpenOVR/Compositor/AFWUILayer.h"

static Bytes ReadColor(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t){
    D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);const UINT pitch=desc.Width*4;
    desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.BindFlags=desc.MiscFlags=0;
    ComPtr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&desc,nullptr,&staging));c->CopyResource(staging.Get(),t);
    D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));Bytes bytes(size_t(pitch)*desc.Height);
    for(UINT y=0;y<desc.Height;++y)memcpy(bytes.data()+size_t(y)*pitch,static_cast<uint8_t*>(map.pData)+size_t(y)*map.RowPitch,pitch);
    c->Unmap(staging.Get(),0);return bytes;
}
static Bytes Eye(const Bytes& packed,UINT w,UINT h,UINT eye){
    Bytes bytes(size_t(w)*h*4);for(UINT y=0;y<h;++y)memcpy(bytes.data()+size_t(y)*w*4,packed.data()+(size_t(y)*2*w+eye*w)*4,w*4);return bytes;
}
static ComPtr<ID3D11Texture2D> Color(ID3D11Device* d,UINT w,UINT h,const Bytes* pixels=nullptr,UINT extra=0){
    D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|extra;
    D3D11_SUBRESOURCE_DATA init{pixels?pixels->data():nullptr,w*4,0};ComPtr<ID3D11Texture2D> t;
    HR(d->CreateTexture2D(&td,pixels?&init:nullptr,&t));return t;
}
static void Lifecycle(ID3D11Device* d,ID3D11DeviceContext* c){
    constexpr UINT w=17,h=19;Bytes original(w*h*8);
    for(size_t i=0;i<original.size();++i)original[i]=uint8_t(i*31+i/67);
    auto source=Color(d,w*2,h,&original);afw_world::Pool pool;
    std::array<afw_world::Lease,3> retained;
    for(UINT frame=0;frame<3;++frame){
        retained[frame]=pool.Capture(c,frame,source.Get());Check(bool(retained[frame]),"capture failed");
        for(UINT eye=0;eye<2;++eye){Check(retained[frame]->Matches(c,frame,eye,w,h,false),"matching lease rejected");
            Check(ReadColor(d,c,retained[frame]->Color(eye))==Eye(original,w,h,eye),"eye contents changed");}
    }
    Check(!pool.Capture(c,3,source.Get()),"exhausted pool overwrote retained history");
    auto keep=retained[0];retained[0].reset();Check(!pool.Capture(c,3,source.Get()),"extra consumer ignored");keep.reset();
    Bytes changed(original.size(),0x73);c->UpdateSubresource(source.Get(),0,nullptr,changed.data(),w*8,0);
    retained[0]=pool.Capture(c,3,source.Get());Check(bool(retained[0]),"released entry did not recover");
    for(UINT eye=0;eye<2;++eye){
        Check(ReadColor(d,c,retained[0]->Color(eye))==Eye(changed,w,h,eye),"recycled entry stale");
        Check(ReadColor(d,c,retained[1]->Color(eye))==Eye(original,w,h,eye),"source overwrite corrupted history");
        Check(ReadColor(d,c,retained[2]->Color(eye))==Eye(original,w,h,eye),"pool reuse corrupted history");
    }
    Check(!retained[0]->Matches(c,2,0,w,h,false)&&!retained[0]->Matches(c,3,0,w,h,true)&&
        !retained[0]->Matches(c,3,2,w,h,false)&&!retained[0]->Matches(c,3,0,w+1,h,false),"invalid lease accepted");
    auto odd=Color(d,35,19);Check(!pool.Capture(c,4,odd.Get()),"odd packed width accepted");
    ComPtr<ID3D11DeviceContext> deferred;HR(d->CreateDeferredContext(0,&deferred));
    Check(!pool.Capture(deferred.Get(),4,source.Get()),"unordered context accepted");
    pool.Reset(); // A reset/resize must not destroy outstanding consumer data.
    auto resized=Color(d,42,23);auto next=pool.Capture(c,4,resized.Get());Check(bool(next),"resize failed");
    Check(ReadColor(d,c,retained[0]->Color(0))==Eye(changed,w,h,0),"reset destroyed retained data");
    retained={};next.reset();
    // Model an actual failed right-eye submit: a left-eye cache adoption can
    // retain the third generation. Abort must discard that unpublished lease;
    // otherwise the producer cannot acquire a fourth snapshot from this pool.
    pool.Reset();
    auto previous=pool.Capture(c,100,source.Get()),published=pool.Capture(c,101,source.Get());
    auto producer=pool.Capture(c,102,source.Get()),partialLeft=producer;
    Check(previous&&published&&producer,"three generations unavailable");producer.reset();
    Check(!pool.Capture(c,103,source.Get()),"partial submit lease overwritten");
    partialLeft.reset();producer=pool.Capture(c,103,source.Get());Check(bool(producer),"failed pair cleanup did not recover");
    Check(ReadColor(d,c,published->Color(0))==Eye(changed,w,h,0),"abort corrupted published frame");
    previous.reset();published.reset();producer.reset();pool.Reset();
    // Alternate complete and abandoned generations; retain two live snapshots
    // while the producer begins each new frame, just like complete Submit pairs.
    std::array<afw_world::Lease,2> cache;ID3D11Texture2D* identities[3]{};unsigned distinct=0;
    for(UINT frame=0;frame<40;++frame){
        auto snapshot=pool.Capture(c,frame,source.Get());Check(bool(snapshot),"steady-state pool exhausted");
        auto t=snapshot->Color(0);bool seen=false;for(unsigned i=0;i<distinct;++i)seen|=identities[i]==t;
        if(!seen){Check(distinct<3,"unbounded allocation");identities[distinct++]=t;}
        if(frame%5!=4)cache[frame%2]=snapshot; // aborted pair retains old publication
        Check(ReadColor(d,c,snapshot->Color(1))==Eye(changed,w,h,1),"alternating generation changed colors");
    }
    std::cout<<"PASS lifecycle historyIndependent=1 boundedPool=1 resize=1 abortedPairs=1\n";
}
int main(int argc,char** argv)try{
    Check(argc==3||argc==4,"capture-dir hardware|warp [benchmark]");
    const bool benchmark=argc==4&&std::string(argv[3])=="benchmark",warp=std::string(argv[2])=="warp";
    Check(warp||std::string(argv[2])=="hardware","invalid device");Check(argc==3||benchmark,"invalid mode");
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        benchmark?0:D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;if(!benchmark)HR(d.As(&messages));
    Lifecycle(d.Get(),c.Get());uint64_t exact=0;
    for(UINT captureEye=0;captureEye<2;++captureEye){
        Bundle b(argv[1],captureEye);Texture source(d.Get(),b,"vr-output");const UINT w=source.desc.Width/2,h=source.desc.Height;
        auto packed=Color(d.Get(),w*2,h),ui=Color(d.Get(),w*2,h),uiCopy=Color(d.Get(),w*2,h);
        // Full-grid alpha/transmittance and per-eye colors exercise the existing
        // UI composer; real captures provide world color, not captured UI.
        Bytes overlay(size_t(w)*h*8);
        for(size_t i=0;i<overlay.size()/4;++i){overlay[i*4]=uint8_t(i%37);overlay[i*4+1]=uint8_t(i%19);overlay[i*4+2]=uint8_t(i%11);overlay[i*4+3]=uint8_t(i%256);}
        c->UpdateSubresource(ui.Get(),0,nullptr,overlay.data(),w*8,0);
        ComPtr<ID3D11ShaderResourceView> uiView;HR(d->CreateShaderResourceView(uiCopy.Get(),nullptr,&uiView));
        std::array<ComPtr<ID3D11Texture2D>,2> cache,output;
        std::array<ComPtr<ID3D11ShaderResourceView>,2> outputViews;
        for(UINT eye=0;eye<2;++eye){cache[eye]=Color(d.Get(),w,h);output[eye]=Color(d.Get(),w,h,nullptr,D3D11_BIND_UNORDERED_ACCESS);
            HR(d->CreateShaderResourceView(output[eye].Get(),nullptr,&outputViews[eye]));}
        afw_world::Pool pool;std::array<afw_world::Lease,2> cacheLeases;afw_world::Lease producer;
        afw_ui::Composer composer;UINT sequence=0;
        auto capture=[&](bool candidate){
            producer.reset();++sequence;
            if(candidate){producer=pool.Capture(c.Get(),sequence,source.texture.Get());Check(bool(producer),"full-size capture failed");cacheLeases[sequence%2]=producer;}
            else {c->CopyResource(packed.Get(),source.texture.Get());
                for(UINT eye=0;eye<2;++eye){D3D11_BOX box{eye*w,0,0,(eye+1)*w,h,1};c->CopySubresourceRegion(cache[eye].Get(),0,0,0,0,packed.Get(),0,&box);}}
            c->CopyResource(uiCopy.Get(),ui.Get());
        };
        auto compose=[&](bool candidate){capture(candidate);
            for(UINT eye=0;eye<2;++eye)if(!candidate || eye!=captureEye)
                c->CopyResource(output[eye].Get(),candidate?producer->Color(eye):cache[eye].Get());
            ID3D11Texture2D* targets[]{output[0].Get(),output[1].Get()};ID3D11ShaderResourceView* views[]{outputViews[0].Get(),outputViews[1].Get()};
            ID3D11ShaderResourceView* initial[2]{};if(candidate)initial[captureEye]=producer->View(captureEye);
            Check(composer.Apply(c.Get(),uiView.Get(),targets,views,w,h,false,true,initial),"UI composition failed");
        };
        compose(false);std::array<Bytes,2> reference;
        for(UINT eye=0;eye<2;++eye)reference[eye]=ReadColor(d.Get(),c.Get(),output[eye].Get());
        Bytes dirty(size_t(w)*h*4,0x91);c->UpdateSubresource(output[captureEye].Get(),0,nullptr,dirty.data(),w*4,0);
        compose(true);auto retained=producer;
        for(UINT eye=0;eye<2;++eye){
            Check(ReadColor(d.Get(),c.Get(),output[eye].Get())==reference[eye],"complete output changed");
            Check(ReadColor(d.Get(),c.Get(),retained->Color(eye))==Eye(source.initial,w,h,eye),"UI changed snapshot");exact+=uint64_t(w)*h;
        }
        Bytes poison(source.initial.size(),0xBD);c->UpdateSubresource(source.texture.Get(),0,nullptr,poison.data(),w*8,0);
        for(UINT eye=0;eye<2;++eye)Check(ReadColor(d.Get(),c.Get(),retained->Color(eye))==Eye(source.initial,w,h,eye),"producer reuse corrupted captured world");
        source.Restore(c.Get());retained.reset();
        ID3D11Texture2D* targets[]{output[0].Get(),output[1].Get()};ID3D11ShaderResourceView* views[]{outputViews[0].Get(),outputViews[1].Get()};
        ID3D11ShaderResourceView* initial[2]{};initial[captureEye]=producer->View(captureEye);
        // Exercise devices without typed UAV loads and reject source aliases.
        c->CopyResource(output[1-captureEye].Get(),producer->Color(1-captureEye));
        Check(composer.Apply(c.Get(),uiView.Get(),targets,views,w,h,false,false,initial),"scratch fused UI failed");
        for(UINT eye=0;eye<2;++eye)Check(ReadColor(d.Get(),c.Get(),output[eye].Get())==reference[eye],"scratch fused UI changed output");
        initial[captureEye]=views[1-captureEye];
        Check(!composer.Apply(c.Get(),uiView.Get(),targets,views,w,h,false,true,initial),"cross-eye alias accepted");
        initial[captureEye]=views[captureEye];
        Check(!composer.Apply(c.Get(),uiView.Get(),targets,views,w,h,false,true,initial),"same-eye alias accepted");
        std::cout<<"PASS captureEye="<<captureEye<<" bothEyesComplete=1 UIExact=1 worldHistoryExact=1\n";
        if(benchmark){const std::string suffix="_eye"+std::to_string(captureEye);
            BandwidthBenchmark(d.Get(),c.Get(),("snapshot_copies"+suffix).c_str(),capture,true);
            BandwidthBenchmark(d.Get(),c.Get(),("snapshot_fused_ui"+suffix).c_str(),compose,true);}
    }
    c->ClearState();c->Flush();
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;HR(messages->GetMessage(i,nullptr,&n));Bytes bytes(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(messages->GetMessage(i,m,&n));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS snapshot checks="<<checks<<" exactWorldPixels="<<exact<<" offlineOnly=1\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
