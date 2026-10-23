// Offline extension; only the six allowlisted real-source planes are opened.
struct HandGeometryColorReplay {
    fs::path inputFolder,shaderPath;
    ComPtr<ID3D11PixelShader> shader;
    ComPtr<ID3D11Buffer> params;
    std::array<ComPtr<ID3D11ShaderResourceView>,6> inputs;
    bool repairGaps=false;
    HandGeometryColorReplay(ID3D11Device* d,const fs::path& folder,const fs::path& code,
        UINT w,UINT h,UINT sample,UINT eye,const Meta& geometry,bool currentOnly,bool repair=false):inputFolder(folder),shaderPath(code),repairGaps(repair){
        Meta identity(folder/"case.txt");
        Check(std::stoul(identity.One("sample"))==sample&&std::stoul(identity.One("eye"))==eye&&
            identity.One("sequence")==geometry.One("sequence"),"geometry/color frame mismatch");
        auto bytes=Read(folder/"params.bin");Check(bytes.size()==192,"color parameter layout");
        UINT size[4];memcpy(size,bytes.data()+160,16);
        Check(size[0]==w&&size[1]==h&&size[2]==1&&size[3]==0,"color dimensions/mode mismatch");
        if(currentOnly){size[2]=0;memcpy(bytes.data()+160,size,16);}params=Buffer(d,bytes,D3D11_BIND_CONSTANT_BUFFER);
        ComPtr<ID3DBlob> blob,errors;
        auto hr=D3DCompileFromFile(code.c_str(),nullptr,D3D_COMPILE_STANDARD_FILE_INCLUDE,"Main","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&errors);
        if(FAILED(hr)&&errors)throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));HR(hr);
        HR(d->CreatePixelShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
        const char* names[]{"current-world","current-depth","current-player-mask","history-world","history-depth","history-player-mask"};
        const UINT formats[]{28,41,62,28,41,62};
        for(unsigned i=0;i<6;++i){auto data=Read(folder/(std::string(names[i])+".afw"));Check(data.size()>=36,"short real-source texture");
            Check(memcmp(data.data(),"AFWTEX1",8)==0,"invalid texture header");UINT head[7];memcpy(head,data.data()+8,28);
            const UINT bpp=formats[i]==62?1:4;
            Check(head[0]==1&&head[1]==36&&head[2]==w&&head[3]==h&&head[4]==formats[i]&&head[5]==bpp&&head[6]==w*bpp&&data.size()==36+size_t(w)*h*bpp,"real-source format/grid mismatch");
            D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT(formats[i]);
            td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;D3D11_SUBRESOURCE_DATA upload{data.data()+36,w*bpp,0};
            ComPtr<ID3D11Texture2D> texture;HR(d->CreateTexture2D(&td,&upload,&texture));HR(d->CreateShaderResourceView(texture.Get(),nullptr,&inputs[i]));}
    }
    void Bind(ID3D11DeviceContext* c){
        c->PSSetShader(shader.Get(),nullptr,0);c->PSSetConstantBuffers(0,1,params.GetAddressOf());
        ID3D11ShaderResourceView* views[6];for(unsigned i=0;i<6;++i)views[i]=inputs[i].Get();c->PSSetShaderResources(0,6,views);
    }
    void Composite(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* color,ID3D11Texture2D* depth,const fs::path& out,UINT eye){
        if(!fs::exists(inputFolder/"crop.bin"))return;
        c->ClearState();auto crop=Read(inputFolder/"crop.bin");Check(crop.size()==16,"invalid composition crop");
        UINT box[4];memcpy(box,crop.data(),16);D3D11_TEXTURE2D_DESC original{};color->GetDesc(&original);
        Check(box[2]>0&&box[3]>0&&uint64_t(box[0])+box[2]<=original.Width&&uint64_t(box[1])+box[3]<=original.Height,"composition crop outside geometry");
        auto cb=Buffer(d,crop,D3D11_BIND_CONSTANT_BUFFER);
        std::array<ComPtr<ID3D11ShaderResourceView>,4> views;
        for(UINT i=0;i<2;++i){auto data=Read(inputFolder/(i?"world-depth.afw":"world-color.afw"));Check(data.size()>=36,"short reconstructed-world image");
            UINT hdr[7];memcpy(hdr,data.data()+8,28);const UINT fmt=i?41:28;
            Check(memcmp(data.data(),"AFWTEX1",8)==0&&hdr[0]==1&&hdr[1]==36&&hdr[2]==box[2]&&hdr[3]==box[3]&&hdr[4]==fmt&&hdr[5]==4&&hdr[6]==box[2]*4&&data.size()==36+size_t(box[2])*box[3]*4,"world reconstruction format/grid");
            D3D11_TEXTURE2D_DESC td{};td.Width=box[2];td.Height=box[3];td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
            td.Format=DXGI_FORMAT(fmt);td.BindFlags=D3D11_BIND_SHADER_RESOURCE;D3D11_SUBRESOURCE_DATA upload{data.data()+36,box[2]*4,0};
            ComPtr<ID3D11Texture2D> texture;HR(d->CreateTexture2D(&td,&upload,&texture));HR(d->CreateShaderResourceView(texture.Get(),nullptr,&views[i]));}
        HR(d->CreateShaderResourceView(color,nullptr,&views[2]));
        auto td=original;td.Format=DXGI_FORMAT_R32_TYPELESS;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> copiedDepth;HR(d->CreateTexture2D(&td,nullptr,&copiedDepth));c->CopyResource(copiedDepth.Get(),depth);
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=DXGI_FORMAT_R32_FLOAT;srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
        HR(d->CreateShaderResourceView(copiedDepth.Get(),&srv,&views[3]));
        ComPtr<ID3DBlob> blob,errors;auto path=shaderPath.parent_path()/"player-geometry-composite.hlsl";
        const D3D_SHADER_MACRO macros[]{{"AFW_REPAIR_GAPS","1"},{nullptr,nullptr}};
        auto hr=D3DCompileFromFile(path.c_str(),repairGaps?macros:nullptr,D3D_COMPILE_STANDARD_FILE_INCLUDE,"Main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&errors);
        if(FAILED(hr)&&errors)throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));HR(hr);
        ComPtr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
        std::array<ComPtr<ID3D11Texture2D>,2> target;std::array<ComPtr<ID3D11UnorderedAccessView>,2> uav;
        td.Width=box[2];td.Height=box[3];td.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        for(UINT i=0;i<2;++i){td.Format=i?DXGI_FORMAT_R32_FLOAT:DXGI_FORMAT_R8G8B8A8_UNORM;HR(d->CreateTexture2D(&td,nullptr,&target[i]));HR(d->CreateUnorderedAccessView(target[i].Get(),nullptr,&uav[i]));}
        ID3D11ShaderResourceView* src[4];for(UINT i=0;i<4;++i)src[i]=views[i].Get();c->CSSetShaderResources(0,4,src);
        ID3D11UnorderedAccessView* dst[]{uav[0].Get(),uav[1].Get()};c->CSSetUnorderedAccessViews(0,2,dst,nullptr);
        c->CSSetConstantBuffers(0,1,cb.GetAddressOf());c->CSSetShader(shader.Get(),nullptr,0);c->Dispatch((box[2]+7)/8,(box[3]+7)/8,1);c->ClearState();
        Save(d,c,target[0].Get(),out/("eye-"+std::to_string(eye)+"-composite-color.afw"));
        Save(d,c,target[1].Get(),out/("eye-"+std::to_string(eye)+"-composite-depth.afw"));
    }
};
