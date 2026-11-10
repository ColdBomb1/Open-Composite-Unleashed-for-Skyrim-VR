#include "AFWCompactFeatureFixture.h"
#include "../src/AFWDirectStereoManifest.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePlayerMask.h"
#include <limits>
using JSON=nlohmann::json;
namespace fw=afw_finished_world;
namespace fp=afw_finished_player;
static fw::Plane Image(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,UINT bpp,const void* bytes=nullptr){
    fw::Plane p;D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.Format=format;
    td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    D3D11_SUBRESOURCE_DATA data{bytes,w*bpp};HR(d->CreateTexture2D(&td,bytes?&data:nullptr,&p.texture),"test image");
    HR(d->CreateShaderResourceView(p.texture.Get(),nullptr,&p.srv),"test SRV");HR(d->CreateUnorderedAccessView(p.texture.Get(),nullptr,&p.uav),"test UAV");return p;
}
static std::vector<uint8_t> Pixels(ID3D11Device* d,ID3D11DeviceContext* c,const fw::Plane& image,UINT bpp){
    D3D11_TEXTURE2D_DESC td{};image.texture->GetDesc(&td);td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> copy;HR(d->CreateTexture2D(&td,nullptr,&copy),"test readback");c->CopyResource(copy.Get(),image.texture.Get());
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(copy.Get(),0,D3D11_MAP_READ,0,&m),"test map");std::vector<uint8_t> out(size_t(td.Width)*td.Height*bpp);
    for(UINT y=0;y<td.Height;++y)memcpy(out.data()+size_t(y)*td.Width*bpp,static_cast<const uint8_t*>(m.pData)+y*m.RowPitch,td.Width*bpp);
    c->Unmap(copy.Get(),0);return out;
}
template<class T> static Ptr<ID3D11Buffer> Constant(ID3D11Device* d,const T& data){
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(T);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA initial{&data};
    Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&initial,&b),"test constants");return b;
}
static JSON VisibilityCases(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& root){
    // Execute the production rejection function on a full target image. The
    // asymmetric real-eye boundary projects well inside the target (x=.78).
    const auto source=Read(root/"mesh.hlsl")+Read(root/"gather.hlsl")+R"(
      [numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){
        if(any(p.xy>=dimensions))return;
        gatherAudit[p.xy]=CurrentAllowsHistory((float2(p.xy)+.5)/dimensions,.5)?1:0;
      })";
    Includes inc;std::array<Ptr<ID3D11ComputeShader>,2> shaders;
    for(UINT fix=0;fix<2;++fix){std::vector<D3D_SHADER_MACRO> macros{{"AFW_WORLD_PHASE","1"},{"AFW_HISTORY_PRIMARY","1"}};
        if(fix)macros.push_back({"AFW_CURRENT_BORDER_VISIBILITY","1"});auto code=Compile(inc,source,-1,macros);
        HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shaders[fix]),"visibility shader");}
    constexpr UINT W=200,H=100,N=W*H,guard=2;
    fw::Parameters params;params.width=W;params.height=H;params.sourceWidth=120;params.sourceHeight=80;params.border=1;params.sourceInfinity=1;
    fw::Visibility v;v.width=W;v.height=H;v.nearZ=1;v.farZ=100;v.enabled=1;v.padding=1|(guard<<8);
    for(UINT i=0;i<4;++i)v.targetViewToRealView[i*5]=v.currentCameraToPrevious[i*5]=1;
    const float target[]{-1,1,-1,1},real[]{-1,.56f,-1,1};std::copy_n(target,4,v.target);std::copy_n(real,4,v.source);
    auto cb=Constant(d,params),vb=Constant(d,v);auto out=Image(d,W,H,DXGI_FORMAT_R32_UINT,4);
    UINT cases=0,recovered=0,interiorReject=0;
    for(UINT mode=0;mode<5;++mode)for(UINT side=0;side<4;++side){
        std::vector<float> depth(N,.5f);std::vector<std::array<float,2>> motion(N);std::vector<uint8_t> player(N);
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){const UINT p=y*W+x;
            const bool edge=side==0?x<guard:side==1?x>=W-guard:side==2?y<guard:y>=H-guard;
            const bool middle=x>=W/3&&x<2*W/3&&y>=H/3&&y<2*H/3;
            if(edge||middle){if(mode==0)depth[p]=1;else if(mode==1)motion[p][0]=.1f;
                else if(mode==2)motion[p][0]=std::numeric_limits<float>::quiet_NaN();else if(mode==3)player[p]=1;else depth[p]=.1f;}
        }
        auto dep=Image(d,W,H,DXGI_FORMAT_R32_FLOAT,4,depth.data());auto mv=Image(d,W,H,DXGI_FORMAT_R32G32_FLOAT,8,motion.data());
        auto mask=Image(d,W,H,DXGI_FORMAT_R8_UINT,1,player.data());std::array<std::vector<uint8_t>,2> result;
        for(UINT fix=0;fix<2;++fix){c->ClearState();ID3D11ShaderResourceView* inputs[]{dep.srv.Get(),mv.srv.Get(),mask.srv.Get()};
            c->CSSetShaderResources(11,3,inputs);c->CSSetConstantBuffers(0,1,cb.GetAddressOf());c->CSSetConstantBuffers(3,1,vb.GetAddressOf());
            c->CSSetUnorderedAccessViews(0,1,out.uav.GetAddressOf(),nullptr);c->CSSetShader(shaders[fix].Get(),nullptr,0);c->Dispatch((W+7)/8,(H+7)/8,1);c->ClearState();result[fix]=Pixels(d,c,out,4);}
        UINT changed=0;
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){const UINT p=y*W+x;
            const bool old=result[0][p*4]!=0,now=result[1][p*4]!=0;
            const float rx=(float(x)+.5f)/W*2/1.56f*W-.5f,ry=float(y);
            const int bx=int(std::floor(rx)),by=int(std::floor(ry));
            // Include the 4x4 planar fallback footprint and allow floating
            // point rounding of projections exactly on a source pixel center.
            const bool footprintInterior=bx>int(guard)&&bx+2<int(W-guard)&&by>int(guard)&&by+2<int(H-guard);
            if(footprintInterior)Check(old==now,"interior motion/depth/player rejection unchanged");
            if(!now&&footprintInterior)++interiorReject;
            if(now&&!old){++changed;++recovered;Check(!footprintInterior,"only excluded borders recover history");}
            Check(!old||now,"valid history not newly rejected");
        }
        Check(mode==4||changed>0,"old border rejection reproduced and corrected");++cases;
    }
    Check(interiorReject>1000&&recovered>100,"rejection and recovery exercised");
    return {{"cases",cases},{"recoveredHistoryPixels",recovered},{"unchangedInteriorRejections",interiorReject},{"asymmetricBoundary",.78},{"currentAndHistoryGridDiffer",true}};
}
static JSON PlayerCases(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& manifest){
    constexpr UINT W=64,H=64,N=W*H;
    std::array<std::vector<uint8_t>,4> code;for(UINT i=0;i<4;++i)code[i]=afw_direct::VerifiedFile(manifest.at("player").at(i));
    auto background=afw_direct::VerifiedFile(manifest.at("background"));
    fp::Programs programs{{code[0].data(),code[0].size()},{code[2].data(),code[2].size()},{code[3].data(),code[3].size()},{background.data(),background.size()}};
    programs.depthRanges=true;fp::Player player;Check(player.Prepare(d,programs,W,H,W,H),"mixed-depth player prepare");
    fp::Mask mask;Check(mask.Prepare(d,programs.vertex,{code[1].data(),code[1].size()},W,H),"mixed-depth mask prepare");
    struct Vertex{F4 current,previous;};std::vector<Vertex> vertices;
    for(UINT side=0;side<2;++side){const float x0=side?.1f:-.9f,x1=side?.9f:-.1f;
        for(F4 v:std::array<F4,6>{{{x0,-.8f,.5f,1},{x0,.8f,.5f,1},{x1,.8f,.5f,1},{x0,-.8f,.5f,1},{x1,.8f,.5f,1},{x1,-.8f,.5f,1}}})vertices.push_back({v,v});}
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(vertices.size()*sizeof(Vertex));bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;D3D11_SUBRESOURCE_DATA data{vertices.data()};
    Ptr<ID3D11Buffer> vb;HR(d->CreateBuffer(&bd,&data,&vb),"mixed-depth geometry");D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"mixed-depth raster");
    std::array<fp::Draw,2> draws{{{vb.Get(),raster.Get(),0,6,0,1,1},{vb.Get(),raster.Get(),6*32,6,0,.1f,2}}};
    fp::Projection projection;fp::ColorParameters params;for(UINT i=0;i<4;++i){projection.values[i*5]=1;params.values[i*5]=params.values[16+i*5]=1;}
    params.values[36]=params.values[37]=1;params.values[38]=.002f;params.width=W;params.height=H;params.depthRange={0,1,0,1};
    fp::Crop crop{0,0,W,H,W,0,0,1};fp::DepthRanges ranges{};ranges[0]={0,1,0,0};ranges[1]={0,.1f,0,0};
    std::vector<float> depths(N);std::vector<UINT> colors(N),worldColor(N,0xff303030);std::vector<float> worldDepth(N,.99f);std::vector<uint8_t> emptyMask(N);
    for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){depths[y*W+x]=x<W/2?.5f:.05f;colors[y*W+x]=x<W/2?0xff0000ff:0xff00ff00;}
    auto dep=Image(d,W,H,DXGI_FORMAT_R32_FLOAT,4,depths.data()),col=Image(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,4,colors.data());
    auto empty=Image(d,W,H,DXGI_FORMAT_R8_UINT,1,emptyMask.data()),wc=Image(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,4,worldColor.data()),wd=Image(d,W,H,DXGI_FORMAT_R32_FLOAT,4,worldDepth.data());
    Check(mask.Execute(projection,draws.data(),2,dep.srv.Get()),mask.Failure());const auto marked=Pixels(d,c,*mask.Image(),1);
    Check(marked[32*W+16]==1&&marked[32*W+48]==2,"mask keeps each visible surface depth-range identity");
    fw::Images current{dep.srv.Get(),col.srv.Get(),mask.Image()->srv.Get()},old=current;
    UINT checked=0;
    auto verify=[&](UINT alpha,bool expected){const auto result=Pixels(d,c,*player.PlayerColor(),4);const auto z=Pixels(d,c,*player.PlayerDepth(),4);
        for(UINT y=16;y<48;++y)for(UINT x:{16u,48u}){const size_t p=(y*W+x)*4;UINT rgba=0;memcpy(&rgba,result.data()+p,4);
            if(expected)Check(rgba==((colors[y*W+x]&0x00ffffffu)|(alpha<<24)),"both player surfaces recover correct source color");
            else Check(rgba==0,"invalid historical range cannot supply color");float value;memcpy(&value,z.data()+p,4);Near(value,x<W/2?draws[1].maxDepth*.5f+draws[1].minDepth*.5f:draws[0].maxDepth*.5f+draws[0].minDepth*.5f,"target raster depth");++checked;}};
    // Reorder the current draws; old mask IDs/table must keep their old meaning.
    std::swap(draws[0],draws[1]);
    Check(player.Execute(projection,params,crop,draws.data(),2,current,nullptr,wc.srv.Get(),wd.srv.Get(),nullptr,nullptr,nullptr,&ranges),player.Failure());verify(255,true);
    params.history=1;current.mask=empty.srv.Get();
    // Historical raw depth ranges now differ from the current frame's ranges.
    draws[0].minDepth=.2f;draws[0].maxDepth=.4f;draws[1].maxDepth=.8f;
    Check(player.Execute(projection,params,crop,draws.data(),2,current,&old,wc.srv.Get(),wd.srv.Get(),nullptr,nullptr,nullptr,&ranges),player.Failure());verify(128,true);
    auto wrong=ranges;std::swap(wrong[0],wrong[1]);
    Check(player.Execute(projection,params,crop,draws.data(),2,current,&old,wc.srv.Get(),wd.srv.Get(),nullptr,nullptr,nullptr,&wrong),player.Failure());verify(0,false);
    ranges={};Check(player.Execute(projection,params,crop,draws.data(),2,current,&old,wc.srv.Get(),wd.srv.Get(),nullptr,nullptr,nullptr,&ranges),player.Failure());verify(0,false);
    auto invalid=draws;invalid[0].rangeIndex=49;Check(!mask.Execute(projection,invalid.data(),2,dep.srv.Get()),"out-of-table ID refused");
    return {{"colorAndDepthPixels",checked},{"simultaneousRanges",2},{"changedDrawOrder",true},{"changedCurrentRange",true},{"invalidHistoryRefused",true}};
}
int main(int argc,char** argv)try{
    Check(argc==5,"hardware|warp warp-programs.json shader-source report.json");Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug");JSON report;
    report["visibility"]=VisibilityCases(d.Get(),c.Get(),argv[3]);report["player"]=PlayerCases(d.Get(),c.Get(),JSON::parse(Read(argv[2])));c->ClearState();
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<uint8_t> bytes(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&n);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    report["debugWarnings"]=0;report["passed"]=true;std::ofstream(argv[4])<<report.dump(2);std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
