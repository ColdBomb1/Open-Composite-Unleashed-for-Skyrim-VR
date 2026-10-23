#define NOMINMAX
#include <Windows.h>
#include <d3dcompiler.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include "../src/AFWWorldWorkAudit.h"
using Microsoft::WRL::ComPtr;
static int checks=0;
static void Check(bool value,const char* text){++checks;if(!value)throw std::runtime_error(text);}
int main(int argc,char** argv)try{
    const bool hardware=argc>1&&std::string(argv[1])=="hardware";
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    Check(SUCCEEDED(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c)),"device");
    const char* src="float4 VS(uint i:SV_VertexID):SV_Position{return float4(i==1?3:-1,i==2?3:-1,0,1);} float4 PS():SV_Target{return float4(1,0,0,1);}";
    ComPtr<ID3DBlob> vb,pb,err;
    Check(SUCCEEDED(D3DCompile(src,strlen(src),nullptr,nullptr,nullptr,"VS","vs_5_0",0,0,&vb,&err)),"compile VS");
    Check(SUCCEEDED(D3DCompile(src,strlen(src),nullptr,nullptr,nullptr,"PS","ps_5_0",0,0,&pb,&err)),"compile PS");
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    Check(SUCCEEDED(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs)),"VS");
    Check(SUCCEEDED(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps)),"PS");
    afw_engine::TagDepthShader(vs.Get(),vb->GetBufferPointer(),vb->GetBufferSize());
    afw_engine::TagDepthShader(ps.Get(),pb->GetBufferPointer(),pb->GetBufferSize());
    D3D11_TEXTURE2D_DESC td{};td.Width=64;td.Height=32;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> tex;ComPtr<ID3D11RenderTargetView> rt;
    Check(SUCCEEDED(d->CreateTexture2D(&td,nullptr,&tex))&&SUCCEEDED(d->CreateRenderTargetView(tex.Get(),nullptr,&rt)),"target");
    auto raw=rt.Get();c->OMSetRenderTargets(1,&raw,nullptr);c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_VIEWPORT vp{0,0,64,32,0,1};c->RSSetViewports(1,&vp);
    auto audit=std::make_unique<afw_engine::WorldWorkAudit>();
    auto draw=[&](UINT n,UINT instances){c->DrawInstanced(n,instances,0,0);audit->Record(c.Get(),3,n,instances,true,false,false,false,false,0);};
    draw(3,2);draw(3,1);
    Check(audit->count==1&&audit->draws==2&&audit->rows[0].vertexWork==9,"same bound state aggregates actual instances");
    const auto key=audit->rows[0].key;
    Check(key.vs&&key.ps&&key.vsBytes==vb->GetBufferSize()&&key.psBytes==pb->GetBufferSize(),"creation fingerprints");
    Check(key.width==64&&key.height==32&&key.target==reinterpret_cast<uintptr_t>(tex.Get())&&key.colors==1,"actual target domain");
    Check(key.writeMasks==15&&key.depth==1&&key.write==1&&key.comparison==D3D11_COMPARISON_LESS,"native null state defaults");
    Check(key.viewportWidth==64&&key.viewportHeight==32&&key.topology==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,"viewport/topology");
    vp.TopLeftX=32;vp.Width=32;c->RSSetViewports(1,&vp);draw(3,1);
    Check(audit->count==2&&audit->rows[1].key.viewportX==32,"eye viewport separated");
    D3D11_BLEND_DESC bd{};bd.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_RED;
    ComPtr<ID3D11BlendState> blend;Check(SUCCEEDED(d->CreateBlendState(&bd,&blend)),"blend");
    c->OMSetBlendState(blend.Get(),nullptr,~0u);draw(3,1);
    Check(audit->count==3&&audit->rows[2].key.writeMasks==1,"write mask separated");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.ScissorEnable=TRUE;
    ComPtr<ID3D11RasterizerState> rs;Check(SUCCEEDED(d->CreateRasterizerState(&rd,&rs)),"rasterizer");
    c->RSSetState(rs.Get());D3D11_RECT rect{32,0,64,32};c->RSSetScissorRects(1,&rect);draw(3,1);
    Check(audit->count==4&&audit->rows[3].key.scissorEnabled&&audit->rows[3].key.scissorCount==1,"scissor separated");
    // Every observation must leave the caller's complete relevant bindings intact.
    ComPtr<ID3D11VertexShader> av;ComPtr<ID3D11PixelShader> ap;ComPtr<ID3D11RenderTargetView> ar;ComPtr<ID3D11BlendState> ab;ComPtr<ID3D11RasterizerState> ars;
    c->VSGetShader(&av,nullptr,nullptr);c->PSGetShader(&ap,nullptr,nullptr);c->OMGetRenderTargets(1,&ar,nullptr);
    c->OMGetBlendState(&ab,nullptr,nullptr);c->RSGetState(&ars);UINT nv=1;D3D11_VIEWPORT after{};c->RSGetViewports(&nv,&after);
    Check(av==vs&&ap==ps&&ar==rt&&ab==blend&&ars==rs&&memcmp(&vp,&after,sizeof(vp))==0,"census mutated caller state");
    audit->Record(c.Get(),4,999,999,true,false,false,false,false,0);
    Check(audit->rows[4].unknown==1&&audit->rows[4].indexWork==0&&audit->rows[4].vertexWork==0,"indirect counts must remain unknown");
    c->PSSetShader(nullptr,nullptr,0);audit->Record(c.Get(),0,18,2,false,true,true,true,true,21);
    Check(audit->rows[5].indexWork==36&&!audit->rows[5].key.psBound&&audit->rows[5].key.technique==21&&audit->unknownShaders==0,"null PS is not unknown shader");
    c->PSSetShader(ps.Get(),nullptr,0);ps->SetPrivateData(afw_engine::DepthShaderId,0,nullptr);draw(3,1);
    Check(audit->unknownShaders==1,"untagged shader visible");
    audit->Reset();Check(audit->count==0&&audit->draws==0&&audit->unknownShaders==0,"reset");
    for(uint32_t i=0;i<afw_engine::WorldWorkAudit::Capacity+1;++i){auto k=key;k.target=i+1;audit->Add(k,3,1);}
    Check(audit->count==afw_engine::WorldWorkAudit::Capacity&&audit->overflow==1&&audit->draws==afw_engine::WorldWorkAudit::Capacity+1,"bounded overflow not dropped silently");
    audit->Reset();auto k=key;k.kind=2;audit->Add(k,UINT32_MAX,2);
    Check(audit->rows[0].indexWork==uint64_t(UINT32_MAX)*2,"64 bit submitted work");
    std::cout<<"WorldWork read-only GPU audit: "<<checks<<" checks passed ("<<(hardware?"hardware":"WARP")<<")\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
