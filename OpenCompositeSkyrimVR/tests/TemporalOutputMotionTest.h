// Test the production resolver, not a duplicate shader.
#include "../OpenOVR/Compositor/TemporalOutputMotion.h"
static std::vector<uint32_t> ReadMotionBits(ID3D11Device* dev,ID3D11DeviceContext* ctx,ID3D11Texture2D* texture) {
    D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);Require(d.Format==DXGI_FORMAT_R16G16_FLOAT,"Motion format");
    d.BindFlags=d.MiscFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> read;Check(dev->CreateTexture2D(&d,nullptr,&read));ctx->CopyResource(read.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE map{};Check(ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&map));
    std::vector<uint32_t> result(size_t(d.Width)*d.Height);
    for(unsigned y=0;y<d.Height;++y)std::memcpy(result.data()+size_t(y)*d.Width,
        static_cast<const uint8_t*>(map.pData)+y*map.RowPitch,d.Width*4);
    ctx->Unmap(read.Get(),0);return result;
}
static void OutputMotionTests(ID3D11Device* dev,ID3D11DeviceContext* ctx) {
    TemporalOutputMotion resolve;
    constexpr unsigned w=19,h=11,pitch=w+1;
    // Extra source column poisons an adjacent eye; declared dimensions exclude it.
    std::vector<float> z(pitch*h,0);std::vector<uint32_t> motion(pitch*h);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<pitch;++x) {
        z[y*pitch+x]=x==w?0.f:float((x*13+y*7)%17+1)/20;
        motion[y*pitch+x]=uint32_t(0x3000+x+y*32)|(uint32_t(0xb000+x+y*32)<<16);
    }
    auto depth=Texture(dev,pitch,h,DXGI_FORMAT_R32_FLOAT,z.data(),pitch*4);
    auto mv=Texture(dev,pitch,h,DXGI_FORMAT_R16G16_FLOAT,motion.data(),pitch*4);
    ComPtr<ID3D11ShaderResourceView> oldView;Check(dev->CreateShaderResourceView(mv.Get(),nullptr,&oldView));
    auto* before=oldView.Get();ctx->CSSetShaderResources(0,1,&before);
    for(int pass=0;pass<7;++pass) {
        const unsigned ow=pass%2?38:33,oh=pass%2?22:19;
        if(pass==2){std::fill(z.begin(),z.end(),1.f);ctx->UpdateSubresource(depth.Get(),0,nullptr,z.data(),pitch*4,0);}
        if(pass==4) {
            std::fill(z.begin(),z.end(),1.f);
            z[0]=.4f;z[(h/2)*pitch+w/2]=.8f;z[(h/2)*pitch+w/2+2]=.3f;
            for(unsigned y=0;y<h;++y)z[y*pitch+w]=0; // Poison adjacent eye.
            ctx->UpdateSubresource(depth.Get(),0,nullptr,z.data(),pitch*4,0);
        }
        if(pass==5) {
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<pitch;++x)z[y*pitch+x]=float((x*13+y*7)%17+1)/20;
            ctx->UpdateSubresource(depth.Get(),0,nullptr,z.data(),pitch*4,0);
        }
        if(pass==6){std::fill(z.begin(),z.end(),1.f);ctx->UpdateSubresource(depth.Get(),0,nullptr,z.data(),pitch*4,0);}
        Require(resolve.Resolve(dev,ctx,mv.Get(),depth.Get(),w,h,ow,oh,pass>=4),"Production output-motion resolve");
        ComPtr<ID3D11ShaderResourceView> restored;ctx->CSGetShaderResources(0,1,&restored);
        Require(restored.Get()==before,"Output motion changed caller SRV state");
        auto got=ReadMotionBits(dev,ctx,resolve.Get());
        auto src=[&](unsigned x,unsigned y){return ((2*y+1)*h/(2*oh))*pitch+(2*x+1)*w/(2*ow);};
        for(unsigned y=0;y<oh;++y)for(unsigned x=0;x<ow;++x) {
            unsigned chosen=src(x,y);float best=1;
            for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx) {
                auto n=src(std::clamp(int(x)+dx,0,int(ow)-1),std::clamp(int(y)+dy,0,int(oh)-1));
                if(z[n]<best){chosen=n;best=z[n];}
            }
            if(pass>=4 && best>=1) {
                for(int dy=-4;dy<=4;++dy)for(int dx=-4;dx<=4;++dx) {
                    auto n=src(std::clamp(int(x)+dx,0,int(ow)-1),std::clamp(int(y)+dy,0,int(oh)-1));
                    if(z[n]<best){chosen=n;best=z[n];}
                }
            }
            Require(got[y*ow+x]==motion[chosen],"Output-motion nearest-depth selection, edge clamp or mapping mismatch");
        }
    }
    Require(!resolve.Resolve(dev,ctx,mv.Get(),depth.Get(),0,h,33,19),"Empty motion input accepted");
    ctx->ClearState();resolve.Reset();resolve.Reset();

    // Real SDK: eye-private history, mode transitions, packed-eye staging, and
    // refusal to apply the experiment to generated/AFW or jittered inputs.
    DlssUpscaler nv;Require(nv.Initialize(dev),"Output-motion SDK initialization");
    constexpr unsigned rw=372,rh=209,ow=640,oh=360;
    std::vector<uint32_t> rgba(rw*rh*2,0xff808080),packed(rw*rh*2);
    std::vector<float> depths(rw*rh*2,.8f);
    for(unsigned y=0;y<rh;++y)for(unsigned x=0;x<rw*2;++x)packed[y*rw*2+x]=x<rw?0x14001400:0x18001800;
    auto color=Texture(dev,rw*2,rh,DXGI_FORMAT_R8G8B8A8_UNORM,rgba.data(),rw*8);
    auto d=Texture(dev,rw*2,rh,DXGI_FORMAT_R32_FLOAT,depths.data(),rw*8);
    auto m=Texture(dev,rw*2,rh,DXGI_FORMAT_R16G16_FLOAT,packed.data(),rw*8);
    DlssUpscaler::DispatchParams p{};p.color=color.Get();p.depth=d.Get();p.motionVectors=m.Get();
    p.renderWidth=rw;p.renderHeight=rh;p.outputWidth=ow;p.outputHeight=oh;p.deltaTimeMs=16;p.mvScaleX=rw;p.mvScaleY=rh;
    D3D11_BOX region{0,0,0,rw,rh,1};p.colorSourceRegion=p.depthSourceRegion=p.mvSourceRegion=&region;
    auto dispatch=[&](int eye,bool reset){region.left=eye*rw;region.right=(eye+1)*rw;
        Require(nv.Dispatch(eye,ctx,p),"Output-motion wrapper dispatch");Require(nv.LastDispatchReset(eye)==reset,"Motion mode reset policy");};
    dispatch(0,true);dispatch(0,false);dispatch(1,true);dispatch(1,false);
    p.resolveMotionAtOutputResolution=true;dispatch(0,true);
    Require(nv.LastFeatureFlags(0)==64&&nv.LastFeatureFlags(1)==66,"Motion flags leaked between eyes");
    Require(nv.GetOutputDX11(1)!=nullptr,"Motion mode invalidated other eye");dispatch(0,false);
    auto left=ReadMotionBits(dev,ctx,nv.LastResolvedMotionDX11());
    Require(std::all_of(left.begin(),left.end(),[](uint32_t v){return v==0x14001400;}),"Left output motion crossed eye seam");
    dispatch(1,true);auto right=ReadMotionBits(dev,ctx,nv.LastResolvedMotionDX11());
    Require(std::all_of(right.begin(),right.end(),[](uint32_t v){return v==0x18001800;}),"Right output motion lost eye origin");
    dispatch(1,false);
    p.outputMotionSkyExtension=true;dispatch(0,true);dispatch(0,false);
    Require(!nv.LastDispatchReset(1),"Sky mode changed the other eye's history");
    dispatch(1,true);dispatch(1,false);
    p.outputMotionSkyExtension=false;dispatch(0,true);dispatch(0,false);
    p.motionVectorsJittered=true;Require(!nv.Dispatch(0,ctx,p),"Jittered output motion accepted");
    Require(nv.LastResolvedMotionDX11()==nullptr,"Failed dispatch exposed stale resolved motion");
    p.motionVectorsJittered=false;dispatch(0,true);dispatch(0,false);
    Require(!nv.DispatchWarp(0,ctx,p),"Output-motion experiment affected generated eye");
    p.captureTemporalAFW=true;Require(!nv.Dispatch(0,ctx,p),"Output-motion experiment affected AFW");p.captureTemporalAFW=false;
    p.resolveMotionAtOutputResolution=false;dispatch(0,true);dispatch(0,false);
    p.outputMotionSkyExtension=true;Require(!nv.Dispatch(0,ctx,p),"Sky extension accepted render-resolution motion");
    p.outputMotionSkyExtension=false;dispatch(0,true);
    Require(nv.LastFeatureFlags(0)==66&&nv.LastResolvedMotionDX11()==nullptr,"Ordinary motion mode not restored");
    nv.Shutdown();
    std::cout<<"Output motion: integer mapping, odd extents, half-pixel ties, sky, resize, eye cropping, CS state, history transitions and failure guards passed\n";
}

static void OutputMotionCost(ID3D11Device* dev,ID3D11DeviceContext* ctx,bool sky=false) {
    constexpr unsigned w=2114,h=2114,ow=3644,oh=3644,n=32;
    std::vector<uint32_t> zero(w*h);std::vector<float> z(w*h,sky?1.f:.8f);
    auto mv=Texture(dev,w,h,DXGI_FORMAT_R16G16_FLOAT,zero.data(),w*4);
    auto depth=Texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,z.data(),w*4);
    TemporalOutputMotion pass;Require(pass.Resolve(dev,ctx,mv.Get(),depth.Get(),w,h,ow,oh,sky),"Cost warmup");
    ComPtr<ID3D11Query> disjoint,start,end;D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
    Check(dev->CreateQuery(&desc,&disjoint));desc.Query=D3D11_QUERY_TIMESTAMP;
    Check(dev->CreateQuery(&desc,&start));Check(dev->CreateQuery(&desc,&end));
    ctx->Begin(disjoint.Get());ctx->End(start.Get());
    for(unsigned i=0;i<n;++i)Require(pass.Resolve(dev,ctx,mv.Get(),depth.Get(),w,h,ow,oh,sky),"Cost dispatch");
    ctx->End(end.Get());ctx->End(disjoint.Get());
    ReadMotionBits(dev,ctx,pass.Get()); // wait after the measured GPU interval
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT timing{};UINT64 a=0,b=0;
    Require(ctx->GetData(disjoint.Get(),&timing,sizeof(timing),0)==S_OK&&!timing.Disjoint,"Cost timing disjoint");
    Require(ctx->GetData(start.Get(),&a,sizeof(a),0)==S_OK&&ctx->GetData(end.Get(),&b,sizeof(b),0)==S_OK,"Cost timestamps");
    std::cout<<"Output-motion resolve (sky extension="<<sky<<") at 2114x2114 -> 3644x3644: "<<double(b-a)*1000/timing.Frequency/n
        <<" ms/eye averaged over "<<n<<" warm dispatches; excludes DLSS and gameplay contention\n";
}
