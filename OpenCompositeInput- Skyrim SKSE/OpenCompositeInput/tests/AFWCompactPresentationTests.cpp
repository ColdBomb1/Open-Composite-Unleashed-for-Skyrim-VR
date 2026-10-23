#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWCompactPresentation.h"
using namespace afw_compact_present;
static void Check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
static void HR(HRESULT hr,const char* why){Check(SUCCEEDED(hr),why);}
static Camera MakeCamera(unsigned eye,uint32_t sequence,uint32_t width,uint32_t height){
    Camera c;c.eye=eye;c.sequence=sequence;c.generation=7;c.sceneEpoch=3;c.displayTime=1000000+sequence;
    c.sourceWidth=width;c.sourceHeight=height;c.crop={0,0,width,height};
    c.renderFov=c.displayFov=eye?std::array<float,4>{-1.1f,1.f,1.03f,-1.1f}:std::array<float,4>{-1.f,1.1f,1.03f,-1.1f};
    for(unsigned k=0;k<4;++k)c.view[k*5]=1;const auto& f=c.renderFov;
    c.vp[0]=2/(f[1]-f[0]);c.vp[5]=2/(f[2]-f[3]);c.vp[8]=-(f[1]+f[0])/(f[1]-f[0]);c.vp[9]=-(f[2]+f[3])/(f[2]-f[3]);
    constexpr float nearZ=.2f,farZ=100.f;c.vp[10]=farZ/(farZ-nearZ);c.vp[14]=-farZ*nearZ/(farZ-nearZ);c.vp[11]=1;
    c.previousVP=c.vp;return c;
}
static std::vector<uint8_t> Pixels(uint32_t width,uint32_t height,unsigned eye){
    std::vector<uint8_t> p(size_t(width)*height*4);for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x){
        const size_t i=(size_t(y)*width+x)*4;p[i]=uint8_t(x*13+eye*7);p[i+1]=uint8_t(y*11+eye*23);p[i+2]=uint8_t(x+y+eye*31);p[i+3]=uint8_t(255-eye*17);
    }return p;
}
static Ptr<ID3D11Texture2D> Texture(ID3D11Device* d,uint32_t width,uint32_t height,DXGI_FORMAT format,unsigned arrays=1,const std::vector<uint8_t>* pixels=nullptr){
    D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.Format=format;td.MipLevels=1;td.ArraySize=arrays;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_DEFAULT;
    std::array<D3D11_SUBRESOURCE_DATA,2> initial{};for(unsigned i=0;i<arrays;++i)if(pixels)initial[i]={pixels->data(),width*4,0};
    Ptr<ID3D11Texture2D> result;HR(d->CreateTexture2D(&td,pixels?initial.data():nullptr,&result),"create encoded image");return result;
}
static std::vector<uint8_t> Read(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* texture,unsigned slice){
    D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;td.BindFlags=td.MiscFlags=0;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"readback staging");c->CopyResource(staging.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(staging.Get(),slice,D3D11_MAP_READ,0,&mapped),"readback map");std::vector<uint8_t> data(size_t(td.Width)*td.Height*4);
    for(unsigned y=0;y<td.Height;++y)memcpy(data.data()+size_t(y)*td.Width*4,static_cast<uint8_t*>(mapped.pData)+size_t(y)*mapped.RowPitch,size_t(td.Width)*4);
    c->Unmap(staging.Get(),slice);return data;
}
static void TestPair(ID3D11Device* d,ID3D11DeviceContext* c,unsigned sourceEye,uint32_t width,uint32_t height,bool array){
    const uint32_t sequence=20+sourceEye;std::array<Camera,2> cameras{MakeCamera(0,sequence,width,height),MakeCamera(1,sequence,width,height)};
    std::array<NativeEye,2> native;for(unsigned eye=0;eye<2;++eye)native[eye]={width,height,cameras[eye].displayFov};
    auto left=Pixels(width,height,0),right=Pixels(width,height,1),blank=std::vector<uint8_t>(size_t(width)*height*4,71);
    std::array<Ptr<ID3D11Texture2D>,2> color{Texture(d,width,height,DXGI_FORMAT_R8G8B8A8_UNORM,1,&left),Texture(d,width,height,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,1,&right)};
    std::array<Ptr<ID3D11Texture2D>,2> output{Texture(d,width,height,DXGI_FORMAT_R8G8B8A8_TYPELESS,array?2:1,&blank),{}};
    output[1]=array?output[0]:Texture(d,width,height,DXGI_FORMAT_R8G8B8A8_UNORM,1,&blank);
    std::array<XRDestination,2> xr{{{output[0].Get(),0,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,native[0]},
                                 {output[1].Get(),array?1u:0u,DXGI_FORMAT_R8G8B8A8_UNORM,native[1]}}};
    Pair pair;const auto& real=cameras[sourceEye];const auto& partner=cameras[sourceEye^1u];
    Check(pair.Begin(c,real,partner,native),"valid full-grid physical camera pair");Check(!pair.Ready(),"unpublished pair must not be ready");
    Check(!pair.CopyEye(c,Identity(cameras[0]),xr[0]),"incomplete pair cannot submit");
    Image source{color[sourceEye].Get(),Identity(real),Completion::SkyrimFinished},warp{color[sourceEye^1u].Get(),Identity(partner),Completion::WarpFinished};
    auto wrong=warp;wrong.frame.sequence++;Check(!pair.Publish(source,wrong),"old-frame partner rejected");
    wrong=warp;wrong.frame.sceneEpoch++;Check(!pair.Publish(source,wrong),"old-scene partner rejected");
    wrong=warp;wrong.frame.generation++;Check(!pair.Publish(source,wrong),"old-allocation partner rejected");
    wrong=warp;wrong.completion=Completion::SkyrimFinished;Check(!pair.Publish(source,wrong),"unfinished warp boundary rejected");
    wrong=warp;wrong.texture=source.texture;Check(!pair.Publish(source,wrong),"same storage cannot pretend to be both eyes");
    Check(pair.Publish(source,warp)&&pair.Ready(),"publish both physical eyes atomically");
    Check(pair.View(c,Identity(real))==source.texture&&pair.View(c,Identity(partner))==warp.texture,"published view identity");
    auto staleView=Identity(real);staleView.generation++;Check(!pair.View(c,staleView),"stale publication view rejected");
    Check(!pair.Publish(source,warp),"duplicate publish rejected");
    Check(!pair.CopyEye(c,Identity(cameras[1]),xr[1]),"right-eye-first submission rejected");
    Check(!pair.Released(c,Identity(cameras[0]),xr[0]),"uncopied XR release rejected");
    auto bad=xr[0];bad.projection.width/=2;Check(!pair.CopyEye(c,Identity(cameras[0]),bad),"silent resolution reduction rejected");
    bad=xr[0];bad.projection.displayFov[0]+=.01f;Check(!pair.CopyEye(c,Identity(cameras[0]),bad),"changed XR FOV rejected");
    bad=xr[0];bad.format=DXGI_FORMAT_R16G16B16A16_FLOAT;Check(!pair.CopyEye(c,Identity(cameras[0]),bad),"HDR conversion path rejected");
    bad=xr[0];bad.texture=color[1].Get();Check(!pair.CopyEye(c,Identity(cameras[0]),bad),"source overwrite rejected");
    auto stale=Identity(cameras[0]);stale.displayTime++;Check(!pair.CopyEye(c,stale,xr[0]),"different display-time submission rejected");
    // Keep a shader/CB/viewport bound. Copies must not change game bindings.
    const char* code="[numthreads(1,1,1)] void main(uint3 id:SV_DispatchThreadID){}";Ptr<ID3DBlob> blob,error;
    HR(D3DCompile(code,strlen(code),"sentinel",nullptr,nullptr,"main","cs_5_0",0,0,&blob,&error),"sentinel compile");
    Ptr<ID3D11ComputeShader> sentinel;HR(d->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&sentinel),"sentinel shader");c->CSSetShader(sentinel.Get(),nullptr,0);
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.Usage=D3D11_USAGE_DEFAULT;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    Ptr<ID3D11Buffer> constant;HR(d->CreateBuffer(&bd,nullptr,&constant),"sentinel buffer");auto raw=constant.Get();c->CSSetConstantBuffers(5,1,&raw);
    D3D11_VIEWPORT viewport{3,4,37,29,.1f,.9f};c->RSSetViewports(1,&viewport);
    D3D11_QUERY_DESC queryDesc{D3D11_QUERY_PIPELINE_STATISTICS,0};Ptr<ID3D11Query> query;HR(d->CreateQuery(&queryDesc,&query),"statistics query");c->Begin(query.Get());
    Check(pair.CopyEye(c,Identity(cameras[0]),xr[0]),"copy completed left image");
    Check(!pair.Begin(c,real,partner,native),"cannot replace pair after a physical-eye copy");
    Check(!pair.CopyEye(c,Identity(cameras[0]),xr[0]),"duplicate copy rejected");
    Check(!pair.CopyEye(c,Identity(cameras[1]),xr[1]),"next copy before prior XR release rejected");
    Check(pair.Released(c,Identity(cameras[0]),xr[0]),"acknowledge actual left release");
    Check(!pair.Released(c,Identity(cameras[0]),xr[0]),"duplicate release rejected");
    if(array){bad=xr[1];bad.arrayIndex=0;Check(!pair.CopyEye(c,Identity(cameras[1]),bad),"right cannot overwrite left XR subresource");}
    Check(pair.CopyEye(c,Identity(cameras[1]),xr[1]),"copy completed right image");
    Check(pair.Released(c,Identity(cameras[1]),xr[1])&&pair.Complete(),"complete ordered physical pair");c->End(query.Get());
    Ptr<ID3D11ComputeShader> after;c->CSGetShader(&after,nullptr,nullptr);Check(after==sentinel,"submission changed shader binding");
    Ptr<ID3D11Buffer> cb;c->CSGetConstantBuffers(5,1,&cb);Check(cb==constant,"submission changed CB binding");
    D3D11_VIEWPORT vp{};UINT count=1;c->RSGetViewports(&count,&vp);Check(count==1&&!memcmp(&vp,&viewport,sizeof(vp)),"submission changed viewport");
    Check(Read(d,c,output[0].Get(),0)==left,"left encoded bytes changed or physical source swapped");
    Check(Read(d,c,output[1].Get(),array?1:0)==right,"right encoded bytes changed or physical source swapped");
    Check(Read(d,c,color[0].Get(),0)==left&&Read(d,c,color[1].Get(),0)==right,"finished images mutated");
    D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    HRESULT queryStatus;while((queryStatus=c->GetData(query.Get(),&stats,sizeof(stats),0))==S_FALSE){Check(std::chrono::steady_clock::now()<deadline,"GPU statistics timeout");SwitchToThread();}
    HR(queryStatus,"pipeline statistics result");
    Check(!stats.IAVertices&&!stats.VSInvocations&&!stats.PSInvocations&&!stats.CSInvocations&&!stats.GSInvocations&&!stats.HSInvocations&&!stats.DSInvocations,"postprocessing shader ran after completed pair");
    Pair invalid;auto resized=native;resized[0].width/=2;Check(!invalid.Begin(c,real,partner,resized),"different native reference rejected");
    auto badCamera=real;badCamera.crop[2]--;Check(!invalid.Begin(c,badCamera,partner,native),"cropped compact source rejected");
    badCamera=real;badCamera.eye^=1u;Check(!invalid.Begin(c,badCamera,partner,native),"wrong physical source camera rejected");
    badCamera=partner;badCamera.sequence++;Check(!invalid.Begin(c,real,badCamera,native),"different target frame rejected");
    Ptr<ID3D11DeviceContext> deferred;HR(d->CreateDeferredContext(0,&deferred),"deferred context");Check(!invalid.Begin(deferred.Get(),real,partner,native),"deferred submission rejected");
    auto shiftedReal=real,shiftedPartner=partner;shiftedReal.sequence++;shiftedPartner.sequence++;
    Check(!invalid.Begin(c,shiftedReal,shiftedPartner,native),"legacy parity schedule remains enforced");
    Check(invalid.BeginSelected(c,shiftedReal,shiftedPartner,native,sourceEye),"explicit selected eye independent of counter parity");
    Check(!invalid.BeginSelected(c,shiftedReal,shiftedPartner,native,sourceEye^1u),"wrong explicit selected eye rejected");
    pair.Reset();Check(!pair.Ready()&&!pair.Complete(),"reset released pair");c->ClearState();
}
int main(int argc,char** argv)try{
    Check(argc==2,"usage: CompactPresentationTests hardware|warp");const bool hardware=std::string(argv[1])=="hardware";Check(hardware||std::string(argv[1])=="warp","device");
    Ptr<ID3D11Device> device;Ptr<ID3D11DeviceContext> context;HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context),"debug device");
    Ptr<ID3D11InfoQueue> queue;HR(device.As(&queue),"debug queue");unsigned cases=0;
    for(auto grid:{std::pair{97u,53u},std::pair{53u,97u},std::pair{128u,64u}})for(unsigned eye:{0u,1u})for(bool array:{false,true}){TestPair(device.Get(),context.Get(),eye,grid.first,grid.second,array);++cases;}
    context->ClearState();context->Flush();
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T bytes=0;HR(queue->GetMessage(i,nullptr,&bytes),"debug length");std::vector<char> data(bytes);auto message=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(queue->GetMessage(i,message,&bytes),"debug message");if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<message->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    std::cout<<"COMPACT PRESENTATION PASS device="<<argv[1]<<" gpuPairs="<<cases<<" encodedBytesExact=1 bothPhysicalSources=1 fullNativeGridFOV=1 separateAndArrayXR=1 postShaderInvocations=0 bindingsUnchanged=1 noD3DWarnings=1 liveReady=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
