#pragma once
#include "../src/AFWDirectStereoSourceEvidence.h"

static nlohmann::json SourceEvidenceFixture(ID3D11Device* d,ID3D11DeviceContext* c,
    const afw_direct::Constants& constants,const std::filesystem::path& folder){
    using JSON=nlohmann::json;
    afw_direct::SourceEvidence disabled;disabled.Begin(c,1,0,0,true,false);
    disabled.BeforeWater(c,constants,89,90);disabled.AfterWater(c,false);disabled.Submit(c,nullptr);
    Check(!disabled.Active()&&!disabled.Busy(),"disabled evidence inert");
    c->ClearState();
    struct Image {Ptr<ID3D11Texture2D> t;Ptr<ID3D11ShaderResourceView> s;Ptr<ID3D11RenderTargetView> r;};
    auto make=[&](DXGI_FORMAT format){Image a;D3D11_TEXTURE2D_DESC desc{};
        desc.Width=166;desc.Height=61;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=format;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        HR(d->CreateTexture2D(&desc,nullptr,&a.t),"evidence texture");
        HR(d->CreateShaderResourceView(a.t.Get(),nullptr,&a.s),"evidence SRV");
        HR(d->CreateRenderTargetView(a.t.Get(),nullptr,&a.r),"evidence RTV");return a;};
    auto current=make(DXGI_FORMAT_R11G11B10_FLOAT),history=make(DXGI_FORMAT_R16G16B16A16_FLOAT);
    auto motion=make(DXGI_FORMAT_R16G16_FLOAT),depth=make(DXGI_FORMAT_R32_FLOAT),mask=make(DXGI_FORMAT_R8G8B8A8_UNORM);
    auto blended=make(DXGI_FORMAT_R11G11B10_FLOAT),output=make(DXGI_FORMAT_R16G16B16A16_FLOAT),final=make(DXGI_FORMAT_R8G8B8A8_UNORM);
    ID3D11ShaderResourceView* inputs[]{current.s.Get(),history.s.Get(),motion.s.Get(),depth.s.Get(),mask.s.Get()};
    ID3D11RenderTargetView* outputs[]{blended.r.Get(),output.r.Get()};
    c->PSSetShaderResources(0,5,inputs);c->OMSetRenderTargets(2,outputs,nullptr);
    afw_direct::SourceEvidence capture;const auto root=folder/("source-"+std::to_string(GetTickCount64()));capture.Enable(root);
    const float color[]{.25f,.5f,.75f,1},zero[]{0,0,0,0},wet[]{0,0,1,1};
    unsigned frame=0,bindingChecks=0;
    auto drain=[&](){c->Flush();const auto deadline=GetTickCount64()+10000;
        while(capture.Busy()){capture.Begin(c,++frame,0,99,false,false);Check(GetTickCount64()<deadline,"evidence completion timeout");SwitchToThread();}
        Check(capture.Report().at("failure")=="","evidence no failure");};
    for(unsigned phase:{0u,1u,5u}){
        // Fixed eight-frame bursts, alternating real eyes. Known missing
        // history in reduced mode proves the reader reports actual raw alpha.
        for(unsigned i=0;i<8;++i){++frame;
            c->ClearRenderTargetView(current.r.Get(),color);c->ClearRenderTargetView(history.r.Get(),phase==1?zero:color);
            c->ClearRenderTargetView(motion.r.Get(),zero);c->ClearRenderTargetView(depth.r.Get(),color);c->ClearRenderTargetView(mask.r.Get(),wet);
            c->ClearRenderTargetView(blended.r.Get(),color);c->ClearRenderTargetView(output.r.Get(),wet);c->ClearRenderTargetView(final.r.Get(),color);
            capture.Begin(c,frame,frame&1,phase,true,phase==1);Check(capture.Active(),"consecutive evidence frame admitted");
            capture.BeforeWater(c,constants,i&1?89:90,i&1?90:89);capture.AfterWater(c,phase==1&&(i&1));
            capture.Submit(c,final.t.Get());
            Ptr<ID3D11ShaderResourceView> sr;c->PSGetShaderResources(1,1,&sr);Check(sr==history.s,"evidence SRV binding unchanged");
            ID3D11RenderTargetView* rt[2]{};c->OMGetRenderTargets(2,rt,nullptr);
            Check(rt[0]==outputs[0]&&rt[1]==outputs[1],"evidence MRT bindings unchanged");for(auto* v:rt)if(v)v->Release();++bindingChecks;
            // Overwrite after submission: saved crops must preserve old bytes.
            c->ClearRenderTargetView(current.r.Get(),zero);c->ClearRenderTargetView(final.r.Get(),zero);
        }
        drain();
        capture.Begin(c,++frame,0,phase,true,phase==1);Check(!capture.Active(),"eight-frame per-window limit");
    }
    const auto report=capture.Report();Check(report.at("completed")==24&&report.at("failure")=="","complete evidence windows");
    unsigned checked=0;
    for(const auto& item:report.at("frames")){
        const auto path=std::filesystem::path(item.at("folder").get<std::string>());
        const auto meta=JSON::parse(Read(path/"capture.json"));Check(meta.at("files").size()==24,"all crops retained");
        for(const auto& p:meta.at("files")){
            const auto bytes=Read(path/p.at("file").get<std::string>());Check(bytes.size()==p.at("bytes").get<size_t>(),"row padding removed");
            afw_compact_shader::Digest digest{};Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},digest),"evidence hash");
            Check(afw_compact_shader::Hex(digest)==p.at("sha256").get<std::string>(),"evidence digest valid");
            const auto name=p.at("name").get<std::string>();
            if(name.starts_with("water-current")){uint32_t value;memcpy(&value,bytes.data(),4);Check((value&2047)==0x340,"packed HDR input copy precedes overwrite");}
            if(name.starts_with("history-input")){uint16_t alpha;memcpy(&alpha,bytes.data()+6,2);Check(alpha==(meta.at("phase")==1?0:0x3c00),"history coverage evidence exact");}
            if(name.starts_with("final"))Check(static_cast<uint8_t>(bytes[0])==64,"final copy precedes overwrite");++checked;
        }
    }
    c->ClearState();afw_direct::SourceEvidence invalid;invalid.Enable(root/"invalid");
    invalid.Begin(c,1,0,0,true,false);invalid.BeforeWater(c,constants,89,90);
    Check(!invalid.Active()&&invalid.Report().at("failure")!="","missing input fails evidence without throwing");
    // Off-center mode retains the full water replay inputs, including actual
    // D24 depth-stencil sources. Exercise the mandatory full-copy-then-crop
    // path while a read-only DSV is bound; preserve the original bindings.
    Ptr<ID3D11Texture2D> nativeDepth;Ptr<ID3D11ShaderResourceView> nativeDepthSRV;
    Ptr<ID3D11DepthStencilView> depthWrite,depthRead;
    D3D11_TEXTURE2D_DESC dd{};dd.Width=166;dd.Height=61;dd.MipLevels=dd.ArraySize=dd.SampleDesc.Count=1;
    dd.Format=DXGI_FORMAT_R24G8_TYPELESS;dd.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
    HR(d->CreateTexture2D(&dd,nullptr,&nativeDepth),"offcenter depth texture");
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MipLevels=1;
    HR(d->CreateShaderResourceView(nativeDepth.Get(),&sd,&nativeDepthSRV),"offcenter depth SRV");
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    HR(d->CreateDepthStencilView(nativeDepth.Get(),&vd,&depthWrite),"offcenter depth DSV");
    vd.Flags=D3D11_DSV_READ_ONLY_DEPTH|D3D11_DSV_READ_ONLY_STENCIL;
    HR(d->CreateDepthStencilView(nativeDepth.Get(),&vd,&depthRead),"offcenter readonly DSV");
    afw_direct::SourceEvidence offcenter;offcenter.Enable(root/"offcenter",true);
    for(UINT eye=0;eye<2;++eye){
        c->ClearState();c->ClearDepthStencilView(depthWrite.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,.625f,63);
        inputs[3]=nativeDepthSRV.Get();c->PSSetShaderResources(0,5,inputs);c->OMSetRenderTargets(2,outputs,depthRead.Get());
        offcenter.Begin(c,eye+1,eye,0,true,false);offcenter.BeforeWater(c,constants,89,90,nativeDepth.Get());
        offcenter.AfterWater(c,false);offcenter.Submit(c,final.t.Get());
        Ptr<ID3D11DepthStencilView> bound;c->OMGetRenderTargets(0,nullptr,&bound);Check(bound==depthRead,"offcenter DSV binding unchanged");
        Ptr<ID3D11ShaderResourceView> boundDepth;c->PSGetShaderResources(3,1,&boundDepth);Check(boundDepth==nativeDepthSRV,"offcenter depth input unchanged");
        c->ClearState();c->ClearDepthStencilView(depthWrite.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,.25f,1);
    }
    c->Flush();const auto offcenterDeadline=GetTickCount64()+10000;
    while(offcenter.Busy()){offcenter.Begin(c,++frame,0,99,false,false);Check(GetTickCount64()<offcenterDeadline,"offcenter drain timeout");SwitchToThread();}
    const auto offcenterReport=offcenter.Report();Check(offcenterReport.at("completed")==2&&offcenterReport.at("failure")=="","offcenter captures completed");
    unsigned depthChecks=0;
    for(const auto& item:offcenterReport.at("frames")){
        auto path=std::filesystem::path(item.at("folder").get<std::string>());const auto meta=JSON::parse(Read(path/"capture.json"));
        Check(meta.at("layout")=="offcenter_water"&&meta.at("files").size()==9&&meta.at("depthCaptured")&&meta.at("surfaceDepthCaptured"),"offcenter complete replay planes");
        for(const auto& p:meta.at("files"))if(p.at("name")=="depth-0"||p.at("name")=="surface-depth-0"){
            const auto raw=Read(path/p.at("file").get<std::string>());
            for(size_t i=0;i<raw.size();i+=4){uint32_t bits;memcpy(&bits,raw.data()+i,4);
                Check(std::abs(float(bits&0xffffff)/16777215.f-.625f)<2e-7f&&(bits>>24)==63,"depth snapshot survives original overwrite");}
            ++depthChecks;
        }
    }
    const auto left=afw_direct::SourceEvidence::Crop(7294,3647,0,0,true),right=afw_direct::SourceEvidence::Crop(7294,3647,1,0,true);
    Check(left.left<=1294&&left.right>=1996&&right.left-3647<=506&&right.right-3647>=1204&&left.top<=1390&&left.bottom>=1585,"offcenter ROIs cover marked water in both eyes");
    std::ofstream(root/"report.json")<<report.dump(2);
    return {{"passed",true},{"frames",24},{"planesChecked",checked},{"bindingChecks",bindingChecks},
        {"rawHistoryCoverageVerified",true},{"snapshotLifetimeVerified",true},{"offcenterDepthChecks",depthChecks},
        {"offcenterReport",offcenterReport},{"report",(root/"report.json").string()}};
}
