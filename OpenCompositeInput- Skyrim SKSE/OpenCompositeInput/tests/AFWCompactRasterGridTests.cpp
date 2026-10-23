#include "AFWCompactFeatureFixture.h"
#include <nlohmann/json.hpp>

// Isolate the raster quad origin from camera, depth, material and noise bugs.
// Same logical pixels/viewport size in all cases; only the physical X origin
// differs. This fixture does not change the runtime texture layout.
static const char* source=R"(
#ifdef VSHADER
float4 main(uint id:SV_VertexID):SV_Position {
 float2 p=float2((id<<1)&2,id&2);return float4(p*float2(2,-2)+float2(-1,1),0,1);
}
#else
cbuffer Probe:register(b0){float Origin;};
float4 main(float4 p:SV_Position):SV_Target {
 float2 local=p.xy-float2(Origin,0);
 float value=frac(local.x*local.x*.001+local.y*local.y*.003);
 return float4(ddx_fine(value),ddy_fine(value),ddx_coarse(value),fwidth(value));
}
#endif
)";
int main(int argc,char** argv)try{
 Check(argc==3,"hardware|warp report");const bool warp=std::string(argv[1])=="warp";
 Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
 HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
  D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
 Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");Includes inc;
 auto vc=Compile(inc,source,-1,{{"VSHADER","1"}},"vs_5_0"),pc=Compile(inc,source,-1,{},"ps_5_0");
 Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
 HR(d->CreateVertexShader(vc->GetBufferPointer(),vc->GetBufferSize(),nullptr,&vs),"VS");
 HR(d->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&ps),"PS");
 D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
 Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");
 constexpr unsigned height=17;nlohmann::json rows=nlohmann::json::array();
 for(unsigned width:{97u,98u,3647u,3648u})for(unsigned eye=0;eye<2;++eye){
  auto run=[&](unsigned storage,unsigned origin){
   auto out=Tex(d.Get(),storage,height,1);Ptr<ID3D11RenderTargetView> rt;
   HR(d->CreateRenderTargetView(out.texture.Get(),nullptr,&rt),"RTV");
   const float clear[4]{};c->ClearRenderTargetView(rt.Get(),clear);
   const F4 data{float(origin),0,0,0};D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
   D3D11_SUBRESOURCE_DATA init{&data};Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&init,&cb),"CB");
   auto r=rt.Get();auto b=cb.Get();c->OMSetRenderTargets(1,&r,nullptr);c->PSSetConstantBuffers(0,1,&b);
   c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->RSSetState(raster.Get());
   c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   const D3D11_VIEWPORT vp{float(origin),0,float(width),float(height),0,1};c->RSSetViewports(1,&vp);c->Draw(3,0);
   auto pixels=Readback(d.Get(),c.Get(),out);std::vector<F4> selected;
   for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)selected.push_back(pixels[y*storage+origin+x]);
   return selected;
  };
  const unsigned phase=(eye*width)&1u;
  auto native=run(width*2,eye*width),zero=run(width,0),aligned=run(width+phase,phase);
  unsigned zeroDiff=0,alignedDiff=0;
  for(size_t i=0;i<native.size();++i){zeroDiff+=memcmp(&native[i],&zero[i],sizeof(F4))!=0;alignedDiff+=memcmp(&native[i],&aligned[i],sizeof(F4))!=0;}
  Check(alignedDiff==0,"phase-preserving raster matches native derivatives");
  Check(phase?zeroDiff>0:zeroDiff==0,"origin-zero odd-width negative control");
  rows.push_back({{"width",width},{"eye",eye},{"nativeOrigin",eye*width},{"matchedOrigin",phase},
   {"pixels",width*height},{"originZeroMismatches",zeroDiff},{"phaseMatchedMismatches",alignedDiff}});
 }
 unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);
  std::vector<uint8_t> bytes(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&n);
  if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
 Check(warnings==0,"debug warnings");std::ofstream out(argv[2]);
 out<<nlohmann::json({{"passed",true},{"device",warp?"warp":"hardware"},{"debugWarnings",warnings},
  {"runtimeLayoutChanged",false},{"gameResidualCauseProven",false},{"reports",rows}}).dump(2);
 std::cout<<"raster grid probe passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
