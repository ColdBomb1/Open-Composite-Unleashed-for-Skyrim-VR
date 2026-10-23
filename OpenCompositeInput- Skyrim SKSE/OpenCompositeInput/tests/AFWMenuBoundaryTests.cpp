#define NOMINMAX
#include <Windows.h>
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include <thread>
#include <set>
#include "../src/AFWMenuBoundaryCapture.h"
#include "../src/AFWComputeReadObserver.h"
using Microsoft::WRL::ComPtr;
unsigned checks=0;
void Check(bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);}
void HR(HRESULT hr){Check(SUCCEEDED(hr),"D3D call failed");}
std::vector<unsigned char> Read(const std::filesystem::path& p){std::ifstream f(p,std::ios::binary);Check(bool(f),"missing file");return {std::istreambuf_iterator<char>(f),{}};}
unsigned passiveDispatches=0,nativeDispatches=0,passiveAfter=0,profileBefore=0,profileAfter=0;
#include "AFWUIProducerCaptureTests.h"
unsigned stateGuards=0,indirectGuards=0;
void StateGuard(ID3D11DeviceContext*,const afw_probe::ObservedDispatch& d){++stateGuards;if(d.indirect)++indirectGuards;}
void ProfileBefore(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++profileBefore;}
void ProfileAfter(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++profileAfter;}
void Passive(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++passiveDispatches;}
void After(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++passiveAfter;}
void Native(ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){++nativeDispatches;}
int main(int argc,char** argv) try {
    // Cold load must never reserve any draw entry before the original renderer
    // has all forwarding functions and a settled context/thread owner.
    const std::array<uintptr_t,6> installed{1,2,3,4,5,6};
    using Capture=afw_probe::MenuBoundaryCapture;
    Check(!Capture::CanAttach(false,installed,12,12,true,true),"observer attached before game hooks");
    for(unsigned i=0;i<installed.size();++i) {auto partial=installed;partial[i]=0;
        Check(!Capture::CanAttach(true,partial,12,12,true,true),"observer accepted null game trampoline");}
    Check(!Capture::CanAttach(true,installed,0,12,true,true),"observer claimed discovery thread");
    Check(!Capture::CanAttach(true,installed,12,13,true,true),"worker attached observer");
    Check(!Capture::CanAttach(true,installed,12,12,false,true),"warmup attached observer");
    Check(!Capture::CanAttach(true,installed,12,12,true,false),"foreign context attached observer");
    Check(Capture::CanAttach(true,installed,12,12,true,true),"settled renderer rejected");
    bool hardware=false;for(int i=1;i<argc;++i)hardware|=std::string(argv[i])=="--hardware";
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;HR(device.As(&messages));
    constexpr UINT W=128,H=64;
    D3D11_TEXTURE2D_DESC desc{};desc.Width=W;desc.Height=H;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    std::vector<unsigned char> source(W*H*4),world(W*H*4);
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x) {
        const auto p=(y*W+x)*4;world[p]=40;world[p+1]=60;world[p+2]=80;world[p+3]=255;
        const bool left=x<W/2;source[p]=left?50:0;source[p+1]=left?0:70;source[p+2]=0;
        source[p+3]=left?128:64;
        if(y<H/4) {source[p]=source[p+1]=source[p+2]=0;source[p+3]=255;} // neutral UI
        if(y>3*H/4)source[p+3]=0; // opaque UI
    }
    ComPtr<ID3D11Texture2D> output,input,depth;
    D3D11_SUBRESOURCE_DATA src{source.data(),W*4,0},bg{world.data(),W*4,0};
    HR(device->CreateTexture2D(&desc,&bg,&output));HR(device->CreateTexture2D(&desc,&src,&input));
    HR(device->CreateTexture2D(&desc,nullptr,&depth));
    ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11ShaderResourceView> srv;
    HR(device->CreateRenderTargetView(output.Get(),nullptr,&rtv));HR(device->CreateShaderResourceView(input.Get(),nullptr,&srv));
    ComPtr<ID3DBlob> code,error;ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    const char* v="float4 main(uint i:SV_VertexID):SV_Position {return float4(i==2?3:-1,i==1?3:-1,0,1);}";
    HR(D3DCompile(v,strlen(v),nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&code,&error));
    HR(device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs));
    const char* p="Texture2D<float4> T:register(t0);float4 main(float4 p:SV_Position):SV_Target{return T.Load(int3(p.xy,0));}";
    HR(D3DCompile(p,strlen(p),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&code,&error));
    HR(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&ps));
    D3D11_BLEND_DESC bd{};auto& b=bd.RenderTarget[0];b.BlendEnable=TRUE;b.SrcBlend=D3D11_BLEND_ONE;
    b.DestBlend=D3D11_BLEND_SRC_ALPHA;b.BlendOp=D3D11_BLEND_OP_ADD;b.SrcBlendAlpha=D3D11_BLEND_ONE;
    b.DestBlendAlpha=D3D11_BLEND_ZERO;b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=15;
    ComPtr<ID3D11BlendState> blend;HR(device->CreateBlendState(&bd,&blend));
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> raster;HR(device->CreateRasterizerState(&rd,&raster));
    c->RSSetState(raster.Get());c->OMSetBlendState(blend.Get(),nullptr,~0u);
    c->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);c->PSSetShaderResources(0,1,srv.GetAddressOf());
    c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_VIEWPORT viewport{0,0,float(W),float(H),0,1};c->RSSetViewports(1,&viewport);
    const auto root=std::filesystem::temp_directory_path()/("afw-menu-test-"+std::to_string(GetTickCount64()));
    auto now=std::chrono::steady_clock::now();uint32_t seq=1;
    afw_probe::MenuBoundaryCapture capture;capture.Arm(root);
    Check(capture.NeedsComputeObserver()&&!Capture::HooksReady(true,true,capture.NeedsComputeObserver(),false),"legacy compute capture ignored hook failure");
    const auto tick=[&](bool menu,bool worldBacked=true){capture.BeginFrame(c.Get(),seq++,0,depth.Get(),worldBacked,menu,false,123,now);};
    tick(false);now+=std::chrono::seconds(10);tick(false);Check(!capture.Selected(),"gameplay selected");
    tick(true);Check(!capture.Selected(),"menu did not settle");now+=std::chrono::seconds(2);tick(true);
    Check(capture.Selected(),"menu suspension prevented capture");
    const auto selected=seq-1;
    bool foreignSelected=true;
    std::thread worker([&] {
        // Invalid pointer deliberately proves the worker returns before any
        // immediate-context getter or state access. Owner has no concurrent work.
        auto* foreign=reinterpret_cast<ID3D11DeviceContext*>(uintptr_t(1));
        capture.BeginFrame(foreign,selected+1,0,nullptr,true,true,false,0,now);
        capture.Scope(foreign,"ISCopyDynamicFetchDisabled",true);
        capture.BeforeDraw(foreign,"Draw",3,0,0,0,0);
        foreignSelected=capture.Selected();
    });worker.join();
    Check(!foreignSelected && capture.Selected(selected) && capture.Failure().empty(),"worker corrupted render-thread capture");
    capture.NamedTarget("PROJECTEDMENU",input.Get(),srv.Get());capture.NamedTargetsComplete();
    capture.Scope(c.Get(),"ISCopyDynamicFetchDisabled",true);
    capture.BeforeDraw(c.Get(),"Draw",3,0,0,0,0);c->Draw(3,0);capture.AfterDraw(c.Get());
    capture.Scope(c.Get(),"ISCopyDynamicFetchDisabled",false);
    afw_capture::NativeFrameV1 frame;frame.sequence=selected;frame.color=output.Get();frame.mainDepthIdentity=reinterpret_cast<uint64_t>(depth.Get());
    for(unsigned eye=0;eye<2;++eye){frame.eye=eye;frame.colorRect={eye*W/2,0,0,(eye+1)*W/2,H,1};HR(capture.Submit(c.Get(),frame));}
    ComPtr<ID3D11Texture2D> warped[2];auto wd=desc;wd.Width=W/2;wd.BindFlags=0;
    for(unsigned eye=0;eye<2;++eye){HR(device->CreateTexture2D(&wd,nullptr,&warped[eye]));
        D3D11_BOX box{eye*W/2,0,0,(eye+1)*W/2,H,1};c->CopySubresourceRegion(warped[eye].Get(),0,0,0,0,output.Get(),0,&box);}
    capture.WarpOutput(c.Get(),selected+1,nullptr,nullptr); // stale sequence cannot alter the pair
    capture.WarpOutput(c.Get(),selected,warped[0].Get(),warped[1].Get());
    capture.WarpOutput(c.Get(),selected,nullptr,nullptr); // duplicate output cannot append/read invalid pointers
    c->Flush();
    for(unsigned i=0;i<1000 && capture.Completed()<1 && capture.Failure().empty();++i){tick(false);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    Check(capture.Failure().empty(),capture.Failure().c_str());Check(capture.Completed()==1,"menu-close dropped pending readback");
    const auto metaBytes=Read(root/"sample-1.txt");const std::string meta(metaBytes.begin(),metaBytes.end());
    Check(meta.find("render_policy_changed=0")!=std::string::npos && meta.find("submit_eye_bits=3")!=std::string::npos,"missing passive receipt");
    Check(meta.find("warp_output_eye_bits=3")!=std::string::npos && meta.find("warp_is_native_reference=0")!=std::string::npos,"AFW output mislabeled or missing");
    Check(Read(root/"sample-1-final-ui-source-full.bin")==source,"source capture changed");
    for(unsigned eye=0;eye<2;++eye) {
        const auto tag="eye"+std::to_string(eye);
        const auto before=Read(root/("sample-1-final-draw1-destination-before-"+tag+".bin"));
        const auto after=Read(root/("sample-1-final-draw1-destination-after-"+tag+".bin"));
        Check(after==Read(root/("sample-1-"+tag+"-submitted.bin")),"draw-to-submit correspondence lost");
        Check(after==Read(root/("sample-1-"+tag+"-warped-with-ui.bin")),"appended output fence/eye correspondence lost");
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W/2;++x)for(unsigned k=0;k<3;++k){
            const auto a=(y*(W/2)+x)*4+k,original=(y*W+x+eye*W/2)*4;
            Check(before[a]==world[original+k],"before overwritten");
            const float expected=source[original+k]+world[original+k]*source[original+3]/255.f;
            Check(std::abs(float(after[a])-expected)<=1.1f,"transmittance blend changed or eyes swapped");
        }
    }
    afw_probe::MenuBoundaryCapture incomplete;incomplete.Arm(root/"incomplete");
    incomplete.BeginFrame(c.Get(),1,0,depth.Get(),true,true,false,0,now);
    incomplete.BeginFrame(c.Get(),2,0,depth.Get(),true,true,false,0,now+std::chrono::seconds(2));
    incomplete.BeginFrame(c.Get(),3,0,depth.Get(),true,false,false,0,now+std::chrono::seconds(3));
    Check(incomplete.Failure()=="menu_incomplete_eye_pair","incomplete pair accepted");
    afw_probe::MenuBoundaryCapture expired;expired.Arm(root/"timeout");
    expired.BeginFrame(c.Get(),1,0,depth.Get(),true,false,false,0,now);
    expired.BeginFrame(c.Get(),2,0,depth.Get(),true,false,false,0,now+std::chrono::seconds(181));
    Check(expired.Failure()=="menu_capture_deadline","deadline was reset by menu eligibility");
    const auto markerRoot=root/"marker";std::filesystem::create_directories(markerRoot);
    {std::ofstream marker(markerRoot/"MenuBoundaryCapture.request");marker<<"test";}
    afw_probe::MenuBoundaryCapture marked;marked.TryRequest(markerRoot);
    Check(marked.Requested(),"passive marker not discovered");
    Check(!std::filesystem::exists(markerRoot/"MenuBoundaryCapture.request"),"marker not consumed");
    // Separate compute subscriber survives native pause and preserves the call.
    const char* csText="[numthreads(1,1,1)]void main(uint3 p:SV_DispatchThreadID){}";ComPtr<ID3D11ComputeShader> cs;
    HR(D3DCompile(csText,strlen(csText),nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&code,&error));
    HR(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&cs));c->CSSetShader(cs.Get(),nullptr,0);
    Check(afw_probe::ComputeReadObserver::Attach(c.Get(),Native),"compute native attach");
    Check(afw_probe::ComputeReadObserver::AttachStateGuard(c.Get(),StateGuard),"state guard attach");
    Check(afw_probe::ComputeReadObserver::AttachObserver(c.Get(),Passive,After),"compute passive attach");
    afw_probe::ComputeReadObserver::Pause();c->Dispatch(1,1,1);
    Check(passiveDispatches==1 && passiveAfter==1 && nativeDispatches==0,"native pause disabled passive compute");
    afw_probe::ComputeReadObserver::PauseObserver();c->Dispatch(1,1,1);
    Check(passiveDispatches==1 && passiveAfter==1,"passive compute pause failed");
    Check(afw_probe::ComputeReadObserver::AttachProfiler(c.Get(),ProfileBefore,ProfileAfter),"compute profiler attach");
    afw_probe::ComputeReadObserver::Pause();afw_probe::ComputeReadObserver::PauseObserver();
    c->CSSetShader(cs.Get(),nullptr,0);c->Dispatch(1,1,1);
    Check(profileBefore==1&&profileAfter==1&&nativeDispatches==0&&passiveDispatches==1,"production/menu pause stopped profiler");
    Check(afw_probe::ComputeReadObserver::ProfilerActiveFor(c.Get(),ProfileBefore,ProfileAfter),"compute profiler health");
    afw_probe::ComputeReadObserver::PauseProfiler();c->Dispatch(1,1,1);
    Check(profileBefore==1&&profileAfter==1&&!afw_probe::ComputeReadObserver::ProfilerActiveFor(c.Get(),ProfileBefore,ProfileAfter),"compute profiler pause");
    Check(stateGuards==4&&afw_probe::ComputeReadObserver::StateGuardActiveFor(c.Get(),StateGuard),"observer pauses disabled restoration guard");
    D3D11_BUFFER_DESC argsDesc{};argsDesc.ByteWidth=12;argsDesc.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
    const UINT dispatchArgs[]={1,1,1};D3D11_SUBRESOURCE_DATA argsData{dispatchArgs,0,0};ComPtr<ID3D11Buffer> args;
    HR(device->CreateBuffer(&argsDesc,&argsData,&args));c->DispatchIndirect(args.Get(),0);
    Check(stateGuards==5&&indirectGuards==1,"indirect dispatch bypassed state restoration guard");
    TestUIProducer(device.Get(),c.Get(),root/"producer");
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto* message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(messages->GetMessage(i,message,&size));
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(message->pDescription);}
    std::cout<<"Menu boundary: "<<checks<<" checks passed ("<<(hardware?"hardware":"WARP")<<"). Artifacts: "<<root.string()<<'\n';return 0;
} catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<'\n';return 1;}
