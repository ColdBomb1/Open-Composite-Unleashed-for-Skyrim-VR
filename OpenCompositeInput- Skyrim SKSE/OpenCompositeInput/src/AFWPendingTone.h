#pragma once
#include "AFWFinishedEyePost.h"
#include <cmath>
#include <cstring>

namespace afw_finished_post {
// Retain the original, pointwise tone draw until its first consumer supplies
// the actual current sampling map. An intervening operation flushes the full
// original draw. There is no shader replacement, CPU texture read or predicted
// dynamic-resolution map. The controller owns the bounded post-chain lifetime.
class PendingTone {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    static constexpr UINT Slots[3]{2,6,12}, Bytes[3]{80,992,1392};
    Ptr<ID3D11DeviceContext1> context_;
    Ptr<ID3DDeviceContextState> scratch_;
    Ptr<ID3D11RasterizerState> originalRaster_,selectedRaster_;
    Ptr<ID3D11VertexShader> vs_;
    Ptr<ID3D11PixelShader> ps_;
    Ptr<ID3D11InputLayout> layout_;
    Ptr<ID3D11Buffer> vb_,ib_;
    std::array<Ptr<ID3D11Buffer>,3> constants_;
    std::array<Ptr<ID3D11ShaderResourceView>,3> inputs_;
    std::array<Ptr<ID3D11SamplerState>,3> samplers_;
    Ptr<ID3D11RenderTargetView> output_;
    Ptr<ID3D11DepthStencilView> depth_;
    Ptr<ID3D11DepthStencilState> depthState_;
    Ptr<ID3D11BlendState> blend_;
    D3D11_VIEWPORT viewport_{};
    FLOAT blendFactor_[4]{};
    UINT stencil_=0,width_=0,height_=0,eye_=2;
    afw_probe::ObservedDraw draw_{};
    float map_[4]{};
    Ptr<ID3D11Buffer> mapBuffer_;
    UINT mapFirst_=0,mapCount_=0;
    bool pending_=false,mapped_=false,busy_=false;
public:
    uint64_t queued=0,cropped=0,full=0,nativePixels=0,issuedPixels=0,rejected=0;
    std::array<uint64_t,2> eyeDraws{},eyeCrops{};
    bool Pending()const{return pending_;}
    bool Busy()const{return busy_;}
    // Conservative bilinear footprint of the original final shader over the
    // exact selected output rectangle, including its one packed-seam texel.
    static bool Footprint(UINT w,UINT h,UINT eye,const float* map,D3D11_RECT& r){
        if(!w||(w&1)||!h||eye>1||!map)return false;
        for(UINT i=0;i<4;++i)if(!std::isfinite(map[i])||map[i]<0)return false;
        const auto out=FinalColor::Region(w,h,eye);
        const auto range=[](LONG a,LONG b,UINT size,float scale,float limit,LONG& lo,LONG& hi){
            const double first=(double(a)+.5)/size,last=(double(b)-.5)/size;
            const double x=(std::clamp)((std::min)(double(limit),double(scale)*first),0.0,1.0);
            const double y=(std::clamp)((std::min)(double(limit),double(scale)*last),0.0,1.0);
            // Two texels also cover float multiply/min rounding at boundaries.
            lo=LONG((std::max)(0.0,std::floor(x*size-.5)-2));
            hi=LONG((std::min)(double(size),std::ceil(y*size-.5)+3));
        };
        range(out.left,out.right,w,map[0],map[2],r.left,r.right);
        range(0,LONG(h),h,map[1],map[3],r.top,r.bottom);
        return r.right>r.left&&r.bottom>r.top;
    }
    bool Init(ID3D11DeviceContext* c){
        if(context_)return context_.Get()==c&&scratch_&&constants_[0]&&constants_[1]&&constants_[2];
        if(!c||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        Ptr<ID3D11Device> d;c->GetDevice(&d);Ptr<ID3D11Device1> d1;
        if(FAILED(c->QueryInterface(IID_PPV_ARGS(&context_)))||FAILED(d.As(&d1)))return false;
        const auto level=d->GetFeatureLevel();D3D_FEATURE_LEVEL actual{};
        const UINT flags=d->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        if(FAILED(d1->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),&actual,&scratch_)))return false;
        for(UINT i=0;i<3;++i){D3D11_BUFFER_DESC desc{};desc.ByteWidth=Bytes[i];desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            if(FAILED(d->CreateBuffer(&desc,nullptr,&constants_[i])))return false;}
        return true;
    }
    bool Queue(ID3D11DeviceContext* c,const afw_probe::ObservedDraw& draw,UINT eye){
        if(pending_||busy_||!scratch_||context_.Get()!=c||eye>1||!draw.original||
            draw.kind!=afw_probe::ObservedDraw::Kind::Indexed||draw.count!=6||draw.start||draw.base)return false;
        Ptr<ID3D11PixelShader> ps;Ptr<ID3D11VertexShader> vs;UINT classes=0,bytes=0;
        c->PSGetShader(&ps,nullptr,&classes);if(classes||afw_late_color::Identity(ps.Get())!=1)return false;
        c->VSGetShader(&vs,nullptr,&classes);
        if(classes||!vs||FAILED(vs->GetPrivateData(afw_late_color::BytecodeId,&bytes,nullptr))||bytes!=624)return false;
        Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
        if(gs||hs||ds)return false;
        Ptr<ID3D11Predicate> pred;BOOL value{};c->GetPredication(&pred,&value);if(pred)return false;
        std::array<ID3D11Buffer*,4> so{};c->SOGetTargets(4,so.data());bool effects=false;
        for(auto* b:so)if(b){effects=true;b->Release();}
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        const UINT uavCount=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        std::array<ID3D11UnorderedAccessView*,64> uavs{};
        c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,uavCount,uavs.data());
        for(auto* u:uavs)if(u){effects=true;u->Release();}if(effects)return false;
        std::array<ID3D11RenderTargetView*,8> raw{};Ptr<ID3D11DepthStencilView> depth;
        c->OMGetRenderTargets(8,raw.data(),&depth);std::array<Ptr<ID3D11RenderTargetView>,8> outputs;
        for(UINT i=0;i<8;++i)outputs[i].Attach(raw[i]);if(!outputs[0])return false;
        for(UINT i=1;i<8;++i)if(outputs[i])return false;
        Ptr<ID3D11Resource> resource;outputs[0]->GetResource(&resource);Ptr<ID3D11Texture2D> texture;
        if(FAILED(resource.As(&texture)))return false;D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);
        D3D11_RENDER_TARGET_VIEW_DESC rt{};outputs[0]->GetDesc(&rt);
        if(!td.Width||(td.Width&1)||!td.Height||td.MipLevels!=1||td.ArraySize!=1||td.SampleDesc.Count!=1||
            td.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||rt.Format!=td.Format||rt.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||rt.Texture2D.MipSlice)return false;
        std::array<Ptr<ID3D11ShaderResourceView>,3> inputs;std::array<ID3D11ShaderResourceView*,3> srvs{};
        c->PSGetShaderResources(0,3,srvs.data());for(UINT i=0;i<3;++i)inputs[i].Attach(srvs[i]);
        for(UINT i=0;i<3;++i){if(!inputs[i])return false;Ptr<ID3D11Resource> r;inputs[i]->GetResource(&r);
            Ptr<ID3D11Texture2D> t;if(r==resource||FAILED(r.As(&t)))return false;
            D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);D3D11_SHADER_RESOURCE_VIEW_DESC v{};inputs[i]->GetDesc(&v);
            if(d.ArraySize!=1||d.SampleDesc.Count!=1||d.Format!=DXGI_FORMAT_R11G11B10_FLOAT||
                v.Format!=d.Format||v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||v.Texture2D.MostDetailedMip)return false;
            if(i==1&&(d.Width!=td.Width||d.Height!=td.Height))return false;
            if(i==2&&(d.Width!=2||d.Height!=2))return false;
        }
        UINT count=16;std::array<D3D11_VIEWPORT,16> views{};c->RSGetViewports(&count,views.data());
        const auto& v=views[0];if(count!=1||v.TopLeftX||v.TopLeftY||v.Width!=td.Width||v.Height!=td.Height||v.MinDepth||v.MaxDepth!=1)return false;
        Ptr<ID3D11RasterizerState> raster;c->RSGetState(&raster);if(!raster)return false;
        D3D11_RASTERIZER_DESC rd{};raster->GetDesc(&rd);if(rd.ScissorEnable||rd.FillMode!=D3D11_FILL_SOLID)return false;
        Ptr<ID3D11DepthStencilState> z;UINT ref{};c->OMGetDepthStencilState(&z,&ref);D3D11_DEPTH_STENCIL_DESC zd{};
        if(z)z->GetDesc(&zd);else zd.DepthEnable=TRUE;
        const auto readonly=[](const D3D11_DEPTH_STENCILOP_DESC& d){return d.StencilFailOp==D3D11_STENCIL_OP_KEEP&&
            d.StencilDepthFailOp==D3D11_STENCIL_OP_KEEP&&d.StencilPassOp==D3D11_STENCIL_OP_KEEP;};
        if(zd.DepthEnable||(zd.StencilEnable&&(!readonly(zd.FrontFace)||!readonly(zd.BackFace))))return false;
        Ptr<ID3D11BlendState> blend;FLOAT factor[4]{};UINT mask{};c->OMGetBlendState(&blend,factor,&mask);
        D3D11_BLEND_DESC bd{};bd.RenderTarget[0].RenderTargetWriteMask=15;if(blend)blend->GetDesc(&bd);
        if(bd.AlphaToCoverageEnable||bd.RenderTarget[0].BlendEnable||bd.RenderTarget[0].RenderTargetWriteMask!=15||mask!=UINT_MAX)return false;
        D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);
        Ptr<ID3D11Buffer> vb,ib;UINT stride{},offset{},io{};DXGI_FORMAT format{};
        c->IAGetVertexBuffers(0,1,&vb,&stride,&offset);c->IAGetIndexBuffer(&ib,&format,&io);
        D3D11_BUFFER_DESC vd{},id{};if(vb)vb->GetDesc(&vd);if(ib)ib->GetDesc(&id);
        if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST||!vb||!ib||stride!=20||offset||
            format!=DXGI_FORMAT_R16_UINT||io||vd.ByteWidth!=80||id.ByteWidth!=12)return false;
        Ptr<ID3D11InputLayout> layout;c->IAGetInputLayout(&layout);if(!layout)return false;
        std::array<Ptr<ID3D11Buffer>,3> originals;UINT first[3]{},ranges[3]{};
        for(UINT i=0;i<3;++i){context_->PSGetConstantBuffers1(Slots[i],1,&originals[i],&first[i],&ranges[i]);
            if(!originals[i])return false;D3D11_BUFFER_DESC d{};originals[i]->GetDesc(&d);
            if(uint64_t(first[i])*16+Bytes[i]>d.ByteWidth||uint64_t(ranges[i])*16<Bytes[i])return false;}
        if(originalRaster_!=raster){originalRaster_=raster;selectedRaster_.Reset();rd.ScissorEnable=TRUE;
            if(FAILED(device->CreateRasterizerState(&rd,&selectedRaster_))){++rejected;return false;}}
        // Freeze only the exact three buffers read by the fingerprinted PS.
        busy_=true;
        for(UINT i=0;i<3;++i){D3D11_BOX b{first[i]*16,0,0,first[i]*16+Bytes[i],1,1};
            c->CopySubresourceRegion(constants_[i].Get(),0,0,0,0,originals[i].Get(),0,&b);}
        busy_=false;
        std::array<ID3D11SamplerState*,3> samplers{};c->PSGetSamplers(0,3,samplers.data());
        for(UINT i=0;i<3;++i)samplers_[i].Attach(samplers[i]);
        vs_=vs;ps_=ps;layout_=layout;vb_=vb;ib_=ib;inputs_=inputs;output_=outputs[0];depth_=depth;
        depthState_=z;blend_=blend;std::memcpy(blendFactor_,factor,sizeof(factor));stencil_=ref;
        width_=td.Width;height_=td.Height;viewport_=v;eye_=eye;draw_=draw;
        pending_=true;mapped_=false;++queued;return true;
    }
    // The native parameter helper has finished its upload and binding. Retain
    // that actual b2 identity/range; any later write or different binding makes
    // the CPU-side parameter witness unusable and falls back to the full draw.
    void SetMap(const float* params){if(pending_&&params){
        context_->PSGetConstantBuffers1(2,1,&mapBuffer_,&mapFirst_,&mapCount_);
        D3D11_BUFFER_DESC desc{};if(mapBuffer_)mapBuffer_->GetDesc(&desc);
        std::memcpy(map_,params+12,sizeof(map_));mapped_=mapBuffer_&&
            uint64_t(mapFirst_)*16+64<=desc.ByteWidth&&uint64_t(mapCount_)*16>=64;
    }}
    // Called only after the existing final-copy guard validates the entire draw.
    bool Consume(ID3D11DeviceContext* c){
        if(!pending_)return true;
        Ptr<ID3D11ShaderResourceView> srv;c->PSGetShaderResources(0,1,&srv);
        Ptr<ID3D11Resource> read,write;if(srv)srv->GetResource(&read);output_->GetResource(&write);
        Ptr<ID3D11Buffer> mapBuffer;UINT first{},count{};context_->PSGetConstantBuffers1(2,1,&mapBuffer,&first,&count);
        Ptr<ID3D11SamplerState> sampler;c->PSGetSamplers(0,1,&sampler);D3D11_SAMPLER_DESC sd{};
        if(sampler)sampler->GetDesc(&sd);
        const bool bilinear=sampler&&(sd.Filter==D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT||sd.Filter==D3D11_FILTER_MIN_MAG_MIP_LINEAR)&&
            sd.AddressU==D3D11_TEXTURE_ADDRESS_CLAMP&&sd.AddressV==D3D11_TEXTURE_ADDRESS_CLAMP&&sd.AddressW==D3D11_TEXTURE_ADDRESS_CLAMP;
        D3D11_RECT region{};
        if(!mapped_||mapBuffer!=mapBuffer_||first!=mapFirst_||count!=mapCount_||read!=write||!bilinear||
            !Footprint(width_,height_,eye_,map_,region))Flush(c);
        else Emit(c,&region);
        return !pending_;
    }
    void Flush(ID3D11DeviceContext* c){if(pending_&&!busy_)Emit(c,nullptr);}
    // CB writes are safe because all PS-read bytes were frozen on the GPU.
    void BeforeWrite(ID3D11DeviceContext* c,ID3D11Resource* r){
        if(!pending_||busy_)return;Ptr<ID3D11Buffer> b;
        if(r&&SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&b)))){D3D11_BUFFER_DESC d{};b->GetDesc(&d);
            if(mapped_&&b==mapBuffer_)mapped_=false;
            if(d.BindFlags==D3D11_BIND_CONSTANT_BUFFER)return;}
        Flush(c);
    }
private:
    void Emit(ID3D11DeviceContext* c,const D3D11_RECT* region){
        if(!pending_||busy_||c!=context_.Get())return;
        busy_=true;Ptr<ID3DDeviceContextState> prior;
        context_->SwapDeviceContextState(scratch_.Get(),&prior);
        // scratch_ is private and contains only this class's previous tone
        // bindings. All other stages are its original defaults. Avoid a public
        // ClearState that could invalidate a plugin's complete shadow cache.
        c->IASetInputLayout(layout_.Get());const UINT stride=20,offset=0;auto* vb=vb_.Get();
        c->IASetVertexBuffers(0,1,&vb,&stride,&offset);c->IASetIndexBuffer(ib_.Get(),DXGI_FORMAT_R16_UINT,0);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(vs_.Get(),nullptr,0);c->PSSetShader(ps_.Get(),nullptr,0);
        std::array<ID3D11ShaderResourceView*,3> srvs{};std::array<ID3D11SamplerState*,3> samplers{};
        for(UINT i=0;i<3;++i){srvs[i]=inputs_[i].Get();samplers[i]=samplers_[i].Get();auto* b=constants_[i].Get();c->PSSetConstantBuffers(Slots[i],1,&b);}
        c->PSSetShaderResources(0,3,srvs.data());c->PSSetSamplers(0,3,samplers.data());
        c->RSSetViewports(1,&viewport_);c->RSSetState(region?selectedRaster_.Get():originalRaster_.Get());
        if(region)c->RSSetScissorRects(1,region);
        c->OMSetBlendState(blend_.Get(),blendFactor_,UINT_MAX);c->OMSetDepthStencilState(depthState_.Get(),stencil_);
        auto* rt=output_.Get();c->OMSetRenderTargets(1,&rt,depth_.Get());draw_.Replay(c);
        context_->SwapDeviceContextState(prior.Get(),&scratch_);
        // Public OM setters also restore downstream plugins' shadow bindings.
        std::array<ID3D11RenderTargetView*,8> colors{};Ptr<ID3D11DepthStencilView> depth;
        c->OMGetRenderTargets(8,colors.data(),&depth);
        Ptr<ID3D11Device> device;c->GetDevice(&device);const UINT n=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64:8;
        std::array<ID3D11UnorderedAccessView*,64> uavs{};std::array<UINT,64> counts{};counts.fill(UINT_MAX);
        c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,n,uavs.data());
        UINT numRT=0;for(UINT i=0;i<8;++i)if(colors[i])numRT=i+1;
        c->OMSetRenderTargetsAndUnorderedAccessViews(numRT,colors.data(),depth.Get(),numRT,n-numRT,uavs.data()+numRT,counts.data()+numRT);
        for(auto* r:colors)if(r)r->Release();for(auto* u:uavs)if(u)u->Release();
        // Swap restores hardware state. Rebind the state we changed through
        // public setters as well, so chained software binding caches agree.
        Ptr<ID3D11VertexShader> currentVS;Ptr<ID3D11PixelShader> currentPS;
        std::array<ID3D11ClassInstance*,256> vc{},pc{};UINT vn=256,pn=256;
        c->VSGetShader(&currentVS,vc.data(),&vn);c->PSGetShader(&currentPS,pc.data(),&pn);
        c->VSSetShader(currentVS.Get(),vc.data(),vn);c->PSSetShader(currentPS.Get(),pc.data(),pn);
        for(UINT i=0;i<vn;++i)vc[i]->Release();for(UINT i=0;i<pn;++i)pc[i]->Release();
        for(UINT i=0;i<3;++i){Ptr<ID3D11Buffer> b;UINT first{},range{};
            context_->PSGetConstantBuffers1(Slots[i],1,&b,&first,&range);auto* p=b.Get();
            context_->PSSetConstantBuffers1(Slots[i],1,&p,&first,&range);}
        std::array<ID3D11ShaderResourceView*,3> currentInputs{};std::array<ID3D11SamplerState*,3> currentSamplers{};
        c->PSGetShaderResources(0,3,currentInputs.data());c->PSSetShaderResources(0,3,currentInputs.data());
        c->PSGetSamplers(0,3,currentSamplers.data());c->PSSetSamplers(0,3,currentSamplers.data());
        for(auto* s:currentInputs)if(s)s->Release();for(auto* s:currentSamplers)if(s)s->Release();
        Ptr<ID3D11InputLayout> currentLayout;Ptr<ID3D11Buffer> currentVB,currentIB;
        UINT currentStride{},currentOffset{},currentIndexOffset{};DXGI_FORMAT currentFormat{};D3D11_PRIMITIVE_TOPOLOGY currentTopology{};
        c->IAGetInputLayout(&currentLayout);c->IASetInputLayout(currentLayout.Get());
        c->IAGetVertexBuffers(0,1,&currentVB,&currentStride,&currentOffset);auto* b=currentVB.Get();
        c->IASetVertexBuffers(0,1,&b,&currentStride,&currentOffset);c->IAGetIndexBuffer(&currentIB,&currentFormat,&currentIndexOffset);
        c->IASetIndexBuffer(currentIB.Get(),currentFormat,currentIndexOffset);
        c->IAGetPrimitiveTopology(&currentTopology);c->IASetPrimitiveTopology(currentTopology);
        Ptr<ID3D11RasterizerState> currentRaster;Ptr<ID3D11BlendState> currentBlend;Ptr<ID3D11DepthStencilState> currentDepth;
        FLOAT currentFactor[4]{};UINT currentMask{},currentStencil{};
        c->RSGetState(&currentRaster);c->RSSetState(currentRaster.Get());
        c->OMGetBlendState(&currentBlend,currentFactor,&currentMask);c->OMSetBlendState(currentBlend.Get(),currentFactor,currentMask);
        c->OMGetDepthStencilState(&currentDepth,&currentStencil);c->OMSetDepthStencilState(currentDepth.Get(),currentStencil);
        UINT nv=16,nr=16;std::array<D3D11_VIEWPORT,16> currentViews{};std::array<D3D11_RECT,16> currentRects{};
        c->RSGetViewports(&nv,currentViews.data());c->RSSetViewports(nv,currentViews.data());
        c->RSGetScissorRects(&nr,currentRects.data());c->RSSetScissorRects(nr,currentRects.data());
        ++eyeDraws[eye_];nativePixels+=uint64_t(width_)*height_;
        if(region){++cropped;++eyeCrops[eye_];issuedPixels+=uint64_t(region->right-region->left)*(region->bottom-region->top);}else{++full;issuedPixels+=uint64_t(width_)*height_;}
        pending_=mapped_=busy_=false;
        mapBuffer_.Reset();
        vs_.Reset();ps_.Reset();layout_.Reset();vb_.Reset();ib_.Reset();output_.Reset();depth_.Reset();depthState_.Reset();blend_.Reset();
        for(auto& s:inputs_)s.Reset();for(auto& s:samplers_)s.Reset();
    }
};
}
