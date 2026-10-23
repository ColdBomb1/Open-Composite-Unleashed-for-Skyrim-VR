// V83 offline experiment: immutable source snapshot plus sparse in-place output.
// No runtime hooks/policy installed by this executable.
#define main AFWUnusedBurleyTestMain
#include "../../OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/tests/AFWBurleyEyeTests.cpp"
#undef main
#include <algorithm>
#include <iomanip>

int main(int argc,char** argv)try{
    Check(argc==3||argc==4,"usage: BurleyInPlaceTests artifact hardware|warp [benchmark]");
    const std::filesystem::path root=argv[1];const bool benchmark=argc==4;
    Check(std::string(argv[2])=="hardware"||std::string(argv[2])=="warp","invalid device");
    Includes includes;includes.overlay=includes.installed=root/"shaders";
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[2])=="hardware"?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        benchmark?0:D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    Ptr<ID3D11InfoQueue> messages;if(!benchmark)HR(d.As(&messages));
    Ptr<IDXGIDevice> dxgi;HR(d.As(&dxgi));Ptr<IDXGIAdapter> adapter;HR(dxgi->GetAdapter(&adapter));DXGI_ADAPTER_DESC adapterDesc{};HR(adapter->GetDesc(&adapterDesc));
    std::wcout<<L"adapter="<<adapterDesc.Description<<L"\n";
    std::array<Ptr<ID3D11ComputeShader>,4> shader;Ptr<ID3DBlob> nativeCode;
    unsigned si=0;
    for(const char* name:{"native","sparse8","sparse32","commit"}){
        D3D_SHADER_MACRO defines[]={{"VR","1"},{"COMPUTESHADER","1"},{"BURLEY","1"},{nullptr,nullptr}};
        Ptr<ID3DBlob> code,error;
        const auto path=root/(std::string(name)+".hlsl");
        auto hr=D3DCompileFromFile(path.c_str(),defines,&includes,"main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
        if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr);
        HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader[si]));
        std::ofstream out(root/(std::string(name)+".cso"),std::ios::binary);out.write(static_cast<const char*>(code->GetBufferPointer()),code->GetBufferSize());
        if(si==0)nativeCode=code;++si;
    }
    Ptr<ID3D11ShaderReflection> reflection;HR(D3DReflect(nativeCode->GetBufferPointer(),nativeCode->GetBufferSize(),IID_PPV_ARGS(&reflection)));
    Constants shared,sss,frame;shared.Init(d.Get(),reflection.Get(),5);sss.Init(d.Get(),reflection.Get(),1);frame.Init(d.Get(),reflection.Get(),12);
    shared.Set("CameraData",{1,0,0,10});shared.UInt("FrameCount",23);
    for(const char* name:{"SSSHumanMaleIntensity","SSSHumanMaleBrightness","SSSHumanMaleBaseSaturation","SSSHumanMaleSaturation","SSSHumanFemaleIntensity","SSSHumanFemaleBrightness","SSSHumanFemaleBaseSaturation","SSSHumanFemaleSaturation"})shared.Set(name,{1});
    sss.Set("SSSS_FOVY",{90});sss.UInt("BurleySamples",16);sss.Set("MeanFreePathBase",{.56f,.44f,.32f,80});sss.Set("MeanFreePathHuman",{1,.37f,.3f,80});sss.Bind(c.Get(),1);
    for(UINT matrix=0;matrix<20;++matrix)for(UINT axis=0;axis<4;++axis)frame.data.at(matrix*16+axis*5)=1;
    frame.Set("DynamicResolutionParams2",{1,1,1,1});frame.Bind(c.Get(),12);
    afw_deferred::Constants disabled;disabled.enabled=0;Ptr<ID3D11Buffer> b7;D3D11_BUFFER_DESC bd{};bd.ByteWidth=32;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA init{&disabled,0,0};HR(d->CreateBuffer(&bd,&init,&b7));auto cb=b7.Get();c->CSSetConstantBuffers(7,1,&cb);
    uint64_t pixels=0,changed=0;
    for(UINT width:benchmark?std::vector<UINT>{5156}:std::vector<UINT>{34,66,5156}){
        const UINT height=benchmark?2578:19;const size_t count=size_t(width)*height;
        struct Tex{Ptr<ID3D11Texture2D> tex;Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11UnorderedAccessView> uav;};
        auto make=[&](DXGI_FORMAT format,UINT flags){Tex t;D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=format;td.BindFlags=flags;
            HR(d->CreateTexture2D(&td,nullptr,&t.tex));if(flags&D3D11_BIND_SHADER_RESOURCE)HR(d->CreateShaderResourceView(t.tex.Get(),nullptr,&t.srv));if(flags&D3D11_BIND_UNORDERED_ACCESS)HR(d->CreateUnorderedAccessView(t.tex.Get(),nullptr,&t.uav));return t;};
        std::array<Tex,5> input;const DXGI_FORMAT formats[]={DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R16_UNORM,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R10G10B10A2_UNORM,DXGI_FORMAT_R10G10B10A2_UNORM};
        for(UINT i=0;i<5;++i)input[i]=make(formats[i],D3D11_BIND_SHADER_RESOURCE);
        auto temp=make(formats[0],D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS),main=make(formats[0],D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS);
        std::vector<uint32_t> colors(count),data(count);std::vector<uint16_t> depth(count,32768);
        for(size_t i=0;i<count;++i){
            const UINT bias=(i%width>=width/2)?32:0;
            colors[i]=(768+UINT(i*11%192)+bias)|((768+UINT(i*7%192)+bias)<<11)|((384+UINT(i*19%96)+bias/2)<<22);
        }
        c->UpdateSubresource(input[0].tex.Get(),0,nullptr,colors.data(),width*4,0);
        c->UpdateSubresource(input[1].tex.Get(),0,nullptr,depth.data(),width*2,0);
        for(UINT slot:{3u,4u}){
            for(size_t i=0;i<count;++i)data[i]=slot==3?(563u|(563u<<10)|(563u<<20)|(2u<<30)):(511u|(511u<<10)|(818u<<20)|(2u<<30));
            c->UpdateSubresource(input[slot].tex.Get(),0,nullptr,data.data(),width*4,0);
        }
        shared.Set("BufferDim",{float(width),float(height),1.f/width,1.f/height});shared.Bind(c.Get(),5);
        auto unbind=[&]{ID3D11ShaderResourceView* nil[5]{};c->CSSetShaderResources(0,5,nil);ID3D11UnorderedAccessView* u=nullptr;c->CSSetUnorderedAccessViews(0,1,&u,nullptr);};
        auto dispatch=[&](unsigned variant){
            // Native: MAIN -> full filtered temporary -> copy to MAIN.
            // Candidate: snapshot MAIN -> temporary, then write only filtered
            // pixels to MAIN while all neighborhood reads use the snapshot.
            // MAIN already contains every unchanged pixel. No commit pass.
            if(variant!=0)c->CopyResource(temp.tex.Get(),main.tex.Get());
            ID3D11ShaderResourceView* srv[5];for(UINT i=0;i<5;++i)srv[i]=input[i].srv.Get();
            srv[0]=variant==0?main.srv.Get():temp.srv.Get();c->CSSetShaderResources(0,5,srv);
            auto u=variant==0?temp.uav.Get():main.uav.Get();c->CSSetUnorderedAccessViews(0,1,&u,nullptr);
            c->CSSetShader(shader[variant].Get(),nullptr,0);
            const UINT group=variant==2?32:8;c->Dispatch((width+group-1)/group,(height+7)/8,1);unbind();
            if(variant==0)c->CopyResource(main.tex.Get(),temp.tex.Get());
        };
        Ptr<ID3D11Texture2D> staging;D3D11_TEXTURE2D_DESC sd{};main.tex->GetDesc(&sd);sd.BindFlags=0;sd.Usage=D3D11_USAGE_STAGING;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;HR(d->CreateTexture2D(&sd,nullptr,&staging));
        auto read=[&]{c->CopyResource(staging.Get(),main.tex.Get());D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));std::vector<uint32_t> v(count);for(UINT y=0;y<height;++y)memcpy(v.data()+size_t(y)*width,static_cast<const char*>(map.pData)+size_t(y)*map.RowPitch,width*4);c->Unmap(staging.Get(),0);return v;};
        for(unsigned pattern=0;pattern<2;++pattern)for(UINT density:{0u,1u,5u,25u,100u}){
            for(size_t p=0;p<count;++p){const UINT x=UINT(p%width),y=UINT(p/width);
                const bool skin=pattern==0?(x%(width/2))<(width/2)*density/100:((x*19+y*31)%100)<density;
                const UINT amount=(x+y)%3==0?832u:960u,human=(x+y)%3;
                data[p]=skin?(amount|((human==0?0u:human==1?960u:1024u)<<11)):0;}
            c->UpdateSubresource(input[2].tex.Get(),0,nullptr,data.data(),width*4,0);
            auto reset=[&]{c->CopyResource(main.tex.Get(),input[0].tex.Get());const float poison[4]={17,23,29,31};c->ClearUnorderedAccessViewFloat(temp.uav.Get(),poison);};
            reset();dispatch(0);const auto reference=read();
            for(size_t p=0;p<count;++p)changed+=reference[p]!=colors[p];
            for(unsigned variant=1;variant<3;++variant){reset();dispatch(variant);const auto actual=read();Check(actual==reference,"immutable-input in-place output differs from native full output");pixels+=count;}
            if(!benchmark)continue;
            std::array<std::vector<double>,3> times;Ptr<ID3D11Query> disjoint,start,end;D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};HR(d->CreateQuery(&q,&disjoint));q.Query=D3D11_QUERY_TIMESTAMP;HR(d->CreateQuery(&q,&start));HR(d->CreateQuery(&q,&end));
            for(unsigned run=0;run<12;++run)for(unsigned order=0;order<3;++order){const unsigned variant=(run+order)%3;
                reset();for(unsigned warm=0;warm<2;++warm)dispatch(variant);
                // Reset source colors outside the measured interval. Repeated
                // filtering must not change one variant's benchmark input.
                c->CopyResource(main.tex.Get(),input[0].tex.Get());
                c->Begin(disjoint.Get());c->End(start.Get());dispatch(variant);c->End(end.Get());c->End(disjoint.Get());c->Flush();
                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT ds{};HRESULT hr;while((hr=c->GetData(disjoint.Get(),&ds,sizeof(ds),0))==S_FALSE)Sleep(1);HR(hr);
                UINT64 a=0,b=0;HR(c->GetData(start.Get(),&a,sizeof(a),0));HR(c->GetData(end.Get(),&b,sizeof(b),0));Check(!ds.Disjoint&&b>=a&&ds.Frequency>0,"invalid GPU timestamp sample");times[variant].push_back(double(b-a)*1000/ds.Frequency);
            }
            for(auto& t:times)std::sort(t.begin(),t.end());
            std::cout<<std::setprecision(8)<<"pattern="<<pattern<<" density="<<density<<" nativeMs="<<times[0][6]<<" inPlace8Ms="<<times[1][6]<<" inPlace32Ms="<<times[2][6]<<" samplesPerVariant=12 includesRequiredCopy=1\n"<<std::flush;
        }
    }
    Check(changed>100,"negative control: diffusion inactive");
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T n=0;HR(messages->GetMessage(i,nullptr,&n));std::string storage(n,'\0');auto* m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(messages->GetMessage(i,m,&n));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS packedPixels="<<pixels<<" diffusionChanged="<<changed<<" checks="<<checks<<"\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
