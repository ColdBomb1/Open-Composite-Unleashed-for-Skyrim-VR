#include "AFWCompactFeatureFixture.h"
#include "../src/AFWDirectStereoPlans.h"
#include "../src/AFWDirectStereoCompute.h"
#include "../src/AFWUIShaderCapture.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static constexpr const char* Vertex=R"(
cbuffer Camera:register(b12){float4 offsets[2];}
struct V{float4 p:SV_Position;float4 color:COLOR0;};
V main(float2 p:POSITION,float4 object:TEXCOORD4,uint instance:SV_InstanceID){
#ifdef AFW_COMPACT_EYE
uint eye=AFW_COMPACT_EYE;
#else
uint eye=instance&1;
#endif
V o;o.p=float4(p+object.xy+offsets[eye].xy,0,1);
o.p.x=o.p.x*.5+eye-.5; // BOTH versions keep native packed placement.
o.color=float4(object.z,offsets[eye].z,eye,1);return o;
})";
static D3D11_QUERY_DATA_PIPELINE_STATISTICS ReadStats(ID3D11DeviceContext* c,ID3D11Query* q){
    D3D11_QUERY_DATA_PIPELINE_STATISTICS s{};c->Flush();auto deadline=GetTickCount64()+30000;
    HRESULT hr;while((hr=c->GetData(q,&s,sizeof(s),0))==S_FALSE){Check(GetTickCount64()<deadline,"query timeout");SwitchToThread();}
    HR(hr,"query result");return s;
}
#include "AFWDirectStereoPostFixture.h"
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp report.json");const bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device argument");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug queue");
    Check(afw_ui_capture::LayoutHooks::Attach(d.Get()),"layout descriptors");
    Includes inc;auto native=Compile(inc,Vertex,-1,{},"vs_5_0");
    auto pixel=Compile(inc,"float4 main(float4 p:SV_Position,float4 color:COLOR0):SV_Target{return color;}",-1,{},"ps_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    HR(d->CreateVertexShader(native->GetBufferPointer(),native->GetBufferSize(),nullptr,&vs),"native VS");
    Check(afw_ui_capture::Store(vs.Get(),afw_ui_capture::Bytecode,native->GetBufferPointer(),UINT(native->GetBufferSize())),"observed creation bytecode");
    HR(d->CreatePixelShader(pixel->GetBufferPointer(),pixel->GetBufferSize(),nullptr,&ps),"native PS");
    afw_compact_shader::Key key;key.stage=afw_compact_shader::Stage::Vertex;
    Check(afw_compact_shader::Hash(Bytes(native.Get()),key.nativeCode),"native code hash");key.sourceTree=key.recipe=key.compiler=key.nativeCode;
    std::array<afw_compact_shader::Code,2> codes;
    for(unsigned e=0;e<2;++e){auto blob=Compile(inc,Vertex,e,{},"vs_5_0");auto bytes=Bytes(blob.Get());codes[e]={key,e,{bytes.begin(),bytes.end()}};}
    auto buffer=[&](const void* data,UINT size,UINT bind){D3D11_BUFFER_DESC bd{};bd.ByteWidth=size;bd.BindFlags=bind;
        D3D11_SUBRESOURCE_DATA init{data};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&init,&b),"buffer");return b;};
    const float vertices[]={9,9, -.041f,-.061f, .052f,-.061f, -.041f,.071f};
    const UINT indices[]={99,1,2,3};
    auto vb=buffer(vertices,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER),ib=buffer(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER);
    std::array<F4,32> objects{};for(UINT i=0;i<objects.size();++i)objects[i]={-.8f+.21f*(i%8),-.7f+.43f*(i/8),.02f+.025f*i,1};
    auto instances=buffer(objects.data(),sizeof(objects),D3D11_BIND_VERTEX_BUFFER);
    F4 cameras[]={{-.03f,.05f,.17f,1},{.06f,-.07f,.43f,1}};auto cb=buffer(cameras,sizeof(cameras),D3D11_BIND_CONSTANT_BUFFER);
    D3D11_QUERY_DESC qd{D3D11_QUERY_PIPELINE_STATISTICS,0};Ptr<ID3D11Query> query;HR(d->CreateQuery(&qd,&query),"statistics");
    uint64_t nativeVertices=0,selectedVertices=0,pixels=0,covered=0;unsigned cases=0,negative=0;
    for(UINT rate:{0u,2u,4u})for(bool indexed:{false,true})for(UINT first:{0u,3u})for(bool scissors:{false,true}){
        D3D11_INPUT_ELEMENT_DESC desc[]={
            {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",4,DXGI_FORMAT_R32G32B32A32_FLOAT,1,0,D3D11_INPUT_PER_INSTANCE_DATA,rate}};
        Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(desc,2,native->GetBufferPointer(),native->GetBufferSize(),&layout),"layout");
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;rd.ScissorEnable=scissors;
        Ptr<ID3D11RasterizerState> rs;HR(d->CreateRasterizerState(&rd,&rs),"rasterizer");
        afw_direct::StereoPlans plans(1);const auto bytes=Bytes(native.Get());
        Check(plans.Add(d.Get(),{{bytes.begin(),bytes.end()},codes}),"install reproduced camera program");
        constexpr UINT width=346,height=109,count=14;
        auto reference=Tex(d.Get(),width,height,1),candidate=Tex(d.Get(),width,height,1);
        Ptr<ID3D11RenderTargetView> a,b;HR(d->CreateRenderTargetView(reference.texture.Get(),nullptr,&a),"native RTV");
        HR(d->CreateRenderTargetView(candidate.texture.Get(),nullptr,&b),"candidate RTV");
        const F4 clear{.111f,.222f,.333f,.444f};D3D11_RECT sc{10,8,LONG(width)-12,LONG(height)-7};
        auto bind=[&](ID3D11RenderTargetView* rtv){c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
            c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ID3D11Buffer* buffers[]{vb.Get(),instances.Get()};UINT strides[]{8,16},offsets[]{0,16};c->IASetVertexBuffers(0,2,buffers,strides,offsets);
            c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R32_UINT,0);c->VSSetConstantBuffers(12,1,cb.GetAddressOf());
            c->RSSetState(rs.Get());D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};c->RSSetViewports(1,&vp);c->RSSetScissorRects(1,&sc);
            c->OMSetRenderTargets(1,&rtv,nullptr);c->ClearRenderTargetView(rtv,&clear.x);};
        auto draw=[&](UINT n,UINT start){if(indexed)c->DrawIndexedInstanced(3,n,1,0,start);else c->DrawInstanced(3,n,1,start);};
        // Mutate live constants between prepared-plan uses; no cached snapshot
        // may substitute for the game's current camera or animation data.
        cameras[0].z+=.001f;cameras[1].z+=.002f;c->UpdateSubresource(cb.Get(),0,nullptr,cameras,0,0);
        bind(a.Get());c->Begin(query.Get());draw(count,first);c->End(query.Get());const auto ns=ReadStats(c.Get(),query.Get());
        Check(ns.IAVertices==3*count,"native vertices");const auto expected=Readback(d.Get(),c.Get(),reference);
        for(unsigned eye=0;eye<2;++eye){bind(b.Get());
            const auto found=plans.FindOrPrepare(c.Get());
            Check(found.plan&&found.result==(eye?afw_direct::StereoPlans::Result::Cached:afw_direct::StereoPlans::Result::Prepared),"persistent typed execution plan");
            auto& plan=*found.plan;
            Check(plans.FindOrPrepare(c.Get()).plan==&plan,"repeat plan retains shader/layout");
            afw_direct::Admission admitted{true,true,true,true,true,width,height};
            for(UINT k=0;k<5;++k){auto denied=admitted;
                if(k==0)denied.sceneTarget=false;if(k==1)denied.stereoPlacement=false;if(k==2)denied.legacyEyeInactive=false;
                if(k==3)denied.queriesKnownIdle=false;if(k==4)denied.noUAVWrites=false;
                Check(!plan.Begin(c.Get(),eye,{count,first},denied).valid,"missing admission retains native");++negative;}
            Check(!plan.Begin(c.Get(),eye,{3,first},admitted).valid,"odd instances retained");++negative;
            auto bad=admitted;bad.width=width-1;Check(!plan.Begin(c.Get(),eye,{count,first},bad).valid,"odd atlas rejected");++negative;
            auto issued=plan.Begin(c.Get(),eye,{count,first},admitted);
            Check(issued.valid&&issued.compact.instances==count/2&&issued.compact.firstInstance==first,"one-eye draw and object address");
            Check(!plan.Begin(c.Get(),eye,{count,first},admitted).valid,"nested lease rejected");++negative;
            c->Begin(query.Get());draw(issued.compact.instances,issued.compact.firstInstance);c->End(query.Get());plan.End();
            const auto ss=ReadStats(c.Get(),query.Get());Check(ss.IAVertices*2==ns.IAVertices,"real IA work halved");
            nativeVertices+=ns.IAVertices;selectedVertices+=ss.IAVertices;
            Ptr<ID3D11VertexShader> restoredVS;Ptr<ID3D11PixelShader> restoredPS;Ptr<ID3D11InputLayout> restoredIA;Ptr<ID3D11RasterizerState> restoredRS;
            Ptr<ID3D11RenderTargetView> restoredRT;Ptr<ID3D11Buffer> restoredCB;
            c->VSGetShader(&restoredVS,nullptr,nullptr);c->PSGetShader(&restoredPS,nullptr,nullptr);c->IAGetInputLayout(&restoredIA);c->RSGetState(&restoredRS);
            c->OMGetRenderTargets(1,&restoredRT,nullptr);c->VSGetConstantBuffers(12,1,&restoredCB);
            D3D11_RECT actualSC{};UINT n=1;c->RSGetScissorRects(&n,&actualSC);
            Check(restoredVS==vs&&restoredPS==ps&&restoredIA==layout&&restoredRS==rs&&restoredRT==b&&restoredCB==cb&&
                n==1&&!memcmp(&actualSC,&sc,sizeof(sc)),"state restored, outputs and constants untouched");
            const auto actual=Readback(d.Get(),c.Get(),candidate);
            for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){const bool selected=x/(width/2)==eye;
                const auto want=selected?expected[size_t(y)*width+x]:clear;const auto got=actual[size_t(y)*width+x];
                Check(!memcmp(&want,&got,sizeof(F4)),"native pixels exact; partner untouched");++pixels;
                if(selected&&memcmp(&want,&clear,sizeof(F4)))++covered;}
            ++cases;
        }
        Check(plans.Statistics().prepared==1&&plans.Statistics().hits==3,"prepare once, reuse all subsequent draws");
        bind(b.Get());c->RSSetState(nullptr);Check(plans.FindOrPrepare(c.Get()).result==afw_direct::StereoPlans::Result::Capacity,"bounded cache never reuses an incompatible rasterizer");++negative;
    }
    Check(covered>1000,"nonempty camera/object coverage");
    // Use an in-place RMW kernel: a duplicate original dispatch would corrupt
    // even the selected half. Odd eye widths expose right-eye launch rounding.
    const char* compute=R"(
RWTexture2D<float4> target:register(u0);
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){
uint w,h;target.GetDimensions(w,h);
#ifdef AFW_COMPACT_EYE
if(id.x>=w/2||id.y>=h)return;
id.x+=AFW_COMPACT_EYE*(w/2);
#else
if(id.x>=w||id.y>=h)return;
#endif
target[id.xy]=target[id.xy]+float4(id.x,id.y,id.x>=w/2,1);
})";
    auto cc=Compile(inc,compute,-1,{});Ptr<ID3D11ComputeShader> cs;
    HR(d->CreateComputeShader(cc->GetBufferPointer(),cc->GetBufferSize(),nullptr,&cs),"native CS");
    auto ck=key;ck.stage=afw_compact_shader::Stage::Compute;Check(afw_compact_shader::Hash(Bytes(cc.Get()),ck.nativeCode),"CS hash");
    std::array<afw_compact_shader::Code,2> csCodes;
    for(unsigned eye=0;eye<2;++eye){auto blob=Compile(inc,compute,eye,{});auto bytes=Bytes(blob.Get());csCodes[eye]={ck,eye,{bytes.begin(),bytes.end()}};}
    afw_direct::StereoCompute dispatch;Check(dispatch.Prepare(d.Get(),cs.Get(),Bytes(cc.Get()),csCodes),"prepare compute once");
    unsigned computeCases=0;uint64_t nativeThreads=0,selectedThreads=0;
    for(UINT w:{346u,352u})for(unsigned eye=0;eye<2;++eye){
        const UINT h=109;auto out=Tex(d.Get(),w,h,1);c->ClearState();c->CSSetShader(cs.Get(),nullptr,0);
        c->CSSetUnorderedAccessViews(0,1,out.uavs[0].GetAddressOf(),nullptr);
        const float clear[]{.125f,.25f,.5f,1};c->ClearUnorderedAccessViewFloat(out.uavs[0].Get(),clear);
        c->Begin(query.Get());c->Dispatch((w+7)/8,(h+7)/8,1);c->End(query.Get());const auto nativeStats=ReadStats(c.Get(),query.Get());
        const auto reference=Readback(d.Get(),c.Get(),out);c->ClearUnorderedAccessViewFloat(out.uavs[0].Get(),clear);
        c->CSSetShader(cs.Get(),nullptr,0);c->CSSetUnorderedAccessViews(0,1,out.uavs[0].GetAddressOf(),nullptr);
        Check(!dispatch.Begin(c.Get(),eye,(w+7)/8,(h+7)/8,1,out.texture.Get(),w,h,false).valid,"compute frame not admitted");++negative;
        Check(!dispatch.Begin(c.Get(),eye,(w+7)/8,(h+7)/8,1,out.texture.Get(),w-1,h,true).valid,"odd atlas rejected");++negative;
        Check(!dispatch.Begin(c.Get(),eye,(w+7)/8+1,(h+7)/8,1,out.texture.Get(),w,h,true).valid,"unknown dispatch extent retained");++negative;
        const auto launch=dispatch.Begin(c.Get(),eye,(w+7)/8,(h+7)/8,1,out.texture.Get(),w,h,true);
        Check(launch.valid&&launch.x==(w/2+7)/8,"selected launch rounds by eye pixels");
        c->Begin(query.Get());c->Dispatch(launch.x,launch.y,launch.z);c->End(query.Get());dispatch.End();
        const auto selectedStats=ReadStats(c.Get(),query.Get());
        Check(selectedStats.CSInvocations<nativeStats.CSInvocations,"compute work reduced");
        nativeThreads+=nativeStats.CSInvocations;selectedThreads+=selectedStats.CSInvocations;
        Ptr<ID3D11ComputeShader> restored;c->CSGetShader(&restored,nullptr,nullptr);Check(restored==cs,"CS restored");
        const auto actual=Readback(d.Get(),c.Get(),out);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const F4 want=x/(w/2)==eye?reference[size_t(y)*w+x]:F4{clear[0],clear[1],clear[2],clear[3]};
            Check(!memcmp(&want,&actual[size_t(y)*w+x],sizeof(F4)),"compute selected exact, partner untouched");}
        ++computeCases;
    }
    const auto post=PostTests(d.Get(),c.Get(),query.Get());
    c->ClearState();c->Flush();
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(info->GetMessage(i,m,&n),"debug message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON result={{"passed",true},{"device",argv[1]},{"cases",cases},{"negativeCases",negative},{"pixelsCompared",pixels},
        {"coveredPixels",covered},{"nativeIAVertices",nativeVertices},{"selectedIAVertices",selectedVertices},
        {"selectedPixelsExact",true},{"partnerUntouched",true},{"bindingStateRestored",true},{"debugWarnings",0},
        {"noImageCopies",true},{"cachedPlansTested",true},{"computeCases",computeCases},
        {"nativeCSInvocations",nativeThreads},{"selectedCSInvocations",selectedThreads},
        {"nativeGameIntegrated",false},{"performanceMeasured",false},
        {"postCases",post[0]},{"postAdmissionCases",post[1]},{"postSelectedPixelsExact",true},{"postPartnerUntouched",true},{"postWorkReduced",true}};
    std::ofstream(argv[2])<<result.dump(2)<<'\n';std::cout<<result.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
