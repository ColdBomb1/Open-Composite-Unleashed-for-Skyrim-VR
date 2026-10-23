#pragma once
#include "AFWCompactSceneInputs.h"
#include <d3d11_3.h>

namespace afw_compact_trial {
// Bounded material experiment. Keep native raster coordinates, but write only
// compact color UAVs. Native depth is a private reference, never app-writable.
// Production depth ownership and performance are intentionally not claimed.
class NativeStore {
    struct State {
        Ptr<ID3D11DeviceContext1> c;
        Ptr<ID3DDeviceContextState> previous;
        ~State(){if(previous){c->ClearState();c->SwapDeviceContextState(previous.Get(),nullptr);}}
    };
    template<class T,size_t N>static auto Raw(const std::array<Ptr<T>,N>& source){
        std::array<T*,N> out{};for(size_t i=0;i<N;++i)out[i]=source[i].Get();return out;
    }
    template<class T,size_t N>static void Attach(std::array<Ptr<T>,N>& out,const std::array<T*,N>& source){
        for(size_t i=0;i<N;++i)out[i].Attach(source[i]);
    }
public:
    static UINT StoredChannels(DXGI_FORMAT f){
        switch(f){
        case DXGI_FORMAT_R11G11B10_FLOAT:return 7;
        case DXGI_FORMAT_R16G16_FLOAT:return 3;
        case DXGI_FORMAT_R16_UNORM:return 1;
        case DXGI_FORMAT_R32G32B32A32_FLOAT:case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R10G10B10A2_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM:return 15;
        default:return 0;
        }
    }
    static bool Replaces(const D3D11_RENDER_TARGET_BLEND_DESC& b,UINT channels){
        if(!b.BlendEnable)return true;
        const auto identity=[](D3D11_BLEND src,D3D11_BLEND dst,D3D11_BLEND_OP op){
            return src==D3D11_BLEND_ONE&&dst==D3D11_BLEND_ZERO&&op==D3D11_BLEND_OP_ADD;
        };
        return (!(channels&7)||identity(b.SrcBlend,b.DestBlend,b.BlendOp))&&
            (!(channels&8)||identity(b.SrcBlendAlpha,b.DestBlendAlpha,b.BlendOpAlpha));
    }
    static JSON OutputState(ID3D11DeviceContext* c){
        Ptr<ID3D11BlendState> blend;float factor[4]{};UINT samples=0;c->OMGetBlendState(&blend,factor,&samples);
        D3D11_BLEND_DESC d{};if(blend)blend->GetDesc(&d);else for(auto& r:d.RenderTarget)r.RenderTargetWriteMask=15;
        std::array<ID3D11RenderTargetView*,8> targets{};c->OMGetRenderTargets(8,targets.data(),nullptr);JSON rows=JSON::array();
        for(UINT i=0;i<8;++i){Ptr<ID3D11RenderTargetView> target;target.Attach(targets[i]);if(!target)continue;
            D3D11_RENDER_TARGET_VIEW_DESC v{};target->GetDesc(&v);const auto& r=d.RenderTarget[d.IndependentBlendEnable?i:0];
            rows.push_back({{"slot",i},{"format",unsigned(v.Format)},{"storedChannels",StoredChannels(v.Format)},
                {"writeMask",r.RenderTargetWriteMask},{"blend",bool(r.BlendEnable)},
                {"source",unsigned(r.SrcBlend)},{"destination",unsigned(r.DestBlend)},{"operation",unsigned(r.BlendOp)},
                {"sourceAlpha",unsigned(r.SrcBlendAlpha)},{"destinationAlpha",unsigned(r.DestBlendAlpha)},{"operationAlpha",unsigned(r.BlendOpAlpha)}});
        }
        return {{"independent",bool(d.IndependentBlendEnable)},{"alphaToCoverage",bool(d.AlphaToCoverageEnable)},
            {"sampleMask",samples},{"targets",rows}};
    }
private:
    static bool Merge(ID3D11Device* device,ID3D11DeviceContext* context,UINT width,UINT height,
        const std::array<Ptr<ID3D11Texture2D>,8>& source,const std::array<Ptr<ID3D11RenderTargetView>,8>& targets,
        const D3D11_BLEND_DESC& original){
        // Only write-mask selection happens here. Material blending is not
        // emulated: destination-dependent material blends were rejected above.
        constexpr const char* vertex=R"(
float4 main(uint id:SV_VertexID):SV_Position {
    float2 p=float2((id<<1)&2,id&2);return float4(p*float2(2,-2)+float2(-1,1),0,1);
})";
        constexpr const char* pixel=R"(
Texture2D<float4> T0:register(t0),T1:register(t1),T2:register(t2),T3:register(t3),
    T4:register(t4),T5:register(t5),T6:register(t6),T7:register(t7);
struct O {float4 a:SV_Target0,b:SV_Target1,c:SV_Target2,d:SV_Target3,
    e:SV_Target4,f:SV_Target5,g:SV_Target6,h:SV_Target7;};
O main(float4 pos:SV_Position){int3 p=int3(int2(pos.xy),0);O o;
    o.a=T0.Load(p);o.b=T1.Load(p);o.c=T2.Load(p);o.d=T3.Load(p);
    o.e=T4.Load(p);o.f=T5.Load(p);o.g=T6.Load(p);o.h=T7.Load(p);return o;}
)";
        Ptr<ID3DBlob> vc,pc,errors;
        if(FAILED(D3DCompile(vertex,strlen(vertex),nullptr,nullptr,nullptr,"main","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&vc,&errors))||
            FAILED(D3DCompile(pixel,strlen(pixel),nullptr,nullptr,nullptr,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&pc,&errors)))return false;
        Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;Ptr<ID3D11BlendState> blend;Ptr<ID3D11RasterizerState> raster;
        D3D11_BLEND_DESC masks=original;masks.AlphaToCoverageEnable=FALSE;
        for(auto& r:masks.RenderTarget)r.BlendEnable=FALSE;
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
        if(FAILED(device->CreateVertexShader(vc->GetBufferPointer(),vc->GetBufferSize(),nullptr,&vs))||
            FAILED(device->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&ps))||
            FAILED(device->CreateBlendState(&masks,&blend))||FAILED(device->CreateRasterizerState(&rd,&raster)))return false;
        std::array<Ptr<ID3D11ShaderResourceView>,8> srv;
        for(UINT i=0;i<8;++i){D3D11_RENDER_TARGET_VIEW_DESC v{};targets[i]->GetDesc(&v);
            D3D11_SHADER_RESOURCE_VIEW_DESC s{};s.Format=v.Format;s.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;s.Texture2D.MipLevels=1;
            if(FAILED(device->CreateShaderResourceView(source[i].Get(),&s,&srv[i])))return false;}
        context->ClearState();auto out=Raw(targets);auto in=Raw(srv);context->OMSetRenderTargets(8,out.data(),nullptr);
        context->OMSetBlendState(blend.Get(),nullptr,UINT_MAX);context->RSSetState(raster.Get());
        D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};context->RSSetViewports(1,&vp);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);context->PSSetShaderResources(0,8,in.data());
        context->Draw(3,0);context->ClearState();return true;
    }
public:
    static bool Qualified(const Bytes& reference,const Bytes& code){
        Ptr<ID3D11ShaderReflection> a,b;
        if(!afw_compact_shader::Reflection(reference,afw_compact_shader::Stage::Pixel,a)||
           !afw_compact_shader::Reflection(code,afw_compact_shader::Stage::Pixel,b))return false;
        D3D11_SHADER_DESC ad{},bd{};if(FAILED(a->GetDesc(&ad))||FAILED(b->GetDesc(&bd))||ad.OutputParameters!=8||bd.OutputParameters)return false;
        // Shared DXBC requirement bit D3D_SHADER_REQUIRES_ROVS, declared in
        // the newer SDK's d3d12shader.h but absent from d3d11shader.h.
        if(!(b->GetRequiresFlags()&0x00001000ull))return false;
        Ptr<ID3DBlob> assembly;
        if(FAILED(D3DDisassemble(code.data(),code.size(),0,nullptr,&assembly)))return false;
        std::istringstream lines(std::string(static_cast<const char*>(assembly->GetBufferPointer()),assembly->GetBufferSize()));
        std::string line;bool earlyDepth=false;
        while(std::getline(lines,line)){
            const auto start=line.find_first_not_of(" \t\r");
            if(start!=std::string::npos&&line.compare(start,15,"dcl_globalFlags")==0&&line.find("forceEarlyDepthStencil",start)!=std::string::npos)earlyDepth=true;
        }
        if(!earlyDepth)return false;
        UINT stores=0;
        for(UINT i=0;i<bd.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC x{},y{};
            if(FAILED(b->GetResourceBindingDesc(i,&x)))return false;
            if(std::string(x.Name).starts_with("AFWNativeStore")){
                if(x.Type!=D3D_SIT_UAV_RWTYPED||x.Dimension!=D3D_SRV_DIMENSION_TEXTURE2D||x.BindCount!=1||x.BindPoint>=8||
                   std::string(x.Name)!="AFWNativeStore"+std::to_string(x.BindPoint))return false;
                stores|=1u<<x.BindPoint;continue;
            }
            if(FAILED(a->GetResourceBindingDescByName(x.Name,&y))||x.Type!=y.Type||x.BindPoint!=y.BindPoint||x.BindCount!=y.BindCount||
                x.Dimension!=y.Dimension||x.ReturnType!=y.ReturnType||x.NumSamples!=y.NumSamples)return false;
            if(x.Type!=D3D_SIT_CBUFFER)continue;
            auto ac=a->GetConstantBufferByName(x.Name),bc=b->GetConstantBufferByName(x.Name);D3D11_SHADER_BUFFER_DESC acd{},bcd{};
            if(FAILED(ac->GetDesc(&acd))||FAILED(bc->GetDesc(&bcd))||acd.Size!=bcd.Size)return false;
            for(UINT j=0;j<bcd.Variables;++j){auto bv=bc->GetVariableByIndex(j);D3D11_SHADER_VARIABLE_DESC avd{},bvd{};
                if(FAILED(bv->GetDesc(&bvd)))return false;if(!(bvd.uFlags&D3D_SVF_USED))continue;auto av=ac->GetVariableByName(bvd.Name);
                if(FAILED(av->GetDesc(&avd))||avd.StartOffset!=bvd.StartOffset||avd.Size!=bvd.Size||!afw_compact_shader::SameType(av->GetType(),bv->GetType()))return false;
            }
        }
        if(stores!=255)return false;
        for(UINT i=0;i<bd.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC x{};if(FAILED(b->GetInputParameterDesc(i,&x)))return false;
            bool found=false;for(UINT j=0;j<ad.InputParameters;++j){D3D11_SIGNATURE_PARAMETER_DESC y{};if(FAILED(a->GetInputParameterDesc(j,&y)))return false;
                if(!_stricmp(x.SemanticName,y.SemanticName)&&x.SemanticIndex==y.SemanticIndex&&x.ComponentType==y.ComponentType&&x.Mask==y.Mask&&x.SystemValueType==y.SystemValueType){found=true;break;}}
            if(!found)return false;
        }
        return true;
    }
    static bool Run(ID3D11DeviceContext* context,ID3D11DepthStencilView* nativeDepth,
        const Bytes& code,UINT eye,UINT width,UINT height,const JSON& command,std::string& failure){
        auto reject=[&](const char* reason){failure=reason;return false;};
        if(!context||!nativeDepth||code.empty()||eye>1||!width||width>8192||!height)return reject("native_store_arguments");
        const UINT kind=command.value("kind",0u);if(kind!=2&&kind!=3)return reject("native_store_draw_kind");
        if(afw_native_mirror::QueryGuard::Inspect(context).Blocked())return reject("native_store_query");
        Ptr<ID3D11Device> d;context->GetDevice(&d);Ptr<ID3D11Device1> d1;State state;
        if(FAILED(d.As(&d1))||FAILED(context->QueryInterface(IID_PPV_ARGS(&state.c))))return reject("native_store_interfaces");
        const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_1};D3D_FEATURE_LEVEL actual{};
        Ptr<ID3DDeviceContextState> scratch;
        if(FAILED(d1->CreateDeviceContextState(0,levels,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),&actual,&scratch)))return reject("native_store_context_level");
        Ptr<ID3D11Predicate> predicate;BOOL pred;context->GetPredication(&predicate,&pred);if(predicate)return reject("native_store_predication");
        Ptr<ID3D11DepthStencilState> ds;UINT stencil=0;context->OMGetDepthStencilState(&ds,&stencil);D3D11_DEPTH_STENCIL_DESC dd{};
        if(!ds)return reject("native_store_explicit_depth");ds->GetDesc(&dd);
        if(!dd.DepthEnable||dd.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ZERO||dd.StencilEnable)return reject("native_store_read_only_depth");
        Ptr<ID3D11BlendState> bs;float factors[4];UINT sampleMask;context->OMGetBlendState(&bs,factors,&sampleMask);
        D3D11_BLEND_DESC bd{};if(bs)bs->GetDesc(&bd);else for(auto& r:bd.RenderTarget)r.RenderTargetWriteMask=15;
        if(bd.AlphaToCoverageEnable)return reject("native_store_coverage_blend");
        if(!(sampleMask&1))return reject("native_store_sample_mask");
        bool merge=false;
        std::array<Ptr<ID3D11RenderTargetView>,8> rt;std::array<ID3D11RenderTargetView*,8> rr{};context->OMGetRenderTargets(8,rr.data(),nullptr);Attach(rt,rr);
        std::array<Ptr<ID3D11Texture2D>,8> logical,stored;std::array<Ptr<ID3D11UnorderedAccessView>,8> uav;
        for(UINT i=0;i<8;++i){
            if(!rt[i])return reject("native_store_eight_outputs");logical[i]=Texture(rt[i].Get());if(!logical[i])return reject("native_store_texture");
            D3D11_TEXTURE2D_DESC td{};logical[i]->GetDesc(&td);D3D11_RENDER_TARGET_VIEW_DESC vd{};rt[i]->GetDesc(&vd);
            const UINT channels=StoredChannels(vd.Format);if(!channels)return reject("native_store_channel_format");
            const auto& output=bd.RenderTarget[bd.IndependentBlendEnable?i:0];const UINT writes=output.RenderTargetWriteMask&channels;
            if(!Replaces(output,writes))return reject("native_store_destination_blend");
            merge|=writes!=channels;
            if(td.Width!=width||td.Height!=height||td.ArraySize!=1||td.MipLevels!=1||td.SampleDesc.Count!=1||td.SampleDesc.Quality||
                vd.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||vd.Texture2D.MipSlice)return reject("native_store_output_extent");
            D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support{vd.Format};
            if(FAILED(d->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&support,sizeof(support)))||
                !(support.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE))return reject("native_store_output_format");
            td.BindFlags=D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE;td.MiscFlags=td.CPUAccessFlags=0;td.Usage=D3D11_USAGE_DEFAULT;
            if(FAILED(d->CreateTexture2D(&td,nullptr,&stored[i])))return reject("native_store_output_allocation");
            D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};uv.Format=vd.Format;uv.ViewDimension=D3D11_UAV_DIMENSION_TEXTURE2D;
            if(FAILED(d->CreateUnorderedAccessView(stored[i].Get(),&uv,&uav[i])))return reject("native_store_output_view");
            context->CopyResource(stored[i].Get(),logical[i].Get());
        }
        auto nativeTexture=Texture(nativeDepth);if(!nativeTexture)return reject("native_store_depth_texture");
        D3D11_TEXTURE2D_DESC zd{};nativeTexture->GetDesc(&zd);D3D11_DEPTH_STENCIL_VIEW_DESC zv{};nativeDepth->GetDesc(&zv);
        if(zd.Width!=width*2||zd.Height!=height||zd.ArraySize!=1||zd.MipLevels!=1||zd.SampleDesc.Count!=1||zd.SampleDesc.Quality||
            zv.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D||zv.Texture2D.MipSlice)return reject("native_store_depth_extent");
        zd.BindFlags=D3D11_BIND_DEPTH_STENCIL;zd.Usage=D3D11_USAGE_DEFAULT;zd.MiscFlags=zd.CPUAccessFlags=0;
        Ptr<ID3D11Texture2D> z;Ptr<ID3D11DepthStencilView> depth;
        if(FAILED(d->CreateTexture2D(&zd,nullptr,&z))||FAILED(d->CreateDepthStencilView(z.Get(),&zv,&depth)))return reject("native_store_depth_allocation");
        context->CopyResource(z.Get(),nativeTexture.Get());
        UINT count=1;D3D11_VIEWPORT vp{};context->RSGetViewports(&count,&vp);
        if(count!=1||vp.TopLeftX||vp.TopLeftY||vp.Width!=float(width)||vp.Height!=float(height))return reject("native_store_viewport");
        D3D11_RECT sc{};count=1;context->RSGetScissorRects(&count,&sc);
        if(count!=1||!afw_compact_work::BoundedScissor(sc,width,height))return reject("native_store_scissor");
        Ptr<ID3D11RasterizerState> rs;context->RSGetState(&rs);D3D11_RASTERIZER_DESC rd{};
        if(!rs)return reject("native_store_explicit_raster");rs->GetDesc(&rd);rd.ScissorEnable=TRUE;
        Ptr<ID3D11RasterizerState> raster;if(FAILED(d->CreateRasterizerState(&rd,&raster)))return reject("native_store_raster");
        Ptr<ID3D11VertexShader> vs;UINT classes=0;context->VSGetShader(&vs,nullptr,&classes);if(!vs||classes)return reject("native_store_vertex");
        Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> domain;
        context->GSGetShader(&gs,nullptr,&classes);if(gs||classes)return reject("native_store_geometry");
        context->HSGetShader(&hs,nullptr,&classes);if(hs||classes)return reject("native_store_hull");
        context->DSGetShader(&domain,nullptr,&classes);if(domain||classes)return reject("native_store_domain");
        Ptr<ID3D11InputLayout> layout;context->IAGetInputLayout(&layout);D3D11_PRIMITIVE_TOPOLOGY topology;context->IAGetPrimitiveTopology(&topology);
        std::array<ID3D11Buffer*,32> vbRaw{};std::array<Ptr<ID3D11Buffer>,32> vb;std::array<UINT,32> strides{},offsets{};
        context->IAGetVertexBuffers(0,32,vbRaw.data(),strides.data(),offsets.data());Attach(vb,vbRaw);
        Ptr<ID3D11Buffer> index;DXGI_FORMAT indexFormat{};UINT indexOffset=0;context->IAGetIndexBuffer(&index,&indexFormat,&indexOffset);
        struct Stage {std::array<Ptr<ID3D11Buffer>,14> cb;std::array<UINT,14> first{},size{};
            std::array<Ptr<ID3D11ShaderResourceView>,128> srv;std::array<Ptr<ID3D11SamplerState>,16> sampler;};
        std::array<Stage,2> stages;
        for(UINT i=0;i<2;++i){auto& s=stages[i];std::array<ID3D11Buffer*,14> cb{};std::array<ID3D11ShaderResourceView*,128> sr{};std::array<ID3D11SamplerState*,16> sa{};
            if(!i){state.c->VSGetConstantBuffers1(0,14,cb.data(),s.first.data(),s.size.data());context->VSGetShaderResources(0,128,sr.data());context->VSGetSamplers(0,16,sa.data());}
            else{state.c->PSGetConstantBuffers1(0,14,cb.data(),s.first.data(),s.size.data());context->PSGetShaderResources(0,128,sr.data());context->PSGetSamplers(0,16,sa.data());}
            Attach(s.cb,cb);Attach(s.srv,sr);Attach(s.sampler,sa);
        }
        state.c->SwapDeviceContextState(scratch.Get(),&state.previous);
        D3D11_FEATURE_DATA_D3D11_OPTIONS2 options{};
        if(FAILED(d->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2,&options,sizeof(options)))||!options.ROVsSupported)return reject("native_store_rov_capability");
        Ptr<ID3D11PixelShader> pixel;if(FAILED(d->CreatePixelShader(code.data(),code.size(),nullptr,&pixel)))return reject("native_store_pixel_creation");
        auto rawUav=Raw(uav);context->OMSetRenderTargetsAndUnorderedAccessViews(0,nullptr,depth.Get(),0,8,rawUav.data(),nullptr);
        context->OMSetDepthStencilState(ds.Get(),stencil);context->OMSetBlendState(nullptr,nullptr,sampleMask);
        vp.TopLeftX=0;vp.Width=float(width*2);sc.left+=eye*width;sc.right+=eye*width;
        context->RSSetState(raster.Get());context->RSSetViewports(1,&vp);context->RSSetScissorRects(1,&sc);
        context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(pixel.Get(),nullptr,0);
        context->IASetInputLayout(layout.Get());context->IASetPrimitiveTopology(topology);context->IASetVertexBuffers(0,32,vbRaw.data(),strides.data(),offsets.data());context->IASetIndexBuffer(index.Get(),indexFormat,indexOffset);
        for(UINT i=0;i<2;++i){auto& s=stages[i];auto cb=Raw(s.cb);auto sr=Raw(s.srv);auto sa=Raw(s.sampler);
            if(!i){state.c->VSSetConstantBuffers1(0,14,cb.data(),s.first.data(),s.size.data());context->VSSetShaderResources(0,128,sr.data());context->VSSetSamplers(0,16,sa.data());}
            else{state.c->PSSetConstantBuffers1(0,14,cb.data(),s.first.data(),s.size.data());context->PSSetShaderResources(0,128,sr.data());context->PSSetSamplers(0,16,sa.data());}
        }
        if(kind==2)context->DrawIndexedInstanced(command.at("count"),command.at("instances").get<UINT>()/2,command.at("start"),command.at("base"),command.at("firstInstance"));
        else context->DrawInstanced(command.at("count"),command.at("instances").get<UINT>()/2,command.at("start"),command.at("firstInstance"));
        context->ClearState();
        if(merge){if(!Merge(d.Get(),context,width,height,stored,rt,bd))return reject("native_store_mask_merge");}
        else for(UINT i=0;i<8;++i)context->CopyResource(logical[i].Get(),stored[i].Get());
        return true;
    }
};
}
