#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactNativeStore.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static std::vector<uint8_t> Pixels(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t,UINT bytes){
 c->ClearState();D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);td.BindFlags=td.MiscFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
 Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"readback");c->CopyResource(staging.Get(),t);D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"map");
 std::vector<uint8_t> result(size_t(td.Width)*td.Height*bytes);for(UINT y=0;y<td.Height;++y)memcpy(result.data()+size_t(y)*td.Width*bytes,static_cast<const uint8_t*>(m.pData)+y*m.RowPitch,size_t(td.Width)*bytes);c->Unmap(staging.Get(),0);return result;
}
static const char* src=R"(
cbuffer Params:register(b0){uint Eye,Width;float Height;uint Unused;};
struct V{float4 p:SV_Position;float3 value:TEXCOORD0;};
#ifdef VSHADER
V main(uint id:SV_VertexID){uint k=id%3;float2 xy=float2((k<<1)&2,k&2);V o;
 o.p=float4(xy*float2(2,-2)+float2(-1,1),.5,1);o.p.x=o.p.x*.5+(Eye?.5:-.5);
 o.value=float3(xy,1.7);return o;}
#else
float4 Value(V i,uint primitive){
 if(Unused){uint n=uint(i.p.x)+uint(i.p.y)*Width*2;
  uint4 k=(n*uint4(73,151,271,379)+uint4(0,7,13,19))%16384;
  uint shift=Unused==1?13:17;uint4 bits=0x35000000u+(k<<shift)+(1u<<(shift-1));
  bits+=uint4(-1,0,1,0);if(Unused==1)bits|=uint4(0,0x80000000u,0,0x80000000u);
  return asfloat(bits);
 }
 return float4(ddx_fine(i.value.x)*100+i.value.x,ddy_fine(i.value.y)*100+i.value.y,i.p.x+primitive*.01,i.p.w);}
#ifdef STORES
RasterizerOrderedTexture2D<float4> O0:register(u0),O1:register(u1),O2:register(u2),O3:register(u3),O4:register(u4),O5:register(u5),O6:register(u6),O7:register(u7);
[earlydepthstencil]
void main(V i,uint primitive:SV_PrimitiveID){uint2 p=uint2(i.p.xy)-uint2(Eye*Width,0);float4 v=Value(i,primitive);
 O0[p]=v;O1[p]=v+.1;O2[p]=v+.2;O3[p]=v+.3;O4[p]=v+.4;O5[p]=v+.5;O6[p]=v+.6;O7[p]=v+.7;}
#else
struct O{float4 a:SV_Target0,b:SV_Target1,c:SV_Target2,d:SV_Target3,e:SV_Target4,f:SV_Target5,g:SV_Target6,h:SV_Target7;};
O main(V i,uint primitive:SV_PrimitiveID){float4 v=Value(i,primitive);O o;o.a=v;o.b=v+.1;o.c=v+.2;o.d=v+.3;o.e=v+.4;o.f=v+.5;o.g=v+.6;o.h=v+.7;return o;}
#endif
#endif
)";
int main(int argc,char** argv)try{
 Check(argc==3||argc==4,"hardware|warp report [scene job]");bool warp=std::string(argv[1])=="warp";Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
 HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"11.0 device");
 Check(d->GetFeatureLevel()==D3D_FEATURE_LEVEL_11_0,"older app feature level");Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug");
 Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"attach query guard before draws");
 Includes inc;auto vc=Compile(inc,src,-1,{{"VSHADER","1"}},"vs_5_0"),pc=Compile(inc,src,-1,{},"ps_5_0"),uc=Compile(inc,src,-1,{{"STORES","1"}},"ps_5_0");
 afw_compact_trial::Bytes code(static_cast<const uint8_t*>(uc->GetBufferPointer()),static_cast<const uint8_t*>(uc->GetBufferPointer())+uc->GetBufferSize());
 Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;HR(d->CreateVertexShader(vc->GetBufferPointer(),vc->GetBufferSize(),nullptr,&vs),"VS");HR(d->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&ps),"PS");
 constexpr UINT w=131,h=31;std::array<Texture,8> full,compactImages;std::array<Ptr<ID3D11RenderTargetView>,8> fullRT,smallRT;
 const DXGI_FORMAT formats[]={DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R10G10B10A2_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R32G32B32A32_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R16_UNORM};
 const UINT bytes[]={4,4,4,4,16,8,4,2};
 for(unsigned i=0;i<8;++i){full[i]=Tex(d.Get(),w*2,h,1,nullptr,formats[i]);compactImages[i]=Tex(d.Get(),w,h,1,nullptr,formats[i]);HR(d->CreateRenderTargetView(full[i].texture.Get(),nullptr,&fullRT[i]),"full RTV");HR(d->CreateRenderTargetView(compactImages[i].texture.Get(),nullptr,&smallRT[i]),"small RTV");}
 D3D11_TEXTURE2D_DESC zd{};zd.Width=w*2;zd.Height=h;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;zd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL;
 Ptr<ID3D11Texture2D> z;Ptr<ID3D11DepthStencilView> depth;HR(d->CreateTexture2D(&zd,nullptr,&z),"depth");HR(d->CreateDepthStencilView(z.Get(),nullptr,&depth),"DSV");
 D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthFunc=D3D11_COMPARISON_EQUAL;Ptr<ID3D11DepthStencilState> ds;HR(d->CreateDepthStencilState(&dd,&ds),"depth state");
 D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;rd.ScissorEnable=TRUE;Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");
 D3D11_BLEND_DESC bd{};for(auto& t:bd.RenderTarget)t.RenderTargetWriteMask=15;Ptr<ID3D11BlendState> blend;HR(d->CreateBlendState(&bd,&blend),"blend");
 D3D11_BUFFER_DESC cbd{};cbd.ByteWidth=16;cbd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&cbd,nullptr,&cb),"cb");
 uint64_t compared=0;UINT rejected=0,valueMode=0;
 auto bind=[&](bool packed,UINT eye){c->ClearState();UINT data[]={eye,w,h,valueMode};c->UpdateSubresource(cb.Get(),0,nullptr,data,0,0);auto b=cb.Get();c->VSSetConstantBuffers(0,1,&b);c->PSSetConstantBuffers(0,1,&b);
  c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  std::array<ID3D11RenderTargetView*,8> r{};for(UINT i=0;i<8;++i)r[i]=packed?fullRT[i].Get():smallRT[i].Get();
  c->OMSetRenderTargets(8,r.data(),packed?depth.Get():nullptr);c->OMSetDepthStencilState(ds.Get(),0);c->OMSetBlendState(blend.Get(),nullptr,UINT_MAX);
  D3D11_VIEWPORT vp{0,0,float(packed?w*2:w),float(h),0,1};D3D11_RECT sc{LONG(packed?eye*w:0),0,LONG(packed?(eye+1)*w:w),LONG(h)};
  c->RSSetViewports(1,&vp);c->RSSetScissorRects(1,&sc);c->RSSetState(raster.Get());
 };
 const JSON command={{"kind",3},{"count",6},{"instances",2},{"start",0},{"firstInstance",0}};
 for(valueMode=0;valueMode<3;++valueMode)for(UINT writeCase=0;writeCase<4;++writeCase){
  bd={};bd.IndependentBlendEnable=writeCase>=2;
  const UINT masks[]={7,3,5,0,9,6,15,1};
  for(UINT i=0;i<8;++i){auto& t=bd.RenderTarget[i];t.RenderTargetWriteMask=writeCase==1?7:writeCase==2?masks[i]:15;
   t.SrcBlend=t.SrcBlendAlpha=D3D11_BLEND_ONE;t.DestBlend=t.DestBlendAlpha=D3D11_BLEND_ZERO;
   t.BlendOp=t.BlendOpAlpha=D3D11_BLEND_OP_ADD;t.BlendEnable=writeCase==3;}
  HR(d->CreateBlendState(&bd,blend.ReleaseAndGetAddressOf()),"case blend");
 for(UINT depthCase=0;depthCase<2;++depthCase)for(UINT eye=0;eye<2;++eye){
  const float clear[4]={-11,-12,-13,-14};for(UINT i=0;i<8;++i){c->ClearRenderTargetView(fullRT[i].Get(),clear);c->ClearRenderTargetView(smallRT[i].Get(),clear);}c->ClearDepthStencilView(depth.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,depthCase?.25f:.5f,17);
  bind(true,eye);c->DrawInstanced(6,1,0,0);
  bind(false,eye);std::string failure;const bool ran=afw_compact_trial::NativeStore::Run(c.Get(),depth.Get(),code,eye,w,h,command,failure);Check(ran,failure.c_str());
  Ptr<ID3D11VertexShader> restoredVS;c->VSGetShader(&restoredVS,nullptr,nullptr);Ptr<ID3D11PixelShader> restoredPS;c->PSGetShader(&restoredPS,nullptr,nullptr);
  Check(restoredVS==vs&&restoredPS==ps,"shader restoration");std::array<ID3D11RenderTargetView*,8> r{};c->OMGetRenderTargets(8,r.data(),nullptr);
  Ptr<ID3D11BlendState> restoredBlend;c->OMGetBlendState(&restoredBlend,nullptr,nullptr);Check(restoredBlend==blend,"blend masks restored");
  for(UINT i=0;i<8;++i){Check(r[i]==smallRT[i].Get(),"MRT restoration");if(r[i])r[i]->Release();}
  D3D11_VIEWPORT vp{};UINT n=1;c->RSGetViewports(&n,&vp);Check(n==1&&vp.Width==w&&vp.TopLeftX==0,"viewport restoration");
  Check(d->GetFeatureLevel()==D3D_FEATURE_LEVEL_11_0,"feature level restored");
  for(UINT i=0;i<8;++i){auto a=Pixels(d.Get(),c.Get(),full[i].texture.Get(),bytes[i]),b=Pixels(d.Get(),c.Get(),compactImages[i].texture.Get(),bytes[i]);
   for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){Check(!memcmp(a.data()+(y*w*2+eye*w+x)*bytes[i],b.data()+(y*w+x)*bytes[i],bytes[i]),"ordered output matches native");++compared;}}
  bind(false,eye);dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;Ptr<ID3D11DepthStencilState> writeDepth;HR(d->CreateDepthStencilState(&dd,&writeDepth),"write state");c->OMSetDepthStencilState(writeDepth.Get(),0);
  Check(!afw_compact_trial::NativeStore::Run(c.Get(),depth.Get(),code,eye,w,h,command,failure)&&failure=="native_store_read_only_depth","write depth rejected");++rejected;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
 }
 }
 bind(false,0);D3D11_BLEND_DESC dependent{};dependent.IndependentBlendEnable=TRUE;
 for(auto& t:dependent.RenderTarget)t.RenderTargetWriteMask=15;
 auto& blended=dependent.RenderTarget[2];blended.BlendEnable=TRUE;blended.SrcBlend=D3D11_BLEND_SRC_ALPHA;
 blended.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;blended.BlendOp=D3D11_BLEND_OP_ADD;
 blended.SrcBlendAlpha=D3D11_BLEND_ONE;blended.DestBlendAlpha=D3D11_BLEND_ZERO;blended.BlendOpAlpha=D3D11_BLEND_OP_ADD;
 Ptr<ID3D11BlendState> bad;HR(d->CreateBlendState(&dependent,&bad),"destination blend");c->OMSetBlendState(bad.Get(),nullptr,UINT_MAX);
 std::string blendFailure;Check(!afw_compact_trial::NativeStore::Run(c.Get(),depth.Get(),code,0,w,h,command,blendFailure)&&blendFailure=="native_store_destination_blend","destination blend rejected");
 UINT actualShaders=0;
 if(argc==4){auto job=JSON::parse(Read(argv[3]));Ptr<ID3D11Device1> d1;Ptr<ID3D11DeviceContext1> c1;HR(d.As(&d1),"device1");HR(c.As(&c1),"context1");
  D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_1;Ptr<ID3DDeviceContextState> state,old;HR(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),nullptr,&state),"shader creation state");c1->SwapDeviceContextState(state.Get(),&old);
  for(const auto& p:job.at("comparisonPrograms"))for(UINT eye=0;eye<2;++eye){auto a=afw_compact_trial::Binary(p.at("cameras").at(eye)),b=afw_compact_trial::Binary(p.at("nativeStores").at(eye));
   Check(afw_compact_trial::NativeStore::Qualified(a,b),"actual material store ABI");Ptr<ID3D11PixelShader> material;HR(d->CreatePixelShader(b.data(),b.size(),nullptr,&material),"actual material shader");++actualShaders;}
  c1->SwapDeviceContextState(old.Get(),nullptr);
 }
 UINT warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<uint8_t> raw(size);auto m=reinterpret_cast<D3D11_MESSAGE*>(raw.data());info->GetMessage(i,m,&size);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
 JSON report={{"passed",warnings==0},{"debugWarnings",warnings},{"comparedPixels",compared},{"actualMaterialShaders",actualShaders},{"conversionMidpointsTested",true},{"mixedOutputFormats",7},{"writeMaskCases",4},{"destinationBlendRejected",true},{"orderedOverlappingTriangles",true},{"depthRejectedPixelsPreserved",true},{"bindingsRestored",true},{"originalFeatureLevelRestored",true},{"rejectedDepthWrites",rejected},{"performanceMeasured",false}};
 std::ofstream(argv[2])<<report.dump(2);Check(warnings==0,"no debug warnings");return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
