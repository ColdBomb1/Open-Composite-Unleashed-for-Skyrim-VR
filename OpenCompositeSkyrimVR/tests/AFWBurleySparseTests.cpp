// Shared D3D fixture helpers and the installed Burley constant layouts.
#define main AFWUnusedBurleyTestMain
#include "../../OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/tests/AFWBurleyEyeTests.cpp"
#undef main
#include <algorithm>
#include <iomanip>

static Ptr<ID3DBlob> CompileSparse(Includes& includes,const std::filesystem::path& path,const char* entry,UINT flags=0){
    D3D_SHADER_MACRO defines[]={{"VR","1"},{"COMPUTESHADER","1"},{"BURLEY","1"},{nullptr,nullptr}};
    Ptr<ID3DBlob> code,error;
    auto hr=D3DCompileFromFile(path.c_str(),defines,&includes,entry,"cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3|flags,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr);return code;
}
int main(int argc,char** argv)try{
    Check(argc>=3,"usage: BurleySparseTests artifact hardware|warp [benchmark]");
    const std::filesystem::path root=argv[1];const bool bench=argc>3;const bool retile=argc>4;
    Includes includes;includes.overlay=root/"shaders";includes.installed=includes.overlay;
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[2])=="hardware"?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        bench?0:D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    Ptr<ID3D11InfoQueue> messages;if(!bench)HR(d.As(&messages));
    Ptr<ID3D11ComputeShader> native,classify,sparse,tiled;Ptr<ID3DBlob> nativeCode;
    for(auto [file,entry,out]:{std::tuple{"native.hlsl","main",std::addressof(native)},std::tuple{"classify.hlsl","AFWClassify",std::addressof(classify)},std::tuple{"sparse.hlsl","AFWSparse",std::addressof(sparse)}}){
        auto code=CompileSparse(includes,root/file,entry);HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,out->GetAddressOf()));
        std::ofstream output(root/(std::string(file)+".cso"),std::ios::binary);output.write(static_cast<const char*>(code->GetBufferPointer()),code->GetBufferSize());
        if(out==std::addressof(native))nativeCode=code;
    }
    if(retile){auto code=CompileSparse(includes,root/"retiled.hlsl","AFWRetiled");HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&tiled));std::ofstream output(root/"retiled.hlsl.cso",std::ios::binary);output.write(static_cast<const char*>(code->GetBufferPointer()),code->GetBufferSize());}
    Ptr<ID3D11ShaderReflection> reflection;HR(D3DReflect(nativeCode->GetBufferPointer(),nativeCode->GetBufferSize(),IID_PPV_ARGS(&reflection)));
    Constants shared,sss,frame;shared.Init(d.Get(),reflection.Get(),5);sss.Init(d.Get(),reflection.Get(),1);frame.Init(d.Get(),reflection.Get(),12);
    shared.Set("CameraData",{1,0,0,10});shared.UInt("FrameCount",23);
    for(const char* name:{"SSSHumanMaleIntensity","SSSHumanMaleBrightness","SSSHumanMaleBaseSaturation","SSSHumanMaleSaturation","SSSHumanFemaleIntensity","SSSHumanFemaleBrightness","SSSHumanFemaleBaseSaturation","SSSHumanFemaleSaturation"})shared.Set(name,{1});
    sss.Set("SSSS_FOVY",{90});sss.UInt("BurleySamples",16);sss.Set("MeanFreePathBase",{.56f,.44f,.32f,80});sss.Set("MeanFreePathHuman",{1,.37f,.3f,80});sss.Bind(c.Get(),1);
    for(UINT matrix=0;matrix<20;++matrix)for(UINT axis=0;axis<4;++axis)frame.data.at(matrix*16+axis*5)=1;
    frame.Set("DynamicResolutionParams2",{1,1,1,1});frame.Bind(c.Get(),12);
    afw_deferred::Constants disabled;disabled.enabled=0;Ptr<ID3D11Buffer> b7;D3D11_BUFFER_DESC bd{};bd.ByteWidth=32;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA init{&disabled,0,0};HR(d->CreateBuffer(&bd,&init,&b7));auto cb=b7.Get();c->CSSetConstantBuffers(7,1,&cb);
    uint64_t exact=0;
    for(UINT width:bench?std::vector<UINT>{5156}:std::vector<UINT>{34,66,5156}){
        const UINT height=bench?2578:19;
        struct Tex{Ptr<ID3D11Texture2D> tex;Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11UnorderedAccessView> uav;};
        auto make=[&](UINT flags){Tex t;D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;td.BindFlags=flags;HR(d->CreateTexture2D(&td,nullptr,&t.tex));if(flags&D3D11_BIND_SHADER_RESOURCE)HR(d->CreateShaderResourceView(t.tex.Get(),nullptr,&t.srv));if(flags&D3D11_BIND_UNORDERED_ACCESS)HR(d->CreateUnorderedAccessView(t.tex.Get(),nullptr,&t.uav));return t;};
        std::array<Tex,5> input;for(auto& t:input)t=make(D3D11_BIND_SHADER_RESOURCE);auto output=make(D3D11_BIND_UNORDERED_ACCESS);
        const UINT tiles=((width+15)/16)*((height+15)/16);Check(tiles<=65535,"indirect X dimension limit");
        Ptr<ID3D11Buffer> list,args;Ptr<ID3D11UnorderedAccessView> listUAV;Ptr<ID3D11ShaderResourceView> listSRV;
        D3D11_BUFFER_DESC lb{};lb.ByteWidth=tiles*8;lb.StructureByteStride=8;lb.BindFlags=D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE;lb.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;HR(d->CreateBuffer(&lb,nullptr,&list));
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};uv.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;uv.Buffer.NumElements=tiles;uv.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_APPEND;HR(d->CreateUnorderedAccessView(list.Get(),&uv,&listUAV));HR(d->CreateShaderResourceView(list.Get(),nullptr,&listSRV));
        D3D11_BUFFER_DESC ab{};ab.ByteWidth=12;ab.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;UINT initialArgs[3]={0,1,1};D3D11_SUBRESOURCE_DATA ai{initialArgs,0,0};HR(d->CreateBuffer(&ab,&ai,&args));
        std::vector<float> values(size_t(width)*height*4);
        for(UINT slot=0;slot<5;++slot){
            for(size_t p=0;p<size_t(width)*height;++p)for(UINT k=0;k<4;++k){
                float v=.06f+float((p*11+k*19)%67)/100.f;
                if(slot==0)v=(p%width>=width/2)?.75f+v*.2f:v*.5f;
                if(slot==1)v=.5f;if(slot==2)v=0;if(slot==3)v=k==3?.8f:.55f;if(slot==4)v=k<2?.5f:.8f;values[p*4+k]=v;
            }
            c->UpdateSubresource(input[slot].tex.Get(),0,nullptr,values.data(),width*16,0);
        }
        shared.Set("BufferDim",{float(width),float(height),1.f/width,1.f/height});shared.Bind(c.Get(),5);
        auto bind=[&]{ID3D11ShaderResourceView* srvs[5];for(UINT i=0;i<5;++i)srvs[i]=input[i].srv.Get();c->CSSetShaderResources(0,5,srvs);auto u=output.uav.Get();c->CSSetUnorderedAccessViews(0,1,&u,nullptr);};
        auto dispatch=[&](bool candidate){
            bind();
            if(!candidate){c->CSSetShader(native.Get(),nullptr,0);c->Dispatch((width+7)/8,(height+7)/8,1);}
            else if(retile){c->CSSetShader(tiled.Get(),nullptr,0);c->Dispatch((width+31)/32,(height+7)/8,1);}
            else{
                auto u=listUAV.Get();UINT zero=0;c->CSSetUnorderedAccessViews(1,1,&u,&zero);c->CSSetShader(classify.Get(),nullptr,0);c->Dispatch((width+15)/16,(height+15)/16,1);
                u=nullptr;c->CSSetUnorderedAccessViews(1,1,&u,nullptr);c->CopyStructureCount(args.Get(),0,listUAV.Get());
                auto srv=listSRV.Get();c->CSSetShaderResources(15,1,&srv);c->CSSetShader(sparse.Get(),nullptr,0);c->DispatchIndirect(args.Get(),0);
                srv=nullptr;c->CSSetShaderResources(15,1,&srv);
            }
        };
        Ptr<ID3D11Texture2D> staging;D3D11_TEXTURE2D_DESC sd{};output.tex->GetDesc(&sd);sd.BindFlags=0;sd.Usage=D3D11_USAGE_STAGING;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;HR(d->CreateTexture2D(&sd,nullptr,&staging));
        auto read=[&]{c->CopyResource(staging.Get(),output.tex.Get());D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));std::vector<float> pixels(values.size());for(UINT y=0;y<height;++y)memcpy(pixels.data()+size_t(y)*width*4,static_cast<const char*>(map.pData)+size_t(y)*map.RowPitch,width*16);c->Unmap(staging.Get(),0);return pixels;};
        for(UINT density:{0u,1u,5u,25u,100u}){
            for(size_t p=0;p<size_t(width)*height;++p){const UINT x=p%width,y=UINT(p/width);const bool skin=(x%(width/2))<((width/2)*density/100);
                values[p*4]=skin?((x+y)%3==0?.3f:1.f):0;values[p*4+1]=float((x+y)%3);values[p*4+2]=values[p*4+3]=0;}
            c->UpdateSubresource(input[2].tex.Get(),0,nullptr,values.data(),width*16,0);
            const float poison[4]={17,23,29,31};c->ClearUnorderedAccessViewFloat(output.uav.Get(),poison);dispatch(false);auto reference=read();
            c->ClearUnorderedAccessViewFloat(output.uav.Get(),poison);dispatch(true);auto actual=read();
            Check(actual==reference,"sparse output differs from native");exact+=actual.size();
            if(!bench)continue;
            std::array<std::vector<double>,2> timings;
            Ptr<ID3D11Query> disjoint,start,end;D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};HR(d->CreateQuery(&q,&disjoint));q.Query=D3D11_QUERY_TIMESTAMP;HR(d->CreateQuery(&q,&start));HR(d->CreateQuery(&q,&end));
            for(unsigned run=0;run<(retile?12u:24u);++run)for(unsigned order=0;order<2;++order){const unsigned variant=(run+order)&1;
                for(unsigned warm=0;warm<2;++warm)dispatch(variant!=0);
                c->Begin(disjoint.Get());c->End(start.Get());const unsigned queued=retile?2:8;for(unsigned j=0;j<queued;++j)dispatch(variant!=0);c->End(end.Get());c->End(disjoint.Get());c->Flush();
                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT data{};while(c->GetData(disjoint.Get(),&data,sizeof(data),0)==S_FALSE)Sleep(1);
                UINT64 a=0,b=0;HR(c->GetData(start.Get(),&a,sizeof(a),0));HR(c->GetData(end.Get(),&b,sizeof(b),0));if(!data.Disjoint)timings[variant].push_back(double(b-a)*1000/data.Frequency/queued);
            }
            for(auto& t:timings)std::sort(t.begin(),t.end());Check(!timings[0].empty()&&!timings[1].empty(),"no timings");
            std::cout<<"density="<<density<<" nativeMs="<<timings[0][timings[0].size()/2]<<" candidateMs="<<timings[1][timings[1].size()/2]<<" retiled="<<retile<<std::endl;
        }
        ID3D11UnorderedAccessView* nil=nullptr;c->CSSetUnorderedAccessViews(0,1,&nil,nullptr);ID3D11ShaderResourceView* empty[5]{};c->CSSetShaderResources(0,5,empty);
    }
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T n=0;messages->GetMessage(i,nullptr,&n);std::string storage(n,'\0');auto* m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(messages->GetMessage(i,m,&n));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS sparse Burley exactComponents="<<exact<<" checks="<<checks<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
