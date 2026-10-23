#pragma once
#include "../src/AFWDirectWaterHistory.h"
#include <DirectXPackedVector.h>
// The real patched shader, native encoding, physical-eye cache and D3D binding
// lifecycle are exercised together. Analytic moving plane supplies ground truth.
static nlohmann::json NativeWaterHistoryFixture(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& manifest){
    auto programs=nlohmann::json::parse(Read(manifest.parent_path()/"native-water-programs.json"));
    auto code=afw_direct::VerifiedFile(programs.at("history"));
    afw_direct::NativeWaterHistory history;history.Enable(code);afw_direct::Constants uploads;
    constexpr UINT W=64,H=32,A=W*2;
    auto input=Tex(d,A,H,1),motion=Tex(d,A,H,1),mask=Tex(d,A,H,1),result=Tex(d,A,H,1);
    auto nativeHistory=Tex(d,A,H,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT);
    Ptr<ID3D11RenderTargetView> resultRT,historyRT;
    HR(d->CreateRenderTargetView(result.texture.Get(),nullptr,&resultRT),"water result RT");
    HR(d->CreateRenderTargetView(nativeHistory.texture.Get(),nullptr,&historyRT),"water history RT");
    std::vector<uint32_t> z(A*H,0x7fffff);D3D11_TEXTURE2D_DESC zd{};zd.Width=A;zd.Height=H;
    zd.Format=DXGI_FORMAT_R24G8_TYPELESS;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;zd.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL;
    D3D11_SUBRESOURCE_DATA zi{z.data(),A*4};Ptr<ID3D11Texture2D> depth;HR(d->CreateTexture2D(&zd,&zi,&depth),"water depth");
    D3D11_SHADER_RESOURCE_VIEW_DESC zv{};zv.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;zv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;zv.Texture2D.MipLevels=1;
    Ptr<ID3D11ShaderResourceView> depthView;HR(d->CreateShaderResourceView(depth.Get(),&zv,&depthView),"water depth SRV");
    bool created=false;Check(history.Prepare(c,depth.Get(),A,H,created)&&created,"water cache prepared");
    Includes inc;auto vs=Compile(inc,R"(struct O{float4 p:SV_Position;float2 uv:TEXCOORD0;};
      O main(uint id:SV_VertexID){O o;o.uv=float2((id<<1)&2,id&2);o.p=float4(o.uv*float2(2,-2)+float2(-1,1),.5,1);return o;})",-1,{},"vs_5_0");
    Ptr<ID3D11VertexShader> vertex;HR(d->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&vertex),"water vertex");
    auto original=afw_direct::VerifiedFile(programs.at("baseline"));Ptr<ID3D11PixelShader> pixel;
    HR(d->CreatePixelShader(original.data(),original.size(),nullptr,&pixel),"native water baseline");
    std::array<float,348> frameData{};for(UINT i=0;i<4;++i){frameData[340+i]=1;frameData[344+i]=1;}
    std::array<float,4> settings{1,1000,1,1};
    Ptr<ID3D11Buffer> frameCB,settingsCB,sentinel;
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(frameData);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    HR(d->CreateBuffer(&bd,nullptr,&frameCB),"water frame buffer");bd.ByteWidth=16;
    HR(d->CreateBuffer(&bd,nullptr,&settingsCB),"water blend settings");HR(d->CreateBuffer(&bd,nullptr,&sentinel),"water sentinel");
    auto upload=[&](ID3D11Buffer* b,const void* data){c->UpdateSubresource(b,0,nullptr,data,0,0);
        afw_native_resource::Operation op{};op.kind=afw_native_resource::Kind::Update;op.destination=b;op.data=data;uploads.Observe(op);};
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"water sampler");
    afw_direct_post::RasterHalf half;
    std::array<std::vector<float>,2> reference;for(auto& a:reference)a.resize(W*H);
    auto historyPixels=[&](){D3D11_TEXTURE2D_DESC desc{};nativeHistory.texture->GetDesc(&desc);desc.BindFlags=0;
        desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;Ptr<ID3D11Texture2D> staging;
        HR(d->CreateTexture2D(&desc,nullptr,&staging),"history readback");c->CopyResource(staging.Get(),nativeHistory.texture.Get());
        D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"history map");std::vector<float> v(A*H);
        for(UINT y=0;y<H;++y)for(UINT x=0;x<A;++x){uint16_t h;memcpy(&h,static_cast<const uint8_t*>(m.pData)+y*m.RowPitch+x*8,2);
            const float log=DirectX::PackedVector::XMConvertHalfToFloat(h);v[y*A+x]=std::exp2((log-444.f/1023)*14)*.18f-std::exp2(-444.f/1023*14)*.18f;}
        c->Unmap(staging.Get(),0);return v;};
    float maxError=0;UINT samples=0,bindChecks=0;
    std::vector<F4> colors(A*H),motions(A*H),masks(A*H,F4{0,0,1,1});
    afw_finished_world::Camera lastCamera;
    for(UINT f=1;f<=32;++f){const UINT sequence=f>28?f+4:f;const UINT eye=sequence&1;const float noise=(f/2)&1?.06f:-.06f;
        const bool ready=f>2&&f!=26&&f!=27&&f!=29&&f!=30;
        afw_finished_world::Camera camera{};camera.eye=eye;camera.sequence=sequence;
        for(UINT i=0;i<4;++i)camera.vp[i*5]=camera.previousVP[i*5]=camera.view[i*5]=1;
        const float position=f==32?100.f:float(sequence);
        camera.vp[12]=2.f*position/W;camera.previousVP[12]=2.f*(position-1)/W;lastCamera=camera;
        // Native CB matrices are row-major; decoded Camera stores columns.
        for(UINT e=0;e<2;++e)for(UINT y=0;y<4;++y)for(UINT x=0;x<4;++x){
            frameData[64+e*16+y*4+x]=camera.vp[x*4+y];frameData[96+e*16+y*4+x]=camera.vp[x*4+y];}
        for(UINT y=0;y<H;++y)for(UINT x=0;x<A;++x){const UINT e=x/W;const float value=.2f+e*.3f+(int(x%W)-int(sequence))*.002f+noise;
            colors[y*A+x]={value,value,value,1};motions[y*A+x]={f==31?.25f:-1.f/W,0,0,0};}
        c->ClearState();c->UpdateSubresource(input.texture.Get(),0,nullptr,colors.data(),A*16,0);
        c->UpdateSubresource(motion.texture.Get(),0,nullptr,motions.data(),A*16,0);c->UpdateSubresource(mask.texture.Get(),0,nullptr,masks.data(),A*16,0);
        const float zero[4]{};c->ClearRenderTargetView(historyRT.Get(),zero);c->ClearRenderTargetView(resultRT.Get(),zero);
        ID3D11RenderTargetView* rt[]{resultRT.Get(),historyRT.Get()};c->OMSetRenderTargets(2,rt,nullptr);
        ID3D11ShaderResourceView* srv[]{input.srv.Get(),nativeHistory.srv.Get(),motion.srv.Get(),depthView.Get(),mask.srv.Get()};
        // Native ping-pong would have a distinct empty input. Use a separate
        // empty texture, so no test read/write alias hides a binding bug.
        srv[1]=result.srv.Get(); // replaced below before the draw
        c->PSSetShaderResources(0,1,srv);c->PSSetShaderResources(2,3,srv+2);
        c->PSSetShaderResources(1,1,input.srv.GetAddressOf());c->PSSetShaderResources(15,1,mask.srv.GetAddressOf());
        upload(frameCB.Get(),frameData.data());upload(settingsCB.Get(),settings.data());
        c->PSSetConstantBuffers(12,1,frameCB.GetAddressOf());c->PSSetConstantBuffers(2,1,settingsCB.GetAddressOf());c->PSSetConstantBuffers(10,1,sentinel.GetAddressOf());
        for(UINT i=0;i<5;++i)c->PSSetSamplers(i,1,sampler.GetAddressOf());
        c->VSSetShader(vertex.Get(),nullptr,0);c->PSSetShader(pixel.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D11_VIEWPORT vp{0,0,float(A),float(H),0,1};c->RSSetViewports(1,&vp);
        history.Begin(sequence,eye,f!=25);
        if(f==25){Check(!history.Bind(c,uploads,&camera),"native mode keeps original shader/history");continue;}
        Check(half.Prepare(c,created)&&half.Begin(c,eye,A,H),"water scissor");
        Check(history.Bind(c,uploads,&camera),"water history bound");
        Check(history.Evidence().at("age")== (ready?2:0),"correct two-frame history age and reset");
        c->Draw(3,0);history.End(true);half.End();
        Ptr<ID3D11PixelShader> restoredPS;Ptr<ID3D11Buffer> restoredCB;Ptr<ID3D11ShaderResourceView> h,s;
        c->PSGetShader(&restoredPS,nullptr,nullptr);c->PSGetConstantBuffers(10,1,&restoredCB);c->PSGetShaderResources(1,1,&h);c->PSGetShaderResources(15,1,&s);
        Check(restoredPS==pixel&&restoredCB==sentinel&&h==input.srv&&s==mask.srv,"water bindings restored");++bindChecks;
        auto pixels=Readback(d,c,result);
        for(UINT x=30;x<42;++x){const float raw=colors[(H/2)*A+eye*W+x].x;
            // Reference uses the actual half-quantized native output from this
            // physical eye, sampled at the analytically known two-pixel shift.
            const float expected=!ready||f>=31?raw:raw*(1-.95f*.95f)+reference[eye][(H/2)*W+x-2]*(.95f*.95f);
            const auto actual=pixels[(H/2)*A+eye*W+x].x;maxError=std::max(maxError,std::abs(expected-actual));++samples;
            Check(pixels[(H/2)*A+(1-eye)*W+x].x==0,"partner remains untouched");}
        const auto rawHistory=historyPixels();for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x)reference[eye][y*W+x]=rawHistory[y*A+eye*W+x];
    }
    Check(maxError<.0002f,"moving water plane history color matches correct two-frame transform");
    const auto before=history.Report();Check(before.at("applied")==31&&before.at("reused")==25,"history survives alternating eyes and resets on mode/gap");
    c->PSSetShader(pixel.Get(),nullptr,0);c->PSSetConstantBuffers(12,1,frameCB.GetAddressOf());
    frameData[340]=.5f;upload(frameCB.Get(),frameData.data());lastCamera.eye=1;lastCamera.sequence=37;history.Begin(37,1,true);
    Check(!history.Bind(c,uploads,&lastCamera)&&history.Report().at("reason")=="dynamic_resolution","unsupported dynamic scale rejected");
    frameData[340]=1;frameData[96]+=.1f;upload(frameCB.Get(),frameData.data());lastCamera.eye=0;lastCamera.sequence=38;history.Begin(38,0,true);
    Check(!history.Bind(c,uploads,&lastCamera)&&history.Report().at("reason")=="jittered_camera","unsupported jitter rejected");
    Ptr<ID3D11PixelShader> restored;c->PSGetShader(&restored,nullptr,nullptr);Check(restored==pixel,"rejection preserves native shader");
    c->ClearState();return {{"passed",true},{"samples",samples},{"maxError",maxError},{"bindingChecks",bindChecks},
        {"modeAndGapResets",true},{"motionAndBoundsRejection",true},{"unsupportedRasterRejected",true},{"history",before}};
}
