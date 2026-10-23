#pragma once
#include "../src/AFWCompactDrawBindings.h"

static afw_compact_trial::JSON WaterBindingFixture(ID3D11Device* device,ID3D11DeviceContext* context){
    using afw_compact_trial::JSON;
    using afw_compact_trial::WaterInputs;
    using afw_compact_trial::DrawBindings;
    using afw_compact_trial::Texture;
    auto make=[&](UINT width,UINT height,DXGI_FORMAT format){
        D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=format;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        Ptr<ID3D11Texture2D> t;HR(device->CreateTexture2D(&d,nullptr,&t),"binding texture");return t;
    };
    auto srv=[&](ID3D11Texture2D* t){Ptr<ID3D11ShaderResourceView> v;HR(device->CreateShaderResourceView(t,nullptr,&v),"binding SRV");return v;};
    auto rtv=[&](ID3D11Texture2D* t){Ptr<ID3D11RenderTargetView> v;HR(device->CreateRenderTargetView(t,nullptr,&v),"binding RTV");return v;};
    auto rule=[&](ID3D11Texture2D* t,UINT id){
        afw_compact_resources::Allocation a;a.native=t;t->GetDesc(&a.rule.native);a.rule.compact=a.rule.native;
        a.rule.compact.Width=(a.rule.native.Width+1)/2;a.rule.key={afw_compact_targets::Kind::Provider,id};
        a.rule.storage=afw_compact_work::Storage::CompactScene;return a;
    };
    const char* source=R"(
Texture2D<float4> refraction:register(t1);Texture2D<float4> reflection:register(t10);
float4 vs(uint i:SV_VertexID):SV_Position{float2 uv=float2((i<<1)&2,i&2);return float4(uv*float2(2,-2)+float2(-1,1),0,1);}
float4 ps(float4 p:SV_Position):SV_Target{return refraction.Load(int3(p.xy,0))+reflection.Load(int3(0,0,0))*.25;}
)";
    Ptr<ID3DBlob> vsCode,psCode,error;
    HR(D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,"vs","vs_5_0",0,0,&vsCode,&error),"binding VS compile");
    HR(D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,"ps","ps_5_0",0,0,&psCode,&error),"binding PS compile");
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    HR(device->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"binding VS");
    HR(device->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"binding PS");
    JSON cases=JSON::array();
    for(UINT w:{257u,3647u}){
        context->ClearState();const UINT h=3;const uint64_t generation=196;
        auto main=make(2*w,h,DXGI_FORMAT_R11G11B10_FLOAT),nativeOutput=make(2*w,h,DXGI_FORMAT_R11G11B10_FLOAT);
        auto referenceOutput=make(2*w,h,DXGI_FORMAT_R11G11B10_FLOAT),reflection=make(w,h,DXGI_FORMAT_R16G16B16A16_FLOAT);
        D3D11_TEXTURE2D_DESC snap{};main->GetDesc(&snap);snap.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        Ptr<ID3D11Texture2D> snapshot;HR(device->CreateTexture2D(&snap,nullptr,&snapshot),"binding native snapshot");
        std::array<Ptr<ID3D11Texture2D>,2> owned{make(w,h,DXGI_FORMAT_R11G11B10_FLOAT),make(w,h,DXGI_FORMAT_R11G11B10_FLOAT)};
        const float poison[]{32,64,128,0};context->ClearRenderTargetView(rtv(main.Get()).Get(),poison);
        context->ClearRenderTargetView(rtv(nativeOutput.Get()).Get(),poison);context->CopyResource(referenceOutput.Get(),nativeOutput.Get());
        context->CopyResource(snapshot.Get(),main.Get());
        for(unsigned eye=0;eye<2;++eye){const float scale=float(1u<<eye),value[]{scale,2*scale,4*scale,0};context->ClearRenderTargetView(rtv(owned[eye].Get()).Get(),value);}
        std::vector<afw_native_targets::Slot> slots{{afw_native_targets::Kind::Color,1,main}};
        afw_compact_trial::Rules rules;rules.width=2*w;rules.height=h;rules.waterInputs=true;
        WaterInputs water;water.Reset(2*w,h);afw_native_resource::Operation copy{afw_native_resource::Kind::Copy};copy.source=main.Get();copy.destination=snapshot.Get();
        Check(water.Capture(context,rules,slots,copy,{owned[0].Get(),owned[1].Get()}),"binding owned snapshot");
        std::array<afw_compact_resources::Map,2> maps;
        std::array<afw_compact_resources::Allocation,2> allocations{rule(nativeOutput.Get(),0),rule(reflection.Get(),1)};
        for(unsigned eye=0;eye<2;++eye){
            Check(maps[eye].Prepare(device,generation,allocations),"binding map");
            const float scale=float(1u<<eye),value[]{4*scale,8*scale,16*scale,0};
            context->ClearRenderTargetView(rtv(maps[eye].Texture(reflection.Get())).Get(),value);
        }
        auto nativeRefraction=srv(snapshot.Get()),nativeReflection=srv(reflection.Get());auto nativeRT=rtv(nativeOutput.Get());
        auto bindNative=[&](){
            context->OMSetRenderTargets(1,nativeRT.GetAddressOf(),nullptr);
            context->PSSetShaderResources(1,1,nativeRefraction.GetAddressOf());
            context->PSSetShaderResources(6,1,nativeReflection.GetAddressOf());
            context->PSSetShaderResources(10,1,nativeReflection.GetAddressOf());
            context->PSSetShaderResources(120,1,nativeRefraction.GetAddressOf());
        };
        auto restored=[&](){
            for(UINT slot:{1u,6u,10u,120u}){Ptr<ID3D11ShaderResourceView> v;context->PSGetShaderResources(slot,1,&v);
                Check(v==(slot==1||slot==120?nativeRefraction:nativeReflection),"native SRV restored after composite scope");}
            Ptr<ID3D11RenderTargetView> out;context->OMGetRenderTargets(1,&out,nullptr);Check(out==nativeRT,"native output restored");
            Check(!maps[0].Busy()&&!maps[1].Busy(),"map leases released");
        };
        afw_compact_resources::Inputs inputs;inputs.stage[1].set(10);
        bindNative();
        // Reproduce V195's ordering as a negative control: children restore
        // saved null bindings after the outer scope restores the native SRVs.
        {
            afw_compact_resources::BindingScope outer;Check(outer.Begin(context,maps[0],generation,inputs,false),"legacy outer");
            WaterInputs::RefractionLease child;Check(child.Begin(context,water,nativeRefraction.Get(),0),"legacy refraction");
            afw_compact_trial::InactiveMaterialLease inactive;inactive.Begin(context);outer.End();
        }
        Ptr<ID3D11ShaderResourceView> lost1,lost6;context->PSGetShaderResources(1,1,&lost1);context->PSGetShaderResources(6,1,&lost6);
        Check(!lost1&&!lost6,"negative control reproduces lost native bindings");bindNative();
        context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D11_VIEWPORT viewport{0,0,float(w),float(h),0,1};context->RSSetViewports(1,&viewport);
        for(unsigned draw=0;draw<78;++draw)for(unsigned eye=0;eye<2;++eye){
            {
                DrawBindings scope;Check(scope.Begin(context,maps[eye],generation,inputs,&water,nativeRefraction.Get(),eye,true),"consecutive water binding");
                Ptr<ID3D11ShaderResourceView> a,b,z;context->PSGetShaderResources(1,1,&a);context->PSGetShaderResources(10,1,&b);context->PSGetShaderResources(6,1,&z);
                Check(Texture(a.Get()).Get()==water.Resolve(nativeRefraction.Get(),eye)&&
                    Texture(b.Get()).Get()==maps[eye].Texture(reflection.Get())&&!z,"per-eye inputs and inactive slot");
                context->Draw(3,0);
                if(draw%2==0){scope.End();scope.End();}
            }
            // Deliberately no native SRV rebind between commands or eyes.
            restored();
        }
        auto earlyReturn=[&](){DrawBindings scope;Check(scope.Begin(context,maps[0],generation,inputs,&water,nativeRefraction.Get(),0,true),"early return begin");};
        earlyReturn();restored();
        DrawBindings rejected;Check(!rejected.Begin(context,maps[0],generation,inputs,&water,nativeReflection.Get(),0,true),"bad refraction rejects after outer begin");restored();
        Check(!rejected.Begin(context,maps[0],generation+1,inputs,&water,nativeRefraction.Get(),0,true),"bad generation rejects");restored();
        Check(rejected.Begin(context,maps[0],generation,inputs,&water,nativeRefraction.Get(),0,true),"reuse rejected scope");
        Check(!rejected.Begin(context,maps[0],generation,inputs,&water,nativeRefraction.Get(),0,true),"overlap rejects without ending current scope");rejected.End();restored();
        JSON comparisons=JSON::array();
        for(unsigned eye=0;eye<2;++eye){
            auto expected=make(w,h,DXGI_FORMAT_R11G11B10_FLOAT);const float scale=float(1u<<eye),value[]{2*scale,4*scale,8*scale,0};
            context->ClearRenderTargetView(rtv(expected.Get()).Get(),value);
            auto comparison=afw_compact_trial::SceneComparison::Compare(context,expected.Get(),maps[eye].Texture(nativeOutput.Get()));
            Check(comparison.value("available",false)&&comparison["changedBytes"]==0,"consecutive draws sample correct owned eyes");comparisons.push_back(comparison);
        }
        auto unchanged=afw_compact_trial::SceneComparison::Compare(context,referenceOutput.Get(),nativeOutput.Get());
        Check(unchanged.value("available",false)&&unchanged["changedBytes"]==0,"native color not written");
        cases.push_back({{"width",w},{"drawsPerEye",78},{"oldOrderReproduced",true},{"nativeStateRestored",true},
            {"earlyExitsRestored",true},{"nativeColorUnchanged",true},{"eyes",comparisons}});
        context->ClearState();
    }
    return {{"passed",true},{"cases",cases}};
}
