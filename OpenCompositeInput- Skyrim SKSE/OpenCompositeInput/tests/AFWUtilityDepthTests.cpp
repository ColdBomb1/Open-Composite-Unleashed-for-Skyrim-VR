#include "AFWCompactFeatureFixture.h"
#include "../src/AFWDepthOnlyProgram.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static Ptr<ID3DBlob> Blob(const JSON& binary){
    auto bytes=Read(afw_compact_shader::LongPath(binary.at("path").get<std::string>()));afw_compact_shader::Digest hash{};
    Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},hash)&&
        afw_compact_shader::Hex(hash)==binary.at("sha256").get<std::string>(),"bytecode digest");
    Ptr<ID3DBlob> blob;HR(D3DCreateBlob(bytes.size(),&blob),"blob");memcpy(blob->GetBufferPointer(),bytes.data(),bytes.size());return blob;
}
static std::string VertexSource(ID3DBlob* pixel,UINT eye){
    auto reflection=Reflect(pixel);D3D11_SHADER_DESC sd{};reflection->GetDesc(&sd);
    std::string code="struct O { float4 position:SV_POSITION;";std::string values;
    for(UINT i=0;i<sd.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};reflection->GetInputParameterDesc(i,&p);
        if(p.SystemValueType==D3D_NAME_POSITION)continue;
        UINT count=0;for(UINT bit=p.Mask;bit;bit>>=1)++count;
        const bool integer=p.ComponentType!=D3D_REGISTER_COMPONENT_FLOAT32;
        const auto field="v"+std::to_string(i),type=std::string(integer?"uint":"float")+std::to_string(count);
        code+=(integer?"nointerpolation ":"")+type+" "+field+":"+p.SemanticName+std::to_string(p.SemanticIndex)+";";
        if(integer)values+="o."+field+"="+std::to_string(eye)+";";
        else {std::string value=std::string(p.SemanticName)=="TEXCOORD"&&p.SemanticIndex==2?"float4(.4,1,uv.x,uv.y)":
                std::string(p.SemanticName)=="COLOR"?"float4(1,1,1,.8)":"float4(uv,1,1)";
            values+="o."+field+"="+value+std::string(count==4?"":"."+std::string("xyzw").substr(0,count))+";";}
    }
    return code+"}; O main(uint id:SV_VertexID){O o;float2 uv=float2((id<<1)&2,id&2);o.position=float4(uv*float2(2,-2)+float2(-1,1),.37,1);"+values+"return o;}";
}
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp scene-job report");auto job=JSON::parse(Read(argv[2]));
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug queue");constexpr UINT w=32,h=32;
    D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> depth,staging;HR(d->CreateTexture2D(&td,nullptr,&depth),"depth");
    D3D11_DEPTH_STENCIL_VIEW_DESC dd{};dd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    Ptr<ID3D11DepthStencilView> dsv;HR(d->CreateDepthStencilView(depth.Get(),&dd,&dsv),"dsv");
    td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;HR(d->CreateTexture2D(&td,nullptr,&staging),"staging");
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.Usage=D3D11_USAGE_DEFAULT;td.CPUAccessFlags=0;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    Ptr<ID3D11Texture2D> color;Ptr<ID3D11RenderTargetView> rtv;HR(d->CreateTexture2D(&td,nullptr,&color),"color");HR(d->CreateRenderTargetView(color.Get(),nullptr,&rtv),"rtv");
    std::vector<F4> texels(w*h);for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){float a=(x+.5f)/w;texels[y*w+x]={a,a,a,a};}
    auto texture=Tex(d.Get(),w,h,1,&texels);
    D3D11_SAMPLER_DESC sm{};sm.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;sm.AddressU=sm.AddressV=sm.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sm.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sm,&sampler),"sampler");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=true;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");
    D3D11_DEPTH_STENCIL_DESC ds{};ds.DepthEnable=true;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;ds.DepthFunc=D3D11_COMPARISON_ALWAYS;
    ds.StencilEnable=true;ds.StencilReadMask=ds.StencilWriteMask=255;ds.FrontFace.StencilFunc=ds.BackFace.StencilFunc=D3D11_COMPARISON_ALWAYS;
    ds.FrontFace.StencilPassOp=ds.BackFace.StencilPassOp=D3D11_STENCIL_OP_REPLACE;
    ds.FrontFace.StencilFailOp=ds.FrontFace.StencilDepthFailOp=ds.BackFace.StencilFailOp=ds.BackFace.StencilDepthFailOp=D3D11_STENCIL_OP_KEEP;
    Ptr<ID3D11DepthStencilState> depthState;HR(d->CreateDepthStencilState(&ds,&depthState),"depth state");
    JSON results=JSON::array();UINT cases=0;
    for(const auto& row:job.at("nativeMaterialPrograms")){
        auto original=Blob(row.at("original"));auto refl=Reflect(original.Get());D3D11_SHADER_DESC sd{};refl->GetDesc(&sd);
        // The Utility family has no Effect material constants; only test the new bank entries.
        bool utility=false;for(UINT i=0;i<sd.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};refl->GetResourceBindingDesc(i,&b);utility|=std::string(b.Name)=="AFWDepthUtilityEyeV1";}
        if(!utility)continue;
        auto slice=Blob(row.at("depthOnly"));Check(afw_compact_shader::DepthOnlyCompatible(Bytes(original.Get()),Bytes(slice.Get())),"depth slice ABI");
        UINT populated=0,rejected=0;
        for(UINT eye:{0u,1u}){
            Includes includes;auto vsCode=Compile(includes,VertexSource(original.Get(),eye),-1,{},"vs_5_0");
            Ptr<ID3D11VertexShader> vs;HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"vertex shader");
            for(float threshold:{.2f,.5f,.85f}){
                std::vector<uint32_t> reference;
                for(auto* code:{original.Get(),slice.Get()}){
                    c->ClearState();Constants constants(code);constants.Set("AlphaTestRef",F4{.5f,0,0,.61f});constants.Set("AlphaTestRefRS",F4{threshold});
                    constants.Set("BaseColor",F4{1,1,1,1});constants.Set("PropertyColor",F4{1,1,1,1});
                    for(auto& cb:constants.cbs){D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(cb.bytes.size());bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
                        D3D11_SUBRESOURCE_DATA data{cb.bytes.data()};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&data,&b),"constant buffer");auto raw=b.Get();c->PSSetConstantBuffers(cb.slot,1,&raw);}
                    auto reflection=Reflect(code);D3D11_SHADER_DESC desc{};reflection->GetDesc(&desc);
                    for(UINT i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};reflection->GetResourceBindingDesc(i,&b);
                        if(b.Type==D3D_SIT_TEXTURE){auto raw=texture.srv.Get();Check(b.Dimension==D3D_SRV_DIMENSION_TEXTURE2D,"Utility texture dimension");c->PSSetShaderResources(b.BindPoint,1,&raw);}
                        if(b.Type==D3D_SIT_SAMPLER){auto raw=sampler.Get();c->PSSetSamplers(b.BindPoint,1,&raw);}}
                    Ptr<ID3D11PixelShader> ps;HR(d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&ps),"pixel shader");
                    c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                    auto target=rtv.Get();c->OMSetRenderTargets(1,&target,dsv.Get());c->OMSetDepthStencilState(depthState.Get(),93);c->RSSetState(raster.Get());
                    D3D11_VIEWPORT viewport{0,0,float(w),float(h),0,1};c->RSSetViewports(1,&viewport);c->ClearDepthStencilView(dsv.Get(),3,1,0);c->Draw(3,0);
                    c->CopyResource(staging.Get(),depth.Get());D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"map depth");
                    std::vector<uint32_t> pixels(w*h);for(UINT y=0;y<h;++y)memcpy(pixels.data()+y*w,static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,w*4);c->Unmap(staging.Get(),0);
                    if(code==original.Get()){reference=pixels;for(auto p:pixels){populated+=(p>>24)==93;rejected+=(p>>24)==0;}}
                    else Check(pixels==reference,"original and depth-only depth/stencil exact equality");
                }++cases;
            }
        }
        Check(populated&&rejected,"both accepted and discarded fragments exercised");
        results.push_back({{"sha256",row.at("original").at("sha256")},{"acceptedPixels",populated},{"discardedPixels",rejected}});
    }
    Check(results.size()==11,"eleven Utility depth variants exercised");UINT warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);auto msg=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,msg,&size);
        if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<msg->pDescription<<'\n';}}
    Check(!warnings,"Utility depth debug warnings");std::ofstream(argv[3])<<JSON({{"passed",true},{"variants",results},{"cases",cases},{"bothEyes",true},{"exactDepthStencil",true},{"debugWarnings",warnings}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
