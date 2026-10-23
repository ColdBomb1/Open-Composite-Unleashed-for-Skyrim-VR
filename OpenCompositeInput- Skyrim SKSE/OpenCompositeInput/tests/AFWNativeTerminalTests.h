#pragma once
#include "../src/AFWNativeScreenPass.h"
#include "../src/AFWNativeRasterStateAudit.h"

static void NativeTerminalTests(ID3D11Device* device,ID3D11DeviceContext* context,const nlohmann::json& job){
    using afw_compact_trial::NativeScreenPass;using afw_compact_trial::Binary;using JSON=nlohmann::json;
    std::map<std::string,afw_compact_trial::Bytes> code;
    for(const auto& p:job["programs"])code[p["original"]["sha256"].get<std::string>()]=Binary(p["original"]);
    const std::string worldVS="390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30",uiVS="6a98eaf84e45d6caff2dea483e2d4f588b3dcdc4ed71afe674f90d6130437a47";
    const std::map<std::string,std::string> shaders{{"tonemap","37f49bbf1f093baa0f5df673133e3144635764bef9bbda44643893350d7ab89d"},
        {"fullscreen_vr","eeb552f8b0e74aabab5512044f4cee061504a4b27fe9b32b992b316f73d0099a"},
        {"ui_composite","622b98f7c48ed59f924f1ffdff5948acb710fca80f08ceb09b9c5903be6d73f4"}};
    for(UINT width:{98u,7294u}){
        const UINT height=width==98?27:257,half=width/2;
        struct Image{Ptr<ID3D11Texture2D> native;Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11RenderTargetView> rtv;Ptr<ID3D11DepthStencilView> dsv;NativeScreenPass::OwnedImage owned;};
        std::map<UINT,Image> images;
        auto make=[&](UINT id,UINT w,UINT h,DXGI_FORMAT format,bool depth){
            auto& image=images[id];D3D11_TEXTURE2D_DESC desc{};desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
            desc.Format=format;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|(depth?D3D11_BIND_DEPTH_STENCIL:D3D11_BIND_RENDER_TARGET);
            HR(device->CreateTexture2D(&desc,nullptr,&image.native),"terminal native texture");
            if(depth){D3D11_DEPTH_STENCIL_VIEW_DESC v{};v.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;v.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
                HR(device->CreateDepthStencilView(image.native.Get(),&v,&image.dsv),"terminal DSV");context->ClearDepthStencilView(image.dsv.Get(),3,.9f,3);}
            else {HR(device->CreateRenderTargetView(image.native.Get(),nullptr,&image.rtv),"terminal RTV");
                HR(device->CreateShaderResourceView(image.native.Get(),nullptr,&image.srv),"terminal SRV");const float poison[]{8,1,8,1};context->ClearRenderTargetView(image.rtv.Get(),poison);}
            desc.Width=(w+1)/2;image.owned.revision=1;
            for(UINT eye=0;eye<2;++eye){HR(device->CreateTexture2D(&desc,nullptr,&image.owned.eyes[eye]),"terminal owned texture");
                if(depth){std::vector<uint32_t> bits(size_t(desc.Width)*h);
                    for(UINT y=0;y<h;++y)for(UINT x=0;x<desc.Width;++x){const bool pass=id==100?(x+eye)%4!=0:(y+eye)%4!=0;bits[size_t(y)*desc.Width+x]=0x3fffff|(UINT(pass?1:2)<<24);}
                    context->UpdateSubresource(image.owned.eyes[eye].Get(),0,nullptr,bits.data(),desc.Width*4,0);
                }else {Ptr<ID3D11RenderTargetView> v;HR(device->CreateRenderTargetView(image.owned.eyes[eye].Get(),nullptr,&v),"owned terminal RTV");
                    const float color[]{id==14?.1f:float(1+eye),id==14?.025f:.5f,id==14?.02f:.25f,id==14?.5f:1.f};context->ClearRenderTargetView(v.Get(),color);}
            }
        };
        make(1,width,height,DXGI_FORMAT_R11G11B10_FLOAT,false);make(24,width/4,height/4,DXGI_FORMAT_R11G11B10_FLOAT,false);
        make(31,2,2,DXGI_FORMAT_R11G11B10_FLOAT,false);make(41,width,height,DXGI_FORMAT_R8G8B8A8_UNORM,false);
        make(14,width,height,DXGI_FORMAT_R8G8B8A8_UNORM,false);make(114,width,height,DXGI_FORMAT_R8G8B8A8_UNORM,false);
        make(100,width,height,DXGI_FORMAT_R24G8_TYPELESS,true);make(101,width,height,DXGI_FORMAT_R24G8_TYPELESS,true);
        auto resolve=[&](ID3D11Texture2D* t){for(auto& [id,i]:images)if(i.native.Get()==t)return i.owned;return NativeScreenPass::OwnedImage{};};
        std::map<UINT,Ptr<ID3D11Texture2D>> saved;
        for(auto& [id,i]:images){auto desc=D3D11_TEXTURE2D_DESC{};i.native->GetDesc(&desc);desc.BindFlags=0;
            HR(device->CreateTexture2D(&desc,nullptr,&saved[id]),"terminal native snapshot");context->CopyResource(saved[id].Get(),i.native.Get());}
        struct Vertex{float x,y,z,w;uint16_t u,v;};const Vertex vertices[]{{-1,-1,0,1,0,0x3c00},{-1,1,0,1,0,0},{1,1,0,1,0x3c00,0},{1,-1,0,1,0x3c00,0x3c00}};const uint16_t indices[]{0,1,2,0,2,3};
        auto buffer=[&](const void* data,UINT size,UINT bind){D3D11_BUFFER_DESC b{};b.ByteWidth=size;b.BindFlags=bind;D3D11_SUBRESOURCE_DATA init{data};Ptr<ID3D11Buffer> result;HR(device->CreateBuffer(&b,&init,&result),"terminal buffer");return result;};
        auto vb=buffer(vertices,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER),ib=buffer(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER);
        NativeScreenPass reference,producer(false),repeat;
        auto readRGBA=[&](ID3D11Texture2D* image){D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            Ptr<ID3D11Texture2D> s;HR(device->CreateTexture2D(&d,nullptr,&s),"terminal readback");context->CopyResource(s.Get(),image);D3D11_MAPPED_SUBRESOURCE m{};HR(context->Map(s.Get(),0,D3D11_MAP_READ,0,&m),"terminal map");
            std::vector<uint32_t> pixels(size_t(d.Width)*d.Height);for(UINT y=0;y<d.Height;++y)memcpy(pixels.data()+size_t(y)*d.Width,static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch,d.Width*4);context->Unmap(s.Get(),0);return pixels;};
        for(const std::string name:{"tonemap","fullscreen_vr","ui_composite"}){
            const bool tone=name=="tonemap",ui=name=="ui_composite";context->ClearState();const auto& vertex=code.at(ui?uiVS:worldVS);const auto& pixel=code.at(shaders.at(name));
            Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;HR(device->CreateVertexShader(vertex.data(),vertex.size(),nullptr,&vs),"terminal VS");HR(device->CreatePixelShader(pixel.data(),pixel.size(),nullptr,&ps),"terminal PS");
            const D3D11_INPUT_ELEMENT_DESC layout[]{{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},{"TEXCOORD",0,DXGI_FORMAT_R16G16_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
            Ptr<ID3D11InputLayout> il;HR(device->CreateInputLayout(layout,2,vertex.data(),vertex.size(),&il),"terminal layout");context->IASetInputLayout(il.Get());
            UINT stride=20,offset=0;context->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);context->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};context->RSSetViewports(1,&vp);
            D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> rs;HR(device->CreateRasterizerState(&rd,&rs),"terminal raster");context->RSSetState(rs.Get());
            D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthFunc=D3D11_COMPARISON_ALWAYS;dd.StencilEnable=!ui;dd.StencilReadMask=255;dd.StencilWriteMask=255;
            dd.FrontFace.StencilFailOp=dd.FrontFace.StencilDepthFailOp=dd.FrontFace.StencilPassOp=D3D11_STENCIL_OP_KEEP;dd.FrontFace.StencilFunc=D3D11_COMPARISON_EQUAL;dd.BackFace=dd.FrontFace;
            Ptr<ID3D11DepthStencilState> ds;HR(device->CreateDepthStencilState(&dd,&ds),"terminal stencil state");context->OMSetDepthStencilState(ds.Get(),1);
            const UINT out=tone?41:114;context->OMSetRenderTargets(1,images[out].rtv.GetAddressOf(),ui?nullptr:images[tone?100:101].dsv.Get());
            D3D11_BLEND_DESC bd{};auto& b=bd.RenderTarget[0];b.RenderTargetWriteMask=15;b.BlendEnable=ui;b.SrcBlend=D3D11_BLEND_ONE;b.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;b.BlendOp=D3D11_BLEND_OP_ADD;b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlendAlpha=D3D11_BLEND_ZERO;b.BlendOpAlpha=D3D11_BLEND_OP_ADD;
            Ptr<ID3D11BlendState> blend;HR(device->CreateBlendState(&bd,&blend),"terminal blend");context->OMSetBlendState(blend.Get(),nullptr,~0u);
            D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;Ptr<ID3D11SamplerState> sampler;HR(device->CreateSamplerState(&sd,&sampler),"terminal sampler");
            std::vector<Ptr<ID3D11Buffer>> constants;Ptr<ID3DBlob> blob;HR(D3DCreateBlob(pixel.size(),&blob),"terminal blob");memcpy(blob->GetBufferPointer(),pixel.data(),pixel.size());auto values=Defaults(blob.Get(),width,height);
            values.Set("Param",F4{.5f,.8f,0,0});values.Set("FrameParams",F4{1,0,0,0});values.Set("Cinematic",F4{1,0,1,1});values.Set("Tint",F4{1,1,1,0});values.Set("FullScreenColor",F4{.1f,.2f,.3f,.1f});
            for(const auto& cb:values.cbs){auto b=buffer(cb.bytes.data(),UINT(cb.bytes.size()),D3D11_BIND_CONSTANT_BUFFER);context->PSSetConstantBuffers(cb.slot,1,b.GetAddressOf());constants.push_back(b);}
            JSON bindings=JSON::array();const std::vector<UINT> ins=tone?std::vector<UINT>{24,1,31}:std::vector<UINT>{ui?14u:41u};
            for(UINT i=0;i<ins.size();++i){context->PSSetShaderResources(i,1,images[ins[i]].srv.GetAddressOf());context->PSSetSamplers(i,1,sampler.GetAddressOf());bindings.push_back({{"slot",i},{"type",2}});}
            JSON state={{"ps",{{"sha256",shaders.at(name)},{"bindings",bindings}}}},command={{"kind",0},{"count",6},{"start",0},{"base",0}};
            const auto initial=afw_compact_trial::NativeRasterStateAudit::Capture(context);
            Check(initial["available"],"terminal state readback available");
            if(tone){
                // A content mutation under the same CB identity must be seen.
                const auto& cb=values.cbs.front();auto changed=cb.bytes;changed[0]^=1;
                context->UpdateSubresource(constants[0].Get(),0,nullptr,changed.data(),0,0);
                auto altered=afw_compact_trial::NativeRasterStateAudit::Capture(context);
                auto comparison=afw_compact_trial::NativeRasterStateAudit::Compare(initial,altered);
                Check(comparison["available"]&&!comparison["identical"],"same-identity constant mutation detected");
                context->UpdateSubresource(constants[0].Get(),0,nullptr,cb.bytes.data(),0,0);
                auto alteredViewport=vp;alteredViewport.TopLeftX=1;context->RSSetViewports(1,&alteredViewport);
                altered=afw_compact_trial::NativeRasterStateAudit::Capture(context);
                Check(!afw_compact_trial::NativeRasterStateAudit::Compare(initial,altered)["identical"],"viewport mutation detected");
                context->RSSetViewports(1,&vp);
            }
            Check(reference.Replay(context,name,state,command,{},0,width,height,resolve,{},out),"terminal reference");
            Check(producer.Replay(context,name,state,command,{},0,width,height,resolve,[&](UINT){context->DrawIndexed(6,0,0);return true;},out),"terminal producer");
            if(tone){
                Check(repeat.Replay(context,name,state,command,{},0,width,height,resolve,{},out),"terminal repeated reference");
                const auto comparison=repeat.CompareOutput(context,name,reference);Check(comparison.size()==2,"repeat both eyes");
                for(const auto& row:comparison)Check(row["available"]&&row["comparison"]["changedBytes"]==0,"repeat original draw exact");
                const auto inputs=repeat.CompareInputs(context,reference);Check(inputs["available"]&&!inputs["results"].empty(),"repeat input audit available");
                for(const auto& row:inputs["results"])Check(row["comparison"]["changedBytes"]==0,"repeat input atlas exact");
                Check(afw_compact_trial::NativeRasterStateAudit::Compare(initial,afw_compact_trial::NativeRasterStateAudit::Capture(context))["identical"],"terminal graphics state restored");
            }
            Check(producer.Export(context,name,resolve)&&reference.Capture(context,name,resolve),"terminal export and reference capture");
            if(tone)Check(repeat.Capture(context,name,resolve),"repeat producer capture");
            if(tone){
                NativeScreenPass limited;Check(limited.LimitReadback(0),"diagnostic readback cap configurable");
                Check(limited.Replay(context,name,state,command,{},0,width,height,resolve,{},out)&&limited.Capture(context,name,resolve),"budget-limited diagnostic draw");
                const auto unavailable=limited.Results(context);
                for(const auto& stage:unavailable)for(const auto& row:stage["results"])Check(!row["available"],"budget cannot become a false exact result");
                Check(limited.Report()["readbackBytes"]==0,"zero cap performs no image readback");
                limited.Reset();Check(limited.Report()["readbackBudget"]==1024ull*1024*1024,"reset restores diagnostic budget");
            }
            if(!ui)for(UINT eye=0;eye<2;++eye){auto pixels=readRGBA(images[out].owned.eyes[eye].Get());for(UINT y=0;y<height;++y)for(UINT x=0;x<half;++x){
                const bool expected=tone?(x+eye)%4!=0:(y+eye)%4!=0;if(bool(pixels[size_t(y)*half+x]&0xffffff)!=expected)std::cerr<<"terminal mask "<<name<<" eye="<<eye<<" xy="<<x<<","<<y<<" rgba="<<pixels[size_t(y)*half+x]<<" expected="<<expected<<'\n';
                Check(bool(pixels[size_t(y)*half+x]&0xffffff)==expected,"distinct owned stencil masks preserved");}}
        }
        auto result=reference.Results(context);Check(result.size()==3,"three terminal stages");
        for(const auto& stage:result)for(const auto& row:stage["results"])Check(row["available"]&&row["comparison"]["changedBytes"]==0,"terminal exact matched inputs");
        for(const auto& stage:repeat.Results(context))for(const auto& row:stage["results"])Check(row["available"]&&row["comparison"]["changedBytes"]==0,"repeat producer exact");
        Check(producer.Report()["ownedStencilCopies"]==2&&reference.Report()["ownedStencilCopies"]==2,"both bound stencil identities copied");
        for(auto& [id,i]:images)Check(afw_native_mirror::ImageComparison::Compare(context,i.native.Get(),saved[id].Get())["changedBytes"]==0,"native terminal images and masks untouched");
        context->ClearState();
    }
}
