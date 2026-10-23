#include "AFWCompactFeatureFixture.h"
static const char* Ownership=R"(
#include "ScreenSpaceGI/common.hlsli"
RWTexture2D<float4> Result : register(u0);
[numthreads(8,8,1)]void main(uint2 p:SV_DispatchThreadID){
 if(any(p>=uint2(FrameDim)))return;uint eye=Stereo::GetEyeIndexFromTexCoord((p+.5)*RcpFrameDim);
 float2 uv;uint owner;Stereo::ResolveMonoUVForEye(float3(1.1,.3,.5),eye,uv,owner);
 Stereo::StereoBilateralResult r=Stereo::ReprojectToOtherEye(float2(.3,.4),.5,eye,FrameDim);
 int2 clamped=ClampPixelCoordToEye(int2(p.x,999),eye,FrameDim);
 bool other;float3 ray=Stereo::ConvertStereoRayMarchUV(float3(1.1,.3,.5),eye,other);
 float2 missing;uint missingOwner;Stereo::ResolveMonoUVForEye(float3(.4,.3,.5),1-eye,missing,missingOwner);
 float2 mipDim=max(uint2(FrameDim)>>RES_MIP,uint2(1,1));
 bool mipBounds=all(abs(OUT_FRAME_DIM-mipDim)<.01)&&all(abs(RCP_OUT_FRAME_DIM-1.0/mipDim)<.000001);
 Result[p]=float4(eye,clamped.x,owner,(mipBounds&&uv.x>1&&ray.x>1&&!other&&missing.x<0&&!r.valid&&Stereo::ImageOwnsEye(eye)&&!Stereo::ImageOwnsEye(1-eye))?1:0);
})";
static std::vector<F4> Pattern(UINT w,UINT h){std::vector<F4> p(w*h);for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)p[y*w+x]={.1f+.002f*x,.2f+.003f*y,float((x*7+y*3)%19)/20.f,.8f};return p;}
static bool Flag(const std::vector<const char*>& flags,const char* name){return std::find(flags.begin(),flags.end(),std::string(name))!=flags.end();}
static void Features(ID3D11Device* d,ID3D11DeviceContext* c,Includes& native,Includes& compact,unsigned& pairs,unsigned& gpu){
    struct V {const char* file;std::vector<const char*> flags;const char* profile="cs_5_0";};
    std::vector<V> variants={
        {"ScreenSpaceGI/prefilterDepths.cs.hlsl",{"LINEAR_FILTER"}},{"ScreenSpaceGI/prefilterDepths.cs.hlsl",{"MAX_FILTER"}},{"ScreenSpaceGI/prefilterDepths.cs.hlsl",{"MIN_FILTER"}},
        {"ScreenSpaceGI/prefilterRadiance.cs.hlsl",{}},{"ScreenSpaceGI/gi.cs.hlsl",{}},{"ScreenSpaceGI/gi.cs.hlsl",{"GI","TEMPORAL_DENOISER"}},
        {"ScreenSpaceGI/blur.cs.hlsl",{}},{"ScreenSpaceGI/blur.cs.hlsl",{"GI","TEMPORAL_DENOISER"}},
        {"ScreenSpaceGI/stereoSync.cs.hlsl",{}},{"ScreenSpaceGI/stereoSync.cs.hlsl",{"GI"}},{"ScreenSpaceGI/stereoSync.cs.hlsl",{"GI","HALF_RES"}},
        {"ScreenSpaceGI/stereoSync.cs.hlsl",{"GI","CENTER_DISPATCH"}},
        {"ScreenSpaceShadows/StereoSyncCS.hlsl",{}},{"ScreenSpaceShadows/StereoSyncCS.hlsl",{"TERRAIN_BLENDING"}},
        {"VR/StereoBlendCS.hlsl",{}},{"DeferredCompositeCS.hlsl",{}},{"DeferredCompositeCS.hlsl",{"SSGI","TERRAIN_BLENDING"}},
        {"SubsurfaceScattering/SeparableSSSCS.hlsl",{"BURLEY"}},{"SubsurfaceScattering/SeparableSSSCS.hlsl",{"HORIZONTAL"}},{"SubsurfaceScattering/SeparableSSSCS.hlsl",{}},
        {"ISReflectionsRayTracing.hlsl",{},"ps_5_0"}};
    for(auto& v:variants){
        std::vector<D3D_SHADER_MACRO> defs={{"VR","1"},{"WINPC","1"},{"DX11","1"},{v.profile[0]=='p'?"PSHADER":"CSHADER","1"}};for(auto flag:v.flags)defs.push_back({flag,"1"});
        if(std::string(v.file).find("stereoSync")!=std::string::npos||std::string(v.file).find("StereoSyncCS")!=std::string::npos||std::string(v.file).find("StereoBlendCS")!=std::string::npos)defs.push_back({"FRAMEBUFFER","1"});
        auto original=Compile(native,Read(native.Path(v.file)),-1,defs,v.profile);
        auto unchanged=Compile(compact,Read(compact.Path(v.file)),-1,defs,v.profile);
        Check(Bytes(original.Get()).size()==Bytes(unchanged.Get()).size()&&memcmp(original->GetBufferPointer(),unchanged->GetBufferPointer(),original->GetBufferSize())==0,"native feature bytecode unchanged");
        for(unsigned eye=0;eye<2;++eye){auto code=Compile(compact,Read(compact.Path(v.file)),eye,defs,v.profile);
            Check(afw_compact_shader::Compatible(Reflect(original.Get()).Get(),Reflect(code.Get()).Get()),"feature CB/resource ABI");
            const std::string file=v.file;const bool radiance=file.find("prefilterRadiance")!=std::string::npos;
            const bool depthFilter=file.find("prefilterDepths")!=std::string::npos;
            const bool giSync=file.find("stereoSync")!=std::string::npos;
            const bool shadow=file.find("StereoSyncCS")!=std::string::npos;
            const bool colorSync=file.find("StereoBlendCS")!=std::string::npos;
            const bool burley=file.find("SeparableSSS")!=std::string::npos&&Flag(v.flags,"BURLEY");
            if(!(radiance||depthFilter||giSync||shadow||colorSync||burley))continue;
            UINT w=97,h=53;bool half=Flag(v.flags,"HALF_RES"),center=Flag(v.flags,"CENTER_DISPATCH");UINT ow=half?w/2:w,oh=half?h/2:h;
            const auto format=shadow?DXGI_FORMAT_R16G16B16A16_UNORM:DXGI_FORMAT_R32G32B32A32_FLOAT;
            auto pattern=Pattern(ow,oh);auto input=Tex(d,ow,oh,1,&pattern,format);
            if(depthFilter){pattern[0].x=0;input=Tex(d,ow,oh,1,&pattern);}
            std::vector<F4> depths(w*h,F4{giSync?100.f:.995f}),zero(w*h);
            auto depth=Tex(d,w,h,1,&depths,shadow&&!Flag(v.flags,"TERRAIN_BLENDING")?format:DXGI_FORMAT_R32G32B32A32_FLOAT),mask=Tex(d,w,h,1,&zero);
            auto output=Tex(d,ow,oh,(radiance||depthFilter)?5:1,nullptr,format);Check(afw_compact_work::Tag(output.texture.Get(),afw_compact_work::Storage::CompactScene,71),"tag output");
            auto cb=Defaults(code.Get(),w,h);std::array<ID3D11ShaderResourceView*,5> ins{};std::vector<ID3D11UnorderedAccessView*> outs;
            auto ilY=Tex(d,ow,oh,1,&pattern),ilCoCg=Tex(d,ow,oh,1,&pattern),yOut=Tex(d,ow,oh,1),coOut=Tex(d,ow,oh,1);
            if(radiance||depthFilter){ins[0]=input.srv.Get();for(auto& u:output.uavs)outs.push_back(u.Get());}
            else if(giSync){ins={depth.srv.Get(),input.srv.Get(),ilY.srv.Get(),ilCoCg.srv.Get(),nullptr};outs={output.uavs[0].Get(),yOut.uavs[0].Get(),coOut.uavs[0].Get()};}
            else if(shadow){ins={depth.srv.Get(),input.srv.Get()};outs={output.uavs[0].Get()};}
            else if(colorSync){ins={input.srv.Get(),depth.srv.Get()};outs={output.uavs[0].Get()};}
            else{ins={input.srv.Get(),depth.srv.Get(),mask.srv.Get()};outs={output.uavs[0].Get()};}
            auto kernel=afw_compact_work::Kernel::Prepare(Bytes(code.Get()),(radiance||depthFilter)?afw_compact_work::Coverage{2,2}:afw_compact_work::Coverage{});
            auto plan=afw_compact_work::PlanDispatch({71,eye,eye},output.uavs[0].Get(),kernel);
            if(center){cb.Set("CenterDispatchSizeX",F4{float(w)});cb.Set("CenterDispatchSizeY",F4{float(h)});}
            Run(d,c,code.Get(),cb,plan,ins,outs,burley?eye:2);++gpu;auto got=Readback(d,c,output);
            if(depthFilter){for(auto& p:pattern)p.x=p.x==0?0:100.f/(100.f-p.x*99.f);}
            if(shadow){unsigned changed=0;for(size_t i=0;i<got.size();++i){Check(got[i].x>=.09f&&got[i].x<=.3f,"local shadow result in source range");if(std::abs(got[i].x-pattern[i].x)>1e-4)++changed;}Check(changed>got.size()/4,"local shadow filter retained");}
            else{for(size_t i=0;i<got.size();++i){Near(got[i].x,pattern[i].x,"source output full width");if(radiance||colorSync||burley){Near(got[i].y,pattern[i].y,"source y");Near(got[i].z,pattern[i].z,"source z");}}}
            if(giSync&&Flag(v.flags,"GI")){auto y=Readback(d,c,yOut),co=Readback(d,c,coOut);for(size_t i=0;i<got.size();++i){Near(y[i].z,pattern[i].z,"GI source irradiance retained");Near(co[i].y,pattern[i].y,"GI source chroma retained");}}
            if(radiance||depthFilter){for(UINT mip=1;mip<5;++mip){auto reduced=Readback(d,c,output,mip);UINT mw=w>>mip,mh=h>>mip,block=1u<<mip;
                for(UINT y=0;y<mh;++y)for(UINT x=0;x<mw;++x){F4 sum{};float lo=1e9f,hi=-1e9f;for(UINT yy=0;yy<block;++yy)for(UINT xx=0;xx<block;++xx){auto p=pattern[(y*block+yy)*w+x*block+xx];sum.x+=p.x;sum.y+=p.y;sum.z+=p.z;lo=std::min(lo,p.x);hi=std::max(hi,p.x);}
                    float expected=Flag(v.flags,"MIN_FILTER")?lo:Flag(v.flags,"MAX_FILTER")?hi:sum.x/(block*block);
                    Near(reduced[y*mw+x].x,expected,"odd mip source filter");if(radiance)Near(reduced[y*mw+x].z,sum.z/(block*block),"odd mip radiance z");}}
            }
        }++pairs;std::cout<<"FEATURE "<<v.file<<" flags="<<v.flags.size()<<" nativeUnchanged=1 ABI=1\n";
    }
    const std::vector<D3D_SHADER_MACRO> defs={{"VR","1"},{"CSHADER","1"},{"FRAMEBUFFER","1"}};
    for(unsigned resolution=0;resolution<3;++resolution)for(unsigned eye=0;eye<2;++eye){auto m=defs;if(resolution)m.push_back({resolution==1?"HALF_RES":"QUARTER_RES","1"});auto code=Compile(compact,Ownership,eye,m);auto out=Tex(d,97,53,1);afw_compact_work::Tag(out.texture.Get(),afw_compact_work::Storage::CompactScene,71);
        auto cb=Defaults(code.Get(),97,53);auto kernel=afw_compact_work::Kernel::Prepare(Bytes(code.Get()));auto plan=afw_compact_work::PlanDispatch({71,eye,eye},out.uavs[0].Get(),kernel);
        std::array<ID3D11UnorderedAccessView*,1> u={out.uavs[0].Get()};Run(d,c,code.Get(),cb,plan,{},u);++gpu;auto got=Readback(d,c,out);
        for(UINT y=0;y<53;++y)for(UINT x=0;x<97;++x){auto p=got[y*97+x];Near(p.x,float(eye),"physical camera");Near(p.y,float(x),"full image clamp");Near(p.z,float(eye),"sample owner");Near(p.w,1,"absent partner rejected");}}
}
static void WorkViews(ID3D11Device* d,ID3D11DeviceContext* c,Includes& compact,unsigned& gpu){
    const char* source=R"(RWTexture2D<float4> Out:register(u0);[numthreads(8,4,1)]void main(uint2 p:SV_DispatchThreadID){uint w,h;Out.GetDimensions(w,h);if(p.x<w&&p.y<h)Out[p]=float4(p,1,1);})";
    auto code=Compile(compact,source,-1,{});
    const auto kernel=afw_compact_work::Kernel::Prepare(Bytes(code.Get()));
    Check(kernel.Valid()&&kernel.BlockX()==8&&kernel.BlockY()==4,"prepared kernel thread geometry");
    afw_compact_shader::Digest hash{};Check(afw_compact_shader::Hash(Bytes(code.Get()),hash)&&kernel.CodeIdentity()==hash,"exact kernel DXBC identity");
    auto vsCode=Compile(compact,R"(float4 main(uint id:SV_VertexID):SV_POSITION{float2 uv=float2((id<<1)&2,id&2);return float4(uv*float2(2,-2)+float2(-1,1),0,1);})",-1,{},"vs_5_0");
    auto psCode=Compile(compact,R"(float4 main(float4 p:SV_POSITION):SV_TARGET{return float4(floor(p.xy),1,1);})",-1,{},"ps_5_0");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"raster VS");HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"raster PS");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=rd.ScissorEnable=TRUE;
    Ptr<ID3D11RasterizerState> rs;HR(d->CreateRasterizerState(&rd,&rs),"scissor rasterizer");
    for(auto [w,h]:std::array<std::pair<UINT,UINT>,3>{{{97,53},{53,97},{128,64}}})for(UINT mip=0;mip<5;++mip){
        auto t=Tex(d,w,h,5);Check(afw_compact_work::Tag(t.texture.Get(),afw_compact_work::Storage::CompactScene,71),"tag mip resource");
        Check(!afw_compact_work::Tag(t.texture.Get(),afw_compact_work::Storage::CompactScene,72),"no retagging epoch");
        D3D11_RENDER_TARGET_VIEW_DESC vd{};vd.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;vd.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;vd.Texture2D.MipSlice=mip;
        Ptr<ID3D11RenderTargetView> rt;HR(d->CreateRenderTargetView(t.texture.Get(),&vd,&rt),"mip RTV");
        for(unsigned eye=0;eye<2;++eye){std::array<ID3D11RenderTargetView*,1> views={rt.Get()};auto raster=afw_compact_work::PlanRaster({71,eye,eye},views);
            Check(raster.valid&&raster.viewport.TopLeftX==0&&raster.viewport.Width==std::max(1u,w>>mip),"actual mip raster image origin");
            D3D11_VIEWPORT old{4,7,13,19,.2f,.8f};D3D11_RECT sc{2,3,11,17};c->RSSetViewports(1,&old);c->RSSetScissorRects(1,&sc);
            const float empty[4]={-9,-9,-9,-9};c->ClearRenderTargetView(rt.Get(),empty);auto raw=rt.Get();c->OMSetRenderTargets(1,&raw,nullptr);c->RSSetState(rs.Get());
            c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            {afw_compact_work::RasterScope scope;Check(scope.Begin(c,raster),"viewport lease");c->Draw(3,0);}
            D3D11_VIEWPORT restored{};D3D11_RECT rect{};UINT one=1;c->RSGetViewports(&one,&restored);one=1;c->RSGetScissorRects(&one,&rect);
            Check(memcmp(&old,&restored,sizeof(old))==0&&memcmp(&sc,&rect,sizeof(sc))==0,"native raster state restored");
            auto pixels=Readback(d,c,t,mip);for(UINT y=0;y<std::max(1u,h>>mip);++y)for(UINT x=0;x<std::max(1u,w>>mip);++x){auto p=pixels[y*std::max(1u,w>>mip)+x];Near(p.x,float(x),"raster full width");Near(p.y,float(y),"raster full height");Near(p.w,1,"raster scissor coverage");}
            auto plan=afw_compact_work::PlanDispatch({71,eye,eye},t.uavs[mip].Get(),kernel);
            Check(plan.valid&&plan.x==(std::max(1u,w>>mip)+7)/8&&plan.y==(std::max(1u,h>>mip)+3)/4,"reflection and actual mip dispatch");
            Constants cb(code.Get());std::array<ID3D11UnorderedAccessView*,1> u={t.uavs[mip].Get()};Run(d,c,code.Get(),cb,plan,{},u);++gpu;
            auto got=Readback(d,c,t,mip);for(UINT y=0;y<std::max(1u,h>>mip);++y)for(UINT x=0;x<std::max(1u,w>>mip);++x){auto p=got[y*std::max(1u,w>>mip)+x];Near(p.x,float(x),"dispatch full x");Near(p.y,float(y),"dispatch full y");Near(p.w,1,"dispatch coverage");}
            Check(!afw_compact_work::PlanDispatch({72,eye,eye},t.uavs[mip].Get(),kernel).valid,"stale generation rejected");
            Check(!afw_compact_work::PlanDispatch({71,eye,1-eye},t.uavs[mip].Get(),kernel).valid,"wrong physical parity rejected");
        }
    }
    auto independent=Tex(d,128,64,1);Check(afw_compact_work::Tag(independent.texture.Get(),afw_compact_work::Storage::IndependentNative,71),"independent identity");
    Check(!afw_compact_work::PlanDispatch({71,0,0},independent.uavs[0].Get(),kernel).valid,"independent image not compact dispatch");
    auto unknown=Tex(d,128,64,1);Check(!afw_compact_work::PlanDispatch({71,0,0},unknown.uavs[0].Get(),kernel).valid,"unknown image rejected");
    auto narrow=Tex(d,64,32,1);afw_compact_work::Tag(narrow.texture.Get(),afw_compact_work::Storage::CompactScene,71);
    auto big=Tex(d,128,64,1);afw_compact_work::Tag(big.texture.Get(),afw_compact_work::Storage::CompactScene,71);
    Ptr<ID3D11RenderTargetView> a,b;HR(d->CreateRenderTargetView(narrow.texture.Get(),nullptr,&a),"small RTV");HR(d->CreateRenderTargetView(big.texture.Get(),nullptr,&b),"big RTV");
    std::array<ID3D11RenderTargetView*,2> mixed={a.Get(),b.Get()};Check(!afw_compact_work::PlanRaster({71,0,0},mixed).valid,"mixed MRT extents rejected");
    Check(!afw_compact_work::PlanDispatch({71,0,0},big.uavs[0].Get(),afw_compact_work::Kernel::Prepare(Bytes(vsCode.Get()))).valid,"non-compute code rejected");
    Check(!afw_compact_work::Kernel::Prepare(Bytes(code.Get()),{0,1}).Valid(),"missing coverage rejected");
    Ptr<ID3D11DeviceContext> deferred;HR(d->CreateDeferredContext(0,&deferred),"deferred context");
    std::array<ID3D11RenderTargetView*,1> one={b.Get()};auto raster=afw_compact_work::PlanRaster({71,0,0},one);
    afw_compact_work::RasterScope scope;Check(!scope.Begin(deferred.Get(),raster),"deferred raster scope rejected");
}
int main(int argc,char** argv)try{
    Check(argc==3,"usage stagedShaderDirectory hardware|warp");Includes native,compact;native.native=afw_compact_shader::LongPath(std::filesystem::path(argv[1])/"native");compact.native=native.native;compact.overlay=afw_compact_shader::LongPath(std::filesystem::path(argv[1])/"overlay");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};bool warp=std::string(argv[2])=="warp";Check(warp||std::string(argv[2])=="hardware","device choice");
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");
    Ptr<ID3D11InfoQueue> q;HR(d.As(&q),"debug queue");unsigned pairs=0,gpu=0;Features(d.Get(),c.Get(),native,compact,pairs,gpu);WorkViews(d.Get(),c.Get(),compact,gpu);
    c->ClearState();c->Flush();for(UINT64 i=0;i<q->GetNumStoredMessages();++i){SIZE_T n=0;q->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto msg=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(q->GetMessage(i,msg,&n),"debug message");if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<msg->pDescription<<"\n";throw std::runtime_error("D3D warning");}}
    std::cout<<"COMPACT FEATURES PASS device="<<argv[2]<<" featurePairs="<<pairs<<" gpuDispatches="<<gpu<<" gpuRasterDraws=30 nativeBytecodeUnchanged=1 resourcesABI=1 sourceEffectsRetained=1 absentPartnerRejected=1 actualViewMipExtents=1 reflectedThreadGroups=1 physicalEyes=2 noD3DWarnings=1 liveReady=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
