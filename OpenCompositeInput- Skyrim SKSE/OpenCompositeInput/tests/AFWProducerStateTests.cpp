#include "AFWCompactFeatureFixture.h"
#include "../src/AFWProducerState.h"
#include "../src/AFWNativeCoordinateMaterials.h"
using JSON=nlohmann::json;
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp output.json");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Includes inc;auto code=Compile(inc,"Texture2D<float4> input:register(t3); RWTexture2D<float4> output:register(u0); cbuffer C:register(b1){float4 offset;} [numthreads(1,1,1)] void main(uint3 p:SV_DispatchThreadID){output[p.xy]=input.Load(int3(p.xy,0))+offset;}",-1,{});
    Ptr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader),"shader");
    UINT builds=0;bool known=true;
    auto builder=[&](JSON& state,const char* name,ID3D11DeviceChild* object,UINT){
        ++builds;if(!object){state[name]=nullptr;return;}
        if(!known){state[name]={{"identity","unobserved_creation"}};return;}
        state[name]={{"bindings",JSON::array({{{"slot",3},{"type",D3D_SIT_TEXTURE}},{{"slot",0},{"type",D3D_SIT_UAV_RWTYPED}},{{"slot",1},{"type",D3D_SIT_CBUFFER}}})}};
    };
    afw_native_execution::ProducerState cache(2);c->CSSetShader(shader.Get(),nullptr,0);
    const auto first=cache.Get(c.Get(),true,builder);Check(builds==1&&cache.Entries()==1,"first program built");
    std::vector<F4> pixels(1,F4{1,2,3,4}),other(1,F4{10,20,30,40});
    auto a=Tex(d.Get(),1,1,1,&pixels),b=Tex(d.Get(),1,1,1,&other),out=Tex(d.Get(),1,1,1);
    F4 offset{.5f,.5f,.5f,.5f};D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{&offset};Ptr<ID3D11Buffer> constant;HR(d->CreateBuffer(&bd,&initial,&constant),"constant");
    auto run=[&](Texture& input,float expected){
        c->CSSetShader(shader.Get(),nullptr,0);auto* srv=input.srv.Get();auto* uav=out.uavs[0].Get();auto* cb=constant.Get();
        c->CSSetShaderResources(3,1,&srv);c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);c->CSSetConstantBuffers(1,1,&cb);
        const auto& state=cache.Get(c.Get(),true,builder);Check(state==first&&builds==1,"binding changes reuse immutable plan");
        const auto access=afw_compact_trial::NativeCoordinateMaterials::Access::Capture(c.Get(),state);
        Check(access.complete&&access.reads.contains(input.texture.Get())&&access.writes.contains(out.texture.Get()),"production access tracks live bindings");
        Check(!access.reads.contains((&input==&a?b:a).texture.Get()),"previous input not retained");
        c->Dispatch(1,1,1);auto result=Readback(d.Get(),c.Get(),out);Near(result[0].x,expected,"live texture and constants");
    };
    run(a,1.5f);offset.x=2;c->UpdateSubresource(constant.Get(),0,nullptr,&offset,0,0);run(b,12);
    // Null compute state is distinct, and graphics state never aliases compute.
    cache.Get(c.Get(),true,builder);cache.Get(c.Get(),false,builder);
    Check(cache.Entries()==2&&cache.Evictions()==1,"bounded program cache");
    c->CSSetShader(shader.Get(),nullptr,0);known=false;cache.Reset();
    Check(cache.Get(c.Get(),true,builder)["cs"].contains("identity")&&cache.Entries()==0,"missing metadata not cached");
    known=true;cache.Get(c.Get(),true,builder);Check(cache.Entries()==1,"late metadata recovered");
    // Input-layout identity and exact instancing frequency are part of the key.
    auto vertex=Compile(inc,"float4 main(float3 position:POSITION):SV_Position{return float4(position,1);}",-1,{},"vs_5_0");
    Ptr<ID3D11VertexShader> vs;HR(d->CreateVertexShader(vertex->GetBufferPointer(),vertex->GetBufferSize(),nullptr,&vs),"vertex");
    D3D11_INPUT_ELEMENT_DESC element{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
    Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(&element,1,vertex->GetBufferPointer(),vertex->GetBufferSize(),&layout),"layout");
    c->VSSetShader(vs.Get(),nullptr,0);c->IASetInputLayout(layout.Get());
    Check(!cache.Get(c.Get(),false,builder)["inputAssembler"]["layoutAvailable"].get<bool>(),"missing layout not guessed");
    afw_input_layout::Element metadata{};strcpy_s(metadata.semantic,"POSITION");metadata.format=element.Format;
    HR(layout->SetPrivateData(afw_input_layout::Layout,sizeof(metadata),&metadata),"layout metadata");
    Check(cache.Get(c.Get(),false,builder)["inputAssembler"]["elements"][0]["classification"]==0,"late layout recovered");
    c->IASetInputLayout(nullptr);Check(!cache.Get(c.Get(),false,builder)["inputAssembler"]["layoutBound"].get<bool>(),"layout identity changes plan");
    c->ClearState();cache.Reset();Check(!cache.Entries()&&!cache.Hits()&&!cache.Builds(),"reset releases plans");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug queue");UINT warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"D3D warnings");std::ofstream(argv[2])<<JSON({{"passed",true},{"liveBindingsVerified",true},{"lateMetadataVerified",true},{"boundedCacheVerified",true},{"debugWarnings",warnings}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
