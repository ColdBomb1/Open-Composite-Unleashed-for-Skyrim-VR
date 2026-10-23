#pragma once
#include "AFWCompactWorkDomain.h"
#include <cmath>
#include <cstddef>

// GI shading history is same physical eye, sequence-2. It is NOT the other
// eye's sequence-1 color/depth history used by AFW partner reconstruction.
// The live feature graph must use these internal-resolution targets before
// upsampling; final full-resolution/sync scratch cannot overwrite them.
namespace afw_compact_temporal {
using afw_compact_shader::Ptr;
struct alignas(16) Matrix {float values[16]{};}; // native row-major matrices
struct alignas(16) Float4 {float x=0,y=0,z=0,w=0;};
struct alignas(16) UInt4 {uint32_t x=0,y=0,z=0,w=0;};
struct Camera {
    Matrix viewProjection{},inverseView{};
    Float4 positionAdjust{},ndcToView{}; // multiply.xy, add.zw for this camera
    bool Valid()const{
        for(float v:viewProjection.values)if(!std::isfinite(v))return false;
        for(float v:inverseView.values)if(!std::isfinite(v))return false;
        for(float v:{positionAdjust.x,positionAdjust.y,positionAdjust.z,positionAdjust.w,
                     ndcToView.x,ndcToView.y,ndcToView.z,ndcToView.w})if(!std::isfinite(v))return false;
        return ndcToView.x!=0&&ndcToView.y!=0;
    }
};
inline constexpr uint32_t Magic=0x41465431u,Version=1;
struct alignas(16) Constants {
    Matrix historyViewProjection{},historyInverseView{};
    Float4 historyPositionAdjust{},historyNdcToView{};
    UInt4 control{},frame{}; // magic,version,physicalEye,valid; current,history,width,height
    Float4 tolerances{.75f,.8f,0,0}; // native-eye pixels, minimum world-normal dot
    UInt4 identity{}; // creation generation and scene identity, low/high pairs
};
static_assert(sizeof(Constants)==224&&offsetof(Constants,control)==160&&offsetof(Constants,identity)==208);
inline constexpr afw_compact_shader::OwnedField Fields[]={
    {"AFWHistoryViewProjection",0,64,D3D_SVC_MATRIX_ROWS,D3D_SVT_FLOAT,4,4},
    {"AFWHistoryInverseView",64,64,D3D_SVC_MATRIX_ROWS,D3D_SVT_FLOAT,4,4},
    {"AFWHistoryPositionAdjust",128,16,D3D_SVC_VECTOR,D3D_SVT_FLOAT,1,4},
    {"AFWHistoryNdcToView",144,16,D3D_SVC_VECTOR,D3D_SVT_FLOAT,1,4},
    {"AFWHistoryControl",160,16,D3D_SVC_VECTOR,D3D_SVT_UINT,1,4},
    {"AFWHistoryFrame",176,16,D3D_SVC_VECTOR,D3D_SVT_UINT,1,4},
    {"AFWHistoryTolerances",192,16,D3D_SVC_VECTOR,D3D_SVT_FLOAT,1,4},
    {"AFWHistoryIdentity",208,16,D3D_SVC_VECTOR,D3D_SVT_UINT,1,4},
};
inline const afw_compact_shader::OwnedBuffer ABI[]={ {"AFWGIHistoryV1",7,sizeof(Constants),Fields} };
inline constexpr afw_compact_shader::OwnedResource NormalABI[]={
    {"srcCurrNormal",D3D_SIT_TEXTURE,2,D3D_SRV_DIMENSION_TEXTURE2D,D3D_RETURN_TYPE_FLOAT,UINT_MAX}
};
enum class Role:size_t { Geometry,AO,Accumulation,Irradiance,Chroma,Specular,Count };
struct Image {Ptr<ID3D11Texture2D> texture;Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11UnorderedAccessView> uav;};
struct Bundle {std::array<Image,size_t(Role::Count)> images;
    const Image& Get(Role role)const{return images[size_t(role)];}
};
struct Frame {
    afw_compact_work::Frame render;
    uint64_t scene=0,policy=0; // effect/profile/projection/DR policy identity
    bool Valid()const{return render.Valid()&&scene&&policy;}
};
struct Lease {
    const Bundle* history=nullptr;
    const Bundle* output=nullptr;
    Constants constants{};
    uint64_t serial=0;
    bool valid=false,historyValid=false;
};
class Owner {
    friend class HistoryScope;
    struct Eye {std::array<Bundle,2> banks;Camera camera{};uint32_t sequence=0,index=0;bool valid=false;};
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11Buffer> constantsBuffer_;
    std::array<Eye,2> eyes_;
    uint64_t generation_=0,scene_=0,policy_=0,serial_=0;
    uint32_t width_=0,height_=0,lastSequence_=0,writeIndex_=0;
    bool gi_=false,pending_=false,previous_=false,binding_=false;
    Frame current_{};Camera camera_{};Constants constants_{};
    bool Allocate(Image& out,DXGI_FORMAT format){
        D3D11_TEXTURE2D_DESC td{};td.Width=width_;td.Height=height_;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=format;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        return SUCCEEDED(device_->CreateTexture2D(&td,nullptr,&out.texture))&&
            afw_compact_work::Tag(out.texture.Get(),afw_compact_work::Storage::CompactScene,generation_)&&
            SUCCEEDED(device_->CreateShaderResourceView(out.texture.Get(),nullptr,&out.srv))&&
            SUCCEEDED(device_->CreateUnorderedAccessView(out.texture.Get(),nullptr,&out.uav));
    }
    void Invalidate(){for(auto& eye:eyes_)eye.valid=false;}
public:
    Owner()=default;Owner(const Owner&)=delete;Owner& operator=(const Owner&)=delete;
    // The live feature must supply an actual compact source view, not an old
    // packed width or an arbitrary configuration number. No independent/native
    // source, foreign device, untagged allocation or cropped mip view qualifies.
    bool Configure(ID3D11Device* device,uint64_t generation,ID3D11ShaderResourceView* source,unsigned mip,bool gi){
        if(!device||!source||mip>2)return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};source->GetDesc(&vd);
        if(vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||vd.Texture2D.MostDetailedMip!=0||
           (vd.Texture2D.MipLevels!=UINT_MAX&&mip>=vd.Texture2D.MipLevels))return false;
        Ptr<ID3D11Device> actual;source->GetDevice(&actual);if(actual.Get()!=device)return false;
        afw_compact_work::Extent extent{},effectExtent{};
        if(!afw_compact_work::Query(source,0,generation,extent)||extent.storage!=afw_compact_work::Storage::CompactScene||
           !afw_compact_work::Query(source,mip,generation,effectExtent))return false;
        return AllocateBanks(device,generation,extent.width,extent.height,mip,gi);
    }
private:
    // Allocate once, outside frame work. Native odd mip rounding is retained.
    // A caller cannot resize/reconfigure a live owner or recycle generation.
    bool AllocateBanks(ID3D11Device* device,uint64_t generation,uint32_t sceneWidth,uint32_t sceneHeight,unsigned mip,bool gi){
        if(device_||pending_||!device||!generation||!sceneWidth||!sceneHeight||mip>2)return false;
        device_=device;generation_=generation;width_=std::max(1u,sceneWidth>>mip);height_=std::max(1u,sceneHeight>>mip);gi_=gi;
        constexpr DXGI_FORMAT formats[]={DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R8_UNORM,DXGI_FORMAT_R8_UNORM,
            DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT};
        for(auto& eye:eyes_)for(unsigned index=0;index<2;++index)for(size_t role=0;role<(gi?6u:3u);++role){
            // Geometry is read during disocclusion, then replaced by the GI
            // pass later in the same immediate command stream. It needs one
            // image per camera. AO/count/irradiance use separate read/write
            // images because those passes consume and produce them together.
            if(index==1&&role==size_t(Role::Geometry)){eye.banks[1].images[role]=eye.banks[0].images[role];continue;}
            if(!Allocate(eye.banks[index].images[role],formats[role])){device_.Reset();eyes_={};generation_=width_=height_=0;return false;}
        }
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(Constants);bd.Usage=D3D11_USAGE_DEFAULT;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(device_->CreateBuffer(&bd,nullptr,&constantsBuffer_))){device_.Reset();eyes_={};generation_=width_=height_=0;return false;}
        return true;
    }
public:
    Lease Begin(const Frame& frame,const Camera& camera){
        Lease result{};
        if(!device_||pending_||binding_||!frame.Valid()||frame.render.generation!=generation_||!camera.Valid())return result;
        if(previous_&&frame.render.sequence!=uint32_t(lastSequence_+1))Invalidate();
        if(scene_!=frame.scene||policy_!=frame.policy)Invalidate();
        scene_=frame.scene;policy_=frame.policy;
        auto& eye=eyes_[frame.render.physicalEye];
        const bool history=eye.valid&&uint32_t(frame.render.sequence-eye.sequence)==2u;
        writeIndex_=history?1-eye.index:0;
        result.output=&eye.banks[writeIndex_];result.history=history?&eye.banks[eye.index]:nullptr;
        result.historyValid=history;result.valid=true;result.serial=++serial_;
        auto& cb=result.constants;
        if(history){cb.historyViewProjection=eye.camera.viewProjection;cb.historyInverseView=eye.camera.inverseView;
            cb.historyPositionAdjust=eye.camera.positionAdjust;cb.historyNdcToView=eye.camera.ndcToView;}
        cb.control={Magic,Version,frame.render.physicalEye,history?1u:0u};
        cb.frame={frame.render.sequence,history?eye.sequence:frame.render.sequence,width_,height_};
        cb.identity={uint32_t(generation_),uint32_t(generation_>>32),uint32_t(scene_),uint32_t(scene_>>32)};
        current_=frame;camera_=camera;constants_=cb;pending_=true;return result;
    }
    // Call after the feature graph has queued all writes to output. This is
    // command-stream ownership, not a fabricated GPU fence/readback receipt.
    // Resources and camera commit atomically; no color/texture copy is needed.
    bool Commit(Lease& lease){
        if(!pending_||binding_||!lease.valid||lease.serial!=serial_||lease.output!=&eyes_[current_.render.physicalEye].banks[writeIndex_])return false;
        auto& eye=eyes_[current_.render.physicalEye];eye.camera=camera_;eye.sequence=current_.render.sequence;
        eye.index=writeIndex_;eye.valid=true;lastSequence_=current_.render.sequence;previous_=true;pending_=false;lease.valid=false;return true;
    }
    void Abort(){
        if(pending_){eyes_[current_.render.physicalEye].valid=false;lastSequence_=current_.render.sequence;previous_=true;pending_=false;}
    }
    void ResetHistory(){Invalidate();Abort();}
    uint32_t Width()const{return width_;}uint32_t Height()const{return height_;}bool HasGI()const{return gi_;}
};
// The radiance-disocclusion pass activates source normal t2 (already supplied
// by the feature) and owns history t3/t5..t9 and b7 for this scope only. Both
// native camera CBs remain untouched. No compilation, allocation, texture copy
// or GPU readback occurs here. Caller unbinds pass UAVs before restoring SRVs.
class HistoryScope {
    Owner* owner_=nullptr; // owner must outlive its frame/pass scope
    Ptr<ID3D11DeviceContext> context_;
    Ptr<ID3D11Buffer> previousBuffer_;
    std::array<Ptr<ID3D11ShaderResourceView>,6> previousViews_;
    static constexpr UINT Slots[]={3,5,6,7,8,9};
    static constexpr Role Roles[]={Role::Geometry,Role::Accumulation,Role::AO,Role::Irradiance,Role::Chroma,Role::Specular};
public:
    HistoryScope()=default;HistoryScope(const HistoryScope&)=delete;HistoryScope& operator=(const HistoryScope&)=delete;
    bool Begin(ID3D11DeviceContext* context,Owner& owner,const Lease& lease){
        if(context_||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!owner.pending_||owner.binding_||!lease.valid||
           lease.serial!=owner.serial_||std::memcmp(&lease.constants,&owner.constants_,sizeof(Constants))!=0)return false;
        auto& eye=owner.eyes_[owner.current_.render.physicalEye];const bool valid=owner.constants_.control.w!=0;
        if(lease.historyValid!=valid||lease.output!=&eye.banks[owner.writeIndex_]||lease.history!=(valid?&eye.banks[eye.index]:nullptr))return false;
        Ptr<ID3D11Device> device;context->GetDevice(&device);if(device!=owner.device_)return false;
        owner_=&owner;owner.binding_=true;context_=context;context_->CSGetConstantBuffers(7,1,&previousBuffer_);
        for(size_t i=0;i<6;++i)context_->CSGetShaderResources(Slots[i],1,&previousViews_[i]);
        context_->UpdateSubresource(owner.constantsBuffer_.Get(),0,nullptr,&owner.constants_,0,0);
        auto buffer=owner.constantsBuffer_.Get();context_->CSSetConstantBuffers(7,1,&buffer);
        for(size_t i=0;i<6;++i){auto view=valid?lease.history->Get(Roles[i]).srv.Get():nullptr;context_->CSSetShaderResources(Slots[i],1,&view);}
        return true;
    }
    void End(){if(!context_)return;
        auto buffer=previousBuffer_.Get();context_->CSSetConstantBuffers(7,1,&buffer);
        for(size_t i=0;i<6;++i){auto view=previousViews_[i].Get();context_->CSSetShaderResources(Slots[i],1,&view);previousViews_[i].Reset();}
        previousBuffer_.Reset();context_.Reset();owner_->binding_=false;owner_=nullptr;
    }
    ~HistoryScope(){End();}
};
}
