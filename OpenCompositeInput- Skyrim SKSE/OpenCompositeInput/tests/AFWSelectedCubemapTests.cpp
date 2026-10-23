#include "AFWCompactFeatureFixture.h"
#include "../src/AFWSelectedCubemap.h"
#include "../src/AFWComputeReadObserver.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static const char* NativeHash="9c68dcf864675b3e806504dcd324d9c727720e1bd06e01395581fb7d90f76712";
static bool fakeReflections=false;
static void Replace(std::string& text,const std::string& from,const std::string& to){
    auto at=text.find(from);Check(at!=std::string::npos&&text.find(from,at+from.size())==std::string::npos,"unique source edit");text.replace(at,from.size(),to);
}
static Ptr<ID3DBlob> Build(Includes& inc,const std::string& source){
    const D3D_SHADER_MACRO defs[]={{"FAKEREFLECTIONS",""},{"VR",""},{"COMPUTESHADER",""},{"WINPC",""},{"DX11",""},{nullptr,nullptr}};
    Ptr<ID3DBlob> code,error;auto hr=D3DCompile(source.data(),source.size(),"DynamicCubemaps/UpdateCubemapCS.hlsl",defs+(fakeReflections?0:1),&inc,"main","cs_5_0",34818,0,&code,&error);
    if(FAILED(hr)&&error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());HR(hr,"compile exact cubemap recipe");return code;
}
static Texture Cube(ID3D11Device* d){
    Texture t;D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=16;td.MipLevels=1;td.ArraySize=6;td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;td.BindFlags=D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE;
    HR(d->CreateTexture2D(&td,nullptr,&t.texture),"cube allocation");Ptr<ID3D11UnorderedAccessView> view;
    HR(d->CreateUnorderedAccessView(t.texture.Get(),nullptr,&view),"cube UAV");t.uavs.push_back(view);return t;
}
static std::vector<F4> CubeRead(ID3D11Device* d,ID3D11DeviceContext* c,Texture& t){
    D3D11_TEXTURE2D_DESC td{};t.texture->GetDesc(&td);td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging),"cube staging");c->CopyResource(staging.Get(),t.texture.Get());
    std::vector<F4> pixels(td.Width*td.Height*6);
    for(UINT face=0;face<6;++face){D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),face,D3D11_MAP_READ,0,&m),"cube read");
        for(UINT row=0;row<td.Height;++row)memcpy(pixels.data()+(face*td.Height+row)*td.Width,static_cast<const char*>(m.pData)+row*m.RowPitch,td.Width*sizeof(F4));c->Unmap(staging.Get(),face);}
    return pixels;
}
using Observer=afw_probe::BasicComputeReadObserver<struct CubemapTest>;
static afw_compact_trial::SelectedCubemap* adapter;
static std::array<ID3D11Texture2D*,2> expected,compact;
static UINT currentEye;
static bool replaced=false;
static Observer::Ownership Own(ID3D11DeviceContext* c,const afw_probe::ObservedDispatch& call){
    replaced=!call.indirect&&adapter->Execute(c,currentEye,call.x,call.y,call.z,expected,compact,NativeHash);
    return replaced?Observer::Ownership::Owned:Observer::Ownership::Native;
}
int main(int argc,char** argv)try{
    Check(argc==4||argc==5,"hardware|warp native-source-root output-directory [fake]");
    fakeReflections=argc==5;Check(!fakeReflections||std::string(argv[4])=="fake","variant name");
    if(fakeReflections)NativeHash="1fd22f88129db96fa9eff56ac8ce776d7b1e1af5833dc461854a3021a77ca564";const auto out=std::filesystem::path(argv[3]);std::filesystem::create_directories(out);
    Includes inc;inc.native=argv[2];const auto source=Read(inc.native/"DynamicCubemaps/UpdateCubemapCS.hlsl");
    auto native=Build(inc,source);afw_compact_shader::Digest digest{};
    Check(afw_compact_shader::Hash(Bytes(native.Get()),digest)&&afw_compact_shader::Hex(digest)==NativeHash,"exact installed native bytecode reproduced");
    std::array<Ptr<ID3DBlob>,2> selected,reference;std::array<afw_compact_shader::Bytes,2> binary;
    JSON programs=JSON::array();
    for(UINT eye=0;eye<2;++eye){
        auto one=source;Replace(one,"for (uint eyeIndex = 0; eyeIndex < 2; eyeIndex++)", "for (uint eyeIndex = "+std::to_string(eye)+"; eyeIndex < "+std::to_string(eye+1)+"; eyeIndex++)");
        auto nativeEye=one;
        Replace(nativeEye,"eyeUV = Stereo::ConvertToStereoUV(eyeUV, eyeIndex);",
            "uint inputW,inputH; ColorTexture.GetDimensions(inputW,inputH); eyeUV=clamp(eyeUV,float2(1.0/inputW,0.5/inputH),1.0-float2(1.0/inputW,0.5/inputH)); eyeUV = Stereo::ConvertToStereoUV(eyeUV, eyeIndex);");
        reference[eye]=Build(inc,nativeEye);
        Replace(one,"eyeUV = Stereo::ConvertToStereoUV(eyeUV, eyeIndex);","// AFW compact input retains the selected physical camera's mono UV.");
        selected[eye]=Build(inc,one);binary[eye].assign(Bytes(selected[eye].Get()).begin(),Bytes(selected[eye].Get()).end());
        afw_compact_shader::Digest hash{};Check(afw_compact_shader::Hash(binary[eye],hash),"variant hash");
        const auto path=out/("cubemap-eye"+std::to_string(eye)+".bin");std::ofstream file(path,std::ios::binary);file.write(reinterpret_cast<const char*>(binary[eye].data()),binary[eye].size());
        programs.push_back({{"path",std::filesystem::absolute(path).generic_string()},{"sha256",afw_compact_shader::Hex(hash)}});
    }
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    afw_compact_trial::SelectedCubemap owner;owner.Configure(NativeHash,binary);adapter=&owner;
    // Keep a second entry present to exercise exact bank selection. Unknown or
    // omitted identities must not accidentally dispatch the first variant.
    const std::string other(64,'f');owner.Add(other,binary);
    Check(owner.Matches(NativeHash)&&owner.Matches(other)&&!owner.Matches(std::string(64,'e')), "bank identity selection");
    Check(Observer::AttachProfiler(c.Get(),+[](ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){},+[](ID3D11DeviceContext*,const afw_probe::ObservedDispatch&){}),"dispatch observer");
    const UINT w=64,h=32;std::vector<F4> colors(w*h),depths(w*h,F4{.55f,0,0,0});
    for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)colors[y*w+x]=x<w/2?F4{.25f+float(x)/128,.1f,.2f,1}:F4{.1f,.6f+float(x-w/2)/128,.7f,1};
    auto color=Tex(d.Get(),w,h,1,&colors),depth=Tex(d.Get(),w,h,1,&depths);
    expected={depth.texture.Get(),color.texture.Get()};JSON cases=JSON::array();
    for(UINT eye=0;eye<2;++eye)for(UINT flags:{0u,1u,2u,3u}){
        std::vector<F4> halfColor(w/2*h),halfDepth(w/2*h);
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w/2;++x){halfColor[y*w/2+x]=colors[y*w+x+eye*w/2];halfDepth[y*w/2+x]=depths[y*w+x+eye*w/2];}
        auto cc=Tex(d.Get(),w/2,h,1,&halfColor),cd=Tex(d.Get(),w/2,h,1,&halfDepth);compact={cd.texture.Get(),cc.texture.Get()};currentEye=eye;
        std::array<Texture,3> control{Cube(d.Get()),Cube(d.Get()),Cube(d.Get())},actual{Cube(d.Get()),Cube(d.Get()),Cube(d.Get())};
        auto bind=[&](ID3DBlob* code,std::array<Texture,3>& outputs){
            c->ClearState();auto cb=Defaults(code,w,h);cb.Set("CaptureFlags",&flags,sizeof(flags));
            // Different eye cameras detect accidentally selecting camera zero.
            std::array<float,32> matrices{};for(UINT e=0;e<2;++e)for(UINT k=0;k<4;++k)matrices[e*16+k*5]=1;
            matrices[16]=.75f;cb.Set("CameraView",matrices.data(),sizeof(matrices));cb.Set("CameraViewProjInverse",matrices.data(),sizeof(matrices));cb.Bind(d.Get(),c.Get());
            for(UINT e=0;e<2;++e){matrices[e*16+12]=.13f;matrices[e*16+13]=.23f;matrices[e*16+14]=-1;matrices[e*16+15]=0;}cb.Set("CameraProj",matrices.data(),sizeof(matrices));cb.Bind(d.Get(),c.Get());
            D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
            Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"sampler");auto* s=sampler.Get();c->CSSetSamplers(0,1,&s);
            ID3D11ShaderResourceView* inputs[]{depth.srv.Get(),color.srv.Get()};c->CSSetShaderResources(0,2,inputs);
            std::array<ID3D11UnorderedAccessView*,3> views{};const float seed[4]{.12f,.23f,.34f,.5f};for(UINT i=0;i<3;++i){views[i]=outputs[i].uavs[0].Get();c->ClearUnorderedAccessViewFloat(views[i],seed);}c->CSSetUnorderedAccessViews(0,3,views.data(),nullptr);
            Ptr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader),"CS");c->CSSetShader(shader.Get(),nullptr,0);
        };
        Observer::DetachOwner();bind(reference[eye].Get(),control);c->Dispatch(2,2,6);
        bind(native.Get(),actual);Ptr<ID3D11ComputeShader> before;c->CSGetShader(&before,nullptr,nullptr);
        Check(Observer::AttachOwner(c.Get(),Own),"attach actual replacement");c->Dispatch(2,2,6);Check(replaced,"native original suppressed");
        Ptr<ID3D11ComputeShader> after;c->CSGetShader(&after,nullptr,nullptr);Check(before==after,"shader restored");
        Ptr<ID3D11ShaderResourceView> restored;c->CSGetShaderResources(1,1,&restored);Check(restored==color.srv,"input restored");
        c->ClearState();double maxError=0;size_t changed=0;
        for(UINT i=0;i<3;++i){auto a=CubeRead(d.Get(),c.Get(),actual[i]),b=CubeRead(d.Get(),c.Get(),control[i]);
            for(size_t j=0;j<a.size();++j){if(std::abs(b[j].x-.12f)>.001f)++changed;for(UINT k=0;k<4;++k){float av=reinterpret_cast<float*>(&a[j])[k],bv=reinterpret_cast<float*>(&b[j])[k];Check(std::isfinite(av)&&std::isfinite(bv),"finite cube");maxError=std::max(maxError,double(std::abs(av-bv)));}}}
        if(maxError>=3e-4)std::cerr<<"eye="<<eye<<" flags="<<flags<<" maxError="<<maxError<<'\n';
        Check(changed>0&&maxError<3e-4,"selected compact matches selected native reference, no double update");
        cases.push_back({{"eye",eye},{"flags",flags},{"maxError",maxError},{"changed",changed}});
        // Invalid geometry is a pre-dispatch rejection, not a partly written cube.
        bind(native.Get(),actual);auto count=owner.Calls();Check(!owner.Execute(c.Get(),eye,1,2,6,expected,compact,NativeHash)&&owner.Calls()==count,"bad dispatch rejected before issue");
        Check(!owner.Execute(c.Get(),eye,2,2,6,expected,compact)&&owner.Calls()==count,"ambiguous bank rejected before issue");
        Check(!owner.Execute(c.Get(),eye,2,2,6,expected,compact,std::string(64,'e'))&&owner.Calls()==count,"unknown variant rejected before issue");
        auto invalid=compact;invalid[0]=expected[0];Check(!owner.Execute(c.Get(),eye,2,2,6,expected,invalid,NativeHash)&&owner.Calls()==count,"native input cannot masquerade as private");
    }
    Observer::DetachOwner();c->ClearState();Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug queue");UINT warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,m,&n);if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(warnings==0,"D3D debug clean");JSON result={{"passed",true},{"debugWarnings",warnings},{"nativeSHA256",NativeHash},{"programs",programs},{"cases",cases},{"actualReplacementDispatches",owner.Calls()}};
    std::ofstream(out/(std::string(argv[1])+".json"))<<result.dump(2);std::cout<<result.dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
