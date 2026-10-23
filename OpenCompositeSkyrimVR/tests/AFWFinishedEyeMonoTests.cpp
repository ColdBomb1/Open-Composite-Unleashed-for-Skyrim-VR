// Replay the original captured Skyrim VS, mesh inputs, bones and camera CBs.
// Compare stereo and selected-eye original draws on the same device. The PS is
// a coverage oracle; captured material PS contracts are reflected separately.
#define AFW_HAND_GEOMETRY_HELPERS_ONLY
#include "AFWHandGeometryReplay.cpp"
#include "../../OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWDrawObserver.h"
#include "../../OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWFinishedEyeGeometry.h"
#include <chrono>

static constexpr GUID EyeKey{0x71596726,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x36}};
void Tag(ID3D11DeviceChild* shader,const Bytes& code){
    ComPtr<ID3D11ShaderReflection> reflection;HR(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflection)));
    D3D11_SHADER_INPUT_BIND_DESC binding{};HR(reflection->GetResourceBindingDescByName("AFWEngineEyeV1",&binding));
    D3D11_SHADER_BUFFER_DESC buffer{};HR(reflection->GetConstantBufferByName("AFWEngineEyeV1")->GetDesc(&buffer));
    Check(binding.Type==D3D_SIT_CBUFFER&&binding.BindPoint==7&&binding.BindCount==1&&buffer.Size==16,"original shader eye contract");
    const UINT version=1;HR(shader->SetPrivateData(EyeKey,4,&version));
}
template<class T>T Query(ID3D11DeviceContext* c,ID3D11Query* q){T data{};
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    for(;;){const auto hr=c->GetData(q,&data,sizeof(data),0);if(hr!=S_FALSE){HR(hr);return data;}
        Check(std::chrono::steady_clock::now()<deadline,"offline GPU query timeout");SwitchToThread();}}
Bytes Texture(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* source){
    D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&desc,nullptr,&staging));c->CopyResource(staging.Get(),source);
    D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));Bytes bytes(size_t(desc.Width)*desc.Height*4);
    for(UINT y=0;y<desc.Height;++y)memcpy(bytes.data()+size_t(y)*desc.Width*4,static_cast<char*>(mapped.pData)+size_t(y)*mapped.RowPitch,desc.Width*4);
    c->Unmap(staging.Get(),0);return bytes;
}
Bytes Vertices(ID3D11Device* d,ID3D11DeviceContext* c,const afw_finished_geometry::ResultV1& result){
    Check(result.count&&result.vertices&&result.draws,"missing retained player");D3D11_BUFFER_DESC desc{};result.draws[0].vertices->GetDesc(&desc);
    Check(uint64_t(result.vertices)*32<=desc.ByteWidth,"retained range overflow");desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> staging;HR(d->CreateBuffer(&desc,nullptr,&staging));c->CopyResource(staging.Get(),result.draws[0].vertices);
    D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));Bytes bytes(result.vertices*32);memcpy(bytes.data(),mapped.pData,bytes.size());c->Unmap(staging.Get(),0);return bytes;
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage: captured-geometry new-output hardware|warp");const fs::path root=argv[1],out=argv[2];
    Check(!fs::exists(out),"preserve previous evidence");fs::create_directories(out);
    const bool software=std::string(argv[3])=="warp";Check(software||std::string(argv[3])=="hardware","device");
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,software?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> debug;HR(d.As(&debug));
    const char pixel[]=R"(
cbuffer AFWEngineEyeV1:register(b7){uint magic,version,eye,enabled;};
float4 PS(float4 p:SV_POSITION):SV_Target{
    return magic==0x41465736&&version==1&&enabled==1&&eye>1?0:float4(.75,.25,.5,1);})";
    ComPtr<ID3DBlob> compiled,errors;HR(D3DCompile(pixel,sizeof(pixel)-1,nullptr,nullptr,nullptr,"PS","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&compiled,&errors));
    Bytes code(static_cast<unsigned char*>(compiled->GetBufferPointer()),static_cast<unsigned char*>(compiled->GetBufferPointer())+compiled->GetBufferSize());
    ComPtr<ID3D11PixelShader> ps;HR(d->CreatePixelShader(code.data(),code.size(),nullptr,&ps));Tag(ps.Get(),code);
    unsigned cases=0,totalDraws=0,materialContracts=0,materialOmissions=0;uint64_t totalNativeVS=0,totalSelectedVS=0;
    for(UINT sample:{4u,8u}){
        Meta m(root/("sample-"+std::to_string(sample)+".txt"));Check(m.One("bundle_complete")=="1"&&m.One("source_pair_committed")=="1"&&m.One("original_draws_only")=="1"&&m.One("render_policy_changed")=="0","original capture provenance");
        const UINT w=UINT(std::stoul(m.One("width"))),h=UINT(std::stoul(m.One("height")));
        std::vector<Draw> draws;for(UINT j=1;j<=std::stoul(m.One("draws"));++j){draws.emplace_back(d.Get(),root,sample,j,m,out,false);auto& draw=draws.back();Tag(draw.vs.Get(),draw.vertexCode);
            HR(draw.vs->SetPrivateData(afw_ui_capture::Bytecode,UINT(draw.vertexCode.size()),draw.vertexCode.data()));
            // The bounded V104 capture kept the first three material PS blobs.
            // Check those original contracts; remaining PS tags must be checked
            // on the actual live COM objects. No additional capture is needed.
            const auto file=root/("sample-"+std::to_string(sample)+"-draw"+std::to_string(j)+"-ps-bytecode.bin");
            if(fs::exists(file)){const auto originalCode=Read(file);ComPtr<ID3D11PixelShader> originalPS;
                HR(d->CreatePixelShader(originalCode.data(),originalCode.size(),nullptr,&originalPS));Tag(originalPS.Get(),originalCode);++materialContracts;}
            else {Check(m.One("draw"+std::to_string(j)+"_ps_metadata_omission")=="optional_classification_only","unexpected missing PS");++materialOmissions;}}
        D3D11_TEXTURE2D_DESC td{};td.Width=w*2;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> color,depth;ComPtr<ID3D11RenderTargetView> rt;ComPtr<ID3D11DepthStencilView> ds;HR(d->CreateTexture2D(&td,nullptr,&color));HR(d->CreateRenderTargetView(color.Get(),nullptr,&rt));
        td.Format=DXGI_FORMAT_D32_FLOAT;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;HR(d->CreateTexture2D(&td,nullptr,&depth));HR(d->CreateDepthStencilView(depth.Get(),nullptr,&ds));
        D3D11_DEPTH_STENCIL_DESC zd{};zd.DepthEnable=TRUE;zd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;zd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;ComPtr<ID3D11DepthStencilState> zs;HR(d->CreateDepthStencilState(&zd,&zs));
        afw_probe::FinishedEyeGeometry collector;afw_finished_geometry::RequestV1 request;request.context=c.Get();request.mainDepth=depth.Get();afw_finished_geometry::ResultV1 result;
        auto run=[&](UINT eye,bool selected){request.sequence=sample*100+eye*2+selected;request.sourceEye=eye;request.operation=selected?afw_finished_geometry::Operation::BeginSelectedEye:afw_finished_geometry::Operation::Begin;HR(collector.Control(request,result));
            c->ClearState();const float clear[4]{};c->ClearRenderTargetView(rt.Get(),clear);c->ClearDepthStencilView(ds.Get(),D3D11_CLEAR_DEPTH,1,0);c->OMSetRenderTargets(1,rt.GetAddressOf(),ds.Get());c->OMSetDepthStencilState(zs.Get(),0);c->PSSetShader(ps.Get(),nullptr,0);
            D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};ComPtr<ID3D11Query> pipeline,stream;HR(d->CreateQuery(&q,&pipeline));q.Query=D3D11_QUERY_SO_STATISTICS;HR(d->CreateQuery(&q,&stream));c->Begin(pipeline.Get());c->Begin(stream.Get());
            UINT expected=0;for(auto& draw:draws){draw.Bind(c.Get(),-1,w);c->PSSetConstantBuffers(7,1,draw.cb[7].GetAddressOf());
                afw_probe::ObservedDraw observed;observed.kind=afw_probe::ObservedDraw::Kind::IndexedInstanced;observed.count=draw.count;observed.instances=2;observed.start=draw.start;observed.base=draw.base;
                observed.original=(*reinterpret_cast<uintptr_t**>(c.Get()))[20];
                collector.Observe(c.Get(),request.sequence,reinterpret_cast<uint64_t>(depth.Get()),true,1,observed);const auto issued=collector.IssuedInstances(c.Get(),2);Check(issued==(selected?1u:2u),"original issuance count");
                if(selected)Check(collector.IssueSelected(c.Get(),observed),"shared selected original routing failed");
                else {Check(!collector.IssueSelected(c.Get(),observed),"stereo path routed as selected");observed.Replay(c.Get());}
                collector.AfterDraw(c.Get());collector.FinishDraw(c.Get());expected+=draw.count*issued;}
            c->End(stream.Get());c->End(pipeline.Get());request.operation=afw_finished_geometry::Operation::Get;HR(collector.Control(request,result));
            Check(result.count==draws.size()&&result.vertices==expected,"retained original draw accounting");
            auto stats=Query<D3D11_QUERY_DATA_PIPELINE_STATISTICS>(c.Get(),pipeline.Get());const auto storage=Query<D3D11_QUERY_DATA_SO_STATISTICS>(c.Get(),stream.Get());
            Check(storage.NumPrimitivesWritten*3==expected&&storage.PrimitivesStorageNeeded==storage.NumPrimitivesWritten,"SO incomplete or overflow");return stats;};
        for(UINT eye=0;eye<2;++eye){const auto native=run(eye,false);const auto nativeColor=Texture(d.Get(),c.Get(),color.Get()),nativeDepth=Texture(d.Get(),c.Get(),depth.Get()),nativeVertices=Vertices(d.Get(),c.Get(),result);
            std::vector<afw_finished_geometry::DrawV1> ranges(result.draws,result.draws+result.count);const auto mono=run(eye,true);const auto monoColor=Texture(d.Get(),c.Get(),color.Get()),monoDepth=Texture(d.Get(),c.Get(),depth.Get()),monoVertices=Vertices(d.Get(),c.Get(),result);
            std::cout<<"STATS sample="<<sample<<" eye="<<eye<<" nativeVS="<<native.VSInvocations<<" selectedVS="<<mono.VSInvocations<<" nativeIA="<<native.IAVertices<<" selectedIA="<<mono.IAVertices<<" nativePrimitives="<<native.IAPrimitives<<" selectedPrimitives="<<mono.IAPrimitives<<'\n';
            Check(native.IAVertices==mono.IAVertices*2&&native.IAPrimitives==mono.IAPrimitives*2,"original geometry work not halved");
            // On this hardware the indexed VS count differs slightly from
            // exactly half (123648 vs 61737). Keep the measured counts, verify
            // the reduction within 1%, and require exact IA/SO accounting above.
            Check(native.VSInvocations&&mono.VSInvocations&&std::abs(double(mono.VSInvocations)*2/native.VSInvocations-1)<=.01,"VS reduction outside one percent of half");
            UINT next=0;for(UINT j=0;j<draws.size();++j){const auto& a=ranges[j];const auto& b=result.draws[j];Check(b.offset==next*32&&b.count==a.count,"selected arena not contiguous");
                Check(!memcmp(nativeVertices.data()+a.offset,monoVertices.data()+b.offset,b.count*32),"selected current/previous deformation differs");next+=b.count;}
            UINT covered=0;for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){const auto k=(size_t(y)*w*2+x+eye*w)*4,partner=(size_t(y)*w*2+x+(1-eye)*w)*4;
                Check(!memcmp(nativeColor.data()+k,monoColor.data()+k,4)&&!memcmp(nativeDepth.data()+k,monoDepth.data()+k,4),"selected original raster differs");
                const uint32_t zero=0;const float one=1;Check(!memcmp(monoColor.data()+partner,&zero,4)&&!memcmp(monoDepth.data()+partner,&one,4),"partner rasterized by selected original draw");covered+=monoColor[k+3]!=0;}
            Check(covered>100,"empty selected source raster");totalNativeVS+=native.VSInvocations;totalSelectedVS+=mono.VSInvocations;totalDraws+=UINT(draws.size());++cases;
            std::cout<<"PASS sample="<<sample<<" sourceEye="<<eye<<" originalDraws="<<draws.size()<<" nativeVS="<<native.VSInvocations<<" selectedVS="<<mono.VSInvocations<<" selectedVertices="<<next<<" coverage="<<covered<<" sourceRasterExact=1 deformationExact=1 partnerRasterEmpty=1\n";}
        c->ClearState();
    }
    c->Flush();for(UINT64 i=0;i<debug->GetNumStoredMessages();++i){SIZE_T n=0;HR(debug->GetMessage(i,nullptr,&n));Bytes b(n);auto* message=reinterpret_cast<D3D11_MESSAGE*>(b.data());HR(debug->GetMessage(i,message,&n));Check(message->Severity>D3D11_MESSAGE_SEVERITY_WARNING,message->pDescription);}
    std::ofstream(out/"result.json")<<"{\"complete\":true,\"cases\":"<<cases<<",\"originalDraws\":"<<totalDraws<<",\"nativeVSInvocations\":"<<totalNativeVS<<",\"selectedVSInvocations\":"<<totalSelectedVS<<",\"sourceRasterExact\":true,\"deformationExact\":true,\"partnerRasterEmpty\":true,\"capturedMaterialContractsChecked\":"<<materialContracts<<",\"capturedMaterialContractsUnavailable\":"<<materialOmissions<<",\"materialPixelsReplayed\":false,\"performanceRepresentative\":false}\n";
    std::cout<<"PASS actual captured Skyrim shaders; no D3D warnings\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
