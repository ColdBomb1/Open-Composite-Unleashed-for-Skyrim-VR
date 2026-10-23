// Offline V86: original cached tone-map/VR shaders with private early stencil.
// No live hook, cache patch or runtime eligibility decision is installed here.
#define main AFWUnusedBurleyTestMain
#include "../../OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/tests/AFWBurleyEyeTests.cpp"
#undef main
#include "AFWBandwidthBenchmark.h"
#include <map>
#include <iomanip>
#include <sstream>

static std::vector<char> Bytes(const std::filesystem::path& p){
    std::ifstream f(p,std::ios::binary);Check(bool(f),"missing captured shader");
    return {(std::istreambuf_iterator<char>(f)),{}};
}
static Ptr<ID3DBlob> SmallShader(const char* text,const char* entry){
    Ptr<ID3DBlob> b,e;auto hr=D3DCompile(text,strlen(text),"offline late-color stencil",nullptr,nullptr,
        entry,"ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&b,&e);
    if(FAILED(hr)&&e)std::cerr<<static_cast<const char*>(e->GetBufferPointer());HR(hr);return b;
}
// Compare the actual binding/packing contract, independently of RDEF's compiler
// flags and creator strings. Borrowed reflection children never outlive r.
static void DescribeType(std::ostringstream& out,ID3D11ShaderReflectionType* t){
    D3D11_SHADER_TYPE_DESC d{};HR(t->GetDesc(&d));
    out<<d.Class<<','<<d.Type<<','<<d.Rows<<','<<d.Columns<<','<<d.Elements<<','<<d.Members<<','<<d.Offset<<';';
    for(UINT i=0;i<d.Members;++i){out<<t->GetMemberTypeName(i)<<':';DescribeType(out,t->GetMemberTypeByIndex(i));}
}
static std::map<std::string,std::string> BindingContract(const void* bytes,size_t size){
    Ptr<ID3D11ShaderReflection> r;HR(D3DReflect(bytes,size,IID_PPV_ARGS(&r)));
    D3D11_SHADER_DESC d{};HR(r->GetDesc(&d));std::map<std::string,std::string> result;
    for(UINT i=0;i<d.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};HR(r->GetResourceBindingDesc(i,&b));
        std::ostringstream out;out<<b.Type<<','<<b.BindPoint<<','<<b.BindCount<<','<<b.uFlags<<','<<b.ReturnType<<','<<b.Dimension<<','<<b.NumSamples<<';';
        if(b.Type==D3D_SIT_CBUFFER){auto cb=r->GetConstantBufferByName(b.Name);D3D11_SHADER_BUFFER_DESC bd{};HR(cb->GetDesc(&bd));
            out<<bd.Type<<','<<bd.Size<<','<<bd.Variables<<','<<bd.uFlags<<';';
            for(UINT j=0;j<bd.Variables;++j){auto v=cb->GetVariableByIndex(j);D3D11_SHADER_VARIABLE_DESC vd{};HR(v->GetDesc(&vd));
                out<<vd.Name<<':'<<vd.StartOffset<<','<<vd.Size<<','<<vd.uFlags<<','<<vd.StartTexture<<','<<vd.TextureSize<<','<<vd.StartSampler<<','<<vd.SamplerSize<<';';
                DescribeType(out,v->GetType());
                if(vd.DefaultValue){out<<"default:";const auto p=static_cast<const unsigned char*>(vd.DefaultValue);for(UINT k=0;k<vd.Size;++k)out<<unsigned(p[k])<<',';}
            }
        }
        Check(result.emplace(b.Name,out.str()).second,"duplicate reflected binding");
    }
    return result;
}
struct PixelConstants {
    std::map<UINT,Constants> blocks;
    Ptr<ID3D11ShaderReflection> r; // Constant-buffer reflection is borrowed.
    void Init(ID3D11Device* d,const std::vector<char>& code){
        HR(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&r)));
        D3D11_SHADER_DESC desc{};HR(r->GetDesc(&desc));
        for(UINT i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};HR(r->GetResourceBindingDesc(i,&b));
            if(b.Type==D3D_SIT_CBUFFER){blocks[b.BindPoint].Init(d,r.Get(),b.BindPoint);
                std::cout<<"CB slot="<<b.BindPoint<<" name="<<b.Name<<" bytes="<<blocks[b.BindPoint].data.size()*4<<"\n";}}
    }
    void Set(UINT slot,const char* name,std::initializer_list<float> values){blocks.at(slot).Set(name,values);}
    void Bind(ID3D11DeviceContext* c){for(auto& [slot,b]:blocks){
        c->UpdateSubresource(b.buffer.Get(),0,nullptr,b.data.data(),0,0);auto p=b.buffer.Get();c->PSSetConstantBuffers(slot,1,&p);}}
};
struct Surface {
    Ptr<ID3D11Texture2D> tex;Ptr<ID3D11ShaderResourceView> srv;
    Ptr<ID3D11RenderTargetView> rtv;Ptr<ID3D11DepthStencilView> dsv;
};
static Surface Make(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,UINT flags){
    Surface t;D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=format;td.BindFlags=flags;
    HR(d->CreateTexture2D(&td,nullptr,&t.tex));
    if(flags&D3D11_BIND_RENDER_TARGET)HR(d->CreateRenderTargetView(t.tex.Get(),nullptr,&t.rtv));
    if(flags&D3D11_BIND_DEPTH_STENCIL){D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        HR(d->CreateDepthStencilView(t.tex.Get(),&vd,&t.dsv));}
    if(flags&D3D11_BIND_SHADER_RESOURCE){D3D11_SHADER_RESOURCE_VIEW_DESC vd{};vd.Format=format==DXGI_FORMAT_R24G8_TYPELESS?DXGI_FORMAT_X24_TYPELESS_G8_UINT:format;
        vd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;vd.Texture2D.MipLevels=1;HR(d->CreateShaderResourceView(t.tex.Get(),&vd,&t.srv));}
    return t;
}
static std::vector<uint32_t> Read32(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t){
    D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);td.BindFlags=td.MiscFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging));c->CopyResource(staging.Get(),t);
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m));std::vector<uint32_t> out(size_t(td.Width)*td.Height);
    for(UINT y=0;y<td.Height;++y)memcpy(out.data()+size_t(y)*td.Width,static_cast<const char*>(m.pData)+size_t(y)*m.RowPitch,td.Width*4);
    c->Unmap(staging.Get(),0);return out;
}

#include "../../OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWFinishedEyePost.h"

int main(int argc,char** argv)try{
    Check(argc==3||argc==4,"usage: LateColorStencilTests artifact hardware|warp [benchmark|engine-clamp]");
    const std::filesystem::path root=argv[1];bool benchmark=argc==4&&std::string(argv[3])=="benchmark";
    const bool engineClamp=argc==4&&std::string(argv[3])=="engine-clamp";
    Check(argc==3||benchmark||engineClamp,"invalid test mode");
    Check(std::string(argv[2])=="hardware"||std::string(argv[2])=="warp","invalid device");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[2])=="hardware"?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        benchmark?0:D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    Ptr<ID3D11InfoQueue> messages;if(!benchmark)HR(d.As(&messages));
    Ptr<IDXGIDevice> dxgi;HR(d.As(&dxgi));Ptr<IDXGIAdapter> adapter;HR(dxgi->GetAdapter(&adapter));DXGI_ADAPTER_DESC ad{};HR(adapter->GetDesc(&ad));
    std::wcout<<L"adapter="<<ad.Description<<L"\n";
    const auto vsCode=Bytes(root/"original.vso"),toneCode=Bytes(root/"tonemap.pso"),vrCode=Bytes(root/"fullscreen.pso");
    Ptr<ID3D11VertexShader> vs;std::array<Ptr<ID3D11PixelShader>,2> ps;
    HR(d->CreateVertexShader(vsCode.data(),vsCode.size(),nullptr,&vs));
    HR(d->CreatePixelShader(toneCode.data(),toneCode.size(),nullptr,&ps[0]));HR(d->CreatePixelShader(vrCode.data(),vrCode.size(),nullptr,&ps[1]));
    afw_late_color::TagVertex(vs.Get(),vsCode.data(),vsCode.size());
    afw_late_color::Tag(ps[1].Get(),vrCode.data(),vrCode.size());
    afw_finished_post::FinalColor finalPolicy;
    const auto originalDraw=[](ID3D11DeviceContext* context,UINT count,UINT start,INT base){context->DrawIndexed(count,start,base);};
    afw_probe::ObservedDraw observed;observed.kind=afw_probe::ObservedDraw::Kind::Indexed;observed.count=6;observed.original=reinterpret_cast<uintptr_t>(+originalDraw);
    uint64_t finalPixels=0,finalPoisonChecks=0,scaledFinalPixels=0;
    std::array<Ptr<ID3D11PixelShader>,2> clip;
    Includes includes;includes.overlay=includes.installed=root/"shaders";
    for(unsigned i=0;i<2;++i){
        D3D_SHADER_MACRO defines[]={{"VR","1"},{"PSHADER","1"},{i==0?"BLEND":nullptr,"1"},{nullptr,nullptr}};
        Ptr<ID3DBlob> compiled,error;auto file=root/(i==0?"tonemap-clip.hlsl":"fullscreen-clip.hlsl");
        auto hr=D3DCompileFromFile(file.c_str(),defines,&includes,"main","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&compiled,&error);
        if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr);
        HR(d->CreatePixelShader(compiled->GetBufferPointer(),compiled->GetBufferSize(),nullptr,&clip[i]));
        const auto& original=i==0?toneCode:vrCode;
        const auto originalContract=BindingContract(original.data(),original.size());
        auto clippedContract=BindingContract(compiled->GetBufferPointer(),compiled->GetBufferSize());
        Check(clippedContract.erase("AFWCoverage")==1&&clippedContract.erase("AFWControl")==1,"missing clipping bindings");
        Check(clippedContract==originalContract,"wrapper changed original shader binding contract");
        std::ofstream(root/(i==0?"tonemap-clip.pso":"fullscreen-clip.pso"),std::ios::binary).write(static_cast<const char*>(compiled->GetBufferPointer()),compiled->GetBufferSize());
        // Preserve a rebuild with the same defines/flags, before masking. An
        // external DXBC chunk check compares it to the captured original.
        file=root/"shaders"/(i==0?"ISHDR.hlsl":"ISFullScreenVR.hlsl");
        HR(D3DCompileFromFile(file.c_str(),defines,&includes,"main","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&compiled,&error));
        Check(BindingContract(compiled->GetBufferPointer(),compiled->GetBufferSize())==originalContract,"rebuilt shader packing differs from captured original");
        std::ofstream(root/(i==0?"tonemap-rebuilt.pso":"fullscreen-rebuilt.pso"),std::ios::binary).write(static_cast<const char*>(compiled->GetBufferPointer()),compiled->GetBufferSize());
    }
    PixelConstants tone,vr;tone.Init(d.Get(),toneCode);vr.Init(d.Get(),vrCode);
    tone.Set(2,"Flags",{1,0,0,0});tone.Set(2,"Param",{1,.2f,1,.9f});tone.Set(2,"Cinematic",{.9f,0,1.1f,1});tone.Set(2,"Tint",{1,.98f,.97f,.15f});
    tone.Set(12,"FrameParams",{1,0,0,0});tone.Set(12,"DynamicResolutionParams1",{1,1,1,1});tone.Set(12,"DynamicResolutionParams2",{1,1,1,1});
    vr.Set(2,"FullScreenColor",{.11f,.23f,.37f,.13f});vr.Set(2,"Params0",{.8f,1,0,0});vr.Set(2,"Params1",{.7f,.8f,.123f,1});vr.Set(2,"UpsampleParams",{1,1,1,1});
    const D3D11_INPUT_ELEMENT_DESC layoutDesc[]{
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0}};
    Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(layoutDesc,2,vsCode.data(),vsCode.size(),&layout));
    const float vertices[]{-1,1,0,0,0, 1,1,0,1,0, 1,-1,0,1,1, -1,-1,0,0,1};const uint16_t indices[]{0,1,2,0,2,3};
    Ptr<ID3D11Buffer> vb,ib,control;D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(vertices);bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{vertices,0,0};HR(d->CreateBuffer(&bd,&initial,&vb));bd.ByteWidth=sizeof(indices);bd.BindFlags=D3D11_BIND_INDEX_BUFFER;initial.pSysMem=indices;HR(d->CreateBuffer(&bd,&initial,&ib));
    bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;HR(d->CreateBuffer(&bd,nullptr,&control));
    const char* maskCode=R"(
Texture2D<uint> coverage:register(t0);
Texture2D<uint2> originalStencil:register(t1);
cbuffer Control:register(b13){uint width,height,realEye,passIndex;}
// Unit-scale prototype only. One-texel dilation retains the VR bilinear taps,
// including the stereo seam. Runtime dynamic scaling is NOT qualified here.
void Select(float4 position:SV_Position){
 int2 p=int2(position.xy);bool wanted=(realEye==0?p.x<int(width/2)+1:p.x>=int(width/2)-1);
 if(!wanted){
  [unroll]for(int y=-1;y<=1;++y)[unroll]for(int x=-1;x<=1;++x){
   int2 q=clamp(p+int2(x,y),int2(0,0),int2(width,height)-1);
   wanted=wanted||coverage.Load(int3(q,0))==255;
  }
 }
 if(!wanted||originalStencil.Load(int3(p,0)).y==255)discard;
}
void Hidden(float4 position:SV_Position){
 uint2 p=uint2(position.xy);if((p.x/13+p.y/7+passIndex*3)%31!=0)discard;
}
)";
    Ptr<ID3D11PixelShader> select,hidden;
    auto code=SmallShader(maskCode,"Select");HR(d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&select));
    std::ofstream(root/"select.pso",std::ios::binary).write(static_cast<const char*>(code->GetBufferPointer()),code->GetBufferSize());
    code=SmallShader(maskCode,"Hidden");HR(d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&hidden));
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=FALSE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;dd.DepthFunc=D3D11_COMPARISON_ALWAYS;dd.StencilEnable=TRUE;
    dd.StencilReadMask=dd.StencilWriteMask=255;dd.FrontFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_REPLACE,D3D11_COMPARISON_ALWAYS};dd.BackFace=dd.FrontFace;
    Ptr<ID3D11DepthStencilState> writeStencil,readOriginal,readSelected;HR(d->CreateDepthStencilState(&dd,&writeStencil));
    dd.StencilWriteMask=0;dd.FrontFace.StencilPassOp=D3D11_STENCIL_OP_KEEP;dd.FrontFace.StencilFunc=D3D11_COMPARISON_NOT_EQUAL;dd.BackFace=dd.FrontFace;HR(d->CreateDepthStencilState(&dd,&readOriginal));
    dd.FrontFace.StencilFunc=D3D11_COMPARISON_EQUAL;dd.BackFace=dd.FrontFace;HR(d->CreateDepthStencilState(&dd,&readSelected));
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster));
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.ComparisonFunc=D3D11_COMPARISON_NEVER;sd.MinLOD=-FLT_MAX;sd.MaxLOD=0;
    Ptr<ID3D11SamplerState> linear,point;HR(d->CreateSamplerState(&sd,&linear));sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;HR(d->CreateSamplerState(&sd,&point));
    uint64_t verified=0,nonconstant=0,disabledPixels=0,unsupportedDifferences=0;
    for(UINT width:benchmark?std::vector<UINT>{5156}:std::vector<UINT>{34,66,5156}){
        const UINT height=benchmark?2578:37;const size_t count=size_t(width)*height;
        const std::array<float,4> unitMapping{1,1,engineClamp?float(width-1)/width:1.f,engineClamp?float(height-1)/height:1.f};
        vr.Set(2,"UpsampleParams",{unitMapping[0],unitMapping[1],unitMapping[2],unitMapping[3]});
        Surface scene=Make(d.Get(),width,height,DXGI_FORMAT_R11G11B10_FLOAT,D3D11_BIND_SHADER_RESOURCE);
        Surface bloom=Make(d.Get(),(width+3)/4,(height+3)/4,DXGI_FORMAT_R11G11B10_FLOAT,D3D11_BIND_SHADER_RESOURCE);
        Surface avg=Make(d.Get(),1,1,DXGI_FORMAT_R11G11B10_FLOAT,D3D11_BIND_SHADER_RESOURCE);
        Surface mask=Make(d.Get(),width,height,DXGI_FORMAT_R8_UINT,D3D11_BIND_SHADER_RESOURCE);
        Surface mid=Make(d.Get(),width,height,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET);
        Surface output=Make(d.Get(),width,height,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_RENDER_TARGET);
        std::array<Surface,2> originalDepth;
        for(auto& t:originalDepth)t=Make(d.Get(),width,height,DXGI_FORMAT_R24G8_TYPELESS,D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE);
        Surface selected=Make(d.Get(),width,height,DXGI_FORMAT_R24G8_TYPELESS,D3D11_BIND_DEPTH_STENCIL);
        std::vector<uint32_t> color(count);for(size_t i=0;i<count;++i)color[i]=(704+UINT(i*11%320))|((704+UINT(i*7%320))<<11)|((352+UINT(i*19%160))<<22);
        c->UpdateSubresource(scene.tex.Get(),0,nullptr,color.data(),width*4,0);
        c->UpdateSubresource(bloom.tex.Get(),0,nullptr,color.data(),((width+3)/4)*4,0);
        const uint32_t exposure=960u|(960u<<11)|(480u<<22);c->UpdateSubresource(avg.tex.Get(),0,nullptr,&exposure,4,0);
        const UINT stride=20,offset=0;auto v=vb.Get();c->IASetVertexBuffers(0,1,&v,&stride,&offset);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);
        c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->VSSetShader(vs.Get(),nullptr,0);
        c->RSSetState(raster.Get());D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};c->RSSetViewports(1,&vp);
        auto controlPtr=control.Get();c->PSSetConstantBuffers(13,1,&controlPtr);
        auto unbind=[&]{ID3D11ShaderResourceView* nil[3]{};c->PSSetShaderResources(0,3,nil);c->OMSetRenderTargets(0,nullptr,nullptr);};
        for(UINT pass=0;pass<2;++pass){const UINT cb[]{width,height,0,pass};c->UpdateSubresource(control.Get(),0,nullptr,cb,0,0);
            c->ClearDepthStencilView(originalDepth[pass].dsv.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,.75f,0);
            c->OMSetRenderTargets(0,nullptr,originalDepth[pass].dsv.Get());c->OMSetDepthStencilState(writeStencil.Get(),255);c->PSSetShader(hidden.Get(),nullptr,0);c->DrawIndexed(6,0,0);unbind();}
        const auto originalA=Read32(d.Get(),c.Get(),originalDepth[0].tex.Get()),originalB=Read32(d.Get(),c.Get(),originalDepth[1].tex.Get());
        for(UINT eye=0;eye<2;++eye)for(UINT density:benchmark?std::vector<UINT>{0,10,50,100}:std::vector<UINT>{0,1,10,100}){
            // Both tone-map branches in correctness; one unchanged workload in timings.
            if(!benchmark)tone.Set(2,"Param",{1,.2f,density==1?0.f:1.f,.9f});
            std::vector<uint8_t> covered(count,0);
            for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){
                // Both-eye native-player masks, plus isolated boundary pixels.
                bool on=density==100||(density&&y<height*density/100);
                if(density&&density<100&&(x==0||x==width/2||x==width-1))on=true;
                covered[size_t(y)*width+x]=on?255:0;
            }
            c->UpdateSubresource(mask.tex.Get(),0,nullptr,covered.data(),width,0);
            UINT cb[]{width,height,eye,1};c->UpdateSubresource(control.Get(),0,nullptr,cb,0,0);
            auto draw=[&](unsigned variant){
                const bool candidate=variant==1;
                auto coverageView=mask.srv.Get();c->PSSetShaderResources(126,1,&coverageView);
                for(UINT pass=0;pass<2;++pass){
                    auto& target=pass?output:mid;
                    if(candidate){
                        unbind();c->ClearDepthStencilView(selected.dsv.Get(),D3D11_CLEAR_STENCIL,0,0);
                        c->OMSetRenderTargets(0,nullptr,selected.dsv.Get());c->OMSetDepthStencilState(writeStencil.Get(),1);
                        ID3D11ShaderResourceView* views[]{mask.srv.Get(),originalDepth[pass].srv.Get()};c->PSSetShaderResources(0,2,views);
                        c->PSSetShader(select.Get(),nullptr,0);c->DrawIndexed(6,0,0);unbind();
                    }
                    auto rt=target.rtv.Get();c->OMSetRenderTargets(1,&rt,candidate?selected.dsv.Get():originalDepth[pass].dsv.Get());
                    c->OMSetDepthStencilState(candidate?readSelected.Get():readOriginal.Get(),candidate?1:255);
                    c->PSSetShader(variant==2?clip[pass].Get():ps[pass].Get(),nullptr,0);
                    if(pass==0){tone.Bind(c.Get());ID3D11ShaderResourceView* inputs[]{bloom.srv.Get(),scene.srv.Get(),avg.srv.Get()};c->PSSetShaderResources(0,3,inputs);
                        ID3D11SamplerState* samplers[]{linear.Get(),point.Get(),linear.Get()};c->PSSetSamplers(0,3,samplers);}
                    else {vr.Bind(c.Get());auto input=mid.srv.Get();c->PSSetShaderResources(0,1,&input);auto sampler=linear.Get();c->PSSetSamplers(0,1,&sampler);}
                    if(variant==3&&pass==1)Check(finalPolicy.Issue(c.Get(),observed,eye),"original final pass rejected");
                    else c->DrawIndexed(6,0,0);unbind();
                }
            };
            auto reset=[&]{const float poison[]{.831f,.247f,.619f,.153f};c->ClearRenderTargetView(mid.rtv.Get(),poison);c->ClearRenderTargetView(output.rtv.Get(),poison);};
            reset();draw(0);const auto expected=Read32(d.Get(),c.Get(),output.tex.Get());
            for(unsigned variant=1;variant<=2;++variant){
                reset();draw(variant);const auto actual=Read32(d.Get(),c.Get(),output.tex.Get());
                for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){const size_t i=size_t(y)*width+x;
                    if(x/(width/2)==eye||covered[i]){Check(expected[i]==actual[i],"retained late-color pixel differs from original two-pass result");++verified;}
                    nonconstant+=expected[i]!=expected[0];}
                if(benchmark){std::string label="variant"+std::to_string(variant)+"_eye"+std::to_string(eye)+"_coverage"+std::to_string(density);
                    BandwidthBenchmark(d.Get(),c.Get(),label.c_str(),[&](bool opt){draw(opt?variant:0);},true);}
            }
            if(!benchmark){
                reset();const auto poison=Read32(d.Get(),c.Get(),output.tex.Get());draw(3);
                const auto final=Read32(d.Get(),c.Get(),output.tex.Get());const auto region=afw_finished_post::FinalColor::Region(width,height,eye);
                for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){const auto i=size_t(y)*width+x;
                    if(x>=region.left&&x<region.right){Check(final[i]==expected[i],"selected original final pixel differs");++finalPixels;}
                    else{Check(final[i]==poison[i],"unused final pixel touched");++finalPoisonChecks;}}
                // Disabled clipping must preserve the whole output even when
                // VR sampling is non-unit, including the otherwise omitted eye.
                vr.Set(2,"UpsampleParams",{.73f,.81f,.69f,.77f});
                reset();draw(0);const auto scaledExpected=Read32(d.Get(),c.Get(),output.tex.Get());
                reset();draw(3);const auto scaledFinal=Read32(d.Get(),c.Get(),output.tex.Get());
                for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x)if(x/(width/2)==eye){
                    const auto i=size_t(y)*width+x;Check(scaledFinal[i]==scaledExpected[i],"selected final used a guessed sampling map");++scaledFinalPixels;}
                cb[3]=0;c->UpdateSubresource(control.Get(),0,nullptr,cb,0,0);
                reset();draw(2);const auto disabled=Read32(d.Get(),c.Get(),output.tex.Get());
                Check(disabled==scaledExpected,"disabled wrapper differs from full original scaled output");disabledPixels+=count;
                // Positive control: this unit-halo prototype MUST NOT be called
                // safe for non-unit mapping. Show the poison reaches retained
                // pixels when incorrectly enabled; this is not a runtime gate.
                cb[3]=1;c->UpdateSubresource(control.Get(),0,nullptr,cb,0,0);
                reset();draw(2);const auto incorrectlyScaled=Read32(d.Get(),c.Get(),output.tex.Get());
                for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){const size_t j=size_t(y)*width+x;
                    if(x/(width/2)==eye||covered[j])unsupportedDifferences+=incorrectlyScaled[j]!=scaledExpected[j];}
                vr.Set(2,"UpsampleParams",{unitMapping[0],unitMapping[1],unitMapping[2],unitMapping[3]});
            }
        }
        Check(Read32(d.Get(),c.Get(),originalDepth[0].tex.Get())==originalA,"original tone-map depth/stencil modified");
        Check(Read32(d.Get(),c.Get(),originalDepth[1].tex.Get())==originalB,"original VR depth/stencil modified");
        unbind();
    }
    if(!benchmark){Check(finalPixels&&finalPoisonChecks&&scaledFinalPixels,"missing selected-final controls");
        std::cout<<"FINAL POST PASS selectedPixels="<<finalPixels<<" untouchedPartnerPixels="<<finalPoisonChecks<<" nonunitSelectedPixels="<<scaledFinalPixels<<" originalFinalBytecode=1 originalToneFull=1 noSamplingMapChanges=1\n";}
    Check(nonconstant>1000,"vacuous constant-color oracle");
    if(!benchmark)Check(disabledPixels>0&&unsupportedDifferences>0,"missing scaled fallback or unsafe-mapping positive control");
    c->ClearState();c->Flush();
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;HR(messages->GetMessage(i,nullptr,&n));std::vector<char> bytes(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(messages->GetMessage(i,m,&n));
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<"\n";Check(false,"D3D debug warning/error");}}
    std::cout<<"PASS engineClamp="<<engineClamp<<" checks="<<checks<<" retainedPixels="<<verified<<" nonconstantPixels="<<nonconstant<<" disabledPixels="<<disabledPixels<<" unsupportedDifferences="<<unsupportedDifferences<<" referenceOriginalBytecode=1 stencilOriginalBytecode=1 unitScaleOnly=1 offlineOnly=1\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
