// Real installed depth shaders, independent stereo cameras, alpha holes and
// three object instances. Compare D24 pixels, not a replacement color shader.
static void DepthPixels(ID3D11Device* device,Includes& native,Includes& patched,afw_probe::FinishedEyeGeometry* collector=nullptr,bool sceneMode=false){
    const bool mrt=collector||sceneMode;
    const UINT height=mrt?48u:32u; // Packed source canvas need not be square.
    Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);
    auto hr=[](HRESULT h){Check(SUCCEEDED(h),"depth pixel D3D operation failed");};
    auto buffer=[&](const void* data,UINT bytes,UINT flags){
        D3D11_BUFFER_DESC d{};d.ByteWidth=bytes;d.BindFlags=flags;
        D3D11_SUBRESOURCE_DATA s{data,0,0};Ptr<ID3D11Buffer> p;hr(device->CreateBuffer(&d,&s,&p));return p;
    };
    auto bind=[&](bool vertex,UINT slot,ID3D11Buffer* b){if(vertex)c->VSSetConstantBuffers(slot,1,&b);else c->PSSetConstantBuffers(slot,1,&b);};
    auto identity=[](float* m){for(int i=0;i<16;++i)m[i]=i%5==0?1.f:0.f;};
    D3D11_TEXTURE2D_DESC td{};td.Width=64;td.Height=height;td.MipLevels=td.ArraySize=1;td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> depth,read;hr(device->CreateTexture2D(&td,nullptr,&depth));
    Ptr<ID3D11Texture2D> color,colorRead;Ptr<ID3D11RenderTargetView> colorView;
    if(mrt){auto d=td;d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;d.BindFlags=D3D11_BIND_RENDER_TARGET;hr(device->CreateTexture2D(&d,nullptr,&color));hr(device->CreateRenderTargetView(color.Get(),nullptr,&colorView));
        d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;hr(device->CreateTexture2D(&d,nullptr,&colorRead));}
    const float background[4]{.125f,.25f,.5f,1};
    auto colorSnapshot=[&](){std::vector<uint32_t> out;if(!mrt)return out;c->CopyResource(colorRead.Get(),color.Get());D3D11_MAPPED_SUBRESOURCE m{};hr(c->Map(colorRead.Get(),0,D3D11_MAP_READ,0,&m));out.resize(64*height*4);
        for(UINT y=0;y<height;++y)std::memcpy(out.data()+64*y*4,static_cast<const char*>(m.pData)+y*m.RowPitch,64*16);c->Unmap(colorRead.Get(),0);return out;};
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;vd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    Ptr<ID3D11DepthStencilView> dsv;hr(device->CreateDepthStencilView(depth.Get(),&vd,&dsv));
    td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;td.BindFlags=0;hr(device->CreateTexture2D(&td,nullptr,&read));
    auto snapshot=[&](){c->CopyResource(read.Get(),depth.Get());D3D11_MAPPED_SUBRESOURCE m{};hr(c->Map(read.Get(),0,D3D11_MAP_READ,0,&m));
        std::vector<uint32_t> out(64*height);for(UINT y=0;y<height;++y)std::memcpy(out.data()+64*y,static_cast<const char*>(m.pData)+y*m.RowPitch,64*4);
        c->Unmap(read.Get(),0);return out;};
    D3D11_DEPTH_STENCIL_DESC sd{};sd.DepthEnable=TRUE;sd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;sd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
    Ptr<ID3D11DepthStencilState> ds;hr(device->CreateDepthStencilState(&sd,&ds));
    c->OMSetRenderTargets(mrt?1:0,mrt?colorView.GetAddressOf():nullptr,dsv.Get());c->OMSetDepthStencilState(ds.Get(),0);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> rs;hr(device->CreateRasterizerState(&rd,&rs));c->RSSetState(rs.Get());
    D3D11_VIEWPORT vp{0,0,64,float(height),0,1};c->RSSetViewports(1,&vp);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    std::array<float,12> vr{.5f,1,-.5f,.5f,1,0,0,1,-1,0,0,1};auto vrb=buffer(vr.data(),sizeof(vr),D3D11_BIND_CONSTANT_BUFFER);bind(true,13,vrb.Get());bind(false,13,vrb.Get());
    std::array<float,348> frame{};for(int e=0;e<2;++e){identity(frame.data()+64+16*e);frame[64+16*e+3]=e?.12f:-.12f;frame[64+16*e+11]=e?.1f:0.f;}
    auto fb=buffer(frame.data(),sizeof(frame),D3D11_BIND_CONSTANT_BUFFER);bind(true,12,fb.Get());
    std::array<float,960> bones{};bones[0]=bones[5]=bones[10]=1;
    auto bb=buffer(bones.data(),sizeof(bones),D3D11_BIND_CONSTANT_BUFFER);bind(true,10,bb.Get());
    std::array<float,1024> zeros{};auto zero=buffer(zeros.data(),sizeof(zeros),D3D11_BIND_CONSTANT_BUFFER);
    bind(true,0,zero.Get());bind(true,1,zero.Get());bind(false,0,zero.Get());bind(false,1,zero.Get());bind(false,5,zero.Get());
    const float texOffset[]={0,0,1,1};auto texCB=buffer(texOffset,sizeof(texOffset),D3D11_BIND_CONSTANT_BUFFER);bind(true,1,texCB.Get());
    std::array<float,16> psGeometry{};psGeometry[8]=.5f;auto pgb=buffer(psGeometry.data(),sizeof(psGeometry),D3D11_BIND_CONSTANT_BUFFER);bind(false,2,pgb.Get());
    const uint32_t texels[]={0xffffffff,0x00ffffff,0x00ffffff,0xffffffff};
    td={};td.Width=td.Height=2;td.ArraySize=td.MipLevels=1;td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA texData{texels,8,0};Ptr<ID3D11Texture2D> tex;Ptr<ID3D11ShaderResourceView> srv;
    hr(device->CreateTexture2D(&td,&texData,&tex));hr(device->CreateShaderResourceView(tex.Get(),nullptr,&srv));auto rawSRV=srv.Get();c->PSSetShaderResources(0,1,&rawSRV);
    D3D11_SAMPLER_DESC ss{};ss.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;ss.AddressU=ss.AddressV=ss.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;ss.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> sampler;hr(device->CreateSamplerState(&ss,&sampler));auto rawSampler=sampler.Get();c->PSSetSamplers(0,1,&rawSampler);
    struct Vertex{float pos[4],uv[2],weights[4],indices[4];};
    const Vertex vertices[]={{{-.6f,-.6f,.4f,1},{0,1},{1,0,0,0},{}},{{0,.6f,.4f,1},{.5f,0},{1,0,0,0},{}},{{.6f,-.6f,.4f,1},{1,1},{1,0,0,0},{}}};
    auto vb=buffer(vertices,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER);
    struct Object{float a[4],b[4],c[4],d[4];};
    const Object objects[]={{{-.6f,0,0,.45f},{1,0,1,0},{},{}},{{0,0,0,.45f},{1,0,1,0},{},{}},{{.6f,0,0,.45f},{1,0,1,0},{},{}}};
    auto ob=buffer(objects,sizeof(objects),D3D11_BIND_VERTEX_BUFFER);
    uint32_t pixels=0;size_t opaquePixels=0;
    for(int fixture=0;fixture<4;++fixture){
        const bool tree=fixture==3,alpha=fixture==1||tree,skin=fixture==2;
        Variant v{tree?"DistantTree.hlsl":"Utility.hlsl",tree?16u:8u,{"RENDER_DEPTH"}};
        if(alpha){v.flags.push_back("ALPHA_TEST");if(!tree)v.flags.push_back("TEXTURE");}if(skin)v.flags.push_back("SKINNED");
        std::array<Ptr<ID3D11VertexShader>,2> vs;std::array<Ptr<ID3D11PixelShader>,2> ps;std::array<Ptr<ID3DBlob>,2> code;
        for(int mode=0;mode<2;++mode){code[mode]=Compile(v,mode?patched:native,true);hr(device->CreateVertexShader(code[mode]->GetBufferPointer(),code[mode]->GetBufferSize(),nullptr,&vs[mode]));
            if(alpha||mrt){auto p=Compile(v,mode?patched:native,false);hr(device->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps[mode]));
                if(mode)afw_engine::TagDepthEye(ps[mode].Get(),p->GetBufferPointer(),p->GetBufferSize());}
            if(mode)afw_engine::TagDepthEye(vs[mode].Get(),code[mode]->GetBufferPointer(),code[mode]->GetBufferSize());}
        std::array<float,96> geometry{};
        if(tree){for(int e=0;e<2;++e){identity(geometry.data()+16*e);geometry[16*e+3]=e?.12f:-.12f;geometry[16*e+11]=e?.1f:0.f;}}
        else{identity(geometry.data()+4);identity(geometry.data()+20);}
        auto gb=buffer(geometry.data(),sizeof(geometry),D3D11_BIND_CONSTANT_BUFFER);bind(true,2,gb.Get());
        std::array<Ptr<ID3D11InputLayout>,2> layouts;
        for(UINT rate=1;rate<=2;++rate){
            std::vector<D3D11_INPUT_ELEMENT_DESC> layout{{"POSITION",0,tree?DXGI_FORMAT_R32G32B32_FLOAT:DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0}};
            if(alpha)layout.push_back({"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0});
            if(skin){layout.push_back({"BLENDWEIGHT",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0});layout.push_back({"BLENDINDICES",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,40,D3D11_INPUT_PER_VERTEX_DATA,0});}
            if(tree)for(UINT i=0;i<4;++i)layout.push_back({"TEXCOORD",4+i,DXGI_FORMAT_R32G32B32A32_FLOAT,1,i*16,D3D11_INPUT_PER_INSTANCE_DATA,rate});
            hr(device->CreateInputLayout(layout.data(),UINT(layout.size()),code[1]->GetBufferPointer(),code[1]->GetBufferSize(),&layouts[rate-1]));
        }
        ID3D11Buffer* vertexBuffers[]={vb.Get(),ob.Get()};UINT strides[]={sizeof(Vertex),sizeof(Object)},offsets[]={0,0};c->IASetVertexBuffers(0,2,vertexBuffers,strides,offsets);
        afw_engine::Constants inactive;inactive.enabled=0;auto off=buffer(&inactive,sizeof(inactive),D3D11_BIND_CONSTANT_BUFFER);
        auto draw=[&](int mode,bool stereo){c->VSSetShader(vs[mode].Get(),nullptr,0);c->PSSetShader(ps[mode].Get(),nullptr,0);c->IASetInputLayout(layouts[stereo?1:0].Get());
            if(mrt)c->ClearRenderTargetView(colorView.Get(),background);
            c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,7);c->DrawInstanced(3,(tree?3:1)*(stereo?2:1),0,0);return snapshot();};
        vr[1]=1;c->UpdateSubresource(vrb.Get(),0,nullptr,vr.data(),0,0);bind(true,7,off.Get());bind(false,7,off.Get());
        const auto reference=draw(0,true);const auto referenceColor=colorSnapshot();Check(draw(1,true)==reference,"inactive installed depth shader changed pixels");
        const auto filled=std::count_if(reference.begin(),reference.end(),[](auto p){return (p&0xffffff)!=0xffffff;});
        Check(filled>20,"empty real depth fixture");
        if(fixture==0)opaquePixels=filled;
        if(fixture==1)Check(size_t(filled)<opaquePixels*3/4,"alpha depth fixture has no holes");
        for(uint32_t eye=0;eye<2;++eye){afw_engine::Constants value;value.eye=eye;auto selected=buffer(&value,sizeof(value),D3D11_BIND_CONSTANT_BUFFER);
            bind(true,7,selected.Get());bind(false,7,selected.Get());vr[1]=0;c->UpdateSubresource(vrb.Get(),0,nullptr,vr.data(),0,0);
            const auto actual=draw(1,false);for(size_t i=0;i<actual.size();++i){Check(actual[i]==(((i%64>=32)==bool(eye))?reference[i]:0x07ffffff),"real depth eye/alpha/instance pixels differ");++pixels;}}
        if(sceneMode)for(UINT eye=0;eye<2;++eye){
            afw_engine::Constants value;value.eye=eye;auto selected=buffer(&value,sizeof(value),D3D11_BIND_CONSTANT_BUFFER);
            vr[1]=1;c->UpdateSubresource(vrb.Get(),0,nullptr,vr.data(),0,0);bind(true,7,off.Get());bind(false,7,off.Get());
            c->VSSetShader(vs[1].Get(),nullptr,0);c->PSSetShader(ps[1].Get(),nullptr,0);
            Ptr<ID3D11VertexShader> boundVS;Ptr<ID3D11PixelShader> boundPS;uint32_t family=0;
            Check(afw_engine::RegisteredDepthEyeTarget(c.Get(),depth.Get())&&afw_engine::DepthEyePair(c.Get(),boundVS,boundPS,family),"rectangular engine prepass rejected");
            bool stereo=true;uint8_t cached=1;uint32_t dirty=0;afw_engine::SceneEye scope;
            Check(scope.Begin(c.Get(),&stereo,&cached,&dirty,selected.Get(),true)&&scope.AfterFlush(true),"engine depth lease");
            Check(!stereo&&(dirty&0x400),"engine mono/layout change missing");cached=0;vr[1]=0;c->UpdateSubresource(vrb.Get(),0,nullptr,vr.data(),0,0);
            Check(scope.FinalizeFlush(true)&&scope.BindingsCurrent(),"engine CB lease overwritten");
            const auto actual=draw(1,false),actualColor=colorSnapshot();scope.Record(!tree,true);
            for(size_t i=0;i<actual.size();++i)Check(actual[i]==(((i%64>=32)==bool(eye))?reference[i]:0x07ffffff),"engine selected depth changed");
            for(size_t i=0;i<actualColor.size();++i){const bool selectedPixel=((i/4)%64>=32)==bool(eye);
                const auto expected=selectedPixel?referenceColor[i]:reinterpret_cast<const uint32_t*>(background)[i%4];
                Check(actualColor[i]==expected,"engine selected original MRT changed");}
            Check(scope.counts.confirmed==1&&!scope.counts.stateFailures&&scope.End()&&stereo&&!scope.Active(),"engine depth receipt/restoration");
            Ptr<ID3D11Buffer> restored;c->VSGetConstantBuffers(7,1,&restored);Check(restored==off,"engine depth VS not restored");
            c->PSGetConstantBuffers(7,1,&restored);Check(restored==off,"engine depth PS not restored");
        }
        if(collector&&!tree){
            afw_finished_geometry::RequestV1 request;request.context=c.Get();request.mainDepth=depth.Get();request.operation=afw_finished_geometry::Operation::BeginSelectedEyeDepth;
            afw_finished_geometry::ResultV1 result;
            auto prepare=[&](UINT eye){request.sequence=100+fixture*2+eye;request.sourceEye=eye;request.operation=afw_finished_geometry::Operation::BeginSelectedEyeDepth;hr(collector->Control(request,result));
                vr[1]=1;c->UpdateSubresource(vrb.Get(),0,nullptr,vr.data(),0,0);c->VSSetShader(vs[1].Get(),nullptr,0);c->PSSetShader(ps[1].Get(),nullptr,0);c->IASetInputLayout(layouts[1].Get());
                bind(true,7,off.Get());bind(false,7,off.Get());c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,7);};
            afw_probe::ObservedDraw original;original.kind=afw_probe::ObservedDraw::Kind::Instanced;original.count=3;original.instances=2;
            original.original=reinterpret_cast<uintptr_t>(+[](ID3D11DeviceContext* context,UINT n,UINT instances,UINT first,UINT eye){context->DrawInstanced(n,instances,first,eye);});
            for(UINT eye=0;eye<2;++eye){prepare(eye);
                c->ClearRenderTargetView(colorView.Get(),background);const auto backgroundColor=colorSnapshot();
                const auto published=request.sequence-(fixture%2?0u:1u);
                collector->ObserveDepth(c.Get(),published,reinterpret_cast<uint64_t>(depth.Get()),false,original);Check(!collector->DepthLease(),"non-player Utility selected");
                collector->ObserveDepth(c.Get(),request.sequence-2u,reinterpret_cast<uint64_t>(depth.Get()),true,original);Check(!collector->DepthLease(),"unrelated frame selected");
                collector->ObserveDepth(c.Get(),published,reinterpret_cast<uint64_t>(depth.Get()),true,original);
                Check(collector->DepthLease()&&collector->IssuedInstances(c.Get(),2)==1,"original player prepass not selected");
                request.operation=afw_finished_geometry::Operation::GetDepth;Check(collector->Control(request,result)==E_FAIL,"unfinished depth lease published");
                Check(collector->IssueSelected(c.Get(),original),"selected original Utility draw not routed");collector->AfterDraw(c.Get());
                Check(!collector->DepthLease()&&collector->IssuedInstances(c.Get(),2)==2,"depth constants leaked into next draw");hr(collector->Control(request,result));
                Check(result.count==1&&result.vertices==3&&!result.draws,"depth receipt differs from issued draw");
                const auto actual=snapshot();for(size_t i=0;i<actual.size();++i)Check(actual[i]==(((i%64>=32)==bool(eye))?reference[i]:0x07ffffff),"collector changed original Utility D24/stencil");
                const auto actualColor=colorSnapshot();for(size_t i=0;i<actualColor.size();++i)Check(actualColor[i]==((((i/4)%64>=32)==bool(eye))?referenceColor[i]:backgroundColor[i]),"collector changed original Utility MRT pixels");
                request.operation=afw_finished_geometry::Operation::Get;hr(collector->Control(request,result));Check(result.count==0&&result.vertices==0,"depth pass retained geometry");
            }
        }
    }
    c->ClearState();std::cout<<"PASS "<<pixels<<" real D24 eye pixels: Utility static/null-PS, alpha-test, skinned and instanced DistantTree; inactive native equivalence\n";
}
