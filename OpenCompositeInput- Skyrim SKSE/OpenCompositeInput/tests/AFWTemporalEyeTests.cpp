#include "AFWCompactFeatureFixture.h"
#include "../src/AFWPreviousEyeConstants.h"
#include "../src/AFWCompactAlphaHistory.h"
#include "../src/AFWCompactExposureHistory.h"
#include "../src/AFWCompactVolumetricHistory.h"
#include "../src/AFWCompactWaterHistory.h"
#include "../src/AFWCompactDepthStream.h"
#include <chrono>
#include <thread>
using afw_compact_trial::JSON;
using afw_compact_trial::AlphaHistory;
using afw_compact_trial::ExposureHistory;
using afw_compact_trial::VolumetricHistory;
using afw_compact_trial::WaterHistory;
using afw_compact_trial::PreviousEyeConstants;
using afw_compact_trial::UploadReader;

static Ptr<ID3D11Texture2D> Image(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,UINT bytes,uint8_t value=0){
    D3D11_TEXTURE2D_DESC desc{};desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;desc.Format=format;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|(format==DXGI_FORMAT_R32_TYPELESS?D3D11_BIND_DEPTH_STENCIL:D3D11_BIND_RENDER_TARGET);
    std::vector<uint8_t> data(w*h*bytes,value);D3D11_SUBRESOURCE_DATA initial{data.data(),w*bytes};Ptr<ID3D11Texture2D> image;
    HR(d->CreateTexture2D(&desc,&initial,&image),"temporal image");return image;
}
static void Value(ID3D11DeviceContext* c,ID3D11Texture2D* image,UINT bytes,uint8_t value){
    D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);std::vector<uint8_t> data(desc.Width*desc.Height*bytes,value);
    c->UpdateSubresource(image,0,nullptr,data.data(),desc.Width*bytes,0);
}
static void CheckValue(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* image,UINT bytes,uint8_t value){
    D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);const UINT w=desc.Width,h=desc.Height;
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&desc,nullptr,&staging),"temporal readback");c->CopyResource(staging.Get(),image);
    D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"temporal map");
    for(UINT y=0;y<h;++y)for(UINT x=0;x<w*bytes;++x)Check(static_cast<uint8_t*>(m.pData)[y*m.RowPitch+x]==value,"previous real-eye pixels");
    c->Unmap(staging.Get(),0);
}
static unsigned Histories(ID3D11Device* d,ID3D11DeviceContext* c){
    unsigned cases=0;const UINT w=17,h=9;
    for(unsigned start=0;start<2;++start){
        AlphaHistory alpha;ExposureHistory exposure;VolumetricHistory volume;WaterHistory water;
        auto nativeAlpha=Image(d,2*w,h,DXGI_FORMAT_R11G11B10_FLOAT,4);
        std::array<Ptr<ID3D11Texture2D>,2> nativeExposure{Image(d,2,2,DXGI_FORMAT_R11G11B10_FLOAT,4),Image(d,2,2,DXGI_FORMAT_R11G11B10_FLOAT,4)};
        auto nativeLight=Image(d,2*w,h,DXGI_FORMAT_R16_FLOAT,2),nativeDepth=Image(d,2*w,h,DXGI_FORMAT_R32_TYPELESS,4);
        std::array<Ptr<ID3D11Texture2D>,2> pair{Image(d,2*w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,8),Image(d,2*w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,8)};
        for(unsigned frame=0;frame<4;++frame){
            unsigned eye=start^(frame&1);afw_compact_work::Eyes eyes(1u<<eye);const uint8_t prior=uint8_t(20+frame-1),now=uint8_t(20+frame);
            alpha.Begin(100+frame,w,h,eyes,true);exposure.Begin(100+frame,w,h,eyes,true);volume.Begin(100+frame,w,h,eyes,true);
            Check(water.Begin(100+frame,w,h,pair,eyes,true),"water eye begin");
            for(auto description:{alpha.Describe(),exposure.Describe(),volume.Describe(),water.Describe()}){
                Check(description["bootstrap"]==(frame==0)&&description["ready"]==(frame!=0),"single bootstrap for alternating history");
                Check(description["historyPolicy"]=="previous_real_eye","explicit real-eye history policy");
                if(frame)Check(description["sourceEye"]==(1-eye)&&description["previousFrame"]==99+frame,"immediate previous real eye");
            }
            std::array<Ptr<ID3D11Texture2D>,2> a{},e{},l{},z{},input{},output{};
            a[eye]=Image(d,w,h,DXGI_FORMAT_R11G11B10_FLOAT,4);e[eye]=Image(d,1,2,DXGI_FORMAT_R11G11B10_FLOAT,4);
            l[eye]=Image(d,w,h,DXGI_FORMAT_R16_FLOAT,2);z[eye]=Image(d,w,h,DXGI_FORMAT_R32_TYPELESS,4);
            input[eye]=Image(d,w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,8);output[eye]=Image(d,w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,8);
            if(frame){
                Check(alpha.Import(c,nativeAlpha.Get(),eye,a[eye].Get()),"alpha cross-eye import");CheckValue(d,c,a[eye].Get(),4,prior);
                Check(exposure.Import(c,nativeExposure[(frame-1)&1].Get(),eye,e[eye].Get()),"exposure cross-eye import");CheckValue(d,c,e[eye].Get(),4,prior);
                Check(volume.Import(c,nativeLight.Get(),1,eye,l[eye].Get()),"volume cross-eye import");CheckValue(d,c,l[eye].Get(),2,prior);
                Check(volume.Import(c,nativeDepth.Get(),6,eye,z[eye].Get()),"previous depth cross-eye import");CheckValue(d,c,z[eye].Get(),4,prior);
                Check(!alpha.Import(c,nativeAlpha.Get(),1-eye,a[eye].Get()),"inactive history destination rejected");
            }
            Ptr<ID3D11RenderTargetView> clear;HR(d->CreateRenderTargetView(pair[frame&1].Get(),nullptr,&clear),"water clear view");
            const float zero[4]{};c->ClearRenderTargetView(clear.Get(),zero);Check(water.Clear(clear.Get(),zero),"water producer clear");
            Ptr<ID3D11ShaderResourceView> previous;HR(d->CreateShaderResourceView(pair[1-(frame&1)].Get(),nullptr,&previous),"water previous view");
            Check(water.Load(c,previous.Get(),input),"water cross-eye load");CheckValue(d,c,input[eye].Get(),8,frame?prior:0);
            Value(c,a[eye].Get(),4,now);Value(c,e[eye].Get(),4,now);Value(c,l[eye].Get(),2,now);Value(c,z[eye].Get(),4,now);Value(c,output[eye].Get(),8,now);
            Check(alpha.Commit(nativeAlpha.Get(),a)&&exposure.Commit(nativeExposure[frame&1].Get(),e)&&volume.Commit(nativeLight.Get(),nativeDepth.Get(),l,z),"commit current eye only");
            Check(water.Produced(pair[frame&1].Get())&&water.Commit(output,true),"water commit current eye");++cases;
        }
        afw_compact_work::Eyes eyes(1u<<start);alpha.Begin(110,w,h,eyes,true);exposure.Begin(110,w,h,eyes,true);volume.Begin(110,w,h,eyes,true);
        Check(water.Begin(110,w,h,pair,eyes,true),"discontinuous water allocation remains recognized");
        for(auto description:{alpha.Describe(),exposure.Describe(),volume.Describe(),water.Describe()})
            Check(!description["bootstrap"].get<bool>()&&!description["ready"].get<bool>(),"missing frames cannot silently rebootstrap");
        alpha.Begin(111,w,h,eyes,false);exposure.Begin(111,w,h,eyes,false);volume.Begin(111,w,h,eyes,false);
        Check(water.Begin(111,w,h,pair,eyes,false),"explicit fixed policy reset");
        for(auto description:{alpha.Describe(),exposure.Describe(),volume.Describe(),water.Describe()})
            Check(description["bootstrap"].get<bool>()&&description["historyPolicy"]=="fixed_eye","policy changes explicitly reset history");
    }
    return cases;
}
static JSON PooledHistories(ID3D11Device* d,ID3D11DeviceContext* c){
    using afw_compact_resources::TextureStorage;using afw_compact_resources::Map;
    using afw_compact_resources::Allocation;using afw_compact_resources::ImageLeases;constexpr UINT w=17,h=9;
    auto rule=[&](ID3D11Texture2D* image,UINT width,UINT id){Allocation a;a.native=image;
        a.rule.key={afw_compact_targets::Kind::Provider,id};a.rule.storage=afw_compact_work::Storage::CompactScene;
        image->GetDesc(&a.rule.native);a.rule.compact=a.rule.native;a.rule.compact.Width=width;return a;};
    // Reproduce V289's first failing boundary: a COM reference alone does not
    // stop the pool from reissuing the history as its own import destination.
    {
        auto native=Image(d,2*w,h,DXGI_FORMAT_R11G11B10_FLOAT,4);auto a=rule(native.Get(),w,0);
        auto storage=std::make_shared<TextureStorage>();Map map;AlphaHistory history;
        history.Begin(500,w,h,afw_compact_work::Eyes(1),true);Check(map.Prepare(d,1,{&a,1},{},storage),"unleased control map");
        std::array<Ptr<ID3D11Texture2D>,2> eyes;eyes[0]=map.Texture(native.Get());
        Check(history.Commit(native.Get(),eyes)&&map.Reset(),"unleased control history");
        history.Begin(501,w,h,afw_compact_work::Eyes(2),true);Check(map.Prepare(d,2,{&a,1},{},storage),"unleased next generation");
        Check(map.Texture(native.Get())==eyes[0].Get()&&!history.Import(c,native.Get(),1,map.Texture(native.Get())),"V289 alpha self-import regression reproduced");
    }
    uint64_t steady=0;unsigned frames=0;
    for(unsigned start=0;start<2;++start){
        auto storage=std::make_shared<TextureStorage>();AlphaHistory alpha;ExposureHistory exposure;VolumetricHistory volume;WaterHistory water;
        auto nativeAlpha=Image(d,2*w,h,DXGI_FORMAT_R11G11B10_FLOAT,4);
        std::array<Ptr<ID3D11Texture2D>,2> nativeExposure{Image(d,2,2,DXGI_FORMAT_R11G11B10_FLOAT,4),Image(d,2,2,DXGI_FORMAT_R11G11B10_FLOAT,4)};
        auto nativeLight=Image(d,2*w,h,DXGI_FORMAT_R16_FLOAT,2),nativeDepth=Image(d,2*w,h,DXGI_FORMAT_R32_TYPELESS,4);
        std::array<Ptr<ID3D11Texture2D>,2> pair{Image(d,2*w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,8),Image(d,2*w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,8)};
        for(unsigned frame=0;frame<64;++frame){
            const unsigned eye=start^(frame&1);afw_compact_work::Eyes active(1u<<eye);const uint8_t now=uint8_t(20+frame),prior=now-1;
            alpha.Begin(100+frame,w,h,active,true);exposure.Begin(100+frame,w,h,active,true);volume.Begin(100+frame,w,h,active,true);
            Check(water.Begin(100+frame,w,h,pair,active,true),"pooled water begin");
            const std::array<Allocation,6> rules{rule(nativeAlpha.Get(),w,0),rule(nativeExposure[frame&1].Get(),1,1),rule(nativeLight.Get(),w,2),
                rule(nativeDepth.Get(),w,3),rule(pair[frame&1].Get(),w,4),rule(pair[1-(frame&1)].Get(),w,5)};
            Map map;Check(map.Prepare(d,frame+1,rules,{},storage),"pooled temporal maps");
            std::array<Ptr<ID3D11Texture2D>,2> a,e,l,z,input,output;
            a[eye]=map.Texture(nativeAlpha.Get());e[eye]=map.Texture(nativeExposure[frame&1].Get());l[eye]=map.Texture(nativeLight.Get());z[eye]=map.Texture(nativeDepth.Get());
            input[eye]=map.Texture(pair[1-(frame&1)].Get());output[eye]=map.Texture(pair[frame&1].Get());
            if(frame){Check(alpha.Import(c,nativeAlpha.Get(),eye,a[eye].Get()),"leased alpha import");CheckValue(d,c,a[eye].Get(),4,prior);
                Check(exposure.Import(c,nativeExposure[(frame-1)&1].Get(),eye,e[eye].Get()),"leased exposure import");CheckValue(d,c,e[eye].Get(),4,prior);
                Check(volume.Import(c,nativeLight.Get(),1,eye,l[eye].Get()),"leased volume import");CheckValue(d,c,l[eye].Get(),2,prior);
                Check(volume.Import(c,nativeDepth.Get(),6,eye,z[eye].Get()),"leased volume depth import");CheckValue(d,c,z[eye].Get(),4,prior);}
            Ptr<ID3D11RenderTargetView> clear;HR(d->CreateRenderTargetView(pair[frame&1].Get(),nullptr,&clear),"pooled water clear");const float zero[4]{};
            Check(water.Clear(clear.Get(),zero),"pooled water clear observed");Ptr<ID3D11ShaderResourceView> previous;
            HR(d->CreateShaderResourceView(pair[1-(frame&1)].Get(),nullptr,&previous),"pooled water input");Check(water.Load(c,previous.Get(),input),"leased water history import");
            CheckValue(d,c,input[eye].Get(),8,frame?prior:0);
            Value(c,a[eye].Get(),4,now);Value(c,e[eye].Get(),4,now);Value(c,l[eye].Get(),2,now);Value(c,z[eye].Get(),4,now);Value(c,output[eye].Get(),8,now);
            auto leases=[&](ID3D11Texture2D* native){ImageLeases v;v[eye]=map.Pin(native);Check(bool(v[eye]),"producer texture leased");return v;};
            Check(alpha.Commit(nativeAlpha.Get(),a,leases(nativeAlpha.Get()))&&exposure.Commit(nativeExposure[frame&1].Get(),e,leases(nativeExposure[frame&1].Get()))&&
                volume.Commit(nativeLight.Get(),nativeDepth.Get(),l,z,leases(nativeLight.Get()),leases(nativeDepth.Get())),"leased temporal commit");
            Check(water.Produced(pair[frame&1].Get())&&water.Commit(output,true,leases(pair[frame&1].Get())),"leased water commit");
            Check(map.Reset(),"pooled producer maps reset while histories retain their leases");
            Check(storage->Pinned()==5,"all five retained temporal planes protected");
            if(frame==3)steady=storage->Allocations();
            if(frame>=3)Check(storage->Allocations()==steady&&steady<=12,"all temporal producers reach bounded allocation set");++frames;
        }
        alpha.Reset();exposure.Reset();volume.Reset();water.Reset();Check(storage->Pinned()==0,"history reset releases pooled textures");
    }
    // Exercise the actual DepthStream commit wiring, not just optional Commit
    // parameters in isolated history objects.
    {
        afw_compact_trial::DepthStream stream;stream.EnableProducerStorage(true);AlphaHistory history;
        auto alpha=Image(d,2*w,h,DXGI_FORMAT_R11G11B10_FLOAT,4),depth=Image(d,2*w,h,DXGI_FORMAT_R32_TYPELESS,4);
        std::vector<afw_native_targets::Slot> slots{{afw_native_targets::Kind::Depth,0,depth},{afw_native_targets::Kind::Color,3,alpha}};
        afw_compact_trial::Rules rules;rules.width=2*w;rules.height=h;rules.reflections=true;rules.followRealEyeHistory=true;
        rules.keys[{1,0}]=DXGI_FORMAT_R32_TYPELESS;rules.keys[{0,3}]=DXGI_FORMAT_R11G11B10_FLOAT;
        Ptr<ID3D11RenderTargetView> view;HR(d->CreateRenderTargetView(alpha.Get(),nullptr,&view),"stream alpha clear view");const float zero[4]{};const std::array<UINT,1> colors{3};
        for(UINT frame=0;frame<64;++frame){const UINT eye=frame&1;rules.eyes=afw_compact_work::Eyes(1u<<eye);
            Check(stream.Begin(c,rules,slots,frame+1,colors,false,nullptr,200+frame,&history),"pooled stream begin");
            afw_native_resource::Operation clear{afw_native_resource::Kind::ClearColor};clear.view=view.Get();clear.data=zero;stream.Operation(c,rules,slots,clear);
            auto current=stream.Get(alpha.Get(),eye);Check(current,"stream alpha initialized");
            if(frame){Check(history.Import(c,alpha.Get(),eye,current),"actual stream retained history does not self-alias");CheckValue(d,c,current,4,uint8_t(29+frame));}
            Value(c,current,4,uint8_t(30+frame));Check(stream.CommitAlphaHistory()&&history.Describe()["storageLeases"]==1,"actual stream pins committed alpha");
        }
        stream.Reset();history.Reset();
    }
    c->ClearState();return {{"passed",true},{"frames",frames},{"streamFrames",64},{"unleasedSelfImportReproduced",true},
        {"allTemporalPixelsExact",true},{"leasesReleasedOnReset",true},{"steadyAllocations",steady}};
}
static void ConstantsMotion(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& native){
    Includes includes{ };includes.native=native;
    auto code=Compile(includes,R"(
#include "Common/VR.hlsli"
#include "Common/MotionBlur.hlsli"
cbuffer Object : register(b2) {
 row_major float3x4 World[2]; row_major float3x4 PreviousWorld[2];
 float3 PreviousBonesPivot[2]; float4 Sentinel[2]; uint Eye; float3 Position;
};
RWStructuredBuffer<float4> Output : register(u0);
[numthreads(1,1,1)] void main() {
 float4 current=float4(mul(World[Eye],float4(Position,1)),1);
 float4 previous=float4(mul(PreviousWorld[Eye],float4(Position,1))+PreviousBonesPivot[Eye],1);
 Output[0]=float4(MotionBlur::GetSSMotionVector(current,previous,Eye),Sentinel[Eye].xy);
 Output[1]=FrameBuffer::CameraPreviousPosAdjust[Eye];
}
)",-1,{{"VR",nullptr}},"cs_5_0");
    auto bytes=afw_compact_shader::Bytes(::Bytes(code.Get()).begin(),::Bytes(code.Get()).end());Ptr<ID3D11ComputeShader> shader;
    HR(d->CreateComputeShader(bytes.data(),bytes.size(),nullptr,&shader),"temporal compute");
    float world[24]{},previous[24]{},camera[32]{},previousCamera[32]{};
    for(unsigned eye=0;eye<2;++eye){for(unsigned i=0;i<3;++i){world[eye*12+i*4+i]=1;previous[eye*12+i*4+i]=1;}
        for(unsigned i=0;i<4;++i){camera[eye*16+i*5]=1;previousCamera[eye*16+i*5]=1;}
        world[eye*12+3]=.1f+.05f*eye;previous[eye*12+3]=.02f+.01f*eye;
        camera[eye*16+3]=eye?.1f:-.1f;previousCamera[eye*16+3]=eye?.12f:-.12f;}
    float pivots[8]{.01f,.02f,0,0,.03f,.04f,0,0},sentinels[8]{11,12,13,14,21,22,23,24},adjusts[8]{1,2,3,4,5,6,7,8},position[3]{.15f,.25f,.5f};
    D3D11_BUFFER_DESC outputDesc{};outputDesc.ByteWidth=32;outputDesc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    outputDesc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;outputDesc.StructureByteStride=16;
    Ptr<ID3D11Buffer> output;HR(d->CreateBuffer(&outputDesc,nullptr,&output),"motion output");
    Ptr<ID3D11UnorderedAccessView> view;HR(d->CreateUnorderedAccessView(output.Get(),nullptr,&view),"motion UAV");
    PreviousEyeConstants owner;
    for(UINT prefix:{0u,256u})for(unsigned eye=0;eye<2;++eye){
        Constants values(code.Get());values.Set("World",world,sizeof(world));values.Set("PreviousWorld",previous,sizeof(previous));
        values.Set("PreviousBonesPivot",pivots,sizeof(pivots));values.Set("Sentinel",sentinels,sizeof(sentinels));values.Set("Eye",&eye,sizeof(eye));values.Set("Position",position,sizeof(position));
        values.Set("CameraViewProjUnjittered",camera,sizeof(camera));values.Set("CameraPreviousViewProjUnjittered",previousCamera,sizeof(previousCamera));values.Set("CameraPreviousPosAdjust",adjusts,sizeof(adjusts));
        std::map<ID3D11Buffer*,afw_compact_shader::Bytes> uploads;std::map<UINT,Ptr<ID3D11Buffer>> originals;
        Ptr<ID3D11DeviceContext1> c1;HR(c->QueryInterface(IID_PPV_ARGS(&c1)),"ranged constant context");
        for(auto& cb:values.cbs){D3D11_BUFFER_DESC desc{};const UINT range=UINT((cb.bytes.size()+255)&~255u);desc.ByteWidth=prefix+range;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            std::vector<uint8_t> payload(desc.ByteWidth);memcpy(payload.data()+prefix,cb.bytes.data(),cb.bytes.size());
            D3D11_SUBRESOURCE_DATA initial{payload.data()};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&desc,&initial,&b),"motion constants");
            originals[cb.slot]=b;uploads[b.Get()]=payload;auto raw=b.Get();UINT first=prefix/16,count=range/16;c1->CSSetConstantBuffers1(cb.slot,1,&raw,&first,&count);}
        const UploadReader reader=[&](ID3D11Buffer* b)->const afw_compact_shader::Bytes*{auto found=uploads.find(b);return found==uploads.end()?nullptr:&found->second;};
        c->CSSetShader(shader.Get(),nullptr,0);
        {PreviousEyeConstants::Scope scope;const bool begun=scope.Begin(owner,c,{nullptr,nullptr,&bytes},reader,eye,1-eye);
            if(!begun)std::cerr<<owner.Report().dump()<<'\n';Check(begun,"previous eye constants begin");
            auto raw=view.Get();c->CSSetUnorderedAccessViews(0,1,&raw,nullptr);c->Dispatch(1,1,1);raw=nullptr;c->CSSetUnorderedAccessViews(0,1,&raw,nullptr);}
        for(auto& [slot,b]:originals){Ptr<ID3D11Buffer> bound;UINT first=0,count=0;c1->CSGetConstantBuffers1(slot,1,&bound,&first,&count);
            D3D11_BUFFER_DESC desc{};b->GetDesc(&desc);
            Check(bound==b&&first==prefix/16&&count==(desc.ByteWidth-prefix)/16,"original constant binding and range restored");}
        D3D11_BUFFER_DESC stagingDesc=outputDesc;stagingDesc.BindFlags=stagingDesc.MiscFlags=stagingDesc.StructureByteStride=0;
        stagingDesc.Usage=D3D11_USAGE_STAGING;stagingDesc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Ptr<ID3D11Buffer> staging;HR(d->CreateBuffer(&stagingDesc,nullptr,&staging),"motion staging");c->CopyResource(staging.Get(),output.Get());
        D3D11_MAPPED_SUBRESOURCE m{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"motion readback");auto f=static_cast<float*>(m.pData);
        unsigned from=1-eye;float currentX=position[0]+world[eye*12+3]+camera[eye*16+3];
        float previousX=position[0]+previous[from*12+3]+pivots[from*4]+previousCamera[from*16+3];
        Near(f[0],-.5f*(currentX-previousX),"cross-eye camera and moving-object X motion");Near(f[1],-.5f*pivots[from*4+1],"previous moving-object Y motion");
        Near(f[2],sentinels[eye*4],"current-eye sentinel preserved");Near(f[3],sentinels[eye*4+1],"current-eye sentinel Y preserved");
        for(unsigned i=0;i<4;++i)Near(f[4+i],adjusts[from*4+i],"previous camera position follows source eye");c->Unmap(staging.Get(),0);
        PreviousEyeConstants::Scope missing;const UploadReader empty=[](ID3D11Buffer*)->const afw_compact_shader::Bytes*{return nullptr;};
        Check(!missing.Begin(owner,c,{nullptr,nullptr,&bytes},empty,eye,1-eye),"missing CPU provenance rejected");
        c->ClearState();owner.Reset();
    }
}
static unsigned WaterMotion(ID3D11Device* d,ID3D11DeviceContext* c,const std::filesystem::path& captured={}){
    Includes includes;
    auto vertex=Compile(includes,R"(
struct V {float4 p:SV_POSITION;float4 world:POSITION1;float4 previous:POSITION2;
 float4 tex:TEXCOORD8;float clip:SV_ClipDistance;float cull:SV_CullDistance;};
V main(uint id:SV_VertexID){float2 p=float2(id==1?3:-1,id==2?-3:1);V v;
 v.p=float4(p,.5,1);v.world=float4(p,.5,1);v.previous=v.world+float4(.1,-.2,0,0);
 v.tex=0;v.clip=v.cull=1;return v;})",-1,{},"vs_5_0");
    Ptr<ID3DBlob> code;
    if(!captured.empty()){auto data=Read(captured);HR(D3DCreateBlob(data.size(),&code),"captured water blob");memcpy(code->GetBufferPointer(),data.data(),data.size());}
    else code=Compile(includes,R"(
cbuffer PerFrame:register(b12){row_major float4x4 CameraViewProjUnjittered[2]:packoffset(c24);
 row_major float4x4 CameraPreviousViewProjUnjittered[2]:packoffset(c32);};
struct O {float4 color:SV_Target0;float2 motion:SV_Target1;};
O main(float4 p:SV_POSITION,float4 world:POSITION1,float4 previous:POSITION2){O o;
 float4 a=mul(CameraViewProjUnjittered[0],world),b=mul(CameraPreviousViewProjUnjittered[0],previous);
 o.color=1;o.motion=float2(-.5,.5)*(a.xy/a.w-b.xy/b.w);return o;})",-1,{},"ps_5_0");
    auto raw=::Bytes(code.Get());afw_compact_shader::Bytes bytes(raw.begin(),raw.end());
    Ptr<ID3D11VertexShader> vs;Ptr<ID3D11PixelShader> ps;
    HR(d->CreateVertexShader(vertex->GetBufferPointer(),vertex->GetBufferSize(),nullptr,&vs),"water motion VS");
    HR(d->CreatePixelShader(bytes.data(),bytes.size(),nullptr,&ps),"water motion PS");
    auto a=Tex(d,8,8,1),b=Tex(d,8,8,1);std::array<Ptr<ID3D11RenderTargetView>,2> targets;
    HR(d->CreateRenderTargetView(a.texture.Get(),nullptr,&targets[0]),"water color target");
    HR(d->CreateRenderTargetView(b.texture.Get(),nullptr,&targets[1]),"water motion target");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    Ptr<ID3D11RasterizerState> raster;HR(d->CreateRasterizerState(&rd,&raster),"water raster");
    float current[32]{},previous[32]{};
    for(UINT eye=0;eye<2;++eye)for(UINT i=0;i<4;++i){current[eye*16+i*5]=1;previous[eye*16+i*5]=1;}
    current[3]=-.3f;current[19]=.4f;previous[3]=-.1f;previous[19]=.2f;
    unsigned cases=0;
    for(UINT prefix:{0u,256u})for(UINT eye=0;eye<2;++eye)for(bool fix:{false,true}){
        c->ClearState();Constants values(code.Get());values.Set("CameraViewProjUnjittered",current,sizeof(current));
        values.Set("CameraPreviousViewProjUnjittered",previous,sizeof(previous));
        Ptr<ID3D11DeviceContext1> c1;HR(c->QueryInterface(IID_PPV_ARGS(&c1)),"water ranged context");
        std::map<ID3D11Buffer*,afw_compact_shader::Bytes> uploads;std::map<UINT,Ptr<ID3D11Buffer>> originals;
        for(auto& cb:values.cbs){const UINT range=(UINT(cb.bytes.size())+255)&~255u;
            D3D11_BUFFER_DESC bd{};bd.ByteWidth=prefix+range;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            afw_compact_shader::Bytes payload(bd.ByteWidth,0xa5);memcpy(payload.data()+prefix,cb.bytes.data(),cb.bytes.size());
            D3D11_SUBRESOURCE_DATA init{payload.data()};Ptr<ID3D11Buffer> buffer;HR(d->CreateBuffer(&bd,&init,&buffer),"water camera buffer");
            uploads[buffer.Get()]=payload;originals[cb.slot]=buffer;auto* t=buffer.Get();UINT first=prefix/16,count=range/16;
            c1->PSSetConstantBuffers1(cb.slot,1,&t,&first,&count);
        }
        UploadReader reader=[&](ID3D11Buffer* value)->const afw_compact_shader::Bytes*{auto p=uploads.find(value);return p==uploads.end()?nullptr:&p->second;};
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->RSSetState(raster.Get());const D3D11_VIEWPORT vp{0,0,8,8,0,1};c->RSSetViewports(1,&vp);
        ID3D11RenderTargetView* rt[]{targets[0].Get(),targets[1].Get()};c->OMSetRenderTargets(2,rt,nullptr);
        PreviousEyeConstants owner;
        {PreviousEyeConstants::Scope scope;Check(scope.Begin(owner,c,{nullptr,&bytes,nullptr},reader,eye,1-eye,fix),"water camera alias begin");
            Ptr<ID3D11Buffer> bound;c->PSGetConstantBuffers(12,1,&bound);const auto* patched=owner.Read(bound.Get());Check(patched,"water camera CPU mirror");
            auto expected=uploads.at(originals.at(12).Get());
            if(fix){memcpy(expected.data()+prefix+384,current+eye*16,64);memcpy(expected.data()+prefix+512,previous+(1-eye)*16,64);}
            else memcpy(expected.data()+prefix+512+eye*64,previous+(1-eye)*16,64);
            Check(*patched==expected,"only qualified matrix slots changed; prefix and other fields intact");
            c->Draw(3,0);
        }
        for(auto& [slot,buffer]:originals){Ptr<ID3D11Buffer> bound;UINT first=0,count=0;c1->PSGetConstantBuffers1(slot,1,&bound,&first,&count);
            Check(bound==buffer&&first==prefix/16,"water original binding restored");}
        const auto pixels=Readback(d,c,b);
        const auto selected=fix?eye:0u,prior=fix?1-eye:(eye==0?1u:0u);
        for(const auto& pixel:pixels){Near(pixel.x,-.5f*(current[selected*16+3]-.1f-previous[prior*16+3]),"water motion uses selected current and previous eyes");
            Near(pixel.y,.1f,"water Y motion preserved");}
        Check(owner.Report()["waterCameraAliases"]==(fix?2:0),"water alias count");
        if(fix){PreviousEyeConstants::Scope missing;Check(!missing.Begin(owner,c,{},reader,eye,1-eye,true),"water alias requires both camera fields");++cases;}
    }
    c->ClearState();return cases;
}
static JSON ReflectionCacheProof(ID3D11Device* d){
    using namespace afw_compact_shader;
    Includes includes;
    auto vertex=Compile(includes,"float4 main(uint id:SV_VertexID):SV_Position{return float4(id,0,0,1);}",-1,{},"vs_5_0");
    auto pixel=Compile(includes,"float4 main():SV_Target{return 1;}",-1,{},"ps_5_0");
    auto vertex2=Compile(includes,"float4 main(uint id:SV_VertexID):SV_Position{return float4(id,1,0,1);}",-1,{},"vs_5_0");
    afw_compact_shader::Bytes v(::Bytes(vertex.Get()).begin(),::Bytes(vertex.Get()).end());
    afw_compact_shader::Bytes p(::Bytes(pixel.Get()).begin(),::Bytes(pixel.Get()).end());
    afw_compact_shader::Bytes alternate(::Bytes(vertex2.Get()).begin(),::Bytes(vertex2.Get()).end());
    ReflectionCache cache(3,v.size()+p.size()+alternate.size());afw_compact_shader::Ptr<ID3D11ShaderReflection> first,warm;
    Digest identity{},expected{};Check(Hash(v,expected),"uncached shader digest");
    Check(cache.Load(v,Stage::Vertex,first,&identity)&&identity==expected,"reflection cold identity");
    auto copied=v;Check(cache.Load(copied,Stage::Vertex,warm)&&warm==first,"equal bytes reuse reflection across source addresses");
    copied[0]^=0xff;Check(!cache.Load(copied,Stage::Vertex,warm),"mutating the same bytecode address invalidates reflection");
    copied[0]^=0xff;Check(cache.Load(copied,Stage::Vertex,warm)&&warm==first,"restored bytecode has its exact cached identity");
    Check(!cache.Load(v,Stage::Pixel,warm),"cached vertex cannot satisfy pixel stage");
    afw_compact_shader::Bytes replacement;replacement.reserve((std::max)(v.size(),alternate.size()));replacement=v;
    Check(cache.Load(replacement,Stage::Vertex,warm),"mutable source original");const auto* address=replacement.data();
    replacement=alternate;Check(replacement.data()==address,"fixture keeps replacement address");
    Check(cache.Load(replacement,Stage::Vertex,warm,&identity)&&Hash(alternate,expected)&&identity==expected&&warm!=first,
        "same source address with different valid code gets different reflection");
    cache.Clear();D3D11_SHADER_DESC desc{};HR(first->GetDesc(&desc),"caller reflection survives cache clearing");
    ReflectionCache bounded(1,v.size());
    Check(bounded.Load(v,Stage::Vertex,first)&&bounded.Load(p,Stage::Pixel,warm),"full cache preserves uncached valid shaders");
    Check(bounded.Report().entries==1&&bounded.Report().bytes==v.size()&&bounded.Report().uncached==1,"entry and byte budgets hold");
    ReflectionCache noSpace(4,1);Check(noSpace.Load(v,Stage::Vertex,warm)&&noSpace.Report().entries==0&&noSpace.Report().uncached==1,"oversize cache entry falls through without rejecting shader");
    reflectionThread.cache.Clear();
    afw_compact_shader::Ptr<ID3D11VertexShader> shader;HR(d->CreateVertexShader(v.data(),v.size(),nullptr,&shader),"cache identity shader");
    bool threadIsolated=false;
    double directMs=0,warmMs=0;
    {ReflectionScope scoped(true);
        Check(NoteCreation(shader.Get(),Stage::Vertex,v)&&NoteCreation(shader.Get(),Stage::Vertex,v),"cached shader creation identity checked");
        Check(!NoteCreation(shader.Get(),Stage::Vertex,alternate),"cached reflection does not weaken object identity");
        const auto before=reflectionThread.cache.Report();
        {ReflectionScope direct(false);Check(Reflection(v,Stage::Vertex,warm),"nested direct reflection");}
        Check(reflectionThread.cache.Report().hits==before.hits,"nested disabled scope bypasses cache");
        std::thread worker([&]{ReflectionScope scope(true);afw_compact_shader::Ptr<ID3D11ShaderReflection> r;
            threadIsolated=reflectionThread.cache.Report().entries==0&&Reflection(p,Stage::Pixel,r)&&reflectionThread.cache.Report().entries==1;});worker.join();
        Check(threadIsolated&&reflectionThread.cache.Report().entries==before.entries,"reflection caches are isolated by thread");
        const auto start=std::chrono::steady_clock::now();
        {ReflectionScope direct(false);for(UINT i=0;i<512;++i)Check(Reflection(v,Stage::Vertex,warm),"direct reflection loop");}
        const auto middle=std::chrono::steady_clock::now();
        for(UINT i=0;i<512;++i)Check(Reflection(v,Stage::Vertex,warm),"warm reflection loop");
        const auto end=std::chrono::steady_clock::now();
        directMs=std::chrono::duration<double,std::milli>(middle-start).count();warmMs=std::chrono::duration<double,std::milli>(end-middle).count();
        Check(reflectionThread.cache.Report().preparations==before.preparations,"warm loop performs no new reflections or digest work");
    }
    Check(!reflectionThread.enabled,"reflection scope restores policy");
    return {{"passed",true},{"threadIsolation",threadIsolated},{"contentAndStageIdentity",true},
        {"capacityFallback",true},{"retainedInterfaceValid",true},{"iterations",512},
        {"directCpuMs",directMs},{"cachedCpuMs",warmMs},{"gpuPerformanceMeasured",false}};
}
int main(int argc,char** argv)try{
    Check(argc==4||argc==5,"hardware|warp native-shader-root report [captured-water-PS]");Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"queries");
    auto cases=Histories(d.Get(),c.Get());auto pooled=PooledHistories(d.Get(),c.Get());ConstantsMotion(d.Get(),c.Get(),argv[2]);
    const auto waterCases=WaterMotion(d.Get(),c.Get());const auto capturedCases=argc==5?WaterMotion(d.Get(),c.Get(),argv[4]):0;
    const auto reflection=ReflectionCacheProof(d.Get());
    {afw_compact_shader::ReflectionScope cached(true);
        ConstantsMotion(d.Get(),c.Get(),argv[2]);
        Check(WaterMotion(d.Get(),c.Get())==waterCases,"cached metadata preserves water pixels and binding restoration");
        if(argc==5)Check(WaterMotion(d.Get(),c.Get(),argv[4])==capturedCases,"captured water shader pixels remain correct with cache");
    }
    unsigned warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());info->GetMessage(i,message,&n);
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<message->pDescription<<'\n';}}
    Check(!warnings,"D3D temporal warnings");std::ofstream(argv[3])<<JSON({{"passed",true},{"alternatingHistoryFrames",cases},{"movingObjectAndCamera",true},
        {"waterFixedEyeCases",waterCases},{"waterCapturedShaderCases",capturedCases},{"pooledHistories",pooled},
        {"reflectionCache",reflection},{"cachedTemporalPixelsExact",true},{"debugWarnings",warnings}}).dump(2);
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
