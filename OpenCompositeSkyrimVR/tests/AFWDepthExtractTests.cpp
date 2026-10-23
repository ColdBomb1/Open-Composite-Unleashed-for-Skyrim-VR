#define NOMINMAX
#include <Windows.h>
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include <vector>
#include <cstring>
#include <stdexcept>
#include "../OpenOVR/Compositor/AFWDepthExtract.h"
using Microsoft::WRL::ComPtr;
static uint64_t checks=0,pixels=0;
static void Check(bool ok,const char* reason){++checks;if(!ok)throw std::runtime_error(reason);}
static void HR(HRESULT hr){Check(SUCCEEDED(hr),"D3D operation failed");}
#include "AFWBandwidthBenchmark.h"
static ComPtr<ID3D11ComputeShader> Compile(ID3D11Device* device,const char* code){
    ComPtr<ID3DBlob> blob,error;auto hr=D3DCompile(code,strlen(code),nullptr,nullptr,nullptr,"CS_DepthExtract","cs_5_0",0,0,&blob,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr);
    ComPtr<ID3D11ComputeShader> result;HR(device->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&result));return result;
}
int main(int argc,char** argv)try{
    const bool hardware=argc>1&&std::string(argv[1])=="--hardware";
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;HR(d.As(&messages));
    constexpr char original[]=R"(Texture2D<float> DepthIn:register(t0);RWTexture2D<float> DepthOut:register(u0);
    [numthreads(8,8,1)]void CS_DepthExtract(uint3 id:SV_DispatchThreadID){uint w,h;DepthOut.GetDimensions(w,h);
    if(id.x>=w||id.y>=h)return;DepthOut[id.xy]=DepthIn.Load(int3(id.xy,0));})";
    auto native=Compile(d.Get(),original),regional=Compile(d.Get(),afw_depth_extract::Shader);
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> bounds,prior;HR(d->CreateBuffer(&bd,nullptr,&bounds));bd.ByteWidth=1024;HR(d->CreateBuffer(&bd,nullptr,&prior));
    ComPtr<ID3D11DeviceContext1> c1;HR(c.As(&c1));UINT first=16,length=16;c1->CSSetConstantBuffers1(0,1,prior.GetAddressOf(),&first,&length);
    afw_depth_extract::Bounds selected{};
    D3D11_BOX invalid{0,0,0,100,9,1};Check(!afw_depth_extract::Select(34,9,&invalid,selected),"out of bounds region accepted");
    invalid={9,0,0,9,9,1};Check(!afw_depth_extract::Select(34,9,&invalid,selected),"empty region accepted");
    invalid={0,0,1,34,9,2};Check(!afw_depth_extract::Select(34,9,&invalid,selected),"3D region accepted");
    Check(!afw_depth_extract::Select(0,9,nullptr,selected),"empty grid accepted");
    for(auto size:std::array<std::array<UINT,2>,3>{{{32,9},{34,19},{5156,2578}}}){
        const auto w=size[0],h=size[1];
        for(bool packed:{true,false}){
            std::vector<uint32_t> packedData(size_t(w)*h);std::vector<float> floatData(packedData.size());
            for(size_t i=0;i<packedData.size();++i){
                const uint32_t z=i%31==0?0xffffff:static_cast<uint32_t>((i*65537+17)%0x1000000);
                packedData[i]=z|((i%256)<<24);floatData[i]=float(z)/0xffffff;
            }
            D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
            td.Format=packed?DXGI_FORMAT_R24G8_TYPELESS:DXGI_FORMAT_R32_FLOAT;
            td.BindFlags=D3D11_BIND_SHADER_RESOURCE|(packed?D3D11_BIND_DEPTH_STENCIL:0);
            D3D11_SUBRESOURCE_DATA init{packed?static_cast<void*>(packedData.data()):floatData.data(),w*4,0};
            ComPtr<ID3D11Texture2D> input,output,staging;HR(d->CreateTexture2D(&td,&init,&input));
            D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=packed?DXGI_FORMAT_R24_UNORM_X8_TYPELESS:DXGI_FORMAT_R32_FLOAT;
            sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;
            ComPtr<ID3D11ShaderResourceView> srv;HR(d->CreateShaderResourceView(input.Get(),&sv,&srv));
            td.Format=DXGI_FORMAT_R32_FLOAT;td.BindFlags=D3D11_BIND_UNORDERED_ACCESS;HR(d->CreateTexture2D(&td,nullptr,&output));
            ComPtr<ID3D11UnorderedAccessView> uav;HR(d->CreateUnorderedAccessView(output.Get(),nullptr,&uav));
            td.Usage=D3D11_USAGE_STAGING;td.BindFlags=0;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;HR(d->CreateTexture2D(&td,nullptr,&staging));
            const auto read=[&](){
                c->CopyResource(staging.Get(),output.Get());D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m));
                std::vector<float> result(size_t(w)*h);for(UINT y=0;y<h;++y)memcpy(result.data()+size_t(y)*w,static_cast<const char*>(m.pData)+y*m.RowPitch,w*4);
                c->Unmap(staging.Get(),0);return result;
            };
            // Old full-SBS extraction is the oracle for both actual depth formats.
            c->CSSetShader(native.Get(),nullptr,0);c->CSSetShaderResources(0,1,srv.GetAddressOf());c->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);
            c->Dispatch((w+7)/8,(h+7)/8,1);const auto expected=read();
            ID3D11UnorderedAccessView* none=nullptr;c->CSSetUnorderedAccessViews(0,1,&none,nullptr);
            // Exercise both half rectangles and unchanged full-frame callers.
            for(UINT mode=0;mode<3;++mode){
                const float clear[]{-.25f,0,0,0};c->ClearUnorderedAccessViewFloat(uav.Get(),clear);
                D3D11_BOX rect{mode*w/2,0,0,(mode+1)*w/2,h,1};
                Check(afw_depth_extract::Select(w,h,mode==2?nullptr:&rect,selected),"valid region rejected");
                ComPtr<ID3D11Query> query;D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};HR(d->CreateQuery(&q,&query));c->Begin(query.Get());
                Check(afw_depth_extract::Run(c.Get(),regional.Get(),srv.Get(),uav.Get(),bounds.Get(),selected),"regional extraction failed");
                c->End(query.Get());const auto actual=read();
                D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};HR(c->GetData(query.Get(),&stats,sizeof(stats),0));
                Check(stats.CSInvocations==uint64_t((selected.width+7)/8)*((h+7)/8)*64,"wrong GPU dispatch footprint");
                for(size_t p=0;p<actual.size();++p){const float value=mode==2||(p%w>=rect.left&&p%w<rect.right)?expected[p]:-.25f;
                    Check(!memcmp(&actual[p],&value,4),"depth changed or padding crossed eye boundary");++pixels;}
                ComPtr<ID3D11ComputeShader> cs;c->CSGetShader(&cs,nullptr,nullptr);Check(cs==native,"compute shader not restored");
                ComPtr<ID3D11ShaderResourceView> restored;c->CSGetShaderResources(0,1,&restored);Check(restored==srv,"SRV not restored");
                ComPtr<ID3D11Buffer> cb;UINT f=0,l=0;c1->CSGetConstantBuffers1(0,1,&cb,&f,&l);Check(cb==prior&&f==first&&l==length,"CB range not restored");
            }
            if(packed){
                D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
                ComPtr<ID3D11DepthStencilView> dsv;HR(d->CreateDepthStencilView(input.Get(),&dv,&dsv));
                // A write between submissions must be visible to the next eye.
                c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.375f,0);
                D3D11_BOX rect{w/2,0,0,w,h,1};Check(afw_depth_extract::Select(w,h,&rect,selected),"second eye rejected");
                Check(afw_depth_extract::Run(c.Get(),regional.Get(),srv.Get(),uav.Get(),bounds.Get(),selected),"changed depth extraction failed");
                const auto changed=read();for(size_t p=0;p<changed.size();++p)if(p%w>=w/2){Check(abs(changed[p]-.375f)<1e-7,"stale depth reused");++pixels;}
            }
            ID3D11ShaderResourceView* noSRV=nullptr;c->CSSetShaderResources(0,1,&noSRV);
            if(hardware&&packed&&w==5156)BandwidthBenchmark(d.Get(),c.Get(),"depth-two-submissions",[&](bool regionalMode){
                for(UINT eye=0;eye<2;++eye){
                    if(regionalMode){D3D11_BOX rect{eye*w/2,0,0,(eye+1)*w/2,h,1};afw_depth_extract::Bounds b;
                        Check(afw_depth_extract::Select(w,h,&rect,b),"benchmark region rejected");
                        Check(afw_depth_extract::Run(c.Get(),regional.Get(),srv.Get(),uav.Get(),bounds.Get(),b),"benchmark depth failed");
                    }else{
                        // Exact V70 helper bindings and full-SBS dispatch.
                        ComPtr<ID3D11ComputeShader> oldCS;c->CSGetShader(&oldCS,nullptr,nullptr);
                        ComPtr<ID3D11ShaderResourceView> oldS;c->CSGetShaderResources(0,1,&oldS);
                        ComPtr<ID3D11UnorderedAccessView> oldU;c->CSGetUnorderedAccessViews(0,1,&oldU);
                        c->CSSetShader(native.Get(),nullptr,0);c->CSSetShaderResources(0,1,srv.GetAddressOf());c->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);
                        c->Dispatch((w+7)/8,(h+7)/8,1);
                        c->CSSetShader(oldCS.Get(),nullptr,0);c->CSSetShaderResources(0,1,oldS.GetAddressOf());c->CSSetUnorderedAccessViews(0,1,oldU.GetAddressOf(),nullptr);
                    }
                }
            });
        }
    }
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;HR(messages->GetMessage(i,nullptr,&size));std::vector<char> storage(size);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(messages->GetMessage(i,m,&size));
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);}
    std::cout<<"PASS depth checks="<<checks<<" exactPixels="<<pixels<<" "<<(hardware?"hardware":"WARP")<<"; D24/R32, both eyes, full fallback, padding, changed source, state, GPU invocation counts\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
