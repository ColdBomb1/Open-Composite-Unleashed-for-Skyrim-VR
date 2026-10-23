#define main AFWUnusedBurleyTestMain
#include "AFWBurleyEyeTests.cpp"
#undef main
#include <map>
#include <sstream>
#include "../src/AFWPendingTone.h"
#include "../src/AFWPostOperationGuard.h"
#include "../src/AFWTransferObserver.h"
#include "../src/AFWColorClearObserver.h"
#include "../src/AFWDepthClearObserver.h"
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


static afw_finished_post::PendingTone* live=nullptr;
static uint64_t issuances=0;
static void NativeDraw(ID3D11DeviceContext* c,UINT n,UINT a,INT b){++issuances;c->DrawIndexed(n,a,b);}
static void Operation(ID3D11DeviceContext* c){if(live)live->Flush(c);}
static void Mutation(ID3D11DeviceContext* c,ID3D11Resource* r,bool write){if(live){if(write)live->BeforeWrite(c,r);else live->Flush(c);}}
static bool Consume(ID3D11DeviceContext* c,void*){return live->Consume(c);}
int main(int argc,char**argv)try{
    Check(argc==3,"usage: PendingToneTests capturedOriginalShaderDirectory hardware|warp");
    Check(std::string(argv[2])=="hardware"||std::string(argv[2])=="warp","device argument");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,std::string(argv[2])=="hardware"?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,
        nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    Ptr<ID3D11InfoQueue> warnings;HR(d.As(&warnings));
    afw_finished_post::PendingTone policy;live=&policy;Check(policy.Init(c.Get()),"pending init");
    Check(afw_finished_post::PostOperationGuard<>::Attach(c.Get(),Mutation),"operation guard");
    Check(afw_probe::TransferObserver::Attach(c.Get())&&afw_probe::ColorClearObserver<>::AttachProfiler(c.Get())&&
        afw_probe::DepthClearObserver<>::AttachProfiler(c.Get()),"transfer guards");
    afw_render_detail::beforeOperation=Operation;
    const std::filesystem::path root=argv[1];const auto vc=Bytes(root/"original.vso"),tc=Bytes(root/"tonemap.pso"),fc=Bytes(root/"fullscreen.pso");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> tonePS,finalPS;
    HR(d->CreateVertexShader(vc.data(),vc.size(),nullptr,&vs));HR(d->CreatePixelShader(tc.data(),tc.size(),nullptr,&tonePS));
    HR(d->CreatePixelShader(fc.data(),fc.size(),nullptr,&finalPS));afw_late_color::TagVertex(vs.Get(),vc.data(),vc.size());
    afw_late_color::Tag(tonePS.Get(),tc.data(),tc.size());afw_late_color::Tag(finalPS.Get(),fc.data(),fc.size());
    PixelConstants tone,vr;tone.Init(d.Get(),tc);vr.Init(d.Get(),fc);
    tone.Set(2,"Flags",{1,0,0,0});tone.Set(2,"Param",{1,.2f,1,.9f});tone.Set(2,"Cinematic",{.9f,0,1.1f,1});tone.Set(2,"Tint",{1,.98f,.97f,.15f});
    tone.Set(12,"FrameParams",{1,0,0,0});tone.Set(12,"DynamicResolutionParams1",{1,1,1,1});tone.Set(12,"DynamicResolutionParams2",{1,1,1,1});
    vr.Set(2,"FullScreenColor",{.11f,.23f,.37f,.13f});vr.Set(2,"Params0",{.8f,1,0,0});vr.Set(2,"Params1",{.7f,.8f,.123f,1});
    const D3D11_INPUT_ELEMENT_DESC elements[]{
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0}};
    Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(elements,2,vc.data(),vc.size(),&layout));
    const float vertices[]{-1,1,0,0,0,1,1,0,1,0,1,-1,0,1,1,-1,-1,0,0,1};const uint16_t indices[]{0,1,2,0,2,3};
    Ptr<ID3D11Buffer> vb,ib;D3D11_BUFFER_DESC bd{};bd.ByteWidth=80;bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA init{vertices,0,0};HR(d->CreateBuffer(&bd,&init,&vb));bd.ByteWidth=12;bd.BindFlags=D3D11_BIND_INDEX_BUFFER;init.pSysMem=indices;HR(d->CreateBuffer(&bd,&init,&ib));
    Ptr<ID3D11DepthStencilState> depth;D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthFunc=D3D11_COMPARISON_ALWAYS;HR(d->CreateDepthStencilState(&dd,&depth));
    Ptr<ID3D11RasterizerState> raster;D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;HR(d->CreateRasterizerState(&rd,&raster));
    Ptr<ID3D11SamplerState> linear,point;D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.ComparisonFunc=D3D11_COMPARISON_NEVER;sd.MaxLOD=FLT_MAX;
    HR(d->CreateSamplerState(&sd,&linear));sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;HR(d->CreateSamplerState(&sd,&point));
    afw_probe::ObservedDraw draw;draw.kind=afw_probe::ObservedDraw::Kind::Indexed;draw.count=6;draw.original=reinterpret_cast<uintptr_t>(NativeDraw);
    afw_finished_post::FinalColor final;
    uint64_t pixels=0,poisonPixels=0,variation=0;
    for(UINT width:{34u,258u,7294u}){
        const UINT height=width==7294?17:37;
        auto scene=Make(d.Get(),width,height,DXGI_FORMAT_R11G11B10_FLOAT,D3D11_BIND_SHADER_RESOURCE);
        auto bloom=Make(d.Get(),(width+3)/4,(height+3)/4,DXGI_FORMAT_R11G11B10_FLOAT,D3D11_BIND_SHADER_RESOURCE);
        auto avg=Make(d.Get(),2,2,DXGI_FORMAT_R11G11B10_FLOAT,D3D11_BIND_SHADER_RESOURCE);
        auto mid=Make(d.Get(),width,height,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET);
        auto out=Make(d.Get(),width,height,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_RENDER_TARGET);
        std::vector<uint32_t> color(size_t(width)*height);for(size_t i=0;i<color.size();++i)color[i]=(704+UINT(i*11%320))|((704+UINT(i*7%320))<<11)|((352+UINT(i*19%160))<<22);
        c->UpdateSubresource(scene.tex.Get(),0,nullptr,color.data(),width*4,0);c->UpdateSubresource(bloom.tex.Get(),0,nullptr,color.data(),((width+3)/4)*4,0);
        const uint32_t exposure[]{960u|(960u<<11)|(480u<<22),960u|(960u<<11)|(480u<<22),960u|(960u<<11)|(480u<<22),960u|(960u<<11)|(480u<<22)};
        c->UpdateSubresource(avg.tex.Get(),0,nullptr,exposure,8,0);
        auto unbind=[&]{ID3D11ShaderResourceView* nil[3]{};c->PSSetShaderResources(0,3,nil);c->OMSetRenderTargets(0,nullptr,nullptr);};
        auto setup=[&]{auto* v=vb.Get();UINT stride=20,off=0;c->IASetVertexBuffers(0,1,&v,&stride,&off);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);
            c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->VSSetShader(vs.Get(),nullptr,0);
            c->OMSetDepthStencilState(depth.Get(),0);c->OMSetBlendState(nullptr,nullptr,UINT_MAX);c->RSSetState(raster.Get());D3D11_VIEWPORT vport{0,0,float(width),float(height),0,1};c->RSSetViewports(1,&vport);};
        Ptr<ID3D11DeviceContext1> rangedContext;HR(c.As(&rangedContext));
        std::array<Ptr<ID3D11Buffer>,3> rangedBuffers;const UINT slots[]{2,6,12},offsets[]{16,32,16},counts[]{32,80,96};
        for(UINT j=0;j<3;++j){D3D11_BUFFER_DESC desc{};desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;desc.ByteWidth=4096;HR(d->CreateBuffer(&desc,nullptr,&rangedBuffers[j]));}
        auto toneBind=[&]{unbind();setup();tone.Bind(c.Get());auto* rt=mid.rtv.Get();c->OMSetRenderTargets(1,&rt,nullptr);c->PSSetShader(tonePS.Get(),nullptr,0);
            for(UINT j=0;j<3;++j){c->CopySubresourceRegion(rangedBuffers[j].Get(),0,offsets[j]*16,0,0,tone.blocks.at(slots[j]).buffer.Get(),0,nullptr);
                auto* cb=rangedBuffers[j].Get();rangedContext->PSSetConstantBuffers1(slots[j],1,&cb,&offsets[j],&counts[j]);}
            ID3D11ShaderResourceView* s[]{bloom.srv.Get(),scene.srv.Get(),avg.srv.Get()};c->PSSetShaderResources(0,3,s);ID3D11SamplerState* ss[]{linear.Get(),point.Get(),linear.Get()};c->PSSetSamplers(0,3,ss);};
        auto finalBind=[&](const std::array<float,4>& map){unbind();setup();vr.Set(2,"UpsampleParams",{map[0],map[1],map[2],map[3]});vr.Bind(c.Get());
            auto* rt=out.rtv.Get();c->OMSetRenderTargets(1,&rt,nullptr);c->PSSetShader(finalPS.Get(),nullptr,0);auto* s=mid.srv.Get();c->PSSetShaderResources(0,1,&s);auto* ss=linear.Get();c->PSSetSamplers(0,1,&ss);};
        const float poison[]{.831f,.247f,.619f,.153f};
        for(UINT eye=0;eye<2;++eye)for(const auto& map:std::array<std::array<float,4>,5>{{{1,1,1,1},{.83f,.77f,.81f,.72f},{1.19f,1.1f,.98f,.93f},{1,1,float(width-1)/width,float(height-1)/height},{0,0,0,0}}}){
            unbind();c->ClearRenderTargetView(mid.rtv.Get(),poison);c->ClearRenderTargetView(out.rtv.Get(),poison);
            toneBind();draw.Replay(c.Get());finalBind(map);draw.Replay(c.Get());unbind();const auto expected=Read32(d.Get(),c.Get(),out.tex.Get());
            c->ClearRenderTargetView(mid.rtv.Get(),poison);c->ClearRenderTargetView(out.rtv.Get(),poison);const auto untouched=Read32(d.Get(),c.Get(),out.tex.Get());
            toneBind();const auto before=issuances;Check(policy.Queue(c.Get(),draw,eye)&&policy.Pending()&&issuances==before,"queue issued original early");
            // Later native constant uploads must not alter the deferred tone.
            for(auto&[slot,block]:tone.blocks){std::vector<float> zero(block.data.size());c->UpdateSubresource(block.buffer.Get(),0,nullptr,zero.data(),0,0);}
            std::array<float,1024> allZero{};for(auto& cb:rangedBuffers)c->UpdateSubresource(cb.Get(),0,nullptr,allZero.data(),0,0);
            Check(policy.Pending(),"safe CB upload flushed tone");
            finalBind(map);policy.SetMap(vr.blocks.at(2).data.data());
            Ptr<ID3D11PixelShader> oldPS;c->PSGetShader(&oldPS,nullptr,nullptr);Ptr<ID3D11Buffer> oldCB;UINT oldFirst{},oldCount{};
            Ptr<ID3D11DeviceContext1> c1;HR(c.As(&c1));c1->PSGetConstantBuffers1(2,1,&oldCB,&oldFirst,&oldCount);
            Check(final.Issue(c.Get(),draw,eye,Consume,nullptr)&&!policy.Pending()&&issuances==before+2,"deferred originals not each issued once");
            Ptr<ID3D11PixelShader> restored;c->PSGetShader(&restored,nullptr,nullptr);Ptr<ID3D11Buffer> cb;UINT first{},count{};c1->PSGetConstantBuffers1(2,1,&cb,&first,&count);
            Check(restored==oldPS&&cb==oldCB&&first==oldFirst&&count==oldCount,"caller bindings not restored");
            for(UINT j=1;j<3;++j){Ptr<ID3D11Buffer> restoredRange;rangedContext->PSGetConstantBuffers1(slots[j],1,&restoredRange,&first,&count);
                Check(restoredRange==rangedBuffers[j]&&first==offsets[j]&&count==counts[j],"nonzero range not restored");}
            unbind();const auto actual=Read32(d.Get(),c.Get(),out.tex.Get());const auto r=afw_finished_post::FinalColor::Region(width,height,eye);
            for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){size_t i=size_t(y)*width+x;
                if(x>=UINT(r.left)&&x<UINT(r.right)){Check(actual[i]==expected[i],"selected original two-pass pixel mismatch");++pixels;variation+=actual[i]!=actual[size_t(y)*width+UINT(r.left)];}
                else{Check(actual[i]==untouched[i],"partner written");++poisonPixels;}}
        }
        // Both missing maps and actual intervening resource operations produce
        // the full original tone image, before that operation observes it.
        unbind();c->ClearRenderTargetView(mid.rtv.Get(),poison);toneBind();draw.Replay(c.Get());unbind();const auto fullExpected=Read32(d.Get(),c.Get(),mid.tex.Get());
        for(UINT operation=0;operation<8;++operation){
            c->ClearRenderTargetView(mid.rtv.Get(),poison);toneBind();Check(policy.Queue(c.Get(),draw,0),"fallback queue");
            if(operation==0){finalBind({1,1,1,1});Check(policy.Consume(c.Get()),"missing-map fallback");}
            else if(operation==1){unbind();auto copy=Make(d.Get(),width,height,DXGI_FORMAT_R8G8B8A8_UNORM,0);c->CopyResource(copy.tex.Get(),mid.tex.Get());Check(Read32(d.Get(),c.Get(),copy.tex.Get())==fullExpected,"copy consumed deferred poison");}
            else if(operation==2){policy.BeforeWrite(c.Get(),scene.tex.Get());}
            else if(operation==3){finalBind({1,1,1,1});policy.SetMap(vr.blocks.at(2).data.data());auto* p=point.Get();c->PSSetSamplers(0,1,&p);Check(policy.Consume(c.Get()),"unknown sampler fallback");}
            else if(operation==4){finalBind({1,1,1,1});policy.SetMap(vr.blocks.at(2).data.data());auto* wrong=scene.srv.Get();c->PSSetShaderResources(0,1,&wrong);Check(policy.Consume(c.Get()),"wrong consumer fallback");}
            else if(operation==5){finalBind({1,1,1,1});policy.SetMap(vr.blocks.at(2).data.data());auto& block=vr.blocks.at(2);c->UpdateSubresource(block.buffer.Get(),0,nullptr,block.data.data(),0,0);
                const auto fullBefore=policy.full;Check(policy.Consume(c.Get())&&policy.full==fullBefore+1,"later map upload used stale CPU witness");}
            else if(operation==6){finalBind({1,1,1,1});policy.SetMap(vr.blocks.at(2).data.data());D3D11_BUFFER_DESC desc{};desc.ByteWidth=64;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA initial{vr.blocks.at(2).data.data(),0,0};Ptr<ID3D11Buffer> alternate;HR(d->CreateBuffer(&desc,&initial,&alternate));auto* cb=alternate.Get();c->PSSetConstantBuffers(2,1,&cb);
                const auto fullBefore=policy.full;Check(policy.Consume(c.Get())&&policy.full==fullBefore+1,"different actual parameter binding accepted");}
            else{Ptr<ID3D11Query> query;D3D11_QUERY_DESC desc{D3D11_QUERY_OCCLUSION,0};HR(d->CreateQuery(&desc,&query));c->Begin(query.Get());Check(!policy.Pending(),"query boundary did not flush original tone");c->End(query.Get());}
            Check(!policy.Pending(),"operation did not flush");unbind();Check(Read32(d.Get(),c.Get(),mid.tex.Get())==fullExpected,"full fallback pixels differ");
        }
        unbind();
    }
    D3D11_RECT r{};float invalid[]{NAN,1,1,1};Check(!afw_finished_post::PendingTone::Footprint(34,37,0,invalid,r),"NaN mapping accepted");
    Check(variation>100&&pixels&&poisonPixels&&policy.cropped&&policy.full==24&&policy.queued==policy.cropped+policy.full&&policy.eyeDraws[0]&&policy.eyeDraws[1],"missing nonvacuous coverage");
    for(UINT64 i=0;i<warnings->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T size{};HR(warnings->GetMessage(i,nullptr,&size));std::vector<char> bytes(size);auto* msg=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(warnings->GetMessage(i,msg,&size));
        if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<msg->pDescription<<"\n";Check(false,"D3D warning");}}
    std::cout<<"PENDING TONE PASS device="<<argv[2]<<" selectedPixels="<<pixels<<" poisonPixels="<<poisonPixels<<" cropped="<<policy.cropped<<" full="<<policy.full
        <<" originalShaders=1 originalIssuance=1 currentMap=1 frozenConstants=1 stateExact=1 fullFallback=1 noD3DWarnings=1\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
