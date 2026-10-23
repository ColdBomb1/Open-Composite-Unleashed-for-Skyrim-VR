#pragma once
namespace afw_final_test {
inline ID3D11RasterizerState* requestedRaster=nullptr;
inline uint32_t sequence=0,worldEye=0;
inline uint64_t depthIdentity=0;
inline unsigned queryCalls=0;
inline HRESULT __cdecl QueryRaster(ID3D11DeviceContext*,afw_native_probe::RasterV1* out) {
    ++queryCalls;
    if(!out || !afw_native_probe::Valid(*out) || out->sequence!=sequence || out->mainDepthIdentity!=depthIdentity)return E_INVALIDARG;
    out->rasterizer=requestedRaster;if(requestedRaster)requestedRaster->AddRef();
    out->worldEye=worldEye;out->scissorCount=1;out->scissors[0]={0,0,128,64};return S_OK;
}
}
// Original GPU work writes a newly positioned red hand into deferred color.
// A real raster copy is then clipped to the world eye, intentionally leaving
// the skipped final eye's OLD red hand. The probe must expose the mismatch,
// without unscissoring, repairing or otherwise altering the original output.
inline int RunFinalColorTests(int argc,char** argv) {
    bool hardware=false,debug=false;
    for(int i=1;i<argc;++i){hardware|=std::string(argv[i])=="--hardware";debug|=std::string(argv[i])=="--debug";}
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    HR(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        debug?D3D11_CREATE_DEVICE_DEBUG:0,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;if(debug)HR(dev.As(&messages));
    constexpr UINT eyeWidth=64,height=64,width=eyeWidth*2;
    const auto root=std::filesystem::temp_directory_path()/("afw-final-color-test-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    afw_probe::MaterialOracle probe;probe.ArmFinalColorCandidate(root);
    D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET|D3D11_BIND_UNORDERED_ACCESS;
    std::array<ComPtr<ID3D11Texture2D>,8> material;std::array<ComPtr<ID3D11RenderTargetView>,8> rt;
    std::array<ComPtr<ID3D11ShaderResourceView>,8> srv;
    for(unsigned i=0;i<8;++i){HR(dev->CreateTexture2D(&td,nullptr,&material[i]));HR(dev->CreateRenderTargetView(material[i].Get(),nullptr,&rt[i]));HR(dev->CreateShaderResourceView(material[i].Get(),nullptr,&srv[i]));}
    ComPtr<ID3D11Texture2D> sss,finalSBS;ComPtr<ID3D11UnorderedAccessView> sssUAV,mainUAV,finalUAV;
    ComPtr<ID3D11RenderTargetView> finalRT;ComPtr<ID3D11ShaderResourceView> finalSR;
    HR(dev->CreateTexture2D(&td,nullptr,&sss));HR(dev->CreateUnorderedAccessView(sss.Get(),nullptr,&sssUAV));
    HR(dev->CreateUnorderedAccessView(material[0].Get(),nullptr,&mainUAV));
    HR(dev->CreateTexture2D(&td,nullptr,&finalSBS));HR(dev->CreateRenderTargetView(finalSBS.Get(),nullptr,&finalRT));HR(dev->CreateShaderResourceView(finalSBS.Get(),nullptr,&finalSR));
    HR(dev->CreateUnorderedAccessView(finalSBS.Get(),nullptr,&finalUAV));
    // HDR-copy-like binding: t0 is a small bloom image and t1 is the actual
    // full-grid scene. Only the latter qualifies for a full-eye source crop.
    auto bloomDesc=td;bloomDesc.Width=16;bloomDesc.Height=8;bloomDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint8_t> bloomBytes(16*8*4,0);D3D11_SUBRESOURCE_DATA bloomData{bloomBytes.data(),16*4,0};
    ComPtr<ID3D11Texture2D> bloom;ComPtr<ID3D11ShaderResourceView> bloomSR;
    HR(dev->CreateTexture2D(&bloomDesc,&bloomData,&bloom));HR(dev->CreateShaderResourceView(bloom.Get(),nullptr,&bloomSR));
    auto auxiliaryDesc=td;auxiliaryDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint8_t> auxiliaryBytes(width*height*4,0);for(size_t i=0;i<width*height;++i)auxiliaryBytes[i*4+1]=1;
    D3D11_SUBRESOURCE_DATA auxiliaryData{auxiliaryBytes.data(),width*4,0};
    ComPtr<ID3D11Texture2D> auxiliary;ComPtr<ID3D11ShaderResourceView> auxiliarySR;
    HR(dev->CreateTexture2D(&auxiliaryDesc,&auxiliaryData,&auxiliary));HR(dev->CreateShaderResourceView(auxiliary.Get(),nullptr,&auxiliarySR));
    std::array<ComPtr<ID3D11Texture2D>,2> mono;std::array<ComPtr<ID3D11RenderTargetView>,2> monoRT;
    auto md=td;md.Width=eyeWidth;
    for(unsigned eye=0;eye<2;++eye){HR(dev->CreateTexture2D(&md,nullptr,&mono[eye]));HR(dev->CreateRenderTargetView(mono[eye].Get(),nullptr,&monoRT[eye]));}
    td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> mainDepth;HR(dev->CreateTexture2D(&td,nullptr,&mainDepth));
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;vd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;
    ComPtr<ID3D11DepthStencilView> dsv;HR(dev->CreateDepthStencilView(mainDepth.Get(),&vd,&dsv));
    ctx->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,.5f,0);
    td.Format=DXGI_FORMAT_R32_FLOAT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::vector<float> depthBytes(width*height,.5f);D3D11_SUBRESOURCE_DATA depthData{depthBytes.data(),width*4,0};
    ComPtr<ID3D11Texture2D> depth;ComPtr<ID3D11ShaderResourceView> depthSR;
    HR(dev->CreateTexture2D(&td,&depthData,&depth));HR(dev->CreateShaderResourceView(depth.Get(),nullptr,&depthSR));
    td.Format=DXGI_FORMAT_R8_UINT;ComPtr<ID3D11Texture2D> coverage;HR(dev->CreateTexture2D(&td,nullptr,&coverage));
    const char* compute=R"(
cbuffer C:register(b0){uint handX;uint sourceOffset;uint2 pad;}
RWTexture2D<float4> Out:register(u0);
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){
uint x=id.x%64;bool hand=x>=handX&&x<handX+8&&id.y>=20&&id.y<44;
Out[id.xy]=hand?float4(1,0,0,1):float4(0,0,1,1);})";
    const char* vertex=R"(float4 main(uint id:SV_VertexID):SV_Position{
float2 p=float2((id<<1)&2,id&2);return float4(p*float2(2,-2)+float2(-1,1),0,1);})";
    const char* pixel=R"(cbuffer C:register(b0){uint handX;uint sourceOffset;uint2 pad;}
Texture2D<float4> Source:register(t0);float4 main(float4 p:SV_Position):SV_Target{return Source.Load(int3(uint2(p.xy)+uint2(sourceOffset,0),0));})";
    const char* hdrPixel=R"(cbuffer C:register(b0){uint handX;uint sourceOffset;uint2 pad;}
Texture2D<float4> Bloom:register(t0);Texture2D<float4> Scene:register(t1);
float4 main(float4 p:SV_Position):SV_Target{return Scene.Load(int3(uint2(p.xy)+uint2(sourceOffset,0),0))+Bloom.Load(int3(uint2(p.xy)/8,0));})";
    const char* finalCompute=R"(cbuffer C:register(b0){uint handX;uint sourceEye;uint2 pad;}
Texture2D<float4> Scene:register(t0);Texture2D<float4> Auxiliary:register(t1);RWTexture2D<float4> Out:register(u0);
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){if(id.x/64==sourceEye)Out[id.xy]=Scene.Load(int3(id.xy,0))+Auxiliary.Load(int3(id.xy,0));})";
    ComPtr<ID3DBlob> code,error;ComPtr<ID3D11ComputeShader> sssShader,deferredShader,finalShader;ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps,hdrPS;
    HR(D3DCompile(compute,strlen(compute),nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&code,&error));
    HR(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&sssShader));HR(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&deferredShader));
    const GUID nameId{0x429b8c22,0x9188,0x4b0c,{0x87,0x42,0xac,0xb0,0xbf,0x85,0xc2,0x00}};
    const char* sssName="SubsurfaceScattering/SeparableSSSCS.hlsl";const char* deferredName="DeferredCompositeCS.hlsl";
    HR(sssShader->SetPrivateData(nameId,UINT(strlen(sssName)),sssName));HR(deferredShader->SetPrivateData(nameId,UINT(strlen(deferredName)),deferredName));
    HR(D3DCompile(vertex,strlen(vertex),nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&code,&error));HR(dev->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs));
    HR(D3DCompile(pixel,strlen(pixel),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&code,&error));HR(dev->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&ps));
    HR(D3DCompile(hdrPixel,strlen(hdrPixel),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&code,&error));HR(dev->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&hdrPS));
    HR(D3DCompile(finalCompute,strlen(finalCompute),nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&code,&error));HR(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&finalShader));
    // Additive quarter-intensity output makes accidental replay observable:
    // exactly one original invocation writes 64, two would write 128.
    const char* gapPixel=R"(Texture2D<float4> Scene:register(t0);
float4 main(float4 p:SV_Position):SV_Target{return Scene.Load(int3(uint2(p.xy),0))*.25;})";
    const char* gapCompute=R"(cbuffer C:register(b0){uint handX;uint sourceEye;uint2 pad;}
Texture2D<float4> Scene:register(t0);RWTexture2D<float4> Out:register(u0);
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){if(id.x/64==sourceEye)Out[id.xy]=Scene.Load(int3(id.xy,0))*.25;})";
    ComPtr<ID3D11PixelShader> gapPS;ComPtr<ID3D11ComputeShader> gapCS;
    HR(D3DCompile(gapPixel,strlen(gapPixel),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&code,&error));HR(dev->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&gapPS));
    HR(D3DCompile(gapCompute,strlen(gapCompute),nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&code,&error));HR(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&gapCS));
    D3D11_BLEND_DESC additiveDesc{};auto& additiveTarget=additiveDesc.RenderTarget[0];additiveTarget.BlendEnable=TRUE;
    additiveTarget.SrcBlend=additiveTarget.DestBlend=additiveTarget.SrcBlendAlpha=additiveTarget.DestBlendAlpha=D3D11_BLEND_ONE;
    additiveTarget.BlendOp=additiveTarget.BlendOpAlpha=D3D11_BLEND_OP_ADD;additiveTarget.RenderTargetWriteMask=15;
    ComPtr<ID3D11BlendState> additive;HR(dev->CreateBlendState(&additiveDesc,&additive));
    // Deliberately no PS/VS debug names, matching the game shaders.
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> cb;HR(dev->CreateBuffer(&bd,nullptr,&cb));
    const UINT extraValues[4]{0x01234567,0x89abcdef,0x13572468,0x24681357};D3D11_SUBRESOURCE_DATA extraData{extraValues,0,0};
    ComPtr<ID3D11Buffer> cb13;HR(dev->CreateBuffer(&bd,&extraData,&cb13));
    const UINT indices[3]{0,1,2};D3D11_BUFFER_DESC ibd{};ibd.ByteWidth=sizeof(indices);ibd.BindFlags=D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA ibdata{indices,0,0};ComPtr<ID3D11Buffer> ib;HR(dev->CreateBuffer(&ibd,&ibdata,&ib));
    // A six-index original draw triggers bounded caller provenance. Its second
    // triangle is degenerate, preserving the existing exactly-once blend test.
    const UINT gapIndices[6]{0,1,2,0,0,0};ibd.ByteWidth=sizeof(gapIndices);
    D3D11_SUBRESOURCE_DATA gapIndexData{gapIndices,0,0};ComPtr<ID3D11Buffer> gapIB;
    HR(dev->CreateBuffer(&ibd,&gapIndexData,&gapIB));
    // SV_VertexID still drives the triangle; a small bound VB additionally
    // exercises byte-exact geometry provenance without changing raster output.
    const float vertices[16]{-2,-1,0,1,-1,-1,0,1,3,-1,0,1,-1,3,0,1};
    D3D11_BUFFER_DESC vbd{};vbd.ByteWidth=sizeof(vertices);vbd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vbdata{vertices,0,0};ComPtr<ID3D11Buffer> vb;HR(dev->CreateBuffer(&vbd,&vbdata,&vb));
    const UINT vertexStride=4*sizeof(float),vertexOffset=4*sizeof(float);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;rd.ScissorEnable=TRUE;
    ComPtr<ID3D11RasterizerState> raster;HR(dev->CreateRasterizerState(&rd,&raster));
    rd.ScissorEnable=FALSE;ComPtr<ID3D11RasterizerState> requestedRaster;HR(dev->CreateRasterizerState(&rd,&requestedRaster));
    afw_final_test::requestedRaster=requestedRaster.Get();probe.SetFinalRasterQuery(&afw_final_test::QueryRaster);
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=FALSE;ComPtr<ID3D11DepthStencilState> depthState;HR(dev->CreateDepthStencilState(&dd,&depthState));
    const auto identity=reinterpret_cast<uintptr_t>(mainDepth.Get());const auto start=std::chrono::steady_clock::now();
    afw_material::ControlV1 control;control.sequence=1;control.eligible=1;control.sourceEye=0;
    Check(probe.Control(control,start)==S_FALSE,"final warmup missing");
    ++control.sequence;Check(probe.Control(control,start+std::chrono::seconds(9))==S_FALSE,"final selected before 10 seconds");
    Check(!probe.WantsFinalTechniqueObservation(),"technique observation enabled during warmup");
    afw_probe::TechniqueObservation ignoredTechnique;ignoredTechnique.contextIdentity=reinterpret_cast<uint64_t>(ctx.Get());
    ignoredTechnique.pixelDescriptor=0xf00d;probe.ObserveTechnique(ignoredTechnique);
    const auto image=[&](UINT hand){std::vector<uint8_t> bytes(width*height*4);
        for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){const bool red=x%eyeWidth>=hand&&x%eyeWidth<hand+8&&y>=20&&y<44;
            bytes[(y*width+x)*4]=red?255:0;bytes[(y*width+x)*4+2]=red?0:255;bytes[(y*width+x)*4+3]=255;}return bytes;};
    const auto cropEye=[&](const std::vector<uint8_t>& bytes,UINT eye){std::vector<uint8_t> cropped(eyeWidth*height*4);
        for(UINT y=0;y<height;++y)memcpy(cropped.data()+y*eyeWidth*4,bytes.data()+(y*width+eye*eyeWidth)*4,eyeWidth*4);return cropped;};
    for(unsigned sample=0;sample<2;++sample) {
        const unsigned delay=sample?12:10;
        if(sample){++control.sequence;Check(probe.Control(control,start+std::chrono::seconds(delay))==S_FALSE,"final second sample reused eye parity");control.sourceEye=1;}
        ++control.sequence;Check(probe.Control(control,start+std::chrono::seconds(delay))==S_OK,"final sample not selected");
        Check(!probe.WantsFinalTechniqueObservation(),"technique observation enabled before selected context association");
        afw_final_test::sequence=control.sequence;afw_final_test::worldEye=sample;afw_final_test::depthIdentity=identity;
        ctx->ClearState();probe.Tick(ctx.Get(),control.sequence,identity);
        Check(probe.WantsFinalTechniqueObservation(),"selected frame did not reset technique/callsite lease");
        if(!sample){
            auto latest=ignoredTechnique;latest.boundPixelShader=reinterpret_cast<uint64_t>(hdrPS.Get());
            latest.pixelDescriptor=1;probe.ObserveTechnique(latest);
            // Neither a mismatched context nor the preceding frame/warmup is
            // permitted to become the latest observation for this frame.
            auto wrong=latest;wrong.contextIdentity^=8;wrong.pixelDescriptor=0xbad;probe.ObserveTechnique(wrong);
            latest.boundPixelShader=reinterpret_cast<uint64_t>(gapPS.Get());latest.shaderObject=0x12345678;latest.shaderVtable=0x87654321;
            latest.shaderType=7;latest.vertexDescriptor=17;latest.pixelDescriptor=23;
            latest.result=latest.vtableRead=latest.typeRead=latest.nameRead=latest.originalNameRead=1;
            const char controlName[]="Fog\nraw\\\x01";memcpy(latest.name,controlName,sizeof(controlName));
            std::fill(std::begin(latest.originalShaderName),std::end(latest.originalShaderName),'Q');
            latest.originalNameTruncated=1;probe.ObserveTechnique(latest);
        }
        probe.BeforeFinalPass(ctx.Get(),"PreDeferredScope");
        auto old=image(8+sample*4),current=image(28+sample*4);ctx->UpdateSubresource(finalSBS.Get(),0,nullptr,old.data(),width*4,0);
        std::vector<uint8_t> mask(width*height);for(size_t i=0;i<mask.size();++i)mask[i]=current[i*4]?255:0;
        ctx->UpdateSubresource(coverage.Get(),0,nullptr,mask.data(),width,0);
        ID3D11RenderTargetView* raw[8]{};for(UINT i=0;i<8;++i)raw[i]=rt[i].Get();ctx->OMSetRenderTargets(8,raw,dsv.Get());probe.BeforeDraw(ctx.Get());ctx->OMSetRenderTargets(0,nullptr,nullptr);
        ID3D11ShaderResourceView* inputs[]{srv[0].Get(),depthSR.Get(),srv[6].Get(),srv[3].Get(),srv[2].Get()};ctx->CSSetShaderResources(0,5,inputs);
        UINT values[4]{28+sample*4,0,0,0};ctx->UpdateSubresource(cb.Get(),0,nullptr,values,0,0);auto* buffer=cb.Get();ctx->CSSetConstantBuffers(0,1,&buffer);
        auto* output=sssUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);ctx->CSSetShader(sssShader.Get(),nullptr,0);
        probe.BeforeDispatch(ctx.Get(),width/8,height/8,1);probe.CaptureCoverage(ctx.Get(),control.sequence,coverage.Get(),2);
        ctx->Dispatch(width/8,height/8,1);probe.AfterDispatch(ctx.Get());
        ID3D11ShaderResourceView* nullSRV[5]{};ctx->CSSetShaderResources(0,5,nullSRV);
        output=mainUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);ctx->CSSetShader(deferredShader.Get(),nullptr,0);
        probe.BeforeDispatch(ctx.Get(),width/8,height/8,1);ctx->Dispatch(width/8,height/8,1);probe.AfterDispatch(ctx.Get());
        output=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);
        probe.AfterFinalPass(ctx.Get(),"PreDeferredScope");
        Check(probe.failure.empty(),probe.failure.c_str());
        ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);ctx->PSSetConstantBuffers(0,1,&buffer);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ctx->RSSetState(raster.Get());ctx->OMSetDepthStencilState(depthState.Get(),0);
        // A crowded scene can have hundreds of irrelevant late draws before
        // final copy. Retain bounded metadata, not an early capture failure.
        auto* busyRT=finalRT.Get();auto* busySR=srv[0].Get();ctx->OMSetRenderTargets(1,&busyRT,nullptr);ctx->PSSetShaderResources(0,1,&busySR);
        const D3D11_VIEWPORT busyViewport{0,0,FLOAT(width),FLOAT(height),0,1};const D3D11_RECT busyScissor{0,0,LONG(width),LONG(height)};
        ctx->RSSetViewports(1,&busyViewport);ctx->RSSetScissorRects(1,&busyScissor);
        for(unsigned event=0;event<300;++event){probe.BeforeDraw(ctx.Get(),"Draw",0,1);probe.BeforeDraw(ctx.Get(),"Draw",0,1);
            ctx->Draw(0,0);probe.AfterDraw(ctx.Get());probe.AfterDraw(ctx.Get());}
        Check(probe.failure.empty(),"unscoped scene draws exhausted final capture");
        Check(probe.WantsFinalTechniqueObservation(),"non-gap draws consumed callsite lease");
        busySR=nullptr;ctx->PSSetShaderResources(0,1,&busySR);ctx->OMSetRenderTargets(0,nullptr,nullptr);
        // Copy scope can nest its original Dispatch scope; only one bounded
        // window opens, after the completed copy, without fabricating a scope
        // for the following unlabeled graphics/compute work.
        probe.BeforeFinalPass(ctx.Get(),"ISCopySubRegionCS");
        probe.BeforeFinalPass(ctx.Get(),"ISCopySubRegionCS/Dispatch");
        probe.AfterFinalPass(ctx.Get(),"ISCopySubRegionCS/Dispatch");
        probe.AfterFinalPass(ctx.Get(),"ISCopySubRegionCS");
        const std::vector<uint8_t> clearImage(width*height*4,0);
        std::array<ComPtr<ID3D11Query>,2> gapComputeQueries;
        const D3D11_RECT gapScissor{LONG(sample*eyeWidth),0,LONG((sample+1)*eyeWidth),LONG(height)};
        for(unsigned event=0;event<40;++event) {
            const bool computeEvent=event%2!=0;
            ctx->UpdateSubresource(finalSBS.Get(),0,nullptr,clearImage.data(),width*4,0);
            values[1]=sample;ctx->UpdateSubresource(cb.Get(),0,nullptr,values,0,0);
            ID3D11ShaderResourceView* source=srv[0].Get();
            if(computeEvent) {
                ctx->CSSetShader(gapCS.Get(),nullptr,0);ctx->CSSetShaderResources(0,1,&source);
                output=finalUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);
                if(event<4){D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};HR(dev->CreateQuery(&q,&gapComputeQueries[event/2]));ctx->Begin(gapComputeQueries[event/2].Get());}
                probe.BeforeDispatch(ctx.Get(),width/8,height/8,1);ctx->Dispatch(width/8,height/8,1);probe.AfterDispatch(ctx.Get());
                if(event<4)ctx->End(gapComputeQueries[event/2].Get());
                ComPtr<ID3D11ComputeShader> unchanged;ctx->CSGetShader(&unchanged,nullptr,nullptr);Check(unchanged==gapCS,"gap probe changed compute shader");
                ComPtr<ID3D11UnorderedAccessView> unchangedOutput;ctx->CSGetUnorderedAccessViews(0,1,&unchangedOutput);Check(unchangedOutput==finalUAV,"gap probe changed compute output");
                output=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);source=nullptr;ctx->CSSetShaderResources(0,1,&source);
            } else {
                ctx->PSSetShader(gapPS.Get(),nullptr,0);ctx->PSSetShaderResources(0,1,&source);
                auto* target=finalRT.Get();ctx->OMSetRenderTargets(1,&target,nullptr);ctx->RSSetScissorRects(1,&gapScissor);
                ctx->OMSetBlendState(additive.Get(),nullptr,~0u);
                ctx->IASetIndexBuffer(gapIB.Get(),DXGI_FORMAT_R32_UINT,0);
                probe.BeforeDraw(ctx.Get(),"DrawIndexed",6,0);probe.BeforeDraw(ctx.Get(),"DrawIndexed",6,0);
                if(!event){
                    // The narrow BeginTechnique lease runs this one original
                    // fullscreen draw with game raster, not AFW eye clipping.
                    // Its metadata must observe state inside that boundary.
                    ctx->RSSetState(requestedRaster.Get());
                    std::array<D3D11_VIEWPORT,16> issuedViews;issuedViews.fill(busyViewport);
                    std::array<D3D11_RECT,16> issuedRects;issuedRects.fill(busyScissor);
                    ctx->RSSetViewports(sample?16:1,issuedViews.data());ctx->RSSetScissorRects(sample?16:1,issuedRects.data());
                    probe.FinalIssuedDraw(ctx.Get(),6,0,0,0,0,"DrawIndexed","BeginTechniqueLease");
                    // Duplicate observations are bounded; only one actual GPU
                    // draw occurs, and additive pixels expose any replay.
                    probe.FinalIssuedDraw(ctx.Get(),6,0,0,0,0,"DrawIndexed","BeginTechniqueLease");
                    ctx->DrawIndexed(6,0,0);
                    ctx->RSSetState(raster.Get());ctx->RSSetViewports(1,&busyViewport);ctx->RSSetScissorRects(1,&gapScissor);
                }else{
                    probe.FinalIssuedDraw(ctx.Get(),6,0,0,0,0,"DrawIndexed"); // unspecified unscoped boundary remains count-only
                    ctx->DrawIndexed(6,0,0);
                }
                probe.AfterDraw(ctx.Get());probe.AfterDraw(ctx.Get());
                Check(!probe.WantsFinalTechniqueObservation(),"eligible gap draw did not consume once-per-frame provenance lease");
                // Later techniques and additional eligible/nested draws cannot
                // replace the first selected callsite/technique association.
                probe.ObserveTechnique(ignoredTechnique);
                ComPtr<ID3D11RasterizerState> unchangedRaster;ctx->RSGetState(&unchangedRaster);Check(unchangedRaster==raster,"gap probe changed raster");
                D3D11_RECT unchangedRect{};UINT rectCount=1;ctx->RSGetScissorRects(&rectCount,&unchangedRect);Check(rectCount==1&&!memcmp(&unchangedRect,&gapScissor,sizeof(gapScissor)),"gap probe changed scissor");
                ComPtr<ID3D11BlendState> unchangedBlend;FLOAT factors[4]{};UINT sampleMask{};ctx->OMGetBlendState(&unchangedBlend,factors,&sampleMask);Check(unchangedBlend==additive&&sampleMask==~0u,"gap probe changed blend");
                ComPtr<ID3D11PixelShader> unchangedPS;ctx->PSGetShader(&unchangedPS,nullptr,nullptr);Check(unchangedPS==gapPS,"gap probe changed pixel shader");
                ctx->OMSetRenderTargets(0,nullptr,nullptr);source=nullptr;ctx->PSSetShaderResources(0,1,&source);
            }
            Check(probe.failure.empty(),"bounded gap observation failed");
            // Large but legal labels exercise byte-limit omission after the
            // four image events. No staging manifest is rolled back here.
            if(sample && event==3){const std::string longName(512,'x');
                for(ID3D11DeviceChild* object:{static_cast<ID3D11DeviceChild*>(gapPS.Get()),static_cast<ID3D11DeviceChild*>(gapCS.Get()),static_cast<ID3D11DeviceChild*>(material[0].Get()),static_cast<ID3D11DeviceChild*>(finalSBS.Get())})
                    HR(object->SetPrivateData(nameId,512,longName.data()));}
        }
        for(ID3D11DeviceChild* object:{static_cast<ID3D11DeviceChild*>(gapPS.Get()),static_cast<ID3D11DeviceChild*>(gapCS.Get()),static_cast<ID3D11DeviceChild*>(material[0].Get()),static_cast<ID3D11DeviceChild*>(finalSBS.Get())})HR(object->SetPrivateData(nameId,0,nullptr));
        probe.BeforeFinalPass(ctx.Get(),sample?"ISHDRTonemapBlendCinematicFade/Dispatch":"ISHDRTonemapBlendCinematic");
        probe.AfterFinalPass(ctx.Get(),sample?"ISHDRTonemapBlendCinematicFade/Dispatch":"ISHDRTonemapBlendCinematic");
        // Neither more unscoped events nor another copy after HDR reopen the
        // one-shot window. Early metadata is already exhausted in both cases.
        probe.BeforeFinalPass(ctx.Get(),"ISCopySubRegionCS");probe.AfterFinalPass(ctx.Get(),"ISCopySubRegionCS");
        busyRT=finalRT.Get();busySR=srv[0].Get();ctx->OMSetRenderTargets(1,&busyRT,nullptr);ctx->PSSetShaderResources(0,1,&busySR);
        probe.BeforeDraw(ctx.Get(),"Draw",3,1);ctx->Draw(3,0);probe.AfterDraw(ctx.Get());
        ctx->OMSetRenderTargets(0,nullptr,nullptr);busySR=nullptr;ctx->PSSetShaderResources(0,1,&busySR);
        busySR=srv[0].Get();ctx->CSSetShaderResources(0,1,&busySR);output=finalUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);
        probe.BeforeDispatch(ctx.Get(),width/8,height/8,1);ctx->Dispatch(width/8,height/8,1);probe.AfterDispatch(ctx.Get());
        output=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);busySR=nullptr;ctx->CSSetShaderResources(0,1,&busySR);
        Check(probe.failure.empty(),"HDR did not close gap safely");
        ctx->OMSetBlendState(nullptr,nullptr,~0u);ctx->PSSetShader(ps.Get(),nullptr,0);
        ctx->UpdateSubresource(finalSBS.Get(),0,nullptr,old.data(),width*4,0);
        const unsigned queryStart=afw_final_test::queryCalls;
        const auto draw=[&](const char* label,ID3D11ShaderResourceView* source,ID3D11RenderTargetView* destination,UINT viewportWidth,D3D11_RECT scissor,UINT offset,bool nested,bool hdr=false,bool issuedIndexed=false){
            values[1]=offset;ctx->UpdateSubresource(cb.Get(),0,nullptr,values,0,0);
            ID3D11ShaderResourceView* sources[2]{hdr?bloomSR.Get():source,hdr?source:nullptr};
            auto* shader=hdr?hdrPS.Get():ps.Get();ctx->PSSetShader(shader,nullptr,0);
            auto* extra=cb13.Get();ctx->PSSetConstantBuffers(13,1,&extra);
            ctx->OMSetRenderTargets(1,&destination,nullptr);ctx->PSSetShaderResources(0,2,sources);
            const D3D11_VIEWPORT viewport{0,0,FLOAT(viewportWidth),FLOAT(height),0,1};ctx->RSSetViewports(1,&viewport);ctx->RSSetScissorRects(1,&scissor);
            probe.BeforeFinalPass(ctx.Get(),label);
            if(nested)ctx->RSSetState(requestedRaster.Get()); // emulate OC adjusting state inside outer observer
            if(nested){ctx->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R32_UINT,0);auto* rawVB=vb.Get();ctx->IASetVertexBuffers(0,1,&rawVB,&vertexStride,&vertexOffset);}
            probe.BeforeDraw(ctx.Get(),nested?"DrawIndexedInstanced":issuedIndexed?"DrawIndexed":"Draw",3,nested?2:1,0,0,0);
            if(nested){ctx->RSSetState(raster.Get());probe.BeforeDraw(ctx.Get(),"DrawIndexedInstanced",3,2,0,0,0);}
            ComPtr<ID3D11RasterizerState> afterRaster;ctx->RSGetState(&afterRaster);Check(afterRaster==raster,"probe changed raster before original draw");
            D3D11_RECT observed{};UINT n=1;ctx->RSGetScissorRects(&n,&observed);Check(!memcmp(&observed,&scissor,sizeof(scissor)),"probe changed original scissor");
            if(nested){probe.FinalIssuedDraw(ctx.Get(),3,1,0,0,0);ctx->DrawIndexedInstanced(3,1,0,0,0);}
            else if(issuedIndexed){
                // The native image-space callback records the actual original
                // DrawIndexed inside the temporary game-raster scope, before
                // AFW restores its effective state on return.
                ctx->RSSetState(requestedRaster.Get());
                probe.FinalIssuedDraw(ctx.Get(),3,1,0,0,0,"DrawIndexed");ctx->DrawIndexed(3,0,0);
                ctx->RSSetState(raster.Get());
                ComPtr<ID3D11RasterizerState> restored;ctx->RSGetState(&restored);Check(restored==raster,"indexed callback fixture did not restore AFW raster");
            }else ctx->Draw(3,0);
            probe.AfterDraw(ctx.Get());if(nested)probe.AfterDraw(ctx.Get());probe.AfterFinalPass(ctx.Get(),label);
            ComPtr<ID3D11PixelShader> afterPS;ctx->PSGetShader(&afterPS,nullptr,nullptr);Check(afterPS.Get()==shader,"probe changed original PS");
            if(nested){ComPtr<ID3D11Buffer> afterIB,afterVB;DXGI_FORMAT format{};UINT indexOffset{},stride{},vertexStart{};
                ctx->IAGetIndexBuffer(&afterIB,&format,&indexOffset);ctx->IAGetVertexBuffers(0,1,&afterVB,&stride,&vertexStart);
                Check(afterIB==ib&&format==DXGI_FORMAT_R32_UINT&&indexOffset==0,"probe changed original index binding");
                Check(afterVB==vb&&stride==vertexStride&&vertexStart==vertexOffset,"probe changed original vertex binding");}
            sources[0]=sources[1]=nullptr;ctx->PSSetShaderResources(0,2,sources);ctx->OMSetRenderTargets(0,nullptr,nullptr);
            Check(probe.failure.empty(),probe.failure.c_str());
        };
        probe.BeforeFinalPass(ctx.Get(),"NestedContainer");
        draw("ISFullScreenVR",srv[0].Get(),finalRT.Get(),width,{LONG(sample*eyeWidth),0,LONG((sample+1)*eyeWidth),LONG(height)},0,true,true);
        probe.AfterFinalPass(ctx.Get(),"NestedContainer");
        // A generic scoped compute copy needs no shader debug label or b12.
        // Preserve the other eye in the original kernel itself; the probe must
        // merely expose u0 before/after and both full-grid inputs plus constants.
        values[1]=sample;ctx->UpdateSubresource(cb.Get(),0,nullptr,values,0,0);
        auto* extra=cb13.Get();ctx->CSSetConstantBuffers(13,1,&extra);ctx->CSSetShader(finalShader.Get(),nullptr,0);
        ID3D11ShaderResourceView* finalInputs[2]{srv[0].Get(),auxiliarySR.Get()};ctx->CSSetShaderResources(0,2,finalInputs);
        output=finalUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);
        probe.BeforeFinalPass(ctx.Get(),"ISFinalComputeCopy");
        probe.BeforeDispatch(ctx.Get(),width/8,height/8,1);ctx->Dispatch(width/8,height/8,1);probe.AfterDispatch(ctx.Get());
        probe.AfterFinalPass(ctx.Get(),"ISFinalComputeCopy");
        Check(probe.failure.empty(),probe.failure.c_str());
        ComPtr<ID3D11ComputeShader> afterCS;ctx->CSGetShader(&afterCS,nullptr,nullptr);Check(afterCS==finalShader,"probe changed generic final compute shader");
        output=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);finalInputs[0]=finalInputs[1]=nullptr;ctx->CSSetShaderResources(0,2,finalInputs);
        auto finalCurrent=current;for(size_t i=0;i<width*height;++i)finalCurrent[i*4+1]=1;
        for(UINT eye=0;eye<2;++eye)draw("ISCopyDynamicFetchDisabled",finalSR.Get(),monoRT[eye].Get(),eyeWidth,{0,0,LONG(eyeWidth),LONG(height)},eye*eyeWidth,false,false,eye==0);
        Check(afw_final_test::queryCalls-queryStart==3,"duplicate scoped observers repeated raster query");
        afw_capture::NativeFrameV1 frame;frame.sequence=control.sequence;frame.mainDepthIdentity=identity;frame.depth=depth.Get();
        for(UINT eye=0;eye<2;++eye){frame.eye=eye;frame.color=sample?mono[eye].Get():finalSBS.Get();
            frame.colorRect=sample?D3D11_BOX{0,0,0,eyeWidth,height,1}:D3D11_BOX{eye*eyeWidth,0,0,(eye+1)*eyeWidth,height,1};
            frame.depthRect={eye*eyeWidth,0,0,(eye+1)*eyeWidth,height,1};
            Check(probe.Submit(ctx.Get(),frame)==S_OK,"final Submit failed");}
        ctx->Flush(); // TEST ONLY: production uses query DONOTFLUSH and Map DO_NOT_WAIT.
        for(unsigned i=0;i<5000 && probe.saved<sample+1 && probe.failure.empty();++i){probe.Tick(ctx.Get(),control.sequence,identity);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        Check(probe.saved==sample+1,probe.failure.empty()?"final async capture not saved":probe.failure.c_str());
        for(const auto& query:gapComputeQueries){D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};
            Check(ctx->GetData(query.Get(),&stats,sizeof(stats),D3D11_ASYNC_GETDATA_DONOTFLUSH)==S_OK,"gap compute statistics unavailable");
            Check(stats.CSInvocations==width*height,"gap probe issued an additional compute invocation");}
        const auto prefix="sample-"+std::to_string(sample+1);
        auto metadata=ReadFile(root/(prefix+".txt"));std::string text(metadata.begin(),metadata.end());
        for(const auto& required:{"bundle_complete=1","final_color_capture_version=2","final_original_draws_only=1","final_image_draws=8","NOT_native_goal","final_unscoped_seen=302",
            "final_gap_started=1","final_gap_closed_at_hdr=1","final_gap_seen=40","final_gap_image_events=4","final_gap_scope_inferred=0","_image_omission=gap_image_limit"})Check(text.find(required)!=std::string::npos,"final required metadata missing");
        const auto number=[&](const std::string& key){const auto at=text.find(key+"=");Check(at!=std::string::npos,"gap numeric metadata missing");return std::stoul(text.substr(at+key.size()+1));};
        Check(text.find("final_callsite_event_limit=1\r\n")!=std::string::npos&&
              text.find("final_callsite_frame_limit=24\r\n")!=std::string::npos&&
              text.find("final_technique_semantics=latest_returned_BeginTechnique_NOT_certified_draw_owner\r\n")!=std::string::npos,
              "bounded callsite or uncertified technique semantics missing");
        const auto callSite=text.find("_callsite_version=1\r\n");Check(callSite!=std::string::npos,"selected gap draw lacks optional callsite metadata");
        Check(text.find("_callsite_version=1\r\n",callSite+1)==std::string::npos,"more than one callsite recorded for selected frame");
        const auto callSiteStart=text.rfind('\n',callSite)+1;const auto callDraw=text.substr(callSiteStart,callSite-callSiteStart);
        Check(number(callDraw+"_callsite_frames")<=24&&number(callDraw+"_callsite_resolved")<=number(callDraw+"_callsite_frames"),"callsite stack exceeded bounded frame count");
        Check(text.find(callDraw+"_callsite_flags=")!=std::string::npos&&text.find(callDraw+"_technique_owner_certified=0\r\n")!=std::string::npos,
              "optional callsite flags or non-owner warning missing");
        Check(number(callDraw+"_technique_observation_index")==(!sample?2u:0u),"technique latest/context/selected-frame isolation failed");
        if(!sample){
            Check(text.find(callDraw+"_technique_descriptors=17,23\r\n")!=std::string::npos&&
                  text.find(callDraw+"_technique_return_ps_matches_draw=1\r\n")!=std::string::npos,"latest returned matching technique was not retained");
            Check(text.find(callDraw+"_technique_name=Fog\\x0araw\\x5c\\x01\r\n")!=std::string::npos,"control bytes or backslash corrupted technique manifest");
            Check(text.find(callDraw+"_technique_original_name="+std::string(160,'Q')+"\r\n")!=std::string::npos&&
                  text.find(callDraw+"_technique_names_truncated=0,1\r\n")!=std::string::npos,"unterminated bounded technique name overread or truncation flag lost");
        }else Check(text.find(callDraw+"_technique_name=")==std::string::npos,"previous selected-frame technique leaked into optional empty observation");
        Check(number("final_callsite_attempted")==1&&number("final_callsite_retained")==1&&number("final_callsite_omitted")==0,
              "successful callsite attempt/retention summary inconsistent");
        Check(text.find("final_issued_details_policy=named_scope_or_explicit_gap_boundary\r\n")!=std::string::npos&&
              number("final_gap_issued_metadata_limit")==4096&&number("final_gap_issued_details_limit")==1,
              "gap issued-state detail policy and byte limits missing");
        Check(text.find(callDraw+"_scope=\r\n")!=std::string::npos&&text.find(callDraw+"-issued1_boundary=BeginTechniqueLease\r\n")!=std::string::npos,
              "issued technique lease fabricated a Render scope or omitted its boundary");
        Check(text.find(callDraw+"_raster=3,1,0,0,0,0,1,1,0,0")!=std::string::npos&&
              text.find(callDraw+"-issued1_raster=3,1,0,0,0,0,1,0,0,0")!=std::string::npos&&
              text.find(callDraw+"-issued1_scissors="+std::to_string(sample?16:1)+";0,0,128,64")!=std::string::npos&&
              text.find(callDraw+"-issued1_viewports="+std::to_string(sample?16:1)+";0,0,128,64,0,1")!=std::string::npos,
              "unscoped issued state recorded outer/restored AFW state instead of original game state");
        Check(number(callDraw+"_issued_observations")==2&&number(callDraw+"_issued_details")==1&&number(callDraw+"_issued_details_omitted")==1&&
              text.find(callDraw+"-issued2_")==std::string::npos,"duplicate gap issued observations exceeded bounded detail reservation");
        Check(number("final_gap_recorded")<=16&&number("final_gap_recorded")>=4&&number("final_gap_omitted")+number("final_gap_recorded")==40,"gap event accounting exceeded bounds");
        Check(number("final_gap_metadata_bytes")<=32*1024&&number("payload_bytes")<=afw_probe::MaterialOracle::FinalPayloadBudget,"gap byte accounting exceeded bounds");
        if(!sample)Check(number("final_gap_recorded")==16,"small gap events failed reserved event quota");
        else Check(number("final_gap_recorded")<16,"large metadata did not exercise gap byte quota");
        unsigned gapImageCount=0,gapEventCount=0;
        for(size_t at=0;(at=text.find("_phase=post_copy_pre_hdr",at))!=std::string::npos;++at){
            const auto begin=text.rfind('\n',at)+1;const auto event=text.substr(begin,at-begin);
            if(event=="final_gap")continue;++gapEventCount;
            Check(text.find(event+"_scope=\r\n")!=std::string::npos,"gap fabricated an engine scope");
            if(text.find(event+"_images=1\r\n")==std::string::npos)continue;
            ++gapImageCount;
            for(UINT eye=0;eye<2;++eye){const auto sourceEye=cropEye(current,eye);auto expected=sourceEye;
                for(auto& value:expected)value=(eye==sample||event==callDraw)?(value?64:0):0;
                Check(ReadFile(root/(prefix+"-"+event+"-source-t0-before-eye"+std::to_string(eye)+".bin"))==sourceEye,"gap original scene source missing");
                Check(ReadFile(root/(prefix+"-"+event+"-destination-before-eye"+std::to_string(eye)+".bin"))==cropEye(clearImage,eye),"gap destination before mismatched");
                Check(ReadFile(root/(prefix+"-"+event+"-destination-after-eye"+std::to_string(eye)+".bin"))==expected,"gap altered or replayed original draw/dispatch");}
        }
        Check(gapImageCount==4&&gapEventCount==number("final_gap_recorded"),"gap images missing or metadata rolled back after staging");
        const auto scope=text.find("_scope=ISFullScreenVR");Check(scope!=std::string::npos,"late scoped draw was omitted");
        const auto lineStart=text.rfind('\n',scope)+1;const auto firstDraw=text.substr(lineStart,scope-lineStart);
        const auto computeScope=text.find("_scope=ISFinalComputeCopy");Check(computeScope!=std::string::npos,"scoped compute copy was omitted");
        const auto computeLineStart=text.rfind('\n',computeScope)+1;const auto finalDispatch=text.substr(computeLineStart,computeScope-computeLineStart);
        Check(text.find(firstDraw+"_nested_observer=1")!=std::string::npos,"scoped nested observer lost");
        const auto omitted=text.find("final_unscoped_omitted=");Check(omitted!=std::string::npos && std::stoul(text.substr(omitted+23))>=252,"unscoped omission count not explicit");
        Check(text.find(firstDraw+"_ps_label=\r\n")!=std::string::npos,"nameless shader fixture changed");
        Check(text.find("final_pass1_end=PreDeferredScope")!=std::string::npos && text.find("_end=NestedContainer")!=std::string::npos &&
              text.find("_end=ISFullScreenVR")!=std::string::npos,"pre-deferred/nested scope pairing lost");
        Check(text.find(firstDraw+"_game_raster_query=0")!=std::string::npos && text.find(firstDraw+"_game_scissors=1;0,0,128,64")!=std::string::npos,"original game raster query missing");
        Check(text.find(firstDraw+"_game_raster=3,1,0,0,0,0,1,0,0,0")!=std::string::npos &&
              text.find(firstDraw+"-nested1_raster=3,1,0,0,0,0,1,1,0,0")!=std::string::npos,"original/effective scissor states conflated");
        Check(text.find(firstDraw+"_args=3,2,0,0,0")!=std::string::npos && text.find(firstDraw+"-issued1_args=3,1,0,0,0")!=std::string::npos &&
              text.find(firstDraw+"-issued1_raster=3,1,0,0,0,0,1,1,0,0")!=std::string::npos,"requested/issued instance counts or effective raster conflated");
        Check(text.find(firstDraw+"-issued1_kind=DrawIndexedInstanced\r\n")!=std::string::npos,"existing indexed-instanced issue kind lost");
        Check(text.find(firstDraw+"-issued1_boundary=NamedRenderScope\r\n")!=std::string::npos,
              "existing named scope did not infer its issued boundary");
        const auto indexedScope=text.find("_scope=ISCopyDynamicFetchDisabled");Check(indexedScope!=std::string::npos,"indexed callback copy scope missing");
        const auto indexedStart=text.rfind('\n',indexedScope)+1;const auto indexedDraw=text.substr(indexedStart,indexedScope-indexedStart);
        Check(text.find(indexedDraw+"-issued1_kind=DrawIndexed\r\n")!=std::string::npos&&
              text.find(indexedDraw+"-issued1_args=3,1,0,0,0")!=std::string::npos,"original DrawIndexed issued kind or arguments incorrect");
        Check(text.find(indexedDraw+"_raster=3,1,0,0,0,0,1,1,0,0")!=std::string::npos&&
              text.find(indexedDraw+"-issued1_raster=3,1,0,0,0,0,1,0,0,0")!=std::string::npos&&
              text.find(indexedDraw+"-issued1_scissors=1;0,0,64,64")!=std::string::npos,
              "issued DrawIndexed metadata captured restored AFW raster instead of actual game raster");
        const auto indexBytes=ReadFile(root/(prefix+"-"+firstDraw+"-ib.bin"));
        Check(indexBytes.size()==sizeof(indices)&&!memcmp(indexBytes.data(),indices,sizeof(indices)),"initial HDR index snapshot differs from actual triangle indices");
        Check(text.find(firstDraw+"_index_binding="+std::to_string(DXGI_FORMAT_R32_UINT)+",0")!=std::string::npos&&
              text.find(firstDraw+"-ib_layout=12,1,0,1")!=std::string::npos,"initial HDR index format, offset or byte layout missing");
        const auto vertexBytes=ReadFile(root/(prefix+"-"+firstDraw+"-vb0.bin"));
        Check(vertexBytes.size()==sizeof(vertices)&&!memcmp(vertexBytes.data(),vertices,sizeof(vertices)),"initial HDR vertex snapshot differs from bound bytes");
        Check(text.find(firstDraw+"-vb0_binding=16,16")!=std::string::npos&&
              text.find(firstDraw+"-vb0_layout=64,1,0,1")!=std::string::npos,"initial HDR vertex stride, offset or byte layout missing");
        for(UINT eye=0;eye<2;++eye) {
            const auto rasterExpected=cropEye(eye==sample?current:old,eye);
            const auto expected=cropEye(eye==sample?finalCurrent:old,eye);
            const auto oldEye=cropEye(old,eye),currentEye=cropEye(current,eye);
            Check(ReadFile(root/(prefix+"-eye"+std::to_string(eye)+"-post-deferred.bin"))==currentEye,"post-deferred was not current original hand");
            Check(ReadFile(root/(prefix+"-"+firstDraw+"-source-t1-before-eye"+std::to_string(eye)+".bin"))==currentEye,"HDR scene t1 not captured before original");
            Check(!std::filesystem::exists(root/(prefix+"-"+firstDraw+"-source-t0-before-eye"+std::to_string(eye)+".bin")),"small bloom mislabeled as full-grid eye source");
            Check(ReadFile(root/(prefix+"-"+firstDraw+"-destination-before-eye"+std::to_string(eye)+".bin"))==oldEye,"stale destination before lost");
            Check(ReadFile(root/(prefix+"-"+firstDraw+"-destination-after-eye"+std::to_string(eye)+".bin"))==rasterExpected,"probe changed clipped original destination");
            Check(ReadFile(root/(prefix+"-"+finalDispatch+"-source-t0-before-eye"+std::to_string(eye)+".bin"))==currentEye,"compute scene t0 not captured");
            Check(ReadFile(root/(prefix+"-"+finalDispatch+"-source-t1-before-eye"+std::to_string(eye)+".bin"))==cropEye(auxiliaryBytes,eye),"compute auxiliary t1 not captured");
            Check(ReadFile(root/(prefix+"-"+finalDispatch+"-destination-before-eye"+std::to_string(eye)+".bin"))==rasterExpected,"compute destination before lost");
            Check(ReadFile(root/(prefix+"-"+finalDispatch+"-destination-after-eye"+std::to_string(eye)+".bin"))==expected,"probe changed compute original destination");
            Check(ReadFile(root/(prefix+"-eye"+std::to_string(eye)+"-submitted.bin"))==expected,"Submit did not preserve original current/stale parity");
            Check(oldEye!=currentEye,"moving hand test has no motion");
        }
        Check(!std::filesystem::exists(root/(prefix+"-main-depth.bin")),"final probe copied full depth");
        Check(!std::filesystem::exists(root/(prefix+"-cs-b12.bin")),"final probe copied unnecessary constants");
        const UINT rasterValues[4]{28+sample*4,0,0,0},computeValues[4]{28+sample*4,sample,0,0};
        const auto checkConstants=[&](const std::string& name,const UINT* expected){
            const auto bytes=ReadFile(root/(prefix+"-"+name+".bin"));
            Check(bytes.size()==16&&!memcmp(bytes.data(),expected,16),"final constants differ from original bound bytes");
            Check(text.find(name+"_layout=16,1,0,1")!=std::string::npos,"final constants lack explicit byte layout");};
        checkConstants(firstDraw+"-ps-b0",rasterValues);checkConstants(firstDraw+"-ps-b13",extraValues);
        checkConstants(finalDispatch+"-cs-b0",computeValues);checkConstants(finalDispatch+"-cs-b13",extraValues);
        Check(text.find(firstDraw+"-t0_texture=16,8,")!=std::string::npos,"small bloom metadata lost");
    }
    Check(probe.saved==2 && !probe.Armed(),"final capture did not stop after two parities");
    Check(!probe.WantsFinalTechniqueObservation(),"technique observation persisted after completed capture");
    probe.Stop("test_after_success");
    Check(probe.saved==2&&probe.failure.empty(),"completed capture was changed to failed by Stop");
    Check(!std::filesystem::exists(root/"failure.txt")&&!std::filesystem::exists(root/"sample-2-failure.txt"),"Stop fabricated a post-success failure receipt");
    // A near-full metadata window may discard the first eligible provenance
    // record. That MUST consume the stack-walk lease, not retry on every later
    // six-index draw. Vary the bounded prefix to cover hardware-dependent stack
    // record lengths without requiring a fake stack backend in production.
    bool exercisedOmittedCallSite=false;
    for(unsigned prefixEvents=0;prefixEvents<16&&!exercisedOmittedCallSite;++prefixEvents){
        afw_probe::MaterialOracle bounded;bounded.ArmFinalColorCandidate(root/("callsite-quota-"+std::to_string(prefixEvents)));
        ctx->ClearState();++control.sequence;bounded.Control(control,start);++control.sequence;
        Check(bounded.Control(control,start+std::chrono::seconds(10))==S_OK,"quota fixture not selected");bounded.Tick(ctx.Get(),control.sequence,identity);
        ID3D11RenderTargetView* raw[8]{};for(UINT i=0;i<8;++i)raw[i]=rt[i].Get();ctx->OMSetRenderTargets(8,raw,dsv.Get());bounded.BeforeDraw(ctx.Get());ctx->OMSetRenderTargets(0,nullptr,nullptr);
        ID3D11ShaderResourceView* inputs[]{srv[0].Get(),depthSR.Get(),srv[6].Get(),srv[3].Get(),srv[2].Get()};ctx->CSSetShaderResources(0,5,inputs);
        auto* output=sssUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);ctx->CSSetShader(sssShader.Get(),nullptr,0);auto* buffer=cb.Get();ctx->CSSetConstantBuffers(0,1,&buffer);
        bounded.BeforeDispatch(ctx.Get(),width/8,height/8,1);bounded.CaptureCoverage(ctx.Get(),control.sequence,coverage.Get(),2);ctx->Dispatch(width/8,height/8,1);bounded.AfterDispatch(ctx.Get());
        ID3D11ShaderResourceView* empty[5]{};ctx->CSSetShaderResources(0,5,empty);output=mainUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);ctx->CSSetShader(deferredShader.Get(),nullptr,0);
        bounded.BeforeDispatch(ctx.Get(),width/8,height/8,1);ctx->Dispatch(width/8,height/8,1);bounded.AfterDispatch(ctx.Get());output=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);
        bounded.BeforeFinalPass(ctx.Get(),"ISCopySubRegionCS");bounded.AfterFinalPass(ctx.Get(),"ISCopySubRegionCS");
        auto* target=finalRT.Get();ctx->OMSetRenderTargets(1,&target,nullptr);ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(gapPS.Get(),nullptr,0);
        ctx->OMSetDepthStencilState(depthState.Get(),0);ctx->RSSetState(raster.Get());ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const D3D11_VIEWPORT viewport{0,0,FLOAT(width),FLOAT(height),0,1};const D3D11_RECT scissors{0,0,LONG(eyeWidth),LONG(height)};
        ctx->RSSetViewports(1,&viewport);ctx->RSSetScissorRects(1,&scissors);ctx->IASetIndexBuffer(gapIB.Get(),DXGI_FORMAT_R32_UINT,0);
        const std::string longName(512,'q');HR(gapPS->SetPrivateData(nameId,512,longName.data()));HR(finalSBS->SetPrivateData(nameId,512,longName.data()));
        // Small valid source in prefix => metadata only, no image quota consumed.
        auto* smallSource=bloomSR.Get();ctx->PSSetShaderResources(0,1,&smallSource);
        for(unsigned i=0;i<prefixEvents;++i){bounded.BeforeDraw(ctx.Get(),"Draw",0,1);ctx->Draw(0,0);bounded.AfterDraw(ctx.Get());}
        afw_probe::TechniqueObservation latest;latest.contextIdentity=reinterpret_cast<uint64_t>(ctx.Get());latest.boundPixelShader=reinterpret_cast<uint64_t>(gapPS.Get());
        std::fill(std::begin(latest.name),std::end(latest.name),'\x01');std::fill(std::begin(latest.originalShaderName),std::end(latest.originalShaderName),'\x02');
        bounded.ObserveTechnique(latest);
        auto* source=srv[0].Get();ctx->PSSetShaderResources(0,1,&source);
        for(unsigned i=0;i<4;++i){bounded.BeforeDraw(ctx.Get(),"DrawIndexed",6,0);ctx->DrawIndexed(6,0,0);bounded.AfterDraw(ctx.Get());}
        const bool leaseConsumed=!bounded.WantsFinalTechniqueObservation();Check(bounded.failure.empty(),"optional quota omission failed otherwise valid capture");
        bounded.Stop("test_callsite_quota_receipt");
        auto bytes=ReadFile(bounded.Directory()/"sample-1-failure.txt");const std::string receipt(bytes.begin(),bytes.end());
        Check(receipt.size()<=256*1024,"optional caller receipt exceeded manifest hard budget");
        const auto at=receipt.find("_callsite_version=1\r\n");
        if(at!=std::string::npos)Check(receipt.find("_callsite_version=1\r\n",at+1)==std::string::npos,"quota pressure repeated captured callsite record");
        if(receipt.find("final_callsite_attempted=1\r\nfinal_callsite_retained=0\r\n")!=std::string::npos){
            Check(leaseConsumed,"discarded callsite metadata permitted repeated stack attempts");
            Check(at==std::string::npos,"discarded callsite left partial metadata record");exercisedOmittedCallSite=true;
        }
        HR(gapPS->SetPrivateData(nameId,0,nullptr));HR(finalSBS->SetPrivateData(nameId,0,nullptr));
    }
    Check(exercisedOmittedCallSite,"fixture did not exercise discarded first callsite attempt");
    // Failure receipts retain bounded event metadata and cannot be mistaken
    // for a complete sample. No failure test issues a malformed GPU command.
    for(unsigned fault=0;fault<8;++fault) {
        afw_probe::MaterialOracle broken;broken.ArmFinalColorCandidate(root/("reject-"+std::to_string(fault)));
        ctx->ClearState();++control.sequence;broken.Control(control,start);++control.sequence;
        Check(broken.Control(control,start+std::chrono::seconds(10))==S_OK,"fault capture not selected");broken.Tick(ctx.Get(),control.sequence,identity);
        ID3D11RenderTargetView* raw[8]{};for(UINT i=0;i<8;++i)raw[i]=rt[i].Get();ctx->OMSetRenderTargets(8,raw,dsv.Get());broken.BeforeDraw(ctx.Get());ctx->OMSetRenderTargets(0,nullptr,nullptr);
        ID3D11ShaderResourceView* inputs[]{srv[0].Get(),depthSR.Get(),srv[6].Get(),srv[3].Get(),srv[2].Get()};ctx->CSSetShaderResources(0,5,inputs);
        auto* output=sssUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);ctx->CSSetShader(sssShader.Get(),nullptr,0);auto* buffer=cb.Get();ctx->CSSetConstantBuffers(0,1,&buffer);
        broken.BeforeDispatch(ctx.Get(),width/8,height/8,1);broken.CaptureCoverage(ctx.Get(),control.sequence,coverage.Get(),2);ctx->Dispatch(width/8,height/8,1);broken.AfterDispatch(ctx.Get());
        ID3D11ShaderResourceView* empty[5]{};ctx->CSSetShaderResources(0,5,empty);output=mainUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);ctx->CSSetShader(deferredShader.Get(),nullptr,0);
        broken.BeforeDispatch(ctx.Get(),width/8,height/8,1);ctx->Dispatch(width/8,height/8,1);broken.AfterDispatch(ctx.Get());output=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);
        Check(broken.failure.empty(),"fault fixture invalid before injected fault");
        if(fault==0){broken.BeforeFinalPass(ctx.Get(),"ISCopy");broken.BeforeDraw(ctx.Get(),"Draw",3,1);broken.AfterFinalPass(ctx.Get(),"ISCopy");
            Check(broken.failure=="final_pass_end_order","missing original draw completion accepted");}
        else if(fault==1){broken.BeforeFinalPass(nullptr,"ISCopy");Check(broken.failure=="final_pass_order","wrong final context accepted");}
        else if(fault==2){broken.BeforeFinalPass(ctx.Get(),"ISCopy");for(unsigned i=0;i<300 && broken.failure.empty();++i){broken.BeforeDraw(ctx.Get(),"Draw",3,1);broken.AfterDraw(ctx.Get());}
            Check(broken.failure=="final_event_budget" || broken.failure=="final_metadata_budget","unbounded event metadata accepted");}
        else {
            const bool computeFault=fault==4||fault>=6;
            const bool predicated=fault==3||fault==4;
            const bool badOutput=fault==7;
            D3D11_TEXTURE2D_DESC badDesc{};material[0]->GetDesc(&badDesc);badDesc.MipLevels=2;
            ComPtr<ID3D11Texture2D> badTexture;HR(dev->CreateTexture2D(&badDesc,nullptr,&badTexture));
            D3D11_SHADER_RESOURCE_VIEW_DESC badSRDesc{};badSRDesc.Format=badDesc.Format;badSRDesc.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
            badSRDesc.Texture2D.MostDetailedMip=1;badSRDesc.Texture2D.MipLevels=1;
            ComPtr<ID3D11ShaderResourceView> badSR;HR(dev->CreateShaderResourceView(badTexture.Get(),&badSRDesc,&badSR));
            D3D11_UNORDERED_ACCESS_VIEW_DESC badUAVDesc{};badUAVDesc.Format=badDesc.Format;badUAVDesc.ViewDimension=D3D11_UAV_DIMENSION_TEXTURE2D;badUAVDesc.Texture2D.MipSlice=1;
            ComPtr<ID3D11UnorderedAccessView> badUAV;HR(dev->CreateUnorderedAccessView(badTexture.Get(),&badUAVDesc,&badUAV));
            ID3D11ShaderResourceView* source=(predicated||badOutput)?srv[0].Get():badSR.Get();
            if(computeFault){
                ctx->CSSetShader(finalShader.Get(),nullptr,0);ctx->CSSetShaderResources(0,1,&source);
                output=badOutput?badUAV.Get():finalUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);
            }else{
                ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);ctx->PSSetShaderResources(0,1,&source);
                auto* target=finalRT.Get();ctx->OMSetRenderTargets(1,&target,nullptr);
                ctx->PSSetConstantBuffers(0,1,&buffer);ctx->RSSetState(raster.Get());ctx->OMSetDepthStencilState(depthState.Get(),0);
                const D3D11_VIEWPORT viewport{0,0,FLOAT(width),FLOAT(height),0,1};const D3D11_RECT scissors{0,0,LONG(width),LONG(height)};
                ctx->RSSetViewports(1,&viewport);ctx->RSSetScissorRects(1,&scissors);
            }
            ComPtr<ID3D11Predicate> predicate;
            if(predicated){D3D11_QUERY_DESC query{D3D11_QUERY_OCCLUSION_PREDICATE,0};HR(dev->CreatePredicate(&query,&predicate));
                ctx->Begin(predicate.Get());ctx->End(predicate.Get());ctx->SetPredication(predicate.Get(),FALSE);}
            broken.BeforeFinalPass(ctx.Get(),"ISInvalidCopy");
            if(computeFault)broken.BeforeDispatch(ctx.Get(),width/8,height/8,1);else broken.BeforeDraw(ctx.Get(),"Draw",3,1);
            if(predicated){
                Check(broken.failure==(computeFault?"final_predicated_image_dispatch":"final_predicated_image_draw"),"predicated final image was certified");
                ComPtr<ID3D11Predicate> after;BOOL value=TRUE;ctx->GetPredication(&after,&value);
                Check(after==predicate&&!value,"final probe changed original predication");ctx->SetPredication(nullptr,FALSE);
            }else{
                Check(broken.failure.empty(),"unsupported view did not remain a metadata-only observation");
                // No malformed GPU command: complete the diagnostic callback
                // without drawing or dispatching through the invalid domain.
                if(computeFault)broken.AfterDispatch(ctx.Get());else broken.AfterDraw(ctx.Get());
                broken.AfterFinalPass(ctx.Get(),"ISInvalidCopy");
                Check(broken.failure.empty(),"unsupported view observation failed pairing");
                broken.Stop("test_invalid_view_metadata_only");
            }
        }
        Check(!std::filesystem::exists(broken.Directory()/"sample-1.txt"),"failed final bundle certified");
        auto bytes=ReadFile(broken.Directory()/"sample-1-failure.txt");std::string text(bytes.begin(),bytes.end());
        Check(text.find("bundle_complete=0")!=std::string::npos && text.find("failure="+broken.failure)!=std::string::npos,"bounded failure receipt missing");
        if(fault>=5){Check(text.find("_image_domain=0")!=std::string::npos&&text.find("_images=0")!=std::string::npos,"bad view was misrepresented as captured image domain");
            Check(text.find("-destination-before") ==std::string::npos&&text.find("-source-t0-before")==std::string::npos,"bad view produced certified image planes");}
    }
    for(UINT w:{1u,64u,2578u,3644u})for(UINT h:{1u,64u,2578u})for(UINT eye=0;eye<2;++eye){const auto crop=afw_probe::MaterialOracle::FinalCrop(w,h,eye);
        Check(crop.left>=eye*w && crop.right<=(eye+1)*w && crop.top<crop.bottom && crop.bottom<=h &&
              crop.right-crop.left<=512 && crop.bottom-crop.top<=512,"final crop out of bounds");}
    ctx->ClearState();ctx->Flush();
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<uint8_t> bytes(size);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());messages->GetMessage(i,m,&size);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);}
    std::cout<<"PASS "<<checks<<" final color checks; output "<<root<<'\n';return 0;
}
