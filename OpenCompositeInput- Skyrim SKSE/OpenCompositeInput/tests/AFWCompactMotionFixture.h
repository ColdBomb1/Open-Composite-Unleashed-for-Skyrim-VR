#pragma once
// Alternating geometry/sky columns exercise partial motion writes through the
// production raster stream, including the odd-width right-eye raster phase.
struct MotionGeometry {
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    Ptr<ID3D11InputLayout> layout;Ptr<ID3D11Buffer> vertices;Ptr<ID3D11RasterizerState> raster;
    std::map<std::string,afw_compact_trial::Program> programs;
    JSON state,command={{"kind",3},{"count",6},{"instances",2},{"start",0},{"base",0},{"firstInstance",0}};
    explicit MotionGeometry(ID3D11Device* d){
        const char* text=R"(
namespace SharedData {cbuffer SharedData:register(b5){float4 BufferDim;};}
struct V {float4 position:SV_Position;nointerpolation uint eye:TEXCOORD0;};
#ifdef VSHADER
V main(float2 position:POSITION,uint inst:SV_InstanceID){V v;
#ifdef AFW_COMPACT_EYE
v.eye=AFW_COMPACT_EYE;
#else
v.eye=inst%2;position.x=position.x*.5+(v.eye==0?-.5:.5);
#endif
v.position=float4(position,.5,1);return v;}
#else
float2 main(V v):SV_Target0 {
#ifdef AFW_COMPACT_EYE
uint x=uint(v.position.x-AFW_COMPACT_EYE);
#else
uint x=uint(v.position.x)%(uint(SharedData::BufferDim.x)/2);
#endif
if((x%2)!=0)discard;
return float2(-.125-v.eye*.125,.25+float(x%4)*.0625);
}
#endif
)";
        for(unsigned stage=0;stage<2;++stage){
            afw_compact_trial::Program program;afw_compact_shader::Key key;key.stage=afw_compact_shader::Stage(stage);
            for(int eye=-1;eye<2;++eye){
                std::string e=std::to_string(eye);std::vector<D3D_SHADER_MACRO> macros;
                if(!stage)macros.push_back({"VSHADER","1"});if(eye>=0)macros.push_back({"AFW_COMPACT_EYE",e.c_str()});macros.push_back({nullptr,nullptr});
                Ptr<ID3DBlob> code,error;HRESULT hr=D3DCompile(text,strlen(text),nullptr,macros.data(),nullptr,"main",stage?"ps_5_0":"vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
                if(FAILED(hr))throw std::runtime_error(error?static_cast<const char*>(error->GetBufferPointer()):"motion shader");
                const auto bytes=Bytes(code.Get());
                if(eye<0){program.original.assign(bytes.begin(),bytes.end());Check(afw_compact_shader::Hash(bytes,key.nativeCode),"motion hash");
                    key.sourceTree=key.recipe=key.compiler=key.nativeCode;
                    if(stage)HR(d->CreatePixelShader(bytes.data(),bytes.size(),nullptr,&ps),"motion PS");
                    else HR(d->CreateVertexShader(bytes.data(),bytes.size(),nullptr,&vs),"motion VS");
                }else program.cameras[eye]={key,unsigned(eye),{bytes.begin(),bytes.end()}};
            }
            program.probeRasterPhase=stage==1;const auto hash=afw_compact_shader::Hex(key.nativeCode);
            state[stage?"ps":"vs"]={{"sha256",hash},{"bindings",JSON::array()}};
            if(!stage){
                D3D11_INPUT_ELEMENT_DESC element{"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
                HR(d->CreateInputLayout(&element,1,program.original.data(),program.original.size(),&layout),"motion layout");
                afw_input_layout::Element meta{};strcpy_s(meta.semantic,"POSITION");meta.format=element.Format;
                HR(layout->SetPrivateData(afw_input_layout::Layout,sizeof(meta),&meta),"motion layout metadata");
            }
            programs.emplace(hash,std::move(program));
        }
        state["kind"]="raster";
        const float v[]{-1,-1,-1,1,1,1,-1,-1,1,1,1,-1};D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(v);b.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA data{v};HR(d->CreateBuffer(&b,&data,&vertices),"motion vertices");
        D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;r.DepthClipEnable=TRUE;
        HR(d->CreateRasterizerState(&r,&raster),"motion raster");
    }
    void Bind(ID3D11DeviceContext* c,ID3D11Buffer* cb,ID3D11RenderTargetView* output,ID3D11DepthStencilView* depth){
        c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->PSSetConstantBuffers(5,1,&cb);
        c->IASetInputLayout(layout.Get());auto v=vertices.Get();UINT stride=8,offset=0;c->IASetVertexBuffers(0,1,&v,&stride,&offset);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->RSSetState(raster.Get());
        const D3D11_VIEWPORT viewport{0,0,98,27,0,1};c->RSSetViewports(1,&viewport);c->OMSetRenderTargets(1,&output,depth);
    }
};
