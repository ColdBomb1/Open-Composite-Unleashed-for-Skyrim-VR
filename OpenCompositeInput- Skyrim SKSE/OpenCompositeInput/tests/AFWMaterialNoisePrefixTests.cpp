#include "AFWCompactFeatureFixture.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static Ptr<ID3DBlob> Blob(const std::string& p){auto bytes=Read(afw_compact_shader::LongPath(p));Ptr<ID3DBlob> b;
    HR(D3DCreateBlob(bytes.size(),&b),"blob");memcpy(b->GetBufferPointer(),bytes.data(),bytes.size());return b;}
static std::vector<F4> Execute(ID3D11Device* d,ID3D11DeviceContext* c,ID3DBlob* psCode,UINT width,UINT height,UINT bufferHeight,UINT frame,UINT origin=0){
    auto reflection=Reflect(psCode);D3D11_SHADER_DESC sd{};reflection->GetDesc(&sd);
    std::string source="struct O { float4 position:SV_Position;";
    for(UINT i=0;i<sd.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};reflection->GetInputParameterDesc(i,&p);
        if(p.SystemValueType==D3D_NAME_POSITION||p.SystemValueType==D3D_NAME_IS_FRONT_FACE)continue;
        Check(p.ComponentType==D3D_REGISTER_COMPONENT_FLOAT32,"float material varying");
        const UINT count=std::popcount(unsigned(p.Mask));
        source+="float"+std::to_string(count)+" v"+std::to_string(i)+":"+p.SemanticName+std::to_string(p.SemanticIndex)+";";}
    source+="}; O main(uint id:SV_VertexID){ O o=(O)0;float2 uv=float2((id<<1)&2,id&2);o.position=float4(uv*float2(2,-2)+float2(-1,1),0,1);return o;}";
    Includes inc;auto vsCode=Compile(inc,source,-1,{},"vs_5_0");Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"probe VS");
    Ptr<ID3DBlob> stripped;HR(D3DStripShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),D3DCOMPILER_STRIP_REFLECTION_DATA|D3DCOMPILER_STRIP_DEBUG_INFO,&stripped),"strip stale prefix statistics");
    HR(d->CreatePixelShader(stripped->GetBufferPointer(),stripped->GetBufferSize(),nullptr,&ps),"original noise prefix PS");
    auto output=Tex(d,width+origin,height,1);Ptr<ID3D11RenderTargetView> rtv;HR(d->CreateRenderTargetView(output.texture.Get(),nullptr,&rtv),"output");
    c->ClearState();auto rt=rtv.Get();c->OMSetRenderTargets(1,&rt,nullptr);const float zero[4]{};c->ClearRenderTargetView(rt,zero);
    D3D11_VIEWPORT vp{float(origin),0,float(width),float(height),0,1};c->RSSetViewports(1,&vp);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
    auto cb=Defaults(psCode,width,bufferHeight);cb.Set("FrameCount",&frame,sizeof(frame));
    for(auto& item:cb.cbs){D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(item.bytes.size());bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA data{item.bytes.data()};Ptr<ID3D11Buffer> buffer;HR(d->CreateBuffer(&bd,&data,&buffer),"CB");auto raw=buffer.Get();c->PSSetConstantBuffers(item.slot,1,&raw);}
    c->Draw(3,0);return Readback(d,c,output);
}
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp job report");bool warp=std::string(argv[1])=="warp";Check(warp||std::string(argv[1])=="hardware","device");
    auto job=JSON::parse(Read(argv[2]));Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");const UINT w=job["width"],h=job["height"],bh=job["bufferHeight"],frame=job["frame"];
    auto nativeCode=Blob(job["native"]);auto native=Execute(d.Get(),c.Get(),nativeCode.Get(),w*2,h,bh,frame);JSON reports=JSON::array();
    for(const auto& variant:job["variants"]){const UINT eye=variant["eye"];auto code=Blob(variant["path"]);
        auto actual=Execute(d.Get(),c.Get(),code.Get(),w,h,bh,frame,eye);UINT64 changed=0,decisions=0;double maxError=0;JSON pixels=JSON::array();
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){float a=native[y*w*2+eye*w+x].x,b=actual[y*(w+eye)+eye+x].x;Check(std::isfinite(a)&&std::isfinite(b),"finite noise");
            changed+=a!=b;maxError=std::max(maxError,std::abs(double(a)-b));decisions+=(a<.25f)!=(b<.25f)||(a<.5f)!=(b<.5f)||(a<.75f)!=(b<.75f);}
        for(const auto& point:job["pixels"]){const UINT x=point[0],y=point[1];Check(x<w&&y<h,"pixel range");
            pixels.push_back({{"x",x},{"y",y},{"native",native[y*w*2+eye*w+x].x},{"actual",actual[y*(w+eye)+eye+x].x}});}
        reports.push_back({{"eye",eye},{"label",variant["label"]},{"changed",changed},{"thresholdDecisionsChanged",decisions},{"maxError",maxError},{"pixels",pixels}});
    }
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> data(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());info->GetMessage(i,m,&n);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"D3D warnings");std::ofstream(argv[3])<<JSON({{"passed",true},{"device",argv[1]},{"debugWarnings",warnings},{"width",w},{"height",h},{"bufferHeight",bh},{"frame",frame},{"reports",reports}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
