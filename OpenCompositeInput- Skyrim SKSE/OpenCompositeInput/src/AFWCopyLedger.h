#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "AFWCallSiteProbe.h"

// V81 passive resource/caller inventory. No GPU commands, ownership changes,
// readbacks or resource retention. All arrays are bounded; overflow is explicit.
// Bindings are possible dependencies, not a claim that every bound slot is read
// or written by a shader. In particular this is NOT a whole-frame liveness proof.
namespace afw_copy_ledger {
template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
inline constexpr GUID Identity={0x71596781,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x81}};
inline constexpr GUID DebugName={0x429b8c22,0x9188,0x4b0c,{0x87,0x42,0xac,0xb0,0xbf,0x85,0xc2,0x00}};
inline constexpr uint32_t FirstCopyId=1024;
struct Resource {
    uint32_t id=0,dimension=0,width=0,height=0,depth=0,format=0,mips=0,array=0,samples=0,bind=0,usage=0,misc=0,cpu=0;
    std::array<char,161> name{};
};
struct Copy {
    uint32_t id=0,kind=0,src=0,dst=0,srcSub=0,dstSub=0,x=0,y=0,z=0,hasBox=0;
    D3D11_BOX box{};
    uintptr_t caller=0; // In-memory equality only; emitted as module/RVA after capture.
    uint64_t observed=0;
};
struct Binding {
    uint32_t shader=0,kind=0,slot=0,resource=0,format=0,dimension=0;
    // Exact descriptor bytes retained, including mip/slice/buffer ranges. Only
    // the active view union is initialized by the D3D getter; zero first.
    std::array<uint32_t,6> range{};
    bool operator==(const Binding&)const=default;
};
class Catalog {
    static constexpr size_t ResourceCapacity=512,CopyCapacity=256,BindingCapacity=4096;
    std::array<Resource,ResourceCapacity> resources_{};
    std::array<Copy,CopyCapacity> copies_{};
    std::array<Binding,BindingCapacity> bindings_{};
    uint32_t resourceCount_=0,copyCount_=0,bindingCount_=0,failures_=0;
    uint64_t copyEvents_=0,computeEvents_=0;
    // Epoch belongs to this Catalog, so a private tag from another instance is
    // never interpreted as one of our resources. IDs follow COM object lifetime.
    static inline std::atomic<uint64_t> nextEpoch_{0};
    const uint64_t epoch_=++nextEpoch_;
    struct Tag {uint64_t owner;uint32_t id;};
    static void Name(ID3D11Resource* r,std::array<char,161>& out){
        std::array<char,1024> raw{};UINT n=UINT(raw.size()-1);
        if(FAILED(r->GetPrivateData(DebugName,&n,raw.data())))return;
        for(size_t i=0;i+1<out.size()&&raw[i];++i){auto ch=static_cast<unsigned char>(raw[i]);
            out[i]=((ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9')||ch=='_'||ch=='.'||ch==':'||ch=='/'||ch=='\\'||ch=='-')?char(ch):'_';}
    }
    void Add(Binding b){
        if(!b.resource){failures_|=8;return;}
        for(uint32_t i=0;i<bindingCount_;++i)if(bindings_[i]==b)return;
        if(bindingCount_==BindingCapacity){failures_|=4;return;}
        bindings_[bindingCount_++]=b;
    }
public:
    Catalog()=default;
    Catalog(const Catalog&)=delete;
    Catalog& operator=(const Catalog&)=delete;
    uint32_t ResourceId(ID3D11Resource* r){
        if(!r)return 0;
        Tag tag{};UINT bytes=sizeof(tag);
        if(SUCCEEDED(r->GetPrivateData(Identity,&bytes,&tag))&&bytes==sizeof(tag)&&tag.owner==epoch_&&tag.id>0&&tag.id<=resourceCount_)return tag.id;
        if(resourceCount_==ResourceCapacity){failures_|=1;return 0;}
        Resource info;info.id=resourceCount_+1;D3D11_RESOURCE_DIMENSION type{};r->GetType(&type);info.dimension=type;Name(r,info.name);
        if(type==D3D11_RESOURCE_DIMENSION_BUFFER){Ptr<ID3D11Buffer> b;if(FAILED(r->QueryInterface(IID_PPV_ARGS(&b)))){failures_|=8;return 0;}
            D3D11_BUFFER_DESC d{};b->GetDesc(&d);info.width=d.ByteWidth;info.depth=d.StructureByteStride;info.bind=d.BindFlags;info.usage=d.Usage;info.misc=d.MiscFlags;info.cpu=d.CPUAccessFlags;
        }else if(type==D3D11_RESOURCE_DIMENSION_TEXTURE1D){Ptr<ID3D11Texture1D> t;if(FAILED(r->QueryInterface(IID_PPV_ARGS(&t)))){failures_|=8;return 0;}
            D3D11_TEXTURE1D_DESC d{};t->GetDesc(&d);info.width=d.Width;info.height=info.depth=1;info.format=d.Format;info.mips=d.MipLevels;info.array=d.ArraySize;info.samples=1;info.bind=d.BindFlags;info.usage=d.Usage;info.misc=d.MiscFlags;info.cpu=d.CPUAccessFlags;
        }else if(type==D3D11_RESOURCE_DIMENSION_TEXTURE2D){Ptr<ID3D11Texture2D> t;if(FAILED(r->QueryInterface(IID_PPV_ARGS(&t)))){failures_|=8;return 0;}
            D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);info.width=d.Width;info.height=d.Height;info.depth=1;info.format=d.Format;info.mips=d.MipLevels;info.array=d.ArraySize;info.samples=d.SampleDesc.Count;info.bind=d.BindFlags;info.usage=d.Usage;info.misc=d.MiscFlags;info.cpu=d.CPUAccessFlags;
        }else if(type==D3D11_RESOURCE_DIMENSION_TEXTURE3D){Ptr<ID3D11Texture3D> t;if(FAILED(r->QueryInterface(IID_PPV_ARGS(&t)))){failures_|=8;return 0;}
            D3D11_TEXTURE3D_DESC d{};t->GetDesc(&d);info.width=d.Width;info.height=d.Height;info.depth=d.Depth;info.format=d.Format;info.mips=d.MipLevels;info.array=info.samples=1;info.bind=d.BindFlags;info.usage=d.Usage;info.misc=d.MiscFlags;info.cpu=d.CPUAccessFlags;
        }else{failures_|=8;return 0;}
        tag={epoch_,info.id};
        if(FAILED(r->SetPrivateData(Identity,sizeof(tag),&tag))){failures_|=8;return 0;}
        resources_[resourceCount_++]=info;return info.id;
    }
    uint32_t CopyId(uint32_t kind,ID3D11Resource* dst,ID3D11Resource* src,uintptr_t caller,
        UINT dstSub=0,UINT x=0,UINT y=0,UINT z=0,UINT srcSub=0,const D3D11_BOX* box=nullptr){
        ++copyEvents_;
        Copy candidate;candidate.kind=kind;candidate.src=ResourceId(src);candidate.dst=ResourceId(dst);candidate.caller=caller;
        candidate.dstSub=dstSub;candidate.srcSub=srcSub;candidate.x=x;candidate.y=y;candidate.z=z;
        candidate.hasBox=box!=nullptr;if(box)candidate.box=*box;
        if(!candidate.src||!candidate.dst){failures_|=8;return kind;}
        for(uint32_t i=0;i<copyCount_;++i){auto& c=copies_[i];
            if(c.kind==kind&&c.src==candidate.src&&c.dst==candidate.dst&&c.caller==caller&&c.srcSub==srcSub&&c.dstSub==dstSub&&c.x==x&&c.y==y&&c.z==z&&c.hasBox==candidate.hasBox&&std::memcmp(&c.box,&candidate.box,sizeof(c.box))==0){++c.observed;return c.id;}}
        if(copyCount_==CopyCapacity){failures_|=2;return kind;}
        candidate.id=FirstCopyId+copyCount_;candidate.observed=1;copies_[copyCount_++]=candidate;return candidate.id;
    }
    void ComputeBindings(ID3D11DeviceContext* c,uint32_t shader){
        ++computeEvents_;
        // Requested shader, before any accepted AFW substitution. Never call
        // on ordinary frames or deferred/foreign contexts (caller owns gate).
        std::array<ID3D11ShaderResourceView*,D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT> reads{};
        c->CSGetShaderResources(0,UINT(reads.size()),reads.data());
        for(uint32_t slot=0;slot<reads.size();++slot)if(reads[slot]){
            Ptr<ID3D11ShaderResourceView> v;v.Attach(reads[slot]);Ptr<ID3D11Resource> r;v->GetResource(&r);D3D11_SHADER_RESOURCE_VIEW_DESC d{};v->GetDesc(&d);
            Binding b;b.shader=shader;b.kind=0;b.slot=slot;b.resource=ResourceId(r.Get());b.format=d.Format;b.dimension=d.ViewDimension;
            static_assert(sizeof(d)-offsetof(D3D11_SHADER_RESOURCE_VIEW_DESC,Buffer)<=sizeof(b.range));
            std::memcpy(b.range.data(),reinterpret_cast<const char*>(&d)+offsetof(D3D11_SHADER_RESOURCE_VIEW_DESC,Buffer),sizeof(d)-offsetof(D3D11_SHADER_RESOURCE_VIEW_DESC,Buffer));Add(b);
        }
        // Query the supported UAV range. D3D11.0 accepts only eight slots.
        Ptr<ID3D11Device> device;c->GetDevice(&device);const UINT n=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64u:8u;
        std::array<ID3D11UnorderedAccessView*,64> writes{};c->CSGetUnorderedAccessViews(0,n,writes.data());
        for(uint32_t slot=0;slot<n;++slot)if(writes[slot]){
            Ptr<ID3D11UnorderedAccessView> v;v.Attach(writes[slot]);Ptr<ID3D11Resource> r;v->GetResource(&r);D3D11_UNORDERED_ACCESS_VIEW_DESC d{};v->GetDesc(&d);
            Binding b;b.shader=shader;b.kind=1;b.slot=slot;b.resource=ResourceId(r.Get());b.format=d.Format;b.dimension=d.ViewDimension;
            static_assert(sizeof(d)-offsetof(D3D11_UNORDERED_ACCESS_VIEW_DESC,Buffer)<=sizeof(b.range));
            std::memcpy(b.range.data(),reinterpret_cast<const char*>(&d)+offsetof(D3D11_UNORDERED_ACCESS_VIEW_DESC,Buffer),sizeof(d)-offsetof(D3D11_UNORDERED_ACCESS_VIEW_DESC,Buffer));Add(b);
        }
    }
    template<class R,class C,class B> void Emit(R resource,C copy,B binding)const{
        for(uint32_t i=0;i<resourceCount_;++i)resource(resources_[i]);
        for(uint32_t i=0;i<copyCount_;++i)copy(copies_[i],afw_call_site::detail::DescribeFrame(reinterpret_cast<const void*>(copies_[i].caller)));
        for(uint32_t i=0;i<bindingCount_;++i)binding(bindings_[i]);
    }
    uint32_t Failures()const{return failures_;}
    uint32_t Resources()const{return resourceCount_;}uint32_t Copies()const{return copyCount_;}uint32_t Bindings()const{return bindingCount_;}
    uint64_t CopyEvents()const{return copyEvents_;}uint64_t ComputeEvents()const{return computeEvents_;}
};
inline Catalog catalog;
using Active=bool(*)(ID3D11DeviceContext*);
inline thread_local Active active=nullptr;
inline bool Enabled(ID3D11DeviceContext* c){return active&&active(c);}
}
