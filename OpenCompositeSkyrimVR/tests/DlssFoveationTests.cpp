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
    Settings s;s.enabled=true;auto p=MakePlan(257,169,443,291,s);Resources r;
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
static double GpuTime(ID3D11Device* d,ID3D11DeviceContext* c,const std::function<void()>& run){
    ComPtr<ID3D11Query> disjoint,begin,end;D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};Check(d->CreateQuery(&q,&disjoint));
    q.Query=D3D11_QUERY_TIMESTAMP;Check(d->CreateQuery(&q,&begin));Check(d->CreateQuery(&q,&end));
    c->Begin(disjoint.Get());c->End(begin.Get());run();c->End(end.Get());c->End(disjoint.Get());c->Flush();
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT data{};uint64_t a=0,b=0;
    auto wait=[&](ID3D11Query* query,void* out,unsigned size){auto start=std::chrono::steady_clock::now();while(c->GetData(query,out,size,0)==S_FALSE){Require(std::chrono::steady_clock::now()-start<std::chrono::seconds(30),"GPU timer timeout");std::this_thread::yield();}};
    wait(disjoint.Get(),&data,sizeof(data));wait(begin.Get(),&a,sizeof(a));wait(end.Get(),&b,sizeof(b));
    Require(!data.Disjoint,"GPU clock disjoint");return double(b-a)*1000/data.Frequency;
}
static void MovingScene(ID3D11Device* d,ID3D11DeviceContext* c){
    // Full-eye and cropped features see the same moving, jittered source. A
    // broad spatial ramp detects ignored subrect offsets/incorrect magnification;
    // thin dark lines add high-frequency content and a finite depth boundary.
    constexpr unsigned w=641,h=393,ow=1105,oh=677;
    std::vector<uint8_t> rgba(w*2*h*4);std::vector<uint16_t> mv(w*h*2);std::vector<float> z(w*h,.85f);
    for(unsigned i=0;i<w*h;++i){mv[i*2]=DirectX::PackedVector::XMConvertFloatToHalf(-.75f/w);mv[i*2+1]=DirectX::PackedVector::XMConvertFloatToHalf(.25f/h);}
    auto color=Texture(d,w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,nullptr,0);
    auto motion=Texture(d,w,h,DXGI_FORMAT_R16G16_FLOAT,mv.data(),w*4);
    auto depth=Texture(d,w,h,DXGI_FORMAT_R32_FLOAT,z.data(),w*4);
    DlssUpscaler full,cropped;Require(full.Initialize(d)&&cropped.Initialize(d),"moving scene NGX init failed");
    DlssUpscaler::DispatchParams p{};D3D11_BOX box{0,0,0,w,h,1};p.color=color.Get();p.colorSourceRegion=&box;p.motionVectors=motion.Get();p.depth=depth.Get();
    p.renderWidth=w;p.renderHeight=h;p.outputWidth=ow;p.outputHeight=oh;p.deltaTimeMs=11.1f;p.preExposure=1;p.mvScaleX=w;p.mvScaleY=h;
    p.resolveMotionAtOutputResolution=true;p.outputMotionSkyExtension=true;p.outputMotionSkyRadius=12;
    double error=0;uint64_t samples=0;int worst=0;
    for(unsigned frame=0;frame<24;++frame){
        DlssUpscaler::GetJitterOffset(&p.jitterX,&p.jitterY,frame,24);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
            const double sx=x+.5-p.jitterX-frame*.75,sy=y+.5-p.jitterY+frame*.25;
            const bool line=std::fmod(std::abs(sx+sy*.31),37.0)<1.2;
            for(unsigned eye=0;eye<2;++eye){auto* v=&rgba[(y*w*2+eye*w+x)*4];
                v[0]=uint8_t(std::clamp(35+sx/w*170,0.,255.));v[1]=uint8_t(std::clamp(35+sy/h*170,0.,255.));
                v[2]=line?25:(eye?195:95);v[3]=255;}
        }
        c->UpdateSubresource(color.Get(),0,nullptr,rgba.data(),w*8,0);
        for(unsigned eye=0;eye<2;++eye){
            box.left=eye*w;box.right=(eye+1)*w;p.foveation.enabled=false;Require(full.Dispatch(eye,c,p),"full moving dispatch");
            p.foveation.enabled=true;Require(cropped.Dispatch(eye,c,p)&&cropped.LastFoveationActive(eye),"cropped moving dispatch");
            if(frame>=12){auto a=Read(d,c,full.GetOutputDX11(eye)),b=Read(d,c,cropped.GetOutputDX11(eye));
                for(unsigned yy=oh*3/10;yy<oh*7/10;++yy)for(unsigned xx=ow*3/10;xx<ow*7/10;++xx)for(unsigned ch=0;ch<2;++ch){
                    auto at=(yy*ow+xx)*4+ch;int delta=std::abs(int(a[at])-int(b[at]));error+=delta;++samples;worst=std::max(worst,delta);}
            }
        }
    }
    const double mean=error/samples;
    Require(mean<2.0 && worst<16,"moving crop magnification/phase differs from full-eye reference");
    std::cout<<"PASS moving jittered NGX center alignment: RGB ramp meanAbs="<<mean<<" max="<<worst<<"/255 across "<<samples<<" channel samples; thin-line scene, both eyes\n";
}
static void SdkTests(ID3D11Device* d,ID3D11DeviceContext* c,bool benchmark){
    const unsigned w=benchmark?2114:641,h=benchmark?2114:393,ow=benchmark?3644:1105,oh=benchmark?3644:677;
    std::vector<uint8_t> rgba(w*2*h*4);std::vector<uint32_t> mv(w*h);std::vector<float> depths(w*h,.85f);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w*2;++x){auto* p=&rgba[(y*w*2+x)*4];p[0]=x<w?200:20;p[1]=50;p[2]=x<w?20:200;p[3]=255;}
    auto color=Texture(d,w*2,h,DXGI_FORMAT_R8G8B8A8_UNORM,rgba.data(),w*8);
    auto motion=Texture(d,w,h,DXGI_FORMAT_R16G16_FLOAT,mv.data(),w*4);
    auto depth=Texture(d,w,h,DXGI_FORMAT_R32_FLOAT,depths.data(),w*4);
    DlssUpscaler u;Require(u.Initialize(d),"NGX unavailable");D3D11_BOX box{0,0,0,w,h,1};
    DlssUpscaler::DispatchParams p{};p.color=color.Get();p.colorSourceRegion=&box;p.motionVectors=motion.Get();p.depth=depth.Get();
    p.renderWidth=w;p.renderHeight=h;p.outputWidth=ow;p.outputHeight=oh;p.deltaTimeMs=11.1f;p.preExposure=1;p.mvScaleX=float(w);p.mvScaleY=float(h);
    p.resolveMotionAtOutputResolution=true;p.outputMotionSkyExtension=true;p.outputMotionSkyRadius=12;
    oovr_global_configuration.model=11;oovr_global_configuration.quality=1;oovr_global_configuration.mode=-1;
    auto pair=[&](){for(int eye=0;eye<2;++eye){box.left=eye*w;box.right=(eye+1)*w;Require(u.Dispatch(eye,c,p),"SDK dispatch failed");Require(u.LastFoveationActive(eye)==p.foveation.enabled,"foveation unexpectedly fell back");}};
    p.foveation.enabled=true;pair();Require(u.LastDispatchReset(0)&&u.LastDispatchReset(1),"first crop missing reset");
    pair();Require(!u.LastDispatchReset(0)&&!u.LastDispatchReset(1),"crop history reset every frame");
    for(int eye=0;eye<2;++eye){auto data=Read(d,c,u.GetOutputDX11(eye));
        D3D11_TEXTURE2D_DESC td{};u.GetOutputDX11(eye)->GetDesc(&td);Require(td.Width==ow&&td.Height==oh,"public output is cropped");
        for(auto pos:{size_t(0),size_t(oh/2)*ow+ow/2,size_t(oh-1)*ow+ow-1}){
            auto* rgb=&data[pos*4];Require(eye==0?rgb[0]>150&&rgb[2]<65:rgb[2]>150&&rgb[0]<65,"stereo crop leaked color");}
    }
    if(!benchmark){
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
        double full=measure(false),foveated=measure(true);auto crop=u.LastFoveationPlan(0);
        std::cout<<"TIMING K/Balanced full stereo="<<full<<" ms foveated stereo="<<foveated<<" ms crop="<<crop.rw<<"x"<<crop.rh<<" -> "<<crop.ow<<"x"<<crop.oh<<" SDK pixel ratio="<<double(crop.ow)*crop.oh/(ow*oh)<<" (synthetic scene, includes full foliage prep, NGX, motion remap, compose)\n";
    }
}
int main(int argc,char**){try{
    Geometry();ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL fl;
    Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,&fl,&c));
    ShaderTests(d.Get(),c.Get());SdkTests(d.Get(),c.Get(),argc>1);if(argc==1)MovingScene(d.Get(),c.Get());
    ComPtr<ID3D11InfoQueue> queue;if(SUCCEEDED(d.As(&queue))){for(UINT64 i=0;i<queue->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> mem(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(mem.data());queue->GetMessage(i,m,&n);Require(m->Severity!=D3D11_MESSAGE_SEVERITY_ERROR&&m->Severity!=D3D11_MESSAGE_SEVERITY_CORRUPTION,m->pDescription);}}
    std::cout<<"PASS zero D3D11 debug errors\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
