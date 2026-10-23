#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include "../src/AFWCompactShaderBank.h"
using Microsoft::WRL::ComPtr;
template<class T>using Ptr=ComPtr<T>;
static void Check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
static void HR(HRESULT hr,const char* why){Check(SUCCEEDED(hr),why);}
struct Includes:ID3DInclude {
    std::filesystem::path native,overlay;
    HRESULT Open(D3D_INCLUDE_TYPE,LPCSTR name,LPCVOID,LPCVOID* data,UINT* bytes)override{
        auto path=(overlay/name).make_preferred();if(overlay.empty()||!std::filesystem::exists(path))path=(native/name).make_preferred();
        std::ifstream f(path,std::ios::binary);if(!f)return E_FAIL;
        std::string s((std::istreambuf_iterator<char>(f)),{});auto p=new char[s.size()];
        memcpy(p,s.data(),s.size());*data=p;*bytes=UINT(s.size());return S_OK;
    }
    HRESULT Close(LPCVOID data)override{delete[] static_cast<const char*>(data);return S_OK;}
};
struct F4{float x,y,z,w;};
static const char* Fixture=R"(
#include "Common/VR.hlsli"
cbuffer Test : register(b0) {float4 TestUV; float4 TestDim;}
RWStructuredBuffer<float4> Result : register(u0);
[numthreads(1,1,1)] void main(uint3 tid:SV_DispatchThreadID) {
    uint eye=Stereo::GetEyeIndexFromTexCoord(TestUV.xy);
    Result[0]=float4(Stereo::GetEyeIndexVS((uint)TestDim.z),Stereo::GetEyeIndexPS(float4(TestUV.xy,0,1),float4(1,1,0,0)),eye,0);
    float2 local=Stereo::ConvertFromStereoUV(TestUV.xy,eye);
    Result[1]=float4(Stereo::ConvertToStereoUV(local,eye),local);
    bool oob; float2 prev=Stereo::ApplyVelocityToUV(TestUV.xy,TestUV.zw,oob);
    Result[2]=float4(Stereo::EyeStableNoiseCoord(TestUV.xy*TestDim.xy,TestDim.xy),oob,0);
    Result[3]=float4(Stereo::ConvertFromStereoUV(prev,eye),Stereo::ConvertUVToNormalizedScreenSpace(TestUV.xy));
    Result[4]=float4(FrameBuffer::GetDynamicResolutionAdjustedScreenPosition(TestUV.xy),FrameBuffer::GetPreviousDynamicResolutionAdjustedScreenPosition(TestUV.xy));
    Stereo::VR_OUTPUT v=Stereo::GetVRVSOutput(float4(-0.7,0.3,0.6,1),eye);
    Result[5]=v.VRPosition;
    Result[6]=float4(FrameBuffer::ViewToUV(float3(0.2,0.1,1),true,eye),FrameBuffer::ViewToUV(float3(0.2,0.1,1)));
    Result[7]=float4(Stereo::ClampToEyeUV(TestUV.xy+float2(-2,0),eye),Stereo::ClampToEyeBounds(int2(-10,1000),eye,TestDim.xy));
    Result[8]=float4(Stereo::ConvertToStereoSP(local*float2(TestDim.x,TestDim.y),eye,TestDim.xy),0,0);
    Result[9]=float4(FrameBuffer::CameraProj[1][0][0],FrameBuffer::FrameParams.x,FrameBuffer::CameraPreviousPosAdjust[1].z,StereoEnabled);
})";
static Ptr<ID3DBlob> Compile(Includes& inc,const std::string& source,const char* profile,int eye,std::vector<D3D_SHADER_MACRO> defs){
    std::string eyeString=std::to_string(eye);if(eye>=0)defs.push_back({"AFW_COMPACT_EYE",eyeString.c_str()});defs.push_back({nullptr,nullptr});
    Ptr<ID3DBlob> code,error;
    auto hr=D3DCompile(source.data(),source.size(),"compact-fixture",defs.data(),&inc,"main",profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer())<<"\n";
    HR(hr,"compile shader");return code;
}
static std::string Read(const std::filesystem::path& path){std::ifstream f(path,std::ios::binary);Check(bool(f),"read staged shader");return {(std::istreambuf_iterator<char>(f)),{}};}
static void CheckVRABI(ID3DBlob* code){
    Ptr<ID3D11ShaderReflection> r;HR(D3DReflect(code->GetBufferPointer(),code->GetBufferSize(),IID_PPV_ARGS(&r)),"reflect");
    auto cb=r->GetConstantBufferByName("FrameBuffer::PerFrame");D3D11_SHADER_BUFFER_DESC bd{};
    if(FAILED(cb->GetDesc(&bd)))cb=r->GetConstantBufferByName("PerFrame");HR(cb->GetDesc(&bd),"PerFrame reflection");
    Check(bd.Size==1392,"VR PerFrame size changed");
    for(auto entry:{std::pair{"CameraProj",128u},std::pair{"FrameParams",1344u},std::pair{"CameraPreviousPosAdjust",1312u}}){
        D3D11_SHADER_VARIABLE_DESC d{};auto var=cb->GetVariableByName(entry.first);if(FAILED(var->GetDesc(&d)))var=cb->GetVariableByName((std::string("FrameBuffer::")+entry.first).c_str());
        HR(var->GetDesc(&d),"camera variable reflection");Check(d.StartOffset==entry.second,"VR camera offset changed");
    }
    auto vr=r->GetConstantBufferByName("VRValues");HR(vr->GetDesc(&bd),"VRValues reflection");Check(bd.Size==48,"VRValues size changed");
}
static Ptr<ID3D11Buffer> Buffer(ID3D11Device* d,UINT bytes,UINT binds,const void* data=nullptr,UINT stride=0){
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=bytes;bd.BindFlags=binds;bd.Usage=D3D11_USAGE_DEFAULT;
    if(stride){bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;bd.StructureByteStride=stride;}
    D3D11_SUBRESOURCE_DATA initial{data};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,data?&initial:nullptr,&b),"create buffer");return b;
}
static std::array<F4,10> RunCS(ID3D11Device* d,ID3D11DeviceContext* c,ID3DBlob* code,int eye,bool compact,float u,float v,bool dynamic,ID3D11ComputeShader* selected=nullptr){
    std::array<F4,87> frame{};for(unsigned i=0;i<80;++i)frame[i]=F4{0,0,0,0};
    for(unsigned matrix=0;matrix<20;++matrix)for(unsigned i=0;i<4;++i)reinterpret_cast<float*>(&frame[matrix*4+i])[i]=1;
    frame[8].x=1.25f;frame[12].x=2.5f;frame[83].z=7.25f;frame[84].x=2.2f;
    frame[85]=dynamic?F4{.8f,.7f,.6f,.9f}:F4{1,1,1,1};frame[86]=dynamic?F4{1.25f,1/.7f,.8f,.6f}:F4{1,1,1,1};
    const F4 vr[3]={{.1f,1,-.5f,.5f},{1,0,0,1},{-1,0,0,1}};
    const F4 test[2]={{compact?u:(u+eye)*.5f,v,.02f,-.03f},{compact?97.f:194.f,53.f,float(eye),0}};
    auto a=Buffer(d,sizeof(test),D3D11_BIND_CONSTANT_BUFFER,test),b=Buffer(d,sizeof(frame),D3D11_BIND_CONSTANT_BUFFER,frame.data()),f=Buffer(d,sizeof(vr),D3D11_BIND_CONSTANT_BUFFER,vr);
    ID3D11Buffer* ar=a.Get();ID3D11Buffer* br=b.Get();ID3D11Buffer* fr=f.Get();c->CSSetConstantBuffers(0,1,&ar);c->CSSetConstantBuffers(12,1,&br);c->CSSetConstantBuffers(13,1,&fr);
    auto out=Buffer(d,10*sizeof(F4),D3D11_BIND_UNORDERED_ACCESS,nullptr,sizeof(F4));
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};ud.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;ud.Buffer.NumElements=10;Ptr<ID3D11UnorderedAccessView> uv;HR(d->CreateUnorderedAccessView(out.Get(),&ud,&uv),"create UAV");
    Ptr<ID3D11ComputeShader> cs;if(selected)cs=selected;else HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&cs),"create CS");ID3D11UnorderedAccessView* raw=uv.Get();c->CSSetUnorderedAccessViews(0,1,&raw,nullptr);c->CSSetShader(cs.Get(),nullptr,0);c->Dispatch(1,1,1);
    raw=nullptr;c->CSSetUnorderedAccessViews(0,1,&raw,nullptr);D3D11_BUFFER_DESC sd{};out->GetDesc(&sd);sd.BindFlags=sd.MiscFlags=sd.StructureByteStride=0;sd.Usage=D3D11_USAGE_STAGING;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Buffer> read;HR(d->CreateBuffer(&sd,nullptr,&read),"read buffer");c->CopyResource(read.Get(),out.Get());D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(read.Get(),0,D3D11_MAP_READ,0,&m),"map read");std::array<F4,10> result{};memcpy(result.data(),m.pData,sizeof(result));c->Unmap(read.Get(),0);return result;
}
static void Near(float a,float b,const char* why){if(std::abs(a-b)>2e-4f){std::cerr<<why<<": "<<a<<" vs "<<b<<"\n";throw std::runtime_error(why);}}
static const char* Quad=R"(struct O{float4 Position:SV_POSITION;float2 TexCoord:TEXCOORD0;};O main(uint id:SV_VertexID){O o;float2 uv=float2((id<<1)&2,id&2);o.TexCoord=uv;o.Position=float4(uv*float2(2,-2)+float2(-1,1),0,1);return o;})";
static std::vector<F4> Post(ID3D11Device* d,ID3D11DeviceContext* c,ID3DBlob* psCode,ID3DBlob* vsCode,int eye,bool compact){
    constexpr UINT W=97,H=53;const UINT width=compact?W:2*W;
    std::vector<F4> input(width*H);for(UINT y=0;y<H;++y)for(UINT x=0;x<width;++x){UINT local=x%W;input[y*width+x]={.1f+float(local)*.003f,.2f+float(y)*.005f,.3f+float(compact?eye:x/W)*.1f,1};}
    D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=H;td.MipLevels=td.ArraySize=1;td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{input.data(),width*sizeof(F4),0};Ptr<ID3D11Texture2D> source;HR(d->CreateTexture2D(&td,&init,&source),"post source");Ptr<ID3D11ShaderResourceView> srv;HR(d->CreateShaderResourceView(source.Get(),nullptr,&srv),"post SRV");
    td.BindFlags=D3D11_BIND_RENDER_TARGET;Ptr<ID3D11Texture2D> output;HR(d->CreateTexture2D(&td,nullptr,&output),"post output");Ptr<ID3D11RenderTargetView> rtv;HR(d->CreateRenderTargetView(output.Get(),nullptr,&rtv),"post RTV");
    // Nonzero radial brightening and tint. Disable final quantization noise for
    // exact spatial comparison; camera-domain changes must not alter the image.
    F4 params[4]={{.6f,.1f,.2f,.13f},{.7f,0,0,0},{.8f,.25f,0,1},{1,1,1,1}};
    auto cb=Buffer(d,sizeof(params),D3D11_BIND_CONSTANT_BUFFER,params);ID3D11Buffer* cbRaw=cb.Get();c->PSSetConstantBuffers(2,1,&cbRaw);
    Ptr<ID3D11PixelShader> ps;Ptr<ID3D11VertexShader> vs;HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"post PS");HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"post VS");
    D3D11_SAMPLER_DESC sm{};sm.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;sm.AddressU=sm.AddressV=sm.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sm.MaxLOD=D3D11_FLOAT32_MAX;Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sm,&sampler),"post sampler");
    ID3D11RenderTargetView* rt=rtv.Get();ID3D11ShaderResourceView* sr=srv.Get();ID3D11SamplerState* sa=sampler.Get();c->OMSetRenderTargets(1,&rt,nullptr);c->PSSetShaderResources(0,1,&sr);c->PSSetSamplers(0,1,&sa);c->PSSetShader(ps.Get(),nullptr,0);c->VSSetShader(vs.Get(),nullptr,0);
    D3D11_VIEWPORT vp{0,0,float(width),float(H),0,1};c->RSSetViewports(1,&vp);c->IASetInputLayout(nullptr);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->Draw(3,0);
    c->OMSetRenderTargets(0,nullptr,nullptr);sr=nullptr;c->PSSetShaderResources(0,1,&sr);td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"post staging");c->CopyResource(staging.Get(),output.Get());D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"post map");std::vector<F4> result(W*H);for(UINT y=0;y<H;++y)memcpy(result.data()+y*W,static_cast<char*>(m.pData)+y*m.RowPitch+(compact?0:eye*W*sizeof(F4)),W*sizeof(F4));c->Unmap(staging.Get(),0);return result;
}
static std::span<const uint8_t> BytesOf(ID3DBlob* blob){return {static_cast<const uint8_t*>(blob->GetBufferPointer()),blob->GetBufferSize()};}
static afw_compact_shader::Key ShaderKey(Includes& includes,ID3DBlob* native,afw_compact_shader::Stage stage,
                                        const std::string& file,const char* profile,const std::vector<D3D_SHADER_MACRO>& defs){
    using namespace afw_compact_shader;Key key{};key.stage=stage;
    Check(Hash(BytesOf(native),key.nativeCode),"native SHA256");
    Check(SourceTree(includes.native,includes.overlay,key.sourceTree),"effective source tree fingerprint");
    wchar_t compiler[MAX_PATH]{};Check(GetModuleFileNameW(GetModuleHandleW(L"d3dcompiler_47.dll"),compiler,MAX_PATH)>0,"actual compiler DLL");
    auto contents=Read(compiler);Check(Hash({reinterpret_cast<const uint8_t*>(contents.data()),contents.size()},key.compiler),"compiler contents SHA256");
    std::vector<std::pair<std::string,std::string>> macros;for(const auto& m:defs)macros.emplace_back(m.Name,m.Definition?m.Definition:"");
    Check(Recipe(file,"main",profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,macros,key.recipe),"complete compile recipe");return key;
}
static std::array<afw_compact_shader::Code,2> Precache(Includes& includes,afw_compact_shader::DiskCache& cache,
    const afw_compact_shader::Key& key,const std::string& source,const char* profile,const std::vector<D3D_SHADER_MACRO>& defs,unsigned& compilations){
    std::array<afw_compact_shader::Code,2> pair;
    for(unsigned eye=0;eye<2;++eye){
        if(cache.Load(key,eye,pair[eye]))continue;
        auto blob=Compile(includes,source,profile,int(eye),defs);++compilations;
        pair[eye]={key,eye,{BytesOf(blob.Get()).begin(),BytesOf(blob.Get()).end()}};Check(cache.Save(pair[eye]),"persist compact camera bytecode");
    }
    return pair;
}
static unsigned TestBank(ID3D11Device* device,ID3D11DeviceContext* context,Includes& includes,ID3DBlob* native,
    const std::filesystem::path& cacheDirectory,const std::vector<D3D_SHADER_MACRO>& defs){
    using namespace afw_compact_shader;const auto key=ShaderKey(includes,native,Stage::Compute,"fixture.hlsl","cs_5_0",defs);
    DiskCache cache(cacheDirectory);unsigned coldCompiles=0,warmCompiles=0;auto pair=Precache(includes,cache,key,Fixture,"cs_5_0",defs,coldCompiles);
    auto cached=Precache(includes,cache,key,Fixture,"cs_5_0",defs,warmCompiles);Check(warmCompiles==0,"warm cache must not compile");
    Check(pair[0].bytes==cached[0].bytes&&pair[1].bytes==cached[1].bytes,"warm camera variants unchanged");
    Digest one{},two{};Check(Recipe("fixture.hlsl","main","cs_5_0",0,{{"VR","1"},{"FEATURE","2"}},one),"recipe one");
    Check(Recipe("fixture.hlsl","main","cs_5_0",0,{{"FEATURE","2"},{"VR","1"}},two)&&one==two,"macro ordering identity");
    Check(Recipe("fixture.hlsl","main","cs_5_0",0,{{"FEATURE","3"},{"VR","1"}},two)&&one!=two,"global feature settings identity");
    Check(!Recipe("fixture.hlsl","main","cs_5_0",0,{{"VR","1"},{"VR","1"}},two),"duplicate macros reject");
    Check(!Recipe("fixture.hlsl","main","cs_5_0",0,{{"AFW_COMPACT_EYE","1"}},two),"caller physical eye override reject");
    const auto fixture=LongPath(cacheDirectory)/"content-identity-fixture";std::filesystem::create_directories(fixture/"native");std::filesystem::create_directories(fixture/"overlay");
    auto include=fixture/"native"/"test.hlsli";{std::ofstream f(include);f<<"#define FEATURE_VALUE 1\n";}
    auto modified=std::filesystem::last_write_time(include);Digest before{},after{};
    Check(SourceTree(fixture/"native",fixture/"overlay",before),"original include tree identity");
    {std::ofstream f(include);f<<"#define FEATURE_VALUE 2\n";}std::filesystem::last_write_time(include,modified);
    Check(SourceTree(fixture/"native",fixture/"overlay",after)&&before!=after&&std::filesystem::last_write_time(include)==modified,"include content change invalidates cache with unchanged timestamp");
    Check(cache.Path(key,0)!=cache.Path(key,1),"physical camera disk keys distinct");
    for(unsigned field=0;field<6;++field){
        auto changed=key;
        if(field==0)changed.nativeCode[0]^=1;if(field==1)changed.sourceTree[0]^=1;if(field==2)changed.compiler[0]^=1;
        if(field==3)changed.recipe[0]^=1;if(field==4)changed.stage=Stage::Pixel;if(field==5)++changed.revision;
        Code miss;Check(!cache.Load(changed,0,miss),"stale or other-stage cache rejected");
    }
    // Check content corruption/truncation, then repair only the bad physical eye.
    const auto path=cache.Path(key,1);auto data=Read(path);data.back()^=1;
    {std::ofstream f(path,std::ios::binary|std::ios::trunc);f.write(data.data(),data.size());}
    Code miss;Check(!cache.Load(key,1,miss),"corrupt bytecode hash rejected");unsigned repair=0;
    pair=Precache(includes,cache,key,Fixture,"cs_5_0",defs,repair);Check(repair==1,"recompile only invalid camera entry");
    {std::ofstream f(path,std::ios::binary|std::ios::trunc);f.write(data.data(),12);}
    Check(!cache.Load(key,1,miss),"truncated cache rejected");Check(cache.Save(pair[1]),"restore truncated cache");
    ::Ptr<ID3D11ComputeShader> original,unknown;
    HR(device->CreateComputeShader(native->GetBufferPointer(),native->GetBufferSize(),nullptr,&original),"native bank shader");
    HR(device->CreateComputeShader(native->GetBufferPointer(),native->GetBufferSize(),nullptr,&unknown),"other native object");
    Bank bank(device);Check(!bank.Install(original.Get(),BytesOf(native),pair[0],pair[1]),"untagged COM object rejected");
    Check(NoteCreation(original.Get(),Stage::Compute,BytesOf(native)),"record actual CreateShader bytecode");
    Check(NoteCreation(original.Get(),Stage::Compute,BytesOf(native)),"identical repeated observation");
    Check(!NoteCreation(original.Get(),Stage::Pixel,BytesOf(native)),"COM stage mismatch rejected");
    Check(!NoteCreation(original.Get(),Stage::Compute,pair[0].bytes),"creation identity cannot be overwritten");
    auto missing=pair[1];missing.bytes.clear();Check(!bank.Install(original.Get(),BytesOf(native),pair[0],missing),"incomplete pair rejected");
    Check(!bank.Install(original.Get(),BytesOf(native),pair[1],pair[0]),"swapped physical cameras rejected");
    auto shiftedSource=std::string(Fixture);auto location=shiftedSource.find("register(b0)");Check(location!=std::string::npos,"ABI fixture anchor");shiftedSource.replace(location,12,"register(b4)");
    auto shifted=Compile(includes,shiftedSource,"cs_5_0",1,defs);auto badABI=pair[1];badABI.bytes={BytesOf(shifted.Get()).begin(),BytesOf(shifted.Get()).end()};
    Check(!bank.Install(original.Get(),BytesOf(native),pair[0],badABI),"additional CB register cannot be claimed");
    Check(bank.Install(original.Get(),BytesOf(native),pair[0],pair[1]),"install precompiled pair");
    auto changedOutput=pair[1];changedOutput.bytes=pair[0].bytes;
    Check(!bank.Install(original.Get(),BytesOf(native),pair[0],changedOutput),"installed identity cannot silently change bytecode");
    auto absent=key;absent.recipe[0]^=1;
    Check(!bank.BeginEpoch(1,std::array{key,absent}),"partial coverage cannot start epoch");
    Check(!bank.BeginEpoch(1,std::array{key,key}),"duplicate coverage rejected");
    Check(bank.BeginEpoch(1,std::array{key}),"complete shader bank epoch");
    unsigned frames=0;
    for(uint32_t sequence=0xfffffffc;frames<12;++sequence,++frames){
        const unsigned eye=sequence&1u;Check(bank.BeginFrame(1,sequence,eye),"latch physical camera including sequence wrap");
        auto selected=bank.Select(original.Get(),Stage::Compute,TargetDomain::CompactScene);Check(selected&&selected!=original.Get(),"compact shader cannot return native");
        ::Ptr<ID3D11ComputeShader> shader;HR(selected->QueryInterface(IID_PPV_ARGS(&shader)),"selected shader stage");
        auto output=RunCS(device,context,nullptr,int(eye),true,.73f,.63f,false,shader.Get());
        Near(output[0].x,float(eye),"bank selected VS camera");Near(output[0].y,float(eye),"bank selected PS camera");Near(output[0].z,float(eye),"bank selected compute camera");
        Near(output[1].x,.73f,"bank full image UV");Near(output[6].z,eye?.75f:.625f,"bank selected projection");
        Check(bank.Select(unknown.Get(),Stage::Compute,TargetDomain::IndependentNative)==unknown.Get(),"independent native shader preserved");
        Check(bank.EndFrame(),"end compact frame");
    }
    Check(bank.BeginFrame(1,8,0),"next frame");
    Check(!bank.Select(unknown.Get(),Stage::Compute,TargetDomain::CompactScene)&&!bank.Ready(),"unknown compact shader suspends epoch, no native fallback");
    Check(!bank.Select(original.Get(),Stage::Compute,TargetDomain::IndependentNative),"failed epoch cannot continue independent binds");
    Check(!bank.EndFrame(),"failed frame cannot finish");Check(!bank.BeginEpoch(1,std::array{key}),"failed epoch cannot reuse allocation generation");
    Check(bank.BeginEpoch(2,std::array{key}),"explicit new generation can restart qualified bank");
    Check(!bank.BeginFrame(2,10,1)&&!bank.Ready(),"wrong camera parity suspends epoch");
    context->ClearState();
    std::cout<<"COMPACT SHADER BANK PASS gpuCameraFrames="<<frames<<" coldCompilations="<<coldCompiles<<" warmCompilations="<<warmCompiles<<" repairedCompilations="<<repair
             <<" noNativeFallback=1 completePairRequired=1 bytecodeIdentity=1 contentCacheInvalidation=1 runtimeReady=0\n";
    std::cout<<"COMPACT SHADER BANK IDENTITY nativeDXBC="<<Hex(key.nativeCode)<<" sourceTree="<<Hex(key.sourceTree)<<" compilerDLL="<<Hex(key.compiler)<<" recipe="<<Hex(key.recipe)<<'\n';
    return frames;
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage: CompactDomainTests stagedShaderDirectory hardware|warp workspaceCacheDirectory");bool hardware=std::string(argv[2])=="hardware";Check(hardware||std::string(argv[2])=="warp","device choice");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"debug device");
    Ptr<ID3D11InfoQueue> q;HR(d.As(&q),"debug queue");Includes native{ },compact{ };native.native=compact.native=afw_compact_shader::LongPath(std::filesystem::path(argv[1])/"native");compact.overlay=afw_compact_shader::LongPath(std::filesystem::path(argv[1])/"overlay");
    std::vector<D3D_SHADER_MACRO> defs{{"VR","1"},{"VSHADER","1"},{"PSHADER","1"},{"COMPUTESHADER","1"},{"FRAMEBUFFER","1"}};
    auto n=Compile(native,Fixture,"cs_5_0",-1,defs);CheckVRABI(n.Get());auto unchanged=Compile(compact,Fixture,"cs_5_0",-1,defs);
    Check(n->GetBufferSize()==unchanged->GetBufferSize()&&memcmp(n->GetBufferPointer(),unchanged->GetBufferPointer(),n->GetBufferSize())==0,"native variant changed by compact staging");
    TestBank(d.Get(),c.Get(),compact,n.Get(),argv[3],defs);
    auto quad=Compile(native,Quad,"vs_5_0",-1,{});auto postSource=Read(native.native/"ISFullScreenVR.hlsl");auto np=Compile(native,postSource,"ps_5_0",-1,{{"VR","1"},{"PSHADER","1"}});
    auto unchangedPost=Compile(compact,postSource,"ps_5_0",-1,{{"VR","1"},{"PSHADER","1"}});
    Check(np->GetBufferSize()==unchangedPost->GetBufferSize()&&memcmp(np->GetBufferPointer(),unchangedPost->GetBufferPointer(),np->GetBufferSize())==0,"native post variant changed by compact staging");
    unsigned cases=0,compilations=5;
    for(int eye:{0,1}){
        auto a=Compile(compact,Fixture,"cs_5_0",eye,defs);CheckVRABI(a.Get());auto p=Compile(compact,postSource,"ps_5_0",eye,{{"VR","1"},{"PSHADER","1"}});compilations+=2;
        for(bool dynamic:{false,true})for(float u:{.01f,.25f,.49f,.51f,.75f,.99f}){
            auto ref=RunCS(d.Get(),c.Get(),n.Get(),eye,false,u,.63f,dynamic),got=RunCS(d.Get(),c.Get(),a.Get(),eye,true,u,.63f,dynamic);
            Near(got[0].x,float(eye),"VS physical eye");Near(got[0].y,float(eye),"PS physical eye");Near(got[0].z,float(eye),"CS physical eye");Near(got[1].x,u,"unit image coordinates");Near(got[1].z,ref[1].z,"local UV");Near(got[2].x,ref[2].x,"noise grid");Near(got[2].y,ref[2].y,"noise grid y");Near(got[2].z,ref[2].z,"velocity OOB");Near(got[3].x,ref[3].x,"velocity local x");Near(got[3].y,ref[3].y,"velocity local y");
            Near(got[3].z*got[3].z,ref[3].z*ref[3].z,"radial x squared");Near(got[3].w,ref[3].w,"radial y");
            const float current=dynamic?.8f:1.f,previous=dynamic?.6f:1.f;
            Near(got[4].x,2*ref[4].x-eye*current,"current DR bounds");Near(got[4].z,2*ref[4].z-eye*previous,"previous DR bounds");Near(got[4].y,ref[4].y,"DR y");
            Near(got[5].x,2*(ref[5].x-(eye?.5f:-.5f)),"full image geometry placement");Near(got[5].y,ref[5].y,"geometry y");Near(got[5].z,ref[5].z,"geometry depth");Near(got[6].x,ref[6].x,"selected projection");Near(got[6].z,ref[6].x,"default projection owns selected eye");Near(got[7].x,0,"UV full extent");Near(got[7].z,0,"pixel full extent");Near(got[7].w,52,"pixel y bounds");Near(got[8].x,u*97,"screen pixel x");Near(got[8].y,.63f*53,"screen pixel y");Near(got[9].x,2.5f,"right array retained");Near(got[9].y,2.2f,"frame ABI");Near(got[9].z,7.25f,"previous position ABI");++cases;
        }
        auto ref=Post(d.Get(),c.Get(),np.Get(),quad.Get(),eye,false),got=Post(d.Get(),c.Get(),p.Get(),quad.Get(),eye,true);for(size_t i=0;i<ref.size();++i)for(unsigned j=0;j<4;++j)Near(reinterpret_cast<float*>(&got[i])[j],reinterpret_cast<float*>(&ref[i])[j],"actual final post pixels");
        c->ClearState();
    }
    // Compile both physical eyes for representative installed scene families.
    struct Variant{const char* file;std::vector<const char*> flags;};unsigned materialPairs=0,materialCompiles=0;
    afw_compact_shader::DiskCache materialCache(argv[3]);
    for(const auto& v:std::vector<Variant>{{"Lighting.hlsl",{}},{"Lighting.hlsl",{"SKINNED"}},{"Effect.hlsl",{"TEXCOORD","VC","SKINNED","NORMALS","MOTIONVECTORS_NORMALS"}},{"Water.hlsl",{"SPECULAR","REFLECTIONS","REFRACTIONS"}},{"Sky.hlsl",{"TEX","CLOUDS"}}})for(bool vertex:{true,false}){
        using namespace afw_compact_shader;
        std::vector<D3D_SHADER_MACRO> m{{"VR","1"},{"WINPC","1"},{"DX11","1"},{vertex?"VSHADER":"PSHADER","1"}};for(auto f:v.flags)m.push_back({f,"1"});
        const auto stage=vertex?Stage::Vertex:Stage::Pixel;const char* profile=vertex?"vs_5_0":"ps_5_0";auto source=Read(native.native/v.file);
        auto original=Compile(native,source,profile,-1,m);++compilations;::Ptr<ID3D11DeviceChild> shader;
        if(vertex){::Ptr<ID3D11VertexShader> s;HR(d->CreateVertexShader(original->GetBufferPointer(),original->GetBufferSize(),nullptr,&s),"material native VS");shader=s;}
        else{::Ptr<ID3D11PixelShader> s;HR(d->CreatePixelShader(original->GetBufferPointer(),original->GetBufferSize(),nullptr,&s),"material native PS");shader=s;}
        Check(NoteCreation(shader.Get(),stage,BytesOf(original.Get())),"actual material creation identity");
        const auto key=ShaderKey(compact,original.Get(),stage,v.file,profile,m);
        auto pair=Precache(compact,materialCache,key,source,profile,m,materialCompiles);
        Bank bank(d.Get());Check(bank.Install(shader.Get(),BytesOf(original.Get()),pair[0],pair[1]),"actual installed material CB/resource ABI");
        Check(bank.BeginEpoch(1,std::array{key}),"material pair epoch");
        for(unsigned eye=0;eye<2;++eye){Check(bank.BeginFrame(1,eye,eye),"material physical eye");Check(bank.Select(shader.Get(),stage,TargetDomain::CompactScene)!=shader.Get(),"material compact selection");Check(bank.EndFrame(),"material end frame");}
        ++materialPairs;
    }
    c->ClearState();c->Flush();for(UINT64 i=0;i<q->GetNumStoredMessages();++i){SIZE_T bytes=0;q->GetMessage(i,nullptr,&bytes);std::vector<char> msg(bytes);auto m=reinterpret_cast<D3D11_MESSAGE*>(msg.data());HR(q->GetMessage(i,m,&bytes),"debug message");if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<"\n";throw std::runtime_error("D3D warning");}}
    std::cout<<"COMPACT DOMAIN PASS device="<<argv[2]<<" cases="<<cases<<" comparisonCompilations="<<compilations<<" materialCameraCompilations="<<materialCompiles<<" materialPairs="<<materialPairs<<" vrABI=1 physicalEyes=2 fullGrid=1 nativeBytecodeUnchanged=1 actualFinalPostPixels=1 noD3DWarnings=1 liveReady=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
