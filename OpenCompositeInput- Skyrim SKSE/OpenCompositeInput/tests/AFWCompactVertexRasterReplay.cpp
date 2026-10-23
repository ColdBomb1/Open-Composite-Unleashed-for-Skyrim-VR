#include "AFWCompactFeatureFixture.h"
#include <nlohmann/json.hpp>
#include <bit>
#include <sstream>
#include <d3d11_3.h>

// Offline diagnostic: feed captured post-VS triangles back into the rasterizer.
// This deliberately excludes material resources, app shaders and scene depth.
// It tests translation of raster coordinates, not full scene correctness.
using JSON=nlohmann::json;
static constexpr float Clear=-3.402823466e38f;
static const char* reducer=R"(
Texture2D<float4> A:register(t0),B:register(t1);
cbuffer Compare:register(b0){uint Width,Height,AX,BX;};
struct Result {uint covered,common,pixels,components,coverage,nonfinite,maxUlp,error,minX,minY,maxX,maxY;};
RWStructuredBuffer<Result> Output:register(u0);
groupshared uint S[12][256];
uint ordered(float v){uint x=asuint(v);return (x&0x80000000u)?~x:x|0x80000000u;}
[numthreads(16,16,1)]void main(uint3 p:SV_DispatchThreadID,uint t:SV_GroupIndex,uint3 g:SV_GroupID){
 uint covered=0,common=0,diff=0,components=0,coverage=0,nf=0,ulp=0,error=0;
 if(p.x<Width&&p.y<Height){
  float4 a=A.Load(int3(p.xy+uint2(AX,0),0)),b=B.Load(int3(p.xy+uint2(BX,0),0));
  bool ca=any(asuint(a)!=0xff7fffffu),cb=any(asuint(b)!=0xff7fffffu);
  covered=ca;common=ca&&cb;coverage=ca!=cb;diff=any(asuint(a)!=asuint(b));
  if(common){[unroll]for(uint k=0;k<4;++k){
   components+=asuint(a[k])!=asuint(b[k]);
   if(!isfinite(a[k])||!isfinite(b[k]))++nf;
   else {error=max(error,asuint(abs(a[k]-b[k])));uint oa=ordered(a[k]),ob=ordered(b[k]);ulp=max(ulp,max(oa,ob)-min(oa,ob));}
  }}
 }
 S[0][t]=covered;S[1][t]=common;S[2][t]=diff;S[3][t]=components;S[4][t]=coverage;S[5][t]=nf;
 S[6][t]=ulp;S[7][t]=error;S[8][t]=diff?p.x:0xffffffffu;S[9][t]=diff?p.y:0xffffffffu;
 S[10][t]=diff?p.x:0;S[11][t]=diff?p.y:0;
 GroupMemoryBarrierWithGroupSync();
 for(uint n=128;n;n>>=1){if(t<n){[unroll]for(uint i=0;i<6;++i)S[i][t]+=S[i][t+n];
  S[6][t]=max(S[6][t],S[6][t+n]);S[7][t]=max(S[7][t],S[7][t+n]);
  S[8][t]=min(S[8][t],S[8][t+n]);S[9][t]=min(S[9][t],S[9][t+n]);
  S[10][t]=max(S[10][t],S[10][t+n]);S[11][t]=max(S[11][t],S[11][t+n]);}GroupMemoryBarrierWithGroupSync();}
 if(!t){Result r={S[0][0],S[1][0],S[2][0],S[3][0],S[4][0],S[5][0],S[6][0],S[7][0],S[8][0],S[9][0],S[10][0],S[11][0]};Output[g.y*((Width+15)/16)+g.x]=r;}
})";
struct Row{uint32_t covered,common,pixels,components,coverage,nonfinite,maxUlp,error,minX,minY,maxX,maxY;};
struct Compare {
 Ptr<ID3D11ComputeShader> shader;Ptr<ID3D11Buffer> result,staging,constants;Ptr<ID3D11UnorderedAccessView> uav;
 unsigned w,h,count;
 Compare(ID3D11Device* d,Includes& inc,unsigned width,unsigned height):w(width),h(height),count(((w+15)/16)*((h+15)/16)){
  auto code=Compile(inc,reducer,-1,{});HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader),"compare shader");
  D3D11_BUFFER_DESC bd{};bd.ByteWidth=count*sizeof(Row);bd.StructureByteStride=sizeof(Row);bd.BindFlags=D3D11_BIND_UNORDERED_ACCESS;bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
  HR(d->CreateBuffer(&bd,nullptr,&result),"compare result");D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};uv.Format=DXGI_FORMAT_UNKNOWN;uv.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;uv.Buffer.NumElements=count;
  HR(d->CreateUnorderedAccessView(result.Get(),&uv,&uav),"compare UAV");bd.BindFlags=bd.MiscFlags=bd.StructureByteStride=0;bd.Usage=D3D11_USAGE_STAGING;bd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
  HR(d->CreateBuffer(&bd,nullptr,&staging),"compare staging");bd={};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;HR(d->CreateBuffer(&bd,nullptr,&constants),"compare constants");
 }
 JSON Run(ID3D11DeviceContext* c,Texture& a,unsigned ax,Texture& b,unsigned bx){
  c->ClearState();uint32_t cb[4]={w,h,ax,bx};c->UpdateSubresource(constants.Get(),0,nullptr,cb,0,0);auto constant=constants.Get();c->CSSetConstantBuffers(0,1,&constant);
  ID3D11ShaderResourceView* srvs[]={a.srv.Get(),b.srv.Get()};c->CSSetShaderResources(0,2,srvs);auto u=uav.Get();c->CSSetUnorderedAccessViews(0,1,&u,nullptr);c->CSSetShader(shader.Get(),nullptr,0);c->Dispatch((w+15)/16,(h+15)/16,1);c->ClearState();
  c->CopyResource(staging.Get(),result.Get());D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map),"map compare");
  uint64_t sums[6]{};uint32_t maxUlp=0,error=0,minX=UINT_MAX,minY=UINT_MAX,maxX=0,maxY=0;auto rows=static_cast<const Row*>(map.pData);
  for(unsigned i=0;i<count;++i){const auto& r=rows[i];const uint32_t* q=&r.covered;for(unsigned k=0;k<6;++k)sums[k]+=q[k];maxUlp=std::max(maxUlp,r.maxUlp);error=std::max(error,r.error);minX=std::min(minX,r.minX);minY=std::min(minY,r.minY);maxX=std::max(maxX,r.maxX);maxY=std::max(maxY,r.maxY);}
  c->Unmap(staging.Get(),0);return {{"covered",sums[0]},{"common",sums[1]},{"changedPixels",sums[2]},{"changedComponents",sums[3]},{"coverageDifferences",sums[4]},{"nonfiniteComponents",sums[5]},
   {"maxUlp",maxUlp},{"maxAbsoluteError",std::bit_cast<float>(error)},{"bounds",sums[2]?JSON::array({minX,minY,maxX,maxY}):JSON()}};
 }
};
static Ptr<ID3D11Buffer> Buffer(ID3D11Device* d,const std::string& data){
 D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(data.size());bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;D3D11_SUBRESOURCE_DATA initial{data.data()};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&initial,&b),"vertices");return b;
}
int main(int argc,char** argv)try{
 Check(argc==4||argc==5,"usage: hardware|warp vertex-transport-report.json output.json [strategy]");const bool warp=std::string(argv[1])=="warp";
 const std::string strategy=argc==5?argv[4]:"translatedViewport";
 Check(strategy=="translatedViewport"||strategy=="monoViewport"||strategy=="translatedClip"||strategy=="centroid"||strategy=="snapped"||strategy=="sample"||strategy=="originSweep"||strategy=="nativeUav"||strategy=="nativeRov"||strategy=="nativeRovState","known replay strategy");
 const bool rov=strategy=="nativeRov"||strategy=="nativeRovState";
 auto capture=JSON::parse(Read(argv[2]));Check(capture.at("complete").get<bool>(),"complete captured streams");
 const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};D3D_FEATURE_LEVEL level{};
 Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,strategy=="nativeRovState"?nullptr:levels,strategy=="nativeRovState"?0:2,D3D11_SDK_VERSION,&d,&level,&c),"device");
 Ptr<ID3DDeviceContextState> state,previous;Ptr<ID3D11DeviceContext1> context1;
 if(strategy=="nativeRovState"){
  Ptr<ID3D11Device1> device1;HR(d.As(&device1),"device1");HR(c.As(&context1),"context1");D3D_FEATURE_LEVEL actual{};
  HR(device1->CreateDeviceContextState(0,levels,2,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),&actual,&state),"11.1 context state");
  context1->SwapDeviceContextState(state.Get(),&previous);std::cout<<"created level "<<unsigned(level)<<" state level "<<unsigned(actual)<<'\n';
 }
 Ptr<IDXGIDevice> dxgi;HR(d.As(&dxgi),"DXGI device");Ptr<IDXGIAdapter> adapter;HR(dxgi->GetAdapter(&adapter),"adapter");DXGI_ADAPTER_DESC desc{};HR(adapter->GetDesc(&desc),"adapter description");
 std::wcout<<desc.Description<<L" feature level "<<unsigned(level)<<L'\n'<<std::flush;
 Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug queue");Includes inc;
 constexpr unsigned w=3647,h=3647;Compare compare(d.Get(),inc,w,h);JSON reports=JSON::array();
 auto native=Tex(d.Get(),w*2,h,1),compact=Tex(d.Get(),strategy=="originSweep"?w*2:w+1,h,1);Ptr<ID3D11RenderTargetView> nativeRT,compactRT;
 HR(d->CreateRenderTargetView(native.texture.Get(),nullptr,&nativeRT),"native RTV");HR(d->CreateRenderTargetView(compact.texture.Get(),nullptr,&compactRT),"compact RTV");
 D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");
 Ptr<ID3D11Buffer> params;D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;HR(d->CreateBuffer(&bd,nullptr,&params),"parameters");
 for(auto& item:capture.at("captures")){
  const auto& captured=item.at("capture");const auto& fields=captured.at("outputs");const unsigned stride=captured.at("recordStride"),n=captured.at("verticesPerInstance");
  Check(captured.at("nativeInstances")==2&&captured.at("topology")==4,"paired triangle-list capture");
  std::string declarations="struct V {",input="struct I {",vsBody="V main(I i){V o;",cases;
  std::vector<std::string> names;std::vector<D3D11_INPUT_ELEMENT_DESC> elements;names.reserve(fields.size());
  for(unsigned j=0;j<fields.size();++j){const auto& f=fields[j];Check(f.at("componentType")==3,"float captured fields");unsigned words=f.at("words");
   std::string type="float"+(words>1?std::to_string(words):"");std::string value="v"+std::to_string(j);std::string semantic=f.at("semantic");semantic+=std::to_string(f.at("index").get<unsigned>());
   declarations+=type+" "+value+":"+semantic+";";input+=type+" "+value+":ATTR"+std::to_string(j)+";";vsBody+="o."+value+"=i."+value+";";
   // Build a four-component output without altering any captured component.
   cases+="case "+std::to_string(j)+":v=";
   std::string padding;for(unsigned k=words;k<4;++k)padding+=",0";
   std::string attribute="i."+value;
   if(f.at("systemValue")==0&&strategy=="centroid")attribute="(CoordinateOffset!=0?EvaluateAttributeCentroid(i."+value+"):i."+value+")";
   if(f.at("systemValue")==0&&strategy=="snapped")attribute="(CoordinateOffset!=0?EvaluateAttributeSnapped(i."+value+",int2(0,0)):i."+value+")";
   if(f.at("systemValue")==0&&strategy=="sample")attribute="(CoordinateOffset!=0?EvaluateAttributeAtSample(i."+value+",0):i."+value+")";
   cases+=words==4?attribute:"float4("+attribute+padding+")";
   cases+=";break;";names.push_back("ATTR");
   const DXGI_FORMAT formats[]={DXGI_FORMAT_UNKNOWN,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R32G32_FLOAT,DXGI_FORMAT_R32G32B32_FLOAT,DXGI_FORMAT_R32G32B32A32_FLOAT};
   elements.push_back({names.back().c_str(),j,formats[words],0,f.at("wordOffset").get<unsigned>()*4,D3D11_INPUT_PER_VERTEX_DATA,0});
  }
  declarations+="};";input+="};";
  const std::string cbSource="cbuffer Probe:register(b0){uint Field,Mode;float CoordinateOffset;uint Eye;};";
  if(strategy=="monoViewport")vsBody+="if(CoordinateOffset!=0)o.v0.x=o.v0.x*2-o.v0.w;";
  if(strategy=="translatedClip")vsBody+="if(CoordinateOffset!=0)o.v0.x-=CoordinateOffset/3647.0*o.v0.w;";
  vsBody+="return o;}";
 const std::string psFunction="float4 Evaluate(V i){float4 v=0;switch(Field){"+cases+"}if(Field==0)v.x+=CoordinateOffset;if(Mode==1)return ddx_fine(v);if(Mode==2)return ddy_fine(v);return v;}";
 const std::string psBody=cbSource+psFunction+"float4 main(V i):SV_Target{return Evaluate(i);}";
  auto vc=Compile(inc,declarations+input+cbSource+vsBody,-1,{},"vs_5_0"),pc=Compile(inc,declarations+psBody,-1,{},"ps_5_0");
  Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps,uavPS;Ptr<ID3D11InputLayout> layout;
  HR(d->CreateVertexShader(vc->GetBufferPointer(),vc->GetBufferSize(),nullptr,&vs),"passthrough VS");HR(d->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&ps),"probe PS");
  if(strategy=="nativeUav"||rov){
   if(rov){D3D11_FEATURE_DATA_D3D11_OPTIONS2 caps{};HR(d->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2,&caps,sizeof(caps)),"ROV feature query");Check(caps.ROVsSupported,"ordered raster stores supported");}
   auto uc=Compile(inc,declarations+cbSource+psFunction+(rov?"RasterizerOrderedTexture2D":"RWTexture2D")+"<float4> Output:register(u0);void main(V i){Output[uint2(i.v0.xy)-uint2(Eye*3647,0)]=Evaluate(i);}",-1,{},"ps_5_0");
   HR(d->CreatePixelShader(uc->GetBufferPointer(),uc->GetBufferSize(),nullptr,&uavPS),"UAV PS");
  }
  HR(d->CreateInputLayout(elements.data(),UINT(elements.size()),vc->GetBufferPointer(),vc->GetBufferSize(),&layout),"stream layout");
  std::array<std::string,3> bytes;std::array<Ptr<ID3D11Buffer>,3> vertices;
  for(auto& f:item.at("verifiedFiles")){auto label=f.at("label").get<std::string>();unsigned k=label=="native"?0:label=="left"?1:2;bytes[k]=Read(f.at("savedPath").get<std::string>());vertices[k]=Buffer(d.Get(),bytes[k]);}
  Check(bytes[0].size()==size_t(n)*2*stride&&bytes[1].size()==size_t(n)*stride&&bytes[2].size()==size_t(n)*stride,"stream sizes");
  for(unsigned eye=0;eye<2;++eye)Check(memcmp(bytes[0].data()+size_t(eye)*n*stride,bytes[eye+1].data(),size_t(n)*stride)==0,"actual matching vertices");
  auto draw=[&](bool packed,unsigned eye,unsigned origin,unsigned field,unsigned mode,bool useNativeVertices){
   const bool useUav=!packed&&(strategy=="nativeUav"||rov);
   c->ClearState();auto rt=packed?nativeRT.Get():compactRT.Get();const float clear[]={Clear,Clear,Clear,Clear};c->ClearRenderTargetView(rt,clear);
   if(useUav){auto u=compact.uavs[0].Get();c->OMSetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,1,&u,nullptr);}
   else c->OMSetRenderTargets(1,&rt,nullptr);
   struct Params{unsigned field,mode;float offset;unsigned eye;};Params data{field,mode,packed||useUav?0.f:float(eye*w)-float(origin),eye};c->UpdateSubresource(params.Get(),0,nullptr,&data,0,0);auto cb=params.Get();c->PSSetConstantBuffers(0,1,&cb);c->VSSetConstantBuffers(0,1,&cb);
   auto vb=vertices[packed||useNativeVertices?0:eye+1].Get();UINT offset=(packed||useNativeVertices)?eye*n*stride:0;
   c->IASetVertexBuffers(0,1,&vb,&stride,&offset);c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(useUav?uavPS.Get():ps.Get(),nullptr,0);c->RSSetState(raster.Get());
   D3D11_VIEWPORT vp{packed?0.f:float(origin)-float(eye*w),0,float(w*2),float(h),0,0.9999979734420776f};
   if(!packed&&eye&&strategy=="monoViewport"){vp.TopLeftX=float(origin);vp.Width=float(w);}
   if(!packed&&eye&&strategy=="translatedClip")vp.TopLeftX=0;
   if(useUav){vp.TopLeftX=0;D3D11_RASTERIZER_DESC desc=rd;desc.ScissorEnable=TRUE;Ptr<ID3D11RasterizerState> scissored;HR(d->CreateRasterizerState(&desc,&scissored),"UAV scissor raster");c->RSSetState(scissored.Get());D3D11_RECT sc{LONG(eye*w),0,LONG((eye+1)*w),LONG(h)};c->RSSetScissorRects(1,&sc);}
   c->RSSetViewports(1,&vp);c->Draw(n,0);c->ClearState();
  };
  for(unsigned eye=0;eye<2;++eye)for(unsigned field=0;field<fields.size();++field){
   // Clip/cull affect primitive coverage; they are not PS attributes on D3D11.
   if(fields[field].at("systemValue")==2||fields[field].at("systemValue")==3)continue;
   for(unsigned mode=0;mode<3;++mode){
    draw(true,eye,0,field,mode,false);
    std::vector<unsigned> origins=strategy=="originSweep"?std::vector<unsigned>{0,1,3,7,15,31,63,575,1599,w}:strategy=="nativeUav"||rov?std::vector<unsigned>{0}:std::vector<unsigned>{0,(eye*w)&1u,(eye*w)&1u};
    for(unsigned trial=0;trial<origins.size();++trial){unsigned origin=origins[trial];draw(false,eye,origin,field,mode,strategy!="originSweep"&&trial==2);
     JSON result=compare.Run(c.Get(),native,eye*w,compact,origin);result.update({{"strategy",strategy},{"eye",eye},{"field",fields[field].at("semantic").get<std::string>()+std::to_string(fields[field].at("index").get<unsigned>())},
      {"origin",origin},{"mode",mode==0?"value":mode==1?"ddx_fine":"ddy_fine"},{"trial",strategy=="originSweep"?"originSweep":trial==0?"unaligned":trial==1?"phaseAligned":"phaseAlignedNativeVertices"},{"ps",item.at("ps")}});
     Check(result.at("nonfiniteComponents")==0,"finite covered output");reports.push_back(result);
    }
   }
  }
  std::cout<<item.at("ps").get<std::string>().substr(0,12)<<" raster replay complete\n"<<std::flush;
 }
 if(previous){c->ClearState();context1->SwapDeviceContextState(previous.Get(),nullptr);}
 unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<uint8_t> data(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
 JSON report={{"complete",true},{"strategy",strategy},{"device",warp?"warp":"hardware"},{"debugWarnings",warnings},{"width",w},{"height",h},{"depthTest",false},{"cullMode","none"},{"actualPostVertexStreams",true},{"originalMaterialExecuted",false},{"performanceMeasured",false},{"wholePipelineReady",false},{"reports",reports}};
 std::ofstream(argv[3])<<report.dump(2);Check(!warnings,"no D3D debug warnings");return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
