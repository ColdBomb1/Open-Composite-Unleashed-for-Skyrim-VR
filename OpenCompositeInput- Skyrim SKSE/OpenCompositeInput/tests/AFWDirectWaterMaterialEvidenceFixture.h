#pragma once
#include "../src/AFWDirectWaterMaterialEvidence.h"
static nlohmann::json WaterMaterialEvidenceFixture(ID3D11Device* d,ID3D11DeviceContext* c,const afw_direct::Constants& constants){
    c->ClearState();Includes includes;
    const std::string native="float4 main(float4 p:SV_Position):SV_Target0{return float4(p.x/166,p.y/61,.75,.5);}";
    const std::string diagnostic=R"(cbuffer AFWMaterialEvidence:register(b10){float4 AFWDrawInfo;};
        struct O{float4 color:SV_Target0;float4 a:SV_Target1;float4 b:SV_Target2;float4 c:SV_Target3;
          float4 d:SV_Target4;float4 e:SV_Target5;float4 f:SV_Target6;float4 g:SV_Target7;};
        O main(float4 p:SV_Position,uint primitive:SV_PrimitiveID){O o;
          o.color=float4(p.x/166,p.y/61,.75,.5);o.a=float4(.25,.5,.75,.5);o.b=o.a*2;o.c=o.a*3;
          o.d=o.a*4;o.e=o.a*5;o.f=o.a*6;o.g=float4(primitive,AFWDrawInfo.x,12345.5,.75);return o;})";
    auto original=Compile(includes,native,-1,{},"ps_5_0"),terms=Compile(includes,diagnostic,-1,{},"ps_5_0");
    auto vertex=Compile(includes,"float4 main(uint id:SV_VertexID):SV_Position {return float4(id==1?3:-1,id==2?3:-1,.5,1);}",-1,{},"vs_5_0");
    Ptr<ID3D11PixelShader> ps;Ptr<ID3D11VertexShader> vs;
    HR(d->CreatePixelShader(original->GetBufferPointer(),original->GetBufferSize(),nullptr,&ps),"material evidence PS");
    HR(d->CreateVertexShader(vertex->GetBufferPointer(),vertex->GetBufferSize(),nullptr,&vs),"material evidence VS");
    afw_compact_shader::Digest identity{};Check(afw_compact_shader::Hash(Bytes(original.Get()),identity),"material evidence identity");
    HR(ps->SetPrivateData(afw_direct_post::PixelIdentity,sizeof(identity),identity.data()),"material evidence tag");
    afw_direct::WaterMaterialEvidence evidence;auto raw=Bytes(terms.Get());evidence.Add(identity,{raw.begin(),raw.end()});
    D3D11_TEXTURE2D_DESC td{};td.Width=166;td.Height=61;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    Ptr<ID3D11Texture2D> target;Ptr<ID3D11RenderTargetView> rt;HR(d->CreateTexture2D(&td,nullptr,&target),"material evidence target");
    HR(d->CreateRenderTargetView(target.Get(),nullptr,&rt),"material evidence target view");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"material evidence raster");
    D3D11_BLEND_DESC bd{};auto& b=bd.RenderTarget[0];b.BlendEnable=TRUE;b.SrcBlend=D3D11_BLEND_SRC_ALPHA;
    b.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;
    b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlendAlpha=D3D11_BLEND_ZERO;b.RenderTargetWriteMask=7;
    Ptr<ID3D11BlendState> blend;HR(d->CreateBlendState(&bd,&blend),"material evidence native blend");
    Ptr<ID3D11Buffer> cb;D3D11_BUFFER_DESC cd{};cd.ByteWidth=512;cd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    HR(d->CreateBuffer(&cd,nullptr,&cb),"material evidence old CB");
    Ptr<ID3D11DeviceContext1> c1;HR(c->QueryInterface(IID_PPV_ARGS(&c1)),"material context1");
    const UINT first=16,count=16;const float background[]{.1f,.2f,.3f,.9f},factor[]{.2f,.3f,.4f,.5f};
    auto bind=[&](){c->PSSetShader(ps.Get(),nullptr,0);c->VSSetShader(vs.Get(),nullptr,0);c->IASetInputLayout(nullptr);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->RSSetState(raster.Get());
        c->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);c->OMSetBlendState(blend.Get(),factor,0xffffffff);
        c1->PSSetConstantBuffers1(10,1,cb.GetAddressOf(),&first,&count);};
    auto read=[&](ID3D11Texture2D* t){D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Ptr<ID3D11Texture2D> stage;HR(d->CreateTexture2D(&desc,nullptr,&stage),"material staging");c->CopyResource(stage.Get(),t);
        D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(stage.Get(),0,D3D11_MAP_READ,0,&m),"material map");
        const UINT bytes=desc.Format==DXGI_FORMAT_R32G32B32A32_FLOAT?16:8;std::vector<uint8_t> data(desc.Width*desc.Height*bytes);
        for(UINT y=0;y<desc.Height;++y)memcpy(data.data()+y*desc.Width*bytes,static_cast<const uint8_t*>(m.pData)+y*m.RowPitch,desc.Width*bytes);
        c->Unmap(stage.Get(),0);return data;};
    UINT checked=0;
    for(UINT eye=0;eye<2;++eye){
        bind();D3D11_VIEWPORT vp{float(eye*83),0,83,61,0,1};c->RSSetViewports(1,&vp);
        c->ClearRenderTargetView(rt.Get(),background);c->Draw(3,0);auto reference=read(target.Get());
        c->ClearRenderTargetView(rt.Get(),background);evidence.Begin();
        Check(evidence.Matches(c),"material match");{auto lease=evidence.Bind(c,constants);Check(bool(lease),"material bound");c->Draw(3,0);}
        Check(read(target.Get())==reference,"instrumented target0 exact with native blending/write mask");
        Ptr<ID3D11PixelShader> oldPS;UINT classes=0;c->PSGetShader(&oldPS,nullptr,&classes);Check(oldPS==ps,"material PS restored");
        Ptr<ID3D11Buffer> oldCB;UINT oldFirst=0,oldCount=0;c1->PSGetConstantBuffers1(10,1,&oldCB,&oldFirst,&oldCount);
        Check(oldCB==cb&&oldFirst==first&&oldCount==count,"material CB subrange restored");
        ID3D11RenderTargetView* oldRT[8]{};c->OMGetRenderTargets(8,oldRT,nullptr);
        Check(oldRT[0]==rt.Get(),"material native RTV restored");for(UINT i=0;i<8;++i){if(i)Check(!oldRT[i],"material extra RTV detached");if(oldRT[i])oldRT[i]->Release();}
        Ptr<ID3D11BlendState> oldBlend;float oldFactor[4]{};UINT oldMask=0;c->OMGetBlendState(&oldBlend,oldFactor,&oldMask);
        Check(oldBlend==blend&&oldMask==0xffffffff&&!memcmp(factor,oldFactor,sizeof(factor)),"material blend restored");
        auto values=read(evidence.Texture(6));float pixel[4]{};memcpy(pixel,values.data()+(30*166+eye*83+40)*16,16);
        Check(pixel[0]==0&&pixel[1]==1&&pixel[2]==12345.5f&&pixel[3]==.75f,"material IDs/depth unclamped exact");
        auto half=read(evidence.Texture(0));uint16_t components[4]{};memcpy(components,half.data()+(30*166+eye*83+40)*8,8);
        Check(components[0]==0x3400&&components[1]==0x3800&&components[2]==0x3a00&&components[3]==0x3800,"extra terms not alpha blended");
        Check(evidence.Draws().size()==1,"one native material draw");++checked;
    }
    // Never take over an occupied MRT. Throw before any binding mutation.
    bind();ID3D11RenderTargetView* occupied[]{rt.Get(),nullptr,rt.Get()};
    // Use a distinct allocation to avoid an illegal duplicate MRT binding.
    Ptr<ID3D11Texture2D> other;Ptr<ID3D11RenderTargetView> otherRT;HR(d->CreateTexture2D(&td,nullptr,&other),"other target");
    HR(d->CreateRenderTargetView(other.Get(),nullptr,&otherRT),"other view");occupied[2]=otherRT.Get();c->OMSetRenderTargets(3,occupied,nullptr);
    bool rejected=false;try{auto lease=evidence.Bind(c,constants);}catch(const std::exception&){rejected=true;}
    Check(rejected,"occupied material MRT rejected");c->ClearState();
    return {{"passed",true},{"eyesChecked",checked},{"nativeTarget0Exact",true},{"bindingsRestored",true},{"occupiedTargetRejected",true}};
}
