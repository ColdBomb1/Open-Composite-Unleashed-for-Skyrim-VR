#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#include "../src/AFWCompactCreationDomain.h"
using Microsoft::WRL::ComPtr;
using namespace afw_compact_creation;
static void Check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
static void HR(HRESULT h,const char* why){Check(SUCCEEDED(h),why);}
static Readiness Ready(){return {true,true,true,true,true,true,true};}
static ColorProperties Decode(const std::string& s){
    Check(s.size()==80,"opaque VR color length");ColorProperties p{};
    for(size_t i=0;i<40;++i){const auto piece=s.substr(i*2,2);size_t used=0;const auto v=std::stoul(piece,&used,16);Check(used==2,"bad hex property");p[i]=uint8_t(v);}return p;
}
static std::string Hex(const void* bytes){
    static constexpr char digits[]="0123456789abcdef";auto p=static_cast<const uint8_t*>(bytes);std::string s;
    for(size_t i=0;i<40;++i){s+=digits[p[i]>>4];s+=digits[p[i]&15];}return s;
}
static unsigned PlanFile(const char* input,const char* output){
    // Rows originate from the independent CPU replay of actual native machine
    // instructions. All non-dimension bytes, native pointers and target ordering
    // must survive the creation boundary unchanged.
    std::ifstream in(input);std::ofstream out(output);Check(bool(in)&&bool(out),"open replay fixture");
    unsigned rows=0;std::string mode,hex;uint32_t w=0,h=0,target=0;
    while(in>>mode>>w>>h>>target>>hex){
        Check(mode=="native"||mode=="compact","unknown domain mode");
        auto domain=BeginCreation(w,h,mode=="compact"?Mode::CompactSource:Mode::NativeStereo,Ready());
        auto properties=Decode(hex),before=properties;auto argument=PrepareColor(domain,target,properties);
        Check(argument.action!=Action::Reject&&argument.Pointer(),"creation property shape rejected");
        Check(properties==before,"borrowed native properties modified");
        if(argument.action==Action::Unchanged)Check(argument.Pointer()==properties.data(),"native argument pointer changed");
        else Check(std::memcmp(static_cast<const uint8_t*>(argument.Pointer())+4,properties.data()+4,36)==0,"height/VR tail changed");
        out<<mode<<' '<<w<<' '<<h<<' '<<target<<' '<<Hex(argument.Pointer())<<'\n';++rows;
    }
    Check(in.eof(),"malformed replay fixture");Check(rows>0&&bool(out),"empty/failed replay output");return rows;
}
static unsigned AliasViews(ID3D11Device* d,ID3D11DeviceContext* c,uint32_t width,uint32_t height){
    D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=0;td.ArraySize=1;td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R32_FLOAT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET|D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> parent;HR(d->CreateTexture2D(&td,nullptr,&parent),"parent mip texture");parent->GetDesc(&td);
    unsigned cases=0;
    for(uint32_t mip=0;mip<td.MipLevels;++mip){
        const uint32_t w=std::max(1u,width>>mip),h=std::max(1u,height>>mip);
        ColorProperties a{};std::memcpy(a.data(),&w,4);std::memcpy(a.data()+4,&h,4);std::memcpy(a.data()+16,&mip,4);uint32_t id=49;std::memcpy(a.data()+20,&id,4);
        Check(AliasMatchesParent(a,{id,width,height,td.MipLevels,td.ArraySize,td.SampleDesc.Count}),"odd-grid alias contract rejected");
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=td.Format;sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MostDetailedMip=mip;sd.Texture2D.MipLevels=1;
        D3D11_RENDER_TARGET_VIEW_DESC rd{};rd.Format=td.Format;rd.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;rd.Texture2D.MipSlice=mip;
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};ud.Format=td.Format;ud.ViewDimension=D3D11_UAV_DIMENSION_TEXTURE2D;ud.Texture2D.MipSlice=mip;
        ComPtr<ID3D11ShaderResourceView> srv;ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11UnorderedAccessView> uav;
        HR(d->CreateShaderResourceView(parent.Get(),&sd,&srv),"alias SRV");HR(d->CreateRenderTargetView(parent.Get(),&rd,&rtv),"alias RTV");HR(d->CreateUnorderedAccessView(parent.Get(),&ud,&uav),"alias UAV");
        D3D11_SHADER_RESOURCE_VIEW_DESC gotS{};D3D11_RENDER_TARGET_VIEW_DESC gotR{};D3D11_UNORDERED_ACCESS_VIEW_DESC gotU{};
        srv->GetDesc(&gotS);rtv->GetDesc(&gotR);uav->GetDesc(&gotU);
        Check(gotS.Texture2D.MostDetailedMip==mip&&gotS.Texture2D.MipLevels==1&&gotR.Texture2D.MipSlice==mip&&gotU.Texture2D.MipSlice==mip,"wrong alias view mip");
        for(ID3D11View* v:{static_cast<ID3D11View*>(srv.Get()),static_cast<ID3D11View*>(rtv.Get()),static_cast<ID3D11View*>(uav.Get())}){
            ComPtr<ID3D11Resource> resource;v->GetResource(&resource);Check(resource.Get()==static_cast<ID3D11Resource*>(parent.Get()),"alias acquired an unrelated texture");
        }
        // Read the last small mip through the actual alias's parent subresource.
        // Large source grids need no full-size staging allocation or capture.
        if(mip+1==td.MipLevels){
            const float value=float(mip+1)/32.0f,clear[4]={value,0,0,0};c->ClearRenderTargetView(rtv.Get(),clear);
            D3D11_TEXTURE2D_DESC stage{};stage.Width=w;stage.Height=h;stage.MipLevels=stage.ArraySize=stage.SampleDesc.Count=1;stage.Format=td.Format;stage.Usage=D3D11_USAGE_STAGING;stage.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> read;HR(d->CreateTexture2D(&stage,nullptr,&read),"alias readback staging");c->CopySubresourceRegion(read.Get(),0,0,0,0,parent.Get(),mip,nullptr);
            D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped),"map alias readback");
            const float got=*static_cast<const float*>(mapped.pData);c->Unmap(read.Get(),0);Check(got==value,"alias RTV wrote the wrong subresource");
        }
        ++cases;
    }
    ColorProperties bad{};uint32_t badMip=td.MipLevels,id=49;std::memcpy(bad.data()+16,&badMip,4);std::memcpy(bad.data()+20,&id,4);
    Check(!AliasMatchesParent(bad,{id,width,height,td.MipLevels,1,1}),"absent compact mip accepted");return cases;
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage: CompactCreationTests hardware|warp input.tsv output.tsv");
    const bool hardware=std::string(argv[1])=="hardware";Check(hardware||std::string(argv[1])=="warp","unknown device");
    Check(!BeginCreation(3647,3647,Mode::CompactSource,{}).valid,"unqualified compact allocation accepted");
    Check(!BeginCreation(0,3647,Mode::NativeStereo,{}).valid&&!BeginCreation(UINT32_MAX,3647,Mode::NativeStereo,{}).valid,"bad grid accepted");
    Check(!BeginCreation(3647,3647,static_cast<Mode>(99),Ready()).valid,"unknown creation mode accepted");
    // Removing any single coupled qualification rejects a compact epoch.
    for(unsigned missing=0;missing<7;++missing){Readiness r=Ready();bool* fields[]={&r.nativeCreationVerified,&r.shaderVariantsComplete,&r.cameraAndViewportQualified,&r.featureTargetsAndDispatchQualified,&r.crossEyeAndTemporalOwnershipQualified,&r.independentTargetsAndUIQualified,&r.submissionQualified};*fields[missing]=false;Check(!BeginCreation(3647,3647,Mode::CompactSource,r).valid,"partial readiness accepted");}
    const auto native=BeginCreation(3647,3647,Mode::NativeStereo,{}),compact=BeginCreation(3647,3647,Mode::CompactSource,Ready());
    Check(native.sceneWidth==7294&&compact.sceneWidth==3647&&native.eyeWidth==compact.eyeWidth&&native.eyeHeight==compact.eyeHeight,"physical eye grid changed");
    auto bad=Decode(std::string(80,'0'));Check(PrepareColor(compact,76,bad).action==Action::Reject,"mismatched independent producer accepted");Check(PrepareColor(compact,125,bad).action==Action::Reject,"unknown target index accepted");
    const auto planRows=PlanFile(argv[2],argv[3]);
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"debug device");
    ComPtr<ID3D11InfoQueue> q;HR(d.As(&q),"debug queue");unsigned viewCases=0;
    for(auto grid:std::array<std::array<uint32_t,2>,4>{{{97,53},{53,97},{128,64},{3647,3647}}})
        for(auto mode:{Mode::NativeStereo,Mode::CompactSource}){auto domain=BeginCreation(grid[0],grid[1],mode,Ready());viewCases+=AliasViews(d.Get(),c.Get(),domain.sceneWidth,domain.eyeHeight);}
    c->ClearState();c->Flush();
    for(UINT64 i=0;i<q->GetNumStoredMessages();++i){SIZE_T bytes=0;q->GetMessage(i,nullptr,&bytes);std::vector<char> storage(bytes);auto m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(q->GetMessage(i,m,&bytes),"debug message");if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    std::cout<<"COMPACT CREATION PASS device="<<argv[1]<<" replayRows="<<planRows<<" mipViewCases="<<viewCases<<" opaqueVRTails=1 originalArgumentsWhenUnchanged=1 identicalEyeGrid=1 actualAliasViews=1 aliasPixelReadback=1 noD3DWarnings=1 liveReady=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
