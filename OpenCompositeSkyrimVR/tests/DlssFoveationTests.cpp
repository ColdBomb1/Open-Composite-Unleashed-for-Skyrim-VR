#include "DlssTestSupport.h"
#include "../OpenOVR/Compositor/DlssUpscaler.h"
#include <DirectXPackedVector.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <vector>
#include <array>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <chrono>
#include <thread>
#include <cstring>
using Microsoft::WRL::ComPtr;
using namespace dlss_foveation;
static void Require(bool v,const char* msg){if(!v)throw std::runtime_error(msg);}
static void Check(HRESULT h){Require(SUCCEEDED(h),"D3D11 operation failed");}
static ComPtr<ID3D11Texture2D> Texture(ID3D11Device* d,unsigned w,unsigned h,DXGI_FORMAT f,const void* data,unsigned stride){
    D3D11_TEXTURE2D_DESC t{};t.Width=w;t.Height=h;t.Format=f;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
    t.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    D3D11_SUBRESOURCE_DATA initial{data,stride,0};ComPtr<ID3D11Texture2D> out;
    Check(d->CreateTexture2D(&t,data?&initial:nullptr,&out));return out;
}
static std::vector<uint8_t> Read(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* t,unsigned bpp=4){
    D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;Check(d->CreateTexture2D(&desc,nullptr,&staging));c->CopyResource(staging.Get(),t);
    D3D11_MAPPED_SUBRESOURCE m{};Check(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m));
    std::vector<uint8_t> result(size_t(desc.Width)*desc.Height*bpp);
    for(unsigned y=0;y<desc.Height;++y)memcpy(result.data()+size_t(y)*desc.Width*bpp,(uint8_t*)m.pData+y*m.RowPitch,desc.Width*bpp);
    c->Unmap(staging.Get(),0);return result;
}
static void Geometry(){
    Settings s;s.enabled=true;
    for(auto dims:{std::array<unsigned,4>{2114,2114,3644,3644},{641,393,1105,677},{257,169,443,291}}){
        auto p=MakePlan(dims[0],dims[1],dims[2],dims[3],s);Require(p.active,"crop not active");
        Require(p.x+p.rw<=p.fullRW && p.y+p.rh<=p.fullRH,"crop out of bounds");
        Require(p.x<=.15*p.fullRW && p.y<=.15*p.fullRH,"crop excludes feather");
        Require(p.x+p.rw>=.85*p.fullRW && p.y+p.rh>=.85*p.fullRH,"crop excludes far feather");
        Require(p.ow>=p.rw && p.oh>=p.rh,"crop downscales");
    }
    s.centerScale=1;Require(!MakePlan(2114,2114,3644,3644,s).active,"full center must bypass crop");
    s.centerScale=NAN;Require(!MakePlan(2114,2114,3644,3644,s).active,"NaN did not fall back");
    std::cout<<"PASS geometry, odd resolutions, feather support, invalid/full-center fallback\n";
}
static void ShaderTests(ID3D11Device* d,ID3D11DeviceContext* c){
    Settings s;s.enabled=true;s.peripheralAA=0;auto p=MakePlan(257,169,443,291,s);Resources r;
    std::vector<uint8_t> full(p.fullRW*p.fullRH*4),center(p.ow*p.oh*4);
    auto ramp=[](double x){return uint8_t(std::clamp(std::lround(255*x),0l,255l));};
    for(unsigned y=0;y<p.fullRH;++y)for(unsigned x=0;x<p.fullRW;++x){auto* v=&full[(y*p.fullRW+x)*4];v[0]=ramp((x+.5)/p.fullRW);v[1]=ramp((y+.5)/p.fullRH);v[3]=255;}
    for(unsigned y=0;y<p.oh;++y)for(unsigned x=0;x<p.ow;++x){auto* v=&center[(y*p.ow+x)*4];v[0]=ramp((p.x+(x+.5)*p.rw/p.ow)/p.fullRW);v[1]=ramp((p.y+(y+.5)*p.rh/p.oh)/p.fullRH);v[3]=255;}
    auto color=Texture(d,p.fullRW,p.fullRH,DXGI_FORMAT_R8G8B8A8_UNORM,full.data(),p.fullRW*4);
    auto central=Texture(d,p.ow,p.oh,DXGI_FORMAT_R8G8B8A8_UNORM,center.data(),p.ow*4);
    Require(r.Compose(d,c,0,p,s,0,0,color.Get(),central.Get()),"compose failed");
    auto bytes=Read(d,c,r.Output(0));
    for(unsigned y=0;y<p.fullOH;++y)for(unsigned x=0;x<p.fullOW;++x){
        auto* v=&bytes[(y*p.fullOW+x)*4];
        Require(std::abs(int(v[0])-int(ramp((x+.5)/p.fullOW)))<=2,"crop x affine mismatch");
        Require(std::abs(int(v[1])-int(ramp((y+.5)/p.fullOH)))<=2,"crop y affine mismatch");
    }
    // A steeper peripheral ramp makes the subpixel jitter direction observable.
    for(unsigned y=0;y<p.fullRH;++y)for(unsigned x=0;x<p.fullRW;++x)full[(y*p.fullRW+x)*4]=uint8_t((x%32)*8);
    c->UpdateSubresource(color.Get(),0,nullptr,full.data(),p.fullRW*4,0);
    Require(r.Compose(d,c,0,p,s,.4f,-.3f,color.Get(),central.Get()),"jitter compose failed");
    auto jittered=Read(d,c,r.Output(0));
    for(unsigned x=2;x<p.fullOW-2;++x){
        double input=(x+.5)*p.fullRW/p.fullOW+.4-.5;unsigned i=unsigned(input);double f=input-i;
        if(i%32==31)continue;
        auto want=int(std::lround((i%32)*8*(1-f)+((i+1)%32)*8*f));
        Require(std::abs(int(jittered[x*4])-want)<=1,"periphery jitter correction sign/phase");
    }
    // Full-eye UV motion must be resampled at the crop's own output lattice.
    std::vector<uint16_t> mv(p.fullOW*p.fullOH*2);
    for(unsigned y=0;y<p.fullOH;++y)for(unsigned x=0;x<p.fullOW;++x){auto n=(y*p.fullOW+x)*2;mv[n]=DirectX::PackedVector::XMConvertFloatToHalf(float(x)/p.fullOW);mv[n+1]=DirectX::PackedVector::XMConvertFloatToHalf(float(y)/p.fullOH);}
    auto motion=Texture(d,p.fullOW,p.fullOH,DXGI_FORMAT_R16G16_FLOAT,mv.data(),p.fullOW*4);
    Require(r.CropMotion(d,c,p,motion.Get()),"motion remap failed");auto remapped=Read(d,c,r.Motion());
    for(unsigned y=0;y<p.oh;++y)for(unsigned x=0;x<p.ow;++x){
        unsigned sx=unsigned((p.x+(x+.5)*p.rw/p.ow)/p.fullRW*p.fullOW),sy=unsigned((p.y+(y+.5)*p.rh/p.oh)/p.fullRH*p.fullOH);
        auto* got=reinterpret_cast<const uint16_t*>(remapped.data())+(y*p.ow+x)*2;
        Require(got[0]==mv[(sy*p.fullOW+sx)*2] && got[1]==mv[(sy*p.fullOW+sx)*2+1],"high-resolution motion lattice mismatch");
    }
    auto leftBefore=Read(d,c,r.Output(0));
    Require(r.Compose(d,c,1,p,s,0,0,color.Get(),central.Get()),"right compose failed");
    Require(leftBefore==Read(d,c,r.Output(0)),"right eye overwrote left output");
    // Poison compute bindings and verify all touched slots are restored.
    ComPtr<ID3D11ShaderResourceView> srv;Check(d->CreateShaderResourceView(motion.Get(),nullptr,&srv));
    auto* binding=srv.Get();c->CSSetShaderResources(2,1,&binding);
    Require(r.Compose(d,c,0,p,s,0,0,color.Get(),central.Get()),"state compose failed");
    ID3D11ShaderResourceView* after=nullptr;c->CSGetShaderResources(2,1,&after);Require(after==binding,"CS SRV state leaked");if(after)after->Release();
    ID3D11ShaderResourceView* empty=nullptr;c->CSSetShaderResources(2,1,&empty);
    std::cout<<"PASS GPU affine alignment, jitter removal, motion lattice, stereo output ownership, CS bindings\n";
}
static void QualityTests(ID3D11Device* d,ID3D11DeviceContext* c){
    Settings s;s.enabled=true;s.peripheralAA=0;
    const auto p=MakePlan(257,169,443,291,s);Resources r;
    const auto wave=[](double x){return uint8_t(std::lround(128+90*std::sin(x*6.283185307179586)));};
    std::vector<uint8_t> input(p.fullRW*p.fullRH*4,255),crop(p.ow*p.oh*4,255);
    // Analytic output-resolution detail, independent of the interpolation
    // implementation. The former smooth-ramp test could not detect this loss.
    for(unsigned y=0;y<p.oh;++y)for(unsigned x=0;x<p.ow;++x){
        double fx=(p.x+(x+.5)*p.rw/p.ow)*p.fullOW/p.fullRW;
        double fy=(p.y+(y+.5)*p.rh/p.oh)*p.fullOH/p.fullRH;
        auto* v=&crop[(y*p.ow+x)*4];v[0]=wave(fx*.20);v[1]=wave(fy*.20);v[2]=wave((fx+fy)*.13);
    }
    auto color=Texture(d,p.fullRW,p.fullRH,DXGI_FORMAT_R8G8B8A8_UNORM,input.data(),p.fullRW*4);
    auto center=Texture(d,p.ow,p.oh,DXGI_FORMAT_R8G8B8A8_UNORM,crop.data(),p.ow*4);
    s.sharpCenter=false;Require(r.Compose(d,c,0,p,s,0,0,color.Get(),center.Get()),"linear quality compose");auto linear=Read(d,c,r.Output(0));
    s.sharpCenter=true;Require(r.Compose(d,c,0,p,s,0,0,color.Get(),center.Get()),"cubic quality compose");auto sharp=Read(d,c,r.Output(0));
    double oldError=0,newError=0;unsigned count=0;
    for(unsigned y=p.fullOH*3/10;y<p.fullOH*7/10;++y)for(unsigned x=p.fullOW*3/10;x<p.fullOW*7/10;++x){
        const int expected[]{wave((x+.5)*.20),wave((y+.5)*.20),wave((x+y+1)*.13)};
        for(unsigned ch=0;ch<3;++ch){auto i=(y*p.fullOW+x)*4+ch;oldError+=std::pow(int(linear[i])-expected[ch],2);newError+=std::pow(int(sharp[i])-expected[ch],2);++count;}
    }
    std::cout<<"PASS center detail analytic RMSE linear="<<std::sqrt(oldError/count)<<" cubic="<<std::sqrt(newError/count)<<"/255\n";
    Require(newError<oldError*.40,"center resampling did not retain high-frequency contrast");
    // At coincident input/output sample centers the center filter is identity,
    // even on a one-pixel checker. Spatial AA must never reach this region.
    Plan exact{128,128,128,128,0,0,128,128,128,128,true};
    std::vector<uint8_t> checker(128*128*4);
    for(unsigned y=0;y<128;++y)for(unsigned x=0;x<128;++x){auto* v=&checker[(y*128+x)*4];v[0]=v[1]=v[2]=((x+y)&1)?220:35;v[3]=uint8_t(x*2);}
    auto exactColor=Texture(d,128,128,DXGI_FORMAT_R8G8B8A8_UNORM,checker.data(),128*4);
    s.peripheralAA=1;Require(r.Compose(d,c,0,exact,s,0,0,exactColor.Get(),exactColor.Get()),"identity compose");auto identity=Read(d,c,r.Output(0));
    for(unsigned y=48;y<80;++y)for(unsigned x=48;x<80;++x)for(unsigned ch=0;ch<4;++ch){auto i=(y*128+x)*4+ch;Require(identity[i]==checker[i],"cubic identity/AA isolation/alpha failed");}
    // A stationary, finely striped signal is rasterized at twelve jitter phases.
    // Measure residual frame-to-frame variance after de-jittering in the outer
    // image. This tests temporal shimmer reduction without any stored history.
    std::vector<double> sum[2],squared[2];for(int mode=0;mode<2;++mode){sum[mode].resize(p.fullOW*4);squared[mode].resize(p.fullOW*4);}
    for(unsigned frame=0;frame<12;++frame){float jx,jy;DlssUpscaler::GetJitterOffset(&jx,&jy,frame,12);
        for(unsigned y=0;y<p.fullRH;++y)for(unsigned x=0;x<p.fullRW;++x){auto* v=&input[(y*p.fullRW+x)*4];v[0]=v[1]=v[2]=wave((x+.5-jx)*.43);v[3]=255;}
        c->UpdateSubresource(color.Get(),0,nullptr,input.data(),p.fullRW*4,0);
        std::vector<uint8_t> output[2];
        for(unsigned mode=0;mode<2;++mode){s.peripheralAA=mode?.75f:0;
            Require(r.Compose(d,c,0,p,s,jx,jy,color.Get(),center.Get()),"AA shimmer compose");output[mode]=Read(d,c,r.Output(0));
            for(unsigned y=4;y<8;++y)for(unsigned x=8;x<p.fullOW-8;++x){auto i=(y-4)*p.fullOW+x;double value=output[mode][(y*p.fullOW+x)*4];sum[mode][i]+=value;squared[mode][i]+=value*value;}
        }
        for(unsigned y=p.fullOH*3/10;y<p.fullOH*7/10;++y)for(unsigned x=p.fullOW*3/10;x<p.fullOW*7/10;++x)for(unsigned ch=0;ch<4;++ch){auto i=(y*p.fullOW+x)*4+ch;Require(output[0][i]==output[1][i],"peripheral AA changed center");}
    }
    double variance[2]{};for(unsigned mode=0;mode<2;++mode)for(size_t i=0;i<sum[mode].size();++i)variance[mode]+=squared[mode][i]/12-std::pow(sum[mode][i]/12,2);
    Require(variance[1]<variance[0]*.65,"spatial AA did not reduce outer temporal variance");
    std::cout<<"PASS outer jitter variance ratio="<<variance[1]/variance[0]<<"; center untouched, no history, checker identity and alpha retained\n";
}
static double GpuTime(ID3D11Device* d,ID3D11DeviceContext* c,const std::function<void()>& run){
    ComPtr<ID3D11Query> disjoint,begin,end;D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};Check(d->CreateQuery(&q,&disjoint));
    q.Query=D3D11_QUERY_TIMESTAMP;Check(d->CreateQuery(&q,&begin));Check(d->CreateQuery(&q,&end));
    c->Begin(disjoint.Get());c->End(begin.Get());run();c->End(end.Get());c->End(disjoint.Get());c->Flush();
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT data{};uint64_t a=0,b=0;
    auto wait=[&](ID3D11Query* query,void* out,unsigned size){auto start=std::chrono::steady_clock::now();while(c->GetData(query,out,size,0)==S_FALSE){Require(std::chrono::steady_clock::now()-start<std::chrono::seconds(30),"GPU timer timeout");std::this_thread::yield();}};
    wait(disjoint.Get(),&data,sizeof(data));wait(begin.Get(),&a,sizeof(a));wait(end.Get(),&b,sizeof(b));
    Require(!data.Disjoint,"GPU clock disjoint");return double(b-a)*1000/data.Frequency;
}
static void TemporalTests(ID3D11Device* d,ID3D11DeviceContext* c){
    Settings s;s.enabled=true;s.peripheralTemporal=true;auto p=MakePlan(192,112,332,194,s);
    Resources temporal,spatial,wrongMotion;
    std::vector<uint8_t> rgba(p.fullRW*p.fullRH*4,255),centerBytes(p.ow*p.oh*4,127);
    std::vector<uint16_t> mv(p.fullRW*p.fullRH*2,0);std::vector<float> z(p.fullRW*p.fullRH,.85f);
    auto color=Texture(d,p.fullRW,p.fullRH,DXGI_FORMAT_R8G8B8A8_UNORM,rgba.data(),p.fullRW*4);
    auto center=Texture(d,p.ow,p.oh,DXGI_FORMAT_R8G8B8A8_UNORM,centerBytes.data(),p.ow*4);
    auto motion=Texture(d,p.fullRW,p.fullRH,DXGI_FORMAT_R16G16_FLOAT,mv.data(),p.fullRW*4);
    auto zeroMotion=Texture(d,p.fullRW,p.fullRH,DXGI_FORMAT_R16G16_FLOAT,mv.data(),p.fullRW*4);
    auto depth=Texture(d,p.fullRW,p.fullRH,DXGI_FORMAT_R32_FLOAT,z.data(),p.fullRW*4);
    std::vector<uint8_t> noPlayer(p.fullRW*p.fullRH,0),noUI(p.fullRW*p.fullRH*4,0);
    for(size_t i=0;i<noPlayer.size();++i)noUI[i*4+3]=255;
    auto player=Texture(d,p.fullRW,p.fullRH,DXGI_FORMAT_R8_UINT,noPlayer.data(),p.fullRW);
    auto ui=Texture(d,p.fullRW,p.fullRH,DXGI_FORMAT_R8G8B8A8_UNORM,noUI.data(),p.fullRW*4);
    ExclusionInputs clearExclusions{player.Get(),ui.Get()};
    auto upload=[&](){c->UpdateSubresource(color.Get(),0,nullptr,rgba.data(),p.fullRW*4,0);c->UpdateSubresource(depth.Get(),0,nullptr,z.data(),p.fullRW*4,0);};
    auto resolve=[&](Resources& r,int eye,float jx,float jy,bool reset,ID3D11Texture2D* vectors,bool inverted=false){
        Require(r.ResolvePeriphery(d,c,eye,p,s,jx,jy,color.Get(),vectors,depth.Get(),float(p.fullRW),float(p.fullRH),1000.f/90,reset,inverted,1,&clearExclusions),"temporal resolve failed");
        Require(r.TemporalValid(eye),"missing peripheral history");
        Require(r.Compose(d,c,eye,p,s,jx,jy,color.Get(),center.Get()),"temporal compose failed");
        return Read(d,c,r.Output(eye));
    };
    // Thin alpha-tested coverage alternates between dark foliage and bright
    // background as jitter changes, including alternating foreground/sky depth.
    std::vector<double> sum[2],sq[2];for(unsigned k=0;k<2;++k){sum[k].resize(p.fullOW*4);sq[k].resize(p.fullOW*4);}
    for(unsigned frame=0;frame<48;++frame){float jx,jy;DlssUpscaler::GetJitterOffset(&jx,&jy,frame%16,16);
        for(unsigned y=0;y<p.fullRH;++y)for(unsigned x=0;x<p.fullRW;++x){auto i=y*p.fullRW+x;
            bool leaf=std::sin((x+.5-jx)*.43*6.283185307)> .5;
            rgba[i*4]=leaf?25:220;rgba[i*4+1]=50;rgba[i*4+2]=20;rgba[i*4+3]=173;z[i]=leaf?.85f:1.f;}
        upload();auto accumulated=resolve(temporal,0,jx,jy,frame==0,motion.Get());
        Require(spatial.Compose(d,c,0,p,s,jx,jy,color.Get(),center.Get()),"spatial reference compose");auto raw=Read(d,c,spatial.Output(0));
        for(unsigned y=p.fullOH*4/10;y<p.fullOH*6/10;++y)for(unsigned x=p.fullOW*4/10;x<p.fullOW*6/10;++x)for(unsigned ch=0;ch<4;++ch){auto i=(y*p.fullOW+x)*4+ch;Require(accumulated[i]==raw[i],"temporal filter modified DLSS center");}
        if(frame>=16)for(unsigned y=4;y<8;++y)for(unsigned x=8;x<p.fullOW-8;++x){size_t i=(y-4)*p.fullOW+x,at=(y*p.fullOW+x)*4;
            for(unsigned k=0;k<2;++k){double value=k?accumulated[at]:raw[at];sum[k][i]+=value;sq[k][i]+=value*value;}
            Require(accumulated[at+3]==173,"temporal depth leaked into opacity");
        }
    }
    double variance[2]{},meanDelta=0,mean[2]{};unsigned n=0;
    for(unsigned y=0;y<4;++y)for(unsigned x=8;x<p.fullOW-8;++x){auto i=y*p.fullOW+x;
        for(unsigned k=0;k<2;++k){variance[k]+=sq[k][i]/32-std::pow(sum[k][i]/32,2);mean[k]+=sum[k][i]/32;}
        meanDelta+=std::abs(sum[0][i]-sum[1][i])/32;++n;
    }
    std::cout<<"TEMPORAL stationary foliage variance ratio="<<variance[1]/variance[0]<<" mean pixel delta="<<meanDelta/n<<"/255 means="<<mean[0]/n<<","<<mean[1]/n<<"\n";
    Require(variance[1]<variance[0]*.5,"temporal foliage coverage is not steadier than spatial AA");
    Require(std::abs(mean[1]-mean[0])/n<5,"temporal filter biased mean foliage coverage");
    // Independent eye colors and hard scene resets, with the same shared scratch
    // input textures used in native stereo submission.
    auto fill=[&](uint8_t red,uint8_t blue,float depthValue){for(size_t i=0;i<z.size();++i){rgba[i*4]=red;rgba[i*4+1]=50;rgba[i*4+2]=blue;rgba[i*4+3]=173;z[i]=depthValue;}upload();};
    fill(20,220,.85f);auto right=resolve(temporal,1,0,0,true,motion.Get());
    auto leftBefore=Read(d,c,temporal.Output(0));right=resolve(temporal,1,0,0,false,motion.Get());
    Require(leftBefore==Read(d,c,temporal.Output(0)),"right temporal pass overwrote left output");
    Require(right[4*8]<22&&right[4*8+2]>218,"right eye temporal history contains left color");
    auto reset=resolve(temporal,0,0,0,true,motion.Get());Require(reset[4*8]<22&&reset[4*8+2]>218,"scene reset retained previous color");
    fill(220,20,.1f);auto occlusion=resolve(temporal,0,0,0,false,motion.Get());
    Require(occlusion[4*8]>185&&occlusion[4*8+2]<55,"major depth change retained excessive history");
    temporal.DisableTemporal(0);Require(!temporal.TemporalValid(0),"disable retained validity");
    auto reenable=resolve(temporal,0,0,0,false,motion.Get());Require(reenable[4*8]>218,"re-enable did not seed current color");
    fill(20,220,.85f);temporal.InvalidateTemporal(0);reset=resolve(temporal,0,0,0,false,motion.Get());Require(reset[4*8]<22,"invalidated history reused");
    // Large/offscreen and NaN motion must not clamp-wrap old image content.
    for(auto value:{10.f,NAN}){for(size_t i=0;i<mv.size();++i)mv[i]=DirectX::PackedVector::XMConvertFloatToHalf(value);
        c->UpdateSubresource(motion.Get(),0,nullptr,mv.data(),p.fullRW*4,0);fill(220,20,.85f);
        auto rejected=resolve(temporal,0,0,0,false,motion.Get());Require(rejected[4*8]>218&&rejected[4*8+2]<22,"invalid/offscreen MV retained history");fill(20,220,.85f);resolve(temporal,0,0,0,true,zeroMotion.Get());
    }
    // A moving smooth signal isolates the MV sign/units and double-jitter errors.
    for(unsigned i=0;i<p.fullRW*p.fullRH;++i){mv[i*2]=DirectX::PackedVector::XMConvertFloatToHalf(-.75f/p.fullRW);mv[i*2+1]=DirectX::PackedVector::XMConvertFloatToHalf(.25f/p.fullRH);}
    c->UpdateSubresource(motion.Get(),0,nullptr,mv.data(),p.fullRW*4,0);
    double correctError=0,wrongError=0;
    for(unsigned frame=0;frame<32;++frame){float jx,jy;DlssUpscaler::GetJitterOffset(&jx,&jy,frame%16,16);
        for(unsigned y=0;y<p.fullRH;++y)for(unsigned x=0;x<p.fullRW;++x){auto i=y*p.fullRW+x;
            double phase=(x+.5-jx-frame*.75)*.04+(y+.5-jy+frame*.25)*.02;
            rgba[i*4]=uint8_t(std::lround(128+80*std::sin(phase*6.283185307)));rgba[i*4+1]=50;rgba[i*4+2]=20;z[i]=.85f;}
        upload();auto correct=resolve(temporal,0,jx,jy,frame==0,motion.Get());auto wrong=resolve(wrongMotion,0,jx,jy,frame==0,zeroMotion.Get());
        if(frame>=16)for(unsigned y=5;y<9;++y)for(unsigned x=32;x<p.fullOW-32;++x){
            double px=(x+.5)*p.fullRW/p.fullOW-frame*.75,py=(y+.5)*p.fullRH/p.fullOH+frame*.25;
            double expected=128+80*std::sin((px*.04+py*.02)*6.283185307);auto at=(y*p.fullOW+x)*4;
            correctError+=std::pow(correct[at]-expected,2);wrongError+=std::pow(wrong[at]-expected,2);
        }
    }
    std::cout<<"TEMPORAL moving signal error ratio correct/zero-MV="<<correctError/wrongError<<"\n";
    Require(correctError<wrongError*.35,"motion reprojection did not follow moving content");
    // Moving subpixel coverage: sample along the known world-space trajectory
    // so genuine image motion is not counted as flicker. Background has zero
    // motion while foliage moves, exercising tight foreground MV selection.
    auto sample=[&](const std::vector<uint8_t>& image,double x,double y){
        int ix=int(std::floor(x)),iy=int(std::floor(y));double fx=x-ix,fy=y-iy;
        auto at=[&](int xx,int yy){return double(image[(yy*p.fullOW+xx)*4]);};
        return (at(ix,iy)*(1-fx)+at(ix+1,iy)*fx)*(1-fy)+(at(ix,iy+1)*(1-fx)+at(ix+1,iy+1)*fx)*fy;
    };
    // The third case is a sampled shadow pattern on one moving receiver:
    // dark/light pixels share depth AND ground motion, without foliage geometry.
    for(unsigned scene=0;scene<3;++scene){
        const bool sky=scene==0,shadow=scene==2;
        double trackedSum[2][64]{},trackedSquared[2][64]{};
        for(unsigned frame=0;frame<48;++frame){float jx,jy;DlssUpscaler::GetJitterOffset(&jx,&jy,frame%16,16);
            for(unsigned y=0;y<p.fullRH;++y)for(unsigned x=0;x<p.fullRW;++x){auto i=y*p.fullRW+x;
                bool leaf=std::sin((x+.5-jx-frame*.37)*.43*6.283185307)>.5;
                rgba[i*4]=leaf?25:220;rgba[i*4+1]=50;rgba[i*4+2]=20;z[i]=shadow?.98f:(leaf?.85f:(sky?1.f:.98f));
                mv[i*2]=DirectX::PackedVector::XMConvertFloatToHalf((leaf||shadow)?-.37f/p.fullRW:0);mv[i*2+1]=0;
            }
            upload();c->UpdateSubresource(motion.Get(),0,nullptr,mv.data(),p.fullRW*4,0);
            auto a=resolve(temporal,0,jx,jy,frame==0,motion.Get());
            Require(spatial.Compose(d,c,0,p,s,jx,jy,color.Get(),center.Get()),"moving foliage spatial reference");auto b=Read(d,c,spatial.Output(0));
            if(frame>=16)for(unsigned i=0;i<64;++i){double x=(20+i*1.7+frame*.37)*p.fullOW/p.fullRW-.5;
                double values[]{sample(b,x,9.5),sample(a,x,9.5)};
                for(unsigned k=0;k<2;++k){trackedSum[k][i]+=values[k];trackedSquared[k][i]+=values[k]*values[k];}
            }
        }
        double v[2]{},m[2]{};for(unsigned k=0;k<2;++k)for(unsigned i=0;i<64;++i){v[k]+=trackedSquared[k][i]/32-std::pow(trackedSum[k][i]/32,2);m[k]+=trackedSum[k][i]/32/64;}
        std::cout<<"TEMPORAL "<<(shadow?"shadow on moving receiver":sky?"moving foliage against sky":"moving foliage against finite background")<<" tracked variance ratio="<<v[1]/v[0]<<" means="<<m[0]<<","<<m[1]<<"\n";
        Require(v[1]<v[0]*.5,"moving foliage did not become more stable");
        Require(std::abs(m[1]-m[0])<10,"moving foliage coverage biased");
    }
    // Revealed background is deliberately allowed a soft wake, but it must
    // converge and cannot leave persistent residue when foreground disappears.
    fill(20,220,.1f);resolve(temporal,0,0,0,true,zeroMotion.Get());fill(220,20,1.f);
    std::vector<uint8_t> cleared;for(int i=0;i<24;++i)cleared=resolve(temporal,0,0,0,false,zeroMotion.Get());
    Require(cleared[4*8]>212&&cleared[4*8+2]<28,"revealed background failed to converge");
    // Frame-rate-normalized blending preserves the same history half-life.
    auto decay=[&](float dt,int frames){Resources r;fill(20,220,.85f);resolve(r,0,0,0,true,zeroMotion.Get());fill(220,20,.85f);
        for(int i=0;i<frames;++i)Require(r.ResolvePeriphery(d,c,0,p,s,0,0,color.Get(),zeroMotion.Get(),depth.Get(),float(p.fullRW),float(p.fullRH),dt,false,false),"decay resolve");
        Require(r.Compose(d,c,0,p,s,0,0,color.Get(),center.Get()),"decay compose");return Read(d,c,r.Output(0))[4*8];};
    auto slow=decay(1000.f/45,6),fast=decay(1000.f/90,12);
    Require(std::abs(int(slow)-int(fast))<3,"peripheral decay changes excessively with frame rate");
    // Exposure change and crop geometry change must reseed even if NGX caller
    // has not explicitly requested a scene reset.
    fill(20,220,.85f);resolve(temporal,0,0,0,true,zeroMotion.Get());fill(220,20,.85f);
    Require(temporal.ResolvePeriphery(d,c,0,p,s,0,0,color.Get(),zeroMotion.Get(),depth.Get(),float(p.fullRW),float(p.fullRH),11.1f,false,false,2.f),"exposure resolve");
    Require(temporal.Compose(d,c,0,p,s,0,0,color.Get(),center.Get()),"exposure compose");Require(Read(d,c,temporal.Output(0))[4*8]>218,"exposure change retained history");
    // Reversed-Z uses the same conservative surface-change rule.
    fill(20,220,.15f);resolve(temporal,0,0,0,true,zeroMotion.Get(),true);
    fill(220,20,.9f);auto reversed=resolve(temporal,0,0,0,false,zeroMotion.Get(),true);Require(reversed[4*8]>185,"reversed-Z disocclusion failed");
    // New SRV/UAV slots must be restored just like the original compose slots.
    ComPtr<ID3D11ShaderResourceView> savedDepth,savedColor;
    Check(d->CreateShaderResourceView(depth.Get(),nullptr,&savedDepth));Check(d->CreateShaderResourceView(center.Get(),nullptr,&savedColor));
    auto scratch=Texture(d,8,8,DXGI_FORMAT_R16G16B16A16_FLOAT,nullptr,0);ComPtr<ID3D11UnorderedAccessView> savedUav;
    Check(d->CreateUnorderedAccessView(scratch.Get(),nullptr,&savedUav));
    ID3D11ShaderResourceView* views[]{savedDepth.Get(),savedColor.Get()};auto* uav=savedUav.Get();
    c->CSSetShaderResources(3,2,views);c->CSSetUnorderedAccessViews(2,1,&uav,nullptr);
    resolve(temporal,0,0,0,true,zeroMotion.Get());
    ID3D11ShaderResourceView* after[2]{};ID3D11UnorderedAccessView* afterUav=nullptr;
    c->CSGetShaderResources(3,2,after);c->CSGetUnorderedAccessViews(2,1,&afterUav);
    Require(after[0]==views[0]&&after[1]==views[1]&&afterUav==uav,"temporal CS bindings leaked");
    for(auto* v:after)if(v)v->Release();if(afterUav)afterUav->Release();
    ID3D11ShaderResourceView* empty[2]{};ID3D11UnorderedAccessView* noUav=nullptr;c->CSSetShaderResources(3,2,empty);c->CSSetUnorderedAccessViews(2,1,&noUav,nullptr);
    // Resize the history allocation and seed a different color without an
    // explicit reset. Neither the old dimensions nor old eye contents survive.
    auto resizedPlan=MakePlan(128,96,256,192,s);std::vector<uint8_t> green(128*96*4,255);std::vector<float> smallDepth(128*96,.85f);std::vector<uint32_t> smallMv(128*96);
    for(size_t i=0;i<128*96;++i){green[i*4]=20;green[i*4+1]=220;green[i*4+2]=20;}
    auto smallColor=Texture(d,128,96,DXGI_FORMAT_R8G8B8A8_UNORM,green.data(),128*4);
    auto smallZ=Texture(d,128,96,DXGI_FORMAT_R32_FLOAT,smallDepth.data(),128*4);
    auto smallMotion=Texture(d,128,96,DXGI_FORMAT_R16G16_FLOAT,smallMv.data(),128*4);
    std::vector<uint8_t> smallCentral(resizedPlan.ow*resizedPlan.oh*4,127);
    auto smallCenter=Texture(d,resizedPlan.ow,resizedPlan.oh,DXGI_FORMAT_R8G8B8A8_UNORM,smallCentral.data(),resizedPlan.ow*4);
    Require(temporal.ResolvePeriphery(d,c,0,resizedPlan,s,0,0,smallColor.Get(),smallMotion.Get(),smallZ.Get(),128,96,11.1f,false,false),"resized temporal resolve");
    Require(temporal.Compose(d,c,0,resizedPlan,s,0,0,smallColor.Get(),smallCenter.Get()),"resized temporal compose");auto resized=Read(d,c,temporal.Output(0));
    Require(resized[4*8]<22&&resized[4*8+1]>218,"resize reused old history");
    std::cout<<"PASS peripheral temporal coverage, MV sign/scale, jitter, center isolation, stereo, alpha, reset/disable/invalidation, offscreen/NaN MV, depth rejection, revealed-background convergence, frame-rate decay and exposure reset\n";
}
static void ExclusionTests(ID3D11Device* d,ID3D11DeviceContext* c){
    Settings s;s.enabled=true;s.peripheralTemporal=true;auto p=MakePlan(192,112,332,194,s);
    Resources guarded,unguarded;
    std::vector<uint8_t> rgba(192*112*4,200),centerBytes(p.ow*p.oh*4,200),mask(384*112,0),overlay(384*112*4,0);
    std::vector<uint16_t> mv(192*112*2,0);std::vector<float> z(192*112,.85f);
    for(unsigned i=0;i<192*112;++i){mv[i*2]=DirectX::PackedVector::XMConvertFloatToHalf(-7.5f/192);rgba[i*4+3]=255;}
    auto color=Texture(d,192,112,DXGI_FORMAT_R8G8B8A8_UNORM,rgba.data(),192*4);
    auto center=Texture(d,p.ow,p.oh,DXGI_FORMAT_R8G8B8A8_UNORM,centerBytes.data(),p.ow*4);
    auto motion=Texture(d,192,112,DXGI_FORMAT_R16G16_FLOAT,mv.data(),192*4);
    auto depth=Texture(d,192,112,DXGI_FORMAT_R32_FLOAT,z.data(),192*4);
    auto player=Texture(d,384,112,DXGI_FORMAT_R8_UINT,mask.data(),384);
    auto ui=Texture(d,384,112,DXGI_FORMAT_R8G8B8A8_UNORM,overlay.data(),384*4);
    ExclusionInputs exclusions{player.Get(),ui.Get()};
    auto frame=[&](unsigned step){
        std::fill(rgba.begin(),rgba.end(),200);std::fill(mask.begin(),mask.end(),0);std::fill(overlay.begin(),overlay.end(),0);
        for(unsigned i=0;i<384*112;++i)overlay[i*4+3]=255;
        for(unsigned i=0;i<192*112;++i)rgba[i*4+3]=255;
        if(step<2)for(unsigned y=3;y<13;++y)for(unsigned x=0;x<192;++x){
            bool hand=x>=16+step*28&&x<29+step*28;
            bool hud=x>=92+step*27&&x<105+step*27;
            if(hand||hud){auto i=y*192+x;rgba[i*4]=20;rgba[i*4+1]=hud?230:40;rgba[i*4+2]=hand?230:40;}
            mask[y*384+x]=hand;
            if(hud){auto i=(y*384+x)*4;overlay[i]=10;overlay[i+1]=130;overlay[i+2]=10;overlay[i+3]=100;}
        }
        c->UpdateSubresource(color.Get(),0,nullptr,rgba.data(),192*4,0);
        c->UpdateSubresource(player.Get(),0,nullptr,mask.data(),384,0);
        c->UpdateSubresource(ui.Get(),0,nullptr,overlay.data(),384*4,0);
    };
    auto dispatch=[&](Resources& r,bool guard,unsigned eye,bool reset){
        Require(r.ResolvePeriphery(d,c,eye,p,s,0,0,color.Get(),motion.Get(),depth.Get(),192,112,11.1f,reset,false,1,guard?&exclusions:nullptr),"protected resolve");
        Require(r.Compose(d,c,eye,p,s,0,0,color.Get(),center.Get()),"protected compose");return Read(d,c,r.Output(eye));
    };
    frame(0);dispatch(guarded,true,0,true);dispatch(unguarded,false,0,true);
    frame(1);auto a=dispatch(guarded,true,0,false),b=dispatch(unguarded,false,0,false);
    // Old positions shifted by deliberately WRONG background motion. All four
    // history interpolation taps must be excluded, including mixed marker/depth.
    double guardedWake=0,oldWake=0;
    for(unsigned y=8;y<18;++y)for(unsigned x=0;x<p.fullOW;++x){double inputX=(x+.5)*192/p.fullOW;
        if((inputX>24&&inputX<35)||(inputX>100&&inputX<111)){auto i=(y*p.fullOW+x)*4;guardedWake+=std::abs(200-int(a[i]));oldWake+=std::abs(200-int(b[i]));}
    }
    Require(guardedWake<=1 && oldWake>1000,"protected previous coverage did not eliminate hand/UI wake");
    // Once both disappear, none of their old protected pixels may survive.
    frame(2);auto cleared=dispatch(guarded,true,0,false);
    for(unsigned y=6;y<23;++y)for(unsigned x=16;x<p.fullOW-16;++x){auto i=(y*p.fullOW+x)*4;Require(std::abs(200-int(cleared[i]))<=1,"departed hand/UI residue survived");}
    // Left-eye coverage must not reject right-eye history. Change the right-eye
    // scene color without reset: retained history proves that no mask leaked.
    frame(0);exclusions.playerX=exclusions.uiX=192;dispatch(guarded,true,1,true);
    frame(2);auto right=dispatch(guarded,true,1,false);
    Require(right[(12*p.fullOW+45)*4]<190,"left-eye masks leaked into right eye");
    // Poison newly touched t5/t6 and verify restoration.
    ComPtr<ID3D11ShaderResourceView> playerView,uiView;Check(d->CreateShaderResourceView(player.Get(),nullptr,&playerView));Check(d->CreateShaderResourceView(ui.Get(),nullptr,&uiView));
    ID3D11ShaderResourceView* bindings[]{playerView.Get(),uiView.Get()};c->CSSetShaderResources(5,2,bindings);
    dispatch(guarded,true,1,false);ID3D11ShaderResourceView* restored[2]{};c->CSGetShaderResources(5,2,restored);
    Require(restored[0]==bindings[0]&&restored[1]==bindings[1],"exclusion SRV bindings leaked");for(auto* v:restored)if(v)v->Release();ID3D11ShaderResourceView* empty[2]{};c->CSSetShaderResources(5,2,empty);
    std::cout<<"PASS current and previous hand/UI exclusion, fractional wrong-motion wake rejection, disappearance, stereo mask offsets, CS bindings; wake error "<<oldWake<<" -> "<<guardedWake<<"\n";
}
static void MovingScene(ID3D11Device* d,ID3D11DeviceContext* c,bool moving){
    // Full-eye and cropped features see the same moving, jittered source. A
    // broad spatial ramp detects ignored subrect offsets/incorrect magnification;
    // thin dark lines add high-frequency content and a finite depth boundary.
    constexpr unsigned w=641,h=393,ow=1105,oh=677;
    std::vector<uint8_t> rgba(w*2*h*4);std::vector<uint16_t> mv(w*h*2);std::vector<float> z(w*h,.85f);
    for(unsigned i=0;i<w*h;++i){mv[i*2]=DirectX::PackedVector::XMConvertFloatToHalf(moving?-.75f/w:0);mv[i*2+1]=DirectX::PackedVector::XMConvertFloatToHalf(moving?.25f/h:0);}
    auto color=Texture(d,w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr,0);
    auto motion=Texture(d,w,h,DXGI_FORMAT_R16G16_FLOAT,mv.data(),w*4);
    auto depth=Texture(d,w,h,DXGI_FORMAT_R32_FLOAT,z.data(),w*4);
    DlssUpscaler full,cropped,linear;Require(full.Initialize(d)&&cropped.Initialize(d)&&linear.Initialize(d),"scene NGX init failed");
    DlssUpscaler::DispatchParams p{};D3D11_BOX box{0,0,0,w,h,1};p.color=color.Get();p.colorSourceRegion=&box;p.motionVectors=motion.Get();p.depth=depth.Get();
    p.renderWidth=w;p.renderHeight=h;p.outputWidth=ow;p.outputHeight=oh;p.deltaTimeMs=11.1f;p.preExposure=1;p.mvScaleX=w;p.mvScaleY=h;
    p.resolveMotionAtOutputResolution=true;p.outputMotionSkyExtension=true;p.outputMotionSkyRadius=12;
    double error=0,oldDetailError=0,newDetailError=0;uint64_t samples=0,detailSamples=0;int worst=0;
    for(unsigned frame=0;frame<24;++frame){
        DlssUpscaler::GetJitterOffset(&p.jitterX,&p.jitterY,frame,24);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
            const double sx=x+.5-p.jitterX-(moving?frame*.75:0),sy=y+.5-p.jitterY+(moving?frame*.25:0);
            const bool line=std::fmod(std::abs(sx+sy*.31),37.0)<1.2;
            for(unsigned eye=0;eye<2;++eye){auto* v=&rgba[(y*w*2+eye*w+x)*4];
                v[0]=uint8_t(std::clamp(35+sx/w*170,0.,255.));v[1]=uint8_t(std::clamp(35+sy/h*170,0.,255.));
                v[2]=line?25:(eye?195:95);v[3]=255;}
        }
        c->UpdateSubresource(color.Get(),0,nullptr,rgba.data(),w*8,0);
        for(unsigned eye=0;eye<2;++eye){
            box.left=eye*w;box.right=(eye+1)*w;p.foveation.enabled=false;Require(full.Dispatch(eye,c,p),"full moving dispatch");
            p.foveation.enabled=true;p.foveation.sharpCenter=true;Require(cropped.Dispatch(eye,c,p)&&cropped.LastFoveationActive(eye),"cropped moving dispatch");
            p.foveation.sharpCenter=false;Require(linear.Dispatch(eye,c,p),"linear crop dispatch");
            if(frame>=12){auto a=Read(d,c,full.GetOutputDX11(eye)),b=Read(d,c,cropped.GetOutputDX11(eye)),l=Read(d,c,linear.GetOutputDX11(eye));
                for(unsigned yy=oh*3/10;yy<oh*7/10;++yy)for(unsigned xx=ow*3/10;xx<ow*7/10;++xx){
                    for(unsigned ch=0;ch<2;++ch){auto at=(yy*ow+xx)*4+ch;int delta=std::abs(int(a[at])-int(b[at]));error+=delta;++samples;worst=std::max(worst,delta);}
                    auto at=(yy*ow+xx)*4+2;oldDetailError+=std::pow(int(a[at])-int(l[at]),2);newDetailError+=std::pow(int(a[at])-int(b[at]),2);++detailSamples;
                }
            }
        }
    }
    const double mean=error/samples;
    Require(mean<2.0 && worst<16,"moving crop magnification/phase differs from full-eye reference");
    Require(newDetailError<oldDetailError*1.1,"cubic center worsened thin-line agreement with full-eye DLSS");
    std::cout<<"PASS "<<(moving?"moving":"stationary")<<" jittered NGX center alignment: RGB ramp meanAbs="<<mean<<" max="<<worst<<"/255 across "<<samples<<" channel samples; thin-line RMSE vs full-eye linear="<<std::sqrt(oldDetailError/detailSamples)<<" cubic="<<std::sqrt(newDetailError/detailSamples)<<", both eyes\n";
}
static void SdkTests(ID3D11Device* d,ID3D11DeviceContext* c,bool benchmark,bool textured){
    const unsigned w=benchmark?2114:641,h=benchmark?2114:393,ow=benchmark?3644:1105,oh=benchmark?3644:677;
    std::vector<uint8_t> rgba(w*2*h*4);std::vector<uint32_t> mv(w*h);std::vector<float> depths(w*h,.85f);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w*2;++x){auto* p=&rgba[(y*w*2+x)*4];p[0]=x<w?200:20;p[1]=50;p[2]=x<w?20:200;p[3]=255;}
    if(textured)for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        bool foreground=(x+y*3)%19<3||((x/13+y/17)%9==0);depths[y*w+x]=foreground?.95f:1.f;
        for(unsigned eye=0;eye<2;++eye){auto* v=&rgba[(y*w*2+eye*w+x)*4];v[eye?2:0]=foreground?160:230;v[1]=uint8_t(35+(x*7+y*11)%60);}
    }
    auto color=Texture(d,w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,rgba.data(),w*8);
    auto motion=Texture(d,w,h,DXGI_FORMAT_R16G16_FLOAT,mv.data(),w*4);
    auto depth=Texture(d,w,h,DXGI_FORMAT_R32_FLOAT,depths.data(),w*4);
    std::vector<uint8_t> playerBytes(w*2*h,0),uiBytes(w*2*h*4,0);
    for(size_t i=0;i<playerBytes.size();++i)uiBytes[i*4+3]=255;
    auto player=Texture(d,w*2,h,DXGI_FORMAT_R8_UINT,playerBytes.data(),w*2);
    auto ui=Texture(d,w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,uiBytes.data(),w*8);
    auto worldSnapshot=Texture(d,w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr,0);
    auto uiSnapshot=Texture(d,w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr,0);
    DlssUpscaler u;Require(u.Initialize(d),"NGX unavailable");D3D11_BOX box{0,0,0,w,h,1};
    DlssUpscaler::DispatchParams p{};p.color=color.Get();p.colorSourceRegion=&box;p.motionVectors=motion.Get();p.depth=depth.Get();
    p.renderWidth=w;p.renderHeight=h;p.outputWidth=ow;p.outputHeight=oh;p.deltaTimeMs=11.1f;p.preExposure=1;p.mvScaleX=float(w);p.mvScaleY=float(h);
    p.resolveMotionAtOutputResolution=true;p.outputMotionSkyExtension=true;p.outputMotionSkyRadius=12;
    oovr_global_configuration.model=11;oovr_global_configuration.quality=1;oovr_global_configuration.mode=-1;
    auto pair=[&](){
        if(p.peripheralExclusions.player){c->CopyResource(worldSnapshot.Get(),color.Get());c->CopyResource(uiSnapshot.Get(),ui.Get());}
        for(int eye=0;eye<2;++eye){box.left=eye*w;box.right=(eye+1)*w;p.peripheralExclusions.playerX=p.peripheralExclusions.uiX=eye*w;
            Require(u.Dispatch(eye,c,p),"SDK dispatch failed");Require(u.LastFoveationActive(eye)==p.foveation.enabled,"foveation unexpectedly fell back");
            bool protectedReady=!p.peripheralExclusionsRequired||(p.peripheralExclusions.player&&p.peripheralExclusions.ui);
            Require(u.LastPeripheralTemporalActive(eye)==(p.foveation.enabled&&p.foveation.peripheralTemporal&&protectedReady),"peripheral temporal unexpectedly fell back");}};
    p.peripheralExclusions={player.Get(),uiSnapshot.Get()};p.peripheralExclusionsRequired=true;
    p.foveation.enabled=true;p.foveation.peripheralTemporal=true;pair();Require(u.LastDispatchReset(0)&&u.LastDispatchReset(1),"first crop missing reset");
    pair();Require(!u.LastDispatchReset(0)&&!u.LastDispatchReset(1),"crop history reset every frame");
    for(int eye=0;eye<2;++eye){auto data=Read(d,c,u.GetOutputDX11(eye));
        D3D11_TEXTURE2D_DESC td{};u.GetOutputDX11(eye)->GetDesc(&td);Require(td.Width==ow&&td.Height==oh,"public output is cropped");
        for(auto pos:{size_t(0),size_t(oh/2)*ow+ow/2,size_t(oh-1)*ow+ow-1}){
            auto* rgb=&data[pos*4];Require(eye==0?rgb[0]>150&&rgb[2]<65:rgb[2]>150&&rgb[0]<65,"stereo crop leaked color");}
    }
    if(!benchmark){
        p.peripheralExclusions={};pair();Require(!u.LastPeripheralTemporalActive(0)&&u.LastFoveationActive(0),"missing coverage did not retain spatial foveation");
        p.peripheralExclusions={player.Get(),uiSnapshot.Get()};pair();Require(u.LastPeripheralTemporalActive(0),"fresh coverage did not restore temporal periphery");
        p.foveation.peripheralTemporal=false;pair();Require(!u.LastPeripheralTemporalActive(0),"temporal disable failed");
        p.foveation.peripheralTemporal=true;pair();Require(u.LastPeripheralTemporalActive(0),"temporal re-enable failed");
        u.InvalidateHistory(0);Require(!u.LastPeripheralTemporalActive(0)&&u.LastPeripheralTemporalActive(1),"eye-specific invalidation failed");pair();Require(u.LastDispatchReset(0),"invalidated frame did not reset");
        p.foveation.centerScale=.5f;pair();Require(u.LastDispatchReset(0),"crop resize retained history");pair();Require(!u.LastDispatchReset(0),"resized history not stable");
        p.foveation.enabled=false;pair();Require(u.LastDispatchReset(0),"full-eye transition missing reset");pair();Require(!u.LastDispatchReset(0),"full-eye history unstable");
        p.foveation.enabled=true;p.captureTemporalAFW=true;p.resolveMotionAtOutputResolution=false;p.outputMotionSkyExtension=false;
        Require(u.Dispatch(0,c,p)&&!u.LastFoveationActive(0),"AFW did not retain full-eye path");p.captureTemporalAFW=false;
        Require(u.DispatchWarp(0,c,p),"warp full-eye path failed");
        p.foveation.centerScale=.6f;p.resolveMotionAtOutputResolution=true;p.outputMotionSkyExtension=true;pair();
        p.color=nullptr;Require(!u.Dispatch(0,c,p)&&!u.GetOutputDX11(0),"failed frame exposed stale output");p.color=color.Get();p.foveation.enabled=false;pair();
        std::cout<<"PASS real NGX K/Balanced: cropped stereo, stable history, transitions, AFW/ASW exclusion, failure output invalidation\n";
    }else{
        auto measure=[&](bool enabled){p.foveation.enabled=enabled;for(int i=0;i<8;++i)pair();return GpuTime(d,c,[&](){for(int i=0;i<24;++i)pair();})/24;};
        // Rotate order and take medians to reduce warmup/clock drift bias.
        std::array<double,5> times[5];
        for(int round=0;round<5;++round)for(int k=0;k<5;++k){int mode=(round+k)%5;
            p.foveation.sharpCenter=mode>=2;p.foveation.peripheralAA=mode>=2?.75f:0;p.foveation.peripheralTemporal=mode>=3;
            p.peripheralExclusions=mode==4?ExclusionInputs{player.Get(),uiSnapshot.Get()}:ExclusionInputs{};p.peripheralExclusionsRequired=mode==4;
            times[mode][round]=measure(mode!=0);
        }
        for(auto& t:times)std::sort(t.begin(),t.end());
        double full=times[0][2],original=times[1][2],foveated=times[2][2];auto crop=MakePlan(w,h,ow,oh,Settings{true});
        std::cout<<"TIMING K/Balanced full stereo="<<full<<" ms original foveated="<<original<<" ms quality foveated="<<foveated<<" ms peripheral temporal="<<times[3][2]<<" ms protected temporal="<<times[4][2]<<" ms crop="<<crop.rw<<"x"<<crop.rh<<" -> "<<crop.ow<<"x"<<crop.oh<<" SDK pixel ratio="<<double(crop.ow)*crop.oh/(ow*oh)<<" (synthetic "<<(textured?"textured foliage/sky":"solid foreground")<<", includes full foliage prep, NGX, motion remap, compose, protected UI boundary copies; excludes game player-mask collection)\n";
    }
}
int main(int argc,char** argv){try{
    Geometry();ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL fl;
    Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&fl,&c));
    ShaderTests(d.Get(),c.Get());QualityTests(d.Get(),c.Get());TemporalTests(d.Get(),c.Get());ExclusionTests(d.Get(),c.Get());SdkTests(d.Get(),c.Get(),argc>1,argc>1&&std::strcmp(argv[1],"--benchmark-textured")==0);if(argc==1){MovingScene(d.Get(),c.Get(),true);MovingScene(d.Get(),c.Get(),false);}
    ComPtr<ID3D11InfoQueue> queue;if(SUCCEEDED(d.As(&queue))){for(UINT64 i=0;i<queue->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> mem(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(mem.data());queue->GetMessage(i,m,&n);Require(m->Severity!=D3D11_MESSAGE_SEVERITY_ERROR&&m->Severity!=D3D11_MESSAGE_SEVERITY_CORRUPTION,m->pDescription);}}
    std::cout<<"PASS zero D3D11 debug errors\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
