#pragma once
#include "AFWCompactSceneInputs.h"
#include "AFWNativeResourceObserver.h"

namespace afw_compact_trial {
// Bounded offscreen producer trial. A resource is admitted by an observed
// whole-resource copy FROM the owned main color, never by its dimensions alone.
// It is not exposed to water rendering until the consumer identity is checked.
class WaterInputs {
    afw_compact_work::Eyes eyes_;
    struct Snapshot { Ptr<ID3D11Texture2D> native; std::array<Ptr<ID3D11Texture2D>,2> eyes; bool valid=false; };
    std::vector<Snapshot> snapshots_;
    UINT width_=0,height_=0;
    unsigned copies_=0,invalidations_=0,draws_=0,readyDraws_=0;
    bool failed_=false,audited_=false;
    JSON audit_=nullptr,failures_=JSON::object(),materials_=JSON::object();
    void Failure(const char* reason){failed_=true;failures_[reason]=failures_.value(reason,0u)+1;}
    static bool Descriptor(ID3D11Texture2D* t,UINT w,UINT h,UINT bind){
        if(!t)return false;D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        return d.Width==w&&d.Height==h&&d.Format==DXGI_FORMAT_R11G11B10_FLOAT&&d.MipLevels==1&&d.ArraySize==1&&
            d.SampleDesc.Count==1&&!d.SampleDesc.Quality&&d.Usage==D3D11_USAGE_DEFAULT&&!d.CPUAccessFlags&&!d.MiscFlags&&d.BindFlags==bind;
    }
public:
    uint64_t SnapshotRevision()const{return copies_;}
    // Verify the exact per-draw coordinate/sampler contract used by the owned
    // material variants. Cached diagnostic constants do not authorize a draw.
    bool SamplingContract(ID3D11DeviceContext* c,const Program& program,const UploadReader& reader,std::array<float,3>* optical=nullptr)const{
        if(optical)*optical={};
        Ptr<ID3D11ShaderReflection> reflection;
        if(!afw_compact_shader::Reflection(program.original,afw_compact_shader::Stage::Pixel,reflection))return false;
        Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
        for(const auto& field:std::array<std::pair<const char*,const char*>,2>{{{"PerTechnique","VPOSOffset"},{"PerMaterial","SSRParams"}}}){
            D3D11_SHADER_INPUT_BIND_DESC binding{};D3D11_SHADER_VARIABLE_DESC vd{};
            if(FAILED(reflection->GetResourceBindingDescByName(field.first,&binding))||binding.Type!=D3D_SIT_CBUFFER||binding.BindPoint>=14||
                FAILED(reflection->GetConstantBufferByName(field.first)->GetVariableByName(field.second)->GetDesc(&vd))||vd.Size!=16)return false;
            Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;
            if(c1)c1->PSGetConstantBuffers1(binding.BindPoint,1,&cb,&first,&count);else c->PSGetConstantBuffers(binding.BindPoint,1,&cb);
            const auto bytes=cb?reader(cb.Get()):nullptr;const uint64_t begin=uint64_t(first)*16+vd.StartOffset;
            if(!bytes||vd.StartOffset+16>uint64_t(count)*16||begin+16>bytes->size())return false;
            std::array<float,4> value{};memcpy(value.data(),bytes->data()+begin,16);
            for(float x:value)if(!std::isfinite(x))return false;
            const bool vpos=field.second==std::string_view("VPOSOffset");const unsigned k=vpos?0:2;
            if(std::abs(value[k]*width_-1)>1e-5f||std::abs(value[k+1]*height_-1)>1e-5f)return false;
            if(vpos&&(value[2]!=0||value[3]!=0))return false;
        }
        for(UINT slot:{1u,7u,10u,11u}){
            Ptr<ID3D11SamplerState> sampler;c->PSGetSamplers(slot,1,&sampler);
            // NULL uses the standard linear/clamp state and is compatible.
            if(!sampler)continue;D3D11_SAMPLER_DESC d{};sampler->GetDesc(&d);
            if((unsigned(d.Filter)&~0x15u)||d.AddressU!=D3D11_TEXTURE_ADDRESS_CLAMP||d.AddressV!=D3D11_TEXTURE_ADDRESS_CLAMP||
                !std::isfinite(d.MipLODBias)||!std::isfinite(d.MinLOD)||!std::isfinite(d.MaxLOD)||d.MinLOD>d.MaxLOD)return false;
        }
        if(optical){
            std::array<std::array<float,4>,2> values{};bool available=true;
            const char* names[]{"FogParam","FogNearColor"};
            for(UINT i=0;i<2;++i){D3D11_SHADER_INPUT_BIND_DESC binding{};D3D11_SHADER_VARIABLE_DESC field{};
                if(FAILED(reflection->GetResourceBindingDescByName("PerMaterial",&binding))||binding.Type!=D3D_SIT_CBUFFER||binding.BindPoint>=14||
                    FAILED(reflection->GetConstantBufferByName("PerMaterial")->GetVariableByName(names[i])->GetDesc(&field))||field.Size!=16){available=false;break;}
                Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;
                if(c1)c1->PSGetConstantBuffers1(binding.BindPoint,1,&cb,&first,&count);else c->PSGetConstantBuffers(binding.BindPoint,1,&cb);
                const auto bytes=cb?reader(cb.Get()):nullptr;const uint64_t start=uint64_t(first)*16+field.StartOffset;
                if(!bytes||field.StartOffset+16>uint64_t(count)*16||start+16>bytes->size()){available=false;break;}
                memcpy(values[i].data(),bytes->data()+start,16);for(float v:values[i])if(!std::isfinite(v))available=false;
            }
            if(available)*optical={values[0][2],values[0][3],values[1][3]};
        }
        return true;
    }
    class RefractionLease {
        Ptr<ID3D11DeviceContext> context_;Ptr<ID3D11ShaderResourceView> before_,view_;
    public:
        ~RefractionLease(){End();}
        bool Begin(ID3D11DeviceContext* c,const WaterInputs& water,ID3D11ShaderResourceView* original,unsigned eye){
            if(context_)return false;auto texture=water.Resolve(original,eye);if(!texture)return false;
            Ptr<ID3D11Device> device;c->GetDevice(&device);D3D11_SHADER_RESOURCE_VIEW_DESC d{};original->GetDesc(&d);
            if(FAILED(device->CreateShaderResourceView(texture,&d,&view_)))return false;
            c->PSGetShaderResources(1,1,&before_);context_=c;c->PSSetShaderResources(1,1,view_.GetAddressOf());return true;
        }
        void End(){if(context_){context_->PSSetShaderResources(1,1,before_.GetAddressOf());context_.Reset();}}
    };
    static bool Material(std::string_view hash){return hash=="c742f2f303a5cf8aa7c5a1f56dd565958a1d5533018f5165b5e51dd4083a4d73"||
        hash=="040d2824e9509026f0b897614ebdb39da8d4aa32886409c619da7a24c9a54681";}
    void Reset(UINT width=0,UINT height=0,afw_compact_work::Eyes eyes={}){eyes_=eyes;snapshots_.clear();width_=width;height_=height;copies_=invalidations_=draws_=readyDraws_=0;failed_=audited_=false;audit_=nullptr;failures_=JSON::object();materials_=JSON::object();}
    void Invalidate(const afw_native_resource::Operation& op){
        using K=afw_native_resource::Kind;
        if(op.kind==K::Unmap||(op.kind==K::Map&&op.map==D3D11_MAP_READ))return;
        Ptr<ID3D11Resource> dest=op.destination;if(op.view)op.view->GetResource(&dest);
        for(auto& s:snapshots_)if(op.kind==K::CommandList||dest.Get()==s.native.Get()){
            if(s.valid)++invalidations_;s.valid=false;
        }
    }
    bool Capture(ID3D11DeviceContext* c,const Rules& rules,std::span<const afw_native_targets::Slot> slots,
        const afw_native_resource::Operation& op,const std::array<ID3D11Texture2D*,2>& owned){
        using K=afw_native_resource::Kind;
        if(op.kind!=K::Copy||!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!width_||width_%2||rules.width!=width_||rules.height!=height_)return false;
        auto source=std::find_if(slots.begin(),slots.end(),[&](const auto& s){return s.kind==afw_native_targets::Kind::Color&&s.id==1&&s.texture.Get()==op.source;});
        if(source==slots.end()||op.source==op.destination)return false;
        Ptr<ID3D11Texture2D> dest;if(op.destination)op.destination->QueryInterface(IID_PPV_ARGS(&dest));
        // The observed refraction copy is shader-readable only. Registered
        // images and any other producer descriptor remain outside this contract.
        if(!Descriptor(dest.Get(),width_,height_,D3D11_BIND_SHADER_RESOURCE)||
            std::any_of(slots.begin(),slots.end(),[&](const auto& s){return s.texture==dest;}))return false;
        D3D11_TEXTURE2D_DESC sd{};source->texture->GetDesc(&sd);
        if(!Descriptor(source->texture.Get(),width_,height_,sd.BindFlags)||!(sd.BindFlags&D3D11_BIND_RENDER_TARGET))return false;
        Ptr<ID3D11Device> device,owner;c->GetDevice(&device);dest->GetDevice(&owner);if(owner!=device)return false;
        source->texture->GetDevice(&owner);if(owner!=device)return false;
        for(auto e:eyes_){auto t=owned[e];
            if(!Descriptor(t,width_/2,height_,sd.BindFlags)){Failure("owned_source_unavailable");return false;}
            t->GetDevice(&owner);if(owner!=device||t==source->texture.Get()||t==dest.Get()){Failure("owned_source_device_or_alias");return false;}
        }
        if(eyes_.Size()==2&&owned[0]==owned[1]){Failure("owned_eye_alias");return false;}
        auto it=std::find_if(snapshots_.begin(),snapshots_.end(),[&](const auto& s){return s.native==dest;});
        if(it==snapshots_.end()){
            if(snapshots_.size()>=2){Failure("snapshot_budget");return false;}
            Snapshot s;s.native=dest;D3D11_TEXTURE2D_DESC desc{};dest->GetDesc(&desc);desc.Width/=2;
            for(auto e:eyes_)if(FAILED(device->CreateTexture2D(&desc,nullptr,&s.eyes[e]))){Failure("snapshot_allocation");return false;}
            snapshots_.push_back(std::move(s));it=std::prev(snapshots_.end());
        }
        it->valid=false;
        for(auto e:eyes_)c->CopyResource(it->eyes[e].Get(),owned[e]);
        it->valid=true;++copies_;return true;
    }
    ID3D11Texture2D* Resolve(ID3D11ShaderResourceView* view,unsigned eye)const{
        if(failed_||!view||!eyes_.Contains(eye))return nullptr;D3D11_SHADER_RESOURCE_VIEW_DESC vd{};view->GetDesc(&vd);
        if(vd.Format!=DXGI_FORMAT_R11G11B10_FLOAT||vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||vd.Texture2D.MostDetailedMip||vd.Texture2D.MipLevels!=1)return nullptr;
        auto texture=Texture(view);for(const auto& s:snapshots_)if(s.valid&&s.native==texture)return s.eyes[eye].Get();return nullptr;
    }
    void ObserveMaterial(ID3D11ShaderResourceView* view,bool reflectionReady){
        ++draws_;if(eyes_.All([&](auto eye){return Resolve(view,eye)!=nullptr;})&&reflectionReady)++readyDraws_;else Failure("material_input_missing");
    }
    void ObserveConstants(ID3D11DeviceContext* c,const std::string& hash,const Program& program,const UploadReader& reader){
        if(materials_.contains(hash)||materials_.size()>=2)return;
        JSON fields=JSON::array(),sampling=JSON::array();Ptr<ID3D11ShaderReflection> reflection;
        if(afw_compact_shader::Reflection(program.original,afw_compact_shader::Stage::Pixel,reflection)){
            const std::array<std::pair<const char*,const char*>,4> wanted{{{"PerTechnique","VPOSOffset"},{"PerMaterial","SSRParams"},{"PerMaterial","FogParam"},{"PerMaterial","FogNearColor"}}};
            Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
            for(const auto& [buffer,name]:wanted){
                JSON field={{"name",name},{"available",false}};D3D11_SHADER_INPUT_BIND_DESC binding{};D3D11_SHADER_VARIABLE_DESC desc{};
                if(SUCCEEDED(reflection->GetResourceBindingDescByName(buffer,&binding))&&binding.Type==D3D_SIT_CBUFFER&&binding.BindPoint<14&&
                    SUCCEEDED(reflection->GetConstantBufferByName(buffer)->GetVariableByName(name)->GetDesc(&desc))&&desc.Size==16){
                    Ptr<ID3D11Buffer> cb;UINT first=0,count=4096;
                    if(c1)c1->PSGetConstantBuffers1(binding.BindPoint,1,&cb,&first,&count);else c->PSGetConstantBuffers(binding.BindPoint,1,&cb);
                    const auto bytes=cb?reader(cb.Get()):nullptr;const uint64_t begin=uint64_t(first)*16+desc.StartOffset;
                    field["slot"]=binding.BindPoint;field["offset"]=desc.StartOffset;field["firstConstant"]=first;field["constantCount"]=count;
                    if(bytes&&desc.StartOffset+16<=uint64_t(count)*16&&begin+16<=bytes->size()){
                        std::array<float,4> value{};memcpy(value.data(),bytes->data()+begin,16);field["value"]=value;field["available"]=true;
                    }
                }fields.push_back(std::move(field));
            }
        }
        for(UINT slot:{1u,7u,10u,11u}){Ptr<ID3D11SamplerState> sampler;c->PSGetSamplers(slot,1,&sampler);
            JSON item={{"slot",slot},{"defaultState",!sampler}};
            if(sampler){D3D11_SAMPLER_DESC desc{};sampler->GetDesc(&desc);item["filter"]=unsigned(desc.Filter);
                item["address"]={unsigned(desc.AddressU),unsigned(desc.AddressV),unsigned(desc.AddressW)};
                item["lod"]={desc.MipLODBias,desc.MinLOD,desc.MaxLOD};item["anisotropy"]=desc.MaxAnisotropy;}
            sampling.push_back(std::move(item));}
        materials_[hash]={{"constants",fields},{"samplers",sampling},{"gpuReadback",false}};
    }
    JSON CompareSnapshot(ID3D11DeviceContext* c,ID3D11ShaderResourceView* view)const{
        JSON result=JSON::array();Ptr<ID3D11Device> device;c->GetDevice(&device);auto native=Texture(view);
        for(auto e:eyes_){JSON row={{"eye",e},{"available",false}};
            if(auto owned=Resolve(view,e)){auto reference=Scratch(device.Get(),owned);
                if(reference&&Crop(c,native.Get(),reference.Get(),e)){row["comparison"]=SceneComparison::Compare(c,reference.Get(),owned);row["available"]=row["comparison"].value("available",false);}}
            result.push_back(std::move(row));
        }return result;
    }
    // Counts the native mask domain before its blend. This deliberately does
    // not certify compact water color: the next producer must cover every
    // filtered sample used by this mask, including its border footprints.
    static JSON Coverage(ID3D11DeviceContext* c,ID3D11Texture2D* mask){
        JSON result={{"available",false},{"scope","native mask texels, not filtered coverage or compact water correctness"}};
        if(!c||!mask)return result;D3D11_TEXTURE2D_DESC d{};mask->GetDesc(&d);
        if(d.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||d.Width%2||!d.Width||!d.Height||d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1)return result;
        Ptr<ID3D11Device> device;c->GetDevice(&device);auto desc=d;desc.BindFlags=desc.MiscFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Ptr<ID3D11Texture2D> read;if(FAILED(device->CreateTexture2D(&desc,nullptr,&read)))return result;
        c->CopyResource(read.Get(),mask);D3D11_MAPPED_SUBRESOURCE m{};if(FAILED(c->Map(read.Get(),0,D3D11_MAP_READ,0,&m)))return result;
        std::array<uint64_t,2> active{},edge{};const UINT w=d.Width/2;
        auto marked=[&](UINT x,UINT y){return static_cast<const uint8_t*>(m.pData)[size_t(y)*m.RowPitch+x*4+2]!=0;};
        for(UINT y=0;y<d.Height;++y)for(UINT x=0;x<d.Width;++x)if(marked(x,y)){
            auto e=x/w;++active[e];const UINT start=e*w;
            edge[e]+=x==start||x+1==start+w||!y||y+1==d.Height||!marked(x-1,y)||!marked(x+1,y)||!marked(x,y-1)||!marked(x,y+1);
        }
        c->Unmap(read.Get(),0);result["available"]=true;result["activeTexels"]=active;result["boundaryTexels"]=edge;return result;
    }
    void Audit(ID3D11DeviceContext* c,ID3D11ShaderResourceView* refraction,ID3D11Texture2D* mask){
        if(audited_)return;audited_=true;audit_={{"refraction",CompareSnapshot(c,refraction)},{"nativeWaterMask",Coverage(c,mask)}};
    }
    JSON Report()const{std::array<unsigned,2> images{};for(const auto& s:snapshots_)for(unsigned eye=0;eye<2;++eye)images[eye]+=bool(s.eyes[eye]);
        return {{"activeEyeMask",eyes_.Mask()},{"snapshotImagesPerEye",images},{"copies",copies_},{"snapshots",snapshots_.size()},{"bytesPerEye",uint64_t(snapshots_.size())*(width_/2)*height_*4},
        {"invalidations",invalidations_},{"materialDraws",draws_},{"readyMaterialDraws",readyDraws_},{"failed",failed_},{"failures",failures_},
        {"audit",audit_},{"materials",materials_},{"waterRenderingConnected",false},{"performanceMeasured",false}};}
};
}
