#define AFW_DEPTH_SHADER_HELPERS_ONLY
#include "AFWDepthShaderTests.cpp"
#include "../src/AFWSceneEye.h"
#include "../src/AFWFinishedEyePipelineState.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWSubmittedStageTrace.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePresentation.h"
#include <d3d11sdklayers.h>
#include <thread>
#include "AFWUILayerOwnershipTests.cpp"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeTiming.h"
#include "AFWFinishedFrameTimingTests.cpp"
#include "../src/AFWFinishedEyeScene.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWRuntimeProfile.h"

static void Frames(){
    using afw_finished_pipeline::Frame;
    using afw_finished_scene::State;using afw_finished_scene::Classify;
    Check(Classify(true,true,1,false,false,false)==State::Live,"native scene observation requires reduction");
    Check(Classify(false,true,1,false,false,false)==State::Unknown&&Classify(true,false,1,false,false,false)==State::Unknown,"invalid scene treated as a menu");
    Check(Classify(true,true,1,false,false,true)==State::Suspended&&Classify(true,true,1,true,false,false)==State::Suspended&&
        Classify(true,true,1,false,true,false)==State::Suspended&&Classify(true,true,0,false,false,false)==State::Suspended,"expected scene suspension");
    afw_runtime::RenderThreadOwner nativeOwner;
    Check(nativeOwner.ObserveWorld(123,1,0)&&uint32_t(nativeOwner)==123,"native gameplay cannot acquire render owner");
    Check(!nativeOwner.ObserveWorld(456,2,1),"wrong thread acquired native render ownership");
    for(UINT stage=0;stage<3;++stage){
        Frame f;Check(f.Begin(42,1),"transition begin");
        if(stage>=1)Check(f.Depth(42,1),"transition depth");
        if(stage==2)Check(f.World(42,1),"transition world");
        Check(f.Withdraw()&&!f.Active()&&!f.Completed(42,1)&&!f.receipt.failures,"expected menu poisons producer");
        Check(f.Begin(43,0)&&f.Depth(43,0)&&f.World(43,0),"menu cannot reprime");
        f.End(true);Check(f.Completed(43,0),"reprime receipt");
    }
    Frame failed;Check(failed.Begin(44,0),"failed transition begin");failed.Fail();
    Check(!failed.Withdraw(),"menu concealed a real producer failure");
    Frame submitted;Check(submitted.Begin(45,0)&&submitted.Depth(45,0)&&submitted.World(45,0)&&submitted.SealForSubmit(45,0,true),"submitted transition");
    Check(!submitted.Withdraw()&&submitted.Completed(45,0),"menu revoked submitted color");
    std::cout<<"SCENE TRANSITION PASS nativeOwnerWithoutReduction=1 invalidBridgeNotMenu=1 menuWithdrawal=1 reprime=1 realFailurePreserved=1 submittedColorPreserved=1\n";
    for(UINT eye=0;eye<2;++eye){
        Frame frame;Check(frame.Begin(100+eye,eye),"begin");
        Check(!frame.Completed(100+eye,eye),"unfinished frame published");
        Check(!frame.SealForSubmit(100+eye,eye,true),"empty frame sealed");
        Check(frame.Depth(100+eye,eye)&&frame.World(100+eye,eye),"matched depth/world");
        Check(!frame.SealForSubmit(101+eye,eye,true)&&!frame.SealForSubmit(100+eye,eye^1,true),"wrong submit identity sealed");
        Check(frame.SealForSubmit(100+eye,eye,true)&&frame.Active()&&frame.Completed(100+eye,eye),"Submit inside player-view cannot complete");
        Check(!frame.Begin(999,eye),"sealed player lifetime allowed nested begin");
        Check(!frame.Matches(100+eye,eye),"sealed frame allows more selected work");
        Check(frame.SealForSubmit(100+eye,eye,true),"second eye submission rejected");
        frame.End(true);Check(frame.Completed(100+eye,eye),"complete frame missing");
        Check(frame.SealForSubmit(100+eye,eye,true),"Submit after player-view cannot complete");
        Check(!frame.Completed(101+eye,eye)&&!frame.Completed(100+eye,eye^1),"stale/wrong-eye receipt accepted");
        Check(frame.Begin(200+eye,eye),"reset begin");frame.End(true);
        Check(!frame.Completed(200+eye,eye),"menu/cancel frame completed");
        Check(frame.Begin(201+eye,eye)&&frame.Depth(201+eye,eye)&&frame.World(201+eye,eye),"reprime");
        frame.End(true);Check(frame.Completed(201+eye,eye),"reprime complete");
        Check(frame.SealForSubmit(201+eye,eye,true),"post-return submit rejected");
        Check(!frame.SealForSubmit(201+eye,eye,false),"post-return unrestored submit accepted");
    }
    for(UINT failure=0;failure<6;++failure){
        Frame frame;Check(frame.Begin(10,0),"failure begin");
        if(failure==0)Check(!frame.Depth(10,1),"wrong depth eye");
        if(failure==1)Check(!frame.Depth(11,0),"wrong depth sequence");
        if(failure==2){Check(frame.Depth(10,0),"depth");Check(!frame.Depth(10,0),"duplicate depth");}
        if(failure==3)Check(!frame.World(10,0),"world before depth");
        if(failure==4){Check(frame.Depth(10,0)&&frame.World(10,0),"world");Check(!frame.World(10,0),"duplicate world");}
        if(failure==5){Check(frame.Depth(10,0)&&frame.World(10,0),"world");frame.Fail();}
        frame.End(true);Check(!frame.Completed(10,0),"failed pipeline completed");
    }
    Frame frame;Check(frame.Begin(1,0)&&frame.Depth(1,0)&&frame.World(1,0),"restore failure begin");
    frame.End(false);Check(!frame.Completed(1,0),"unrestored frame completed");
    for(UINT failure=0;failure<5;++failure){
        Frame sealed;Check(sealed.Begin(20,1)&&sealed.Depth(20,1),"sealed failure begin");
        Check(!sealed.SealForSubmit(20,1,true),"pre-world submit accepted");
        Check(sealed.World(20,1),"sealed world");
        if(failure==0)Check(!sealed.SealForSubmit(20,1,false),"unrestored stage sealed");
        else{
            Check(sealed.SealForSubmit(20,1,true),"seal before failure");
            if(failure==1)Check(!sealed.Depth(20,1),"depth after submit accepted");
            if(failure==2)Check(!sealed.World(20,1),"world after submit accepted");
            if(failure==3)sealed.Fail();
            if(failure==4)sealed.End(false);
        }
        Check(!sealed.Completed(20,1),"failed seal remains complete");
        if(failure!=4)sealed.End(true);
        Check(!sealed.Completed(20,1),"failed seal revived at parent return");
        Check(sealed.Begin(21,0)&&sealed.Depth(21,0)&&sealed.World(21,0),"failed frame cannot reprime");
        sealed.End(true);Check(sealed.SealForSubmit(21,0,true),"reprime post-return submit");
    }
}

static void RegisteredTargets(ID3D11Device* device){
    Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);
    D3D11_TEXTURE2D_DESC d{};d.Width=64;d.Height=48;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R24G8_TYPELESS;d.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> depth,shadow;Check(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&depth))&&SUCCEEDED(device->CreateTexture2D(&d,nullptr,&shadow)),"targets");
    D3D11_DEPTH_STENCIL_VIEW_DESC v{};v.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;v.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;
    Ptr<ID3D11DepthStencilView> dsv;Check(SUCCEEDED(device->CreateDepthStencilView(depth.Get(),&v,&dsv)),"DSV");
    D3D11_DEPTH_STENCIL_DESC sd{};sd.DepthEnable=TRUE;sd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;sd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
    Ptr<ID3D11DepthStencilState> state;Check(SUCCEEDED(device->CreateDepthStencilState(&sd,&state)),"state");c->OMSetDepthStencilState(state.Get(),0);
    D3D11_VIEWPORT vp{0,0,64,48,0,1};c->RSSetViewports(1,&vp);c->OMSetRenderTargets(0,nullptr,dsv.Get());
    Check(afw_engine::RegisteredDepthEyeTarget(c.Get(),depth.Get()),"rectangular target");
    Check(!afw_engine::DepthEyeTarget(c.Get()),"legacy target shape guard changed");
    Check(!afw_engine::RegisteredDepthEyeTarget(c.Get(),shadow.Get()),"shared shadow identity");
    vp.Width=32;c->RSSetViewports(1,&vp);Check(!afw_engine::RegisteredDepthEyeTarget(c.Get(),depth.Get()),"half viewport");vp.Width=64;c->RSSetViewports(1,&vp);
    d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.BindFlags=D3D11_BIND_RENDER_TARGET;d.Width=32;Ptr<ID3D11Texture2D> color;Ptr<ID3D11RenderTargetView> rtv;
    Check(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&color))&&SUCCEEDED(device->CreateRenderTargetView(color.Get(),nullptr,&rtv)),"color");
    // Don't bind mismatched dimensions: that itself causes a debug-layer warning.
    // A same-size registered depth cannot match an auxiliary smaller grid.
    Check(!afw_engine::RegisteredDepthEyeTarget(c.Get(),color.Get()),"auxiliary grid");
    c->OMSetDepthStencilState(nullptr,0);Check(!afw_engine::RegisteredDepthEyeTarget(c.Get(),depth.Get()),"default LESS");
    c->ClearState();
}

static void SubmittedColors(ID3D11Device* device,const std::filesystem::path& root){
    Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);
    for(UINT format=0;format<2;++format){
        const auto path=root/(format?"srgb":"linear");
        Check(!std::filesystem::exists(path/"complete.json"),"preserve existing color proof");
        afw_submitted_color::Probe probe(path);
        D3D11_TEXTURE2D_DESC d{};d.Width=16;d.Height=6;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=format?DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:DXGI_FORMAT_R8G8B8A8_UNORM;d.Usage=D3D11_USAGE_DEFAULT;
        std::vector<uint32_t> original(d.Width*d.Height);
        for(UINT y=0;y<d.Height;++y)for(UINT x=0;x<d.Width;++x)original[y*d.Width+x]=x<8?0xff112233u+y:0xffffffffu;
        D3D11_SUBRESOURCE_DATA initial{original.data(),d.Width*4,0};Ptr<ID3D11Texture2D> texture;
        Check(SUCCEEDED(device->CreateTexture2D(&d,&initial,&texture)),"color source");
        for(UINT i=0;i<4;++i){const UINT eye=i&1u,sequence=60+i/2;
            const D3D11_BOX box{eye*8,0,0,(eye+1)*8,6,1};
            Check(probe.Add(device,c.Get(),texture.Get(),box,sequence,eye,sequence&1u),"color pair capture");
            probe.Poll(c.Get());
        }
        Check(probe.Full(),"unbounded color capture");c->Flush(); // Test only: production Poll never flushes.
        for(UINT i=0;i<10000&&!probe.Complete()&&!probe.Stopped();++i){probe.Poll(c.Get());std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        Check(probe.Complete(),probe.Error().c_str());
        Check(probe.WhiteEyes()==2&&probe.WhiteSources()==2&&probe.WhitePartners()==2,"white source/partner provenance");
        for(UINT i=0;i<4;++i){
            std::ifstream in(path/("color-"+std::to_string(i)+".afw"),std::ios::binary);std::array<char,36> header{};in.read(header.data(),header.size());
            Check(std::string(header.data(),7)=="AFWTEX1","color file header");
            std::vector<uint32_t> bytes(8*6);in.read(reinterpret_cast<char*>(bytes.data()),bytes.size()*4);Check(in.good(),"color file bytes");
            for(UINT y=0;y<6;++y)for(UINT x=0;x<8;++x)Check(bytes[y*8+x]==original[y*16+(i&1u)*8+x],"source/partner color crop exact");
        }
        d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;Ptr<ID3D11Texture2D> verify;
        Check(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&verify)),"source verification staging");c->CopyResource(verify.Get(),texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};Check(SUCCEEDED(c->Map(verify.Get(),0,D3D11_MAP_READ,0,&mapped)),"source verification map");
        for(UINT y=0;y<6;++y)Check(!memcmp(static_cast<char*>(mapped.pData)+y*mapped.RowPitch,original.data()+y*16,16*4),"color probe changed source");
        c->Unmap(verify.Get(),0);
        afw_submitted_color::Probe invalid(root/(format?"invalid-srgb":"invalid-linear"));const D3D11_BOX box{0,0,0,8,6,1};
        Check(invalid.Add(device,c.Get(),texture.Get(),box,80,0,0),"invalid frame start");
        Check(!invalid.Add(device,c.Get(),texture.Get(),box,81,1,1)&&invalid.Stopped(),"cross-frame color pair accepted");
    }
}

static void StageWindows(){
    using afw_submitted_color::Window;
    Window window;Check(!window.Wants(40)&&!window.Expired(40),"unarmed trace");
    Check(window.Arm(40)&&!window.Arm(40),"trace double arm");
    Check(!window.Wants(40)&&window.Wants(41)&&window.Wants(42)&&!window.Wants(43),"matching upcoming pair window");
    Check(!window.Expired(40)&&!window.Expired(42)&&window.Expired(43),"trace expiry");
    Window wrap;Check(wrap.Arm(0xffffffffu)&&wrap.First()==0&&wrap.Wants(0)&&wrap.Wants(1)&&!wrap.Wants(0xffffffffu)&&wrap.Expired(2),"trace sequence wrap");
}
static void SubmittedStages(ID3D11Device* device,const std::filesystem::path& root){
    using namespace afw_submitted_color;
    Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);
    for(UINT format=0;format<2;++format){
        const auto path=root/(format?"stages-srgb":"stages-linear");
        Check(!std::filesystem::exists(path),"preserve existing stage proof");
        StageTrace trace(path);Check(trace.Arm(59),"arm stage trace");
        D3D11_TEXTURE2D_DESC d{};d.Width=16;d.Height=6;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=format?DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:DXGI_FORMAT_R8G8B8A8_UNORM;d.Usage=D3D11_USAGE_DEFAULT;
        std::array<Ptr<ID3D11Texture2D>,3> textures;std::array<std::vector<uint32_t>,3> originals;
        for(UINT stage=0;stage<3;++stage){
            originals[stage].resize(16*6);
            for(UINT y=0;y<6;++y)for(UINT x=0;x<16;++x)originals[stage][y*16+x]=0xff112233u+stage*0x00110000u+y*256+x;
            if(stage==1)for(UINT y=0;y<6;++y)for(UINT x=8;x<16;++x)originals[stage][y*16+x]=0xffffffffu;
            D3D11_SUBRESOURCE_DATA initial{originals[stage].data(),16*4,0};
            Check(SUCCEEDED(device->CreateTexture2D(&d,&initial,&textures[stage])),"stage source");
        }
        const auto declaredFormat=d.Format;
        auto xd=d;xd.Width=8;xd.Format=DXGI_FORMAT_R8G8B8A8_TYPELESS;xd.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        Ptr<ID3D11Texture2D> xr;Check(SUCCEEDED(device->CreateTexture2D(&xd,nullptr,&xr)),"typeless XR destination");
        Probe missingDeclaration(root/(format?"unknown-typeless-srgb":"unknown-typeless-linear"));
        const D3D11_BOX localBox{0,0,0,8,6,1};
        Check(!missingDeclaration.Add(device,c.Get(),xr.Get(),localBox,60,0,0)&&missingDeclaration.Stopped(),"typeless storage guessed without declaration");
        Probe wrongDeclaration(root/(format?"wrong-typed-srgb":"wrong-typed-linear"));
        Check(!wrongDeclaration.Add(device,c.Get(),textures[0].Get(),localBox,60,0,0,format?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)&&wrongDeclaration.Stopped(),"wrong typed declaration accepted");
        afw_finished_pipeline::ReceiptV1 receipt;receipt.sequence=60;receipt.eye=0;receipt.complete=receipt.restored=1;
        receipt.depthCalls=receipt.worldCalls=1;receipt.worldConfirmed=receipt.depthConfirmed=1;
        const D3D11_BOX first{0,0,0,8,6,1};
        for(UINT bad=0;bad<8;++bad){auto invalid=receipt;
            if(bad==0)invalid.byteSize=0;if(bad==1)invalid.version=2;if(bad==2)invalid.restored=0;
            if(bad==3)invalid.complete=0;if(bad==4)invalid.failures=1;if(bad==5)invalid.depthCalls=0;
            if(bad==6)invalid.eye=1;if(bad==7)invalid.worldConfirmed=0;
            Check(!trace.Add(Stage::BeforeUI,device,c.Get(),textures[0].Get(),first,invalid,0),"invalid receipt entered trace");
        }
        Check(!trace.Add(Stage::Count,device,c.Get(),textures[0].Get(),first,receipt,0),"unknown stage entered trace");
        auto late=receipt;late.sequence=61;late.eye=1;
        Check(!trace.Add(Stage::BeforeUI,device,c.Get(),textures[0].Get(),first,late,0),"late first pair accepted");
        for(UINT i=0;i<4;++i){const UINT eye=i&1u;receipt.sequence=60+i/2;receipt.eye=receipt.sequence&1u;
            const D3D11_BOX box{eye*8,0,0,(eye+1)*8,6,1};
            // The real runtime destination has local coordinates, unlike the
            // packed pre-UI/game sources. Preserve matching content and labels.
            c->CopySubresourceRegion(xr.Get(),0,0,0,0,textures[2].Get(),0,&box);
            Check(trace.Add(Stage::XR,device,c.Get(),xr.Get(),first,receipt,eye,declaredFormat),"XR stage capture");
            Check(trace.Add(Stage::BeforeUI,device,c.Get(),textures[0].Get(),box,receipt,eye),"before UI stage capture");
            Check(trace.Add(Stage::GameFinal,device,c.Get(),textures[1].Get(),box,receipt,eye),"final stage capture");
        }
        Check(!trace.Missed(62),"full trace expired while writer pending");c->Flush(); // Standalone test only.
        for(UINT i=0;i<10000&&!trace.Complete()&&!trace.Stopped();++i){trace.Poll(c.Get());std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        Check(trace.Complete(),"stage trace did not finish");
        for(UINT stage=0;stage<3;++stage){const auto& probe=trace.Get(Stage(stage));
            Check(probe.WhiteEyes()==(stage==1?2u:0u),"white classification mixed across stages");
            for(UINT i=0;i<4;++i){std::ifstream in(probe.Root()/("color-"+std::to_string(i)+".afw"),std::ios::binary);
                std::array<uint32_t,9> header{};in.read(reinterpret_cast<char*>(header.data()),36);
                Check(header[4]==8&&header[5]==6&&header[6]==UINT(d.Format),"stage crop/format metadata");
                std::vector<uint32_t> bytes(8*6);in.read(reinterpret_cast<char*>(bytes.data()),bytes.size()*4);Check(in.good(),"stage color file bytes");
                for(UINT y=0;y<6;++y)for(UINT x=0;x<8;++x)Check(bytes[y*8+x]==originals[stage][y*16+(i&1u)*8+x],"stage color mixed/crop incorrect");
                std::ifstream meta(probe.Root()/("color-"+std::to_string(i)+".json"));std::string json((std::istreambuf_iterator<char>(meta)),{});
                const char* label=stage==0?"before-ui":stage==1?"game-final":"xr-copy";
                Check(json.find(std::string("\"stage\":\"")+label+"\"")!=std::string::npos,"stage label missing");
                Check(json.find(std::string("\"sequence\":")+std::to_string(60+i/2))!=std::string::npos,"stage sequence missing");
                if(stage==2)Check(json.find("\"resourceFormat\":27")!=std::string::npos,"typeless resource provenance missing");
            }
            d.Width=16;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;Ptr<ID3D11Texture2D> verify;
            Check(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&verify)),"stage verification staging");c->CopyResource(verify.Get(),textures[stage].Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};Check(SUCCEEDED(c->Map(verify.Get(),0,D3D11_MAP_READ,0,&mapped)),"stage verification map");
            for(UINT y=0;y<6;++y)Check(!memcmp(static_cast<char*>(mapped.pData)+y*mapped.RowPitch,originals[stage].data()+y*16,16*4),"stage probe changed source");
            c->Unmap(verify.Get(),0);
        }
        // One rejected endpoint still preserves the other complete batches.
        StageTrace partial(root/(format?"partial-srgb":"partial-linear"));Check(partial.Arm(59),"arm partial trace");
        receipt.sequence=60;receipt.eye=0;
        Check(!partial.Add(Stage::XR,device,c.Get(),xr.Get(),first,receipt,0)&&partial.Stopped(),"unknown XR format not rejected");
        Check(!partial.FailureReady(60),"failed endpoint cancelled before other stages");
        for(UINT i=0;i<4;++i){const UINT eye=i&1u;receipt.sequence=60+i/2;receipt.eye=receipt.sequence&1u;
            const D3D11_BOX box{eye*8,0,0,(eye+1)*8,6,1};
            Check(partial.Add(Stage::BeforeUI,device,c.Get(),textures[0].Get(),box,receipt,eye),"partial before UI capture");
            Check(partial.Add(Stage::GameFinal,device,c.Get(),textures[1].Get(),box,receipt,eye),"partial final capture");
        }
        Check(!partial.FailureReady(62),"pending staged colors discarded");c->Flush(); // Standalone test only.
        for(UINT i=0;i<10000&&!partial.FailureReady(62);++i){partial.Poll(c.Get());std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        Check(partial.FailureReady(62)&&!partial.Complete()&&partial.Get(Stage::BeforeUI).Complete()&&partial.Get(Stage::GameFinal).Complete(),"partial diagnostic lost colors");
        StageTrace missed(root/(format?"missed-srgb":"missed-linear"));Check(missed.Arm(59)&&missed.Missed(62),"missed stage not detected");
    }
}

static void PresentedColors(ID3D11Device* device){
    using namespace afw_finished_present;
    Ptr<ID3D11DeviceContext> context;device->GetImmediateContext(&context);
    const Crop crop{7,9,17,11,40,32};
    std::vector<unsigned char> pixels(crop.width*crop.height*4),canvas(crop.canvasWidth*crop.canvasHeight*4,41);
    for(UINT i=0;i<pixels.size();++i)pixels[i]=static_cast<unsigned char>(i*37+13);
    auto texture=[&](UINT width,UINT height,DXGI_FORMAT format,const std::vector<unsigned char>& data){
        D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=format;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;D3D11_SUBRESOURCE_DATA input{data.data(),width*4,0};Ptr<ID3D11Texture2D> t;
        Check(SUCCEEDED(device->CreateTexture2D(&d,&input,&t)),"presentation texture");return t;
    };
    auto read=[&](ID3D11Texture2D* texture){
        D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.BindFlags=0;
        d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;Ptr<ID3D11Texture2D> staging;
        Check(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&staging)),"presentation staging");context->CopyResource(staging.Get(),texture);
        D3D11_MAPPED_SUBRESOURCE mapped{};Check(SUCCEEDED(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped)),"presentation readback");
        std::vector<unsigned char> result(d.Width*d.Height*4);for(UINT y=0;y<d.Height;++y)
            memcpy(result.data()+y*d.Width*4,static_cast<unsigned char*>(mapped.pData)+y*mapped.RowPitch,d.Width*4);
        context->Unmap(staging.Get(),0);return result;
    };
    auto source=texture(crop.width,crop.height,DXGI_FORMAT_R8G8B8A8_UNORM,pixels);
    for(UINT sourceEye=0;sourceEye<2;++sourceEye)for(auto declaration:{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB})
        for(auto storage:{DXGI_FORMAT_R8G8B8A8_TYPELESS,declaration}){
            Pair pair;const UINT seq=100+sourceEye;
            Check(!pair.Begin(context.Get(),seq,1,sourceEye^1u),"wrong physical source accepted");
            Check(pair.Begin(context.Get(),seq,1,sourceEye),"presentation begin");
            auto target=texture(crop.canvasWidth,crop.canvasHeight,storage,canvas);
            Check(!pair.Current(context.Get(),seq,1)&&!pair.Submitted(context.Get(),seq,1,0),"unfinished partner published");
            auto invalid=crop;invalid.x=30;
            Check(!pair.Publish(source.Get(),invalid),"invalid target crop published");
            Check(pair.Publish(source.Get(),crop)&&!pair.Publish(source.Get(),crop),"completed partner publication");
            Check(!pair.Current(context.Get(),seq+1,1)&&!pair.Current(context.Get(),seq,2),"stale partner accepted");
            Check(!pair.Submitted(context.Get(),seq,1,1),"out-of-order eye accepted");
            Check(!pair.CopyPartner(context.Get(),seq,1,sourceEye^1u,target.Get(),DXGI_FORMAT_UNKNOWN),"undeclared XR storage accepted");
            if(sourceEye==1)Check(pair.CopyPartner(context.Get(),seq,1,0,target.Get(),declaration),"first-submit partner unavailable when real eye is second");
            Check(pair.Submitted(context.Get(),seq,1,0)&&!pair.Submitted(context.Get(),seq,1,0),"first eye submission order");
            if(sourceEye==0)Check(pair.CopyPartner(context.Get(),seq,1,1,target.Get(),declaration),"second-submit partner unavailable when real eye is first");
            Check(pair.Submitted(context.Get(),seq,1,1)&&pair.Complete(),"complete presented eye pair");
            Check(!pair.CopyPartner(context.Get(),seq,1,sourceEye^1u,target.Get(),declaration),"released eye can be written again");
            auto expected=canvas;for(UINT y=0;y<crop.height;++y)memcpy(expected.data()+((crop.y+y)*crop.canvasWidth+crop.x)*4,pixels.data()+y*crop.width*4,crop.width*4);
            Check(read(target.Get())==expected,"cropped encoded XR color differs or guard pixels changed");
            Check(read(source.Get())==pixels,"presentation changed completed source");
            pair.Reset();Check(!pair.Current(context.Get(),seq,1),"menu/reset retained published partner");
            Check(pair.Begin(context.Get(),seq+2,2,sourceEye)&&pair.Publish(source.Get(),crop),"presentation reprime");
        }
}

int main(int argc,char** argv)try{
    Check(argc==5,"usage: installedShaders V54ArtifactRoot hardware|warp colorProofRoot");Frames();StageWindows();
    Includes native,patched;native.installed=patched.installed=argv[1];native.overlay=std::filesystem::path(argv[2])/"native";patched.overlay=argv[1];
    Ptr<ID3D11Device> device;Check(SUCCEEDED(D3D11CreateDevice(nullptr,std::string(argv[3])=="hardware"?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,nullptr)),"device");
    DepthPixels(device.Get(),native,patched,nullptr,true);RegisteredTargets(device.Get());SubmittedColors(device.Get(),argv[4]);SubmittedStages(device.Get(),argv[4]);
    PresentedColors(device.Get());UILayerOwnership(device.Get());FinishedFrameTiming(device.Get());
    if(std::string(argv[3])=="hardware")UILayerCopyBudget(device.Get());
    Ptr<ID3D11InfoQueue> messages;Check(SUCCEEDED(device.As(&messages)),"info queue");
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());messages->GetMessage(i,m,&size);Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PIPELINE PASS frameIdentity=1 resetReprime=1 samePhysicalEye=1 registeredRectangularDepth=1 actualNativeShaders=1 UtilityAndInstancedTree=1 sourceDepthAndMRTExact=1 engineLeaseRestored=1 noD3DWarnings=1 submitInsidePlayer=1 submitAfterReturn=1 duplicateWorkRejected=1 failedSealRejected=1 submittedColorsExact=1 submittedSourceUnchanged=1 colorPairsBounded=1 matchedColorStages=3 stageSourcesUnchanged=1 packedAndXRCropsExact=1 stageWindowWrapVerified=1 runtimeTypelessFormat=1 declaredSRGBBytesExact=1 failedEndpointPreservesOtherStages=1 completedPartnerBeforeBothSubmits=1 bothSourceEyeOrders=1 encodedXRCropExact=1 guardPixelsUnchanged=1 noPartnerPostProcessing=1 presentationResetReprime=1\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
