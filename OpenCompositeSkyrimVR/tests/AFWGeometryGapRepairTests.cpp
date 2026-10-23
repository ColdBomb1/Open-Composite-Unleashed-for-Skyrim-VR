// Executes the actual composition shader on adversarial synthetic surfaces.
#define AFW_GATHER_HELPERS_ONLY
#include "AFWStereoGatherReplay.cpp"

Dump Plane(unsigned w,unsigned h,DXGI_FORMAT f) {
    Dump d{{"AFWTEX1",1,36,w,h,uint32_t(f),4,w*4},{}};
    d.bytes.resize(size_t(w)*h*4);return d;
}
void Z(Dump& d,unsigned x,unsigned y,float z) {memcpy(d.bytes.data()+(size_t(y)*d.h.width+x)*4,&z,4);}
void SetColor(Dump& d,unsigned x,unsigned y,unsigned r,unsigned g,unsigned b,unsigned a) {
    auto* p=d.bytes.data()+(size_t(y)*d.h.width+x)*4;p[0]=char(r);p[1]=char(g);p[2]=char(b);p[3]=char(a);
}
int main(int argc,char** argv)try {
    Check(argc==3,"usage: composite.hlsl hardware|warp");bool software=std::string(argv[2])=="warp";
    Check(software||std::string(argv[2])=="hardware","unknown device");
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,software?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;HR(d.As(&messages));
    D3D_SHADER_MACRO defines[]{{"AFW_REPAIR_GAPS","1"},{nullptr,nullptr}};
    ComPtr<ID3DBlob> blob,error;auto hr=D3DCompileFromFile(fs::path(argv[1]).c_str(),defines,D3D_COMPILE_STANDARD_FILE_INCLUDE,
        "Main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr);
    ComPtr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
    const unsigned w=39,h=35,sw=47,sh=43,ox=3,oy=5;
    const UINT box[]{ox,oy,w,h};D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA init{box,0,0};ComPtr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,&init,&cb));
    auto wc=Plane(w,h,DXGI_FORMAT_R8G8B8A8_UNORM),wd=Plane(w,h,DXGI_FORMAT_R32_FLOAT);
    auto pc=Plane(sw,sh,DXGI_FORMAT_R8G8B8A8_UNORM),pd=Plane(sw,sh,DXGI_FORMAT_R32_FLOAT);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){SetColor(wc,x,y,10,20,30,255);Z(wd,x,y,.9f);}
    for(unsigned y=0;y<sh;++y)for(unsigned x=0;x<sw;++x)Z(pd,x,y,1);
    // A narrow horizontal hand strip. Missing color has geometry, so filling
    // can never grow the hand silhouette into the surrounding background.
    for(unsigned x=0;x<sw;++x)Z(pd,x,oy+17,.4f);
    SetColor(pc,ox+10,oy+17,0,0,0,255); // known black is a valid donor
    SetColor(pc,ox+22,oy+17,180,50,90,64); // an estimate is not a donor
    for(unsigned test=0;test<7;++test) {
        auto depth=pd,color=pc,world=wc,worldDepth=wd;
        if(test==1)Z(depth,ox+11,oy+17,1); // finger gap blocks every horizontal path
        if(test==2)Z(depth,ox+11,oy+17,.7f); // unrelated surface blocks the path
        if(test==3)Z(depth,ox+11,oy+17,std::numeric_limits<float>::quiet_NaN());
        if(test==4)SetColor(color,ox+10,oy+17,0,0,0,64); // only estimates remain
        if(test==5){SetColor(world,30,10,0,0,0,0);Z(worldDepth,30,10,1);} // no world inpainting
        if(test==6){SetColor(world,12,17,80,90,100,255);Z(worldDepth,12,17,.2f);} // foreground occludes hand
        std::array<Texture,4> in{Make(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,&world),Make(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT,&worldDepth),
            Make(d.Get(),sw,sh,DXGI_FORMAT_R8G8B8A8_UNORM,&color),Make(d.Get(),sw,sh,DXGI_FORMAT_R32_FLOAT,&depth)};
        auto result=Make(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM),resultDepth=Make(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT);
        ID3D11ShaderResourceView* src[]{in[0].srv.Get(),in[1].srv.Get(),in[2].srv.Get(),in[3].srv.Get()};
        ID3D11UnorderedAccessView* dst[]{result.uav.Get(),resultDepth.uav.Get()};
        c->CSSetShaderResources(0,4,src);c->CSSetUnorderedAccessViews(0,2,dst,nullptr);c->CSSetConstantBuffers(0,1,cb.GetAddressOf());
        c->CSSetShader(shader.Get(),nullptr,0);c->Dispatch((w+7)/8,(h+7)/8,1);c->ClearState();
        const auto out=Readback(d.Get(),c.Get(),result,4),outDepth=Readback(d.Get(),c.Get(),resultDepth,4);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            auto i=(size_t(y)*w+x)*4,j=(size_t(y+oy)*sw+x+ox)*4;float playerZ,worldZ;
            memcpy(&playerZ,depth.bytes.data()+j,4);memcpy(&worldZ,worldDepth.bytes.data()+i,4);
            const bool player=playerZ<1&&(world.bytes[i+3]==0||playerZ<=worldZ+1e-5f);
            const auto* original=player?color.bytes.data()+j:world.bytes.data()+i;
            const float expected=player?playerZ:worldZ;
            Check(memcmp(&expected,outDepth.bytes.data()+i,4)==0,"repair changed reconstructed depth");
            if(original[3]||!player)Check(memcmp(original,out.bytes.data()+i,4)==0,"changed known color or painted world");
            else Check(uint8_t(out.bytes[i+3])==0||uint8_t(out.bytes[i+3])==64,"estimate lost label");
        }
        auto at=[&](unsigned x){return uint8_t(out.bytes[(size_t(17)*w+x)*4+3]);};
        if(test==0||test==5){Check(at(12)==64,"failed connected gap fill");Check(at(30)==0,"repair exceeded maximum radius");
            Check(out.bytes[(size_t(17)*w+12)*4]==0,"did not preserve black donor");}
        if(test==1||test==2||test==3||test==4)Check(at(12)==0,"crossed gap, unrelated depth, NaN or reused estimate");
        if(test==6)Check(at(12)==255,"painted over foreground world");
    }
    c->ClearState();c->Flush();
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;HR(messages->GetMessage(i,nullptr,&n));std::vector<char> bytes(n);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(messages->GetMessage(i,m,&n));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS player gap repair checks="<<checks<<" device="<<argv[2]<<"; no D3D warnings\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
