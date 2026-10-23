#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactNativeBlur.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static std::string Code(const JSON& paths,const std::string& hash){
    auto code=Read(afw_compact_shader::LongPath(std::filesystem::path(paths.at(hash).get<std::string>())));
    afw_compact_shader::Digest digest{};Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(code.data()),code.size()},digest)&&
        afw_compact_shader::Hex(digest)==hash,"original code");return code;
}
static Ptr<ID3D11Buffer> CB(ID3D11Device* d,const void* p,UINT bytes){
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=bytes;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA data{p};Ptr<ID3D11Buffer> b;
    HR(d->CreateBuffer(&bd,&data,&b),"CB");return b;
}
static void Draw(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11VertexShader* vs,ID3D11PixelShader* ps,
                 Texture& src,Texture& lum,Texture& out,const std::array<F4,19>& p,const std::array<F4,87>& frame,
                 afw_compact_native_blur::Pass* lease=nullptr,unsigned eye=0){
    c->ClearState();auto b2=CB(d,p.data(),sizeof(p)),b12=CB(d,frame.data(),sizeof(frame));auto raw=b2.Get();c->PSSetConstantBuffers(2,1,&raw);raw=b12.Get();c->PSSetConstantBuffers(12,1,&raw);
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"sampler");ID3D11SamplerState* samplers[]{sampler.Get(),sampler.Get()};c->PSSetSamplers(0,2,samplers);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> rs;HR(d->CreateRasterizerState(&rd,&rs),"RS");c->RSSetState(rs.Get());
    D3D11_TEXTURE2D_DESC desc{};out.texture->GetDesc(&desc);D3D11_VIEWPORT vp{0,0,float(desc.Width*(lease?2:1)),float(desc.Height),0,1};c->RSSetViewports(1,&vp);
    Ptr<ID3D11RenderTargetView> rtv;HR(d->CreateRenderTargetView(out.texture.Get(),nullptr,&rtv),"RTV");auto target=rtv.Get();c->OMSetRenderTargets(1,&target,nullptr);
    const float clear[4]{-99,-99,-99,-99};c->ClearRenderTargetView(target,clear);ID3D11ShaderResourceView* srvs[]{src.srv.Get(),lum.srv.Get()};c->PSSetShaderResources(0,2,srvs);
    c->VSSetShader(vs,nullptr,0);c->PSSetShader(ps,nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if(lease){
        for(auto t:{src.texture.Get(),lum.texture.Get(),out.texture.Get()})Check(afw_compact_work::Tag(t,afw_compact_work::Storage::CompactScene,151),"fixture ownership");
        afw_compact_native_blur::Upload upload{b2.Get(),0,4096,{reinterpret_cast<const uint8_t*>(p.data()),sizeof(p)}};
        Check(lease->Begin(c,{151,eye,eye},{desc.Width*2,desc.Height},{desc.Width*2,desc.Height},upload),"native blur transaction");
        Check(!lease->Begin(c,{151,eye,eye},{desc.Width*2,desc.Height},{desc.Width*2,desc.Height},upload),"nested blur rejected");
    }
    c->Draw(3,0);
    if(lease){lease->End();Ptr<ID3D11PixelShader> restored;Ptr<ID3D11Buffer> buffer;c->PSGetShader(&restored,nullptr,nullptr);c->PSGetConstantBuffers(2,1,&buffer);
        UINT count=1;D3D11_VIEWPORT restoredVP{};c->RSGetViewports(&count,&restoredVP);
        Check(restored.Get()==ps&&buffer==b2&&count==1&&restoredVP.Width==vp.Width,"exact PS/CB/viewport restore");}
    c->ClearState();
}
int main(int argc,char** argv)try{
    Check(argc==5,"usage hardware|warp known-programs.json shader.hlsl report");const bool warp=std::string(argv[1])=="warp";Check(warp||std::string(argv[1])=="hardware","device");
    auto paths=JSON::parse(Read(argv[2]))["bytecodeFiles"];const auto source=Read(argv[3]);Includes inc;
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"queue");
    auto vsCode=Compile(inc,R"(struct O {float4 p:SV_Position;float2 uv:TEXCOORD0;}; O main(uint i:SV_VertexID){O o;o.uv=float2((i<<1)&2,i&2);o.p=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);return o;})",-1,{},"vs_5_0");
    Ptr<ID3D11VertexShader> vs;HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"VS");
    size_t cases=0,nativePixels=0,compactPixels=0;float maxNative=0,maxCompact=0;JSON assets=JSON::array();
    for(unsigned bright=0;bright<2;++bright){
        auto original=Code(paths,bright?"101a41414554a1bf106a7ec4d2fb7c0d6485bd269013455015afd25b994d07c1":"ca4869ffe8d269be5463fab1e994d5cb849d2b42efbf8a1f727311de204e05a2");
        auto same=Compile(inc,source,-1,{{"COMPACT","0"},{"BRIGHTPASS",bright?"1":"0"}},"ps_5_0");
        auto compact=Compile(inc,source,-1,{{"COMPACT","1"},{"BRIGHTPASS",bright?"1":"0"}},"ps_5_0");
        Ptr<ID3D11PixelShader> ps[3];HR(d->CreatePixelShader(original.data(),original.size(),nullptr,&ps[0]),"original PS");
        HR(d->CreatePixelShader(same->GetBufferPointer(),same->GetBufferSize(),nullptr,&ps[1]),"native port PS");
        HR(d->CreatePixelShader(compact->GetBufferPointer(),compact->GetBufferSize(),nullptr,&ps[2]),"compact PS");
        afw_compact_shader::Digest compactHash{};Check(afw_compact_shader::Hash(Bytes(compact.Get()),compactHash),"compact identity");
        afw_compact_native_blur::Pass lease;Check(lease.Prepare(d.Get(),ps[0].Get(),{reinterpret_cast<const uint8_t*>(original.data()),original.size()},
            Bytes(compact.Get()),compactHash,304),"prepare native blur adapter");
        const auto saved=std::filesystem::absolute(std::filesystem::path(argv[4]).parent_path()/(afw_compact_shader::Hex(compactHash)+".dxbc"));
        {std::ofstream f(saved,std::ios::binary);f.write(static_cast<const char*>(compact->GetBufferPointer()),compact->GetBufferSize());Check(bool(f),"save compact program");}
        assets.push_back({{"bloom",bool(bright)},{"path",saved.string()},{"sha256",afw_compact_shader::Hex(compactHash)}});
        for(auto extent:std::array<std::array<UINT,2>,3>{{{97,53},{128,72},{129,71}}})for(unsigned scenario=0;scenario<8;++scenario){
            UINT w=extent[0],h=extent[1],sw=w*2;std::vector<F4> color(sw*h),luma(sw*h);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<sw;++x){unsigned eye=x/w;float u=float(x%w)/w,v=float(y)/h;
                color[y*sw+x]={.1f+eye*2.f+u*u, .05f+v*.5f, .2f+u*v,.15f+u*.25f};luma[y*sw+x]={.1f+u*.05f+eye*.2f,.25f+v*.1f,.4f,1};}
            auto src=Tex(d.Get(),sw,h,1,&color),lum=Tex(d.Get(),sw,h,1,&luma),out=Tex(d.Get(),sw,h,1);
            std::array<F4,19> p{};p[0]={.2f,1.25f};p[1]={scenario&1?1.f:0.f,0,.75f,1.1f};
            for(int tap=0;tap<15;++tap)p[tap+3]={scenario&2?0.f:float(tap-7)/sw,scenario&2?float(tap-7)/h:0.f,1.f/15.f,0};
            std::array<F4,87> frame{};float scale=scenario&4?.73f:1.f;frame[85]={scale,.87f,scale,.87f};frame[86]={1.f/scale,1.f/.87f,scale-.001f,scale-.001f};
            Draw(d.Get(),c.Get(),vs.Get(),ps[0].Get(),src,lum,out,p,frame);auto reference=Readback(d.Get(),c.Get(),out);
            Draw(d.Get(),c.Get(),vs.Get(),ps[1].Get(),src,lum,out,p,frame);auto port=Readback(d.Get(),c.Get(),out);
            for(size_t i=0;i<port.size();++i)for(unsigned k=0;k<4;++k){float a=reinterpret_cast<float*>(&port[i])[k],b=reinterpret_cast<float*>(&reference[i])[k];
                float error=std::abs(a-b);maxNative=std::max(maxNative,error);Near(a,b,"native port");}nativePixels+=port.size();
            // Compact storage removes the packed seam. Use the same selected
            // eye in the left native slot as an independent reference. This
            // also tests DR<1, where cropping the full-size right slot would
            // have the wrong active-image origin.
            for(unsigned eye=0;eye<2;++eye){std::vector<F4> cc(w*h),ll(w*h);for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){cc[y*w+x]=color[y*sw+x+eye*w];ll[y*w+x]=luma[y*sw+x+eye*w];}
                std::vector<F4> tiledColor(sw*h),tiledLuma(sw*h);
                for(UINT y=0;y<h;++y)for(UINT x=0;x<sw;++x){tiledColor[y*sw+x]=cc[y*w+x%w];tiledLuma[y*sw+x]=ll[y*w+x%w];}
                auto refSrc=Tex(d.Get(),sw,h,1,&tiledColor),refLum=Tex(d.Get(),sw,h,1,&tiledLuma);
                Draw(d.Get(),c.Get(),vs.Get(),ps[0].Get(),refSrc,refLum,out,p,frame);auto selectedReference=Readback(d.Get(),c.Get(),out);
                auto cs=Tex(d.Get(),w,h,1,&cc),cl=Tex(d.Get(),w,h,1,&ll),co=Tex(d.Get(),w,h,1);
                Draw(d.Get(),c.Get(),vs.Get(),ps[0].Get(),cs,cl,co,p,frame,&lease,eye);auto pixels=Readback(d.Get(),c.Get(),co);
                for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){auto a=pixels[y*w+x];Check(std::isfinite(a.x)&&a.x>=0&&a.w>=0,"compact coverage");
                    if(x>=9&&x+9<w){auto b=selectedReference[y*sw+x];for(unsigned k=0;k<4;++k){float av=reinterpret_cast<float*>(&a)[k],bv=reinterpret_cast<float*>(&b)[k];maxCompact=std::max(maxCompact,std::abs(av-bv));Near(av,bv,"compact eye");}++compactPixels;}}
                ++cases;
            }
        }
    }
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&size),"message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report{{"passed",true},{"device",warp?"warp":"hardware"},{"cases",cases},{"nativePixelsCompared",nativePixels},{"compactPixelsCompared",compactPixels},
        {"maxNativeError",maxNative},{"maxCompactError",maxCompact},{"variants",assets},{"debugWarnings",0},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[4])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
