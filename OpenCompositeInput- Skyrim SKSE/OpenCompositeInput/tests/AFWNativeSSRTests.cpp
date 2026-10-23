#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactNativeRasterPrograms.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static std::string Load(const JSON& a){auto data=Read(a["path"].get<std::string>());afw_compact_shader::Digest hash{};
    Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(data.data()),data.size()},hash)&&afw_compact_shader::Hex(hash)==a["sha256"].get<std::string>(),"code identity");return data;}
static std::vector<F4> Execute(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11VertexShader* vs,ID3D11PixelShader* ps,
    std::array<Texture,4>& inputs,UINT w,UINT h,unsigned scenario,afw_compact_native_raster::Reflections* lease=nullptr,unsigned eye=0){
    c->ClearState();std::array<F4,87> frame{};
    for(unsigned eye=0;eye<2;++eye){auto scale=eye?1.1f:1.f;
        for(unsigned k=0;k<4;++k){reinterpret_cast<float*>(&frame[8+eye*4+k])[k]=(k==0?scale:1.f);
            reinterpret_cast<float*>(&frame[72+eye*4+k])[k]=(k==0?1.f/scale:1.f);}}
    frame[85]={1,1,1,1};frame[86]={1,1,1,1};
    std::array<F4,2> params{{{.35f,.04f,.2f,2.f},{0,.8f,-.6f,0}}};if(scenario==4)params[0].y=.001f;
    auto bind=[&](const void* data,UINT bytes,UINT slot){D3D11_BUFFER_DESC bd{};bd.ByteWidth=bytes;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA sd{data};
        Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&sd,&b),"CB");auto raw=b.Get();c->PSSetConstantBuffers(slot,1,&raw);};
    bind(frame.data(),sizeof(frame),12);bind(params.data(),sizeof(params),2);
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"sampler");ID3D11SamplerState* samplers[]{sampler.Get(),sampler.Get(),sampler.Get(),sampler.Get()};c->PSSetSamplers(0,4,samplers);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> rs;HR(d->CreateRasterizerState(&rd,&rs),"RS");c->RSSetState(rs.Get());
    D3D11_VIEWPORT vp{0,0,float(w*(lease?2:1)),float(h),0,1};c->RSSetViewports(1,&vp);auto out=Tex(d,w,h,1);Ptr<ID3D11RenderTargetView> rtv;HR(d->CreateRenderTargetView(out.texture.Get(),nullptr,&rtv),"RTV");auto raw=rtv.Get();c->OMSetRenderTargets(1,&raw,nullptr);
    const float clear[4]{-99,-99,-99,-99};c->ClearRenderTargetView(raw,clear);ID3D11ShaderResourceView* srvs[]{inputs[0].srv.Get(),inputs[1].srv.Get(),inputs[2].srv.Get(),inputs[3].srv.Get()};c->PSSetShaderResources(0,4,srvs);
    c->VSSetShader(vs,nullptr,0);c->PSSetShader(ps,nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if(lease){for(auto& input:inputs)Check(afw_compact_work::Tag(input.texture.Get(),afw_compact_work::Storage::CompactScene,151),"SSR input owner");
        Check(afw_compact_work::Tag(out.texture.Get(),afw_compact_work::Storage::CompactScene,151),"SSR output owner");
        Check(!lease->Begin(c,{152,eye,eye},{w*2,h}),"SSR stale epoch rejection");
        Check(lease->Begin(c,{151,eye,eye},{w*2,h}),"SSR transaction");Check(!lease->Begin(c,{151,eye,eye},{w*2,h}),"SSR nested rejection");}
    c->Draw(3,0);
    if(lease){lease->End();Ptr<ID3D11PixelShader> restored;c->PSGetShader(&restored,nullptr,nullptr);UINT count=1;D3D11_VIEWPORT current{};c->RSGetViewports(&count,&current);
        Check(restored.Get()==ps&&count==1&&current.Width==vp.Width,"SSR exact restore");}
    return Readback(d,c,out);
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage hardware|warp native-ssr.json report");const bool warp=std::string(argv[1])=="warp";Check(warp||std::string(argv[1])=="hardware","device");
    const auto job=JSON::parse(Read(argv[2]));Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"queue");Includes inc;
    auto vcode=Compile(inc,R"(struct O{float4 p:SV_Position;float2 uv:TEXCOORD0;}; O main(uint i:SV_VertexID){O o;o.uv=float2((i<<1)&2,i&2);o.p=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);return o;})",-1,{},"vs_5_0");
    Ptr<ID3D11VertexShader> vs;HR(d->CreateVertexShader(vcode->GetBufferPointer(),vcode->GetBufferSize(),nullptr,&vs),"VS");Ptr<ID3D11PixelShader> shaders[3];
    std::array<std::string,3> codes;for(unsigned i=0;i<3;++i){codes[i]=Load(i?job["variants"][i-1]:job["native"]);HR(d->CreatePixelShader(codes[i].data(),codes[i].size(),nullptr,&shaders[i]),"native/compact PS");}
    std::array<afw_compact_native_raster::Bytes,2> variants;std::array<afw_compact_shader::Digest,2> hashes;
    for(unsigned eye=0;eye<2;++eye){variants[eye]={reinterpret_cast<const uint8_t*>(codes[eye+1].data()),codes[eye+1].size()};Check(afw_compact_shader::Hash(variants[eye],hashes[eye]),"SSR variant hash");}
    afw_compact_native_raster::Reflections lease;
    Check(lease.Prepare(d.Get(),shaders[0].Get(),{reinterpret_cast<const uint8_t*>(codes[0].data()),codes[0].size()},variants,hashes),"SSR prepare");
    size_t compared=0,hits=0,cases=0;float maxError=0;
    for(auto size:std::array<std::array<UINT,2>,3>{{{97,53},{128,72},{129,71}}})for(unsigned scenario=0;scenario<5;++scenario){
        UINT w=size[0],h=size[1];std::array<std::vector<F4>,4> pixels;for(auto& p:pixels)p.resize(w*2*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w*2;++x){UINT eye=x/w;float u=float(x%w)/w,v=float(y)/h;size_t i=y*w*2+x;
            pixels[0][i]={.5f,.7236068f,scenario==1?1.f:0.f,scenario==2?0.f:1.f};if(scenario==3)pixels[0][i].y=.5f;
            pixels[1][i]={.2f+u*.1f+eye*.3f,.2f+v*.2f,.1f,1};pixels[2][i]={.4f+.1f*v,0,0,1};pixels[3][i]={.1f,.2f+u*.1f,.3f,1};}
        std::array<Texture,4> native;for(unsigned i=0;i<4;++i)native[i]=Tex(d.Get(),w*2,h,1,&pixels[i]);
        auto reference=Execute(d.Get(),c.Get(),vs.Get(),shaders[0].Get(),native,w*2,h,scenario);
        for(unsigned eye=0;eye<2;++eye){std::array<Texture,4> compact;
            for(unsigned i=0;i<4;++i){std::vector<F4> half(w*h);for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)half[y*w+x]=pixels[i][y*w*2+eye*w+x];compact[i]=Tex(d.Get(),w,h,1,&half);}
            auto result=Execute(d.Get(),c.Get(),vs.Get(),shaders[0].Get(),compact,w,h,scenario,&lease,eye);
            for(UINT y=0;y<h;++y)for(UINT x=2;x+2<w;++x){auto a=result[y*w+x],b=reference[y*w*2+eye*w+x];
                for(unsigned k=0;k<4;++k){float av=reinterpret_cast<float*>(&a)[k],bv=reinterpret_cast<float*>(&b)[k];
                    maxError=std::max(maxError,std::abs(av-bv));if(!std::isfinite(av)||std::abs(av-bv)>5e-4f){std::cerr<<"case="<<scenario<<" eye="<<eye<<" x="<<x<<" y="<<y<<" k="<<k<<" actual="<<av<<" expected="<<bv<<'\n';throw std::runtime_error("SSR mismatch");}}
                ++compared;if(b.w>.01f)++hits;
            }++cases;
        }
    }
    Check(hits>1000,"reflective hits exercised");for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T bytes=0;queue->GetMessage(i,nullptr,&bytes);std::vector<char> data(bytes);auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());
        HR(queue->GetMessage(i,m,&bytes),"message");if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report{{"passed",true},{"device",warp?"warp":"hardware"},{"cases",cases},{"pixelsCompared",compared},{"reflectiveHits",hits},{"maxError",maxError},{"debugWarnings",0},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
