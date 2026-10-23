// Source-only finished-eye warp. Offline gate before removing native partner
// depth/hands from the runtime. No current partner texture is uploaded to GPU.
#define AFW_GATHER_HELPERS_ONLY
#include "AFWStereoGatherReplay.cpp"
#include "../DrvOpenXR/AFWFinishedEyeFrustum.h"
#include "../OpenOVR/Compositor/AFWFinishedEyeWorld.h"

using MeshParams=afw_finished_world::Parameters;
static_assert(sizeof(MeshParams)==160);
struct HistoryVisibilityParams {
    std::array<float,16> targetViewToRealView{};
    float source[4]{},target[4]{};
    uint32_t width=0,height=0;float nearZ=0,farZ=0;
    float flip[2]{};uint32_t enabled=0,padding=0;
};
static_assert(sizeof(HistoryVisibilityParams)==128);
HistoryVisibilityParams HistoryVisibility(const MeshParams& real) {
    HistoryVisibilityParams p;std::array<float,128> values{};
    std::copy(real.transform.begin(),real.transform.end(),values.begin());p.targetViewToRealView=Invert(values);
    std::copy_n(real.source,4,p.source);std::copy_n(real.target,4,p.target);
    p.width=real.sourceWidth;p.height=real.sourceHeight;p.nearZ=real.nearZ;p.farZ=real.farZ;
    std::copy_n(real.flip,2,p.flip);p.enabled=1;return p;
}

Dump MeshImage(unsigned w,unsigned h,DXGI_FORMAT fmt,unsigned bpp) {
    Dump d{{"AFWTEX1",1,36,w,h,uint32_t(fmt),bpp,w*bpp},{}};d.bytes.resize(size_t(w)*h*bpp);return d;
}
struct Surface {
    Texture color,depth;ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11DepthStencilView> dsv;
    Surface(ID3D11Device* d,unsigned w,unsigned h) {
        D3D11_TEXTURE2D_DESC t{};t.Width=w;t.Height=h;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
        t.Format=DXGI_FORMAT_R8G8B8A8_UNORM;t.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        HR(d->CreateTexture2D(&t,nullptr,&color.tex));HR(d->CreateRenderTargetView(color.tex.Get(),nullptr,&rtv));
        HR(d->CreateShaderResourceView(color.tex.Get(),nullptr,&color.srv));
        t.Format=DXGI_FORMAT_R32_TYPELESS;t.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        HR(d->CreateTexture2D(&t,nullptr,&depth.tex));
        D3D11_DEPTH_STENCIL_VIEW_DESC ds{};ds.Format=DXGI_FORMAT_D32_FLOAT;ds.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        HR(d->CreateDepthStencilView(depth.tex.Get(),&ds,&dsv));
        D3D11_SHADER_RESOURCE_VIEW_DESC s{};s.Format=DXGI_FORMAT_R32_FLOAT;s.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;s.Texture2D.MipLevels=1;
        HR(d->CreateShaderResourceView(depth.tex.Get(),&s,&depth.srv));
    }
};
struct SourceEye {Texture depth,color,mask,motion,camera;};
struct FinishedEyeWarp {
    ID3D11Device* dev;ID3D11DeviceContext* ctx;unsigned width,height,maxSourceWidth,maxSourceHeight;
    Kernel mesh,resolve,seeds,gather,cameraMotion;ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> cb,queue,args;ComPtr<ID3D11UnorderedAccessView> queueUAV,argsUAV;
    ComPtr<ID3D11ShaderResourceView> queueSRV;
    ComPtr<ID3D11RasterizerState> raster;ComPtr<ID3D11DepthStencilState> depthState;
    Surface current,history;Texture output,outputDepth,seedTexture,computedCurrent,computedHistory,computedCurrentDepth,computedHistoryDepth;
    ComPtr<ID3D11Buffer> inverseCB,cameraCB,visibilityCB;
    fs::path diagnosticOutput;Texture auditTexture;
    FinishedEyeWarp(ID3D11Device* d,ID3D11DeviceContext* c,unsigned w,unsigned h,const std::string& code,unsigned maxW=0,unsigned maxH=0):
        dev(d),ctx(c),width(w),height(h),maxSourceWidth(maxW?maxW:w),maxSourceHeight(maxH?maxH:h),mesh(Build(d,code,"BuildMesh")),resolve(Build(d,code,"Resolve")),
        seeds(Build(d,code,"ScatterSeeds")),gather(Build(d,code,"GatherSeeds")),cameraMotion(Build(d,code,"BuildSourceCameraMotion")),
        current(d,w,h),history(d,w,h),output(Make(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM)),outputDepth(Make(d,w,h,DXGI_FORMAT_R32_FLOAT)),
        seedTexture(Make(d,w,h,DXGI_FORMAT_R32_UINT)),computedCurrent(Make(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM)),computedHistory(Make(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM)),
        computedCurrentDepth(Make(d,w,h,DXGI_FORMAT_R32_FLOAT)),computedHistoryDepth(Make(d,w,h,DXGI_FORMAT_R32_FLOAT)) {
        Check(w>1&&h>1&&maxSourceWidth>1&&maxSourceHeight>1&&uint64_t(maxSourceWidth)*maxSourceHeight<0x80000000ull&&
            uint64_t(maxSourceWidth-1)*(maxSourceHeight-1)*6<=UINT_MAX,"unsupported mesh grid");
        auto compile=[&](const char* entry,const char* profile){ComPtr<ID3DBlob> b,e;
            auto hr=D3DCompile(code.data(),code.size(),entry,nullptr,nullptr,entry,profile,
                D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&b,&e);
            if(FAILED(hr)&&e)std::cerr<<static_cast<char*>(e->GetBufferPointer());HR(hr);return b;};
        auto vb=compile("VS","vs_5_0"),pb=compile("PS","ps_5_0");
        HR(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs));
        HR(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps));
        D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(MeshParams);b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;HR(d->CreateBuffer(&b,nullptr,&cb));
        b.ByteWidth=64;HR(d->CreateBuffer(&b,nullptr,&inverseCB));
        b.ByteWidth=80;HR(d->CreateBuffer(&b,nullptr,&cameraCB));
        b.ByteWidth=sizeof(HistoryVisibilityParams);HR(d->CreateBuffer(&b,nullptr,&visibilityCB));
        b.ByteWidth=(maxSourceWidth-1)*(maxSourceHeight-1)*4;b.StructureByteStride=4;b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        b.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;HR(d->CreateBuffer(&b,nullptr,&queue));
        HR(d->CreateShaderResourceView(queue.Get(),nullptr,&queueSRV));HR(d->CreateUnorderedAccessView(queue.Get(),nullptr,&queueUAV));
        b.ByteWidth=16;b.StructureByteStride=0;b.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS|D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        b.BindFlags=D3D11_BIND_UNORDERED_ACCESS;HR(d->CreateBuffer(&b,nullptr,&args));
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.Format=DXGI_FORMAT_R32_TYPELESS;u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements=4;u.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;HR(d->CreateUnorderedAccessView(args.Get(),&u,&argsUAV));
        D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;r.DepthClipEnable=TRUE;
        HR(d->CreateRasterizerState(&r,&raster));D3D11_DEPTH_STENCIL_DESC ds{};ds.DepthEnable=TRUE;
        ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;ds.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;HR(d->CreateDepthStencilState(&ds,&depthState));
    }
    void Unbind() {
        ID3D11ShaderResourceView* nulls[12]{};ID3D11UnorderedAccessView* nu[8]{};
        ctx->VSSetShaderResources(0,12,nulls);ctx->PSSetShaderResources(0,12,nulls);ctx->CSSetShaderResources(0,12,nulls);
        ctx->CSSetUnorderedAccessViews(0,8,nu,nullptr);ctx->OMSetRenderTargets(0,nullptr,nullptr);
    }
    void SourceMotion(const Texture& depth,const std::array<float,20>& transform,Texture& motion) {
        Unbind();D3D11_TEXTURE2D_DESC d{},m{};depth.tex->GetDesc(&d);motion.tex->GetDesc(&m);
        Check(d.Width==m.Width&&d.Height==m.Height,"camera motion grid mismatch");
        Check(depth.srv&&motion.uav,"camera motion requires source SRV and writable output UAV");
        ctx->UpdateSubresource(cameraCB.Get(),0,nullptr,transform.data(),0,0);auto* b=cameraCB.Get();ctx->CSSetConstantBuffers(2,1,&b);
        auto* source=depth.srv.Get();ctx->CSSetShaderResources(0,1,&source);auto* output=motion.uav.Get();ctx->CSSetUnorderedAccessViews(7,1,&output,nullptr);
        ctx->CSSetShader(cameraMotion.cs.Get(),nullptr,0);ctx->Dispatch((d.Width+7)/8,(d.Height+7)/8,1);Unbind();
    }
    void Render(const MeshParams& p,const SourceEye& eye,Surface& to) {
        Unbind();ctx->UpdateSubresource(cb.Get(),0,nullptr,&p,0,0);auto* b=cb.Get();
        ctx->CSSetConstantBuffers(0,1,&b);ctx->VSSetConstantBuffers(0,1,&b);ctx->PSSetConstantBuffers(0,1,&b);
        const UINT init[]{0,1,0,0};ctx->UpdateSubresource(args.Get(),0,nullptr,init,0,0);
        ID3D11ShaderResourceView* source[]{eye.depth.srv.Get(),eye.color.srv.Get(),eye.mask.srv.Get(),eye.motion.srv.Get(),eye.camera.srv.Get()};
        ctx->CSSetShaderResources(0,5,source);ID3D11UnorderedAccessView* dest[]{queueUAV.Get(),argsUAV.Get()};
        ctx->CSSetUnorderedAccessViews(0,2,dest,nullptr);ctx->CSSetShader(mesh.cs.Get(),nullptr,0);ctx->Dispatch((p.sourceWidth-1+7)/8,(p.sourceHeight-1+7)/8,1);
        ID3D11UnorderedAccessView* nu[2]{};ctx->CSSetUnorderedAccessViews(0,2,nu,nullptr);
        const FLOAT zero[4]{};ctx->ClearRenderTargetView(to.rtv.Get(),zero);ctx->ClearDepthStencilView(to.dsv.Get(),D3D11_CLEAR_DEPTH,1,0);
        auto* rt=to.rtv.Get();ctx->OMSetRenderTargets(1,&rt,to.dsv.Get());ctx->OMSetDepthStencilState(depthState.Get(),0);
        ctx->OMSetBlendState(nullptr,nullptr,~0u);ctx->RSSetState(raster.Get());D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};ctx->RSSetViewports(1,&vp);
        ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);
        ctx->VSSetShaderResources(0,5,source);ctx->PSSetShaderResources(0,5,source);auto* q=queueSRV.Get();ctx->VSSetShaderResources(5,1,&q);
        ctx->DrawInstancedIndirect(args.Get(),0);Unbind();
    }
    // The only images accepted are the finished current REAL eye and an older
    // finished eye. Native current partner depth, hands and color cannot bind.
    void Compute(MeshParams p,const SourceEye& eye,Texture& color,Texture& depth,
        const MeshParams* realParams=nullptr,const Texture* realDepth=nullptr) {
        Unbind();p.gridPadding[0]=!diagnosticOutput.empty();
        if(p.gridPadding[0]&&!auditTexture.tex)auditTexture=Make(dev,width,height,DXGI_FORMAT_R32_UINT);
        ctx->UpdateSubresource(cb.Get(),0,nullptr,&p,0,0);std::array<float,128> values{};
        Check((realParams!=nullptr)==(realDepth!=nullptr),"incomplete current-real visibility input");
        Check(!realParams||p.historical,"visibility input is for historical projection only");
        const auto visibility=realParams?HistoryVisibility(*realParams):HistoryVisibilityParams{};
        ctx->UpdateSubresource(visibilityCB.Get(),0,nullptr,&visibility,0,0);auto* v=visibilityCB.Get();ctx->CSSetConstantBuffers(3,1,&v);
        // Bind a valid source resource even when disabled; no unbound reads or
        // stale previous-case inputs can be hidden by shader branch behaviour.
        auto* real=realDepth?realDepth->srv.Get():eye.depth.srv.Get();ctx->CSSetShaderResources(11,1,&real);
        std::copy(p.transform.begin(),p.transform.end(),values.begin());auto inverse=Invert(values);
        ctx->UpdateSubresource(inverseCB.Get(),0,nullptr,inverse.data(),0,0);ID3D11Buffer* buffers[]{cb.Get(),inverseCB.Get()};ctx->CSSetConstantBuffers(0,2,buffers);
        const UINT empty[]{~0u,~0u,~0u,~0u};ctx->ClearUnorderedAccessViewUint(seedTexture.uav.Get(),empty);
        ID3D11ShaderResourceView* inputs[]{eye.depth.srv.Get(),eye.color.srv.Get(),eye.mask.srv.Get(),eye.motion.srv.Get(),eye.camera.srv.Get()};
        ctx->CSSetShaderResources(0,5,inputs);auto* seed=seedTexture.uav.Get();ctx->CSSetUnorderedAccessViews(4,1,&seed,nullptr);
        if(p.historical){auto* existing=computedCurrent.srv.Get();ctx->CSSetShaderResources(6,1,&existing);}
        ctx->CSSetShader(seeds.cs.Get(),nullptr,0);ctx->Dispatch((p.sourceWidth+7)/8,(p.sourceHeight+7)/8,1);
        ID3D11UnorderedAccessView* nu=nullptr;ctx->CSSetUnorderedAccessViews(4,1,&nu,nullptr);auto* s=seedTexture.srv.Get();ctx->CSSetShaderResources(10,1,&s);
        ID3D11UnorderedAccessView* outputs[]{color.uav.Get(),depth.uav.Get()};ctx->CSSetUnorderedAccessViews(5,2,outputs,nullptr);
        if(p.gridPadding[0]){auto* audit=auditTexture.uav.Get();ctx->CSSetUnorderedAccessViews(0,1,&audit,nullptr);}
        ctx->CSSetShader(gather.cs.Get(),nullptr,0);ctx->Dispatch((width+7)/8,(height+7)/8,1);Unbind();
        if(p.gridPadding[0]){fs::create_directories(diagnosticOutput);Save(diagnosticOutput/(p.historical?"history-rejections.afw":"current-rejections.afw"),Readback(dev,ctx,auditTexture,4));}
    }
    void Run(MeshParams now,MeshParams old,const SourceEye& real,const SourceEye& previous,bool adaptive,bool compute=false,bool validateHistory=false) {
        auto validate=[&](MeshParams& p,const SourceEye& eye){
            Check(p.width==width&&p.height==height,"wrong destination grid");
            D3D11_TEXTURE2D_DESC d{};eye.depth.tex->GetDesc(&d);
            if(!p.sourceWidth)p.sourceWidth=d.Width;if(!p.sourceHeight)p.sourceHeight=d.Height;
            Check(p.sourceWidth>1&&p.sourceHeight>1&&p.sourceWidth<=maxSourceWidth&&p.sourceHeight<=maxSourceHeight&&
                uint64_t(p.border)*2+1<std::min(p.sourceWidth,p.sourceHeight),"unsupported source grid or guard");
            for(const auto* texture:{&eye.depth,&eye.color,&eye.mask,&eye.motion,&eye.camera}){
                texture->tex->GetDesc(&d);Check(d.Width==p.sourceWidth&&d.Height==p.sourceHeight,"source images use different grids");}
        };
        validate(now,real);validate(old,previous);
        now.adaptive=old.adaptive=adaptive;now.historical=0;old.historical=1;
        Check(!validateHistory||compute,"history visibility requires compute path");
        if(compute){Compute(now,real,computedCurrent,computedCurrentDepth);
            Compute(old,previous,computedHistory,computedHistoryDepth,validateHistory?&now:nullptr,validateHistory?&real.depth:nullptr);}
        else {Render(now,real,current);Render(old,previous,history);}
        ctx->UpdateSubresource(cb.Get(),0,nullptr,&now,0,0);auto* b=cb.Get();ctx->CSSetConstantBuffers(0,1,&b);
        ID3D11ShaderResourceView* s[]{compute?computedCurrent.srv.Get():current.color.srv.Get(),compute?computedCurrentDepth.srv.Get():current.depth.srv.Get(),
            compute?computedHistory.srv.Get():history.color.srv.Get(),compute?computedHistoryDepth.srv.Get():history.depth.srv.Get()};
        ctx->CSSetShaderResources(6,4,s);ID3D11UnorderedAccessView* u[]{output.uav.Get(),outputDepth.uav.Get()};
        ctx->CSSetUnorderedAccessViews(2,2,u,nullptr);ctx->CSSetShader(resolve.cs.Get(),nullptr,0);ctx->Dispatch((width+7)/8,(height+7)/8,1);Unbind();
    }
};

SourceEye Upload(ID3D11Device* d,const Dump& depth,const Dump& color,const Dump& mask,const Dump& motion,const Dump& camera) {
    SourceEye e;auto make=[&](const Dump& a){return Make(d,a.h.width,a.h.height,DXGI_FORMAT(a.h.format),&a);};
    e.depth=make(depth);e.color=make(color);e.mask=make(mask);e.motion=make(motion);e.camera=make(camera);return e;
}
void SyntheticFinishedEye(ID3D11Device* dev,ID3D11DeviceContext* ctx,const std::string& code) {
    const unsigned w=37,h=35;FinishedEyeWarp warp(dev,ctx,w,h,code);
    MeshParams now;now.width=w;now.height=h;for(int i=0;i<4;++i)now.transform[i*4+i]=1;
    now.sourceInfinity=now.targetInfinity=now.farZ/(now.farZ-now.nearZ);auto old=now;
    for(int test=0;test<9;++test){
        now.transform[3]=test==7?17.f:test==8?8.f*(now.nearZ*now.farZ/(now.farZ-.5f*(now.farZ-now.nearZ)))/w:0;
        auto depth=MeshImage(w,h,DXGI_FORMAT_R32_FLOAT,4),color=MeshImage(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,4);
        auto mask=MeshImage(w,h,DXGI_FORMAT_R8_UINT,1),motion=MeshImage(w,h,DXGI_FORMAT_R32G32_FLOAT,8),camera=motion;
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){size_t p=size_t(y)*w+x;float z=test==1?.4f+.001f*x+.001f*y:.5f;
            if(test==2||test==7)z=1;if(test==3&&x>w/2)z=.9f;if(test==4&&x<6)z=std::numeric_limits<float>::quiet_NaN();
            if(test==5)mask.bytes[p]=char(255);if(test==6){float mv=.1f;memcpy(motion.bytes.data()+p*8,&mv,4);}
            color.bytes[p*4]=char(x*5);color.bytes[p*4+1]=char(y*5);color.bytes[p*4+2]=80;color.bytes[p*4+3]=char(255);
            if(test==8){const bool foreground=x>=10&&x<19&&y>=10&&y<25;z=foreground?.5f:.95f;
                color.bytes[p*4]=char(foreground?240:20);color.bytes[p*4+1]=30;color.bytes[p*4+2]=char(foreground?20:240);
                if(foreground){float mv=.1f;memcpy(motion.bytes.data()+p*8,&mv,4);}}
            memcpy(depth.bytes.data()+p*4,&z,4);}
        auto real=Upload(dev,depth,color,mask,motion,camera);
        warp.Run(now,old,real,real,false);auto fine=Readback(dev,ctx,warp.output,4),fineDepth=Readback(dev,ctx,warp.outputDepth,4);
        warp.Run(now,old,real,real,true);auto adaptive=Readback(dev,ctx,warp.output,4),ad=Readback(dev,ctx,warp.outputDepth,4);
        auto history=Readback(dev,ctx,warp.history.color,4);
        for(unsigned y=1;y<h-1;++y)for(unsigned x=1;x<w-1;++x){size_t p=size_t(y)*w+x;
            if(test==5||test==6)Check(history.bytes[p*4+3]==0,"history resurrected hand or moving surface");
            if(test==4&&x<5)Check(adaptive.bytes[p*4+3]==0,"invalid depth generated coverage");
            Check((fine.bytes[p*4+3]!=0)==(adaptive.bytes[p*4+3]!=0),"adaptive changed coverage");
            if(!fine.bytes[p*4+3])continue;
            for(int c=0;c<3;++c){Check(abs(int(uint8_t(fine.bytes[p*4+c]))-int(uint8_t(adaptive.bytes[p*4+c])))<=1,"adaptive color differs");
                if(test!=8)Check(abs(int(uint8_t(adaptive.bytes[p*4+c]))-int(uint8_t(color.bytes[p*4+c])))<=1,"identity color mismatch");}
            float z,zz;memcpy(&z,fineDepth.bytes.data()+p*4,4);memcpy(&zz,ad.bytes.data()+p*4,4);
            Check(abs(z-zz)<.000002f,"adaptive depth differs");
        }
        if(test==0||test==2||test==5)for(size_t p=0;p<size_t(w)*h;++p)Check(adaptive.bytes[p*4+3]!=0,"identity has holes");
        warp.Run(now,old,real,real,true,true);auto computed=Readback(dev,ctx,warp.output,4),computedHistory=Readback(dev,ctx,warp.computedHistory,4);
        for(size_t p=0;p<size_t(w)*h;++p){
            if(test==5||test==6)Check(computedHistory.bytes[p*4+3]==0,"compute history resurrected moving pixels");
            if(test==0||test==2||test==5)Check(computed.bytes[p*4+3]!=0,"compute identity has holes");
            if(computed.bytes[p*4+3]&&test!=8)for(int c=0;c<3;++c)Check(abs(int(uint8_t(computed.bytes[p*4+c]))-int(uint8_t(color.bytes[p*4+c])))<=1,"compute identity color differs");
            if(test==8){unsigned x=unsigned(p%w),y=unsigned(p/w);
                if(x>=16&&x<=20&&y>=12&&y<23)Check(uint8_t(computed.bytes[p*4])==240,"current moving foreground lost ownership");
                if((x<13||x>23)&&computed.bytes[p*4+3])Check(uint8_t(computed.bytes[p*4])<100,"historical moving foreground reappeared");}
        }
    }
    // Force sky to come from a projectively transformed history image. With
    // nonconstant clip W, z/w and normalization are not guaranteed to round to
    // exactly one; losing the explicit sky tag used to create patterned holes.
    auto sky=MeshImage(w,h,DXGI_FORMAT_R32_FLOAT,4),missing=sky,skyColor=MeshImage(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,4);
    auto noMask=MeshImage(w,h,DXGI_FORMAT_R8_UINT,1),noMotion=MeshImage(w,h,DXGI_FORMAT_R32G32_FLOAT,8);
    for(size_t p=0;p<size_t(w)*h;++p){float z=1,nan=std::numeric_limits<float>::quiet_NaN();memcpy(sky.bytes.data()+p*4,&z,4);memcpy(missing.bytes.data()+p*4,&nan,4);
        skyColor.bytes[p*4]=char(70);skyColor.bytes[p*4+1]=char(120);skyColor.bytes[p*4+2]=char(190);skyColor.bytes[p*4+3]=char(255);}
    auto skyEye=Upload(dev,sky,skyColor,noMask,noMotion,noMotion),missingEye=Upload(dev,missing,skyColor,noMask,noMotion,noMotion);
    now.transform[3]=0;const float c=std::cos(.03f),s=std::sin(.03f),a=old.sourceInfinity;
    old.transform={c,0,0,s,0,1,0,0,-a*s,0,1,a*(c-1),-s,0,0,c};
    warp.Run(now,old,missingEye,skyEye,true,true);auto skyResult=Readback(dev,ctx,warp.output,4),skyDepth=Readback(dev,ctx,warp.outputDepth,4);
    for(unsigned y=4;y<h-4;++y)for(unsigned x=4;x<w-4;++x){size_t p=size_t(y)*w+x;float z;memcpy(&z,skyDepth.bytes.data()+p*4,4);
        Check(skyResult.bytes[p*4+3]!=0&&z==1,"projective historical sky lost identity/coverage");
        for(int ch=0;ch<3;++ch)Check(skyResult.bytes[p*4+ch]==skyColor.bytes[p*4+ch],"historical sky color changed");}
    // The optional geometry layer owns masked player pixels. Neither current
    // nor history world reconstruction may reintroduce their distinctive color.
    auto playerDepth=MeshImage(w,h,DXGI_FORMAT_R32_FLOAT,4),playerColor=skyColor,playerMask=noMask;
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){size_t p=size_t(y)*w+x;float z=.5f;memcpy(playerDepth.bytes.data()+p*4,&z,4);
        if(x>=10&&x<25&&y>=8&&y<28){playerMask.bytes[p]=char(255);playerColor.bytes[p*4]=char(255);playerColor.bytes[p*4+1]=0;}}
    auto playerEye=Upload(dev,playerDepth,playerColor,playerMask,noMotion,noMotion);
    now.transform={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};now.excludeCurrentPlayer=1;old=now;
    warp.Run(now,old,playerEye,playerEye,true,true);auto separated=Readback(dev,ctx,warp.output,4);
    for(size_t p=0;p<size_t(w)*h;++p){
        if(playerMask.bytes[p])Check(separated.bytes[p*4+3]==0,"world replay resurrected separately reconstructed player");
        else Check(separated.bytes[p*4+3]!=0&&separated.bytes[p*4]==skyColor.bytes[p*4],"player separation damaged unmasked world");}
    std::cout<<"SYNTHETIC PASS checks="<<checks<<"\n";
}

#include "AFWFinishedEyeCanvasTests.h"
#include "AFWFinishedEyeVisibilityTests.h"

#ifndef AFW_FINISHED_EYE_HELPERS_ONLY
int main(int argc,char** argv)try {
    Check(argc>=5&&argc<=6,"usage: capture-root|synthetic output shader hardware|warp [benchmark|gather|gather-validated|benchmark-gather|benchmark-source]");
    const std::string option=argc==6?argv[5]:"";const bool benchmarkSource=option=="benchmark-source";
    bool software=std::string(argv[4])=="warp",benchmark=option=="benchmark"||option=="benchmark-gather"||benchmarkSource;
    bool auditGather=option=="gather-audit",validateHistory=option=="gather-validated"||auditGather||benchmarkSource,compute=option=="gather"||option=="benchmark-gather"||validateHistory;
    Check(software||std::string(argv[4])=="hardware","unknown device");Check(argc==5||benchmark||compute,"unknown option");
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;HR(D3D11CreateDevice(nullptr,software?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,
        nullptr,benchmark?0:D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;if(!benchmark)HR(dev.As(&messages));
    const auto code=Read(argv[3])+Read(fs::path(argv[3]).parent_path()/"gather.hlsl");SyntheticFinishedEye(dev.Get(),ctx.Get(),code);
    SyntheticFinishedEyeCanvas(dev.Get(),ctx.Get(),code);
    SyntheticFinishedEyeVisibility(dev.Get(),ctx.Get(),code);
    fs::path root=argv[1],out=argv[2];fs::create_directories(out);
    std::vector<std::string> cases;
    if(root!="synthetic") {
        if(fs::exists(root/"cases.txt")){std::ifstream list(root/"cases.txt");std::string name;
            while(std::getline(list,name)){if(!name.empty()&&name.back()=='\r')name.pop_back();
                Check(!name.empty()&&name.find_first_not_of("sample-eye0123456789-")==std::string::npos,"invalid case name");cases.push_back(name);}
            Check(!cases.empty(),"empty case list");
        } else for(unsigned n=0;n<4;++n)cases.push_back("sample-"+std::to_string(n)+"-eye-"+std::to_string(n%2));
    }
    for(const auto& name:cases){
        auto dir=root/name,dest=out/name;fs::create_directories(dest);
        if(fs::exists(dir/"source-canvas-params.bin")){
            // V96 real expanded producer. Optional unsegmented history is an
            // OFFLINE diagnostic; missing ownership prevents live acceptance.
            // The withheld native target lives in a separate CPU-only folder.
            Check(compute&&(!benchmark||benchmarkSource),"source canvas requires gather quality or source benchmark mode");
            auto bytes=Read(dir/"source-canvas-params.bin");MeshParams p;
            Check(bytes.size()==sizeof(p),"source canvas parameter layout mismatch");memcpy(&p,bytes.data(),sizeof(p));
            Check(p.historical==0&&p.width>1&&p.height>1&&p.sourceWidth>1&&p.sourceHeight>1&&
                p.sourceWidth<=8192&&p.sourceHeight<=16384&&p.border*2+1<std::min(p.sourceWidth,p.sourceHeight),"invalid source canvas parameters");
            auto load=[&](const char* stem,DXGI_FORMAT fmt){auto d=Load(dir/(std::string(stem)+".afw"));
                Check(d.h.width==p.sourceWidth&&d.h.height==p.sourceHeight&&d.h.format==fmt,"source canvas texture mismatch");return d;};
            Check(p.excludeCurrentPlayer<=1,"unsupported current player policy");
            Check(!p.excludeCurrentPlayer||fs::exists(dir/"source-inputs-history-params.bin"),"player separation requires source inputs");
            // A separate geometry layer can own the current player. Ordinary
            // world replay preserves its original neutral-mask behavior.
            auto neutralMask=MeshImage(p.sourceWidth,p.sourceHeight,DXGI_FORMAT_R8_UINT,1);
            auto neutralMotion=MeshImage(p.sourceWidth,p.sourceHeight,DXGI_FORMAT_R16G16_FLOAT,4);
            auto source=Upload(dev.Get(),load("source-depth",DXGI_FORMAT_R32_FLOAT),load("source-color",DXGI_FORMAT_R8G8B8A8_UNORM),
                p.excludeCurrentPlayer?load("source-player-mask",DXGI_FORMAT_R8_UINT):neutralMask,neutralMotion,neutralMotion);
            FinishedEyeWarp warp(dev.Get(),ctx.Get(),p.width,p.height,code,p.sourceWidth,p.sourceHeight);
            if(auditGather)warp.diagnosticOutput=dest;
            const bool separatedWorld=fs::exists(dir/"source-inputs-history-params.bin");
            const bool semanticMask=separatedWorld&&fs::exists(dir/"history-player-mask.afw");
            const bool historyDiagnostic=separatedWorld||fs::exists(dir/"unsegmented-history-params.bin");
            if(historyDiagnostic){
                auto oldBytes=Read(dir/(separatedWorld?"source-inputs-history-params.bin":"unsegmented-history-params.bin"));MeshParams old;
                Check(oldBytes.size()==sizeof(old),"history canvas parameter layout mismatch");memcpy(&old,oldBytes.data(),sizeof(old));
                auto previous=Upload(dev.Get(),load("history-depth",DXGI_FORMAT_R32_FLOAT),load("history-color",DXGI_FORMAT_R8G8B8A8_UNORM),
                    semanticMask?load("history-player-mask",DXGI_FORMAT_R8_UINT):neutralMask,load("history-motion",DXGI_FORMAT_R16G16_FLOAT),neutralMotion);
                previous.camera=Make(dev.Get(),p.sourceWidth,p.sourceHeight,DXGI_FORMAT_R16G16_FLOAT);
                auto cameraBytes=Read(dir/"history-camera-transform.bin");std::array<float,20> camera{};
                Check(cameraBytes.size()==sizeof(camera),"history camera parameter layout mismatch");memcpy(camera.data(),cameraBytes.data(),sizeof(camera));
                auto work=[&](bool withHistory){
                    if(withHistory){warp.SourceMotion(previous.depth,camera,previous.camera);
                        warp.Run(p,old,source,previous,true,true,validateHistory);}
                    else warp.Compute(p,source,warp.output,warp.outputDepth);
                };
                if(benchmarkSource){
                    std::cout<<"COST_ONLY "<<name<<" baseline=current_only optimized=current_plus_history_and_resolve; different_outputs=1 no_improvement_claim=1\n";
                    BandwidthBenchmark(dev.Get(),ctx.Get(),name.c_str(),work,true);
                }
                work(true);
                Save(dest/"current-color.afw",Readback(dev.Get(),ctx.Get(),warp.computedCurrent,4));
                Save(dest/"history-color.afw",Readback(dev.Get(),ctx.Get(),warp.computedHistory,4));
                Save(dest/"source-camera-motion.afw",Readback(dev.Get(),ctx.Get(),previous.camera,4));
            }else warp.Compute(p,source,warp.output,warp.outputDepth);
            auto color=Readback(dev.Get(),ctx.Get(),warp.output,4);
            Save(dest/"finished-color.afw",color);Preview(dest/"finished-color.bmp",color);
            Save(dest/"finished-depth.afw",Readback(dev.Get(),ctx.Get(),warp.outputDepth,4));
            uint64_t known=0;for(size_t i=3;i<color.bytes.size();i+=4)known+=uint8_t(color.bytes[i])!=0;
            std::cout<<"CANVAS "<<name<<" known="<<known<<" unknown="<<uint64_t(p.width)*p.height-known
                <<" history="<<(historyDiagnostic?(semanticMask?"observed-player-lighting":"unsegmented-diagnostic"):"disabled")<<" currentRealVisibility="<<validateHistory
                <<" targetNativeInputs=0 semanticMaskAvailable="<<semanticMask<<" worldUISeparated="<<separatedWorld<<" runtimeEligible=0\n";
            continue;
        }
        auto sc=Constants(dir/"stereo-constants.bin"),wc=Constants(dir/"warp-constants.bin");MeshParams p;
        p.width=unsigned(sc[16]);p.height=unsigned(sc[17]);p.nearZ=sc[18];p.farZ=sc[19];p.border=unsigned(ceil(std::min(p.width,p.height)*.02));
        Check(sc[28]==1&&sc[32]==sc[16]&&sc[33]==sc[17]&&wc[34]==0&&wc[35]==0,"unsupported capture layout");
        std::copy_n(sc.begin(),16,p.transform.begin());std::copy_n(sc.begin()+24,4,p.source);std::copy_n(sc.begin()+20,4,p.target);
        p.flip[0]=sc[34];p.flip[1]=sc[35];auto old=p;std::array<float,128> row{};
        std::array<float,16> currentToPrevious{};
        if(fs::exists(dir/"history-current-to-previous.bin")){auto matrix=Read(dir/"history-current-to-previous.bin");
            Check(matrix.size()==64,"invalid history transform");memcpy(currentToPrevious.data(),matrix.data(),64);
        } else std::copy_n(wc.begin()+52,16,currentToPrevious.begin());
        for(int y=0;y<4;++y)for(int x=0;x<4;++x)row[y*4+x]=currentToPrevious[x*4+y];old.transform=Invert(row);
        auto infinity=[&](const char* label){auto data=Read(dir/label);Check(data.size()>=64,"missing camera matrix");std::array<float,16> vp{};
            memcpy(vp.data(),data.data(),64);float z=0;Check(afw_projection::InfiniteDepth(vp.data(),z),"unsupported camera depth");return z;};
        p.sourceInfinity=infinity("other-camera.bin");p.targetInfinity=old.targetInfinity=infinity("target-camera.bin");old.sourceInfinity=infinity("history-camera.bin");
        auto load=[&](const char* stem,DXGI_FORMAT fmt){auto d=Load(dir/(std::string(stem)+".afw"));
            Check(d.h.width==p.width&&d.h.height==p.height&&d.h.format==fmt,"wrong source format/grid");return d;};
        auto zeroMV=MeshImage(p.width,p.height,DXGI_FORMAT_R32G32_FLOAT,8);
        auto real=Upload(dev.Get(),load("other-depth",DXGI_FORMAT_R32_FLOAT),load("other-color",DXGI_FORMAT_R8G8B8A8_UNORM),
            load("other-mask",DXGI_FORMAT_R8_UINT),zeroMV,zeroMV);
        auto previous=Upload(dev.Get(),load("history-depth",DXGI_FORMAT_R32_FLOAT),load("history-color",DXGI_FORMAT_R8G8B8A8_UNORM),
            load("history-mask",DXGI_FORMAT_R8_UINT),load("history-motion",DXGI_FORMAT_R16G16_FLOAT),
            load(fs::exists(dir/"history-camera-motion-derived.afw")?"history-camera-motion-derived":"history-camera-motion",DXGI_FORMAT_R16G16_FLOAT));
        FinishedEyeWarp warp(dev.Get(),ctx.Get(),p.width,p.height,code);
        std::array<float,20> cameraTransform{};Texture generatedCamera;
        const bool regenerate=fs::exists(dir/"history-camera-transform.bin");
        if(regenerate){auto data=Read(dir/"history-camera-transform.bin");Check(data.size()==sizeof(cameraTransform),"invalid source camera transform");
            memcpy(cameraTransform.data(),data.data(),sizeof(cameraTransform));
            generatedCamera=Make(dev.Get(),p.width,p.height,DXGI_FORMAT_R16G16_FLOAT);previous.camera=generatedCamera;}
        auto work=[&](bool candidate){if(regenerate)warp.SourceMotion(previous.depth,cameraTransform,generatedCamera);
            warp.Run(p,old,real,previous,compute||candidate,compute&&candidate,validateHistory&&candidate);};work(true);
        if(regenerate)Save(dest/"source-camera-motion.afw",Readback(dev.Get(),ctx.Get(),generatedCamera,4));
        auto color=Readback(dev.Get(),ctx.Get(),warp.output,4);Save(dest/"finished-color.afw",color);Preview(dest/"finished-color.bmp",color);
        Save(dest/"finished-depth.afw",Readback(dev.Get(),ctx.Get(),warp.outputDepth,4));
        Save(dest/"current-color.afw",Readback(dev.Get(),ctx.Get(),compute?warp.computedCurrent:warp.current.color,4));
        Save(dest/"history-color.afw",Readback(dev.Get(),ctx.Get(),compute?warp.computedHistory:warp.history.color,4));
        uint64_t missing=0,current=0,history=0;for(size_t i=3;i<color.bytes.size();i+=4){auto a=uint8_t(color.bytes[i]);missing+=a==0;current+=a==255;history+=a>0&&a<255;}
        std::cout<<"MESH "<<name<<" current="<<current<<" history="<<history<<" unknown="<<missing<<" targetNativeInputs=0\n";
        if(benchmark)BandwidthBenchmark(dev.Get(),ctx.Get(),name.c_str(),work,true);
    }
    ctx->ClearState();ctx->Flush();
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T bytes=0;HR(messages->GetMessage(i,nullptr,&bytes));std::vector<char> storage(bytes);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(messages->GetMessage(i,m,&bytes));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS checks="<<checks<<" targetNativeInputs=0 deployed=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
#endif
