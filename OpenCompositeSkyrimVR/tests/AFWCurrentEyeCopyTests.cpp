// Compare the production copy path against both the old GPU shader and captured
// live authoritative-eye output. No image readback enters the game runtime.
#define main AFWUnusedRuntimeReplayMain
#include "AFWRuntimeReplay.cpp"
#undef main
#include "../DrvOpenXR/AFWCurrentEyeCopy.h"
#include <d3d11sdklayers.h>
#include <limits>

int main(int argc,char** argv)try {
    if(argc<3)throw std::runtime_error("provider.cpp artifact-root [warp]");
    bool warp=argc>3 && std::string(argv[3])=="warp";
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    Check(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,
        nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;Check(d.As(&messages));
    const auto source=Embedded(Read(argv[1]),"s_warpShaderHLSL");
    ComPtr<ID3DBlob> code,error;auto hr=D3DCompile(source.data(),source.size(),"reference",nullptr,nullptr,
        "CSMain","cs_5_0",D3DCOMPILE_PACK_MATRIX_ROW_MAJOR|D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<char*>(error->GetBufferPointer());Check(hr);
    ComPtr<ID3D11ComputeShader> shader;Check(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=512;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> buffer;Check(d->CreateBuffer(&bd,nullptr,&buffer));
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;Check(d->CreateSamplerState(&sd,&sampler));
    unsigned cases=0;uint64_t exactPixels=0;
    auto require=[](bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);};
    std::array<float,128> wc{};for(unsigned i=0;i<16;i+=5)wc[i]=1;
    const std::array<float,4> fov{-1.3f,.65f,1.05f,-1.1f};
    auto eligible=[&](bool flip=false,bool upscale=false,float debug=0,unsigned dw=129){
        return afw_current_eye::Identity(wc.data(),fov,fov,flip,upscale,debug,129,73,dw,73);};
    require(eligible(),"identity rejected");require(!eligible(true)&&!eligible(false,true)&&!eligible(false,false,1)&&!eligible(false,false,0,130),"unsupported layout accepted");
    for(unsigned i=0;i<16;++i){float old=wc[i];wc[i]+=.00001f;require(!eligible(),"nonidentity transform accepted");wc[i]=old;}
    wc[3]=std::numeric_limits<float>::quiet_NaN();require(!eligible(),"NaN transform accepted");wc[3]=0;
    auto other=fov;other[0]+=.001f;
    require(!afw_current_eye::Identity(wc.data(),fov,other,false,false,0,129,73,129,73),"different FOV accepted");
    auto exercise=[&](Dump colorData,Dump depthData,const Dump* captured){
        unsigned w=colorData.h.width,h=colorData.h.height;
        auto color=Make(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,&colorData);
        auto depth=Make(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT,&depthData);
        auto out=Make(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM);
        auto od=Make(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT),mv=Make(d.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT);
        auto reference=Make(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM);
        auto rd=Make(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT),rm=Make(d.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT);
        wc={};for(unsigned i=0;i<16;i+=5)wc[i]=1;
        wc[16]=float(w);wc[17]=float(h);wc[18]=5;wc[19]=283840;
        for(unsigned i=0;i<4;++i)wc[20+i]=wc[24+i]=fov[i];
        wc[28]=1;wc[29]=.1f;wc[30]=72;wc[32]=float(w);wc[33]=float(h);
        auto draw=[&]{
            c->UpdateSubresource(buffer.Get(),0,nullptr,wc.data(),0,0);
            auto* b=buffer.Get();auto* s=sampler.Get();
            ID3D11ShaderResourceView* inputs[]{color.srv.Get(),nullptr,depth.srv.Get(),color.srv.Get()};
            ID3D11UnorderedAccessView* outputs[]{reference.uav.Get(),nullptr,rm.uav.Get(),rd.uav.Get()};
            c->CSSetConstantBuffers(0,1,&b);c->CSSetSamplers(0,1,&s);c->CSSetShaderResources(0,4,inputs);
            c->CSSetUnorderedAccessViews(0,4,outputs,nullptr);c->CSSetShader(shader.Get(),nullptr,0);
            c->Dispatch((w+7)/8,(h+7)/8,1);c->ClearState();
        };
        draw();
        const float dirty[]{1,1,1,1};c->ClearUnorderedAccessViewFloat(mv.uav.Get(),dirty);
        c->ClearUnorderedAccessViewFloat(out.uav.Get(),dirty);
        auto untouched=Readback(d.Get(),c.Get(),out,4).bytes;
        afw_current_eye::Copy(c.Get(),color.tex.Get(),depth.tex.Get(),out.tex.Get(),od.tex.Get(),mv.uav.Get(),false);
        require(Readback(d.Get(),c.Get(),out,4).bytes==untouched,"deferred color was overwritten before UI");
        require(Readback(d.Get(),c.Get(),od,4).bytes==Readback(d.Get(),c.Get(),rd,4).bytes,"deferred path changed depth");
        require(Readback(d.Get(),c.Get(),mv,4).bytes==Readback(d.Get(),c.Get(),rm,4).bytes,"deferred path changed motion");
        afw_current_eye::Copy(c.Get(),color.tex.Get(),depth.tex.Get(),out.tex.Get(),od.tex.Get(),mv.uav.Get());
        auto actual=Readback(d.Get(),c.Get(),out,4);
        require(actual.bytes==Readback(d.Get(),c.Get(),reference,4).bytes,"color differs from identity shader");
        require(Readback(d.Get(),c.Get(),od,4).bytes==Readback(d.Get(),c.Get(),rd,4).bytes,"depth differs from identity shader");
        require(Readback(d.Get(),c.Get(),mv,4).bytes==Readback(d.Get(),c.Get(),rm,4).bytes,"motion differs from identity shader");
        if(captured)require(actual.bytes==captured->bytes,"color differs from LIVE current-eye output");
        // UI/output mutation must not corrupt the history source.
        c->ClearUnorderedAccessViewFloat(out.uav.Get(),dirty);
        require(Readback(d.Get(),c.Get(),color,4).bytes==colorData.bytes,"output aliases history");
        ++cases;exactPixels+=uint64_t(w)*h;
    };
    Dump synthetic,depth;synthetic.h={{'A','F','W','T','E','X','1',0},1,36,129,73,28,4,129*4};
    synthetic.bytes.resize(129*73*4);depth=synthetic;depth.h.format=41;
    for(unsigned i=0;i<129*73;++i){
        for(unsigned k=0;k<4;++k)synthetic.bytes[i*4+k]=char((i*37+k*51)%256);
        float z=float((i*43)%1000)/999;memcpy(depth.bytes.data()+i*4,&z,4);
    }
    exercise(synthetic,depth,nullptr);
    const fs::path root=argv[2];
    for(const char* run:{"v64-live-edge-provenance-20260923-053108/EdgeAudit-79916-762692421","v66-live-locomotion-border-20260923-171502/EdgeAudit-104544-804818718"})
        for(unsigned n=0;n<4;++n){auto dir=root/run/("sample-"+std::to_string(n)+"-eye-"+std::to_string(n%2));
            auto captured=Load(dir/"rendered-eye-output.afw");exercise(Load(dir/"other-color.afw"),Load(dir/"other-depth.afw"),&captured);}
    unsigned knownWarnings=0;
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());Check(messages->GetMessage(i,m,&size));
        std::string description=m->pDescription;
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING&&description.find("(FLOAT)")!=std::string::npos&&description.find("(UNORM)")!=std::string::npos&&description.find("slot 0")!=std::string::npos){++knownWarnings;continue;}
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(description);
    }
    std::cout<<"PASS current-eye GPU copy device="<<(warp?"warp":"hardware")<<" cases="<<cases<<" exactPixels="<<exactPixels
        <<" colorDepthMotionExact=1 historyIndependent=1 knownReferenceWarnings="<<knownWarnings<<"\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
