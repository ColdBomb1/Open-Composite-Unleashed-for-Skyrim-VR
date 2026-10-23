#include "AFWCompactFeatureFixture.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
// Execute the captured static PS/VS, then compare each compact physical eye
// against its native stereo half. Deliberately asymmetric cameras and content
// make an accidental left-camera alias observable.
static Ptr<ID3DBlob> Load(const JSON& a){
    auto raw=Read(afw_compact_shader::LongPath(std::filesystem::path(a["path"].get<std::string>())));
    afw_compact_shader::Digest hash{};Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(raw.data()),raw.size()},hash)&&
        afw_compact_shader::Hex(hash)==a["sha256"].get<std::string>(),"shader identity");
    Ptr<ID3DBlob> b;HR(D3DCreateBlob(raw.size(),&b),"blob");memcpy(b->GetBufferPointer(),raw.data(),raw.size());return b;
}
struct Image{Ptr<ID3D11Texture2D> texture;Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11RenderTargetView> rtv;};
static Image Make(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,const void* data=nullptr){
    Image a;D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=format;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|(data?0:D3D11_BIND_RENDER_TARGET);
    D3D11_SUBRESOURCE_DATA init{data,w*4,0};HR(d->CreateTexture2D(&td,data?&init:nullptr,&a.texture),"image");
    HR(d->CreateShaderResourceView(a.texture.Get(),nullptr,&a.srv),"srv");
    if(!data)HR(d->CreateRenderTargetView(a.texture.Get(),nullptr,&a.rtv),"rtv");return a;
}
static std::vector<float> ReadPixels(ID3D11Device* d,ID3D11DeviceContext* c,Image& a){
    c->ClearState();D3D11_TEXTURE2D_DESC td{};a.texture->GetDesc(&td);td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> t;HR(d->CreateTexture2D(&td,nullptr,&t),"staging");c->CopyResource(t.Get(),a.texture.Get());
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(t.Get(),0,D3D11_MAP_READ,0,&m),"read");std::vector<float> out(td.Width*td.Height);
    for(UINT y=0;y<td.Height;++y)memcpy(out.data()+size_t(y)*td.Width,static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch,td.Width*4);
    c->Unmap(t.Get(),0);return out;
}
static void Draw(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11VertexShader* vs,ID3D11PixelShader* ps,Constants& constants,
                 Image& out,UINT w,UINT h,std::span<ID3D11ShaderResourceView* const> srvs){
    c->ClearState();for(auto& cb:constants.cbs){D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(cb.bytes.size());bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA data{cb.bytes.data()};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&data,&b),"constants");auto raw=b.Get();c->PSSetConstantBuffers(cb.slot,1,&raw);}
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD=D3D11_FLOAT32_MAX;Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"sampler");auto rawSampler=sampler.Get();c->PSSetSamplers(0,1,&rawSampler);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> rs;HR(d->CreateRasterizerState(&rd,&rs),"rasterizer");c->RSSetState(rs.Get());
    D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};c->RSSetViewports(1,&vp);auto rawRTV=out.rtv.Get();c->OMSetRenderTargets(1,&rawRTV,nullptr);
    const float clear[4]{-99,-99,-99,-99};c->ClearRenderTargetView(rawRTV,clear);
    c->VSSetShader(vs,nullptr,0);c->PSSetShader(ps,nullptr,0);c->PSSetShaderResources(0,UINT(srvs.size()),srvs.data());
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->Draw(3,0);c->ClearState();
}
static Constants Parameters(ID3DBlob* code,UINT width,UINT height,unsigned scenario){
    auto c=Defaults(code,width,height);
    // Rotation/translation and water-height differences exercise camera choice.
    std::array<float,32> matrices{};for(unsigned eye=0;eye<2;++eye){auto m=matrices.data()+eye*16;
        m[0]=1;m[5]=1;m[8]=eye?.7f:-.4f;m[9]=eye?4.f:3.f;m[10]=9.f;m[11]=eye?-3.f:-2.f;m[15]=1;}
    c.Set("CameraViewProjInverse",matrices.data(),sizeof(matrices));
    const F4 pos[2]{{0,0,0,0},{.25f,-.125f,.35f,0}};c.Set("CameraPosAdjust",pos,sizeof(pos));
    std::array<F4,25> water{};for(auto& v:water)v.w=scenario>=4?-3e9f:(scenario%2?2.f:-1.f);c.Set("WaterData",water.data(),sizeof(water));
    c.Set("WaterSystemHeight",F4{scenario==4?2.f:-3e9f});
    if(scenario==6)c.Set("jitter",F4{.375f,-.25f});
    return c;
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage hardware|warp static-post-test.json report");const bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");const auto job=JSON::parse(Read(argv[2]));
    const auto variants=JSON::parse(Read(job["variants"].get<std::string>()));Check(variants["native"]["matched"],"native recipe reproduced");
    auto vb=Load(job["vertex"]),nb=Load(job["native"]);std::array<Ptr<ID3DBlob>,2> compact;
    for(unsigned eye=0;eye<2;++eye){const auto& v=variants["variants"][eye];Check(v["eye"]==eye&&v["compatibleABI"],"variant ABI");compact[eye]=Load(JSON{{"path",v["bytecodeFile"]},{"sha256",v["sha256"]}});}
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"queue");Ptr<ID3D11VertexShader> vs;HR(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs),"VS");
    std::array<Ptr<ID3D11PixelShader>,3> ps;ID3DBlob* codes[]{nb.Get(),compact[0].Get(),compact[1].Get()};
    for(unsigned i=0;i<3;++i)HR(d->CreatePixelShader(codes[i]->GetBufferPointer(),codes[i]->GetBufferSize(),nullptr,&ps[i]),"PS");
    size_t compared=0,interior=0,cases=0,differentEyes=0;float maxError=0;
    for(const auto extent:std::array<std::array<UINT,2>,3>{{{97,53},{128,72},{129,71}}})for(unsigned scenario=0;scenario<7;++scenario){
        const UINT w=extent[0],h=extent[1],sw=w*2;std::vector<float> mask(sw*h),depth(sw*h);std::vector<uint32_t> stencil(sw*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<sw;++x){const unsigned eye=x/w,lx=x%w;const auto i=y*sw+x;
            mask[i]=.1f+.3f*eye+.4f*float(lx)/w+.1f*float(y)/h;
            depth[i]=scenario==2?0.f:scenario==3?((lx+3*y)%7==0?0.f:.25f+.5f*float(lx)/w):.2f+.6f*float(y)/h;
            // Stencil deliberately stays away from the stereo seam: native's
            // 3x3 stencil read crosses that seam; a compact image cannot.
            stencil[i]=(scenario==3&&lx>3&&lx<w-4&&((lx+11*eye)%19==0)&&y%13<2)?1:0;}
        auto ms=Make(d.Get(),sw,h,DXGI_FORMAT_R32_FLOAT,mask.data()),ds=Make(d.Get(),sw,h,DXGI_FORMAT_R32_FLOAT,depth.data());
        auto ss=Make(d.Get(),sw,h,DXGI_FORMAT_R32_UINT,stencil.data()),out=Make(d.Get(),sw,h,DXGI_FORMAT_R32_FLOAT);
        auto params=Parameters(nb.Get(),sw,h,scenario);ID3D11ShaderResourceView* srvs[]{ms.srv.Get(),ds.srv.Get(),ss.srv.Get()};
        Draw(d.Get(),c.Get(),vs.Get(),ps[0].Get(),params,out,sw,h,srvs);auto reference=ReadPixels(d.Get(),c.Get(),out);
        for(unsigned eye=0;eye<2;++eye){std::vector<float> cm(w*h),cd(w*h);std::vector<uint32_t> cs(w*h);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const auto src=y*sw+x+eye*w,dst=y*w+x;cm[dst]=mask[src];cd[dst]=depth[src];cs[dst]=stencil[src];}
            auto m=Make(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT,cm.data()),z=Make(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT,cd.data());
            auto s=Make(d.Get(),w,h,DXGI_FORMAT_R32_UINT,cs.data()),o=Make(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT);
            auto cp=Parameters(nb.Get(),w,h,scenario);ID3D11ShaderResourceView* input[]{m.srv.Get(),z.srv.Get(),s.srv.Get()};
            Draw(d.Get(),c.Get(),vs.Get(),ps[eye+1].Get(),cp,o,w,h,input);auto actual=ReadPixels(d.Get(),c.Get(),o);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const float a=actual[y*w+x],b=reference[y*sw+eye*w+x];
                Check(std::isfinite(a)&&a>=0&&a<=1,"full compact output covered");++compared;
                // Native fallback bilinear samples straddle the packed-eye
                // seam when jittered. Compare the same valid interior only;
                // compact boundaries must stay within their own eye values.
                if(scenario>=5&&(x<1||x+1>=w)){Check(a>=.1f+.3f*eye&&a<=.6f+.3f*eye,"compact fallback edge owns eye");continue;}
                const float error=std::abs(a-b);maxError=std::max(maxError,error);
                if(error>3e-4f){std::cerr<<"scenario="<<scenario<<" eye="<<eye<<" x="<<x<<" y="<<y<<" actual="<<a<<" expected="<<b<<'\n';throw std::runtime_error("native half comparison");}++interior;
                if(eye&&std::abs(b-reference[y*sw+x])>.01f)++differentEyes;
            }++cases;
        }
    }
    Check(differentEyes>100,"asymmetric cameras/content exercised");
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
        HR(queue->GetMessage(i,m,&size),"message");if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report{{"passed",true},{"device",warp?"warp":"hardware"},{"cases",cases},{"pixelsCovered",compared},{"pixelsCompared",interior},{"maxError",maxError},
        {"asymmetricEyePixels",differentEyes},{"debugWarnings",0},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
