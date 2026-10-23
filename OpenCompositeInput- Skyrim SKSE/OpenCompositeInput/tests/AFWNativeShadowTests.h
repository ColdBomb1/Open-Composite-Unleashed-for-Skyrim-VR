#pragma once
// Included by native material tests to exercise the SAME trial client and
// independent OC-side reader/classifier, not a replacement toy warp.
namespace shadow_test {
afw_native_shadow::Reader reader;
unsigned callbacks=0;
HRESULT __cdecl Route(ID3D11DeviceContext*c,const afw_native_shadow::RequestV1*r){
    if(!r||!afw_native_shadow::Valid(*r))return E_INVALIDARG;
    if(reader.Classify(c,*r)!=afw_native_shadow::Reject::None)return S_FALSE;
    return afw_scene_depth::Issue(c,r->Original(),nullptr,0,nullptr,SetRS,SetSC);
}
HRESULT __cdecl RejectRoute(ID3D11DeviceContext*,const afw_native_shadow::RequestV1*){return S_FALSE;}
void Guard(){Check(afw_probe::nativeSceneDepthIssuing==1&&afw_probe::drawObserverDepth>0,"shadow missing recursion/observer guard");++callbacks;}
void STDMETHODCALLTYPE DII(ID3D11DeviceContext*c,UINT n,UINT i,UINT s,INT b,UINT f){
    Guard();Check(n==3&&i==2&&s==1&&b==0&&f==0,"shadow stereo args changed");c->DrawIndexedInstanced(n,i,s,b,f);}
void STDMETHODCALLTYPE DI(ID3D11DeviceContext*c,UINT n,UINT s,INT b){Guard();Check(n==3&&s==1&&b==0,"shadow indexed args changed");c->DrawIndexed(n,s,b);}
void STDMETHODCALLTYPE D(ID3D11DeviceContext*c,UINT n,UINT s){Guard();Check(n==3&&s==0,"shadow vertex args changed");c->Draw(n,s);}
void STDMETHODCALLTYPE Inst(ID3D11DeviceContext*c,UINT n,UINT i,UINT s,UINT f){Guard();Check(n==3&&i==2&&s==0&&f==0,"shadow instanced args changed");c->DrawInstanced(n,i,s,f);}
}
void RunShadowTests(ID3D11Device*d,ID3D11DeviceContext*c){
    using namespace shadow_test;using R=afw_native_shadow::Reject;using Access=afw_probe::NativeMaterialTrialTestAccess;
    constexpr UINT W=64,H=32;
    const char* source=R"(
float4 VS(uint v:SV_VertexID,uint i:SV_InstanceID):SV_Position{
 float2 p[3]={float2(-.9,-.8),float2(-.5,.8),float2(-.1,-.8)};return float4(p[v]+float2(i,0),.5,1);
}
float4 PS(float4 p:SV_Position):SV_Target{clip(abs(p.y-15)-1);return float4(p.x/64,.2,.3,1);}
)";
    auto vb=Compile(source,"VS","vs_5_0"),pb=Compile(source,"PS","ps_5_0");
    ComPtr<ID3D11VertexShader>vs;ComPtr<ID3D11PixelShader>ps;
    HR(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs));
    HR(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps));
    c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const uint32_t indices[]{99,0,1,2};D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(indices);bd.BindFlags=D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data{indices};ComPtr<ID3D11Buffer>ib;HR(d->CreateBuffer(&bd,&data,&ib));c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R32_UINT,0);
    D3D11_VIEWPORT vp{0,0,W,H,0,1};c->RSSetViewports(1,&vp);
    D3D11_TEXTURE2D_DESC td{};td.Width=W;td.Height=H;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D>depth;HR(d->CreateTexture2D(&td,nullptr,&depth));
    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11DepthStencilView>ds;HR(d->CreateDepthStencilView(depth.Get(),&dv,&ds));
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D>shadow,other;ComPtr<ID3D11RenderTargetView>rt,otherRT;ComPtr<ID3D11ShaderResourceView>srv,otherSRV;
    HR(d->CreateTexture2D(&td,nullptr,&shadow));HR(d->CreateTexture2D(&td,nullptr,&other));
    HR(d->CreateRenderTargetView(shadow.Get(),nullptr,&rt));HR(d->CreateRenderTargetView(other.Get(),nullptr,&otherRT));
    HR(d->CreateShaderResourceView(shadow.Get(),nullptr,&srv));HR(d->CreateShaderResourceView(other.Get(),nullptr,&otherSRV));
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;dd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
    ComPtr<ID3D11DepthStencilState>readDepth;HR(d->CreateDepthStencilState(&dd,&readDepth));c->OMSetDepthStencilState(readDepth.Get(),0);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_BACK;rd.DepthClipEnable=TRUE;rd.ScissorEnable=TRUE;
    ComPtr<ID3D11RasterizerState>clip;HR(d->CreateRasterizerState(&rd,&clip));
    const uint64_t identity=reinterpret_cast<uint64_t>(depth.Get());
    const FLOAT clear[]{1,0,0,0};c->ClearDepthStencilView(ds.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
    c->ClearRenderTargetView(otherRT.Get(),clear);const auto otherBefore=Read(d,c,other.Get(),4),depthBefore=Read(d,c,depth.Get(),4);
    using K=afw_probe::ObservedDraw::Kind;
    afw_probe::ObservedDraw draw{.kind=K::IndexedInstanced,.original=reinterpret_cast<uintptr_t>(DII),.count=3,.instances=2,.start=1};
    for(UINT eye=0;eye<2;++eye){
        const uint32_t seq=100+eye*10;afw_probe::NativeMaterialTrial trial;Access::Init(trial,seq);Access::Shadow(trial,shadow_test::Route);
        auto& z=afw_probe::nativeSceneDepth;z.enabled=true;z.observerFailed=false;z.issued=11;z.clearContext=c;z.clearSequence=seq;z.clearIdentity=identity;
        c->OMSetRenderTargets(1,rt.GetAddressOf(),ds.Get());c->ClearRenderTargetView(rt.Get(),clear);
        Check(!trial.TryShadow(c,seq,identity,true,draw),"unlearned shadow resource accepted");
        auto learn=[&](uint32_t at,ID3D11ShaderResourceView* view){
            c->OMSetRenderTargets(0,nullptr,ds.Get());c->PSSetShaderResources(14,1,&view);
            const bool a=Access::LearnShadow(trial,c,at,identity,W,H),b=reader.Observe(c,at,identity,W,H);
            ID3D11ShaderResourceView* nullSRV=nullptr;c->PSSetShaderResources(14,1,&nullSRV);c->OMSetRenderTargets(1,rt.GetAddressOf(),ds.Get());return a&&b;
        };
        Check(learn(seq-1,srv.Get()),"actual shadow reader not learned");
        Check(!trial.TryShadow(c,seq,identity,false,draw),"non-Utility shadow accepted");
        Check(!trial.TryShadow(c,seq-1,identity,true,draw),"stale trial sequence accepted");
        Check(!trial.TryShadow(c,seq,identity+1,true,draw),"wrong main depth accepted");
        Check(!trial.TryShadow(c,seq,identity,true,draw),"missing current shadow clear accepted");
        trial.materialClears.Observe(c,seq-1,rt.Get(),clear);Check(!trial.TryShadow(c,seq,identity,true,draw),"previous shadow clear accepted");
        trial.materialClears.Observe(c,seq,rt.Get(),clear);
        z.issued=10;Check(!trial.TryShadow(c,seq,identity,true,draw),"shadow before stereo depth accepted");z.issued=11;
        z.clearSequence=seq-1;Check(!trial.TryShadow(c,seq,identity,true,draw),"shadow stale depth clear accepted");z.clearSequence=seq;
        z.observerFailed=true;Check(!trial.TryShadow(c,seq,identity,true,draw),"failed observer accepted");z.observerFailed=false;
        auto indirect=draw;indirect.kind=K::IndexedIndirect;Check(!trial.TryShadow(c,seq,identity,true,indirect),"indirect shadow accepted");
        auto zero=draw;zero.count=0;Check(!trial.TryShadow(c,seq,identity,true,zero),"empty shadow accepted");
        afw_native_shadow::RequestV1 req;req.sequence=seq;req.mainDepthIdentity=identity;req.shadowIdentity=reinterpret_cast<uint64_t>(shadow.Get());req.draw=[](void*){};
        Check(reader.Classify(c,req)==R::None,"valid shadow rejected");
        auto bad=req;bad.shadowIdentity=reinterpret_cast<uint64_t>(other.Get());Check(reader.Classify(c,bad)==R::Domain,"caller-selected unrelated shadow accepted");
        bad=req;bad.version=2;Check(!afw_native_shadow::Valid(bad),"invalid shadow ABI accepted");
        c->OMSetRenderTargets(1,otherRT.GetAddressOf(),ds.Get());Check(reader.Classify(c,req)==R::Target,"unrelated color target accepted");
        ID3D11RenderTargetView* two[]{rt.Get(),otherRT.Get()};c->OMSetRenderTargets(2,two,ds.Get());Check(reader.Classify(c,req)==R::Target,"extra world color output accepted");c->OMSetRenderTargets(1,rt.GetAddressOf(),ds.Get());
        c->OMSetDepthStencilState(nullptr,0);Check(reader.Classify(c,req)==R::Depth,"writable depth accepted");c->OMSetDepthStencilState(readDepth.Get(),0);
        auto stencil=dd;stencil.StencilEnable=TRUE;stencil.StencilWriteMask=255;stencil.StencilReadMask=255;
        stencil.FrontFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_REPLACE,D3D11_COMPARISON_ALWAYS};stencil.BackFace=stencil.FrontFace;
        ComPtr<ID3D11DepthStencilState>writeStencil;HR(d->CreateDepthStencilState(&stencil,&writeStencil));c->OMSetDepthStencilState(writeStencil.Get(),0);
        Check(reader.Classify(c,req)==R::Depth,"writable stencil accepted");c->OMSetDepthStencilState(readDepth.Get(),0);
        c->PSSetShader(nullptr,nullptr,0);Check(reader.Classify(c,req)==R::Shader,"missing shadow shader accepted");c->PSSetShader(ps.Get(),nullptr,0);
        D3D11_BLEND_DESC blend{};ComPtr<ID3D11BlendState>zeroWrite;HR(d->CreateBlendState(&blend,&zeroWrite));c->OMSetBlendState(zeroWrite.Get(),nullptr,UINT_MAX);
        Check(reader.Classify(c,req)==R::Blend,"zero color writes accepted");c->OMSetBlendState(nullptr,nullptr,UINT_MAX);
        ComPtr<ID3D11UnorderedAccessView>uav;HR(d->CreateUnorderedAccessView(other.Get(),nullptr,&uav));
        c->OMSetRenderTargetsAndUnorderedAccessViews(1,rt.GetAddressOf(),ds.Get(),1,1,uav.GetAddressOf(),nullptr);
        Check(reader.Classify(c,req)==R::SideEffects,"shadow pixel UAV accepted");
        ID3D11UnorderedAccessView* nullUAV=nullptr;c->OMSetRenderTargetsAndUnorderedAccessViews(1,rt.GetAddressOf(),ds.Get(),1,1,&nullUAV,nullptr);
        D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE,0};ComPtr<ID3D11Predicate>pred;HR(d->CreatePredicate(&q,&pred));c->Begin(pred.Get());c->End(pred.Get());c->SetPredication(pred.Get(),FALSE);
        Check(reader.Classify(c,req)==R::Predicate,"predicated shadow evidence accepted");
        trial.materialClears.Observe(c,seq,rt.Get(),clear);c->SetPredication(nullptr,FALSE);
        Check(!trial.TryShadow(c,seq,identity,true,draw),"predicated clear accepted");trial.materialClears.Observe(c,seq,rt.Get(),clear);
        Check(callbacks==eye*4,"rejected route executed a callback");
        for(unsigned kind=0;kind<4;++kind){
            auto exact=draw;
            if(kind==1){exact.kind=K::Indexed;exact.original=reinterpret_cast<uintptr_t>(DI);}
            if(kind==2){exact.kind=K::Vertices;exact.original=reinterpret_cast<uintptr_t>(D);exact.start=0;}
            if(kind==3){exact.kind=K::Instanced;exact.original=reinterpret_cast<uintptr_t>(Inst);exact.start=0;}
            c->RSSetState(nullptr);c->ClearRenderTargetView(rt.Get(),clear);
            // Native reference of this exact original draw (without test callbacks).
            if(kind==0)c->DrawIndexedInstanced(3,2,1,0,0);else if(kind==1)c->DrawIndexed(3,1,0);else if(kind==2)c->Draw(3,0);else c->DrawInstanced(3,2,0,0);
            const auto expected=Read(d,c,shadow.Get(),4);c->ClearRenderTargetView(rt.Get(),clear);
            const D3D11_RECT sc{LONG(eye*W/2),0,LONG((eye+1)*W/2),H};c->RSSetState(clip.Get());c->RSSetScissorRects(1,&sc);
            Access::Shadow(trial,RejectRoute);const unsigned oldCallbacks=callbacks;
            Check(!trial.TryShadow(c,seq,identity,true,exact)&&callbacks==oldCallbacks,"OC rejection executed callback");Access::Shadow(trial,shadow_test::Route);
            Check(trial.TryShadow(c,seq,identity,true,exact),"certified shadow draw rejected");
            Check(callbacks==oldCallbacks+1,"original shadow callback duplicated");
            const auto result=Read(d,c,shadow.Get(),4);for(size_t i=0;i<result.size();++i)Check(result[i]==expected[i],"shadow differs from original (clear/blend/discard/stereo)");
            ComPtr<ID3D11RasterizerState>after;c->RSGetState(&after);Check(after==clip,"shadow lost AFW raster state");
            UINT n=1;D3D11_RECT rect{};c->RSGetScissorRects(&n,&rect);Check(n==1&&!memcmp(&sc,&rect,sizeof(sc)),"shadow lost AFW scissors");
            Check(Read(d,c,depth.Get(),4)==depthBefore,"shadow changed scene depth");Check(Read(d,c,other.Get(),4)==otherBefore,"shadow wrote unrelated world target");
        }
        Check(trial.CaptureStatus(eye).find("_candidate_shadow_draws=4")!=std::string::npos,"shadow draw evidence missing");
        Check(learn(seq,srv.Get()),"current reader failed");Check(!trial.TryShadow(c,seq,identity,true,draw),"post-reader shadow write accepted");
        Check(learn(seq-2,srv.Get()),"older reader failed");Check(!trial.TryShadow(c,seq,identity,true,draw),"old learned shadow accepted");
        Check(!learn(seq-1,nullptr),"missing reader t14 accepted");Check(!trial.TryShadow(c,seq,identity,true,draw),"invalid reader left stale identity");
        Check(learn(seq-1,otherSRV.Get()),"resource switch failed");Check(!trial.TryShadow(c,seq,identity,true,draw),"old resource accepted after switch");
        Check(learn(seq-1,srv.Get()),"reader recovery failed");
        trial.timing.phase=afw_probe::DepthTrial::Recovery;Check(!trial.TryShadow(c,seq,identity,true,draw),"shadow enabled outside B/diagnostic phase");
    }
    Check(callbacks==8,"shadow callbacks not bounded");c->ClearState();reader.Reset();
}
