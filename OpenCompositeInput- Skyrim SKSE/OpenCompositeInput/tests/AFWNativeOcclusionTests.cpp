#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactNativeRasterPrograms.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static std::string Load(const JSON& a){auto data=Read(a["path"].get<std::string>());afw_compact_shader::Digest h{};
    Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(data.data()),data.size()},h)&&afw_compact_shader::Hex(h)==a["sha256"].get<std::string>(),"code hash");return data;}
static Ptr<ID3D11Buffer> Buffer(ID3D11Device* d,const void* data,UINT size,UINT bind,UINT stride=0){
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=size;bd.BindFlags=bind;bd.StructureByteStride=stride;bd.MiscFlags=stride?D3D11_RESOURCE_MISC_BUFFER_STRUCTURED:0;
    D3D11_SUBRESOURCE_DATA initial{data};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&bd,data?&initial:nullptr,&b),"buffer");return b;
}
static std::vector<UINT> Run(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11VertexShader* vs,ID3D11PixelShader* ps,ID3D11InputLayout* layout,
    UINT w,UINT h,UINT eye,bool compact,afw_compact_native_raster::Occlusion* lease=nullptr,UINT firstInstance=0){
    constexpr UINT objects=14;c->ClearState();std::array<std::array<F4,4>,objects> boxes{};
    for(UINT i=0;i<objects;++i){boxes[i][0]={.04f,0,0,-1.3f+float(i)*.2f};boxes[i][1]={0,.08f,0,float(int(i%3)-1)*.3f};
        boxes[i][2]={0,0,.03f,i%3==0?.75f:.35f};boxes[i][3]={0,0,0,1};}
    auto box=Buffer(d,boxes.data(),sizeof(boxes),D3D11_BIND_SHADER_RESOURCE,64);Ptr<ID3D11ShaderResourceView> srv;HR(d->CreateShaderResourceView(box.Get(),nullptr,&srv),"boxes SRV");
    auto results=Buffer(d,nullptr,objects*4,D3D11_BIND_UNORDERED_ACCESS,4);Ptr<ID3D11UnorderedAccessView> uav;HR(d->CreateUnorderedAccessView(results.Get(),nullptr,&uav),"visibility UAV");
    const UINT zero[4]{};c->ClearUnorderedAccessViewUint(uav.Get(),zero);
    const UINT indices[]{0,1,2,1,3,2,4,6,5,5,6,7,0,4,1,1,4,5,2,3,6,3,7,6,0,2,4,2,6,4,1,5,3,3,5,7};
    auto ib=Buffer(d,indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R32_UINT,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    // POSITION survives in the native signature even though the shader forms
    // corners from SV_VertexID. Preserve a valid native IA contract as well.
    const F4 vertices[8]{};auto vb=Buffer(d,vertices,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER);auto vertex=vb.Get();UINT stride=16,offset=0;
    c->IASetInputLayout(layout);c->IASetVertexBuffers(0,1,&vertex,&stride,&offset);
    std::array<F4,10> matrices{};for(UINT e=0;e<2;++e){for(UINT k=0;k<4;++k)reinterpret_cast<float*>(&matrices[e*4+k])[k]=1;
        matrices[e*4].w=e?.22f:-.22f;}auto cb0=Buffer(d,matrices.data(),sizeof(matrices),D3D11_BIND_CONSTANT_BUFFER);
    // Native packed eyes need their inner frustum plane: ordinary raster
    // clipping only clips the outside of the combined stereo viewport.
    const F4 stereo[3]{{0,1,-.5f,.5f},{-1,0,0,1},{1,0,0,1}};auto cb13=Buffer(d,stereo,sizeof(stereo),D3D11_BIND_CONSTANT_BUFFER);
    auto raw=cb0.Get();c->VSSetConstantBuffers(0,1,&raw);raw=cb13.Get();c->VSSetConstantBuffers(13,1,&raw);auto view=srv.Get();c->VSSetShaderResources(0,1,&view);
    UINT width=compact?w:w*2;D3D11_TEXTURE2D_DESC zd{};zd.Width=width;zd.Height=h;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;zd.Format=DXGI_FORMAT_D32_FLOAT;zd.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> z;Ptr<ID3D11DepthStencilView> dsv;HR(d->CreateTexture2D(&zd,nullptr,&z),"depth");HR(d->CreateDepthStencilView(z.Get(),nullptr,&dsv),"DSV");c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.6f,0);
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;dd.DepthFunc=D3D11_COMPARISON_LESS;
    Ptr<ID3D11DepthStencilState> ds;HR(d->CreateDepthStencilState(&dd,&ds),"depth state");c->OMSetDepthStencilState(ds.Get(),0);
    auto u=uav.Get();c->OMSetRenderTargetsAndUnorderedAccessViews(0,nullptr,dsv.Get(),0,1,&u,nullptr);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.ScissorEnable=TRUE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> rs;HR(d->CreateRasterizerState(&rd,&rs),"rasterizer");c->RSSetState(rs.Get());
    D3D11_RECT rect{LONG(lease||compact?0:w*eye),0,LONG(lease?w*2:compact?w:w*(eye+1)),LONG(h)};c->RSSetScissorRects(1,&rect);
    D3D11_VIEWPORT viewport{0,0,float(lease?w*2:width),float(h),0,1};c->RSSetViewports(1,&viewport);
    c->VSSetShader(vs,nullptr,0);c->PSSetShader(ps,nullptr,0);UINT instances=objects*(compact?1:2);
    if(lease){Check(afw_compact_work::Tag(z.Get(),afw_compact_work::Storage::CompactScene,151),"occlusion depth owner");
        afw_compact_native_post::Upload upload{cb13.Get(),0,4096,{reinterpret_cast<const uint8_t*>(stereo),sizeof(stereo)}};
        Check(!lease->Begin(c,{151,eye,eye},{w*2,h},{objects*2-1,firstInstance},upload).valid,"odd occlusion count rejected");
        Check(!lease->Begin(c,{152,eye,eye},{w*2,h},{objects*2,firstInstance},upload).valid,"stale occlusion generation rejected");
        auto plan=lease->Begin(c,{151,eye,eye},{w*2,h},{objects*2,firstInstance},upload);Check(plan.valid,"occlusion begin");
        Check(plan.compact.firstInstance==firstInstance,"IA first record preserved");instances=plan.compact.instances;
        Check(!lease->Begin(c,{151,eye,eye},{w*2,h},{objects*2,firstInstance},upload).valid,"nested occlusion rejected");}
    c->DrawIndexedInstanced(UINT(std::size(indices)),instances,0,0,firstInstance);
    if(lease){lease->End();Ptr<ID3D11VertexShader> restored;c->VSGetShader(&restored,nullptr,nullptr);UINT count=1;D3D11_VIEWPORT current{};c->RSGetViewports(&count,&current);
        Check(restored.Get()==vs&&count==1&&current.Width==viewport.Width,"occlusion exact restoration");}
    c->ClearState();
    D3D11_BUFFER_DESC bd{};results->GetDesc(&bd);bd.BindFlags=bd.MiscFlags=bd.StructureByteStride=0;bd.Usage=D3D11_USAGE_STAGING;bd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Buffer> read;HR(d->CreateBuffer(&bd,nullptr,&read),"staging");c->CopyResource(read.Get(),results.Get());D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped),"map");
    std::vector<UINT> result(objects);memcpy(result.data(),mapped.pData,objects*4);c->Unmap(read.Get(),0);return result;
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage hardware|warp native-occlusion.json report");const bool warp=std::string(argv[1])=="warp";Check(warp||std::string(argv[1])=="hardware","device");
    const auto job=JSON::parse(Read(argv[2]));Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"queue");
    Ptr<ID3D11VertexShader> vs[3];std::array<std::string,3> codes;for(unsigned i=0;i<3;++i){codes[i]=Load(i?job["variants"][i-1]:job["native"]);HR(d->CreateVertexShader(codes[i].data(),codes[i].size(),nullptr,&vs[i]),"VS");}
    auto code=Load(job["pixel"]);Ptr<ID3D11PixelShader> ps;HR(d->CreatePixelShader(code.data(),code.size(),nullptr,&ps),"PS");
    std::array<afw_compact_native_raster::Bytes,2> variants;std::array<afw_compact_shader::Digest,2> hashes;
    for(unsigned eye=0;eye<2;++eye){variants[eye]={reinterpret_cast<const uint8_t*>(codes[eye+1].data()),codes[eye+1].size()};Check(afw_compact_shader::Hash(variants[eye],hashes[eye]),"occlusion hash");}
    afw_compact_native_raster::Occlusion lease;
    Check(lease.Prepare(d.Get(),vs[0].Get(),{reinterpret_cast<const uint8_t*>(codes[0].data()),codes[0].size()},ps.Get(),
        {reinterpret_cast<const uint8_t*>(code.data()),code.size()},variants,hashes),"occlusion prepare");
    code=Load(job["native"]);const D3D11_INPUT_ELEMENT_DESC element{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
    Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(&element,1,code.data(),code.size(),&layout),"layout");
    size_t cases=0,visible=0,hidden=0,asymmetric=0;std::vector<UINT> first;
    for(auto size:std::array<std::array<UINT,2>,3>{{{97,53},{128,72},{129,71}}})for(UINT firstInstance:{0u,5u})for(UINT eye=0;eye<2;++eye){
        auto native=Run(d.Get(),c.Get(),vs[0].Get(),ps.Get(),layout.Get(),size[0],size[1],eye,false,nullptr,firstInstance);
        auto compact=Run(d.Get(),c.Get(),vs[0].Get(),ps.Get(),layout.Get(),size[0],size[1],eye,true,&lease,firstInstance);
        if(native!=compact){std::cerr<<size[0]<<"x"<<size[1]<<" eye "<<eye<<": ";for(UINT i=0;i<native.size();++i)std::cerr<<i<<":"<<native[i]<<"/"<<compact[i]<<" ";throw std::runtime_error("visibility mismatch");}
        for(auto v:compact){Check(v<=1,"valid visibility");visible+=v;hidden+=!v;}++cases;
        if(!eye)first=native;else for(UINT i=0;i<native.size();++i)asymmetric+=native[i]!=first[i];
    }
    Check(visible>20&&hidden>10&&asymmetric>=6,"visible/occluded/physical-eye cases");
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&n),"message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report{{"passed",true},{"device",warp?"warp":"hardware"},{"cases",cases},{"visible",visible},{"hidden",hidden},{"asymmetric",asymmetric},{"debugWarnings",0},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
