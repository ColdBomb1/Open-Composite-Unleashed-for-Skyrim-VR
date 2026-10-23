#pragma once

static std::vector<uint32_t> BurleyReadback(ID3D11Device* d,ID3D11DeviceContext* c,Texture& t){
    c->ClearState();D3D11_TEXTURE2D_DESC td{};t.texture->GetDesc(&td);
    td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"Burley staging");c->CopyResource(staging.Get(),t.texture.Get());
    D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map),"Burley map");std::vector<uint32_t> out(td.Width*td.Height);
    for(UINT y=0;y<td.Height;++y)memcpy(out.data()+y*td.Width,static_cast<const char*>(map.pData)+y*map.RowPitch,td.Width*4);
    c->Unmap(staging.Get(),0);return out;
}

static JSON BurleyCoordinates(ID3D11Device* d,ID3D11DeviceContext* c,
    const char* nativePath,const char* oldPath,const char* newPath){
    Includes original,old,fixed;original.native=nativePath;
    old.native=fixed.native=original.native;old.overlay=oldPath;fixed.overlay=newPath;
    const char* file="SubsurfaceScattering/SeparableSSSCS.hlsl";
    std::vector<D3D_SHADER_MACRO> flags{{"VR","1"},{"BURLEY","1"},{"CSHADER","1"},{"FRAMEBUFFER","1"}};
    auto native=Compile(original,Read(original.Path(file)),-1,flags);
    auto nativeAgain=Compile(fixed,Read(fixed.Path(file)),-1,flags);
    Check(Bytes(native.Get()).size()==Bytes(nativeAgain.Get()).size()&&!memcmp(native->GetBufferPointer(),nativeAgain->GetBufferPointer(),native->GetBufferSize()),"Burley original branch bytecode unchanged");
    JSON rows=JSON::array();uint64_t oldChanges=0,candidateChanges=0;
    for(UINT w:{97u,3647u}){
        const UINT h=w==97?53:67;
        std::array<std::vector<F4>,5> data;for(auto& v:data)v.resize(2*w*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<2*w;++x){auto i=y*2*w+x;
            data[0][i]={.1f+float((x*7+y*3)%17)/20,.2f+float((x*11+y*7)%19)/25,.15f+float(x/w)*.4f,1};
            data[1][i]={.995f-float((x+y)%7)*.0001f,0,0,0};
            data[2][i]={((x+y)%13)?1.f:0.f,float((x/3+y)%3),0,0};
            data[3][i]={.7f,.65f,.6f,.5f};data[4][i]={.5f,.5f,.3f,1};
        }
        auto settings=[&](ID3DBlob* code,UINT width,UINT count){auto cb=Defaults(code,width,h);
            float fov=75;UINT samples=32;cb.Set("SSSS_FOVY",&fov,4);cb.Set("BurleySamples",&samples,4);cb.Set("FrameCount",&count,4);
            cb.Set("MeanFreePathBase",F4{5,4,3,2});cb.Set("MeanFreePathHuman",F4{3,2,1,2});
            for(const char* n:{"SSSHumanFemaleIntensity","SSSHumanMaleIntensity","SSSHumanFemaleBrightness","SSSHumanMaleBrightness","SSSHumanFemaleBaseSaturation","SSSHumanMaleBaseSaturation","SSSHumanFemaleSaturation","SSSHumanMaleSaturation"}){
                float one=1;cb.Set(n,&one,4);}
            return cb;
        };
        for(UINT count:{17u,159u}){
            std::array<Texture,5> inputs;std::array<ID3D11ShaderResourceView*,5> views;
            for(UINT i=0;i<5;++i){inputs[i]=Tex(d,2*w,h,1,&data[i]);views[i]=inputs[i].srv.Get();}
            auto output=Tex(d,2*w,h,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);auto cb=settings(native.Get(),2*w,count);
            afw_compact_work::Dispatch plan;plan.valid=true;plan.x=(2*w+7)/8;plan.y=(h+7)/8;plan.z=1;
            std::array<ID3D11UnorderedAccessView*,1> u{output.uavs[0].Get()};Run(d,c,native.Get(),cb,plan,views,u);
            auto reference=BurleyReadback(d,c,output);
            for(UINT eye=0;eye<2;++eye){
                for(UINT i=0;i<5;++i){std::vector<F4> local(w*h);for(UINT y=0;y<h;++y)std::copy_n(data[i].data()+y*2*w+eye*w,w,local.data()+y*w);
                    inputs[i]=Tex(d,w,h,1,&local);views[i]=inputs[i].srv.Get();}
                for(UINT variant=0;variant<2;++variant){auto& inc=variant?fixed:old;
                    auto code=Compile(inc,Read(inc.Path(file)),int(eye),flags);auto constants=settings(code.Get(),variant?2*w:w,count);
                    if(w==97&&count==17&&variant){Ptr<ID3DBlob> text;HR(D3DDisassemble(code->GetBufferPointer(),code->GetBufferSize(),0,nullptr,&text),"Burley disassembly");
                        std::ofstream out(std::filesystem::path(newPath).parent_path()/("burley-new-"+std::to_string(eye)+".asm"));out.write(static_cast<const char*>(text->GetBufferPointer()),text->GetBufferSize());}
                    output=Tex(d,w,h,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);u[0]=output.uavs[0].Get();plan.x=(w+7)/8;Run(d,c,code.Get(),constants,plan,views,u);
                    auto result=BurleyReadback(d,c,output);uint64_t changed=0;
                    for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)changed+=result[y*w+x]!=reference[y*2*w+eye*w+x];
                    JSON row={{"width",w},{"height",h},{"frame",count},{"eye",eye},{"candidate",variant==1},{"changedPixels",changed},{"format","R11G11B10_FLOAT"}};
                    rows.push_back(row);std::cout<<row.dump()<<'\n';
                    if(variant)candidateChanges+=changed;else oldChanges+=changed;
                }
            }
        }
    }
    Check(candidateChanges==0,"Burley native fused coordinate output exact");
    return {{"passed",true},{"oldChangedPixels",oldChanges},{"cases",rows}};
}
