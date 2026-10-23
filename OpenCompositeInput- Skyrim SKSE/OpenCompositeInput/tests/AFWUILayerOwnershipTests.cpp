// Included by the hardware/WARP finished-pipeline test. Exercise the actual
// boundary collector, including its full original raster/blend contract.
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWUILayer.h"

static void UILayerOwnership(ID3D11Device* device){
    using afw_ui::Layers;
    constexpr UINT width=40,height=19;
    Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);
    auto pixels=[](unsigned salt){std::vector<uint32_t> a(width*height);
        for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x)a[y*width+x]=0xFF000000u|((salt*31+x*13+y*7)&0xFFFFFFu);
        return a;};
    auto make=[&](UINT binds,const std::vector<uint32_t>& a){Ptr<ID3D11Texture2D> t;
        D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.BindFlags=binds;
        D3D11_SUBRESOURCE_DATA data{a.data(),width*4,0};
        Check(SUCCEEDED(device->CreateTexture2D(&d,&data,&t)),"UI boundary texture");return t;};
    auto read=[&](ID3D11Texture2D* t){Ptr<ID3D11Texture2D> staging;D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Check(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&staging)),"UI boundary staging");c->CopyResource(staging.Get(),t);
        D3D11_MAPPED_SUBRESOURCE m{};Check(SUCCEEDED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)),"UI boundary read");
        std::vector<uint32_t> a(width*height);for(UINT y=0;y<height;++y)memcpy(a.data()+y*width,static_cast<char*>(m.pData)+y*m.RowPitch,width*4);
        c->Unmap(staging.Get(),0);return a;};
    auto worldPixels=pixels(1),uiPixels=pixels(2);
    auto world=make(D3D11_BIND_RENDER_TARGET,worldPixels),ui=make(D3D11_BIND_SHADER_RESOURCE,uiPixels);
    Ptr<ID3D11RenderTargetView> rtv;Ptr<ID3D11ShaderResourceView> srv;
    Check(SUCCEEDED(device->CreateRenderTargetView(world.Get(),nullptr,&rtv))&&
        SUCCEEDED(device->CreateShaderResourceView(ui.Get(),nullptr,&srv)),"UI boundary views");
    Ptr<ID3DBlob> vsCode,psCode,error;
    const char* code="float4 V(float3 p:POSITION):SV_POSITION{return float4(p,1);}float4 P():SV_TARGET{return 1;}";
    Check(SUCCEEDED(D3DCompile(code,strlen(code),nullptr,nullptr,nullptr,"V","vs_5_0",0,0,&vsCode,&error))&&
        SUCCEEDED(D3DCompile(code,strlen(code),nullptr,nullptr,nullptr,"P","ps_5_0",0,0,&psCode,&error)),"UI boundary fixture shaders");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    Check(SUCCEEDED(device->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs))&&
        SUCCEEDED(device->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps)),"UI boundary shader objects");
    Ptr<ID3D11Buffer> vb,ib;D3D11_BUFFER_DESC b{};b.ByteWidth=80;b.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    Check(SUCCEEDED(device->CreateBuffer(&b,nullptr,&vb)),"UI boundary vertices");
    b.ByteWidth=12;b.BindFlags=D3D11_BIND_INDEX_BUFFER;Check(SUCCEEDED(device->CreateBuffer(&b,nullptr,&ib)),"UI boundary indices");
    Ptr<ID3D11RasterizerState> rs;D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Check(SUCCEEDED(device->CreateRasterizerState(&rd,&rs)),"UI boundary raster");
    Ptr<ID3D11BlendState> blend;D3D11_BLEND_DESC bd{};auto& bt=bd.RenderTarget[0];bt.BlendEnable=TRUE;
    bt.SrcBlend=bt.SrcBlendAlpha=D3D11_BLEND_ONE;bt.DestBlend=bt.DestBlendAlpha=D3D11_BLEND_SRC_ALPHA;
    bt.BlendOp=bt.BlendOpAlpha=D3D11_BLEND_OP_ADD;bt.RenderTargetWriteMask=15;
    Check(SUCCEEDED(device->CreateBlendState(&bd,&blend)),"UI boundary blend");
    Ptr<ID3D11SamplerState> sampler;D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    Check(SUCCEEDED(device->CreateSamplerState(&sd,&sampler)),"UI boundary sampler");
    c->ClearState();c->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);c->PSSetShaderResources(0,1,srv.GetAddressOf());
    c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->PSSetSamplers(0,1,sampler.GetAddressOf());
    c->RSSetState(rs.Get());D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};c->RSSetViewports(1,&vp);
    c->OMSetBlendState(blend.Get(),nullptr,UINT32_MAX);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);
    UINT stride=20,offset=0;c->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Layers layers;
    auto complete=[&](UINT sequence){layers.After(c.Get(),sequence);
        for(UINT eye=0;eye<2;++eye){D3D11_BOX box{eye*width/2,0,0,(eye+1)*width/2,height,1};
            Check(layers.Submit(c.Get(),sequence,eye,9,world.Get(),box,false),"UI boundary submit");}};
    auto cachedUI=[&](){Ptr<ID3D11Resource> r;Ptr<ID3D11Texture2D> t;layers.UI()->GetResource(&r);
        Check(SUCCEEDED(r.As(&t)),"cached UI resource");return read(t.Get());};
    Check(layers.Before(c.Get(),10,9),"full UI boundary");complete(10);
    Check(read(layers.World())==worldPixels&&cachedUI()==uiPixels&&layers.copiedBytes==width*height*8,"full boundary differs");
    auto expectedWorld=worldPixels,expectedUI=uiPixels;
    // Four alternating frames prove that no consumer relies on stale partner
    // world or source UI. Those halves contain different previous-frame poison.
    for(UINT sequence=11;sequence<15;++sequence){const UINT source=sequence&1u;
        worldPixels=pixels(sequence);uiPixels=pixels(sequence+30);
        c->UpdateSubresource(world.Get(),0,nullptr,worldPixels.data(),width*4,0);
        c->UpdateSubresource(ui.Get(),0,nullptr,uiPixels.data(),width*4,0);
        Check(layers.Before(c.Get(),sequence,9,false,false,source),"selected UI boundary");complete(sequence);
        Check(layers.CapturedSourceEye()==source&&layers.OwnsSource(sequence,source)&&
            !layers.OwnsSource(sequence,source^1u)&&!layers.OwnsSource(sequence+1,source),"partial capture grants wrong ownership");
        for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){const UINT i=y*width+x;
            if(x/(width/2)==source)expectedWorld[i]=worldPixels[i];else expectedUI[i]=uiPixels[i];}
        Check(read(layers.World())==expectedWorld&&cachedUI()==expectedUI,"selected pixels differ or unused half changed");
        Check(read(world.Get())==worldPixels&&read(ui.Get())==uiPixels,"capture changed original game pixels");
        Check(layers.copiedBytes==width*height*4,"selected capture copied both eyes");
        Check(layers.Ready(sequence),"alternation resets producer qualification");
        Ptr<ID3D11RenderTargetView> bound;Ptr<ID3D11ShaderResourceView> input;
        c->OMGetRenderTargets(1,&bound,nullptr);c->PSGetShaderResources(0,1,&input);
        Check(bound==rtv&&input==srv,"capture changed original bindings");
    }
    Check(layers.Before(c.Get(),15,9),"return to full boundary");complete(15);
    Check(layers.OwnsSource(15,0)&&layers.OwnsSource(15,1)&&read(layers.World())==worldPixels&&cachedUI()==uiPixels,"full capture retains stale partial data");
    Check(!layers.Before(c.Get(),16,9,false,true,0)&&!layers.Current(15),"partial shared snapshot accepted");
    Check(!layers.Before(c.Get(),16,9,false,false,3),"invalid source eye accepted");
    c->ClearState();
    std::cout<<"UI OWNERSHIP PASS sourceWorldExact=1 partnerUIExact=1 unusedHalvesUnchanged=1 sourceInputsUnchanged=1 alternatingQualification=1 fullCaptureReprime=1 sharedPartialRejected=1 originalBindingsUnchanged=1 copyBytesHalved=1\n";
}

static void UILayerCopyBudget(ID3D11Device* device){
    // Isolated GPU-copy cost at V115's recorded allocation. It is not a frame
    // benchmark and cannot predict net AFW savings. ABBA reduces ordering bias.
    constexpr UINT width=7188,height=2683,repeats=32;
    Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);c->ClearState();
    std::array<Ptr<ID3D11Texture2D>,4> planes;
    D3D11_TEXTURE2D_DESC desc{};desc.Width=width;desc.Height=height;
    desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    for(auto& t:planes)Check(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&t)),"copy budget planes");
    Ptr<ID3D11Query> disjoint,begin,end;D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
    Check(SUCCEEDED(device->CreateQuery(&q,&disjoint)),"copy budget disjoint");q.Query=D3D11_QUERY_TIMESTAMP;
    Check(SUCCEEDED(device->CreateQuery(&q,&begin))&&SUCCEEDED(device->CreateQuery(&q,&end)),"copy budget timestamps");
    double totals[2]{};unsigned counts[2]{};
    auto copies=[&](bool selected,unsigned eye){
        if(!selected){c->CopyResource(planes[2].Get(),planes[0].Get());c->CopyResource(planes[3].Get(),planes[1].Get());}
        else for(unsigned i=0;i<2;++i){const unsigned e=i?eye^1u:eye;
            const D3D11_BOX box{e*width/2,0,0,(e+1)*width/2,height,1};
            c->CopySubresourceRegion(planes[2+i].Get(),0,box.left,0,0,planes[i].Get(),0,&box);}};
    auto resolve=[&](ID3D11Query* query,void* data,UINT size){const auto start=GetTickCount64();HRESULT hr;
        while((hr=c->GetData(query,data,size,0))==S_FALSE){Check(GetTickCount64()-start<15000,"copy budget timeout");Sleep(1);}
        Check(hr==S_OK,"copy budget query");};
    for(unsigned phase=0;phase<8;++phase){const bool selected=(phase%4)==1||(phase%4)==2;
        for(unsigned i=0;i<16;++i)copies(selected,i&1u);
        c->Begin(disjoint.Get());c->End(begin.Get());for(unsigned i=0;i<repeats;++i)copies(selected,i&1u);
        c->End(end.Get());c->End(disjoint.Get());D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};uint64_t a=0,b=0;
        resolve(disjoint.Get(),&d,sizeof(d));resolve(begin.Get(),&a,sizeof(a));resolve(end.Get(),&b,sizeof(b));
        Check(!d.Disjoint&&d.Frequency&&b>=a,"copy budget invalid interval");
        const double ms=double(b-a)*1000.0/d.Frequency/repeats;totals[selected]+=ms;++counts[selected];
        std::cout<<"UI COPY BUDGET phase="<<phase<<" selected="<<selected<<" copiesPerSample=2 repeats="<<repeats<<" ms="<<ms<<"\n";
    }
    std::cout<<"UI COPY BUDGET fullMeanMs="<<totals[0]/counts[0]<<" selectedMeanMs="<<totals[1]/counts[1]
        <<" savedBytesPerFrame="<<uint64_t(width)*height*4<<" wholeFramePerformance=0\n";
}
