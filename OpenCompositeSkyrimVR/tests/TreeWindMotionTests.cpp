// Executes the actual compiled Lighting vertex shaders through stream output.
// No rendering substitute: fixture bytecode comes from the installed source
// and the candidate prepared by patch_tree_wind_motion.py.
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>
using Microsoft::WRL::ComPtr;
static void Check(HRESULT hr) { if(FAILED(hr))throw std::runtime_error("D3D operation failed: "+std::to_string(uint32_t(hr))); }
static void Require(bool v,const char* message){if(!v)throw std::runtime_error(message);}
using VertexResult=std::array<float,12>;

static std::array<VertexResult,2> Run(ID3D11Device* device,ID3D11DeviceContext* context,
    const std::filesystem::path& file,float now,float before,bool skinned) {
    ComPtr<ID3DBlob> code;Check(D3DReadFileToBlob(file.c_str(),&code));
    ComPtr<ID3D11VertexShader> vs;Check(device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs));
    const D3D11_SO_DECLARATION_ENTRY entries[]{
        {0,"SV_POSITION",0,0,4,0},{0,"POSITION",1,0,4,0},{0,"POSITION",2,0,4,0}};
    UINT stride=sizeof(VertexResult);
    ComPtr<ID3D11GeometryShader> gs;Check(device->CreateGeometryShaderWithStreamOutput(
        code->GetBufferPointer(),code->GetBufferSize(),entries,3,&stride,1,D3D11_SO_NO_RASTERIZED_STREAM,nullptr,&gs));
    D3D11_INPUT_ELEMENT_DESC inputs[]{
        {"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"BINORMAL",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,40,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,56,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"BLENDWEIGHT",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,72,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"BLENDINDICES",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,88,D3D11_INPUT_PER_VERTEX_DATA,0}};
    ComPtr<ID3D11InputLayout> layout;Check(device->CreateInputLayout(inputs,skinned?7:5,code->GetBufferPointer(),code->GetBufferSize(),&layout));
    const float vertex[]{.1f,.2f,.5f,1, 0,0, 1,.5f,.5f,0, .5f,1,.5f,1, 1,1,1,.7f, 1,0,0,0, 0,0,0,0};
    D3D11_BUFFER_DESC vd{};vd.ByteWidth=sizeof(vertex);vd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data{vertex,0,0};ComPtr<ID3D11Buffer> vb;Check(device->CreateBuffer(&vd,&data,&vb));
    std::array<std::array<float,1024>,14> constants{};
    auto matrix3=[](float* p,float translation){p[0]=p[5]=p[10]=1;p[3]=translation;};
    for(unsigned eye=0;eye<2;++eye){
        matrix3(constants[2].data()+12*eye,.1f+eye*.3f);
        matrix3(constants[2].data()+24+12*eye,-.05f+eye*.3f);
        auto* view=constants[12].data()+64+16*eye;view[0]=view[5]=view[10]=view[15]=1;
    }
    constants[2][61]=1;constants[2][62]=.8f;constants[2][63]=1;
    constants[2][64]=now;constants[2][65]=before;
    matrix3(constants[9].data(),-.05f);matrix3(constants[10].data(),.1f);
    constants[12][80*4+4]=-.3f;constants[12][82*4+4]=-.3f;
    constants[0][2*4+1]=1;constants[0][2*4+2]=1;constants[0][2*4+3]=1;
    constants[1][10]=constants[1][11]=1;
    ComPtr<ID3D11ShaderReflection> reflection;Check(D3DReflect(code->GetBufferPointer(),code->GetBufferSize(),IID_PPV_ARGS(&reflection)));
    D3D11_SHADER_DESC shader{};Check(reflection->GetDesc(&shader));
    for(UINT i=0;i<shader.BoundResources;++i){
        D3D11_SHADER_INPUT_BIND_DESC binding{};Check(reflection->GetResourceBindingDesc(i,&binding));
        if(binding.Type!=D3D_SIT_CBUFFER)continue;
        auto* cb=reflection->GetConstantBufferByName(binding.Name);
        D3D11_SHADER_VARIABLE_DESC variable{};
        if(SUCCEEDED(cb->GetVariableByName("StereoEnabled")->GetDesc(&variable))){
            Require(binding.BindPoint<14&&variable.StartOffset+4<=4096,"Stereo cbuffer range");
            float one=1;std::memcpy(reinterpret_cast<char*>(constants[binding.BindPoint].data())+variable.StartOffset,&one,4);
        }
    }
    std::array<ComPtr<ID3D11Buffer>,14> buffers;
    ID3D11Buffer* raw[14]{};
    for(unsigned i=0;i<14;++i){D3D11_BUFFER_DESC cb{};cb.ByteWidth=4096;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init{constants[i].data(),0,0};Check(device->CreateBuffer(&cb,&init,&buffers[i]));raw[i]=buffers[i].Get();}
    D3D11_BUFFER_DESC od{};od.ByteWidth=2*sizeof(VertexResult);od.BindFlags=D3D11_BIND_STREAM_OUTPUT;
    ComPtr<ID3D11Buffer> out,read;Check(device->CreateBuffer(&od,nullptr,&out));
    od.BindFlags=0;od.Usage=D3D11_USAGE_STAGING;od.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Check(device->CreateBuffer(&od,nullptr,&read));
    auto* vertexBuffer=vb.Get();UINT vertexStride=sizeof(vertex),offset=0;
    context->IASetInputLayout(layout.Get());context->IASetVertexBuffers(0,1,&vertexBuffer,&vertexStride,&offset);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    context->VSSetShader(vs.Get(),nullptr,0);context->VSSetConstantBuffers(0,14,raw);
    context->GSSetShader(gs.Get(),nullptr,0);auto* target=out.Get();context->SOSetTargets(1,&target,&offset);
    context->DrawInstanced(1,2,0,0);target=nullptr;context->SOSetTargets(1,&target,&offset);
    context->CopyResource(read.Get(),out.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
    Check(context->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped));
    std::array<VertexResult,2> result;std::memcpy(result.data(),mapped.pData,sizeof(result));context->Unmap(read.Get(),0);
    context->ClearState();return result;
}

static float Wind(float time){
    auto wave=[](float x){float t=std::abs(-1.f+2.f*(x-std::floor(x)));return t*t*(3.f-2.f*t);};
    return (wave(.5f+.1f*time+.8f)+.1f*wave(.5f+.25f*time+.8f))*.8f*.7f;
}

int wmain(int argc,wchar_t** argv){try{
    Require(argc==2,"Pass directory containing compiled VS fixtures");
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;D3D_FEATURE_LEVEL level;
    Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,&level,&context));
    ComPtr<ID3D11InfoQueue> info;Check(device.As(&info));
    info->ClearStoredMessages();
    unsigned checks=0;
    for(bool skin:{false,true})for(bool tree:{false,true})for(float now:{1.7f,2.6f}){
        const std::wstring suffix=std::wstring(skin?L"skin":L"rigid")+(tree?L"-tree":L"-plain")+L".cso";
        const auto old=Run(device.Get(),context.Get(),std::filesystem::path(argv[1])/(L"original-"+suffix),now,1.3f,skin);
        const auto fixed=Run(device.Get(),context.Get(),std::filesystem::path(argv[1])/(L"candidate-"+suffix),now,1.3f,skin);
        for(unsigned eye=0;eye<2;++eye){
            const float current=.1f+.1f+eye*.3f+(tree?Wind(now):0);
            const float previous=.1f-.05f+eye*.3f+(tree?Wind(1.3f):0);
            Require(std::abs(fixed[eye][4]-current)<2e-5f,"Current world position incorrect");
            Require(std::abs(fixed[eye][8]-previous)<2e-5f,"Previous wind/bone/world position incorrect");
            Require(std::memcmp(old[eye].data(),fixed[eye].data(),8*sizeof(float))==0,"Current raster/world position changed");
            if(tree)Require(std::abs(old[eye][8]-previous)>1e-3f,"Original did not reproduce missing-wind bug");
            else Require(old[eye]==fixed[eye],"Non-tree geometry changed");
            ++checks;
        }
    }
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){
        SIZE_T size=0;Check(info->GetMessage(i,nullptr,&size));
        std::vector<unsigned char> storage(size);
        auto* message=reinterpret_cast<D3D11_MESSAGE*>(storage.data());
        Check(info->GetMessage(i,message,&size));
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_ERROR)
            throw std::runtime_error(message->pDescription);
    }
    std::cout<<"Actual Lighting VS: "<<checks<<" stereo/rigid/skinned/wind cases passed; current raster unchanged; original bug reproduced; zero D3D errors\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
