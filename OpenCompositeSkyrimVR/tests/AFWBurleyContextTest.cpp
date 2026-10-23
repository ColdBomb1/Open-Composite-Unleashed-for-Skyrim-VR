// Standalone, conditional BURLEY/VR ablation using captured native materials.
// Not linked into runtime; source compile is NOT the captured game's bytecode.
// Blocking GPU readback here is TEST ONLY.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
void Require(bool b, const char* why) { if (!b) throw std::runtime_error(why); }
void HR(HRESULT h) { if (FAILED(h)) throw std::runtime_error("HRESULT="+std::to_string(unsigned(h))); }
std::vector<uint8_t> Read(const fs::path& path, size_t size) {
    Require(fs::file_size(path)==size,"Wrong plane byte count");
    std::vector<uint8_t> data(size);
    std::ifstream f(path,std::ios::binary);f.read(reinterpret_cast<char*>(data.data()),size);
    Require(bool(f),"File read failed"); return data;
}
std::vector<unsigned> Numbers(std::string s) {
    std::replace(s.begin(),s.end(),',',' ');std::istringstream in(s);
    std::vector<unsigned> v;unsigned n;while(in>>n)v.push_back(n);return v;
}
std::map<std::string,std::string> Meta(const fs::path& p) {
    std::ifstream in(p);Require(bool(in),"Missing metadata");
    std::map<std::string,std::string> m;std::string line;
    while(std::getline(in,line)) {if(!line.empty()&&line.back()=='\r')line.pop_back();
        auto i=line.find('=');if(i!=std::string::npos)Require(m.emplace(line.substr(0,i),line.substr(i+1)).second,"Duplicate key");}
    Require(m.at("bundle_complete")=="1"&&m.at("native_eye_bits")=="3"&&m.at("production_input")=="0","Not native diagnostic");
    return m;
}
struct Plane {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> srv;
    unsigned bpp=0, format=0;
    std::array<std::vector<unsigned>,2> rect;
    std::array<std::vector<uint8_t>,2> bytes;
};
int main(int argc, char** argv) try {
    Require(argc==6,"Usage: AFWBurleyContextTest capture_dir sample-N audit_mask_dir installed_shader_dir hardware|warp");
    const fs::path root=argv[1], masks=argv[3], shaderRoot=argv[4];
    const std::string stem=argv[2];
    Require(stem=="sample-1"||stem=="sample-2","Bounded sample selector required");
    const auto m=Meta(root/(stem+".txt"));
    const auto dims=Numbers(m.at("eye_dimensions"));
    Require(dims.size()==2&&dims[0]<=4096&&dims[1]<=4096,"Unexpected capture grid");
    const unsigned width=dims[0]*2,height=dims[1];
    const bool warp=std::string(argv[5])=="warp";
    Require(warp||std::string(argv[5])=="hardware","Invalid adapter");
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> ctx;
    const D3D_FEATURE_LEVEL requested=D3D_FEATURE_LEVEL_11_0; D3D_FEATURE_LEVEL actual;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,&requested,1,D3D11_SDK_VERSION,&device,&actual,&ctx));
    ComPtr<ID3D11InfoQueue> info;HR(device.As(&info));info->ClearStoredMessages();
    const D3D_SHADER_MACRO defines[]={{"BURLEY","1"},{"VR","1"},{"CSHADER","1"},{nullptr,nullptr}};
    ComPtr<ID3DBlob> code,errors;
    HRESULT compiled=D3DCompileFromFile((shaderRoot/"SubsurfaceScattering/SeparableSSSCS.hlsl").c_str(),
        defines,D3D_COMPILE_STANDARD_FILE_INCLUDE,"main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors);
    if(errors)std::cerr.write(static_cast<const char*>(errors->GetBufferPointer()),errors->GetBufferSize());
    HR(compiled);ComPtr<ID3D11ComputeShader> shader;
    HR(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));
    std::array<ComPtr<ID3D11Buffer>,14> buffers;
    std::array<ID3D11Buffer*,14> boundBuffers{};
    for(unsigned slot=0;slot<14;++slot){
        const auto key="cs-b"+std::to_string(slot);
        if(!m.count(key+"_layout"))continue;
        const auto layout=Numbers(m.at(key+"_layout")),range=Numbers(m.at(key+"_range"));
        Require(layout.size()==4&&range.size()==2&&range[0]==0&&range[1]*16>=layout[0],"Unsupported CB range");
        auto data=Read(root/(stem+"-"+key+".bin"),layout[0]);
        D3D11_BUFFER_DESC desc{};desc.ByteWidth=unsigned(data.size());desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA initial{data.data(),0,0};HR(device->CreateBuffer(&desc,&initial,&buffers[slot]));
        boundBuffers[slot]=buffers[slot].Get();
    }
    Require(boundBuffers[1]&&boundBuffers[5]&&boundBuffers[12],"Missing SSS/camera constants");
    std::array<Plane,5> inputs;
    const char* suffix[]={"mrt0","sss-depth","mrt6","mrt3","mrt2"};
    const unsigned formats[]={26,56,26,24,24},bpps[]={4,2,4,4,4};
    std::array<std::vector<uint8_t>,2> selected,certified;
    for(unsigned eye=0;eye<2;++eye){
        selected[eye]=Read(masks/(stem+"-eye"+std::to_string(eye)+"-selected.u8"),1024*1024);
        certified[eye]=Read(masks/(stem+"-eye"+std::to_string(eye)+"-certified.u8"),1024*1024);
        for(size_t i=0;i<selected[eye].size();++i)Require(selected[eye][i]<=1&&certified[eye][i]<=selected[eye][i],"Invalid mask contract");
    }
    for(unsigned slot=0;slot<inputs.size();++slot){
        auto& p=inputs[slot];p.format=formats[slot];p.bpp=bpps[slot];
        D3D11_TEXTURE2D_DESC desc{};desc.Width=width;desc.Height=height;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT(p.format);desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        std::vector<uint8_t> initial(size_t(width)*height*p.bpp,0);
        D3D11_SUBRESOURCE_DATA init{initial.data(),width*p.bpp,0};
        HR(device->CreateTexture2D(&desc,&init,&p.texture));HR(device->CreateShaderResourceView(p.texture.Get(),nullptr,&p.srv));
        for(unsigned eye=0;eye<2;++eye){
            const auto key="eye"+std::to_string(eye)+"-"+suffix[slot];
            Require(Numbers(m.at(key+"_layout"))==std::vector<unsigned>({1024,1024,p.format,p.bpp}),"Unexpected material format");
            auto r=Numbers(m.at(key+"_rect"));Require(r.size()==4&&r[2]-r[0]==1024&&r[3]-r[1]==1024&&r[0]>=eye*dims[0]&&r[2]<=(eye+1)*dims[0]&&r[3]<=height,"Invalid crop");
            p.rect[eye]=r;p.bytes[eye]=Read(root/(stem+"-"+key+".bin"),1024*1024*p.bpp);
            D3D11_BOX box{r[0],r[1],0,r[2],r[3],1};ctx->UpdateSubresource(p.texture.Get(),0,&box,p.bytes[eye].data(),1024*p.bpp,0);
        }
    }
    D3D11_TEXTURE2D_DESC outDesc{};outDesc.Width=width;outDesc.Height=height;outDesc.MipLevels=outDesc.ArraySize=outDesc.SampleDesc.Count=1;
    outDesc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;outDesc.Usage=D3D11_USAGE_DEFAULT;outDesc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> output;ComPtr<ID3D11UnorderedAccessView> uav;
    HR(device->CreateTexture2D(&outDesc,nullptr,&output));HR(device->CreateUnorderedAccessView(output.Get(),nullptr,&uav));
    auto stageDesc=outDesc;stageDesc.Width=stageDesc.Height=1024;stageDesc.Usage=D3D11_USAGE_STAGING;stageDesc.BindFlags=0;stageDesc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;HR(device->CreateTexture2D(&stageDesc,nullptr,&staging));
    std::array<ID3D11ShaderResourceView*,5> views{};for(unsigned i=0;i<5;++i)views[i]=inputs[i].srv.Get();
    auto dispatch=[&](){
        ctx->CSSetShader(shader.Get(),nullptr,0);ctx->CSSetConstantBuffers(0,14,boundBuffers.data());
        ctx->CSSetShaderResources(0,5,views.data());auto out=uav.Get();ctx->CSSetUnorderedAccessViews(0,1,&out,nullptr);
        ctx->Dispatch((width+7)/8,(height+7)/8,1);
        out=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&out,nullptr);
        ID3D11ShaderResourceView* nulls[5]{};ctx->CSSetShaderResources(0,5,nulls);
    };
    auto read=[&](unsigned eye){
        const auto& r=inputs[0].rect[eye];D3D11_BOX box{r[0],r[1],0,r[2],r[3],1};
        ctx->CopySubresourceRegion(staging.Get(),0,0,0,0,output.Get(),0,&box);
        D3D11_MAPPED_SUBRESOURCE mapped{};HR(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));
        std::vector<float> result(1024*1024*4);
        for(unsigned y=0;y<1024;++y)memcpy(result.data()+size_t(y)*1024*4,static_cast<const uint8_t*>(mapped.pData)+size_t(y)*mapped.RowPitch,1024*16);
        ctx->Unmap(staging.Get(),0);return result;
    };
    dispatch();std::array<std::vector<float>,2> reference{read(0),read(1)};
    // Keep current native depth. Remove ALL nonselected color/albedo/normal/masks,
    // not just background color. Outside-ROI contents were unknown in BOTH runs.
    for(unsigned slot:{0u,2u,3u,4u})for(unsigned eye=0;eye<2;++eye){
        auto& p=inputs[slot];auto data=p.bytes[eye];
        for(size_t i=0;i<selected[eye].size();++i)if(!selected[eye][i])memset(data.data()+i*p.bpp,0,p.bpp);
        const auto& r=p.rect[eye];D3D11_BOX box{r[0],r[1],0,r[2],r[3],1};
        ctx->UpdateSubresource(p.texture.Get(),0,&box,data.data(),1024*p.bpp,0);
    }
    dispatch();bool equal=true;
    for(unsigned eye=0;eye<2;++eye){
        auto candidate=read(eye);uint64_t count=0,different=0;double sum=0,maxError=0;
        for(size_t i=0;i<certified[eye].size();++i)if(certified[eye][i]){
            ++count;bool changed=false;
            for(unsigned channel=0;channel<4;++channel){
                auto a=reference[eye][i*4+channel],b=candidate[i*4+channel];
                Require(std::isfinite(a)&&std::isfinite(b),"Nonfinite SSS output");
                const double e=std::abs(double(a)-b);sum+=e;maxError=std::max(maxError,e);changed|=(a!=b);
            }
            different+=changed;
        }
        Require(count>0,"No certified support pixels");equal&=(different==0);
        std::cout<<stem<<" eye="<<eye<<" certified_pixels="<<count<<" changed_pixels="<<different
            <<" mean_channel_error="<<sum/(count*4)<<" max_channel_error="<<maxError<<"\n";
    }
    // Negative control: remove diffusion samples in b1. An unchanged output
    // here would make the equality result above uninformative (inactive path).
    const auto cbLayout=Numbers(m.at("cs-b1_layout"));
    auto noSamples=Read(root/(stem+"-cs-b1.bin"),cbLayout[0]);
    Require(noSamples.size()>=178*4,"Truncated SSS constants");
    memset(noSamples.data()+177*4,0,4);
    D3D11_BUFFER_DESC controlDesc{};controlDesc.ByteWidth=unsigned(noSamples.size());
    controlDesc.Usage=D3D11_USAGE_IMMUTABLE;controlDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA controlData{noSamples.data(),0,0};ComPtr<ID3D11Buffer> controlBuffer;
    HR(device->CreateBuffer(&controlDesc,&controlData,&controlBuffer));boundBuffers[1]=controlBuffer.Get();
    dispatch();
    for(unsigned eye=0;eye<2;++eye){
        const auto control=read(eye);uint64_t changed=0;
        for(size_t i=0;i<certified[eye].size();++i)if(certified[eye][i]){
            bool different=false;for(unsigned c=0;c<3;++c){
                Require(std::isfinite(control[i*4+c]),"Nonfinite negative control");
                different|=std::abs(reference[eye][i*4+c]-control[i*4+c])>1e-6f;
            }changed+=different;
        }
        Require(changed>100,"Negative control did not exercise SSS diffusion");
        std::cout<<stem<<" eye="<<eye<<" zero-diffusion negative-control changed_pixels="<<changed<<"\n";
    }
    bool clean=true;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){
        SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<uint8_t> bytes(size);
        auto msg=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(info->GetMessage(i,msg,&size));
        if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<msg->pDescription<<"\n";clean=false;}
    }
    Require(clean,"D3D debug warning/error");Require(equal,"SSS context ablation changed certified pixel");
    std::cout<<"PASS conditional installed-source BURLEY ablation / "<<(warp?"WARP":"hardware")<<" / NOT final native shading or production owner\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<"\n";return 1;}
