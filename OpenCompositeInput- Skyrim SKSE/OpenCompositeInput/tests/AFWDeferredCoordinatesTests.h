#pragma once

// Real deferred source, asymmetric camera transforms and sky/geometry samples.
// In particular the odd eye width must not be hidden by power-of-two fixtures.
static JSON DeferredCoordinates(ID3D11Device* d,ID3D11DeviceContext* c,
    const char* nativePath,const char* oldPath,const char* newPath){
    Includes original,old,fixed;original.native=nativePath;
    old.native=fixed.native=original.native;old.overlay=oldPath;fixed.overlay=newPath;
    std::vector<D3D_SHADER_MACRO> flags{{"VR","1"},{"COMPUTESHADER","1"},{"FRAMEBUFFER","1"},{"DYNAMIC_CUBEMAPS","1"},{"TERRAIN_BLENDING","1"}};
    const char* file="DeferredCompositeCS.hlsl";
    auto native=Compile(original,Read(original.Path(file)),-1,flags);
    JSON rows=JSON::array();uint64_t oldChanges=0;
    for(const UINT w:{97u,3647u}){
        const UINT h=w==97?53:67;
        std::array<std::vector<F4>,5> data;
        for(auto& v:data)v.resize(2*w*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<2*w;++x){auto i=y*2*w+x;
            data[0][i]={.1f+float(x%41)/71,.2f+float(y%23)/59,.3f,1}; // MAIN
            data[1][i]={.03f,.07f+float(x%17)/91,.01f,0}; // specular
            data[2][i]={.5f+float(x%13)/100,.4f+float(y%11)/100,.6f,0}; // normal
            data[3][i]={((x+y)%3)?1.f:.75f,0,0,0}; // sky and geometry depth
            data[4][i]={.15f,.25f,.35f,0}; // reflectance
        }
        auto settings=[&](ID3DBlob* code,UINT width,float scale){
            auto cb=Defaults(code,width,h);cb.Set("DynamicResolutionParams2",F4{scale,1,1,1});
            std::array<float,32> inv{},current{},prior{};
            for(UINT e=0;e<2;++e){
                for(UINT k=0;k<4;++k)inv[e*16+k*5]=current[e*16+k*5]=prior[e*16+k*5]=1;
                inv[e*16]=.91357f+e*.0713f;inv[e*16+5]=1.21371f;
                inv[e*16+12]=e?.03457f:-.03457f;inv[e*16+13]=.01431f;
                inv[e*16+3]=.05137f;inv[e*16+7]=-.03413f;
                prior[e*16]=.99713f;prior[e*16+5]=1.00317f;
                prior[e*16+12]=.001237f;prior[e*16+13]=-.002731f;
            }
            cb.Set("CameraViewProjInverse",inv.data(),sizeof(inv));
            cb.Set("CameraViewProjUnjittered",current.data(),sizeof(current));
            cb.Set("CameraPreviousViewProjUnjittered",prior.data(),sizeof(prior));
            return cb;
        };
        // A read-only cube is a real shared input; its identity is unchanged.
        D3D11_TEXTURE2D_DESC cubeDesc{};cubeDesc.Width=cubeDesc.Height=1;cubeDesc.MipLevels=1;
        cubeDesc.ArraySize=6;cubeDesc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;cubeDesc.SampleDesc.Count=1;
        cubeDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;cubeDesc.MiscFlags=D3D11_RESOURCE_MISC_TEXTURECUBE;
        std::array<F4,6> cubeData;std::array<D3D11_SUBRESOURCE_DATA,6> init;
        for(UINT f=0;f<6;++f){cubeData[f]={.13f+f*.03f,.27f+f*.01f,.31f,1};init[f]={&cubeData[f],16,0};}
        Ptr<ID3D11Texture2D> cube;Ptr<ID3D11ShaderResourceView> cubeView;
        HR(d->CreateTexture2D(&cubeDesc,init.data(),&cube),"lighting cube");
        HR(d->CreateShaderResourceView(cube.Get(),nullptr,&cubeView),"lighting cube SRV");
        for(float scale:{1.f,.875f}){
            std::array<Texture,4> inputs;std::array<ID3D11ShaderResourceView*,8> views{};
            const std::array<UINT,4> slots{0,2,4,5};
            for(UINT i=0;i<4;++i){inputs[i]=Tex(d,2*w,h,1,&data[i+1],i==1?DXGI_FORMAT_R16G16B16A16_UNORM:DXGI_FORMAT_R32G32B32A32_FLOAT);views[slots[i]]=inputs[i].srv.Get();}
            views[6]=views[7]=cubeView.Get();
            std::vector<F4> motion(2*w*h,F4{.03125f,-.0625f,0,0});
            std::array<Texture,3> outputs{Tex(d,2*w,h,1,&data[0]),Tex(d,2*w,h,1),Tex(d,2*w,h,1,&motion)};
            std::array<ID3D11UnorderedAccessView*,3> u{};for(UINT i=0;i<3;++i)u[i]=outputs[i].uavs[0].Get();
            auto cb=settings(native.Get(),2*w,scale);afw_compact_work::Dispatch plan;plan.valid=true;plan.x=(2*w+7)/8;plan.y=(h+7)/8;plan.z=1;
            Run(d,c,native.Get(),cb,plan,views,u);
            std::array<std::vector<F4>,3> reference;for(UINT i=0;i<3;++i)reference[i]=Readback(d,c,outputs[i]);
            for(UINT eye=0;eye<2;++eye){
                std::array<std::vector<F4>,5> local;std::vector<F4> localMotion(w*h);
                for(UINT y=0;y<h;++y){for(UINT i=0;i<5;++i){local[i].resize(w*h);std::copy_n(data[i].data()+y*2*w+eye*w,w,local[i].data()+y*w);}
                    std::copy_n(motion.data()+y*2*w+eye*w,w,localMotion.data()+y*w);}
                for(UINT i=0;i<4;++i){inputs[i]=Tex(d,w,h,1,&local[i+1],i==1?DXGI_FORMAT_R16G16B16A16_UNORM:DXGI_FORMAT_R32G32B32A32_FLOAT);views[slots[i]]=inputs[i].srv.Get();}
                for(UINT variant=0;variant<2;++variant){auto& inc=variant?fixed:old;
                    auto code=Compile(inc,Read(inc.Path(file)),int(eye),flags);
                    auto constants=settings(code.Get(),w,scale);
                    outputs={Tex(d,w,h,1,&local[0]),Tex(d,w,h,1),Tex(d,w,h,1,&localMotion)};
                    for(UINT i=0;i<3;++i)u[i]=outputs[i].uavs[0].Get();plan.x=(w+7)/8;
                    Run(d,c,code.Get(),constants,plan,views,u);
                    uint64_t changed=0;float maxError=0;
                    for(UINT output=0;output<3;++output){auto result=Readback(d,c,outputs[output]);
                        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){auto a=&result[y*w+x].x;auto b=&reference[output][y*2*w+eye*w+x].x;
                            for(UINT k=0;k<(output==2?2u:4u);++k){Check(std::isfinite(a[k])&&std::isfinite(b[k]),"finite lighting coordinates");
                                changed+=a[k]!=b[k];maxError=std::max(maxError,std::abs(a[k]-b[k]));}}}
                    rows.push_back({{"width",w},{"height",h},{"scale",scale},{"eye",eye},{"candidate",variant==1},{"changedComponents",changed},{"maxError",maxError}});
                    if(variant)Check(changed==0,rows.dump().c_str());else oldChanges+=changed;
                }
            }
        }
    }
    Check(oldChanges>0,"old deferred coordinate regression exercised");
    return {{"passed",true},{"oldChangedComponents",oldChanges},{"cases",rows}};
}
