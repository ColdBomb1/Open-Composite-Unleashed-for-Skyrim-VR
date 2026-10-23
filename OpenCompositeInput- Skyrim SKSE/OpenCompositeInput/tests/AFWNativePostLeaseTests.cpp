#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactNativePost.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;
using afw_compact_native_post::Program;
using afw_compact_native_post::Pass;
using afw_compact_native_post::Domains;
using afw_compact_native_post::Digest;
static std::vector<uint8_t> FileBytes(const JSON& path){const auto text=Read(afw_compact_shader::LongPath(std::filesystem::path(path.get<std::string>())));
    return {text.begin(),text.end()};}
static Ptr<ID3D11Buffer> Buffer(ID3D11Device* d,std::span<const uint8_t> bytes){
    D3D11_BUFFER_DESC desc{};desc.ByteWidth=UINT(bytes.size());desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    desc.Usage=D3D11_USAGE_DYNAMIC;desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    D3D11_SUBRESOURCE_DATA data{bytes.data()};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&desc,&data,&b),"lease buffer");return b;
}
static void Write(ID3D11DeviceContext* c,ID3D11Buffer* b,std::span<const uint8_t> bytes){D3D11_MAPPED_SUBRESOURCE m{};
    HR(c->Map(b,0,D3D11_MAP_WRITE_DISCARD,0,&m),"fixture observed CPU update");memcpy(m.pData,bytes.data(),bytes.size());c->Unmap(b,0);}
static std::vector<uint8_t> ReadBuffer(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Buffer* b){
    D3D11_BUFFER_DESC desc{};b->GetDesc(&desc);desc.BindFlags=desc.MiscFlags=desc.StructureByteStride=0;
    desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;Ptr<ID3D11Buffer> staging;
    HR(d->CreateBuffer(&desc,nullptr,&staging),"lease readback");c->CopyResource(staging.Get(),b);D3D11_MAPPED_SUBRESOURCE m{};
    HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"lease mapped readback");std::vector<uint8_t> out(desc.ByteWidth);
    memcpy(out.data(),m.pData,out.size());c->Unmap(staging.Get(),0);return out;
}
struct Image {Ptr<ID3D11Texture2D> texture;Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11UnorderedAccessView> uav;UINT w,h;};
static Image Make(ID3D11Device* d,UINT w,UINT h,UINT mip=0){
    Image out{};out.w=w;out.h=h;D3D11_TEXTURE2D_DESC desc{};desc.Width=mip?w*2+1:w;desc.Height=mip?h*2+1:h;
    desc.MipLevels=mip+1;desc.ArraySize=desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_R32_FLOAT;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    HR(d->CreateTexture2D(&desc,nullptr,&out.texture),"lease image");D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=desc.Format;
    srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MostDetailedMip=mip;srv.Texture2D.MipLevels=1;
    HR(d->CreateShaderResourceView(out.texture.Get(),&srv,&out.srv),"lease SRV");D3D11_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format=desc.Format;uav.ViewDimension=D3D11_UAV_DIMENSION_TEXTURE2D;uav.Texture2D.MipSlice=mip;
    HR(d->CreateUnorderedAccessView(out.texture.Get(),&uav,&out.uav),"lease UAV");
    Check(afw_compact_work::Tag(out.texture.Get(),afw_compact_work::Storage::CompactScene,139),"registered fixture image");return out;
}
static std::vector<float> ReadImage(ID3D11Device* d,ID3D11DeviceContext* c,Image& image){
    ID3D11UnorderedAccessView* none=nullptr;c->CSSetUnorderedAccessViews(0,1,&none,nullptr);
    D3D11_TEXTURE2D_DESC desc{};image.texture->GetDesc(&desc);desc.MipLevels=1;desc.BindFlags=0;
    desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&desc,nullptr,&staging),"lease staging image");c->CopyResource(staging.Get(),image.texture.Get());
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"lease pixels");std::vector<float> out(image.w*image.h);
    for(UINT y=0;y<image.h;++y)memcpy(out.data()+size_t(y)*image.w,static_cast<uint8_t*>(m.pData)+y*m.RowPitch,image.w*4);
    c->Unmap(staging.Get(),0);return out;
}
// Independent executable-ABI oracle: explicit fields from disassembly + V138
// uploads. It does not call Recipe or use the adapter's prepared field list.
static std::vector<uint8_t> Expected(std::span<const uint8_t> original,unsigned kind,UINT w,UINT h,UINT first=0){
    std::vector<uint8_t> out(original.begin(),original.end());auto at=out.data()+size_t(first)*16;
    if(kind>=5){const int v[4]{int(w),int(h),int(w-1),int(h-1)};memcpy(at,v,16);}
    else if(kind==2){const UINT v[6]{0,0,w,h,0,0};memcpy(at,v,24);}
    else{const float inverse[2]{1.f/w,1.f/h},limit[2]{1.f-inverse[0],1.f-inverse[1]};memcpy(at,inverse,8);memcpy(at+16,limit,8);}
    return out;
}
static void Bind(ID3D11DeviceContext* c,ID3D11ComputeShader* cs,UINT slot,ID3D11Buffer* cb,Image& source,Image& depth,Image& output){
    c->ClearState();c->CSSetShader(cs,nullptr,0);c->CSSetConstantBuffers(slot,1,&cb);
    ID3D11ShaderResourceView* srvs[]{source.srv.Get(),depth.srv.Get()};c->CSSetShaderResources(0,2,srvs);
    auto uav=output.uav.Get();c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
}
int main(int argc,char** argv)try{
    Check(argc==4,"usage hardware|warp post-upload-jobs result.json");const bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device choice");std::ifstream file(argv[2]);const auto report=JSON::parse(file);
    Check(report["matchedConstantFields"]==true&&report["wholePipelineReady"]==false,"exact sampled upload qualification");
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,&level,&c),"lease device");Ptr<ID3D11DeviceContext1> c1;HR(c.As(&c1),"range context");
    Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"lease debug queue");D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"lease sampler");
    JSON results=JSON::array();size_t verified=0,pixels=0,clampDifferences=0;
    for(const auto& job:report["programs"]){
        const auto code=FileBytes(job["path"]);Digest hash{};Check(afw_compact_shader::Hash(code,hash)&&
            afw_compact_shader::Hex(hash)==job["sha256"].get<std::string>(),"captured native code identity");
        Ptr<ID3D11ComputeShader> cs;HR(d->CreateComputeShader(code.data(),code.size(),nullptr,&cs),"original native post");
        const unsigned kind=job["passKind"],slot=job["slot"];const auto& firstSample=job["samples"][0];
        const UINT w=firstSample["proposedCompactExtent"][0],h=firstSample["proposedCompactExtent"][1];
        auto source=Make(d.Get(),w,h),depth=Make(d.Get(),w,h),out=Make(d.Get(),w,h),reference=Make(d.Get(),w,h);
        auto firstBytes=FileBytes(firstSample["cpuPath"]);auto native=Buffer(d.Get(),firstBytes);
        Program adapter;Check(adapter.Prepare(d.Get(),cs.Get(),code,{hash,Pass(kind)},UINT(firstBytes.size())),"prepared native post lease");
        auto wrongHash=hash;wrongHash[0]^=1;Program wrong;Check(!wrong.Prepare(d.Get(),cs.Get(),code,{wrongHash,Pass(kind)},UINT(firstBytes.size())),"changed code rejected before preparation");
        size_t samples=0,compared=0,badClamp=0;
        for(const auto& sample:job["samples"]){
            const auto bytes=FileBytes(sample["cpuPath"]);Digest uploadHash{};Check(afw_compact_shader::Hash(bytes,uploadHash)&&
                afw_compact_shader::Hex(uploadHash)==sample["cpuSHA256"].get<std::string>(),"exact live upload hash");
            Check(bytes.size()==firstBytes.size(),"prepared upload size stable");const UINT nw=sample["nativeExtent"][0],nh=sample["nativeExtent"][1];
            const Domains domains{{nw,nh},{nw,nh}};Write(c.Get(),native.Get(),bytes);
            for(UINT eye=0;eye<2;++eye){
                Bind(c.Get(),cs.Get(),slot,native.Get(),source,depth,out);afw_compact_work::Dispatch plan;
                Check(adapter.Begin(c.Get(),{139,eye,eye},domains,{native.Get(),0,4096,bytes},plan),"captured bytes -> registered compact views");
                Check(plan.x==sample["proposedGroups"][0]&&plan.y==sample["proposedGroups"][1]&&plan.extent.width==w&&plan.extent.height==h,"qualified output footprint");
                Ptr<ID3D11Buffer> bound;UINT begin=0,count=0;c1->CSGetConstantBuffers1(slot,1,&bound,&begin,&count);
                Check(bound.Get()!=native.Get()&&begin==0&&count==4096,"owned constant binding");
                Check(ReadBuffer(d.Get(),c.Get(),bound.Get())==Expected(bytes,kind,w,h),"all live upload bytes compared including untouched tail");
                afw_compact_work::Dispatch rejected;Check(!adapter.Begin(c.Get(),{139,eye,eye},domains,{native.Get(),0,4096,bytes},rejected),"nested lease rejected");
                adapter.End();bound.Reset();c1->CSGetConstantBuffers1(slot,1,&bound,&begin,&count);
                Check(bound.Get()==native.Get()&&begin==0&&count==4096,"native binding restored");
                Check(ReadBuffer(d.Get(),c.Get(),native.Get())==bytes,"shared engine upload remains unchanged");++verified;
            }
            ++samples;
        }
        // Execute the exact native code at the proposed unchanged per-eye grid,
        // with nonuniform, camera-specific input. Compare every compact pixel
        // to an independently constructed constant binding of that same code.
        const UINT nw=firstSample["nativeExtent"][0],nh=firstSample["nativeExtent"][1];const Domains domains{{nw,nh},{nw,nh}};
        const auto expected=Expected(firstBytes,kind,w,h);auto referenceCB=Buffer(d.Get(),expected);Write(c.Get(),native.Get(),firstBytes);
        const float flatDepth[4]{.25f,.25f,.25f,.25f},sentinel[4]{-1,-1,-1,-1};c->ClearUnorderedAccessViewFloat(depth.uav.Get(),flatDepth);
        for(UINT eye=0;eye<2;++eye){
            std::vector<float> signal(size_t(w)*h);for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)
                signal[size_t(y)*w+x]=x==w-1?.8f+eye*.1f:.2f+eye*.35f+.1f*std::sin(x*.041f)+.06f*std::cos(y*.037f);
            c->ClearState();c->UpdateSubresource(source.texture.Get(),0,nullptr,signal.data(),w*4,0);
            c->ClearUnorderedAccessViewFloat(out.uav.Get(),sentinel);Bind(c.Get(),cs.Get(),slot,native.Get(),source,depth,out);
            auto s=sampler.Get();c->CSSetSamplers(0,1,&s);c->CSSetSamplers(1,1,&s);afw_compact_work::Dispatch plan;
            Check(adapter.Begin(c.Get(),{139,eye,eye},domains,{native.Get(),0,4096,firstBytes},plan),"actual grid GPU lease");
            c->Dispatch(plan.x,plan.y,plan.z);adapter.End();const auto actual=ReadImage(d.Get(),c.Get(),out);
            c->ClearUnorderedAccessViewFloat(reference.uav.Get(),sentinel);Bind(c.Get(),cs.Get(),slot,referenceCB.Get(),source,depth,reference);
            c->CSSetSamplers(0,1,&s);c->CSSetSamplers(1,1,&s);
            c->Dispatch((w+job["outputPixelsPerGroup"][0].get<UINT>()-1)/job["outputPixelsPerGroup"][0].get<UINT>(),
                (h+job["outputPixelsPerGroup"][1].get<UINT>()-1)/job["outputPixelsPerGroup"][1].get<UINT>(),1);
            const auto target=ReadImage(d.Get(),c.Get(),reference);
            for(size_t i=0;i<actual.size();++i){Near(actual[i],target[i],"captured native program / compact lease equality");Check(actual[i]!=-1,"all output pixels written");++compared;}
            if(kind==0||kind==1){auto inverseOnly=firstBytes;memcpy(inverseOnly.data(),expected.data(),8);auto bad=Buffer(d.Get(),inverseOnly);
                Bind(c.Get(),cs.Get(),slot,bad.Get(),source,depth,reference);c->CSSetSamplers(0,1,&s);c->Dispatch(plan.x,plan.y,plan.z);
                const auto stale=ReadImage(d.Get(),c.Get(),reference);for(size_t i=0;i<stale.size();++i)badClamp+=std::abs(stale[i]-target[i])>3e-4f;
                Check(badClamp>0,"inverse-only rewrite demonstrably changes native edge filtering");}
        }
        // Failures leave the original binding intact and produce no valid plan.
        Bind(c.Get(),cs.Get(),slot,native.Get(),source,depth,out);afw_compact_work::Dispatch rejected;
        Check(!adapter.Begin(c.Get(),{140,0,0},domains,{native.Get(),0,4096,firstBytes},rejected)&&!rejected.valid,"stale epoch rejected");
        auto changed=firstBytes;changed[0]^=1;
        Check(!adapter.Begin(c.Get(),{139,0,0},domains,{native.Get(),0,4096,changed},rejected),"unexpected CPU fields rejected");
        Check(!adapter.Begin(c.Get(),{139,0,0},domains,{native.Get(),0,4096,{}},rejected),"unobserved GPU-written upload rejected");
        Ptr<ID3D11Buffer> retained;c->CSGetConstantBuffers(slot,1,&retained);Check(retained.Get()==native.Get(),"rejections preserve original state");
        // A nonzero D3D11.1 range and odd parent mip must work for both cameras.
        auto smallSource=Make(d.Get(),97,53,1),smallDepth=Make(d.Get(),97,53,1),smallOut=Make(d.Get(),97,53,1);
        std::vector<uint8_t> ranged(1024,0x57);memcpy(ranged.data()+256,firstBytes.data(),kind>=5?16:32);
        auto rangeBuffer=Buffer(d.Get(),ranged);Program rangeAdapter;Check(rangeAdapter.Prepare(d.Get(),cs.Get(),code,{hash,Pass(kind)},1024),"prepare ranged CB");
        for(UINT eye=0;eye<2;++eye){Bind(c.Get(),cs.Get(),slot,rangeBuffer.Get(),smallSource,smallDepth,smallOut);
            auto raw=rangeBuffer.Get();UINT first=16,count=16;c1->CSSetConstantBuffers1(slot,1,&raw,&first,&count);afw_compact_work::Dispatch plan;
            Check(rangeAdapter.Begin(c.Get(),{139,eye,eye},domains,{rangeBuffer.Get(),first,count,ranged},plan),"range + odd mip lease");
            Ptr<ID3D11Buffer> bound;UINT a=0,b=0;c1->CSGetConstantBuffers1(slot,1,&bound,&a,&b);
            Check(a==first&&b==count&&ReadBuffer(d.Get(),c.Get(),bound.Get())==Expected(ranged,kind,97,53,first),"range prefix/tail untouched");
            rangeAdapter.End();bound.Reset();c1->CSGetConstantBuffers1(slot,1,&bound,&a,&b);Check(bound.Get()==raw&&a==first&&b==count,"exact range restoration");}
        pixels+=compared;clampDifferences+=badClamp;results.push_back({{"role",job["role"]},{"sha256",job["sha256"]},{"samples",samples},
            {"originalBufferBytes",firstBytes.size()},{"compactExtent",{w,h}},{"pixelsCompared",compared},{"inverseOnlyEdgeDifferences",badClamp}});
    }
    c->ClearState();c->Flush();for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<uint8_t> bytes(n);
        auto msg=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,msg,&n),"debug message");
        if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<msg->pDescription<<'\n';throw std::runtime_error("D3D lease warning");}}
    JSON result={{"passed",true},{"device",warp?"warp":"hardware"},{"programs",results},{"capturedUploadCameraChecks",verified},
        {"pixelsCompared",pixels},{"inverseOnlyEdgeDifferences",clampDifferences},{"sharedUploadsPreserved",true},
        {"rangesRestored",true},{"oddMipViewsQualified",true},{"noLiveCompilation",true},{"debugWarnings",0},
        {"wholePipelineReady",false},{"performanceMeasured",false},{"realSceneContentQualified",false}};
    std::ofstream(argv[3])<<result.dump(2)<<'\n';std::cout<<JSON({{"passed",true},{"pixelsCompared",pixels},{"uploadChecks",verified}}).dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
