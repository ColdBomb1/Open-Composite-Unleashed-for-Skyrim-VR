#include "AFWCompactFeatureFixture.h"
#include "../src/AFWNativeScreenPass.h"
using afw_compact_trial::NativeScreenPass;
using afw_compact_trial::ScreenAtlasCache;
using JSON=nlohmann::json;
int main(int argc,char** argv)try{
    Check(argc==3,"hardware|warp output.json");Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Includes inc;auto vc=Compile(inc,"float4 main(uint id:SV_VertexID):SV_Position{float2 p[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};return float4(p[id],0,1);}",-1,{},"vs_5_0");
    auto pc=Compile(inc,"Texture2D<float4> input:register(t0);float4 main(float4 p:SV_Position):SV_Target{return input.Load(int3(p.xy,0))+float4(.125,.25,0,0);}",-1,{},"ps_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;HR(d->CreateVertexShader(vc->GetBufferPointer(),vc->GetBufferSize(),nullptr,&vs),"VS");HR(d->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&ps),"PS");
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=FALSE;Ptr<ID3D11DepthStencilState> ds;HR(d->CreateDepthStencilState(&dd,&ds),"depth state");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;Ptr<ID3D11RasterizerState> rs;HR(d->CreateRasterizerState(&rd,&rs),"raster");
    JSON cases=JSON::array();
    for(UINT eye=0;eye<2;++eye)for(bool odd:{false,true}){
        const UINT width=odd?49:98,height=16,cw=(width+1)/2;
        auto make=[&](UINT w,float value){std::vector<uint32_t> pixels(w*height);
            for(UINT y=0;y<height;++y)for(UINT x=0;x<w;++x)
                pixels[y*w+x]=0xff000000u|((x%40+10+eye*3))|((y%20+10)<<8)|((value>0?40u:0u)<<16);
            D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
            td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
            D3D11_SUBRESOURCE_DATA data{pixels.data(),w*4};Texture t;HR(d->CreateTexture2D(&td,&data,&t.texture),"texture");
            HR(d->CreateShaderResourceView(t.texture.Get(),nullptr,&t.srv),"source view");return t;};
        auto source=make(width,99),a=make(width,99),b=make(width,99);
        auto smallSource=make(cw,1),smallA=make(cw,-1),smallB=make(cw,-1);
        auto image=[&](Texture& t){NativeScreenPass::OwnedImage v;v.eyes[eye]=t.texture;v.revision=1;v.activeEyes=afw_compact_work::Eyes(1u<<eye);return v;};
        auto sourceImage=image(smallSource),aImage=image(smallA),bImage=image(smallB);
        auto resolve=[&](ID3D11Texture2D* t){return t==source.texture.Get()?sourceImage:t==a.texture.Get()?aImage:t==b.texture.Get()?bImage:NativeScreenPass::OwnedImage{};};
        ScreenAtlasCache cache;NativeScreenPass first(false),second(false),control(false);
        for(auto* p:{&first,&second,&control})Check(p->SetEyes(afw_compact_work::Eyes(1u<<eye)),"eye");
        first.SetAtlasCache(&cache);second.SetAtlasCache(&cache);
        auto bind=[&](Texture& input,Texture& target){
            c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->OMSetDepthStencilState(ds.Get(),0);c->RSSetState(rs.Get());
            c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};c->RSSetViewports(1,&vp);
            Ptr<ID3D11RenderTargetView> rt;HR(d->CreateRenderTargetView(target.texture.Get(),nullptr,&rt),"target");c->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);c->PSSetShaderResources(0,1,input.srv.GetAddressOf());};
        const JSON state={{"ps",{{"sha256","fixture"},{"bindings",JSON::array({{{"type",2},{"slot",0}}})}}}};
        const JSON command={{"kind",3},{"count",3},{"instances",1},{"start",0},{"firstInstance",0}};
        auto run=[&](NativeScreenPass& pass,const char* name){
            Check(pass.Replay(c.Get(),name,state,command,{},0,odd?98:width,odd?height*2:height,resolve,[&](UINT){c->Draw(3,0);return true;}),pass.Report().dump().c_str());
            if(!pass.Export(c.Get(),name,resolve))throw std::runtime_error("export: "+pass.Report().dump());};
        bind(source,a);run(first,odd?"normal_downsample":"water_material");
        Check(!cache.Find(a.texture.Get(),aImage.eyes,2,1u<<eye)[eye],"uncommitted export rejected");
        aImage.revision=2;cache.Commit(a.texture.Get(),2);
        auto borrowed=cache.Find(a.texture.Get(),aImage.eyes,2,1u<<eye);Check(bool(borrowed[eye]),"published export reusable");
        NativeScreenPass wrongEyes(false);wrongEyes.SetEyes(afw_compact_work::Eyes(1u<<eye));wrongEyes.SetAtlasCache(&cache);
        aImage.activeEyes=afw_compact_work::Eyes(3);bind(a,b);
        Check(!wrongEyes.Replay(c.Get(),odd?"ssr_raytrace":"water_material",state,command,{},0,odd?98:width,odd?height*2:height,resolve,
            [&](UINT){c->Draw(3,0);return true;}),"cache cannot bypass eye ownership");
        aImage.activeEyes=afw_compact_work::Eyes(1u<<eye);
        bind(a,b);run(second,odd?"ssr_raytrace":"water_material");
        auto optimized=afw_compact_trial::Scratch(d.Get(),smallB.texture.Get());c->CopyResource(optimized.Get(),smallB.texture.Get());
        bind(a,b);run(control,odd?"ssr_raytrace":"water_material");
        Check(afw_native_mirror::ImageComparison::Compare(c.Get(),optimized.Get(),smallB.texture.Get())["changedBytes"]==0,"reused atlas output exact");
        Check(second.Report()["atlasInputReuses"]==1&&control.Report()["atlasInputReuses"]==0,"only producer cache reused");
        Check(second.Report()["imageCopies"].get<UINT>()+1==control.Report()["imageCopies"].get<UINT>(),"one input copy removed");
        const auto avoided=second.Report()["avoidedInputPackBytes"];
        bind(a,b);run(second,odd?"ssr_raytrace":"water_material");
        Check(second.Report()["atlasInputReuses"]==2,"repeated binding still reuses atlas");
        Check(second.Report()["avoidedInputPackBytes"]==avoided,"repeated source revision is not another avoided copy");
        Check(!cache.Find(a.texture.Get(),aImage.eyes,3,1u<<eye)[eye],"changed revision rejected");
        Check(!cache.Find(a.texture.Get(),bImage.eyes,2,1u<<eye)[eye],"changed allocation rejected");
        Check(!cache.Find(a.texture.Get(),aImage.eyes,2,1u<<(1-eye))[eye],"changed eye rejected");
        cache.Writing(borrowed[eye].Get());Check(!cache.Find(a.texture.Get(),aImage.eyes,2,1u<<eye)[eye],"rewritten atlas rejected");
        cache.Stage(a.texture.Get(),aImage.eyes,borrowed,1u<<eye);cache.Commit(a.texture.Get(),3);cache.Commit(a.texture.Get(),4);
        Check(!cache.Find(a.texture.Get(),aImage.eyes,4,1u<<eye)[eye],"later nonexport write invalidates");
        cache.Reset();Check(!cache.Size(),"reset");cases.push_back({{"eye",eye},{"odd",odd},{"optimized",second.Report()},{"reference",control.Report()}});
    }
    c->ClearState();Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug");UINT warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> b(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"D3D warnings");std::ofstream(argv[2])<<JSON({{"passed",true},{"debugWarnings",warnings},{"cases",cases}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
