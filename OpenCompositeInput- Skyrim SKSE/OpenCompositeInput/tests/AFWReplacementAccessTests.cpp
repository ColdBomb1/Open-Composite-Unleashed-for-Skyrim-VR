#include "AFWCompactFeatureFixture.h"
#include "../src/AFWReplacementAccess.h"
using JSON=nlohmann::json;
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp result.json");Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Includes inc;auto code=Compile(inc,"float4 main():SV_Target{return 1;}",-1,{},"ps_5_0");Ptr<ID3D11PixelShader> ps;
    HR(d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&ps),"pixel");c->PSSetShader(ps.Get(),nullptr,0);
    auto a=Tex(d.Get(),16,16,1),b=Tex(d.Get(),16,16,1);std::array<Ptr<ID3D11RenderTargetView>,2> views;
    HR(d->CreateRenderTargetView(a.texture.Get(),nullptr,&views[0]),"RT0");HR(d->CreateRenderTargetView(b.texture.Get(),nullptr,&views[1]),"RT1");
    ID3D11RenderTargetView* raw[]{views[0].Get(),views[1].Get()};c->OMSetRenderTargets(2,raw,nullptr);
    D3D11_BLEND_DESC blend{};blend.IndependentBlendEnable=TRUE;blend.RenderTarget[1].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    Ptr<ID3D11BlendState> bs;HR(d->CreateBlendState(&blend,&bs),"blend");c->OMSetBlendState(bs.Get(),nullptr,~0u);
    JSON state={{"kind","raster"},{"vs",nullptr},{"ps",{{"bindings",JSON::array()}}},{"gs",nullptr},{"hs",nullptr},{"ds",nullptr}};
    using Access=afw_compact_trial::ReplacementAccess;
    auto access=Access::Inspect(c.Get(),state,false,false);
    Check(access.complete&&access.resources.size()==1&&access.resources.at(b.texture.Get()).write&&!access.resources.contains(a.texture.Get()),"per-target blend mask");
    auto report=[&](const Access& input,uint64_t before,uint64_t after){return input.Report([](ID3D11Resource*){return 1;},[&](ID3D11Resource*){return std::array{before};},[&](ID3D11Resource*){return std::array{after};});};
    Check(report(access,0,1)["eligibleWriteReceipt"]==true&&report(access,1,1)["eligibleWriteReceipt"]==false&&report(access,1,0)["eligibleWriteReceipt"]==false,"only monotonic committed writes count");
    Check(report(access,0,1)["authorizedForReplacement"]==false,"write evidence alone never authorizes replacement");
    Check(report(Access::Inspect(c.Get(),state,false,true),0,1)["eligibleWriteReceipt"]==false,"active or uncertain query blocks");
    Check(report(Access::Inspect(c.Get(),state,true,false),0,1)["eligibleWriteReceipt"]==false,"indirect side effects block");
    auto unknown=state;unknown.erase("gs");Check(!Access::Inspect(c.Get(),unknown,false,false).complete,"missing stage is unknown");
    c->OMSetRenderTargets(0,nullptr,nullptr);auto* srv=a.srv.Get();c->GSSetShaderResources(4,1,&srv);
    state["gs"]={{"bindings",JSON::array({{{"type",nullptr},{"slot",4},{"source","executable_declaration"},{"bindingClass","shader_resource"}}})}};
    access=Access::Inspect(c.Get(),state,false,false);Check(access.complete&&access.resources.at(a.texture.Get()).read,"extra stage executable declarations tracked");
    c->ClearState();D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=16;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> depth;HR(d->CreateTexture2D(&td,nullptr,&depth),"depth");D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;vd.Flags=D3D11_DSV_READ_ONLY_DEPTH;
    Ptr<ID3D11DepthStencilView> dv;HR(d->CreateDepthStencilView(depth.Get(),&vd,&dv),"readonly depth view");c->OMSetRenderTargets(0,nullptr,dv.Get());
    state["gs"]=nullptr;access=Access::Inspect(c.Get(),state,false,false);
    Check(access.depthRead&&!access.depthWrite&&!access.resources.at(depth.Get()).write,"read-only DSV still creates a read dependency");
    vd.Flags=0;dv.Reset();HR(d->CreateDepthStencilView(depth.Get(),&vd,&dv),"writable depth view");c->OMSetRenderTargets(0,nullptr,dv.Get());
    access=Access::Inspect(c.Get(),state,false,false);Check(access.depthWrite&&access.resources.at(depth.Get()).write,"default writable depth counted without PS");
    c->ClearState();D3D11_BUFFER_DESC bufferDesc{};bufferDesc.ByteWidth=64;bufferDesc.StructureByteStride=16;
    bufferDesc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;bufferDesc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    Ptr<ID3D11Buffer> counterBuffer;HR(d->CreateBuffer(&bufferDesc,nullptr,&counterBuffer),"counter buffer");
    D3D11_UNORDERED_ACCESS_VIEW_DESC counterDesc{};counterDesc.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
    counterDesc.Buffer.NumElements=4;counterDesc.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_COUNTER;
    Ptr<ID3D11UnorderedAccessView> counterView;HR(d->CreateUnorderedAccessView(counterBuffer.Get(),&counterDesc,&counterView),"counter view");
    auto* cv=counterView.Get();c->CSSetUnorderedAccessViews(0,1,&cv,nullptr);
    JSON compute={{"kind","compute"},{"cs",{{"bindings",JSON::array()}}}};
    access=Access::Inspect(c.Get(),compute,false,false);Check(access.uavCounters&&report(access,0,1)["eligibleWriteReceipt"]==false,"hidden UAV counter blocks replacement");
    c->ClearState();Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"queue");UINT warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"debug clean");JSON result={{"passed",true},{"debugWarnings",warnings},{"cases",11}};std::ofstream(argv[2])<<result.dump(2);std::cout<<result.dump();return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
