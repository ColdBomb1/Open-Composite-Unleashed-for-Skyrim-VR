#pragma once
#include <d3d11_1.h>
#include "AFWGeometryStream.h"
#include "AFWUIShaderCapture.h"
#include "AFWDrawObserver.h"
#include "AFWDepthEye.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeGeometryContract.h"
#include <atomic>

namespace afw_probe {
// Bounded GPU-only counterpart of the V104 audited capture. Observe the
// original player lighting draws. Stereo observation publishes selected ranges;
// opt-in selected-eye drawing retains one deformation and shades one physical eye.
class FinishedEyeGeometry {
    afw_geometry::Stream stream_;
    std::array<afw_finished_geometry::DrawV1,48> draws_{};
    std::array<Microsoft::WRL::ComPtr<ID3D11RasterizerState>,48> raster_{};
    std::array<unsigned char,512*1024> bytecode_{};
    std::atomic<DWORD> owner_=0;
    ID3D11DeviceContext* context_=nullptr;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> depth_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1_;
    std::array<Microsoft::WRL::ComPtr<ID3D11Buffer>,2> selected_;
    std::array<Microsoft::WRL::ComPtr<ID3D11Buffer>,2> saved_;
    std::array<UINT,2> first_{},length_{};
    uint32_t sequence_=0,eye_=0,count_=0,width_=0,height_=0;
    bool armed_=false,mono_=false,depthMode_=false,depthLease_=false,colorLease_=false,renderOnly_=false,leased_=false,confirmed_=false;
    uint32_t depthDraws_=0,depthVertices_=0;
    char failure_[96]{};
    void Restore()noexcept{if(!leased_)return;stream_.EndDraw();
        context1_->VSSetConstantBuffers1(7,1,saved_[0].GetAddressOf(),&first_[0],&length_[0]);
        context1_->PSSetConstantBuffers1(7,1,saved_[1].GetAddressOf(),&first_[1],&length_[1]);
        saved_={};leased_=depthLease_=colorLease_=false;}
    void Fail(const char* why)noexcept{stream_.EndDraw();Restore();strncpy_s(failure_,why,_TRUNCATE);}
    // Same object-owned b7 Lighting shader contract used by EngineEye. A bare
    // one-instance draw cannot select the right physical eye via StartInstance.
    static bool Supports(ID3D11DeviceChild* shader){
        static constexpr GUID key{0x71596726,0x1b28,0x4e08,{0xad,0x82,0x16,0x72,0x92,0xc6,0x50,0x36}};
        UINT size=4;uint32_t tag=0;return shader&&SUCCEEDED(shader->GetPrivateData(key,&size,&tag))&&size==4&&tag==1;}
    void Lease(){
        if(leased_||stream_.Bound())throw std::runtime_error("nested_selected_eye_draw");
        context1_->VSGetConstantBuffers1(7,1,&saved_[0],&first_[0],&length_[0]);
        context1_->PSGetConstantBuffers1(7,1,&saved_[1],&first_[1],&length_[1]);leased_=true;confirmed_=false;
        auto* selected=selected_[eye_].Get();context_->VSSetConstantBuffers(7,1,&selected);context_->PSSetConstantBuffers(7,1,&selected);
    }
public:
    ~FinishedEyeGeometry(){Restore();}
    HRESULT Control(const afw_finished_geometry::RequestV1& request,afw_finished_geometry::ResultV1& result)noexcept{
        using namespace afw_finished_geometry;result={};
        if(!Valid(request)||request.context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return E_INVALIDARG;
        try{
            if(request.operation==Operation::Get||request.operation==Operation::GetDepth){
                if(owner_!=GetCurrentThreadId()||!armed_||request.context!=context_||request.sequence!=sequence_||request.mainDepth!=depth_.Get()||request.sourceEye!=eye_)return S_FALSE;
                result.sequence=sequence_;result.sourceEye=eye_;
                if(failure_[0]||stream_.Bound()||leased_){strncpy_s(result.failure,failure_[0]?failure_:"unfinished_draw",_TRUNCATE);return E_FAIL;}
                if(request.operation==Operation::GetDepth){if(!depthMode_)return E_INVALIDARG;
                    result.count=depthDraws_;result.vertices=depthVertices_;return S_OK;}
                result.draws=renderOnly_?nullptr:draws_.data();result.count=count_;result.vertices=renderOnly_?0:stream_.Count();return S_OK;
            }
            if(request.operation==Operation::Cancel&&armed_){
                if(owner_!=GetCurrentThreadId()||request.context!=context_)return E_ACCESSDENIED;
                stream_.EndDraw();Restore();
            }
            if(stream_.Bound()||leased_)return E_ACCESSDENIED;
            armed_=false;count_=depthDraws_=depthVertices_=0;failure_[0]=0;raster_={};depth_.Reset();
            if(request.operation==Operation::Cancel)return S_OK;
            D3D11_TEXTURE2D_DESC desc{};request.mainDepth->GetDesc(&desc);
            if(!desc.Width||desc.Width%2||!desc.Height||desc.SampleDesc.Count!=1||desc.ArraySize!=1||desc.MipLevels!=1)return E_INVALIDARG;
            renderOnly_=request.operation==Operation::BeginSelectedEyeRenderOnly;
            if(!renderOnly_)stream_.Begin(request.context);context_=request.context;sequence_=request.sequence;eye_=request.sourceEye;
            depthMode_=request.operation==Operation::BeginSelectedEyeDepth||renderOnly_;
            mono_=request.operation==Operation::BeginSelectedEye||depthMode_;
            if(mono_&&(!selected_[0]||!selected_[1])){selected_={};
                Microsoft::WRL::ComPtr<ID3D11Device> device;context_->GetDevice(&device);
                if(FAILED(request.context->QueryInterface(IID_PPV_ARGS(&context1_))))throw std::runtime_error("selected_eye_context");
                for(UINT eye=0;eye<2;++eye){const uint32_t values[]{0x41465736,1,eye,1};
                    D3D11_BUFFER_DESC b{};b.ByteWidth=16;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;b.Usage=D3D11_USAGE_IMMUTABLE;
                    D3D11_SUBRESOURCE_DATA initial{values,0,0};if(FAILED(device->CreateBuffer(&b,&initial,&selected_[eye])))throw std::runtime_error("selected_eye_constants");}
            }
            depth_=request.mainDepth;width_=desc.Width/2;height_=desc.Height;owner_=GetCurrentThreadId();armed_=true;return S_OK;
        }catch(const std::exception& e){Fail(e.what());strncpy_s(result.failure,failure_,_TRUNCATE);return E_FAIL;}
    }
    void Observe(ID3D11DeviceContext* context,uint32_t sequence,uint64_t depth,bool player,uintptr_t geometry,const ObservedDraw& draw)noexcept{
        if(owner_!=GetCurrentThreadId()||!armed_||failure_[0]||!player||context!=context_||sequence!=sequence_)return;
        try{
            if(depth!=reinterpret_cast<uint64_t>(depth_.Get())||!geometry)throw std::runtime_error("geometry_scope");
            Microsoft::WRL::ComPtr<ID3D11DepthStencilView> bound;context->OMGetRenderTargets(0,nullptr,&bound);
            Microsoft::WRL::ComPtr<ID3D11Resource> resource;if(bound)bound->GetResource(&resource);
            if(resource.Get()!=depth_.Get())return;
            if(count_==draws_.size()||draw.kind!=ObservedDraw::Kind::IndexedInstanced||draw.instances!=2||draw.firstInstance)throw std::runtime_error("requires_original_stereo_player_draw");
            UINT n=1;D3D11_VIEWPORT viewport{};context->RSGetViewports(&n,&viewport);
            if(n!=1||viewport.TopLeftX||viewport.TopLeftY||viewport.Width!=width_*2||viewport.Height!=height_)throw std::runtime_error("geometry_viewport");
            Microsoft::WRL::ComPtr<ID3D11VertexShader> vs;context->VSGetShader(&vs,nullptr,nullptr);
            context->RSGetState(&raster_[count_]);D3D11_RASTERIZER_DESC rd{};if(raster_[count_])raster_[count_]->GetDesc(&rd);
            if(!vs||!raster_[count_]||rd.ScissorEnable||rd.FillMode!=D3D11_FILL_SOLID)throw std::runtime_error("geometry_raster");
            if(mono_){Microsoft::WRL::ComPtr<ID3D11PixelShader> ps;context->PSGetShader(&ps,nullptr,nullptr);
                if(!Supports(vs.Get())||!Supports(ps.Get()))throw std::runtime_error("selected_eye_shader_pair");
                Lease();}
            if(renderOnly_){colorLease_=true;++count_;return;} // No stream-output shader or geometry retention.
            UINT size=0;
            if(!afw_geometry::Stream::Cached(vs.Get())){
                if(FAILED(vs->GetPrivateData(afw_ui_capture::Bytecode,&size,nullptr))||!size||size>bytecode_.size()||FAILED(vs->GetPrivateData(afw_ui_capture::Bytecode,&size,bytecode_.data())))throw std::runtime_error("vertex_metadata_missing");
            }
            const UINT first=stream_.BeginDraw(vs.Get(),size?bytecode_.data():nullptr,size,draw.count,mono_?1:draw.instances);
            draws_[count_]={stream_.Vertices(),raster_[count_].Get(),(first+(mono_?0:eye_*draw.count))*afw_geometry::Stream::Stride,draw.count,viewport.MinDepth,viewport.MaxDepth};++count_;
        }catch(const std::exception& e){Fail(e.what());}catch(...){Fail("geometry_exception");}
    }
    bool Armed(ID3D11DeviceContext* context)const noexcept{return owner_==GetCurrentThreadId()&&armed_&&context==context_;}
    bool Failed()const noexcept{return failure_[0]!=0;}
    bool WantsDepth(ID3D11DeviceContext* context)const noexcept{
        return owner_==GetCurrentThreadId()&&armed_&&depthMode_&&!failure_[0]&&context==context_;}
    bool ReadFrame(ID3D11DeviceContext* context,uint32_t published,uint32_t& eye,uint32_t& sequence)const noexcept{
        if(!WantsDepth(context)||(sequence_!=published&&sequence_!=published+1u))return false;
        eye=eye_;sequence=sequence_;return true;
    }
    bool RegisteredDepthTarget(ID3D11DeviceContext* context)const{
        return WantsDepth(context)&&afw_engine::RegisteredDepthEyeTarget(context,depth_.Get());
    }
    bool DepthLease()const noexcept{return owner_==GetCurrentThreadId()&&depthLease_;}
    bool Restored(ID3D11DeviceContext* context)const noexcept{
        return owner_==GetCurrentThreadId()&&context==context_&&!leased_&&!stream_.Bound();}
    void ObserverFailure()noexcept{if(owner_==GetCurrentThreadId()&&armed_)Fail("player_depth_observer");}
    // Submit arms the UPCOMING frame. Skyrim can draw Utility before the
    // compositor publishes that frame's control sequence at world entry. Both
    // phases refer to the same armed eye; no prediction from instance parity.
    void ObserveDepth(ID3D11DeviceContext* context,uint32_t published,uint64_t mainDepth,bool player,const ObservedDraw& draw)noexcept{
        if(!WantsDepth(context)||!player)return;
        try{
            if(sequence_!=published&&sequence_!=published+1u)return;
            if(mainDepth!=reinterpret_cast<uint64_t>(depth_.Get()))throw std::runtime_error("player_depth_identity");
            Microsoft::WRL::ComPtr<ID3D11VertexShader> vs;Microsoft::WRL::ComPtr<ID3D11PixelShader> ps;uint32_t family=0;
            // Normal, shadow and stencil Utility permutations do not qualify.
            if(!afw_engine::DepthEyePair(context,vs,ps,family)||family!=8)return;
            Microsoft::WRL::ComPtr<ID3D11DepthStencilView> dsv;std::array<ID3D11RenderTargetView*,8> colors{};
            context->OMGetRenderTargets(UINT(colors.size()),colors.data(),&dsv);
            bool matching=true;for(auto* rtv:colors)if(rtv){Microsoft::WRL::ComPtr<ID3D11Resource> resource;Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
                D3D11_RENDER_TARGET_VIEW_DESC vd{};rtv->GetDesc(&vd);rtv->GetResource(&resource);rtv->Release();
                if(FAILED(resource.As(&tex)))matching=false;else{D3D11_TEXTURE2D_DESC td{};tex->GetDesc(&td);
                    matching&=td.Width==width_*2&&td.Height==height_&&td.ArraySize==1&&td.MipLevels==1&&td.SampleDesc.Count==1&&
                        vd.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D&&vd.Texture2D.MipSlice==0;}}
            Microsoft::WRL::ComPtr<ID3D11Resource> resource;if(dsv)dsv->GetResource(&resource);
            if(resource.Get()!=depth_.Get())return; // Includes shared shadow targets.
            D3D11_DEPTH_STENCIL_VIEW_DESC vd{};dsv->GetDesc(&vd);
            Microsoft::WRL::ComPtr<ID3D11DepthStencilState> state;UINT ref=0;context->OMGetDepthStencilState(&state,&ref);
            D3D11_DEPTH_STENCIL_DESC sd{};if(state)state->GetDesc(&sd);
            if(!matching||vd.Format!=DXGI_FORMAT_D24_UNORM_S8_UINT||vd.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||vd.Texture2D.MipSlice||vd.Flags||
                !state||!sd.DepthEnable||sd.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ALL||sd.DepthFunc!=D3D11_COMPARISON_LESS_EQUAL||sd.StencilEnable)
                throw std::runtime_error("player_depth_target");
            UINT n=1;D3D11_VIEWPORT viewport{};context->RSGetViewports(&n,&viewport);
            Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs;context->RSGetState(&rs);D3D11_RASTERIZER_DESC rd{};if(rs)rs->GetDesc(&rd);
            std::array<ID3D11Buffer*,4> outputs{};context->SOGetTargets(UINT(outputs.size()),outputs.data());bool so=false;
            for(auto* output:outputs)if(output){so=true;output->Release();}
            Microsoft::WRL::ComPtr<ID3D11Predicate> predicate;BOOL value=FALSE;context->GetPredication(&predicate,&value);
            if(n!=1||viewport.TopLeftX||viewport.TopLeftY||viewport.Width!=width_*2||viewport.Height!=height_||!rs||rd.ScissorEnable||
                rd.FillMode!=D3D11_FILL_SOLID||so||predicate)throw std::runtime_error("player_depth_raster");
            if((draw.kind!=ObservedDraw::Kind::IndexedInstanced&&draw.kind!=ObservedDraw::Kind::Instanced)||draw.instances!=2||draw.firstInstance||!draw.count||depthDraws_>=48||draw.count>UINT32_MAX-depthVertices_)
                throw std::runtime_error("player_depth_draw");
            Lease();depthLease_=true;
            ++depthDraws_;depthVertices_+=draw.count;
        }catch(const std::exception& e){Fail(e.what());}catch(...){Fail("player_depth_exception");}
    }
    void AfterDraw(ID3D11DeviceContext* context)noexcept{
        if(owner_==GetCurrentThreadId()&&context==context_&&(depthLease_||colorLease_)){
            if(!confirmed_)Fail("selected_eye_depth_issuance_missing");else Restore();return;}
        if(owner_==GetCurrentThreadId()&&context==context_&&stream_.Bound()){
            if(leased_&&!confirmed_)Fail("selected_eye_issuance_missing");else stream_.EndDraw();}
    }
    UINT IssuedInstances(ID3D11DeviceContext* context,UINT original)const noexcept{
        return owner_==GetCurrentThreadId()&&context==context_&&leased_&&(stream_.Bound()||depthLease_||colorLease_)?1:original;}
    void ConfirmIssued(ID3D11DeviceContext* context,UINT instances)noexcept{
        if(owner_==GetCurrentThreadId()&&context==context_&&leased_&&(stream_.Bound()||depthLease_||colorLease_)){
            if(instances!=1)Fail("selected_eye_issuance_mismatch");else confirmed_=true;}}
    // Route through the shared outer-draw callback, so both mutable D3D entry
    // points and the older inline hook issue the selected original draw once.
    bool IssueSelected(ID3D11DeviceContext* context,const ObservedDraw& original){
        if(IssuedInstances(context,original.instances)!=1||!leased_)return false;
        if(!original.original||(original.kind!=ObservedDraw::Kind::IndexedInstanced&&!(depthLease_&&original.kind==ObservedDraw::Kind::Instanced))||original.instances!=2){Fail("selected_eye_dispatch");return false;}
        auto selected=original;selected.instances=1;selected.Replay(context);ConfirmIssued(context,1);return true;
    }
    // End SO immediately, but keep the selected-eye CB through the existing
    // player ownership-mask redraw, which uses the original source draw.
    void FinishDraw(ID3D11DeviceContext* context)noexcept{
        if(owner_==GetCurrentThreadId()&&context==context_)Restore();}
};
inline FinishedEyeGeometry finishedEyeGeometry;
}
