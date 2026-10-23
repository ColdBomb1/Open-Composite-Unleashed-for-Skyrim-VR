#define NOMINMAX
#include "../src/AFWTransferObserver.h"
#include "../src/AFWColorClearObserver.h"
#include "../src/AFWDepthClearObserver.h"
#include <wrl/client.h>
#include <d3d11sdklayers.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
using Microsoft::WRL::ComPtr;
static unsigned checks=0,rtvCalls=0,dsvCalls=0;
static bool enabled=true;
static std::array<unsigned,7> begin{},end{};
static std::vector<unsigned> stack;
static void Check(bool b,const char* why){++checks;if(!b)throw std::runtime_error(why);}
static bool Mark(ID3D11DeviceContext*,afw_runtime::Stage s,uint32_t id,bool enter){
    if(!enabled)return false;
    Check(s==afw_runtime::GameTransfers&&id>0&&id<7,"wrong scope");
    if(enter){++begin[id];stack.push_back(id);}else{Check(!stack.empty()&&stack.back()==id,"unbalanced hook");stack.pop_back();++end[id];}
    return true;
}
static void Color(ID3D11DeviceContext*,ID3D11RenderTargetView*,const FLOAT*){++rtvCalls;}
static void Depth(ID3D11DeviceContext*,ID3D11DepthStencilView*,UINT,FLOAT,UINT8){++dsvCalls;}
int main(int argc,char**argv)try{
    const bool hw=argc>1&&std::string(argv[1])=="hardware";
    ComPtr<ID3D11Device>d;ComPtr<ID3D11DeviceContext>c,deferred;
    Check(SUCCEEDED(D3D11CreateDevice(nullptr,hw?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c)),"device");
    Check(SUCCEEDED(d->CreateDeferredContext(0,&deferred)),"deferred");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=desc.Height=16;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D>src,dst;ComPtr<ID3D11UnorderedAccessView>uav;ComPtr<ID3D11RenderTargetView>rtv;
    Check(SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&src))&&SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&dst)),"textures");
    Check(SUCCEEDED(d->CreateUnorderedAccessView(src.Get(),nullptr,&uav))&&SUCCEEDED(d->CreateRenderTargetView(src.Get(),nullptr,&rtv)),"views");
    desc.Format=DXGI_FORMAT_R32_UINT;desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D>uintTex;ComPtr<ID3D11UnorderedAccessView>uintView;
    Check(SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&uintTex))&&SUCCEEDED(d->CreateUnorderedAccessView(uintTex.Get(),nullptr,&uintView)),"uint view");
    desc.Format=DXGI_FORMAT_D32_FLOAT;desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D>depth;ComPtr<ID3D11DepthStencilView>dsv;
    Check(SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&depth))&&SUCCEEDED(d->CreateDepthStencilView(depth.Get(),nullptr,&dsv)),"depth view");
    using Transfers=afw_probe::TransferObserver;
    Check(!Transfers::Attach(deferred.Get())&&Transfers::Attach(c.Get())&&Transfers::Attach(c.Get()),"attach/foreign/idempotent");
    Check(afw_probe::ColorClearObserver<>::AttachProfiler(c.Get())&&afw_probe::DepthClearObserver<>::AttachProfiler(c.Get()),"profile before material observers");
    afw_render_detail::mark=Mark;
    const float color[]={.25f,.5f,.75f,1.f};const UINT uints[]={7,7,7,7};
    c->ClearUnorderedAccessViewFloat(uav.Get(),color);c->CopyResource(dst.Get(),src.Get());
    c->CopySubresourceRegion(dst.Get(),0,0,0,0,src.Get(),0,nullptr);
    c->ClearUnorderedAccessViewUint(uintView.Get(),uints);c->ClearRenderTargetView(rtv.Get(),color);c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.125f,0);
    for(unsigned i=1;i<=6;++i)Check(begin[i]==1&&end[i]==1,"missing/duplicate original scope");
    Check(rtvCalls==0&&dsvCalls==0&&stack.empty(),"profiler claimed observer callback");
    Check(afw_probe::ColorClearObserver<>::Attach(c.Get(),Color)&&afw_probe::DepthClearObserver<>::Attach(c.Get(),Depth),"late material observers");
    Check(afw_probe::ColorClearObserver<>::AttachProfiler(c.Get())&&afw_probe::DepthClearObserver<>::AttachProfiler(c.Get()),"profiler recheck");
    c->ClearRenderTargetView(rtv.Get(),color);c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.125f,0);
    Check(rtvCalls==1&&dsvCalls==1&&begin[5]==2&&begin[6]==2,"observer callback displaced by profiler");
    enabled=false;c->CopyResource(dst.Get(),src.Get());Check(begin[1]==1,"disabled profiler timed");enabled=true;
    deferred->CopyResource(dst.Get(),src.Get());ComPtr<ID3D11CommandList>list;
    Check(SUCCEEDED(deferred->FinishCommandList(FALSE,&list)),"command list");c->ExecuteCommandList(list.Get(),TRUE);
    Check(begin[1]==1,"deferred context timed");
    // Foreign immediate contexts share runtime entries but must not notify.
    ComPtr<ID3D11Device>other;ComPtr<ID3D11DeviceContext>foreign;
    Check(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&other,nullptr,&foreign)),"foreign device");
    Check(!Transfers::Attach(foreign.Get()),"foreign owner accepted");
    desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;desc.BindFlags=0;
    ComPtr<ID3D11Texture2D>fa,fb;other->CreateTexture2D(&desc,nullptr,&fa);other->CreateTexture2D(&desc,nullptr,&fb);
    foreign->CopyResource(fa.Get(),fb.Get());Check(begin[1]==1,"foreign context timed");
    afw_render_detail::mark=nullptr;
    desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D>read;Check(SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&read)),"staging");
    c->CopyResource(read.Get(),dst.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
    Check(SUCCEEDED(c->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped)),"map");
    for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x)for(unsigned k=0;k<4;++k)
        Check(reinterpret_cast<const float*>(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch)[x*4+k]==color[k],"copy/clear pixels changed");
    c->Unmap(read.Get(),0);
    ComPtr<ID3D11InfoQueue>info;d.As(&info);
    for(UINT64 i=0;i<info->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::string storage(n,'\0');auto*m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());info->GetMessage(i,m,&n);Check(m->Severity>D3D11_MESSAGE_SEVERITY_ERROR,m->pDescription);}
    std::cout<<"PASS transfer observers device="<<(hw?"hardware":"warp")<<" checks="<<checks<<"\n";return 0;
}catch(const std::exception&e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
