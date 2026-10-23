#define NOMINMAX
#include <windows.h>
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include <thread>
#include "../src/AFWMaterialOracle.h"
#include "../src/AFWComputeReadObserver.h"
using Microsoft::WRL::ComPtr;
unsigned checks=0;
afw_probe::MaterialOracle* activeProbe=nullptr;
ID3D11Texture2D* activeCoverage=nullptr;uint32_t activeCoverageSequence=0;
void Check(bool b,const char* why){++checks;if(!b)throw std::runtime_error(why);}
void HR(HRESULT hr){if(FAILED(hr))throw std::runtime_error("D3D failed: "+std::to_string(uint32_t(hr)));}
std::vector<uint8_t> ReadFile(const std::filesystem::path& p) {
    std::ifstream f(p,std::ios::binary); Check(bool(f),"missing output");
    return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
}
#include "AFWFinalColorTests.h"
int main(int argc,char** argv) try {
    for(int i=1;i<argc;++i)if(std::string(argv[i])=="--final-color")return RunFinalColorTests(argc,argv);
    bool hw=false,debug=false,candidate=false,stages=false,twoSSS=false,lighting=false,wideStages=false,wideFixture=false,coverage=false;
    for(int i=1;i<argc;++i){hw|=std::string(argv[i])=="--hardware";debug|=std::string(argv[i])=="--debug";candidate|=std::string(argv[i])=="--candidate";stages|=std::string(argv[i])=="--stages";twoSSS|=std::string(argv[i])=="--two-sss";}
    for(int i=1;i<argc;++i)lighting|=std::string(argv[i])=="--lighting";
    for(int i=1;i<argc;++i)wideStages|=std::string(argv[i])=="--wide-stages";
    for(int i=1;i<argc;++i)wideFixture|=std::string(argv[i])=="--wide-crop-fixture";
    for(int i=1;i<argc;++i)coverage|=std::string(argv[i])=="--coverage";
    wideStages|=wideFixture||coverage;
    stages|=wideStages;
    Check(!(lighting&&stages),"lighting and stages are different capture contracts");
    candidate|=stages||lighting;
    ComPtr<ID3D11Device> d; ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,hw?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        debug?D3D11_CREATE_DEVICE_DEBUG:0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;if(debug)HR(d.As(&messages));
    const auto root=std::filesystem::temp_directory_path()/("afw-material-test-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    afw_probe::MaterialOracle capture;if(coverage)capture.ArmCoverageCandidate(root);else if(wideStages)capture.ArmStageCandidate(root);else if(lighting)capture.ArmLightingCandidate(root);else if(candidate)capture.ArmCandidate(root,stages);else capture.Arm(root);
    const unsigned first=candidate?36:20,second=candidate?44:30;
    afw_material::ControlV1 ctl; ctl.sequence=1; ctl.eligible=1;
    afw_material::OverrideBudget budget;
    Check(!budget.Accept(ctl,S_FALSE),"false reply override");
    Check(budget.Accept(ctl,S_OK),"first override");
    Check(!budget.Accept(ctl,S_OK),"same sequence override");
    ++ctl.sequence;Check(budget.Accept(ctl,S_OK),"second override");
    ++ctl.sequence;Check(!budget.Accept(ctl,S_OK),"unbounded native frames");
    ctl.sequence=1;
    const auto start=std::chrono::steady_clock::now();
    Check(capture.Control(ctl,start)==S_FALSE,"warmup missing");
    ctl.sequence=2;Check(capture.Control(ctl,start+std::chrono::seconds(first-1))==S_FALSE,"early native frame");
    ctl.sequence=3;Check(capture.Control(ctl,start+std::chrono::seconds(first))==S_OK,"native frame not selected");
    Check(capture.Control(ctl,start+std::chrono::seconds(first))==S_FALSE,"native lease persists");
    const UINT W=wideFixture?4096:128,H=wideFixture?768:64;
    const auto outputCrop=wideStages?afw_probe::MaterialOracle::StageCrop(W/2,H,0):afw_probe::MaterialOracle::Crop(W/2,H,0);
    const UINT outputW=outputCrop.right-outputCrop.left,outputH=outputCrop.bottom-outputCrop.top;
    std::array<ComPtr<ID3D11Texture2D>,8> textures;
    std::array<ComPtr<ID3D11RenderTargetView>,8> rt;
    std::array<ComPtr<ID3D11ShaderResourceView>,8> sr;
    std::array<std::vector<uint8_t>,8> initial;
    D3D11_TEXTURE2D_DESC desc{};desc.Width=W;desc.Height=H;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET|D3D11_BIND_UNORDERED_ACCESS;
    for(unsigned i=0;i<8;++i){
        initial[i].resize(W*H*4);
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x)for(unsigned k=0;k<4;++k)
            initial[i][(y*W+x)*4+k]=uint8_t(x+y*3+i*19+k*7);
        D3D11_SUBRESOURCE_DATA data{initial[i].data(),W*4,0};HR(d->CreateTexture2D(&desc,&data,&textures[i]));
        HR(d->CreateRenderTargetView(textures[i].Get(),nullptr,&rt[i]));HR(d->CreateShaderResourceView(textures[i].Get(),nullptr,&sr[i]));
    }
    ComPtr<ID3D11Texture2D> stageTexture;ComPtr<ID3D11UnorderedAccessView> stageUAV,mainUAV;
    HR(d->CreateTexture2D(&desc,nullptr,&stageTexture));HR(d->CreateUnorderedAccessView(stageTexture.Get(),nullptr,&stageUAV));
    HR(d->CreateUnorderedAccessView(textures[0].Get(),nullptr,&mainUAV));
    desc.Format=DXGI_FORMAT_R24G8_TYPELESS;desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> depth;HR(d->CreateTexture2D(&desc,nullptr,&depth));
    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11DepthStencilView> ds;HR(d->CreateDepthStencilView(depth.Get(),&dv,&ds));c->ClearDepthStencilView(ds.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,.75f,23);
    desc.Format=DXGI_FORMAT_R16_UNORM;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint16_t> depth16(W*H,40000);D3D11_SUBRESOURCE_DATA dd{depth16.data(),W*2,0};
    ComPtr<ID3D11Texture2D> derived;ComPtr<ID3D11ShaderResourceView> derivedSR;
    HR(d->CreateTexture2D(&desc,&dd,&derived));HR(d->CreateShaderResourceView(derived.Get(),nullptr,&derivedSR));
    desc.Format=DXGI_FORMAT_R32_FLOAT;
    std::vector<float> submitDepth(W*H,.75f);D3D11_SUBRESOURCE_DATA fd{submitDepth.data(),W*4,0};
    ComPtr<ID3D11Texture2D> finalDepth;HR(d->CreateTexture2D(&desc,&fd,&finalDepth));
    ComPtr<ID3D11Texture2D> coverageTexture;std::vector<uint8_t> coverageBytes(W*H);
    if(coverage){for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x)coverageBytes[y*W+x]=((x+3*y)%7<3)?255:0;
        auto cd=desc;cd.Format=DXGI_FORMAT_R8_UINT;D3D11_SUBRESOURCE_DATA data{coverageBytes.data(),W,0};
        HR(d->CreateTexture2D(&cd,&data,&coverageTexture));}
    std::vector<uint32_t> constants(87*4);for(unsigned i=0;i<constants.size();++i)constants[i]=i*17;
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(constants.size()*4);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA cd{constants.data(),0,0};ComPtr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&cd,&cb));
    const char* source="RWTexture2D<float4> Output:register(u0);[numthreads(8,8,1)]void main(uint3 t:SV_DispatchThreadID){Output[t.xy]=1;}";
    ComPtr<ID3DBlob> code,error;HR(D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&code,&error));
    ComPtr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));
    const char* label="Shader::Data\\Shaders\\SubsurfaceScattering\\SeparableSSSCS.hlsl::cs_5_0::main";
    const GUID debugName{0x429b8c22,0x9188,0x4b0c,{0x87,0x42,0xac,0xb0,0xbf,0x85,0xc2,0x00}};
    HR(shader->SetPrivateData(debugName,UINT(strlen(label)),label));
    ComPtr<ID3D11ComputeShader> composite;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&composite));
    ComPtr<ID3D11PixelShader> lightingPS;ComPtr<ID3D11Texture2D> shadow;
    ComPtr<ID3D11ShaderResourceView> shadowSR;ComPtr<ID3D11SamplerState> shadowSampler;
    const char* pixelSource="Texture2D<float4>T:register(t14);float4 main(float4 p:SV_Position):SV_Target{return T.Load(int3(p.xy,0));}";
    HR(D3DCompile(pixelSource,strlen(pixelSource),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&code,&error));
    HR(d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&lightingPS));
    HR(lightingPS->SetPrivateData(debugName,15,"testLightingPS"));
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA shadowData{initial[0].data(),W*4,0};HR(d->CreateTexture2D(&desc,&shadowData,&shadow));
    HR(d->CreateShaderResourceView(shadow.Get(),nullptr,&shadowSR));
    D3D11_SAMPLER_DESC samplerDesc{};samplerDesc.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
    samplerDesc.AddressU=samplerDesc.AddressV=samplerDesc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;samplerDesc.MaxLOD=D3D11_FLOAT32_MAX;
    HR(d->CreateSamplerState(&samplerDesc,&shadowSampler));
    const char* compositeLabel="Shader::Data\\Shaders\\DeferredCompositeCS.hlsl::cs_5_0::main";
    HR(composite->SetPrivateData(debugName,UINT(strlen(compositeLabel)),compositeLabel));
    if(stages)Check(afw_probe::ComputeReadObserver::Attach(c.Get(),[](ID3D11DeviceContext* ctx,const afw_probe::ObservedDispatch& dispatch){
        if(activeProbe){activeProbe->BeforeDispatch(ctx,dispatch.x,dispatch.y,dispatch.z);
            if(activeCoverage)activeProbe->CaptureCoverage(ctx,activeCoverageSequence,activeCoverage,6);}
    },[](ID3D11DeviceContext* ctx,const afw_probe::ObservedDispatch&){if(activeProbe)activeProbe->AfterDispatch(ctx);}),"real compute hook unavailable");
    const auto identity=reinterpret_cast<uintptr_t>(depth.Get());
    const auto gather=[&](afw_probe::MaterialOracle& probe,uint32_t sequence){
        probe.Tick(c.Get(),sequence,identity);
        ID3D11RenderTargetView* raw[8];for(unsigned i=0;i<8;++i)raw[i]=rt[i].Get();
        c->OMSetRenderTargets(8,raw,ds.Get());probe.BeforeDraw(c.Get());
        if(lighting && &probe==&capture) {
            c->PSSetShader(lightingPS.Get(),nullptr,0);auto* read=shadowSR.Get();c->PSSetShaderResources(14,1,&read);
            auto* sampler=shadowSampler.Get();c->PSSetSamplers(14,1,&sampler);auto* boundCB=cb.Get();c->PSSetConstantBuffers(12,1,&boundCB);
            probe.BeforePlayerMaterial(c.Get(),300,2,5,-2,0);
            // No capture-side rebind or raster change; exact original input
            // bytes must precede a later game-side update of the same resource.
            ComPtr<ID3D11ShaderResourceView> after;c->PSGetShaderResources(14,1,&after);Check(after==shadowSR,"capture changed PS t14");
            ComPtr<ID3D11PixelShader> afterPS;c->PSGetShader(&afterPS,nullptr,nullptr);Check(afterPS==lightingPS,"capture changed PS");
            auto later=initial[1];c->UpdateSubresource(shadow.Get(),0,nullptr,later.data(),W*4,0);
            probe.BeforePlayerMaterial(c.Get(),600,2,10,0,0);
        }
        c->OMSetRenderTargets(0,nullptr,nullptr);
        ID3D11ShaderResourceView* inputs[]{sr[0].Get(),derivedSR.Get(),sr[6].Get(),sr[3].Get(),sr[2].Get()};
        c->CSSetShaderResources(0,5,inputs);c->CSSetShader(shader.Get(),nullptr,0);auto b=cb.Get();c->CSSetConstantBuffers(12,1,&b);
        if(stages && &probe==&capture){
            activeProbe=&probe;activeCoverage=coverageTexture.Get();activeCoverageSequence=sequence;
            auto* uav=stageUAV.Get();c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
            c->Dispatch(W/8,H/8,1);
            if(twoSSS)c->Dispatch(W/8,H/8,1);
            uav=nullptr;c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);activeProbe=nullptr;
        }else probe.BeforeDispatch(c.Get());
        ComPtr<ID3D11ComputeShader> after;c->CSGetShader(&after,nullptr,nullptr);Check(after==shader,"compute shader changed");
        ID3D11ShaderResourceView* read[5]{};c->CSGetShaderResources(0,5,read);
        for(unsigned i=0;i<5;++i){Check(read[i]==inputs[i],"source bindings changed");if(read[i])read[i]->Release();}
        c->CSSetShaderResources(0,5,std::array<ID3D11ShaderResourceView*,5>{}.data());
        if(stages && &probe==&capture){
            activeProbe=&probe;auto* uav=mainUAV.Get();c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);c->CSSetShader(composite.Get(),nullptr,0);
            c->Dispatch(W/8,H/8,1);
            ComPtr<ID3D11ComputeShader> afterCS;c->CSGetShader(&afterCS,nullptr,nullptr);Check(afterCS==composite,"post capture changed shader");
            ComPtr<ID3D11UnorderedAccessView> afterUAV;c->CSGetUnorderedAccessViews(0,1,&afterUAV);Check(afterUAV==mainUAV,"post capture changed UAV");
            uav=nullptr;c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);activeProbe=nullptr;
            Check(afw_probe::ComputeReadObserver::Counters().direct==(twoSSS?3:2),"extra or missing original dispatch");
        }
    };
    std::cerr<<"fixture ready; gathering material planes\n";
    gather(capture,ctl.sequence);Check(capture.failure.empty(),capture.failure.c_str());
    std::cerr<<"material planes queued; submitting native goals\n";
    afw_capture::NativeFrameV1 frame;frame.sequence=ctl.sequence;frame.mainDepthIdentity=identity;frame.color=textures[0].Get();
    frame.colorRect={0,0,0,W/2,H,1};frame.depth=finalDepth.Get();frame.depthRect=frame.colorRect;
    Check(capture.Submit(c.Get(),frame)==S_OK,"left submit failed");
    frame.eye=1;frame.flags=afw_capture::ColorFlipV;frame.colorRect={W/2,0,0,W,H,1};frame.depthRect=frame.colorRect;
    Check(capture.Submit(c.Get(),frame)==S_OK,"right submit failed");
    // Native rendering returns to AFW on the very next frame, while the async
    // readback/writer remains active. Tests may Flush/wait; production may not.
    ctl.sequence=4;Check(capture.Control(ctl,start+std::chrono::seconds(first+1))==S_FALSE,"pending capture held native rendering");
    c->Flush();
    std::cerr<<"goals queued; polling asynchronous readback\n";
    for(unsigned i=0;i<5000 && capture.saved<1 && capture.failure.empty();++i){capture.Tick(c.Get(),ctl.sequence++,identity);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    Check(capture.saved==1,capture.failure.empty()?"capture not saved":capture.failure.c_str());
    for(unsigned eye=0;eye<2;++eye)for(unsigned i=0;i<8;++i){
        if(lighting && i!=0 && i!=2 && i!=3 && i!=6)continue;
        auto bytes=ReadFile(root/("sample-1-eye"+std::to_string(eye)+"-mrt"+std::to_string(i)+".bin"));
        const auto crop=lighting?afw_probe::MaterialOracle::LightingCrop(W/2,H,eye):wideStages?
            afw_probe::MaterialOracle::StageCrop(W/2,H,eye):afw_probe::MaterialOracle::Crop(W/2,H,eye);
        Check(bytes.size()==(crop.right-crop.left)*(crop.bottom-crop.top)*4,"material size");
        for(unsigned y=crop.top;y<crop.bottom;++y)for(unsigned x=crop.left;x<crop.right;++x)for(unsigned k=0;k<4;++k)
            Check(bytes[((y-crop.top)*(crop.right-crop.left)+x-crop.left)*4+k]==initial[i][(y*W+x)*4+k],"material byte differs");
    }
    auto cbBytes=ReadFile(root/"sample-1-cs-b12.bin");Check(cbBytes.size()==constants.size()*4 && !memcmp(cbBytes.data(),constants.data(),cbBytes.size()),"constant bytes differ");
    auto dep=ReadFile(root/"sample-1-main-depth.bin");Check(dep.size()==W*H*4,"full depth size");
    for(size_t i=0;i<dep.size();i+=4){uint32_t z;memcpy(&z,dep.data()+i,4);Check((z>>24)==23,"stencil lost");Check(abs(int(z&0xffffff)-12582911)<=1,"depth lost");}
    if(!lighting) {
    auto goal=ReadFile(root/"sample-1-eye1-submitted.bin");
    Check(goal.size()==outputW*outputH*4,"goal size"); // stored raw; flip is metadata, not image editing
    if(stages){for(auto value:goal)Check(value==255,"post-dispatch output missing from submitted fixture");}
    else for(unsigned y=0;y<H;++y) Check(!memcmp(goal.data()+y*W/2*4,initial[0].data()+(y*W+W/2)*4,W/2*4),"goal changed");
    for(unsigned eye=0;eye<2;++eye){
        auto mv=ReadFile(root/("sample-1-eye"+std::to_string(eye)+"-submitted-motion.bin"));
        auto z=ReadFile(root/("sample-1-eye"+std::to_string(eye)+"-submitted-depth.bin"));
        Check(mv.size()==outputW*outputH*4 && z.size()==mv.size(),"submit tuple sizes");
        for(unsigned y=0;y<outputH;++y){
            const auto source=(y+outputCrop.top)*W+eye*W/2+outputCrop.left;
            Check(!memcmp(mv.data()+y*outputW*4,initial[1].data()+source*4,outputW*4),"final motion changed");
            Check(!memcmp(z.data()+y*outputW*4,submitDepth.data()+source,outputW*4),"final depth changed");
        }
    }
    }else {
        auto shadowBytes=ReadFile(root/"sample-1-lighting-first-t14.bin");Check(shadowBytes==initial[0],"wrong first-draw shadow bytes");
        for(unsigned i=0;i<2;++i) {
            auto psBytes=ReadFile(root/("sample-1-draw"+std::to_string(i)+"-ps-b12.bin"));
            Check(psBytes==cbBytes,"original per-draw PS constants missing");
        }
        Check(!std::filesystem::exists(root/"sample-1-eye1-submitted.bin"),"lighting contract captured unexpected late color");
        const auto wide=afw_probe::MaterialOracle::LightingCrop(2578,2578,1);
        Check(wide.left==2578 && wide.right==5156 && wide.top==1160 && wide.bottom==2191,"wide real-resolution crop changed");
        Check(2578ull*2*2578*8+2578ull*2*1031*16+126ull*65536<=afw_probe::MaterialOracle::PayloadBudget,"lighting capture exceeds hard budget");
    }
    auto meta=ReadFile(root/"sample-1.txt");const std::string text(meta.begin(),meta.end());
    Check(text.find("bundle_complete=1")!=std::string::npos,"missing completion marker");
    if(coverage){
        Check(text.find("original_write_coverage_version=1")!=std::string::npos&&text.find("coverage_final_visibility_certified=0")!=std::string::npos,"coverage role overclaimed/missing");
        for(unsigned eye=0;eye<2;++eye){auto bytes=ReadFile(root/("sample-1-eye"+std::to_string(eye)+"-original-write-coverage.bin"));
            const auto crop=afw_probe::MaterialOracle::StageCrop(W/2,H,eye);
            Check(bytes.size()==outputW*outputH,"coverage payload size");
            for(unsigned y=crop.top;y<crop.bottom;++y)for(unsigned x=crop.left;x<crop.right;++x)
                Check(bytes[(y-crop.top)*outputW+x-crop.left]==coverageBytes[y*W+x],"coverage raw crop differs");}
    }
    Check(text.find("eye1_submit_flags=1")!=std::string::npos,"lost V flip");
    Check(text.find(candidate?"native_eye_bits=1":"native_eye_bits=3")!=std::string::npos,"wrong native eye certificate");
    Check(text.find(candidate?"full_world_color_frames_limit=0":"full_world_color_frames_limit=2")!=std::string::npos,"wrong full-world override claim");
    if(candidate)Check(text.find("NOT_native_goal")!=std::string::npos,"candidate mislabeled native goal");
    if(lighting) {
        Check(text.find("lighting_capture_version=1")!=std::string::npos && text.find("lighting_draws=2")!=std::string::npos,"lighting metadata incomplete");
        Check(text.find("lighting_input_contents_certified_for_later_draws=0")!=std::string::npos,"later draw contents overclaimed");
        Check(text.find("draw0_args=300,2,5,-2,0")!=std::string::npos,"original draw arguments lost");
    }
    if(stages){
        Check(text.find("stage_capture_version=1")!=std::string::npos,"stage contract missing");
        if(wideStages)Check(text.find("stage_crop_version=1")!=std::string::npos &&
            text.find("submitted_candidate_isolated_player_layer=0")!=std::string::npos,"wide stage contract missing");
        Check(text.find(twoSSS?"post_sss_passes=2":"post_sss_passes=1")!=std::string::npos,"SSS stage count wrong");
        Check(text.find("post_deferred_passes=1")!=std::string::npos,"deferred stage count wrong");
        std::vector<std::string> names{"post-sss-1","post-deferred"};if(twoSSS)names.push_back("post-sss-2");
        for(unsigned eye=0;eye<2;++eye)for(const auto& name:names){
            auto bytes=ReadFile(root/("sample-1-eye"+std::to_string(eye)+"-"+name+".bin"));
            Check(bytes.size()==outputW*outputH*4,"stage crop size wrong");
            for(auto value:bytes)Check(value==255,"captured before original dispatch instead of after");
        }
    }
    ctl.sequence+=1;Check(capture.Control(ctl,start+std::chrono::seconds(second-1))==S_FALSE,"early second capture");
    if(stages||lighting){ctl.sequence+=1;Check(capture.Control(ctl,start+std::chrono::seconds(second))==S_FALSE,"second capture reused same parity");ctl.sourceEye=1;}
    ctl.sequence+=1;Check(capture.Control(ctl,start+std::chrono::seconds(second))==S_OK,"second capture not selected");
    ++ctl.sequence;Check(capture.Control(ctl,start+std::chrono::seconds(second+1))==S_FALSE && capture.failure=="incomplete_native_frame","incomplete frame not rejected");
    Check(!std::filesystem::exists(root/"sample-2.txt"),"partial bundle certified");
    afw_probe::MaterialOracle stale;stale.Arm(root/"stale-submit");
    ctl.sequence=100;Check(stale.Control(ctl,start)==S_FALSE,"stale warmup");
    ++ctl.sequence;Check(stale.Control(ctl,start+std::chrono::seconds(20))==S_OK,"stale selection");
    gather(stale,ctl.sequence);
    frame.sequence=ctl.sequence-1;
    Check(stale.Submit(c.Get(),frame)==E_FAIL && stale.failure=="submit_domain","stale final color accepted");
    afw_probe::MaterialOracle predicate;predicate.Arm(root/"predicate");
    ++ctl.sequence;Check(predicate.Control(ctl,start)==S_FALSE,"predicate warmup");
    ++ctl.sequence;Check(predicate.Control(ctl,start+std::chrono::seconds(20))==S_OK,"predicate selection");
    D3D11_QUERY_DESC pd{D3D11_QUERY_OCCLUSION_PREDICATE,0};ComPtr<ID3D11Predicate> pred;HR(d->CreatePredicate(&pd,&pred));
    c->SetPredication(pred.Get(),TRUE);gather(predicate,ctl.sequence);
    Check(predicate.failure=="predicated_material_boundary","predicated boundary accepted");
    ComPtr<ID3D11Predicate> afterPred;BOOL value=FALSE;c->GetPredication(&afterPred,&value);
    Check(afterPred==pred && value==TRUE,"predicate not preserved");c->SetPredication(nullptr,FALSE);
    afw_probe::MaterialOracle menu;menu.Arm(root/"menu-reset");
    ++ctl.sequence;Check(menu.Control(ctl,start)==S_FALSE,"menu warmup");
    ++ctl.sequence;ctl.eligible=0;Check(menu.Control(ctl,start+std::chrono::seconds(19))==S_FALSE,"menu override");
    ++ctl.sequence;ctl.eligible=1;Check(menu.Control(ctl,start+std::chrono::seconds(21))==S_FALSE,"menu did not reset warmup");
    ++ctl.sequence;Check(menu.Control(ctl,start+std::chrono::seconds(40))==S_FALSE,"shortened resumed warmup");
    ++ctl.sequence;Check(menu.Control(ctl,start+std::chrono::seconds(41))==S_OK,"resumed warmup");
    menu.Stop("fixture_done");
    if(lighting) {
        for(unsigned fault=0;fault<7;++fault) {
            c->ClearState();afw_probe::MaterialOracle probe;probe.ArmLightingCandidate(root/("lighting-reject-"+std::to_string(fault)));
            ++ctl.sequence;probe.Control(ctl,start);++ctl.sequence;Check(probe.Control(ctl,start+std::chrono::seconds(36))==S_OK,"lighting rejection selection");
            probe.Tick(c.Get(),ctl.sequence,identity);
            ID3D11RenderTargetView* raw[8];for(unsigned i=0;i<8;++i)raw[i]=rt[i].Get();
            c->OMSetRenderTargets(8,raw,ds.Get());probe.BeforeDraw(c.Get());
            c->PSSetShader(lightingPS.Get(),nullptr,0);auto* read=shadowSR.Get();c->PSSetShaderResources(14,1,&read);
            auto* sampler=shadowSampler.Get();c->PSSetSamplers(14,1,&sampler);
            if(fault==0){read=nullptr;c->PSSetShaderResources(14,1,&read);}
            if(fault==1)c->SetPredication(pred.Get(),TRUE);
            if(fault==2)c->PSSetShader(nullptr,nullptr,0);
            if(fault==3){sampler=nullptr;c->PSSetSamplers(14,1,&sampler);}
            if(fault==4){read=derivedSR.Get();c->PSSetShaderResources(14,1,&read);}
            probe.BeforePlayerMaterial(c.Get(),300,2,0,0,0);
            const char* reasons[]{"lighting_t14_missing","lighting_predicated_draw","lighting_shader_domain","lighting_sampler_missing","lighting_t14_domain"};
            if(fault<5)Check(probe.failure==reasons[fault],"invalid lighting input accepted");
            else if(fault==5) {
                ComPtr<ID3D11Texture2D> other;ComPtr<ID3D11ShaderResourceView> otherSR;
                HR(d->CreateTexture2D(&desc,&shadowData,&other));HR(d->CreateShaderResourceView(other.Get(),nullptr,&otherSR));
                read=otherSR.Get();c->PSSetShaderResources(14,1,&read);probe.BeforePlayerMaterial(c.Get(),300,2,0,0,0);
                Check(probe.failure=="lighting_t14_resource_changed","ambiguous shadow dependency accepted");
            }else {
                for(unsigned n=1;n<9;++n)probe.BeforePlayerMaterial(c.Get(),300,2,0,0,0);
                Check(probe.failure=="lighting_draw_domain","unbounded lighting draw capture");
            }
            Check(!std::filesystem::exists(probe.Directory()/"sample-1.txt"),"partial lighting bundle certified");
        }
        c->ClearState();
    }
    if(stages){
        // Fault injection only observes bindings; it never runs a malformed
        // game dispatch. Positive fixtures above exercise the real trampoline.
        const auto beginStage=[&](afw_probe::MaterialOracle& probe,unsigned index){
            c->ClearState();probe.ArmCandidate(root/("stage-reject-"+std::to_string(index)),true);
            ++ctl.sequence;Check(probe.Control(ctl,start)==S_FALSE,"stage rejection warmup");
            ++ctl.sequence;Check(probe.Control(ctl,start+std::chrono::seconds(36))==S_OK,"stage rejection selection");
            probe.Tick(c.Get(),ctl.sequence,identity);
            ID3D11RenderTargetView* raw[8];for(unsigned i=0;i<8;++i)raw[i]=rt[i].Get();
            c->OMSetRenderTargets(8,raw,ds.Get());probe.BeforeDraw(c.Get());c->OMSetRenderTargets(0,nullptr,nullptr);
            ID3D11ShaderResourceView* inputs[]{sr[0].Get(),derivedSR.Get(),sr[6].Get(),sr[3].Get(),sr[2].Get()};
            c->CSSetShaderResources(0,5,inputs);c->CSSetShader(shader.Get(),nullptr,0);
            auto* b=cb.Get();c->CSSetConstantBuffers(12,1,&b);auto* u=stageUAV.Get();c->CSSetUnorderedAccessViews(0,1,&u,nullptr);
        };
        if(coverage)for(unsigned fault=0;fault<5;++fault){
            afw_probe::MaterialOracle probe;beginStage(probe,100+fault);probe.ArmCoverageCandidate(probe.Directory());
            probe.BeforeDispatch(c.Get(),W/8,H/8,1);Check(probe.failure.empty(),"coverage reject fixture invalid");
            if(fault==4){Check(probe.Submit(c.Get(),frame)==E_FAIL&&probe.failure=="coverage_missing_at_submit","missing coverage certified");}
            else{
                probe.CaptureCoverage(c.Get(),ctl.sequence-(fault==0?1:0),fault==1?nullptr:fault==2?textures[0].Get():coverageTexture.Get(),fault==3?0:6);
                Check(probe.failure==(fault==2?"coverage_domain":"coverage_not_current"),"invalid coverage accepted");
            }
            Check(!std::filesystem::exists(probe.Directory()/"sample-1.txt"),"partial coverage certified");
        }
        for(unsigned fault=0;fault<5;++fault){
            afw_probe::MaterialOracle probe;beginStage(probe,fault);
            probe.BeforeDispatch(c.Get(),fault==0?W/8-1:W/8,H/8,1);
            if(fault==0)Check(probe.failure=="stage_dispatch_domain","partial stage accepted");
            else if(fault==4){
                c->CSSetShader(composite.Get(),nullptr,0);probe.AfterDispatch(c.Get());
                Check(probe.failure=="stage_changed_during_dispatch","changed stage shader accepted");
            }else{
                probe.AfterDispatch(c.Get());Check(probe.failure.empty(),"first stage rejected");
                if(fault==1){
                    frame.sequence=ctl.sequence;
                    Check(probe.Submit(c.Get(),frame)==E_FAIL && probe.failure=="stage_outputs_incomplete","missing deferred output certified");
                }else if(fault==2){
                    c->CSSetShader(composite.Get(),nullptr,0);probe.BeforeDispatch(c.Get(),W/8,H/8,1);
                    Check(probe.failure=="stage_output_domain","wrong deferred output identity accepted");
                }else{
                    probe.BeforeDispatch(c.Get(),W/8,H/8,1);probe.AfterDispatch(c.Get());
                    probe.BeforeDispatch(c.Get(),W/8,H/8,1);
                    Check(probe.failure=="stage_order_or_limit","unbounded SSS stages accepted");
                }
            }
            Check(!std::filesystem::exists(probe.Directory()/"sample-1.txt"),"failed stage bundle certified");
        }
    }
    auto crop=afw_probe::MaterialOracle::Crop(2578,2578,1);
    Check(crop.right-crop.left==1024 && crop.bottom-crop.top==1024 && crop.left>=2578 && crop.right<=5156,"ROI overflow");
    const auto wide=afw_probe::MaterialOracle::StageCrop(2578,2578,1);
    Check(wide.left==2578 && wide.right==5156 && wide.top==1472 && wide.bottom==1878,"wide stage ROI changed");
    Check(afw_probe::MaterialOracle::StagePayloadEstimate(2578,2578,30,2,4,4)<=afw_probe::MaterialOracle::PayloadBudget,"stage worst case exceeds cap");
    Check(afw_probe::MaterialOracle::StagePayloadEstimate(2578,2578,30,2,4,4)+2578ull*2*406<=afw_probe::MaterialOracle::PayloadBudget,"coverage worst case exceeds cap");
    Check(afw_probe::MaterialOracle::StagePayloadEstimate(8192,8192,30,2,4,4)>afw_probe::MaterialOracle::PayloadBudget,"oversized stage accepted");
    for(UINT w:{1u,64u,1024u,2578u,3644u,8192u})for(UINT h:{1u,64u,1024u,2578u})for(unsigned eye=0;eye<2;++eye){
        const auto b=afw_probe::MaterialOracle::StageCrop(w,h,eye);
        Check(b.left==eye*w && b.right==(eye+1)*w && b.top<b.bottom && b.bottom<=h &&
            uint64_t(w)*(b.bottom-b.top)<=1024ull*1024,"stage crop bounds or budget");
    }
    for(auto shape:std::array<std::array<UINT,3>,4>{{{0,64,0},{64,0,0},{16385,64,0},{64,64,2}}}){
        bool rejected=false;try{afw_probe::MaterialOracle::StageCrop(shape[0],shape[1],shape[2]);}catch(...){rejected=true;}
        Check(rejected,"invalid stage crop accepted");
    }
    c->ClearState();c->Flush();
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i){
        SIZE_T n=0;messages->GetMessage(i,nullptr,&n);std::vector<uint8_t>b(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());messages->GetMessage(i,m,&n);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);
    }
    std::cout<<"PASS "<<checks<<" checks; output "<<root<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
