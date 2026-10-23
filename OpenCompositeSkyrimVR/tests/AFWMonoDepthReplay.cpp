// Offline mono-depth feasibility and cost, not a production replacement.
#define AFW_GATHER_HELPERS_ONLY
#include "AFWStereoGatherReplay.cpp"

struct DepthParams {
    std::array<float,16> stereo{},history{};
    float source[4]{},target[4]{};
    uint32_t width=0,height=0;
    float nearZ=5,farZ=100000,flip[2]{},currentInfinity=1,historyInfinity=1;
};
static_assert(sizeof(DepthParams)==192);

std::array<float,16> HistoryInverse(const std::array<float,128>& wc) {
    // Captured currentClipToClip is column-major, unlike stereo's row-major CB.
    std::array<float,128> row{};
    for(int y=0;y<4;++y)for(int x=0;x<4;++x)row[y*4+x]=wc[52+x*4+y];
    return Invert(row);
}

Dump Image(unsigned w,unsigned h,DXGI_FORMAT fmt,unsigned bpp) {
    Dump d;memcpy(d.h.magic,"AFWTEX1",8);d.h.version=1;d.h.headerBytes=sizeof(Header);
    d.h.width=w;d.h.height=h;d.h.format=fmt;d.h.bpp=bpp;d.h.rowBytes=w*bpp;d.bytes.resize(size_t(w)*h*bpp);return d;
}

struct Producer {
    ID3D11Device* dev;ID3D11DeviceContext* ctx;
    Kernel other,history;ComPtr<ID3D11Buffer> cb;
    Producer(ID3D11Device* d,ID3D11DeviceContext* c,const std::string& shader):dev(d),ctx(c),other(Build(d,shader,"ProjectOther")),history(Build(d,shader,"ProjectHistory")) {
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(DepthParams);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;HR(dev->CreateBuffer(&bd,nullptr,&cb));
    }
    void Dispatch(const DepthParams& p,const Kernel& kernel,ID3D11ShaderResourceView* depth,ID3D11ShaderResourceView* mask,
                  ID3D11ShaderResourceView* current,ID3D11UnorderedAccessView* output) {
        ctx->UpdateSubresource(cb.Get(),0,nullptr,&p,0,0);auto* b=cb.Get();ctx->CSSetConstantBuffers(0,1,&b);
        ID3D11ShaderResourceView* srvs[]{depth,mask,current};ctx->CSSetShaderResources(0,3,srvs);
        ctx->CSSetUnorderedAccessViews(0,1,&output,nullptr);ctx->CSSetShader(kernel.cs.Get(),nullptr,0);
        ctx->Dispatch((p.width+7)/8,(p.height+15)/16,1);
        ID3D11ShaderResourceView* ns[3]{};ID3D11UnorderedAccessView* nu=nullptr;
        ctx->CSSetShaderResources(0,3,ns);ctx->CSSetUnorderedAccessViews(0,1,&nu,nullptr);
    }
    void Clear(ID3D11UnorderedAccessView* u) {const UINT empty[]{~0u,~0u,~0u,~0u};ctx->ClearUnorderedAccessViewUint(u,empty);}
};

void Synthetic(Producer& p) {
    // Exact identity, hand exclusion, sky, invalid input, and history fills
    // only unknown samples. Odd sizes also exercise dispatch bounds.
    for(auto size:std::array<std::pair<unsigned,unsigned>,3>{{{1,1},{17,19},{65,33}}}) {
        unsigned w=size.first,h=size.second;DepthParams c;c.width=w;c.height=h;
        for(int i=0;i<4;++i)c.stereo[i*4+i]=c.history[i*4+i]=1;
        c.source[0]=c.target[0]=-1;c.source[1]=c.target[1]=1;
        c.source[2]=c.target[2]=1;c.source[3]=c.target[3]=-1;
        c.currentInfinity=c.historyInfinity=c.farZ/(c.farZ-c.nearZ);
        auto d=Image(w,h,DXGI_FORMAT_R32_FLOAT,4),hd=d,m=Image(w,h,DXGI_FORMAT_R8_UINT,1),hm=m;
        for(size_t i=0;i<size_t(w)*h;++i){float z=i%5==0?1.f:.9f;
            if(i%7==0)m.bytes[i]=char(255);if(i%11==0)z=std::numeric_limits<float>::quiet_NaN();
            memcpy(d.bytes.data()+i*4,&z,4);z=.97f;memcpy(hd.bytes.data()+i*4,&z,4);
            if(i%13==0)hm.bytes[i]=char(255);
        }
        auto a=Make(p.dev,w,h,DXGI_FORMAT_R32_FLOAT,&d),b=Make(p.dev,w,h,DXGI_FORMAT_R32_FLOAT,&hd);
        auto ma=Make(p.dev,w,h,DXGI_FORMAT_R8_UINT,&m),mb=Make(p.dev,w,h,DXGI_FORMAT_R8_UINT,&hm);
        auto out=Make(p.dev,w,h,DXGI_FORMAT_R32_UINT),history=Make(p.dev,w,h,DXGI_FORMAT_R32_UINT);
        p.Clear(out.uav.Get());p.Dispatch(c,p.other,a.srv.Get(),ma.srv.Get(),nullptr,out.uav.Get());
        p.Clear(history.uav.Get());p.Dispatch(c,p.history,b.srv.Get(),mb.srv.Get(),out.srv.Get(),history.uav.Get());
        auto result=Readback(p.dev,p.ctx,out,4),extra=Readback(p.dev,p.ctx,history,4);
        for(size_t i=0;i<size_t(w)*h;++i){uint32_t z=0,hz=0;memcpy(&z,result.bytes.data()+i*4,4);memcpy(&hz,extra.bytes.data()+i*4,4);
            bool missing=i%7==0||i%11==0;Check((z==~0u)==missing,"identity/exclusion/invalid coverage");
            if(!missing){float f;memcpy(&f,&z,4);Check(std::abs(f-(i%5==0?1.f:.9f))<2e-7f,"identity depth");}
            Check((hz!=~0u)==(missing&&i%13!=0),"history overwrote current or failed exclusion");
        }
    }
}

int main(int argc,char** argv)try {
    Check(argc==5||argc==6,"usage: capture-root output shader hardware|warp [benchmark]");
    bool benchmark=argc==6&&std::string(argv[5])=="benchmark",software=std::string(argv[4])=="warp";
    Check(argc==5||benchmark,"unknown option");Check(software||std::string(argv[4])=="hardware","unknown device");
    fs::path root=argv[1],out=argv[2];fs::create_directories(out);
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    HR(D3D11CreateDevice(nullptr,software?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,benchmark?0:D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> messages;if(!benchmark)HR(dev.As(&messages));
    ComPtr<IDXGIDevice> dxgi;HR(dev.As(&dxgi));ComPtr<IDXGIAdapter> adapter;HR(dxgi->GetAdapter(&adapter));DXGI_ADAPTER_DESC desc{};HR(adapter->GetDesc(&desc));
    std::wcout<<L"adapter="<<desc.Description<<'\n';Producer producer(dev.Get(),ctx.Get(),Read(argv[3]));Synthetic(producer);
    for(unsigned n=0;n<4;++n) {
        auto name="sample-"+std::to_string(n)+"-eye-"+std::to_string(n%2);auto dir=root/name,dest=out/name;fs::create_directories(dest);
        auto sc=Constants(dir/"stereo-constants.bin"),wc=Constants(dir/"warp-constants.bin");
        DepthParams c;c.width=unsigned(sc[16]);c.height=unsigned(sc[17]);c.nearZ=sc[18];c.farZ=sc[19];
        Check(sc[28]==1&&sc[32]==sc[16]&&sc[33]==sc[17]&&wc[34]==0&&wc[35]==0,"unsupported capture scale/orientation");
        std::copy_n(sc.begin(),16,c.stereo.begin());c.history=HistoryInverse(wc);
        std::copy_n(sc.begin()+24,4,c.source);std::copy_n(sc.begin()+20,4,c.target);c.flip[0]=sc[34];c.flip[1]=sc[35];
        auto camera=Read(dir/"target-camera.bin"),previous=Read(dir/"history-camera.bin");std::array<float,16> a{},b{};
        Check(camera.size()>=64&&previous.size()>=64,"missing camera");memcpy(a.data(),camera.data(),64);memcpy(b.data(),previous.data(),64);
        Check(afw_projection::InfiniteDepth(a.data(),c.currentInfinity)&&afw_projection::InfiniteDepth(b.data(),c.historyInfinity),"unsupported perspective depth");
        auto input=[&](const char* label,DXGI_FORMAT fmt){auto d=Load(dir/(std::string(label)+".afw"));
            Check(d.h.width==c.width&&d.h.height==c.height&&d.h.format==fmt,"wrong capture grid/format");return Make(dev.Get(),c.width,c.height,fmt,&d);};
        auto od=input("other-depth",DXGI_FORMAT_R32_FLOAT),om=input("other-mask",DXGI_FORMAT_R8_UINT);
        auto hd=input("history-depth",DXGI_FORMAT_R32_FLOAT),hm=input("history-mask",DXGI_FORMAT_R8_UINT);
        auto current=Make(dev.Get(),c.width,c.height,DXGI_FORMAT_R32_UINT),history=Make(dev.Get(),c.width,c.height,DXGI_FORMAT_R32_UINT);
        auto work=[&](bool temporal){producer.Clear(current.uav.Get());producer.Dispatch(c,producer.other,od.srv.Get(),om.srv.Get(),nullptr,current.uav.Get());
            if(temporal){producer.Clear(history.uav.Get());producer.Dispatch(c,producer.history,hd.srv.Get(),hm.srv.Get(),current.srv.Get(),history.uav.Get());}};
        work(true);Save(dest/"current-depth.afw",Readback(dev.Get(),ctx.Get(),current,4));Save(dest/"history-gap-depth.afw",Readback(dev.Get(),ctx.Get(),history,4));
        std::ofstream params(dest/"params.bin",std::ios::binary);params.write(reinterpret_cast<const char*>(&c),sizeof(c));
        std::cout<<"DEPTH "<<name<<" pixels="<<uint64_t(c.width)*c.height<<" targetNativeInputs=0\n";
        if(benchmark)BandwidthBenchmark(dev.Get(),ctx.Get(),name.c_str(),work,true);
    }
    ctx->ClearState();ctx->Flush();
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T bytes=0;HR(messages->GetMessage(i,nullptr,&bytes));std::vector<char> storage(bytes);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(messages->GetMessage(i,m,&bytes));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS checks="<<checks<<" targetNativeInputs=0 deployed=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
