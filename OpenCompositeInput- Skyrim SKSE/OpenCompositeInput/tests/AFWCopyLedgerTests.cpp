#define NOMINMAX
#include "../src/AFWTransferObserver.h"
#include <d3d11sdklayers.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
using namespace afw_copy_ledger;
static unsigned checks=0;
static bool enabled=false;
static std::vector<uint32_t> begin,end;
static void Check(bool b,const char* why){++checks;if(!b)throw std::runtime_error(why);}
static bool CaptureActive(ID3D11DeviceContext*){return enabled;}
static bool Mark(ID3D11DeviceContext*,afw_runtime::Stage s,uint32_t id,bool enter){
    Check(s==afw_runtime::GameTransfers,"stage");(enter?begin:end).push_back(id);return true;
}
static ULONG References(IUnknown* p){p->AddRef();return p->Release();}
int main(int argc,char** argv)try{
    bool hardware=argc>1&&std::string(argv[1])=="hardware";
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c,deferred;
    D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};
    Check(SUCCEEDED(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,levels,2,D3D11_SDK_VERSION,&d,nullptr,&c)),"device");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=16;desc.Height=16;desc.MipLevels=1;desc.ArraySize=1;desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_R32_UINT;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    std::array<unsigned,256> pixels;for(unsigned i=0;i<256;++i)pixels[i]=i*13+3;
    D3D11_SUBRESOURCE_DATA init{pixels.data(),64,0};Ptr<ID3D11Texture2D> src,dst;
    Check(SUCCEEDED(d->CreateTexture2D(&desc,&init,&src))&&SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&dst)),"textures");
    const char name[]="source color=test";Check(SUCCEEDED(src->SetPrivateData(DebugName,sizeof(name)-1,name)),"name");
    auto refs=References(src.Get());auto local=std::make_unique<Catalog>();
    auto sid=local->ResourceId(src.Get());Check(sid==1&&local->ResourceId(src.Get())==sid&&References(src.Get())==refs,"stable identity/no retention");
    // A fresh catalog at exactly the same address must not accept the old epoch.
    local->~Catalog();new(local.get())Catalog();Check(local->ResourceId(dst.Get())==1&&local->ResourceId(src.Get())==2,"epoch isolation");
    D3D11_BOX box{1,2,0,9,10,1};auto pc=reinterpret_cast<uintptr_t>(&main);
    auto full=local->CopyId(1,dst.Get(),src.Get(),pc);
    Check(full==FirstCopyId&&local->CopyId(1,dst.Get(),src.Get(),pc)==full,"copy dedup");
    Check(local->CopyId(1,dst.Get(),src.Get(),pc+1)!=full,"caller identity");
    auto region=local->CopyId(2,dst.Get(),src.Get(),pc,0,2,3,0,0,&box);
    Check(local->CopyId(2,dst.Get(),src.Get(),pc,0,2,3,0,0,&box)==region,"box dedup");
    Check(local->CopyId(2,dst.Get(),src.Get(),pc)!=region,"null box distinction");
    Check(local->CopyId(2,dst.Get(),src.Get(),pc,1,2,3,0,1,&box)!=region,"subresource distinction");
    box.right=8;Check(local->CopyId(2,dst.Get(),src.Get(),pc,0,2,3,0,0,&box)!=region,"box distinction");
    Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11UnorderedAccessView> uav;
    Check(SUCCEEDED(d->CreateShaderResourceView(src.Get(),nullptr,&srv))&&SUCCEEDED(d->CreateUnorderedAccessView(dst.Get(),nullptr,&uav)),"views");
    auto* s=srv.Get();auto* u=uav.Get();c->CSSetShaderResources(7,1,&s);c->CSSetUnorderedAccessViews(3,1,&u,nullptr);
    auto sr=References(srv.Get()),ur=References(uav.Get());local->ComputeBindings(c.Get(),17);local->ComputeBindings(c.Get(),17);
    Check(local->Bindings()==2&&local->ComputeEvents()==2&&References(srv.Get())==sr&&References(uav.Get())==ur,"binding dedup/no retention");
    unsigned resources=0,copies=0,bindings=0;
    local->Emit([&](const Resource& r){++resources;Check(r.width==16&&r.height==16&&r.format==DXGI_FORMAT_R32_UINT,"resource descriptor");if(r.id==2)Check(std::string(r.name.data())=="source_color_test","sanitized name");},
        [&](const Copy& x,const afw_call_site::Frame& f){++copies;Check(f.flags&afw_call_site::ModuleResolved,"caller resolution");if(x.id==full)Check(x.observed==2,"copy counts");},
        [&](const Binding& b){++bindings;Check(b.shader==17&&b.format==DXGI_FORMAT_R32_UINT,"binding descriptor");Check(b.kind?b.slot==3&&b.resource==1:b.slot==7&&b.resource==2,"bound identity");});
    Check(resources==2&&copies==6&&bindings==2&&!local->Failures(),"catalog totals");
    c->ClearState();
    // Non-2D resource descriptors and array/mip view ranges.
    D3D11_TEXTURE1D_DESC d1{};d1.Width=8;d1.MipLevels=2;d1.ArraySize=3;d1.Format=DXGI_FORMAT_R32_FLOAT;d1.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    Ptr<ID3D11Texture1D> t1;Check(SUCCEEDED(d->CreateTexture1D(&d1,nullptr,&t1)),"1D");auto id1=local->ResourceId(t1.Get());
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};vd.Format=d1.Format;vd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE1DARRAY;vd.Texture1DArray={1,1,1,2};
    Ptr<ID3D11ShaderResourceView> arrayView;Check(SUCCEEDED(d->CreateShaderResourceView(t1.Get(),&vd,&arrayView)),"array view");s=arrayView.Get();c->CSSetShaderResources(0,1,&s);local->ComputeBindings(c.Get(),18);c->ClearState();
    D3D11_TEXTURE3D_DESC d3{};d3.Width=8;d3.Height=4;d3.Depth=2;d3.MipLevels=1;d3.Format=DXGI_FORMAT_R32_FLOAT;
    Ptr<ID3D11Texture3D> t3;Check(SUCCEEDED(d->CreateTexture3D(&d3,nullptr,&t3)),"3D");auto id3=local->ResourceId(t3.Get());
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=128;Ptr<ID3D11Buffer> buffer;Check(SUCCEEDED(d->CreateBuffer(&bd,nullptr,&buffer)),"buffer");auto idb=local->ResourceId(buffer.Get());
    local->Emit([&](const Resource& r){if(r.id==id1)Check(r.dimension==2&&r.mips==2&&r.array==3,"1D descriptor");if(r.id==id3)Check(r.dimension==4&&r.depth==2&&r.height==4,"3D descriptor");if(r.id==idb)Check(r.dimension==1&&r.width==128,"buffer descriptor");},[](const auto&,const auto&){},[&](const Binding& b){if(b.shader==18)Check(b.dimension==3&&b.range[0]==1&&b.range[1]==1&&b.range[2]==1&&b.range[3]==2,"array/mip descriptor");});
    // Each independently bounded store must make overflow explicit.
    auto capped=std::make_unique<Catalog>();for(unsigned i=0;i<257;++i)capped->CopyId(1,dst.Get(),src.Get(),pc+i);
    Check(capped->Copies()==256&&(capped->Failures()&2)&&capped->CopyEvents()==257,"copy cap");
    capped=std::make_unique<Catalog>();s=srv.Get();c->CSSetShaderResources(0,1,&s);for(unsigned i=0;i<4097;++i)capped->ComputeBindings(c.Get(),i);
    Check(capped->Bindings()==4096&&(capped->Failures()&4),"binding cap");c->ClearState();
    capped=std::make_unique<Catalog>();for(unsigned i=0;i<513;++i){Ptr<ID3D11Buffer> b;Check(SUCCEEDED(d->CreateBuffer(&bd,nullptr,&b)),"cap buffer");capped->ResourceId(b.Get());}
    Check(capped->Resources()==512&&(capped->Failures()&1),"resource cap/no recycled pointer IDs");
    // Exercise the actual installed copy hooks, including forwarding and gates.
    Check(afw_probe::TransferObserver::Attach(c.Get()),"hook");active=CaptureActive;afw_render_detail::mark=Mark;
    c->CopyResource(dst.Get(),src.Get());Check(catalog.CopyEvents()==0&&begin.back()==1,"inactive gate");enabled=true;
    c->CopyResource(dst.Get(),src.Get());Check(catalog.CopyEvents()==1&&begin.back()>=FirstCopyId,"active copy");
    D3D11_BOX crop{0,0,0,4,4,1};c->CopySubresourceRegion(dst.Get(),0,8,8,0,src.Get(),0,&crop);
    Check(catalog.CopyEvents()==2&&begin.back()>=FirstCopyId,"active region");
    Check(SUCCEEDED(d->CreateDeferredContext(0,&deferred)),"deferred");deferred->CopyResource(dst.Get(),src.Get());Check(catalog.CopyEvents()==2,"deferred gate");
    Ptr<ID3D11Device> fd;Ptr<ID3D11DeviceContext> fc;Check(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&fd,nullptr,&fc)),"foreign");
    Ptr<ID3D11Texture2D> fa,fb;fd->CreateTexture2D(&desc,nullptr,&fa);fd->CreateTexture2D(&desc,nullptr,&fb);fc->CopyResource(fb.Get(),fa.Get());Check(catalog.CopyEvents()==2,"foreign gate");
    enabled=false;c->CopySubresourceRegion(dst.Get(),0,8,8,0,src.Get(),0,&crop);Check(catalog.CopyEvents()==2&&begin.back()==2,"disabled resumes category");
    Check(begin==end,"paired scopes");active=nullptr;afw_render_detail::mark=nullptr;
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;Ptr<ID3D11Texture2D> read;Check(SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&read)),"staging");c->CopyResource(read.Get(),dst.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};Check(SUCCEEDED(c->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped)),"readback");
    for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x){unsigned expected=(x>=8&&x<12&&y>=8&&y<12)?pixels[(y-8)*16+x-8]:pixels[y*16+x];Check(reinterpret_cast<unsigned*>(static_cast<char*>(mapped.pData)+y*mapped.RowPitch)[x]==expected,"forwarding pixels");}c->Unmap(read.Get(),0);
    Ptr<ID3D11InfoQueue> info;d.As(&info);for(UINT64 i=0;i<info->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::string storage(n,'\0');auto* m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());info->GetMessage(i,m,&n);Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS copy ledger device="<<(hardware?"hardware":"warp")<<" checks="<<checks<<" warnings=0 errors=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
