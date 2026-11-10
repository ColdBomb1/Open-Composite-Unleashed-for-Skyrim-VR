#pragma once
#include <d3d11_1.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// Offline fixture hook; production builds contain no profiling calls.
#ifndef AFW_WORLD_STAGE_DIAGNOSTIC
#define AFW_WORLD_STAGE_DIAGNOSTIC(name) ((void)0)
#endif

// GPU-only consumer of one finished world image and, optionally, one previous
// finished source. Player geometry and current per-eye UI are later layers.
// This component grants no permission to suppress any original game draw.
namespace afw_finished_world {
template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
struct Parameters {
    std::array<float,16> transform{};
    float source[4]{-1,1,1,-1},target[4]{-1,1,1,-1};
    uint32_t width=0,height=0;float nearZ=5,farZ=100000;
    float flip[2]{},sourceInfinity=1,targetInfinity=1;
    uint32_t historical=0,adaptive=1,border=0,excludeCurrentPlayer=0;
    uint32_t sourceWidth=0,sourceHeight=0,gridPadding[2]{};
};
static_assert(sizeof(Parameters)==160);
struct Visibility {
    std::array<float,16> targetViewToRealView{};
    float source[4]{},target[4]{};
    uint32_t width=0,height=0;float nearZ=0,farZ=0;
    float flip[2]{};uint32_t enabled=0,padding=0;
    std::array<float,16> currentCameraToPrevious{};
};
static_assert(sizeof(Visibility)==192);
struct PrimaryEvidence {
    std::array<float,16> cameraToPrevious{};
    ID3D11ShaderResourceView *motion=nullptr,*player=nullptr,*water=nullptr;
    bool historyFirst=false;
    ID3D11ShaderResourceView *historyWater=nullptr,*materialMotion=nullptr;
};
struct Images {
    ID3D11ShaderResourceView *depth=nullptr,*color=nullptr,*mask=nullptr,
        *motion=nullptr,*cameraMotion=nullptr;
};
struct EdgeEvidence {
    ID3D11ShaderResourceView* confidence=nullptr;
};
// Bytecode is compiled/cached by the owner before Prepare. Execute neither
// compiles shaders nor allocates textures, reads back, waits, or touches files.
struct Bytecode {const void* data=nullptr;size_t size=0;};
struct Programs {Bytecode scatter,gather,resolve,historyScatter,historyGather,edgeResolve;bool cacheUsability=false;};
struct Plane {
    Ptr<ID3D11Texture2D> texture;
    Ptr<ID3D11ShaderResourceView> srv;
    Ptr<ID3D11UnorderedAccessView> uav;
};
// Optional source-owned color adjustment after projection, before history is
// mixed in. Preserve current alpha/confidence and depth; return a separate
// prepared SRV (or the unchanged current SRV). No allocations or readbacks.
using CurrentFilter = ID3D11ShaderResourceView* (*)(void*,const Plane&,const Plane&);
// Optional fused correction+resolve. All targets are owned, distinct world planes.
using CurrentResolve = bool (*)(void*,const Plane&,const Plane&,const Plane&,const Plane&,const Plane&,const Plane&,const Plane&);
inline bool Inverse(const std::array<float,16>& input,std::array<float,16>& output) {
    double a[4][8]{};
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){
        if(!std::isfinite(input[y*4+x]))return false;
        a[y][x]=input[y*4+x];a[y][x+4]=x==y;
    }
    for(unsigned x=0;x<4;++x){
        unsigned pivot=x;for(unsigned y=x+1;y<4;++y)if(std::abs(a[y][x])>std::abs(a[pivot][x]))pivot=y;
        if(std::abs(a[pivot][x])<1e-10)return false;
        for(unsigned k=0;k<8;++k)std::swap(a[x][k],a[pivot][k]);
        const double scale=a[x][x];for(auto& v:a[x])v/=scale;
        for(unsigned y=0;y<4;++y)if(y!=x){const double scaleY=a[y][x];
            for(unsigned k=0;k<8;++k)a[y][k]-=scaleY*a[x][k];}
    }
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){
        output[y*4+x]=float(a[y][x+4]);if(!std::isfinite(output[y*4+x]))return false;
    }
    return true;
}

class World {
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11DeviceContext1> context_;
    Ptr<ID3DDeviceContextState> state_;
    Ptr<ID3D11ComputeShader> scatter_,gather_,resolve_,historyScatter_,historyGather_;
    Ptr<ID3D11Buffer> parameters_,inverse_,visibility_;
    bool cacheUsability_=false;Plane usable_;
    Plane seed_,currentColor_,currentDepth_,historyColor_,historyDepth_,color_,depth_,confidence_;
    uint32_t width_=0,height_=0;
    uint64_t executions_=0;
    bool valid_=false;
    const char* failure_="not_prepared";

    bool Fail(const char* why){valid_=false;failure_=why;return false;}
    bool Make(Plane& p,DXGI_FORMAT format) {
        D3D11_TEXTURE2D_DESC d{};d.Width=width_;d.Height=height_;
        d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=format;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        return SUCCEEDED(device_->CreateTexture2D(&d,nullptr,&p.texture)) &&
            SUCCEEDED(device_->CreateShaderResourceView(p.texture.Get(),nullptr,&p.srv)) &&
            SUCCEEDED(device_->CreateUnorderedAccessView(p.texture.Get(),nullptr,&p.uav));
    }
    bool Buffer(Ptr<ID3D11Buffer>& b,UINT size) {
        D3D11_BUFFER_DESC d{};d.ByteWidth=size;d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        return SUCCEEDED(device_->CreateBuffer(&d,nullptr,&b));
    }
    bool Shader(Ptr<ID3D11ComputeShader>& shader,const Bytecode& code) {
        return code.data&&code.size&&SUCCEEDED(device_->CreateComputeShader(code.data,code.size,nullptr,&shader));
    }
    bool Owned(ID3D11Resource* r)const {
        for(const auto* p:{&usable_,&seed_,&currentColor_,&currentDepth_,&historyColor_,&historyDepth_,&color_,&depth_,&confidence_})
            if(r==p->texture.Get())return true;
        return false;
    }
    bool View(ID3D11ShaderResourceView* view,uint32_t w,uint32_t h,DXGI_FORMAT a,DXGI_FORMAT b=DXGI_FORMAT_UNKNOWN)const {
        if(!view)return false;
        Ptr<ID3D11Device> device;view->GetDevice(&device);if(device!=device_)return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};view->GetDesc(&v);
        if((v.Format!=a&&v.Format!=b)||v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
            v.Texture2D.MostDetailedMip||v.Texture2D.MipLevels!=1)return false;
        Ptr<ID3D11Resource> resource;view->GetResource(&resource);if(Owned(resource.Get()))return false;
        Ptr<ID3D11Texture2D> texture;if(FAILED(resource.As(&texture)))return false;
        D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
        return d.Width==w&&d.Height==h&&d.ArraySize==1&&d.MipLevels==1&&d.SampleDesc.Count==1;
    }
    bool Inputs(const Parameters& p,const Images& images,bool history)const {
        if(cacheUsability_&&(p.sourceWidth!=width_||p.sourceHeight!=height_))return false;
        if(p.width!=width_||p.height!=height_||p.sourceWidth<2||p.sourceHeight<2||
            p.sourceWidth>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||p.sourceHeight>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||
            uint64_t(p.border)*2+1>=(std::min)(p.sourceWidth,p.sourceHeight)||
            p.excludeCurrentPlayer>1||p.gridPadding[0]||p.gridPadding[1]||
            !std::isfinite(p.nearZ)||!std::isfinite(p.farZ)||p.nearZ<=0||p.farZ<=p.nearZ||
            !std::isfinite(p.sourceInfinity)||!std::isfinite(p.targetInfinity)||
            p.sourceInfinity<1||p.targetInfinity<1)return false;
        for(unsigned i=0;i<4;++i)if(!std::isfinite(p.source[i])||!std::isfinite(p.target[i]))return false;
        if(p.source[0]>=p.source[1]||p.source[2]<=p.source[3]||p.target[0]>=p.target[1]||p.target[2]<=p.target[3])return false;
        for(float f:p.flip)if(f!=0&&f!=1)return false;
        const auto w=p.sourceWidth,h=p.sourceHeight;
        // A sealed renderer depth plane can retain D24 precision/storage. Its
        // normalized SRV has the same float sampling contract as R32_FLOAT;
        // accepting it avoids a full-resolution conversion before the warp.
        return View(images.depth,w,h,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R24_UNORM_X8_TYPELESS)&&View(images.color,w,h,DXGI_FORMAT_R8G8B8A8_UNORM)&&
            View(images.mask,w,h,DXGI_FORMAT_R8_UINT)&&(!history||
            (View(images.motion,w,h,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R32G32_FLOAT)&&
             View(images.cameraMotion,w,h,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R32G32_FLOAT)));
    }
    // A private D3D11.1 context state also unbinds graphics aliases and game
    // predication. Swap restores class instances, SO targets, UAVs and graphics
    // state without reconstructing a hand-maintained list of the game's state.
    class Scope {
        World& owner_;Ptr<ID3DDeviceContextState> original_;
    public:
        explicit Scope(World& owner):owner_(owner){owner_.context_->SwapDeviceContextState(owner_.state_.Get(),&original_);}
        ~Scope(){owner_.Unbind();owner_.context_->SwapDeviceContextState(original_.Get(),nullptr);}
        Scope(const Scope&)=delete;Scope& operator=(const Scope&)=delete;
    };
    void Unbind() {
        ID3D11ShaderResourceView* s[18]{};ID3D11UnorderedAccessView* u[8]{};
        context_->CSSetShaderResources(0,18,s);context_->CSSetUnorderedAccessViews(0,8,u,nullptr);
        context_->CSSetShader(nullptr,nullptr,0);
    }
    void Project(Parameters p,const Images& images,const std::array<float,16>& inverse,
        const Visibility& visibility,ID3D11ShaderResourceView* currentRealDepth,Plane& color,Plane& depth,const PrimaryEvidence* primary=nullptr,bool secondary=false) {
        Unbind();
        context_->UpdateSubresource(parameters_.Get(),0,nullptr,&p,0,0);
        context_->UpdateSubresource(inverse_.Get(),0,nullptr,inverse.data(),0,0);
        context_->UpdateSubresource(visibility_.Get(),0,nullptr,&visibility,0,0);
        ID3D11Buffer* b[]{parameters_.Get(),inverse_.Get(),nullptr,visibility_.Get()};context_->CSSetConstantBuffers(0,4,b);
        ID3D11ShaderResourceView* inputs[]{images.depth,images.color,images.mask,
            p.historical?images.motion:nullptr,p.historical?images.cameraMotion:nullptr};
        context_->CSSetShaderResources(0,5,inputs);context_->CSSetShaderResources(11,1,&currentRealDepth);
        ID3D11ShaderResourceView* extra[]{primary?primary->motion:nullptr,primary?primary->player:nullptr,primary?primary->water:nullptr};
        context_->CSSetShaderResources(12,3,extra);
        ID3D11ShaderResourceView* appearance[]{primary?primary->historyWater:nullptr,primary?primary->materialMotion:nullptr};
        context_->CSSetShaderResources(15,2,appearance);
        if(secondary){ID3D11ShaderResourceView* prior[]{historyColor_.srv.Get(),historyDepth_.srv.Get()};context_->CSSetShaderResources(8,2,prior);}
        const bool specialized=p.historical&&historyGather_;
        if(p.historical){auto* c=currentColor_.srv.Get();context_->CSSetShaderResources(6,1,&c);}
        const UINT clear[]{~0u,~0u,~0u,~0u};context_->ClearUnorderedAccessViewUint(seed_.uav.Get(),clear);
        if(cacheUsability_){auto* output=usable_.uav.Get();context_->CSSetUnorderedAccessViews(5,1,&output,nullptr);}
        auto* seed=seed_.uav.Get();context_->CSSetUnorderedAccessViews(4,1,&seed,nullptr);
        context_->CSSetShader(specialized?historyScatter_.Get():scatter_.Get(),nullptr,0);context_->Dispatch((p.sourceWidth+7)/8,(p.sourceHeight+7)/8,1);
        AFW_WORLD_STAGE_DIAGNOSTIC(p.historical?"history_scatter":"current_scatter");
        ID3D11UnorderedAccessView* empty=nullptr;context_->CSSetUnorderedAccessViews(4,1,&empty,nullptr);
        if(cacheUsability_){context_->CSSetUnorderedAccessViews(5,1,&empty,nullptr);auto* view=usable_.srv.Get();context_->CSSetShaderResources(17,1,&view);}
        auto* seeds=seed_.srv.Get();context_->CSSetShaderResources(10,1,&seeds);
        ID3D11UnorderedAccessView* outputs[]{color.uav.Get(),depth.uav.Get()};context_->CSSetUnorderedAccessViews(5,2,outputs,nullptr);
        context_->CSSetShader(specialized?historyGather_.Get():gather_.Get(),nullptr,0);context_->Dispatch((width_+7)/8,(height_+7)/8,1);Unbind();
        AFW_WORLD_STAGE_DIAGNOSTIC(p.historical?"history_gather":"current_gather");
    }
public:
    World()=default;World(const World&)=delete;World& operator=(const World&)=delete;
    World(World&&)=default;World& operator=(World&&)=default;
    // Transactional setup: a failure never publishes partially allocated output.
    // Call outside the frame's rendering work. Reuse this allocation thereafter.
    bool Prepare(ID3D11Device* device,const Programs& programs,uint32_t width,uint32_t height) {
        World next;
        if(!device||device->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0||width<2||height<2||
            width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)return Fail("grid_or_device");
        next.device_=device;next.width_=width;next.height_=height;
        Ptr<ID3D11Device1> d;Ptr<ID3D11DeviceContext> c;device->GetImmediateContext(&c);
        if(FAILED(device->QueryInterface(IID_PPV_ARGS(&d)))||FAILED(c.As(&next.context_)))return Fail("context_state_unavailable");
        const D3D_FEATURE_LEVEL level=device->GetFeatureLevel();
        if(FAILED(d->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&next.state_)))
            return Fail("context_state_creation");
        const bool edge=programs.edgeResolve.data||programs.edgeResolve.size;
        if(!next.Shader(next.scatter_,programs.scatter)||!next.Shader(next.gather_,programs.gather)||!next.Shader(next.resolve_,edge?programs.edgeResolve:programs.resolve))
            return Fail("shader_creation");
        if(programs.historyScatter.data||programs.historyGather.data||programs.historyScatter.size||programs.historyGather.size){
            if(!next.Shader(next.historyScatter_,programs.historyScatter)||!next.Shader(next.historyGather_,programs.historyGather))
                return Fail("history_shader_creation");
        }
        if(!next.Buffer(next.parameters_,sizeof(Parameters))||!next.Buffer(next.inverse_,64)||!next.Buffer(next.visibility_,sizeof(Visibility))||
            !next.Make(next.seed_,DXGI_FORMAT_R32_UINT)||!next.Make(next.currentColor_,DXGI_FORMAT_R8G8B8A8_UNORM)||
            !next.Make(next.currentDepth_,DXGI_FORMAT_R32_FLOAT)||!next.Make(next.historyColor_,DXGI_FORMAT_R8G8B8A8_UNORM)||
            !next.Make(next.historyDepth_,DXGI_FORMAT_R32_FLOAT)||!next.Make(next.color_,DXGI_FORMAT_R8G8B8A8_UNORM)||
            !next.Make(next.depth_,DXGI_FORMAT_R32_FLOAT))return Fail("allocation");
        if(edge&&!next.Make(next.confidence_,DXGI_FORMAT_R8_UNORM))return Fail("confidence_allocation");
        next.cacheUsability_=programs.cacheUsability;
        if(next.cacheUsability_&&!next.Make(next.usable_,DXGI_FORMAT_R8_UINT))return Fail("usability_allocation");
        next.failure_="not_executed";*this=std::move(next);return true;
    }
    bool Execute(Parameters current,const Images& real,const Parameters* history=nullptr,const Images* previous=nullptr,
        CurrentFilter filter=nullptr,void* filterData=nullptr,const PrimaryEvidence* primary=nullptr,CurrentResolve fused=nullptr) {
        valid_=false;
        if(!state_)return Fail("not_prepared");
        if(bool(history)!=bool(previous))return Fail("history_pair");
        std::array<float,16> currentInverse{},historyInverse{};
        if(!Inputs(current,real,false)||!Inverse(current.transform,currentInverse))return Fail("current_inputs");
        if(history&&(!Inputs(*history,*previous,true)||!Inverse(history->transform,historyInverse)||
            history->width!=current.width||history->height!=current.height||
            history->nearZ!=current.nearZ||history->farZ!=current.farZ||history->targetInfinity!=current.targetInfinity||
            !std::equal(current.target,current.target+4,history->target)))return Fail("history_inputs");
        current.historical=0;Visibility disabled{},visibility{};
        // Low bits describe optional history evidence; high bits identify the
        // current real source's excluded border (not the old source's grid).
        visibility.padding=current.border<<8;
        visibility.targetViewToRealView=currentInverse;
        std::copy_n(current.source,4,visibility.source);std::copy_n(current.target,4,visibility.target);
        visibility.width=current.sourceWidth;visibility.height=current.sourceHeight;
        visibility.nearZ=current.nearZ;visibility.farZ=current.farZ;std::copy_n(current.flip,2,visibility.flip);visibility.enabled=1;
        if(primary){
            if(!View(primary->motion,current.sourceWidth,current.sourceHeight,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R32G32_FLOAT)||
                !View(primary->player,current.sourceWidth,current.sourceHeight,DXGI_FORMAT_R8_UINT)||
                !View(primary->water,current.sourceWidth,current.sourceHeight,DXGI_FORMAT_R8G8B8A8_UNORM))return Fail("primary_inputs");
            for(float f:primary->cameraToPrevious)if(!std::isfinite(f))return Fail("primary_camera");
            visibility.padding|=1;visibility.currentCameraToPrevious=primary->cameraToPrevious;
            if(primary->historyWater||primary->materialMotion){
                if(!history||!primary->historyFirst||
                    !View(primary->historyWater,history->sourceWidth,history->sourceHeight,DXGI_FORMAT_R8G8B8A8_UNORM)||
                    !View(primary->materialMotion,(history->sourceWidth+15)/16,(history->sourceHeight+15)/16,DXGI_FORMAT_R16G16B16A16_FLOAT))return Fail("material_inputs");
                visibility.padding|=2;
            }
        }
        Scope scope(*this);
        AFW_WORLD_STAGE_DIAGNOSTIC("begin_world");
        const bool historyFirst=history&&primary&&primary->historyFirst;
        if(!historyFirst)Project(current,real,currentInverse,disabled,real.depth,currentColor_,currentDepth_);
        if(history){auto p=*history;p.historical=1;
            Project(p,*previous,historyInverse,visibility,real.depth,historyColor_,historyDepth_,primary);
        }else{
            const FLOAT clear[]{0,0,0,0},clearDepth[]{1,1,1,1};
            context_->ClearUnorderedAccessViewFloat(historyColor_.uav.Get(),clear);
            context_->ClearUnorderedAccessViewFloat(historyDepth_.uav.Get(),clearDepth);
        }
        if(historyFirst)Project(current,real,currentInverse,disabled,real.depth,currentColor_,currentDepth_,nullptr,true);
        if(fused){
            if(!filter||!confidence_.uav)return Fail("fused_resolve_contract");
            if(!fused(filterData,currentColor_,currentDepth_,historyColor_,historyDepth_,color_,depth_,confidence_))
                return Fail("fused_resolve_output");
            AFW_WORLD_STAGE_DIAGNOSTIC("water_resolve");
            ++executions_;valid_=true;failure_="none";return true;
        }
        auto* currentView=currentColor_.srv.Get();
        if(filter){currentView=filter(filterData,currentColor_,currentDepth_);
            if(currentView!=currentColor_.srv.Get()&&!View(currentView,width_,height_,DXGI_FORMAT_R8G8B8A8_UNORM))
                return Fail("current_filter_output");}
        context_->UpdateSubresource(parameters_.Get(),0,nullptr,&current,0,0);auto* b=parameters_.Get();context_->CSSetConstantBuffers(0,1,&b);
        ID3D11ShaderResourceView* s[]{currentView,currentDepth_.srv.Get(),historyColor_.srv.Get(),historyDepth_.srv.Get()};
        context_->CSSetShaderResources(6,4,s);ID3D11UnorderedAccessView* u[]{color_.uav.Get(),depth_.uav.Get(),confidence_.uav.Get()};
        context_->CSSetUnorderedAccessViews(2,confidence_.uav?3:2,u,nullptr);context_->CSSetShader(resolve_.Get(),nullptr,0);
        context_->Dispatch((width_+7)/8,(height_+7)/8,1);
        ++executions_;valid_=true;failure_="none";return true;
    }
    const char* Failure()const{return failure_;}
    bool Valid()const{return valid_;}
    uint64_t Executions()const{return executions_;}
    uint64_t TextureBytes()const{return uint64_t(width_)*height_*((confidence_.texture?29:28)+(cacheUsability_?1:0));}
    // Borrowed until next Execute/Prepare/destruction. On rejection no output is
    // exposed; an owner cannot inadvertently submit the previous successful eye.
    const Plane* Color()const{return valid_?&color_:nullptr;}
    const Plane* Depth()const{return valid_?&depth_:nullptr;}
    const Plane* CurrentColor()const{return valid_?&currentColor_:nullptr;}
    const Plane* CurrentDepth()const{return valid_?&currentDepth_:nullptr;}
    const Plane* HistoryColor()const{return valid_?&historyColor_:nullptr;}
    const Plane* HistoryDepth()const{return valid_?&historyDepth_:nullptr;}
    EdgeEvidence Edge()const{return valid_?EdgeEvidence{confidence_.srv.Get()}:EdgeEvidence{};}
};
}
