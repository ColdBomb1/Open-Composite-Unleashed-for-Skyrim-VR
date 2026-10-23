#define NOMINMAX
#include <windows.h>
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativeImageSpace.h"
#include "../src/AFWFogTechniqueLease.h"

using Microsoft::WRL::ComPtr;
namespace image_space=afw_native_image_space;
unsigned checks=0;
void Check(bool value,const char* why){++checks;if(!value)throw std::runtime_error(why);}
void HR(HRESULT hr){if(FAILED(hr))throw std::runtime_error("D3D failure "+std::to_string(uint32_t(hr)));}
ComPtr<ID3DBlob> Compile(const char* source,const char* entry,const char* profile){
    ComPtr<ID3DBlob> code,error;
    const auto hr=D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,entry,profile,0,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr);return code;
}
std::vector<uint8_t> Read(ID3D11Device* device,ID3D11DeviceContext* context,ID3D11Texture2D* texture){
    D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);desc.BindFlags=desc.MiscFlags=0;
    desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;HR(device->CreateTexture2D(&desc,nullptr,&staging));context->CopyResource(staging.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};HR(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));
    std::vector<uint8_t> bytes(desc.Width*desc.Height*4);
    for(UINT y=0;y<desc.Height;++y)memcpy(bytes.data()+y*desc.Width*4,static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,desc.Width*4);
    context->Unmap(staging.Get(),0);return bytes;
}
void STDMETHODCALLTYPE SetRaster(ID3D11DeviceContext* context,ID3D11RasterizerState* state){context->RSSetState(state);}
void STDMETHODCALLTYPE SetScissors(ID3D11DeviceContext* context,UINT count,const D3D11_RECT* rects){context->RSSetScissorRects(count,rects);}
struct CallbackState {ID3D11DeviceContext* context=nullptr;unsigned calls=0;};
void __cdecl Original(void* pointer){auto& state=*static_cast<CallbackState*>(pointer);++state.calls;state.context->DrawIndexed(6,0,0);}

int main(int argc,char** argv)try{
    bool hardware=false,debug=false;
    for(int i=1;i<argc;++i){hardware|=std::string(argv[i])=="--hardware";debug|=std::string(argv[i])=="--debug";}
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        debug?D3D11_CREATE_DEVICE_DEBUG:0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context));
    ComPtr<ID3D11InfoQueue> messages;if(debug)HR(device.As(&messages));
    constexpr UINT W=128,H=64,eyeWidth=W/2;
    const char* source=R"(
struct Vertex {float3 position:POSITION;float2 uv:TEXCOORD0;};
struct Interpolant {float4 position:SV_Position;float2 uv:TEXCOORD0;};
Interpolant VS(Vertex v){Interpolant o;o.position=float4(v.position,1);o.uv=v.uv;return o;}
Texture2D<float3> Scene:register(t1);
float4 PS(Interpolant i):SV_Target{return float4(Scene.Load(int3(uint2(i.position.xy),0)),1);}
[maxvertexcount(3)]void GS(triangle Interpolant input[3],inout TriangleStream<Interpolant> stream){
 for(uint i=0;i<3;++i)stream.Append(input[i]);}
)";
    auto vertexCode=Compile(source,"VS","vs_5_0"),pixelCode=Compile(source,"PS","ps_5_0"),geometryCode=Compile(source,"GS","gs_5_0");
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;ComPtr<ID3D11GeometryShader> gs;
    HR(device->CreateVertexShader(vertexCode->GetBufferPointer(),vertexCode->GetBufferSize(),nullptr,&vs));
    HR(device->CreatePixelShader(pixelCode->GetBufferPointer(),pixelCode->GetBufferSize(),nullptr,&ps));
    HR(device->CreateGeometryShader(geometryCode->GetBufferPointer(),geometryCode->GetBufferSize(),nullptr,&gs));
    const D3D11_INPUT_ELEMENT_DESC elements[]{
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0}};
    ComPtr<ID3D11InputLayout> layout;
    HR(device->CreateInputLayout(elements,2,vertexCode->GetBufferPointer(),vertexCode->GetBufferSize(),&layout));
    const float vertices[20]{-1,1,0,0,0, 1,1,0,1,0, 1,-1,0,1,1, -1,-1,0,0,1};
    const uint16_t indices[6]{0,1,2,0,2,3};
    D3D11_BUFFER_DESC bufferDesc{};bufferDesc.ByteWidth=sizeof(vertices);bufferDesc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vertexData{vertices,0,0};ComPtr<ID3D11Buffer> vb;HR(device->CreateBuffer(&bufferDesc,&vertexData,&vb));
    bufferDesc.ByteWidth=sizeof(indices);bufferDesc.BindFlags=D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA indexData{indices,0,0};ComPtr<ID3D11Buffer> ib;HR(device->CreateBuffer(&bufferDesc,&indexData,&ib));
    D3D11_TEXTURE2D_DESC desc{};desc.Width=W;desc.Height=H;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> destination;ComPtr<ID3D11RenderTargetView> destinationRT;
    HR(device->CreateTexture2D(&desc,nullptr,&destination));HR(device->CreateRenderTargetView(destination.Get(),nullptr,&destinationRT));
    desc.Format=DXGI_FORMAT_R11G11B10_FLOAT;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> scene;ComPtr<ID3D11ShaderResourceView> sceneSR;
    HR(device->CreateTexture2D(&desc,nullptr,&scene));HR(device->CreateShaderResourceView(scene.Get(),nullptr,&sceneSR));
    desc.Width=16;desc.Height=8;
    ComPtr<ID3D11Texture2D> bloom;ComPtr<ID3D11ShaderResourceView> bloomSR;
    HR(device->CreateTexture2D(&desc,nullptr,&bloom));HR(device->CreateShaderResourceView(bloom.Get(),nullptr,&bloomSR));
    desc.Width=W;desc.Height=H;desc.MipLevels=2;
    ComPtr<ID3D11Texture2D> mippedScene;ComPtr<ID3D11ShaderResourceView> mipSR;
    HR(device->CreateTexture2D(&desc,nullptr,&mippedScene));
    D3D11_SHADER_RESOURCE_VIEW_DESC mipView{};mipView.Format=desc.Format;mipView.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
    mipView.Texture2D.MostDetailedMip=mipView.Texture2D.MipLevels=1;HR(device->CreateShaderResourceView(mippedScene.Get(),&mipView,&mipSR));
    desc.MipLevels=1;
    desc.Width=W;desc.Height=H;desc.Format=DXGI_FORMAT_R24G8_TYPELESS;desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> mainDepth,otherDepth;ComPtr<ID3D11DepthStencilView> mainDSV,otherDSV;
    HR(device->CreateTexture2D(&desc,nullptr,&mainDepth));HR(device->CreateTexture2D(&desc,nullptr,&otherDepth));
    D3D11_DEPTH_STENCIL_VIEW_DESC depthView{};depthView.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;depthView.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    HR(device->CreateDepthStencilView(mainDepth.Get(),&depthView,&mainDSV));HR(device->CreateDepthStencilView(otherDepth.Get(),&depthView,&otherDSV));
    context->ClearDepthStencilView(mainDSV.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
    D3D11_DEPTH_STENCIL_DESC depthDesc{};depthDesc.DepthEnable=FALSE;depthDesc.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    depthDesc.DepthFunc=D3D11_COMPARISON_ALWAYS;depthDesc.StencilReadMask=depthDesc.StencilWriteMask=255;
    depthDesc.FrontFace.StencilFunc=depthDesc.BackFace.StencilFunc=D3D11_COMPARISON_NOT_EQUAL;
    depthDesc.FrontFace.StencilFailOp=depthDesc.FrontFace.StencilDepthFailOp=depthDesc.FrontFace.StencilPassOp=D3D11_STENCIL_OP_KEEP;
    depthDesc.BackFace=depthDesc.FrontFace;
    ComPtr<ID3D11DepthStencilState> depthOff,readStencil,depthOn,writeStencil;
    HR(device->CreateDepthStencilState(&depthDesc,&depthOff));depthDesc.StencilEnable=TRUE;HR(device->CreateDepthStencilState(&depthDesc,&readStencil));
    depthDesc.StencilEnable=FALSE;depthDesc.DepthEnable=TRUE;HR(device->CreateDepthStencilState(&depthDesc,&depthOn));
    depthDesc.DepthEnable=FALSE;depthDesc.StencilEnable=TRUE;depthDesc.FrontFace.StencilPassOp=D3D11_STENCIL_OP_REPLACE;
    HR(device->CreateDepthStencilState(&depthDesc,&writeStencil));
    D3D11_BLEND_DESC blendDesc{};blendDesc.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    blendDesc.RenderTarget[0].SrcBlend=blendDesc.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlend=blendDesc.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_ZERO;
    blendDesc.RenderTarget[0].BlendOp=blendDesc.RenderTarget[0].BlendOpAlpha=D3D11_BLEND_OP_ADD;
    ComPtr<ID3D11BlendState> blendOff,blendOn,partialWrite;
    HR(device->CreateBlendState(&blendDesc,&blendOff));blendDesc.RenderTarget[0].BlendEnable=TRUE;HR(device->CreateBlendState(&blendDesc,&blendOn));
    blendDesc.RenderTarget[0].BlendEnable=FALSE;blendDesc.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_RED;
    HR(device->CreateBlendState(&blendDesc,&partialWrite));
    D3D11_RASTERIZER_DESC rasterDesc{};rasterDesc.FillMode=D3D11_FILL_SOLID;rasterDesc.CullMode=D3D11_CULL_NONE;rasterDesc.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> gameRaster,effectiveRaster;HR(device->CreateRasterizerState(&rasterDesc,&gameRaster));
    rasterDesc.ScissorEnable=TRUE;HR(device->CreateRasterizerState(&rasterDesc,&effectiveRaster));
    D3D11_QUERY_DESC predicateDesc{D3D11_QUERY_OCCLUSION_PREDICATE,0};ComPtr<ID3D11Predicate> predicate;HR(device->CreatePredicate(&predicateDesc,&predicate));
    CallbackState draw{context.Get()};image_space::RequestV1 request;request.sequence=31;
    request.mainDepthIdentity=reinterpret_cast<uint64_t>(mainDepth.Get());request.draw=Original;request.user=&draw;
    request.pass=image_space::Pass::HDRTonemapBlendCinematic;request.indexCount=6;
    const D3D11_VIEWPORT viewport{0,0,FLOAT(W),FLOAT(H),0,1};
    const D3D11_RECT full{0,0,LONG(W),LONG(H)};
    auto bind=[&](unsigned eye,bool stencil){
        context->ClearState();context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);
        context->IASetInputLayout(layout.Get());context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        auto* vertexBuffer=vb.Get();const UINT stride=20,offset=0;context->IASetVertexBuffers(0,1,&vertexBuffer,&stride,&offset);
        context->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);context->RSSetState(effectiveRaster.Get());context->RSSetViewports(1,&viewport);
        const D3D11_RECT clip{LONG(eye*eyeWidth),0,LONG((eye+1)*eyeWidth),LONG(H)};context->RSSetScissorRects(1,&clip);
        auto* target=destinationRT.Get();context->OMSetRenderTargets(1,&target,mainDSV.Get());
        context->OMSetDepthStencilState(stencil?readStencil.Get():depthOff.Get(),stencil?255:0);context->OMSetBlendState(blendOff.Get(),nullptr,UINT_MAX);
        ID3D11ShaderResourceView* sources[]{bloomSR.Get(),sceneSR.Get()};context->PSSetShaderResources(0,2,sources);
    };
    auto sceneImage=[&](unsigned hand){std::vector<uint8_t> result(W*H*4);std::vector<uint32_t> hdr(W*H);
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){const bool red=x%eyeWidth>=hand&&x%eyeWidth<hand+8&&y>=18&&y<46;
            // R11G11B10 encodings of exactly 1.0 in red or blue.
            hdr[y*W+x]=red?0x3c0u:(0x1e0u<<22);result[(y*W+x)*4+(red?0:2)]=255;result[(y*W+x)*4+3]=255;}
        context->UpdateSubresource(scene.Get(),0,nullptr,hdr.data(),W*4,0);return result;};
    auto verifyRaster=[&](unsigned eye){ComPtr<ID3D11RasterizerState> actual;context->RSGetState(&actual);
        Check(actual==effectiveRaster,"scoped draw did not restore AFW rasterizer");UINT count=16;D3D11_RECT scissors[16]{};context->RSGetScissorRects(&count,scissors);
        const D3D11_RECT expected{LONG(eye*eyeWidth),0,LONG((eye+1)*eyeWidth),LONG(H)};
        Check(count==1&&!memcmp(scissors,&expected,sizeof(expected)),"scoped draw did not restore one-eye AFW scissor");};
    for(unsigned eye=0;eye<2;++eye)for(unsigned stencil=0;stencil<2;++stencil)for(unsigned gameScissor=0;gameScissor<2;++gameScissor){
        bind(eye,stencil!=0);request.pass=stencil?image_space::Pass::HDRTonemapBlendCinematicFade:image_space::Pass::HDRTonemapBlendCinematic;
        auto old=sceneImage(8),fresh=sceneImage(30);context->UpdateSubresource(destination.Get(),0,nullptr,old.data(),W*4,0);
        Check(image_space::Classify(context.Get(),request)==image_space::Reject::None,"captured HDR domain rejected");
        const auto initialCalls=draw.calls;Original(&draw);Check(draw.calls==initialCalls+1,"baseline did not issue original once");
        auto baseline=Read(device.Get(),context.Get(),destination.Get());
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){const size_t index=(y*W+x)*4;const auto& expected=x/eyeWidth==eye?fresh:old;
            Check(!memcmp(baseline.data()+index,expected.data()+index,4),"baseline does not reproduce stale omitted HDR eye");}
        context->UpdateSubresource(destination.Get(),0,nullptr,old.data(),W*4,0);
        const auto depthBefore=Read(device.Get(),context.Get(),mainDepth.Get());const auto callsBefore=draw.calls;
        // A game-owned enabled full-frame scissor must also survive intact;
        // this is not permission to disable scissor testing unconditionally.
        Check(image_space::Issue(context.Get(),request,gameScissor?effectiveRaster.Get():gameRaster.Get(),1,&full,SetRaster,SetScissors)==S_OK,"scoped HDR draw not accepted");
        Check(draw.calls==callsBefore+1,"scoped HDR callback was not issued exactly once");
        Check(Read(device.Get(),context.Get(),destination.Get())==fresh,"scoped original HDR did not make both eyes exactly fresh");
        Check(Read(device.Get(),context.Get(),mainDepth.Get())==depthBefore,"scoped HDR changed depth/stencil");verifyRaster(eye);
        auto next=sceneImage(44);Original(&draw);auto subsequent=Read(device.Get(),context.Get(),destination.Get());
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){const size_t index=(y*W+x)*4;const auto& expected=x/eyeWidth==eye?next:fresh;
            Check(!memcmp(subsequent.data()+index,expected.data()+index,4),"subsequent ordinary draw leaked into omitted world eye");}
    }
    // Classifier and Issue rejection tests are shared production code. Export
    // ownership/lease gates live in dx11compositor and are reviewed separately,
    // not represented by a duplicate test-only gate implementation here.
    auto reject=[&](image_space::Reject expected,const char* why){const auto before=Read(device.Get(),context.Get(),destination.Get());const auto count=draw.calls;
        Check(image_space::Classify(context.Get(),request)==expected,why);
        Check(image_space::Issue(context.Get(),request,gameRaster.Get(),1,&full,SetRaster,SetScissors)!=S_OK,"invalid HDR domain was issued");
        Check(draw.calls==count,"rejected HDR domain invoked original callback");
        Check(Read(device.Get(),context.Get(),destination.Get())==before,"rejected HDR domain changed destination");verifyRaster(0);};
    auto reset=[&]{bind(0,false);request.pass=image_space::Pass::HDRTonemapBlendCinematic;request.indexCount=6;request.startIndex=0;request.baseVertex=0;request.version=1;
        request.mainDepthIdentity=reinterpret_cast<uint64_t>(mainDepth.Get());};
    reset();request.pass=image_space::Pass::None;reject(image_space::Reject::Domain,"out-of-scope request accepted");
    reset();request.pass=static_cast<image_space::Pass>(999);reject(image_space::Reject::Domain,"unknown scope accepted");
    reset();request.version=99;reject(image_space::Reject::Domain,"unknown request ABI accepted");
    reset();request.mainDepthIdentity=reinterpret_cast<uint64_t>(otherDepth.Get());reject(image_space::Reject::Target,"wrong main-depth identity accepted");
    reset();auto* target=destinationRT.Get();context->OMSetRenderTargets(1,&target,otherDSV.Get());reject(image_space::Reject::Target,"wrong depth target accepted");
    reset();context->OMSetRenderTargets(1,&target,nullptr);reject(image_space::Reject::Target,"missing depth target accepted");
    reset();context->GSSetShader(gs.Get(),nullptr,0);reject(image_space::Reject::Shader,"geometry shader accepted");
    reset();context->PSSetShader(nullptr,nullptr,0);reject(image_space::Reject::Shader,"missing pixel shader accepted");
    reset();context->OMSetDepthStencilState(depthOn.Get(),0);reject(image_space::Reject::Depth,"depth testing accepted");
    reset();context->OMSetDepthStencilState(writeStencil.Get(),255);reject(image_space::Reject::Depth,"stencil writes accepted");
    reset();context->OMSetDepthStencilState(readStencil.Get(),0);reject(image_space::Reject::Depth,"wrong read-only stencil reference accepted");
    reset();context->OMSetBlendState(blendOn.Get(),nullptr,UINT_MAX);reject(image_space::Reject::Blend,"blend enabled accepted");
    reset();context->OMSetBlendState(partialWrite.Get(),nullptr,UINT_MAX);reject(image_space::Reject::Blend,"partial color write accepted");
    reset();context->OMSetBlendState(blendOff.Get(),nullptr,0x7fffffff);reject(image_space::Reject::Blend,"partial sample mask accepted");
    reset();context->SetPredication(predicate.Get(),TRUE);reject(image_space::Reject::Predicate,"predicated draw accepted");
    ComPtr<ID3D11Predicate> afterPredicate;BOOL predicateValue{};context->GetPredication(&afterPredicate,&predicateValue);
    Check(afterPredicate==predicate&&predicateValue,"rejected predicate binding changed");context->SetPredication(nullptr,FALSE);
    reset();request.indexCount=3;reject(image_space::Reject::Domain,"wrong index count accepted");
    reset();request.startIndex=1;reject(image_space::Reject::Domain,"wrong start index accepted");
    reset();request.baseVertex=1;reject(image_space::Reject::Domain,"wrong base vertex accepted");
    reset();context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);reject(image_space::Reject::Geometry,"wrong topology accepted");
    reset();context->IASetIndexBuffer(nullptr,DXGI_FORMAT_R16_UINT,0);reject(image_space::Reject::Geometry,"missing index buffer accepted");
    reset();auto* rawVB=vb.Get();const UINT wrongStride=16,zero=0;context->IASetVertexBuffers(0,1,&rawVB,&wrongStride,&zero);reject(image_space::Reject::Geometry,"wrong vertex stride accepted");
    reset();D3D11_VIEWPORT narrow=viewport;narrow.Width=eyeWidth;context->RSSetViewports(1,&narrow);reject(image_space::Reject::Viewport,"one-eye viewport accepted");
    reset();ID3D11ShaderResourceView* smallSource=bloomSR.Get();context->PSSetShaderResources(1,1,&smallSource);reject(image_space::Reject::Layout,"small t1 source accepted");
    reset();ID3D11ShaderResourceView* wrongMip=mipSR.Get();context->PSSetShaderResources(1,1,&wrongMip);reject(image_space::Reject::Layout,"nonzero source mip accepted");
    reset();ID3D11ShaderResourceView* noSource=nullptr;context->PSSetShaderResources(1,1,&noSource);reject(image_space::Reject::Target,"missing t1 source accepted");
    reset();ComPtr<ID3D11DeviceContext> deferred;HR(device->CreateDeferredContext(0,&deferred));
    Check(image_space::Classify(deferred.Get(),request)==image_space::Reject::Context,"deferred context accepted");
    Check(image_space::Issue(nullptr,request,gameRaster.Get(),1,&full,SetRaster,SetScissors)!=S_OK,"null context accepted");

    // v16: this is a synthetic original fog transfer, not a substitute for the
    // game's shader/formula. Compare its real full-raster result byte-for-byte
    // while varying the ORIGINAL constant buffer and all three input images.
    const char* fogSource=R"(
Texture2D<float3> Scene:register(t0);
Texture2D<float4> SAO:register(t1);
Texture2D<float> Depth:register(t2);
cbuffer OriginalFog:register(b0){float4 coefficient;};
float4 FogPS(float4 position:SV_Position):SV_Target{
 int3 p=int3(uint2(position.xy),0);
 float attenuation=coefficient.x+coefficient.y*SAO.Load(p).r+coefficient.z*Depth.Load(p);
 return float4(Scene.Load(p)*attenuation+coefficient.www,1);
})";
    auto fogCode=Compile(fogSource,"FogPS","ps_5_0");ComPtr<ID3D11PixelShader> fogPS;
    HR(device->CreatePixelShader(fogCode->GetBufferPointer(),fogCode->GetBufferSize(),nullptr,&fogPS));
    D3D11_BUFFER_DESC constantDesc{};constantDesc.ByteWidth=16;constantDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> fogConstants;HR(device->CreateBuffer(&constantDesc,nullptr,&fogConstants));
    D3D11_TEXTURE2D_DESC fogDesc{};fogDesc.Width=W;fogDesc.Height=H;fogDesc.MipLevels=fogDesc.ArraySize=fogDesc.SampleDesc.Count=1;
    fogDesc.Format=DXGI_FORMAT_R11G11B10_FLOAT;fogDesc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> fogDestination;ComPtr<ID3D11RenderTargetView> fogRT;
    HR(device->CreateTexture2D(&fogDesc,nullptr,&fogDestination));HR(device->CreateRenderTargetView(fogDestination.Get(),nullptr,&fogRT));
    fogDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;fogDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint32_t> aoPixels(W*H),depthPixels(W*H);
    for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){
        aoPixels[y*W+x]=0xff000000u|((x+y)&1?192u:64u);
        depthPixels[y*W+x]=((x/8+y/8)&1)?0x003fffffu:0x00bfffffu;
    }
    D3D11_SUBRESOURCE_DATA aoData{aoPixels.data(),W*4,0},fogDepthData{depthPixels.data(),W*4,0};
    ComPtr<ID3D11Texture2D> sao;ComPtr<ID3D11ShaderResourceView> saoSR;
    HR(device->CreateTexture2D(&fogDesc,&aoData,&sao));HR(device->CreateShaderResourceView(sao.Get(),nullptr,&saoSR));
    fogDesc.MipLevels=2;ComPtr<ID3D11Texture2D> mippedSAO;ComPtr<ID3D11ShaderResourceView> mippedSAOSR;
    HR(device->CreateTexture2D(&fogDesc,nullptr,&mippedSAO));mipView.Format=fogDesc.Format;
    HR(device->CreateShaderResourceView(mippedSAO.Get(),&mipView,&mippedSAOSR));
    fogDesc.MipLevels=1;fogDesc.Format=DXGI_FORMAT_R24G8_TYPELESS;
    ComPtr<ID3D11Texture2D> fogDepth;ComPtr<ID3D11ShaderResourceView> fogDepthSR,stencilSR;
    HR(device->CreateTexture2D(&fogDesc,&fogDepthData,&fogDepth));
    D3D11_SHADER_RESOURCE_VIEW_DESC fogDepthView{};fogDepthView.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    fogDepthView.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;fogDepthView.Texture2D.MipLevels=1;
    HR(device->CreateShaderResourceView(fogDepth.Get(),&fogDepthView,&fogDepthSR));
    fogDepthView.Format=DXGI_FORMAT_X24_TYPELESS_G8_UINT;HR(device->CreateShaderResourceView(fogDepth.Get(),&fogDepthView,&stencilSR));
    fogDesc.Format=DXGI_FORMAT_R32_FLOAT;ComPtr<ID3D11Texture2D> wrongDepthFormat;ComPtr<ID3D11ShaderResourceView> wrongDepthSR;
    HR(device->CreateTexture2D(&fogDesc,nullptr,&wrongDepthFormat));HR(device->CreateShaderResourceView(wrongDepthFormat.Get(),nullptr,&wrongDepthSR));
    auto bindFog=[&](unsigned eye,bool stencil){
        bind(eye,stencil);request.pass=image_space::Pass::SAOCompositeFog;request.indexCount=6;request.startIndex=0;request.baseVertex=0;request.version=1;
        request.mainDepthIdentity=reinterpret_cast<uint64_t>(mainDepth.Get());
        auto* output=fogRT.Get();context->OMSetRenderTargets(1,&output,mainDSV.Get());context->PSSetShader(fogPS.Get(),nullptr,0);
        ID3D11ShaderResourceView* inputs[]{sceneSR.Get(),saoSR.Get(),fogDepthSR.Get()};context->PSSetShaderResources(0,3,inputs);
        auto* cb=fogConstants.Get();context->PSSetConstantBuffers(0,1,&cb);
    };
    auto constants=[&](unsigned variant){const float values[4]{variant?.25f:.125f,variant?.375f:.125f,.125f,0};
        context->UpdateSubresource(fogConstants.Get(),0,nullptr,values,0,0);};
    auto nativeFog=[&](unsigned eye,bool gameScissor){
        context->RSSetState(gameScissor?effectiveRaster.Get():gameRaster.Get());context->RSSetScissorRects(1,&full);
        Original(&draw);auto result=Read(device.Get(),context.Get(),fogDestination.Get());
        context->RSSetState(effectiveRaster.Get());const D3D11_RECT clip{LONG(eye*eyeWidth),0,LONG((eye+1)*eyeWidth),LONG(H)};
        context->RSSetScissorRects(1,&clip);return result;
    };
    afw_fog::TechniqueLease fogLease;uint64_t fogSequence=0;
    for(unsigned eye=0;eye<2;++eye)for(unsigned stencil=0;stencil<2;++stencil)for(unsigned gameScissor=0;gameScissor<2;++gameScissor)
        for(unsigned variant=0;variant<2;++variant){
        bindFog(eye,stencil!=0);sceneImage(variant?20:36);constants(variant);
        const auto unfogged=Read(device.Get(),context.Get(),scene.Get());
        Check(image_space::Classify(context.Get(),request)==image_space::Reject::None,"captured SAOCompositeFog domain rejected");
        const auto native=nativeFog(eye,gameScissor!=0);
        Check(native!=unfogged,"original fog constants produced no visible transfer");
        for(size_t p=0;p<native.size();p+=4){uint32_t before{},after{};memcpy(&before,unfogged.data()+p,4);memcpy(&after,native.data()+p,4);
            // Input has exactly one nonzero channel. Positive mini-float
            // encodings are monotonic: each original fog pixel must dim.
            Check(after<before,"fog fixture did not dim original scene");}
        context->UpdateSubresource(fogDestination.Get(),0,nullptr,unfogged.data(),W*4,0);
        auto callbacks=draw.calls;Original(&draw);Check(draw.calls==callbacks+1,"fog baseline issued callback other than once");
        auto baseline=Read(device.Get(),context.Get(),fogDestination.Get());
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){const size_t p=(y*W+x)*4;const auto& expected=x/eyeWidth==eye?native:unfogged;
            Check(!memcmp(baseline.data()+p,expected.data()+p,4),"baseline did not dim only the real eye");}
        context->UpdateSubresource(fogDestination.Get(),0,nullptr,unfogged.data(),W*4,0);
        const auto depthBefore=Read(device.Get(),context.Get(),mainDepth.Get());callbacks=draw.calls;
        fogLease.SetFrame(context.Get(),++fogSequence,0x18fa2f8,true);
        Check(fogLease.OpenWindow(context.Get(),fogSequence),"Fog copy window did not open");
        const auto fogToken=fogLease.Begin(context.Get());
        Check(fogLease.Complete(context.Get(),fogToken,1,0x18fa2f8,0,0,false,true),"successful Fog did not retain PS");
        Check(fogLease.ConsumeFirstDraw(context.Get(),fogSequence),"Fog lease rejected matching original PS");
        Check(image_space::Issue(context.Get(),request,gameScissor?effectiveRaster.Get():gameRaster.Get(),1,&full,SetRaster,SetScissors)==S_OK,
            "scoped original fog not accepted");
        Check(!fogLease.ConsumeFirstDraw(context.Get(),fogSequence),"Fog lease allowed a second draw");
        Check(draw.calls==callbacks+1,"scoped original fog callback was not exactly once");
        Check(Read(device.Get(),context.Get(),fogDestination.Get())==native,"scoped fog differs from native original transfer in either eye");
        Check(Read(device.Get(),context.Get(),mainDepth.Get())==depthBefore,"scoped fog changed depth/stencil");verifyRaster(eye);
        ComPtr<ID3D11PixelShader> boundPS;context->PSGetShader(&boundPS,nullptr,nullptr);
        ComPtr<ID3D11Buffer> boundCB;context->PSGetConstantBuffers(0,1,&boundCB);
        Check(boundPS==fogPS&&boundCB==fogConstants,"scoped fog replaced original shader or constants binding");
        constants(1-variant);const auto next=nativeFog(eye,gameScissor!=0);Check(next!=native,"original constant change not represented by native goal");
        context->UpdateSubresource(fogDestination.Get(),0,nullptr,native.data(),W*4,0);Original(&draw);
        const auto subsequent=Read(device.Get(),context.Get(),fogDestination.Get());
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){const size_t p=(y*W+x)*4;const auto& expected=x/eyeWidth==eye?next:native;
            Check(!memcmp(subsequent.data()+p,expected.data()+p,4),"ordinary draw after fog leaked into omitted eye");}
    }
    auto rejectFog=[&](image_space::Reject expected,const char* why){
        const auto before=Read(device.Get(),context.Get(),fogDestination.Get());const auto count=draw.calls;
        Check(image_space::Classify(context.Get(),request)==expected,why);
        Check(image_space::Issue(context.Get(),request,gameRaster.Get(),1,&full,SetRaster,SetScissors)!=S_OK,"invalid fog domain was issued");
        Check(draw.calls==count,"rejected fog invoked original callback");
        Check(Read(device.Get(),context.Get(),fogDestination.Get())==before,"rejected fog changed destination");verifyRaster(0);
    };
    auto fogInput=[&](UINT slot,ID3D11ShaderResourceView* view){context->PSSetShaderResources(slot,1,&view);};
    bindFog(0,false);request.pass=image_space::Pass::None;rejectFog(image_space::Reject::Domain,"unnamed ordinary fog quad accepted");
    bindFog(0,false);request.pass=static_cast<image_space::Pass>(4);rejectFog(image_space::Reject::Domain,"non-composite SAO scope accepted");
    bindFog(0,false);request.pass=image_space::Pass::HDRTonemapBlendCinematic;rejectFog(image_space::Reject::Layout,"fog layout accepted under HDR scope");
    bindFog(0,false);auto* rgbaOutput=destinationRT.Get();context->OMSetRenderTargets(1,&rgbaOutput,mainDSV.Get());
    rejectFog(image_space::Reject::Layout,"fog accepted non-HDR destination");
    bindFog(0,false);fogInput(0,nullptr);rejectFog(image_space::Reject::Target,"fog missing scene accepted");
    bindFog(0,false);fogInput(0,bloomSR.Get());rejectFog(image_space::Reject::Layout,"fog accepted small scene");
    bindFog(0,false);fogInput(0,saoSR.Get());rejectFog(image_space::Reject::Layout,"fog accepted RGBA8 scene");
    bindFog(0,false);fogInput(0,mipSR.Get());rejectFog(image_space::Reject::Layout,"fog accepted mipped scene view");
    bindFog(0,false);fogInput(1,nullptr);rejectFog(image_space::Reject::Target,"fog missing SAO accepted");
    bindFog(0,false);fogInput(1,sceneSR.Get());rejectFog(image_space::Reject::Layout,"fog accepted HDR SAO format");
    bindFog(0,false);fogInput(1,mippedSAOSR.Get());rejectFog(image_space::Reject::Layout,"fog accepted nonzero SAO mip");
    bindFog(0,false);fogInput(2,nullptr);rejectFog(image_space::Reject::Target,"fog missing depth accepted");
    bindFog(0,false);fogInput(2,wrongDepthSR.Get());rejectFog(image_space::Reject::Layout,"fog accepted R32 instead of captured R24 depth");
    bindFog(0,false);fogInput(2,stencilSR.Get());rejectFog(image_space::Reject::Layout,"fog accepted stencil rather than depth view");
    bindFog(0,false);request.mainDepthIdentity=reinterpret_cast<uint64_t>(otherDepth.Get());rejectFog(image_space::Reject::Target,"fog wrong main identity accepted");
    bindFog(0,false);auto* hdrOutput=fogRT.Get();context->OMSetRenderTargets(1,&hdrOutput,otherDSV.Get());
    rejectFog(image_space::Reject::Target,"fog wrong main DSV accepted");
    bindFog(0,false);context->OMSetDepthStencilState(depthOn.Get(),0);rejectFog(image_space::Reject::Depth,"fog depth test accepted");
    bindFog(0,false);context->OMSetBlendState(blendOn.Get(),nullptr,UINT_MAX);rejectFog(image_space::Reject::Blend,"fog blending accepted");
    bindFog(0,false);context->GSSetShader(gs.Get(),nullptr,0);rejectFog(image_space::Reject::Shader,"fog geometry shader accepted");
    bindFog(0,false);context->SetPredication(predicate.Get(),TRUE);rejectFog(image_space::Reject::Predicate,"fog predication accepted");
    context->SetPredication(nullptr,FALSE);
    context->ClearState();context->Flush();
    if(messages){for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T bytes=0;HR(messages->GetMessage(i,nullptr,&bytes));
        std::vector<uint8_t> memory(bytes);auto* message=reinterpret_cast<D3D11_MESSAGE*>(memory.data());HR(messages->GetMessage(i,message,&bytes));
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(std::string("D3D debug: ")+message->pDescription);}}
    std::cout<<"PASS NativeImageSpace "<<checks<<" checks; "<<draw.calls<<" original callbacks; "<<(hardware?"hardware":"WARP")<<" debug="<<debug<<'\n';return 0;
}catch(const std::exception& error){std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}
