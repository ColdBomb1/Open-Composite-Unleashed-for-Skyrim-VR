#pragma once

// Offline-only instrumentation. Verify the original recipe byte-for-byte,
// then count writers and their value range around the unchanged native stores.
static JSON ShadowWriterAudit(ID3D11Device* device,ID3D11DeviceContext* context,
    const JSON& job,const char* nativeRoot){
    struct Source:Includes {
        bool audit=false;
        HRESULT Open(D3D_INCLUDE_TYPE type,LPCSTR name,LPCVOID parent,LPCVOID* data,UINT* size)override{
            if(!audit||std::string_view(name)!="ScreenSpaceShadows/bend_sss_gpu.hlsli")
                return Includes::Open(type,name,parent,data,size);
            std::string text=Read(Path(name));
            const std::string prefix=R"(
RWTexture2D<uint> WriterCount:register(u1);
RWTexture2D<uint> WriterMinimum:register(u2);
RWTexture2D<uint> WriterMaximum:register(u3);
void RecordShadowWriter(int2 pixel,float value){
    uint width,height;WriterCount.GetDimensions(width,height);
    if(any(pixel<0)||pixel.x>=int(width)||pixel.y>=int(height))return;
    uint ignored;InterlockedAdd(WriterCount[pixel],1,ignored);
    InterlockedMin(WriterMinimum[pixel],asuint(saturate(value)),ignored);
    InterlockedMax(WriterMaximum[pixel],asuint(saturate(value)),ignored);
}
)";
            for(const auto value:{"1.0","result"}){
                const std::string needle=std::string("inParameters.OutputTexture[(int2)write_xy] = ")+value+";";
                const auto at=text.find(needle);Check(at!=std::string::npos&&text.find(needle,at+1)==std::string::npos,"shadow store contract");
                text.insert(at+needle.size(),"\n RecordShadowWriter((int2)write_xy,"+std::string(value)+");");
            }
            text=prefix+text;auto buffer=new char[text.size()];memcpy(buffer,text.data(),text.size());
            *data=buffer;*size=UINT(text.size());return S_OK;
        }
    } source;
    source.native=nativeRoot;
    const UINT width=job.at("width"),height=job.at("height");const size_t pixels=size_t(width)*height;
    Check(width&&height&&pixels<=64ull*1024*1024,"writer audit extent");
    std::vector<uint32_t> depths(pixels);
    for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){
        const UINT local=x%(width/2);float z=.997f+float((local/31+y/37)%5)*.00045f;
        if((local/109+y/113)%3==0)z=.975f+float((local+y)%13)*.0003f;
        depths[size_t(y)*width+x]=uint32_t(std::round(z*16777215.f));
    }
    D3D11_TEXTURE2D_DESC desc{};desc.Width=width;desc.Height=height;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R24G8_TYPELESS;desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initial{depths.data(),width*4,0};Ptr<ID3D11Texture2D> depth;
    HR(device->CreateTexture2D(&desc,&initial,&depth),"audit depth");depths.clear();depths.shrink_to_fit();
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};srvDesc.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    srvDesc.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srvDesc.Texture2D.MipLevels=1;Ptr<ID3D11ShaderResourceView> depthView;
    HR(device->CreateShaderResourceView(depth.Get(),&srvDesc,&depthView),"audit depth view");
    D3D11_SAMPLER_DESC samplerDesc{};samplerDesc.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
    samplerDesc.AddressU=samplerDesc.AddressV=samplerDesc.AddressW=D3D11_TEXTURE_ADDRESS_BORDER;samplerDesc.MaxLOD=D3D11_FLOAT32_MAX;
    std::fill(std::begin(samplerDesc.BorderColor),std::end(samplerDesc.BorderColor),1.f);Ptr<ID3D11SamplerState> sampler;
    HR(device->CreateSamplerState(&samplerDesc,&sampler),"audit sampler");
    auto output=Tex(device,width,height,1,nullptr,DXGI_FORMAT_R8_UNORM);
    std::array<Texture,3> counters{Tex(device,width,height,1,nullptr,DXGI_FORMAT_R32_UINT),
        Tex(device,width,height,1,nullptr,DXGI_FORMAT_R32_UINT),Tex(device,width,height,1,nullptr,DXGI_FORMAT_R32_UINT)};
    auto read=[&](ID3D11Texture2D* texture,UINT stride){
        D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);d.BindFlags=d.MiscFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Ptr<ID3D11Texture2D> staging;HR(device->CreateTexture2D(&d,nullptr,&staging),"writer readback");context->CopyResource(staging.Get(),texture);
        D3D11_MAPPED_SUBRESOURCE mapped{};HR(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"writer map");
        std::vector<uint8_t> result(pixels*stride);for(UINT y=0;y<height;++y)
            memcpy(result.data()+size_t(y)*width*stride,static_cast<const uint8_t*>(mapped.pData)+size_t(y)*mapped.RowPitch,size_t(width)*stride);
        context->Unmap(staging.Get(),0);return result;
    };
    JSON results=JSON::array();std::set<std::string> seen;
    for(const auto& command:job.at("commands")){
        const std::string hash=command.at("sha256");if(!seen.insert(hash).second)continue;
        const bool right=seen.size()==2;
        std::vector<D3D_SHADER_MACRO> macros{{"SAMPLE_COUNT","76"}};
        if(right)macros.push_back({"RIGHT",""});
        for(const auto name:{"VR","COMPUTESHADER","WINPC","DX11"})macros.push_back({name,""});macros.push_back({nullptr,nullptr});
        const auto text=Read(source.Path("ScreenSpaceShadows/RaymarchCS.hlsl"));
        auto compile=[&](bool audit){source.audit=audit;Ptr<ID3DBlob> code,error;
            const auto hr=D3DCompile(text.data(),text.size(),"Data/Shaders/ScreenSpaceShadows/RaymarchCS.hlsl",macros.data(),&source,"main","cs_5_0",34818,0,&code,&error);
            if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr,"writer shader compile");return code;};
        auto native=compile(false);afw_compact_shader::Digest digest{};
        Check(afw_compact_shader::Hash(Bytes(native.Get()),digest)&&afw_compact_shader::Hex(digest)==hash,"writer original reproduced");
        auto instrumented=compile(true);Ptr<ID3D11ComputeShader> nativeShader,auditShader;
        HR(device->CreateComputeShader(native->GetBufferPointer(),native->GetBufferSize(),nullptr,&nativeShader),"writer original shader");
        HR(device->CreateComputeShader(instrumented->GetBufferPointer(),instrumented->GetBufferSize(),nullptr,&auditShader),"writer audit shader");
        std::vector<std::pair<UINT,Ptr<ID3D11Buffer>>> constants;
        for(const auto& cb:command.at("constants")){
            auto bytes=Read(cb.at("path").get<std::string>());afw_compact_shader::Digest sum{};
            Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},sum)&&afw_compact_shader::Hex(sum)==cb.at("sha256").get<std::string>(),"writer constant hash");
            D3D11_BUFFER_DESC d{};d.ByteWidth=UINT(bytes.size());d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;d.Usage=D3D11_USAGE_IMMUTABLE;
            D3D11_SUBRESOURCE_DATA data{bytes.data()};Ptr<ID3D11Buffer> buffer;HR(device->CreateBuffer(&d,&data,&buffer),"writer constants");constants.emplace_back(cb.at("slot"),buffer);
        }
        const std::array<UINT,3> groups=command.at("groups");
        auto run=[&](bool instrument){context->ClearState();const float white[]{1,1,1,1};context->ClearUnorderedAccessViewFloat(output.uavs[0].Get(),white);
            if(instrument){const UINT zero[4]{},maximum[]{UINT_MAX,UINT_MAX,UINT_MAX,UINT_MAX};
                context->ClearUnorderedAccessViewUint(counters[0].uavs[0].Get(),zero);context->ClearUnorderedAccessViewUint(counters[1].uavs[0].Get(),maximum);context->ClearUnorderedAccessViewUint(counters[2].uavs[0].Get(),zero);}
            std::array<ID3D11UnorderedAccessView*,4> u{output.uavs[0].Get()};if(instrument)for(UINT i=0;i<3;++i)u[i+1]=counters[i].uavs[0].Get();
            context->CSSetUnorderedAccessViews(0,UINT(u.size()),u.data(),nullptr);auto srv=depthView.Get();auto s=sampler.Get();
            context->CSSetShaderResources(0,1,&srv);context->CSSetSamplers(0,1,&s);context->CSSetShader(instrument?auditShader.Get():nativeShader.Get(),nullptr,0);
            for(auto& [slot,buffer]:constants){auto b=buffer.Get();context->CSSetConstantBuffers(slot,1,&b);}context->Dispatch(groups[0],groups[1],groups[2]);context->ClearState();};
        run(true);std::array<std::vector<uint8_t>,3> maps;for(UINT i=0;i<3;++i)maps[i]=read(counters[i].texture.Get(),4);
        auto word=[&](UINT map,size_t i){uint32_t value;memcpy(&value,maps[map].data()+i*4,4);return value;};
        uint64_t written=0,multiple=0,conflicting=0,total=0;UINT maximum=0;std::vector<uint8_t> conflict(pixels);JSON examples=JSON::array();
        for(size_t i=0;i<pixels;++i){const auto count=word(0,i);written+=count!=0;multiple+=count>1;total+=count;maximum=std::max(maximum,count);
            if(count>1&&word(1,i)!=word(2,i)){conflict[i]=1;++conflicting;if(examples.size()<8){float lo,hi;auto a=word(1,i),b=word(2,i);memcpy(&lo,&a,4);memcpy(&hi,&b,4);examples.push_back({{"x",i%width},{"y",i/width},{"writers",count},{"min",lo},{"max",hi}});}}}
        run(false);auto reference=read(output.texture.Get(),1);JSON repeats=JSON::array();
        for(UINT repeat=0;repeat<3;++repeat){run(false);auto current=read(output.texture.Get(),1);uint64_t changed=0,explained=0;
            for(size_t i=0;i<pixels;++i)if(current[i]!=reference[i]){++changed;explained+=conflict[i]!=0;}
            repeats.push_back({{"changedPixels",changed},{"atConflictingWriters",explained}});}
        results.push_back({{"eye",right?1:0},{"originalSHA256",hash},{"groups",groups},{"writtenPixels",written},{"totalWrites",total},
            {"multipleWriterPixels",multiple},{"conflictingWriterPixels",conflicting},{"maxWriters",maximum},{"examples",examples},{"nativeRepeats",repeats}});
    }
    Check(results.size()==2,"two native eye programs");return {{"passed",true},{"width",width},{"height",height},{"originalRecipesReproduced",true},
        {"firstDispatchPerEyeOnly",true},{"proceduralDepth",true},{"results",results},{"performanceMeasured",false}};
}
