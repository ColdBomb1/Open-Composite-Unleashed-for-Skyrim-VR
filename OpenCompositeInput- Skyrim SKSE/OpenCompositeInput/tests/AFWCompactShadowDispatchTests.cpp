#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactShadowDispatch.h"
#include "vendor/bend_sss_cpu.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
static Ptr<ID3DBlob> Load(const std::string& path,const std::string& hash){
    auto bytes=Read(path);afw_compact_shader::Digest digest{};
    Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},digest)&&
        afw_compact_shader::Hex(digest)==hash,"prepared bytecode identity");
    Ptr<ID3DBlob> blob;HR(D3DCreateBlob(bytes.size(),&blob),"blob");memcpy(blob->GetBufferPointer(),bytes.data(),bytes.size());return blob;
}
static Texture Depth(ID3D11Device* d,UINT w,UINT h,bool packed,bool terrain){
    Texture t;const UINT width=packed?w*2:w;std::vector<float> data(width*h);
    for(UINT y=0;y<h;++y)for(UINT x=0;x<width;++x){const UINT sx=x%w;
        data[y*width+x]=sx>w/3&&sx<w/2&&y>h/4&&y<3*h/4?.28f:.53f+float((sx+y)%7)*.0005f;}
    D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=terrain?DXGI_FORMAT_R32_FLOAT:DXGI_FORMAT_R24G8_TYPELESS;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint32_t> normalized(data.size());for(size_t i=0;i<data.size();++i)normalized[i]=uint32_t(std::round(data[i]*16777215.f));
    D3D11_SUBRESOURCE_DATA initial{terrain?static_cast<const void*>(data.data()):normalized.data(),width*4,0};
    HR(d->CreateTexture2D(&td,&initial,&t.texture),"actual shadow depth format");
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=terrain?td.Format:DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MipLevels=1;
    HR(d->CreateShaderResourceView(t.texture.Get(),&sd,&t.srv),"actual shadow depth SRV");return t;
}
static std::vector<float> ReadShadow(ID3D11Device* d,ID3D11DeviceContext* c,Texture& t){
    c->ClearState();D3D11_TEXTURE2D_DESC desc{};t.texture->GetDesc(&desc);const UINT w=desc.Width,h=desc.Height;
    desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> copy;HR(d->CreateTexture2D(&desc,nullptr,&copy),"shadow staging");c->CopyResource(copy.Get(),t.texture.Get());
    D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(copy.Get(),0,D3D11_MAP_READ,0,&map),"shadow readback");
    std::vector<float> result(w*h);for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)
        result[y*w+x]=static_cast<const uint8_t*>(map.pData)[y*map.RowPitch+x]/255.f;
    c->Unmap(copy.Get(),0);return result;
}
static void Sweep(ID3D11Device* d,ID3D11DeviceContext* c,ID3DBlob* code,Texture& depth,Texture& target,
    const afw_compact_shadow::Plan& plan){
    Check(plan.valid,"validated dispatch plan");c->ClearState();
    const float white[4]={1,1,1,1};c->ClearUnorderedAccessViewFloat(target.uavs[0].Get(),white);
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_BORDER;
    sd.BorderColor[0]=sd.BorderColor[1]=sd.BorderColor[2]=sd.BorderColor[3]=1;sd.MaxLOD=D3D11_FLOAT32_MAX;sd.MaxAnisotropy=1;
    Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"point border sampler");auto raw=sampler.Get();c->CSSetSamplers(0,1,&raw);
    auto srv=depth.srv.Get();auto uav=target.uavs[0].Get();c->CSSetShaderResources(0,1,&srv);c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
    Ptr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader),"prepared shader");
    c->CSSetShader(shader.Get(),nullptr,0);
    for(uint32_t i=0;i<plan.count;++i){const auto& command=plan.commands[i];Constants cb(code);
        for(auto& b:cb.cbs)if(b.name=="PerFrame"){Check(b.bytes.size()==128,"captured PerFrame ABI");memcpy(b.bytes.data(),command.constants.data(),128);}
        cb.Set("CameraData",F4{100,0,99,100});cb.Bind(d,c);
        c->Dispatch(command.groups[0],command.groups[1],command.groups[2]);
    }
}
int main(int argc,char** argv)try{
    Check(argc==5,"usage hardware|warp shadowJob cameraResults report");bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device selection");auto job=JSON::parse(Read(argv[2]));
    std::vector<JSON> results;std::ifstream input(argv[3]);for(std::string line;std::getline(input,line);)results.push_back(JSON::parse(line));
    std::array<Ptr<ID3DBlob>,2> original,compact;
    for(const auto& r:results){unsigned eye=r["ordinal"];Check(eye<2&&r["native"]["matched"].get<bool>(),"native exact reproduction");
        const auto& p=job["nativePrograms"][eye];original[eye]=Load(p["nativeBytecodeFile"],p["nativeSHA256"]);
        const auto& v=r["variants"][eye];Check(v["compiled"].get<bool>()&&v["compatibleABI"].get<bool>(),"prepared compact ABI");
        compact[eye]=Load(v["bytecodeFile"],v["sha256"]);
    }
    using namespace afw_compact_shadow;
    unsigned witnesses=0,negative=0;
    for(const auto& row:job["cases"]){auto bytes=Read(row["cpuPath"].get<std::string>());Check(bytes.size()==128,"CPU witness size");
        afw_compact_shader::Digest hash{};Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},hash)&&
            afw_compact_shader::Hex(hash)==row["cpuSHA256"].get<std::string>(),"CPU witness identity");
        afw_compact_shadow::Constants cb;memcpy(cb.data(),bytes.data(),128);Viewport v{row["producerViewport"][0],row["producerViewport"][1]};
        std::array<uint32_t,3> groups=row["groups"];
        Check(MatchesNativeCommand(cb,v,groups),"captured native wave tiling reproduced exactly");++witnesses;
        const afw_compact_work::Extent extent{v.width,v.height,0,afw_compact_work::Storage::CompactScene,147};
        auto same=Rebuild(cb,v,v,extent,76);Check(same.valid,"captured compact plan");
        bool found=false;for(unsigned i=0;i<same.count;++i)if(same.commands[i].groups==groups&&same.commands[i].constants==cb)found=true;
        Check(found,"unchanged viewport retains every native constant bit");
        auto bad=cb;Write(bad,32,.5f);Check(!Rebuild(bad,v,v,extent,76).valid,"mismatched producer dimensions rejected");++negative;
        auto stale=extent;stale.generation=0;Check(!Rebuild(cb,v,v,stale,76).valid,"stale allocation rejected");++negative;
        Check(!Rebuild(cb,v,v,extent,75).valid,"undersampled compact shader rejected");++negative;
    }
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"device");Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"queue");
    JSON cases=JSON::array();unsigned pixels=0;
    for(auto size:{Viewport{97,53},Viewport{129,71}})for(unsigned eye=0;eye<2;++eye){
        Check(Selected({147,eye,eye},eye)&&!Selected({147,eye,eye},1-eye),"one physical eye selected");negative+=1;
        auto depth=Depth(d.Get(),size.width,size.height,false,false),packed=Depth(d.Get(),size.width,size.height,true,false);
        auto output=Tex(d.Get(),size.width,size.height,1,nullptr,DXGI_FORMAT_R8_UNORM);
        auto nativeOutput=Tex(d.Get(),size.width*2,size.height,1,nullptr,DXGI_FORMAT_R8_UNORM);
        afw_compact_shadow::Constants cb{};
        float projection[4]={eye?.63f:-.57f,.27f,-.55f,1.f};int vp[2]={int(size.width),int(size.height)},low[2]={0,0},high[2]={vp[0],vp[1]};
        auto reference=Bend::BuildDispatchList(projection,vp,low,high);
        std::array<float,4> light;memcpy(light.data(),reference.LightCoordinate_Shader,sizeof(light));Write(cb,0,light);
        Write(cb,24,1.f);Write(cb,28,0.f);Write(cb,32,std::array<float,2>{1.f/size.width,1.f/size.height});
        Write(cb,40,std::array<float,2>{1,1});Write(cb,48,64u);Write(cb,52,3u);
        Write(cb,96,.01f);Write(cb,100,.02f);Write(cb,104,4.f);Write(cb,112,1u);
        Write(cb,116,64.f/std::sqrt(float(size.width*size.height)/4500000.f));
        Plan native{};native.count=reference.DispatchCount;native.valid=true;
        for(unsigned i=0;i<native.count;++i){native.commands[i].constants=cb;
            for(unsigned j=0;j<3;++j)native.commands[i].groups[j]=reference.Dispatch[i].WaveCount[j];
            Write(native.commands[i].constants,16,std::array<int,2>{reference.Dispatch[i].WaveOffset_Shader[0],reference.Dispatch[i].WaveOffset_Shader[1]});}
        std::vector<float> expected,nativeMin,nativeMax;
        for(unsigned repeat=0;repeat<4;++repeat){Sweep(d.Get(),c.Get(),original[eye].Get(),packed,nativeOutput,native);auto e=ReadShadow(d.Get(),c.Get(),nativeOutput);
            if(!repeat){expected=e;nativeMin=e;nativeMax=e;}else for(size_t i=0;i<e.size();++i){nativeMin[i]=std::min(nativeMin[i],e[i]);nativeMax[i]=std::max(nativeMax[i],e[i]);}}
        for(bool half:{false,true}){auto source=cb;Viewport producer=size;
            if(half){producer.width/=2;auto scaled=light;scaled[0]*=float(producer.width)/size.width;Write(source,0,scaled);
                Write(source,32,std::array<float,2>{1.f/producer.width,1.f/producer.height});Write(source,48,Samples(source,producer));}
            const afw_compact_work::Extent extent{size.width,size.height,0,afw_compact_work::Storage::CompactScene,147};
            auto plan=Rebuild(source,producer,size,extent,76);Check(plan.valid,"compact rebuild");
            Check(Read<uint32_t>(plan.commands[0].constants,48)==64,"intended sample density restored");
            Sweep(d.Get(),c.Get(),compact[eye].Get(),depth,output,plan);auto actual=ReadShadow(d.Get(),c.Get(),output);
            unsigned differences=0,shadowed=0;float sum=0;
            for(unsigned y=0;y<size.height;++y)for(unsigned x=0;x<size.width;++x){auto index=y*size.width*2+x+eye*size.width;float a=actual[y*size.width+x];
                float diff=std::abs(a-expected[index]);sum+=diff;if(a<.99f)++shadowed;
                if(diff>1.01f/255){++differences;float min=1,max=0;
                    for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){int nx=int(x)+dx,ny=int(y)+dy;
                        if(nx<0||ny<0||nx>=int(size.width)||ny>=int(size.height))continue;auto k=ny*size.width*2+nx+eye*size.width;
                        min=std::min(min,nativeMin[k]);max=std::max(max,nativeMax[k]);}
                    Check(a>=min-1.01f/255&&a<=max+1.01f/255,"compact error outside native one-pixel boundary");}
            }
            Check(shadowed>0&&differences<=actual.size()/100&&sum/actual.size()<.002,"shadow image error bounded");pixels+=unsigned(actual.size());
            cases.push_back({{"width",size.width},{"height",size.height},{"eye",eye},{"producerHalvedWidth",half},
                {"dispatches",plan.count},{"differences",differences},{"meanError",sum/actual.size()},{"shadowed",shadowed}});
        }
    }
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> data(size);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());HR(queue->GetMessage(i,m,&size),"message");
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';throw std::runtime_error("D3D warning");}}
    JSON report={{"passed",true},{"device",warp?"warp":"hardware"},{"capturedDispatches",witnesses},{"negativeChecks",negative},
        {"pixelsCompared",pixels},{"cases",cases},{"debugWarnings",0},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[4])<<report.dump(2)<<'\n';std::cout<<report.dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
