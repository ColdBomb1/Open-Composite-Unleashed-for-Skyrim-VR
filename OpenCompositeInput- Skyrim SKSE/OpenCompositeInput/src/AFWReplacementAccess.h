#pragma once
#include "AFWCompactSceneInputs.h"
#include "AFWQueryDrawEffects.h"
#include <map>

namespace afw_compact_trial {
// Live image/buffer access, not inferred from render-target dimensions. This
// diagnostic is deliberately conservative about UAV read-modify-write and SO.
// It does not authorize replacement; mapped reads and query results still need
// their own route even when all image writes have private producer receipts.
struct ReplacementAccess {
    struct Entry {Ptr<ID3D11Resource> resource;bool read=false,write=false;};
    std::map<ID3D11Resource*,Entry> resources;
    bool complete=true,predicate=false,streamOutput=false,queryBlocked=false,indirect=false,uavCounters=false;
    std::array<UINT8,8> colorMasks{};
    bool depthRead=false,depthWrite=false,stencilRead=false,stencilWrite=false;
    void Add(ID3D11Resource* r,bool read,bool write){if(r){auto& entry=resources[r];entry.resource=r;entry.read|=read;entry.write|=write;}}
    void Add(ID3D11View* view,bool read,bool write){if(view){Ptr<ID3D11Resource> r;view->GetResource(&r);Add(r.Get(),read,write);}}
    bool SideEffects()const{return predicate||streamOutput||queryBlocked||indirect||uavCounters;}
    static ReplacementAccess Inspect(ID3D11DeviceContext* c,const JSON& state,bool isIndirect,bool blocked){
        ReplacementAccess a;a.indirect=isIndirect;a.queryBlocked=blocked;a.complete=!isIndirect;
        if(!c){a.complete=false;return a;}
        Ptr<ID3D11Predicate> pred;c->GetPredication(&pred,nullptr);a.predicate=bool(pred);
        const bool compute=state.value("kind",std::string())=="compute";
        if(!compute&&state.value("kind",std::string())!="raster"){a.complete=false;return a;}
        const char* stages[]{"vs","ps","cs","gs","hs","ds"};
        for(UINT stage=0;stage<6;++stage){
            if(compute!=(stage==2))continue;
            if(!state.contains(stages[stage])){a.complete=false;continue;}
            const auto& shader=state[stages[stage]];if(shader.is_null())continue;
            if(!shader.is_object()||!shader.contains("bindings")||!shader["bindings"].is_array()){a.complete=false;continue;}
            for(const auto& binding:shader["bindings"]){
                if(ShaderResourceBinding(binding)){
                    UINT slot=binding.value("slot",128u);if(slot>=128){a.complete=false;continue;}
                    Ptr<ID3D11ShaderResourceView> view;
                    switch(stage){case 0:c->VSGetShaderResources(slot,1,&view);break;case 1:c->PSGetShaderResources(slot,1,&view);break;
                    case 2:c->CSGetShaderResources(slot,1,&view);break;case 3:c->GSGetShaderResources(slot,1,&view);break;
                    case 4:c->HSGetShaderResources(slot,1,&view);break;case 5:c->DSGetShaderResources(slot,1,&view);break;}
                    a.Add(view.Get(),true,false);
                }else if(binding.value("type",JSON())==0||binding.value("bindingClass",std::string())=="constant_buffer"){
                    UINT slot=binding.value("slot",14u);if(slot>=14){a.complete=false;continue;}Ptr<ID3D11Buffer> buffer;
                    switch(stage){case 0:c->VSGetConstantBuffers(slot,1,&buffer);break;case 1:c->PSGetConstantBuffers(slot,1,&buffer);break;
                    case 2:c->CSGetConstantBuffers(slot,1,&buffer);break;case 3:c->GSGetConstantBuffers(slot,1,&buffer);break;
                    case 4:c->HSGetConstantBuffers(slot,1,&buffer);break;case 5:c->DSGetConstantBuffers(slot,1,&buffer);break;}
                    a.Add(buffer.Get(),true,false);
                }else if(UnorderedAccessBinding(binding)&&stage!=1&&stage!=2)a.complete=false;
            }
        }
        Ptr<ID3D11Device> device;c->GetDevice(&device);UINT count=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        std::array<ID3D11UnorderedAccessView*,64> uavs{};
        if(compute)c->CSGetUnorderedAccessViews(0,count,uavs.data());
        else c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,count,uavs.data());
        for(auto raw:uavs){Ptr<ID3D11UnorderedAccessView> view;view.Attach(raw);a.Add(view.Get(),true,true);
            if(view){D3D11_UNORDERED_ACCESS_VIEW_DESC desc{};view->GetDesc(&desc);
                a.uavCounters|=desc.ViewDimension==D3D11_UAV_DIMENSION_BUFFER&&bool(desc.Buffer.Flags&(D3D11_BUFFER_UAV_FLAG_APPEND|D3D11_BUFFER_UAV_FLAG_COUNTER));}}
        if(compute)return a;
        std::array<ID3D11Buffer*,32> vertices{};std::array<UINT,32> strides{},offsets{};c->IAGetVertexBuffers(0,32,vertices.data(),strides.data(),offsets.data());
        for(auto raw:vertices){Ptr<ID3D11Buffer> buffer;buffer.Attach(raw);a.Add(buffer.Get(),true,false);}
        Ptr<ID3D11Buffer> index;c->IAGetIndexBuffer(&index,nullptr,nullptr);a.Add(index.Get(),true,false);
        std::array<ID3D11RenderTargetView*,8> colors{};Ptr<ID3D11DepthStencilView> depth;c->OMGetRenderTargets(8,colors.data(),&depth);
        Ptr<ID3D11BlendState> blend;c->OMGetBlendState(&blend,nullptr,nullptr);D3D11_BLEND_DESC b{};
        if(blend)blend->GetDesc(&b);else for(auto& rt:b.RenderTarget)rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        Ptr<ID3D11PixelShader> pixel;c->PSGetShader(&pixel,nullptr,nullptr);
        for(UINT i=0;i<8;++i){Ptr<ID3D11RenderTargetView> rt;rt.Attach(colors[i]);const auto& desc=b.RenderTarget[b.IndependentBlendEnable?i:0];
            // Raster coverage may leave pixels/channels untouched even without
            // blending. Preserve that prior-version dependency conservatively.
            if(rt&&pixel&&desc.RenderTargetWriteMask){a.colorMasks[i]=desc.RenderTargetWriteMask;a.Add(rt.Get(),true,true);}}
        if(depth){
            Ptr<ID3D11DepthStencilState> ds;c->OMGetDepthStencilState(&ds,nullptr);D3D11_DEPTH_STENCIL_DESC d{};
            if(ds)ds->GetDesc(&d);else {d.DepthEnable=TRUE;d.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;}
            D3D11_DEPTH_STENCIL_VIEW_DESC view{};depth->GetDesc(&view);const auto effects=afw_native_mirror::QueryDrawEffects::Inspect(c);
            a.depthRead=d.DepthEnable!=FALSE;a.stencilRead=d.StencilEnable!=FALSE;
            a.depthWrite=effects.depth;a.stencilWrite=effects.stencil;
            a.Add(depth.Get(),a.depthRead||a.stencilRead,a.depthWrite||a.stencilWrite);
        }
        std::array<ID3D11Buffer*,4> buffers{};c->SOGetTargets(4,buffers.data());
        for(auto raw:buffers){Ptr<ID3D11Buffer> buffer;buffer.Attach(raw);if(buffer){a.streamOutput=true;a.Add(buffer.Get(),false,true);}}
        return a;
    }
    template<class Identity,class Before,class After>
    JSON Report(Identity identity,Before before,After after)const{
        JSON entries=JSON::array();bool all=true;UINT writes=0;
        for(const auto& [r,e]:resources){const auto b=before(r),n=after(r);bool advanced=false,monotonic=true;
            for(size_t i=0;i<b.size();++i){advanced|=n[i]>b[i];monotonic&=n[i]>=b[i];}
            const bool committed=e.write&&advanced&&monotonic;
            if(e.write){++writes;all&=committed;}
            entries.push_back({{"resource",identity(r)},{"read",e.read},{"write",e.write},
                {"privateBefore",b},{"privateAfter",n},{"privateWriteCommitted",committed}});
        }
        return {{"completeAccess",complete},{"predicate",predicate},{"streamOutput",streamOutput},{"queryBlocked",queryBlocked},
            {"indirect",indirect},{"uavCounters",uavCounters},{"colorMasks",colorMasks},{"depthRead",depthRead},{"depthWrite",depthWrite},
            {"stencilRead",stencilRead},{"stencilWrite",stencilWrite},{"resources",entries},
            {"allImageWritesCommitted",bool(writes&&all)},{"eligibleWriteReceipt",bool(writes&&all&&complete&&!SideEffects())},
            {"authorizedForReplacement",false}};
    }
};
}
