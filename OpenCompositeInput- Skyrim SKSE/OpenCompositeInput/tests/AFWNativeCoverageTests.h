#pragma once
// Uses NativeMaterialTests' D3D helpers; no game/runtime required.
void STDMETHODCALLTYPE CoverageOM(ID3D11DeviceContext* c,UINT n,ID3D11RenderTargetView*const*r,ID3D11DepthStencilView*d){c->OMSetRenderTargets(n,r,d);}
void RunCoverageTests(ID3D11Device* dev,ID3D11DeviceContext* c){
    namespace cov=afw_native_coverage;
    constexpr UINT W=64,H=32;
    constexpr char source[]=R"(
float4 VS(uint v:SV_VertexID,uint i:SV_InstanceID):SV_Position{
 float2 p[3]={float2(-.9,-.9),float2(-.5,.9),float2(-.1,-.9)};return float4(p[v]+float2(i,0),.5,1);}
float4 Occluder(uint v:SV_VertexID):SV_Position {float2 p[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};return float4(p[v],.2,1);}
void Z(float4 p:SV_Position){clip(abs(p.y-14)-2.2);}
struct O {float3 a:SV_Target0;float2 b:SV_Target1;float4 c:SV_Target2;float4 d:SV_Target3;
float3 e:SV_Target4;float4 f:SV_Target5;float3 g:SV_Target6;float h:SV_Target7;};
O PS(float4 p:SV_Position){Z(p);O o=(O)0;o.a=p.y<20?0:float3(.8,.2,.3);o.d=1;return o;}
)";
    auto v=Compile(source,"VS","vs_5_0"),p=Compile(source,"PS","ps_5_0"),zp=Compile(source,"Z","ps_5_0");
    auto ov=Compile(source,"Occluder","vs_5_0");
    ComPtr<ID3D11VertexShader> vs,occVS;ComPtr<ID3D11PixelShader> ps,zps;
    HR(dev->CreateVertexShader(ov->GetBufferPointer(),ov->GetBufferSize(),nullptr,&occVS));
    HR(dev->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs));
    HR(dev->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps));
    HR(dev->CreatePixelShader(zp->GetBufferPointer(),zp->GetBufferSize(),nullptr,&zps));
    c->VSSetShader(vs.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_VIEWPORT viewport{0,0,W,H,0,1};c->RSSetViewports(1,&viewport);
    D3D11_TEXTURE2D_DESC desc{};desc.Width=W;desc.Height=H;desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R24G8_TYPELESS;desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> depth;ComPtr<ID3D11DepthStencilView> ds;
    HR(dev->CreateTexture2D(&desc,nullptr,&depth));
    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    HR(dev->CreateDepthStencilView(depth.Get(),&dv,&ds));
    const auto identity=reinterpret_cast<uint64_t>(depth.Get());
    std::array<ComPtr<ID3D11Texture2D>,8> tex;std::array<ComPtr<ID3D11RenderTargetView>,8> rt;ID3D11RenderTargetView* raw[8]{};
    desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    for(unsigned i=0;i<8;++i){desc.Format=mat::Formats[i];HR(dev->CreateTexture2D(&desc,nullptr,&tex[i]));
        HR(dev->CreateRenderTargetView(tex[i].Get(),nullptr,&rt[i]));raw[i]=rt[i].Get();}
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;dd.DepthFunc=D3D11_COMPARISON_EQUAL;
    ComPtr<ID3D11DepthStencilState> equal;HR(dev->CreateDepthStencilState(&dd,&equal));
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_BACK;rd.DepthClipEnable=TRUE;rd.ScissorEnable=TRUE;
    ComPtr<ID3D11RasterizerState> clipped;HR(dev->CreateRasterizerState(&rd,&clipped));
    const float clear[]{.1f,.2f,.3f,.4f};cov::Pass pass;
    struct Call{ID3D11DeviceContext* c;unsigned calls=0;}call{c};
    afw_scene_depth::RequestV1 original;original.mainDepthIdentity=identity;original.user=&call;
    original.draw=[](void*u){auto&a=*static_cast<Call*>(u);++a.calls;a.c->DrawInstanced(3,2,0,0);};
    for(unsigned eye=0;eye<2;++eye){
        c->RSSetState(nullptr);c->OMSetRenderTargets(0,nullptr,ds.Get());c->OMSetDepthStencilState(nullptr,0);
        c->ClearDepthStencilView(ds.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,39);c->PSSetShader(zps.Get(),nullptr,0);
        c->DrawInstanced(3,2,0,0);
        // Block a region that the original color shader would otherwise write.
        ComPtr<ID3D11DeviceContext1> c1;HR(c->QueryInterface(IID_PPV_ARGS(&c1)));
        const D3D11_RECT occluder{0,23,W,29};c->RSSetState(clipped.Get());c->RSSetScissorRects(1,&occluder);
        c->VSSetShader(occVS.Get(),nullptr,0);c->Draw(3,0);c->VSSetShader(vs.Get(),nullptr,0);c->RSSetState(nullptr);
        const auto zBefore=Read(dev,c,depth.Get(),4);
        c->OMSetRenderTargets(8,raw,ds.Get());c->OMSetDepthStencilState(equal.Get(),17);c->OMSetBlendState(nullptr,clear,UINT_MAX);
        c->PSSetShader(ps.Get(),nullptr,0);
        std::array<std::vector<uint8_t>,8> before;
        for(unsigned i=0;i<8;++i)c->ClearRenderTargetView(rt[i].Get(),clear);
        // Native draw defines independent truth via albedo, not color zero.
        c->DrawInstanced(3,2,0,0);const auto reference=Read(dev,c,tex[3].Get(),4);
        for(unsigned i=0;i<8;++i){c->ClearRenderTargetView(rt[i].Get(),clear);before[i]=Read(dev,c,tex[i].Get(),i==7?2:4);}
        D3D11_RECT sc{LONG(eye*W/2),0,LONG((eye+1)*W/2),H};c->RSSetState(clipped.Get());c->RSSetScissorRects(1,&sc);
        original.sequence=100+eye;cov::RequestV1 request;
        Check(pass.Prepare(c,original,W,H,request),"coverage prepare failed");
        mat::Targets targets;Check(cov::Classify(c,request,targets),"private original PS rejected");
        HR(cov::Issue(c,request,nullptr,0,nullptr,SetRS,SetSC,CoverageOM));pass.Issued(true);
        Check(call.calls==eye+1,"coverage callback count changed");
        for(unsigned i=0;i<8;++i)Check(Read(dev,c,tex[i].Get(),i==7?2:4)==before[i],"coverage changed game MRT");
        Check(Read(dev,c,depth.Get(),4)==zBefore,"coverage changed game depth/stencil");
        ComPtr<ID3D11RasterizerState> actual;c->RSGetState(&actual);Check(actual==clipped,"coverage lost raster");
        UINT count=1;D3D11_RECT actualRect{};c->RSGetScissorRects(&count,&actualRect);
        Check(count==1&&!memcmp(&sc,&actualRect,sizeof(sc)),"coverage lost scissor");
        ID3D11RenderTargetView* actualRT[8]{};ComPtr<ID3D11DepthStencilView> actualDS;c->OMGetRenderTargets(8,actualRT,&actualDS);
        for(unsigned i=0;i<8;++i){Check(actualRT[i]==raw[i],"coverage lost OM target");actualRT[i]->Release();}
        Check(actualDS==ds,"coverage lost DSV");
        // Repeat union must not clear previously written coverage.
        cov::RequestV1 repeat;Check(pass.Prepare(c,original,W,H,repeat),"same-frame repeat rejected");
        Check(pass.totalClears==eye+1,"same-frame private color cleared twice");
        // Exercise complete immediate-state preservation with a ranged CS CB.
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=1024;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        ComPtr<ID3D11Buffer> cb;HR(dev->CreateBuffer(&bd,nullptr,&cb));ID3D11Buffer* cbRaw=cb.Get();UINT first=16,num=16;
        c1->CSSetConstantBuffers1(2,1,&cbRaw,&first,&num);
        Check(pass.Resolve(c,original.sequence),"coverage resolve failed");
        ID3D11Buffer* got=nullptr;UINT gotFirst=0,gotNum=0;c1->CSGetConstantBuffers1(2,1,&got,&gotFirst,&gotNum);
        Check(got==cb.Get()&&gotFirst==first&&gotNum==num,"resolve lost CB range");if(got)got->Release();
        Check(pass.Resolve(c,original.sequence)&&pass.totalResolves==eye+1,"resolve repeated dispatch");
        Check(pass.Mask(original.sequence)&&!pass.Mask(original.sequence-1),"stale mask published");
        const auto mask=Read(dev,c,pass.Mask(original.sequence),1);unsigned covered=0,black=0;
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){const size_t pixel=y*W+x;
            const bool expected=memcmp(reference.data()+pixel*4,before[3].data()+pixel*4,4)!=0;
            Check(mask[pixel]==(expected?255:0),"mask differs from original PS/depth coverage");
            if(expected){++covered;if(y<20)++black;}
        }
        Check(covered>100&&black>50,"black-pixel/cutout fixture empty");
        afw_native_hands::Visibility visible;
        Check(visible.Snapshot(c,original.sequence,identity,pass.Mask(original.sequence),depth.Get()),"hand depth snapshot failed");
        std::vector<float> finalZ(W*H);
        for(unsigned i=0;i<W*H;++i){uint32_t z;memcpy(&z,zBefore.data()+i*4,4);finalZ[i]=float(z&0xffffff)/float(0xffffff);
            if(i%3==0)finalZ[i]=.1f; // a later occluder must invalidate hand coverage
            if(i%11==0)finalZ[i]=std::numeric_limits<float>::quiet_NaN();}
        D3D11_TEXTURE2D_DESC fd{};fd.Width=W;fd.Height=H;fd.ArraySize=fd.MipLevels=fd.SampleDesc.Count=1;
        fd.Format=DXGI_FORMAT_R32_FLOAT;fd.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA fi{finalZ.data(),W*4,0};ComPtr<ID3D11Texture2D> finalDepth;
        HR(dev->CreateTexture2D(&fd,&fi,&finalDepth));
        afw_native_hands::RequestV1 vr;vr.sequence=original.sequence;vr.mainDepthIdentity=identity;vr.finalDepth=finalDepth.Get();
        afw_native_hands::ResultV1 vo;ComPtr<ID3D11Texture2D> verified;
        for(unsigned half=0;half<2;++half){vr.eye=half;vr.rect={half*W/2,0,0,(half+1)*W/2,H,1};
            HR(visible.Resolve(c,vr,vo));Check(afw_native_hands::Usable(vr,vo),"visible hand contract mismatch");verified.Attach(vo.mask);vo.mask=nullptr;}
        const auto vm=Read(dev,c,verified.Get(),1);
        for(unsigned i=0;i<W*H;++i)Check(vm[i]==(mask[i]&&i%3!=0&&i%11!=0?255:0),"late occlusion/depth validation incorrect");
        c1->CSGetConstantBuffers1(2,1,&got,&gotFirst,&gotNum);
        Check(got==cb.Get()&&gotFirst==first&&gotNum==num,"hand visibility lost CB range");if(got)got->Release();
        ++vr.sequence;Check(visible.Resolve(c,vr,vo)==S_FALSE&&!vo.mask,"stale hand visibility accepted");--vr.sequence;
        ++vr.rect.left;Check(FAILED(visible.Resolve(c,vr,vo))&&!vo.mask,"wrong eye rect accepted");--vr.rect.left;
        visible.Invalidate();Check(visible.Resolve(c,vr,vo)==S_FALSE&&!vo.mask,"invalidated hand mask survived");
        Check(!pass.Prepare(c,original,W,H,repeat),"late draw after resolve accepted");
        Check(!pass.Mask(original.sequence),"partial mask survived late write rejection");
    }
    cov::RequestV1 bad;original.sequence=102;Check(pass.Prepare(c,original,W,H,bad),"new frame rejected");
    mat::Targets targets;auto alias=bad;alias.privateColor=raw[0];Check(!cov::Classify(c,alias,targets),"game color used as private coverage");
    c->OMSetDepthStencilState(nullptr,0);Check(!cov::Classify(c,bad,targets),"writable depth accepted");c->OMSetDepthStencilState(equal.Get(),0);
    D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE,0};ComPtr<ID3D11Predicate> pred;HR(dev->CreatePredicate(&q,&pred));
    c->Begin(pred.Get());c->End(pred.Get());c->SetPredication(pred.Get(),FALSE);
    Check(!cov::Classify(c,bad,targets),"predicated coverage accepted");
    Check(!pass.Prepare(c,original,W,H,bad),"predicated private clear accepted");c->SetPredication(nullptr,FALSE);
    bad.privateBlend=nullptr;Check(!cov::Classify(c,bad,targets),"null private blend accepted");
    Check(pass.totalDraws==2&&pass.totalResolves==2,"coverage counters disagree");
    pass.Release();Check(!pass.Mask(102)&&pass.Bytes()==0,"coverage resources not released");c->ClearState();
}
