// Exercise the actual installed VS and native instance-data rates. Stream-out
// compares position, wind, fade, world/previous-world and eye outputs, not a
// stand-in transform. Shader compilation below separately validates the PS.
static void VegetationVertices(ID3D11Device* device,Includes& native,Includes& patched){
    Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);
    auto hr=[&](HRESULT h){if(FAILED(h)){
        Ptr<ID3D11InfoQueue> q;if(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&q))))for(UINT64 i=0;i<q->GetNumStoredMessages();++i){
            SIZE_T n=0;q->GetMessage(i,nullptr,&n);std::vector<uint8_t> b(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(b.data());q->GetMessage(i,m,&n);
            if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)std::cerr<<m->pDescription<<"\n";
        }}Check(SUCCEEDED(h),"vegetation vertex D3D operation failed");};
    auto buffer=[&](const void* data,UINT bytes,UINT flags){
        D3D11_BUFFER_DESC d{};d.ByteWidth=bytes;d.BindFlags=flags;
        D3D11_SUBRESOURCE_DATA s{data,0,0};Ptr<ID3D11Buffer> p;hr(device->CreateBuffer(&d,data?&s:nullptr,&p));return p;
    };
    auto bind=[&](UINT slot,ID3D11Buffer* b){c->VSSetConstantBuffers(slot,1,&b);};
    auto identity=[](float* m){for(int i=0;i<16;++i)m[i]=i%5==0?1.f:0.f;};
    std::array<float,4096> zeros{};auto zero=buffer(zeros.data(),sizeof(zeros),D3D11_BIND_CONSTANT_BUFFER);
    for(UINT i=0;i<14;++i)bind(i,zero.Get());
    std::array<float,12> vr{.5f,1,-.5f,.5f,1,0,0,1,-1,0,0,1};
    auto vrb=buffer(vr.data(),sizeof(vr),D3D11_BIND_CONSTANT_BUFFER);bind(13,vrb.Get());
    struct Vertex{float pos[4],uv[2],normal[4],color[4];};
    const Vertex vertices[]={{{-.6f,-.6f,.4f,1},{0,1},{0,0,1,0},{.7f,.8f,.9f,1}},
        {{0,.6f,.4f,1},{.5f,0},{0,0,1,0},{.7f,.8f,.9f,1}},{{.6f,-.6f,.4f,1},{1,1},{0,0,1,0},{.7f,.8f,.9f,1}}};
    auto vb=buffer(vertices,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER);
    struct Object{float a[4],b[4],c[4],d[4];};
    const Object grassObjects[]={{{-.5f,0,0,1},{1,0,0,0},{0,1,0,0},{1,0,0,0}},
        {{0,0,0,.8f},{1,0,0,0},{0,1,0,0},{1,0,0,0}},{{.5f,0,0,.6f},{1,0,0,0},{0,1,0,0},{1,0,0,0}}};
    const Object treeObjects[]={{{-.5f,0,0,.4f},{1,0,1,0},{},{}},{{0,0,0,.5f},{1,0,1,0},{},{}},{{.5f,0,0,.6f},{1,0,1,0},{},{}}};
    const uint32_t indices[]={0,1,2};auto ib=buffer(indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER);
    c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R32_UINT,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    uint64_t comparisons=0;
    for(int fixture=0;fixture<3;++fixture){
        const bool tree=fixture==2;
        Variant v{tree?"DistantTree.hlsl":"RunGrass.hlsl",tree?64u:32u,{}};
        if(fixture==1)v.flags.push_back("GRASS_LIGHTING");
        std::array<Ptr<ID3DBlob>,2> code{Compile(v,native,true),Compile(v,patched,true)};
        std::array<Ptr<ID3D11VertexShader>,2> vs;std::array<Ptr<ID3D11GeometryShader>,2> gs;
        std::array<Ptr<ID3D11InputLayout>,2> layouts;
        Ptr<ID3D11ShaderReflection> reflection;hr(D3DReflect(code[0]->GetBufferPointer(),code[0]->GetBufferSize(),IID_PPV_ARGS(&reflection)));
        D3D11_SHADER_DESC desc{};hr(reflection->GetDesc(&desc));
        std::vector<std::string> names;names.reserve(desc.OutputParameters);
        std::vector<D3D11_SO_DECLARATION_ENTRY> so;UINT stride=0;
        for(UINT i=0;i<desc.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};hr(reflection->GetOutputParameterDesc(i,&p));
            BYTE start=0,count=0;while(start<4&&!(p.Mask&(1<<start)))++start;for(UINT n=start;n<4&&(p.Mask&(1<<n));++n)++count;
            names.push_back(p.SemanticName);so.push_back({0,names.back().c_str(),p.SemanticIndex,0,count,0});stride+=count*4;
        }
        for(int mode=0;mode<2;++mode){hr(device->CreateVertexShader(code[mode]->GetBufferPointer(),code[mode]->GetBufferSize(),nullptr,&vs[mode]));
            hr(device->CreateGeometryShaderWithStreamOutput(code[mode]->GetBufferPointer(),code[mode]->GetBufferSize(),so.data(),UINT(so.size()),&stride,1,D3D11_SO_NO_RASTERIZED_STREAM,nullptr,&gs[mode]));}
        for(UINT rate=1;rate<=2;++rate){
            std::vector<D3D11_INPUT_ELEMENT_DESC> layout{{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
                {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
            if(!tree){layout.push_back({"NORMAL",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0});layout.push_back({"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,40,D3D11_INPUT_PER_VERTEX_DATA,0});}
            for(UINT i=0;i<4;++i)layout.push_back({"TEXCOORD",4+i,DXGI_FORMAT_R32G32B32A32_FLOAT,1,i*16,D3D11_INPUT_PER_INSTANCE_DATA,rate});
            hr(device->CreateInputLayout(layout.data(),UINT(layout.size()),code[1]->GetBufferPointer(),code[1]->GetBufferSize(),&layouts[rate-1]));
        }
        auto ob=buffer(tree?treeObjects:grassObjects,sizeof(grassObjects),D3D11_BIND_VERTEX_BUFFER);
        ID3D11Buffer* vbs[]={vb.Get(),ob.Get()};UINT strides[]={sizeof(Vertex),sizeof(Object)},offsets[]={0,0};c->IASetVertexBuffers(0,2,vbs,strides,offsets);
        std::array<float,160> geometry{};
        for(int group=0;group<(tree?3:4);++group)for(int eye=0;eye<2;++eye){auto m=geometry.data()+group*32+eye*16;identity(m);m[3]=(eye?.12f:-.12f)+group*.01f;m[11]=eye?.1f:0.f;}
        if(!tree){geometry[132]=.7f;geometry[133]=.3f;geometry[134]=.4f;geometry[135]=.7f;geometry[139]=.4f;geometry[143]=100;geometry[147]=100;}
        auto gb=buffer(geometry.data(),sizeof(geometry),D3D11_BIND_CONSTANT_BUFFER);bind(2,gb.Get());
        std::array<float,960> fade{};fade[0]=.375f;fade[1]=.8f;auto fadeBuffer=buffer(fade.data(),sizeof(fade),D3D11_BIND_CONSTANT_BUFFER);bind(8,fadeBuffer.Get());bind(7,zero.Get());
        auto output=buffer(nullptr,stride*18,D3D11_BIND_STREAM_OUTPUT);
        D3D11_BUFFER_DESC bd{};output->GetDesc(&bd);bd.BindFlags=0;bd.Usage=D3D11_USAGE_STAGING;bd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Ptr<ID3D11Buffer> read;hr(device->CreateBuffer(&bd,nullptr,&read));
        auto draw=[&](int mode,bool stereo){
            c->VSSetShader(vs[mode].Get(),nullptr,0);c->GSSetShader(gs[mode].Get(),nullptr,0);c->PSSetShader(nullptr,nullptr,0);
            c->IASetInputLayout(layouts[stereo?1:0].Get());auto raw=output.Get();UINT start=0;c->SOSetTargets(1,&raw,&start);
            c->DrawIndexedInstanced(3,stereo?6:3,0,0,0);raw=nullptr;c->SOSetTargets(1,&raw,&start);c->CopyResource(read.Get(),output.Get());
            D3D11_MAPPED_SUBRESOURCE m{};hr(c->Map(read.Get(),0,D3D11_MAP_READ,0,&m));
            std::vector<uint8_t> result(stride*(stereo?18:9));std::memcpy(result.data(),m.pData,result.size());c->Unmap(read.Get(),0);return result;
        };
        afw_engine::Constants value;value.enabled=0;auto selected=buffer(&value,sizeof(value),D3D11_BIND_CONSTANT_BUFFER);bind(9,selected.Get());
        vr[1]=1;c->UpdateSubresource(vrb.Get(),0,nullptr,vr.data(),0,0);
        auto reference=draw(0,true);Check(draw(1,true)==reference,"inactive real vegetation VS differs from native");
        if(!tree){
            fade[0]=.8f;c->UpdateSubresource(fadeBuffer.Get(),0,nullptr,fade.data(),0,0);
            Check(draw(0,true)!=reference,"real fixture does not exercise grass fade");
            fade[0]=.375f;c->UpdateSubresource(fadeBuffer.Get(),0,nullptr,fade.data(),0,0);
            geometry[135]+=1;c->UpdateSubresource(gb.Get(),0,nullptr,geometry.data(),0,0);
            Check(draw(0,true)!=reference,"real fixture does not exercise grass wind");
            geometry[135]=.7f;c->UpdateSubresource(gb.Get(),0,nullptr,geometry.data(),0,0);
        }
        for(uint32_t eye=0;eye<2;++eye){value.enabled=1;value.eye=eye;c->UpdateSubresource(selected.Get(),0,nullptr,&value,0,0);
            vr[1]=0;c->UpdateSubresource(vrb.Get(),0,nullptr,vr.data(),0,0);auto actual=draw(1,false);
            for(UINT object=0;object<3;++object)for(UINT vertex=0;vertex<3;++vertex){
                const auto a=(object*3+vertex)*stride,b=(object*6+eye*3+vertex)*stride;
                Check(!std::memcmp(actual.data()+a,reference.data()+b,stride),"real vegetation output lost eye, wind, fade or object identity");comparisons+=stride/4;
            }
        }
        Check(std::memcmp(reference.data(),reference.data()+stride*3,stride),"fixture cameras not distinct");
        Check(std::memcmp(reference.data(),reference.data()+stride*6,stride),"fixture objects not distinct");
    }
    c->ClearState();
    // Slot changes must restore b7 fade and b9 bones independently, including
    // external rebinding, retained vegetation arms, compute and scope exit.
    afw_engine::Constants value;auto selected=buffer(&value,sizeof(value),D3D11_BIND_CONSTANT_BUFFER);
    auto bones=buffer(zeros.data(),sizeof(zeros),D3D11_BIND_CONSTANT_BUFFER),fade=buffer(zeros.data(),sizeof(zeros),D3D11_BIND_CONSTANT_BUFFER);
    auto external=buffer(zeros.data(),sizeof(zeros),D3D11_BIND_CONSTANT_BUFFER);
    auto both=[&](UINT slot,ID3D11Buffer* b){c->VSSetConstantBuffers(slot,1,&b);c->PSSetConstantBuffers(slot,1,&b);};
    auto check=[&](UINT slot,ID3D11Buffer* b){Ptr<ID3D11Buffer> vs,ps;c->VSGetConstantBuffers(slot,1,&vs);c->PSGetConstantBuffers(slot,1,&ps);Check(vs.Get()==b&&ps.Get()==b,"scene slot binding restoration failed");};
    both(7,fade.Get());both(9,bones.Get());bool stereo=true;uint8_t cached=1;uint32_t dirty=0;afw_engine::SceneEye scene;
    Check(scene.Begin(c.Get(),&stereo,&cached,&dirty,selected.Get(),true),"scene begin");
    Check(scene.AfterFlush(true),"legacy mono begin");cached=0;check(7,selected.Get());check(9,bones.Get());
    Check(!scene.AfterFlush(true,9),"slot-only switch unnecessarily changed native stereo");check(7,fade.Get());check(9,selected.Get());
    Check(scene.FinalizeFlush()&&scene.BindingsCurrent(),"b9 verification");
    both(9,external.Get());Check(scene.FinalizeFlush(),"external b9 repair");
    Check(!scene.AfterFlush(true,7),"b7 return");check(9,external.Get());check(7,selected.Get());
    Check(scene.AfterFlush(true,9,false)&&stereo&&!scene.Mono()&&scene.Qualified(),"retained vegetation changed stereo or lost receipt");cached=1;check(7,fade.Get());check(9,external.Get());
    Check(scene.AfterFlush(true,9),"b9 resumed");cached=0;scene.BeforeCompute();check(7,fade.Get());check(9,external.Get());cached=1;
    Check(scene.AfterFlush(true,9),"b9 after compute");cached=0;Check(scene.End()&&stereo,"scope restore");check(7,fade.Get());check(9,external.Get());
    c->ClearState();std::cout<<"PASS "<<comparisons<<" real vegetation VS components; both cameras, three objects, fade/wind, b7/b9 lease transitions\n";
}
