#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactStereoInstances.h"
#include "../src/AFWUIShaderCapture.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static constexpr const char* Vertex=R"(
cbuffer VS_PerFrame:register(b12){float4 CameraOffsets[2];}
cbuffer PerGeometry:register(b2){float4 Tint;}
struct V{float4 p:SV_Position;float4 color:COLOR0;};
V main(float2 vertex:POSITION,float4 data:TEXCOORD4,float4 common:TEXCOORD5,uint instance:SV_InstanceID){
#ifdef AFW_COMPACT_EYE
uint eye=AFW_COMPACT_EYE;
#else
uint eye=instance&1;
#endif
V o;o.p=float4(vertex+data.xy+CameraOffsets[eye].xy,0,1);
#ifndef AFW_COMPACT_EYE
o.p.x=o.p.x*.5+eye-.5;
#endif
o.color=float4(data.z,common.x,CameraOffsets[eye].z+Tint.x,1);return o;
})";
static Ptr<ID3D11Query> Statistics(ID3D11Device* d){D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};Ptr<ID3D11Query> result;HR(d->CreateQuery(&q,&result),"pipeline statistics");return result;}
static D3D11_QUERY_DATA_PIPELINE_STATISTICS Result(ID3D11DeviceContext* c,ID3D11Query* q){
    D3D11_QUERY_DATA_PIPELINE_STATISTICS s{};c->Flush();const auto deadline=GetTickCount64()+30000;
    while(c->GetData(q,&s,sizeof(s),0)==S_FALSE){Check(GetTickCount64()<deadline,"query completion");SwitchToThread();}return s;
}
int main(int argc,char** argv)try{
    Check(argc==3,"usage hardware|warp result.json");const bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    Check(afw_ui_capture::LayoutHooks::Attach(d.Get()),"public original layout metadata");
    Includes inc;auto nativeCode=Compile(inc,Vertex,-1,{},"vs_5_0");
    std::array<Ptr<ID3DBlob>,2> compactCode{Compile(inc,Vertex,0,{},"vs_5_0"),Compile(inc,Vertex,1,{},"vs_5_0")};
    auto psCode=Compile(inc,"float4 main(float4 p:SV_Position,float4 c:COLOR0):SV_Target{return c;}",-1,{},"ps_5_0");
    Ptr<ID3D11VertexShader> nativeVS;std::array<Ptr<ID3D11VertexShader>,2> compactVS;Ptr<ID3D11PixelShader> ps;
    HR(d->CreateVertexShader(nativeCode->GetBufferPointer(),nativeCode->GetBufferSize(),nullptr,&nativeVS),"native VS");
    for(unsigned eye=0;eye<2;++eye)HR(d->CreateVertexShader(compactCode[eye]->GetBufferPointer(),compactCode[eye]->GetBufferSize(),nullptr,&compactVS[eye]),"cached compact VS");
    HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"PS");
    afw_compact_shader::Key key;key.stage=afw_compact_shader::Stage::Vertex;
    Check(afw_compact_shader::Hash(Bytes(nativeCode.Get()),key.nativeCode),"native hash");key.sourceTree=key.compiler=key.recipe=key.nativeCode;
    std::array<afw_compact_shader::Code,2> codes;
    for(unsigned eye=0;eye<2;++eye){auto b=Bytes(compactCode[eye].Get());codes[eye]={key,eye,{b.begin(),b.end()}};}
    auto buffer=[&](const void* data,UINT bytes,UINT flags){D3D11_BUFFER_DESC bd{};bd.ByteWidth=bytes;bd.BindFlags=flags;
        D3D11_SUBRESOURCE_DATA init{data};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,&init,&b),"buffer");return b;};
    // Nonzero VB/IB byte offsets, nonzero base/start vertex/index and a nonzero
    // starting instance DATA record all survive the compact draw unchanged.
    const float vertices[]={9,9, 9,9, -.041f,-.061f, .052f,-.061f, -.041f,.071f};
    auto vertexBuffer=buffer(vertices,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER);
    const UINT indices[]={99,99,1,2,3};auto indexBuffer=buffer(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER);
    std::array<F4,32> instanceData{};for(unsigned i=0;i<instanceData.size();++i)
        instanceData[i]={-.81f+.22f*(i%8),-.71f+.43f*(i/8),.03f+.025f*i,1};
    auto instanceBuffer=buffer(instanceData.data(),sizeof(instanceData),D3D11_BIND_VERTEX_BUFFER);
    std::array<F4,8> sharedInstance{};for(auto& v:sharedInstance)v={.625f,0,0,0};auto sharedBuffer=buffer(sharedInstance.data(),sizeof(sharedInstance),D3D11_BIND_VERTEX_BUFFER);
    const F4 cameras[]={{-.03f,.05f,.17f,1},{.06f,-.07f,.43f,1}},tint{.02f,0,0,0};
    auto cameraBuffer=buffer(cameras,sizeof(cameras),D3D11_BIND_CONSTANT_BUFFER),tintBuffer=buffer(&tint,sizeof(tint),D3D11_BIND_CONSTANT_BUFFER);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"raster");
    UINT64 nativeVertices=0,compactVertices=0;size_t pixels=0,differencesWithoutStepFix=0;unsigned cases=0,objects=0,rejections=0;
    for(UINT rate:{0u,2u,4u})for(bool indexed:{false,true})for(UINT firstInstance:{0u,3u}){
        D3D11_INPUT_ELEMENT_DESC elements[]={
            {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",4,DXGI_FORMAT_R32G32B32A32_FLOAT,1,0,D3D11_INPUT_PER_INSTANCE_DATA,rate},
            {"TEXCOORD",5,DXGI_FORMAT_R32G32B32A32_FLOAT,3,0,D3D11_INPUT_PER_INSTANCE_DATA,0}};
        Ptr<ID3D11InputLayout> nativeLayout;HR(d->CreateInputLayout(elements,3,nativeCode->GetBufferPointer(),nativeCode->GetBufferSize(),&nativeLayout),"native layout");
        afw_compact_instances::Layouts lease;const std::array<ID3D11VertexShader*,2> cameraObjects{compactVS[0].Get(),compactVS[1].Get()};
        const bool prepared=lease.Prepare(d.Get(),nativeLayout.Get(),elements,Bytes(nativeCode.Get()),codes[0],codes[1],cameraObjects,17);
        if(!prepared)std::cerr<<lease.Failure()<<'\n';Check(prepared,"prepare pair layout");
        const UINT width=173,height=109,instances=14;auto native=Tex(d.Get(),2*width,height,1),compact=Tex(d.Get(),width,height,1);
        Ptr<ID3D11RenderTargetView> nativeRTV,compactRTV;HR(d->CreateRenderTargetView(native.texture.Get(),nullptr,&nativeRTV),"native RTV");
        HR(d->CreateRenderTargetView(compact.texture.Get(),nullptr,&compactRTV),"compact RTV");
        auto bind=[&](ID3D11VertexShader* vs,ID3D11RenderTargetView* rtv,UINT w){c->ClearState();c->VSSetShader(vs,nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
            c->RSSetState(raster.Get());D3D11_VIEWPORT vp{0,0,float(w),float(height),0,1};c->RSSetViewports(1,&vp);c->OMSetRenderTargets(1,&rtv,nullptr);
            c->IASetInputLayout(nativeLayout.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ID3D11Buffer* vb[]={vertexBuffer.Get(),instanceBuffer.Get()};UINT strides[]={8,16},offsets[]={8,16};c->IASetVertexBuffers(0,2,vb,strides,offsets);
            auto shared=sharedBuffer.Get();UINT stride=16,offset=16;c->IASetVertexBuffers(3,1,&shared,&stride,&offset);
            c->IASetIndexBuffer(indexBuffer.Get(),DXGI_FORMAT_R32_UINT,4);
            auto cb=cameraBuffer.Get();c->VSSetConstantBuffers(12,1,&cb);cb=tintBuffer.Get();c->VSSetConstantBuffers(2,1,&cb);
            const float zero[4]{};c->ClearRenderTargetView(rtv,zero);};
        auto draw=[&](afw_compact_instances::Draw params){if(indexed)c->DrawIndexedInstanced(3,params.instances,1,0,params.firstInstance);
            else c->DrawInstanced(3,params.instances,1,params.firstInstance);};
        bind(nativeVS.Get(),nativeRTV.Get(),2*width);auto stats=Statistics(d.Get());c->Begin(stats.Get());draw({instances,firstInstance});c->End(stats.Get());
        const auto ns=Result(c.Get(),stats.Get());nativeVertices+=ns.IAVertices;Check(ns.IAVertices==3*instances,"native IA vertices");
        const auto reference=Readback(d.Get(),c.Get(),native);
        afw_compact_work::Extent domain{width,height,0,afw_compact_work::Storage::CompactScene,17};
        for(unsigned eye=0;eye<2;++eye){bind(compactVS[eye].Get(),compactRTV.Get(),width);
            for(auto bad:std::array<afw_compact_instances::Draw,3>{{{1,firstInstance},{3,firstInstance},{0,firstInstance}}}){Check(!lease.Begin(c.Get(),domain,eye,bad,true).valid,"reject non-pair count");++rejections;}
            Check(!lease.Begin(c.Get(),domain,eye,{instances,firstInstance},false).valid,"independent/shadow witness rejection");++rejections;
            auto stale=domain;stale.generation=16;Check(!lease.Begin(c.Get(),stale,eye,{instances,firstInstance},true).valid,"stale allocation generation");++rejections;
            auto independent=domain;independent.storage=afw_compact_work::Storage::IndependentNative;
            Check(!lease.Begin(c.Get(),independent,eye,{instances,firstInstance},true).valid,"independent allocation stays native");++rejections;
            Check(!lease.Begin(c.Get(),domain,1-eye,{instances,firstInstance},true).valid,"wrong physical camera");++rejections;
            const auto plan=lease.Begin(c.Get(),domain,eye,{instances,firstInstance},true);
            Check(plan.valid&&plan.compact.instances==7&&plan.compact.firstInstance==firstInstance,"pair plan preserves data start");
            Check(!lease.AdvanceGeneration(18),"active layout cannot change generation");
            Check(!lease.Begin(c.Get(),domain,eye,{instances,firstInstance},true).valid,"nested lease rejected");++rejections;
            stats=Statistics(d.Get());c->Begin(stats.Get());draw(plan.compact);c->End(stats.Get());lease.End();
            Ptr<ID3D11InputLayout> restored;c->IAGetInputLayout(&restored);Check(restored==nativeLayout,"original IA restored");
            const auto cs=Result(c.Get(),stats.Get());compactVertices+=cs.IAVertices;Check(cs.IAVertices*2==ns.IAVertices,"exact half IA work");
            const auto observed=Readback(d.Get(),c.Get(),compact);std::set<float> visibleObjects;
            for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){const auto& a=observed[y*width+x];const auto& b=reference[y*2*width+eye*width+x];
                Near(a.x,b.x,"all object geometry/color survives pair compaction");Near(a.y,b.y,"constant instance stream");Near(a.z,b.z,"correct physical camera");Near(a.w,b.w,"coverage");
                if(a.w>.5f)visibleObjects.insert(a.x);++pixels;}
            const UINT expected=rate?(instances+rate-1)/rate:1;
            if(visibleObjects.size()!=expected)std::cerr<<"rate="<<rate<<" indexed="<<indexed<<" first="<<firstInstance<<" eye="<<eye<<" objects="<<visibleObjects.size()<<" expected="<<expected<<'\n';
            Check(visibleObjects.size()==expected,"every expected object remains visible");objects+=UINT(visibleObjects.size());++cases;
            if(rate==2){bind(compactVS[eye].Get(),compactRTV.Get(),width);draw({instances/2,firstInstance});const auto broken=Readback(d.Get(),c.Get(),compact);
                for(size_t i=0;i<broken.size();++i)if(std::abs(broken[i].x-observed[i].x)>1e-5f||broken[i].w!=observed[i].w)++differencesWithoutStepFix;}
        }
        Check(!lease.AdvanceGeneration(17)&&!lease.AdvanceGeneration(0),"cached layout rejects stale or zero generation");
        Check(lease.AdvanceGeneration(18),"idle layout admits a new generation without rebuilding");
        bind(compactVS[0].Get(),compactRTV.Get(),width);
        Check(!lease.Begin(c.Get(),domain,0,{instances,firstInstance},true).valid,"old attachment remains rejected after generation advance");
        auto current=domain;current.generation=18;
        Check(lease.Begin(c.Get(),current,0,{instances,firstInstance},true).valid,"new attachment uses retained layout");lease.End();
        elements[1].InstanceDataStepRate=1;afw_compact_instances::Layouts unsupported;
        Ptr<ID3D11InputLayout> oddLayout;HR(d->CreateInputLayout(elements,3,nativeCode->GetBufferPointer(),nativeCode->GetBufferSize(),&oddLayout),"unsupported odd-frequency native layout");
        Check(!unsupported.Prepare(d.Get(),oddLayout.Get(),elements,Bytes(nativeCode.Get()),codes[0],codes[1],cameraObjects,17),"odd native data step cannot be halved");++rejections;
        elements[1].InstanceDataStepRate=rate;
        auto wrong=codes;wrong[0].key.nativeCode[0]^=1;wrong[1].key=wrong[0].key;afw_compact_instances::Layouts unknown;
        Check(!unknown.Prepare(d.Get(),nativeLayout.Get(),elements,Bytes(nativeCode.Get()),wrong[0],wrong[1],cameraObjects,17),"unknown native code");++rejections;
        HR(nativeLayout->SetPrivateData(afw_input_layout::Layout,0,nullptr),"simulate unobserved layout");afw_compact_instances::Layouts missing;
        Check(!missing.Prepare(d.Get(),nativeLayout.Get(),elements,Bytes(nativeCode.Get()),codes[0],codes[1],cameraObjects,17),"unobserved creation cannot qualify IA rewrite");++rejections;
    }
    Check(differencesWithoutStepFix>0,"negative control catches dropped/duplicated object instancing");c->ClearState();c->Flush();
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&size),"debug message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D debug warning");}}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"cases",cases},{"pixelsCompared",pixels},{"objectsPreserved",objects},
        {"nativeIAVertices",nativeVertices},{"compactIAVerticesBothCameraTests",compactVertices},{"singleCameraWorkRatio",.5},
        {"negativeControlPixelDifferences",differencesWithoutStepFix},{"rejections",rejections},{"firstInstancePreserved",true},{"nativeLayoutRestored",true},
        {"noLiveCompilation",true},{"debugWarnings",0},{"nativeGameLayoutsQualified",false},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[2])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
