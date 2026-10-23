#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactNativeDepth.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static std::vector<float> DrawDepth(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11VertexShader* vs,ID3D11PixelShader* ps,
    Texture& src,UINT w,UINT h,UINT nativeWidth,UINT nativeHeight,UINT inputWidth,UINT inputHeight,F4 offsets,
    afw_compact_native_depth::Pass* lease,UINT eye){
    c->ClearState();std::array<F4,4> constants{};constants[0]={7,11,13,17};constants[3]=offsets;
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(constants);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA data{constants.data()};Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&data,&cb),"depth CB");
    auto b=cb.Get();c->PSSetConstantBuffers(2,1,&b);
    D3D11_TEXTURE2D_DESC zd{};zd.Width=w;zd.Height=h;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;
    zd.Format=DXGI_FORMAT_R32_TYPELESS;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> z;HR(d->CreateTexture2D(&zd,nullptr,&z),"depth target");
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_D32_FLOAT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    Ptr<ID3D11DepthStencilView> depth;HR(d->CreateDepthStencilView(z.Get(),&vd,&depth),"depth view");
    c->ClearDepthStencilView(depth.Get(),D3D11_CLEAR_DEPTH,0,0);c->OMSetRenderTargets(0,nullptr,depth.Get());
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;dd.DepthFunc=D3D11_COMPARISON_ALWAYS;
    Ptr<ID3D11DepthStencilState> ds;HR(d->CreateDepthStencilState(&dd,&ds),"depth state");c->OMSetDepthStencilState(ds.Get(),0);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> rs;HR(d->CreateRasterizerState(&rd,&rs),"depth rasterizer");c->RSSetState(rs.Get());
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"depth sampler");auto s=sampler.Get();c->PSSetSamplers(0,1,&s);
    auto srv=src.srv.Get();c->PSSetShaderResources(0,1,&srv);c->VSSetShader(vs,nullptr,0);c->PSSetShader(ps,nullptr,0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_VIEWPORT viewport{0,0,float(nativeWidth),float(nativeHeight),0,1};c->RSSetViewports(1,&viewport);
    if(lease){
        Check(afw_compact_work::Tag(z.Get(),afw_compact_work::Storage::CompactScene,151),"depth ownership");
        afw_compact_native_depth::Upload upload{cb.Get(),0,4096,{reinterpret_cast<const uint8_t*>(constants.data()),sizeof(constants)}};
        Check(!lease->Begin(c,{152,eye,eye},{inputWidth,inputHeight},{nativeWidth,nativeHeight},upload),"wrong epoch rejected");
        Check(lease->Begin(c,{151,eye,eye},{inputWidth,inputHeight},{nativeWidth,nativeHeight},upload),"depth begin");
        Check(!lease->Begin(c,{151,eye,eye},{inputWidth,inputHeight},{nativeWidth,nativeHeight},upload),"nested depth rejected");
    }
    c->Draw(3,0);
    if(lease){lease->End();Ptr<ID3D11Buffer> old;Ptr<ID3D11PixelShader> oldPS;c->PSGetConstantBuffers(2,1,&old);c->PSGetShader(&oldPS,nullptr,nullptr);
        UINT n=1;D3D11_VIEWPORT current{};c->RSGetViewports(&n,&current);
        Check(old==cb&&oldPS.Get()==ps&&n==1&&current.Width==viewport.Width&&current.Height==viewport.Height,"depth exact restore");}
    c->ClearState();zd.BindFlags=0;zd.Usage=D3D11_USAGE_STAGING;zd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> read;HR(d->CreateTexture2D(&zd,nullptr,&read),"depth staging");c->CopyResource(read.Get(),z.Get());
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(read.Get(),0,D3D11_MAP_READ,0,&m),"depth read");std::vector<float> out(w*h);
    for(UINT y=0;y<h;++y)memcpy(out.data()+y*w,static_cast<const char*>(m.pData)+y*m.RowPitch,w*4);c->Unmap(read.Get(),0);return out;
}
static float Oracle(const std::vector<F4>& input,UINT w,UINT h,UINT x,UINT y,UINT ow,UINT oh,F4 p){
    float u=(float(x)+.5f)/ow+p.z,v=(float(y)+.5f)/oh+p.w,maximum=0;
    for(UINT oy=0;oy<2;++oy)for(UINT ox=0;ox<2;++ox){int ix=int(std::floor((u+ox*p.x)*w-.5f)),iy=int(std::floor((v+oy*p.y)*h-.5f));
        for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx)maximum=std::max(maximum,input[std::clamp(iy+dy,0,int(h)-1)*w+std::clamp(ix+dx,0,int(w)-1)].x);}
    return maximum;
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage hardware|warp known-programs.json report");bool warp=std::string(argv[1])=="warp";Check(warp||std::string(argv[1])=="hardware","device");
    auto paths=JSON::parse(Read(argv[2]))["bytecodeFiles"];const std::string hash="bf7d11156e6a5672f893322b95800528cb45b614024d0239fcc22edad5b093c3";
    auto code=Read(paths[hash].get<std::string>());Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"queue");Includes inc;
    auto vsCode=Compile(inc,R"(struct O{float4 p:SV_Position;float2 uv:TEXCOORD0;};O main(uint i:SV_VertexID){O o;o.uv=float2((i<<1)&2,i&2);o.p=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);return o;})",-1,{},"vs_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"VS");
    HR(d->CreatePixelShader(code.data(),code.size(),nullptr,&ps),"PS");afw_compact_native_depth::Pass lease;
    Check(lease.Prepare(d.Get(),ps.Get(),{reinterpret_cast<const uint8_t*>(code.data()),code.size()},64),"prepare depth");
    size_t cases=0,nativePixels=0,compactPixels=0;float maxError=0;
    for(auto size:std::array<std::array<UINT,2>,4>{{{97,53},{98,54},{128,72},{129,71}}})for(UINT eye=0;eye<2;++eye)for(UINT scenario=0;scenario<3;++scenario){
        UINT w=size[0],h=size[1],ow=w/4,oh=h/4,nw=w*2/4;
        std::vector<F4> input(w*h),packed(w*2*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){float z=.01f+float((x*13+y*17+eye*31)%127)/130.f;
            if(scenario==1)z=(x%19==0||y%23==0)?.95f:.2f;if(scenario==2)z=float(x)/w*.5f+float(y)/h*.25f+eye*.1f;
            input[y*w+x]={z,z,z,z};packed[y*w*2+x]=packed[y*w*2+x+w]=input[y*w+x];}
        auto src=Tex(d.Get(),w,h,1,&input),native=Tex(d.Get(),w*2,h,1,&packed);
        Check(afw_compact_work::Tag(src.texture.Get(),afw_compact_work::Storage::CompactScene,151),"source ownership");
        F4 offsets{2.f/(w*2),2.f/h,-.75f/(w*2),-.75f/h};
        auto full=DrawDepth(d.Get(),c.Get(),vs.Get(),ps.Get(),native,nw,oh,nw,oh,w*2,h,offsets,nullptr,eye);
        for(UINT y=0;y<oh;++y)for(UINT x=0;x<nw;++x){auto ref=Oracle(packed,w*2,h,x,y,nw,oh,offsets);Near(full[y*nw+x],ref,"native depth oracle");++nativePixels;}
        auto pixels=DrawDepth(d.Get(),c.Get(),vs.Get(),ps.Get(),src,ow,oh,nw,oh,w*2,h,offsets,&lease,eye);offsets.x*=2;offsets.z*=2;
        for(UINT y=0;y<oh;++y)for(UINT x=0;x<ow;++x){auto ref=Oracle(input,w,h,x,y,ow,oh,offsets);maxError=std::max(maxError,std::abs(pixels[y*ow+x]-ref));Near(pixels[y*ow+x],ref,"compact depth oracle");++compactPixels;}
        ++cases;
    }
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&n),"message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report{{"passed",true},{"device",warp?"warp":"hardware"},{"cases",cases},{"nativePixelsCompared",nativePixels},{"compactPixelsCompared",compactPixels},
        {"maxError",maxError},{"debugWarnings",0},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
