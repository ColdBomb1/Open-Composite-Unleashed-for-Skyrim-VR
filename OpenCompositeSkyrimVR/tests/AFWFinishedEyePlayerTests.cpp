#define AFW_HAND_GEOMETRY_HELPERS_ONLY
#include "AFWHandGeometryReplay.cpp"
#include "../OpenOVR/Compositor/AFWFinishedEyePlayer.h"
#include "../OpenOVR/Compositor/AFWFinishedEyePlayerFrame.h"

afw_finished_world::Plane UploadPlane(ID3D11Device* d,const fs::path& file){
    auto bytes=Read(file);Check(bytes.size()>=36&&!memcmp(bytes.data(),"AFWTEX1",8),"plane header");UINT hd[7];memcpy(hd,bytes.data()+8,28);
    Check(hd[0]==1&&hd[1]==36&&hd[6]==hd[2]*hd[5]&&bytes.size()==36+size_t(hd[6])*hd[3],"plane size");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=hd[2];desc.Height=hd[3];desc.Format=DXGI_FORMAT(hd[4]);desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initial{bytes.data()+36,hd[6],0};afw_finished_world::Plane p;HR(d->CreateTexture2D(&desc,&initial,&p.texture));HR(d->CreateShaderResourceView(p.texture.Get(),nullptr,&p.srv));return p;
}
Bytes Pixels(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* texture){D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);
    Check(td.Format==DXGI_FORMAT_R8G8B8A8_UNORM||td.Format==DXGI_FORMAT_R32_FLOAT||td.Format==DXGI_FORMAT_R32_TYPELESS||td.Format==DXGI_FORMAT_D32_FLOAT,"readback format");
    td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;ComPtr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&td,nullptr,&staging));c->CopyResource(staging.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));Bytes result(size_t(td.Width)*td.Height*4);
    for(UINT y=0;y<td.Height;++y)memcpy(result.data()+size_t(y)*td.Width*4,static_cast<const char*>(mapped.pData)+size_t(y)*mapped.RowPitch,td.Width*4);c->Unmap(staging.Get(),0);return result;
}
void Match(ID3D11Device* d,ID3D11DeviceContext* c,const afw_finished_world::Plane* plane,const fs::path& file){
    Check(plane!=nullptr,"invalid output");auto bytes=Read(file);const auto actual=Pixels(d,c,plane->texture.Get());
    Check(bytes.size()==actual.size()+36&&std::equal(actual.begin(),actual.end(),bytes.begin()+36),file.string().c_str());
}
int main(int argc,char** argv)try{
    Check(argc==7,"usage: geometry composite-inputs offline-reference precompiled output hardware|warp");
    const fs::path root=argv[1],inputs=argv[2],reference=argv[3],shaders=argv[4],out=argv[5];
    Check(!fs::exists(out),"output exists");fs::create_directories(out);
    const bool software=std::string(argv[6])=="warp";Check(software||std::string(argv[6])=="hardware","device");
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,software?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> debug;HR(d.As(&debug));
    const auto vertex=Read(shaders/"player_vertex.cso"),color=Read(shaders/"player_color.cso"),compose=Read(shaders/"player_compose.cso");
    const afw_finished_player::Programs programs{{vertex.data(),vertex.size()},{color.data(),color.size()},{compose.data(),compose.size()}};
    unsigned cases=0;
    for(UINT sample:{4u,8u})for(UINT eye=0;eye<2;++eye){
        const auto name="sample-"+std::to_string(sample)+"-eye-"+std::to_string(eye);const auto folder=inputs/name;
        Meta meta(root/("sample-"+std::to_string(sample)+".txt"));const UINT w=UINT(std::stoul(meta.One("width"))),h=UINT(std::stoul(meta.One("height")));
        std::vector<Draw> original;for(UINT j=1;j<=std::stoul(meta.One("draws"));++j)original.emplace_back(d.Get(),root,sample,j,meta,out,true);
        HandGeometryStreamReplay stream(d.Get(),"OpenCompositeSkyrimVR/tests/fixtures/finished-eye/player-geometry-stream.hlsl");stream.LoadCaptured(d.Get(),root,sample,meta,original,1-eye);
        // Poison every vertex outside the selected real eye's draw ranges.
        auto vertices=Read(root/("sample-"+std::to_string(sample)+"-stream-vertices.bin"));
        for(UINT j=0;j<original.size();++j){const auto record=meta.Numbers("draw"+std::to_string(j+1)+"_stream");
            const size_t begin=(size_t(record[0])+eye*original[j].count)*32;
            for(size_t k=begin;k<begin+size_t(original[j].count)*32;k+=4){const float nan=NAN;memcpy(vertices.data()+k,&nan,4);}}
        c->UpdateSubresource(stream.captured.Get(),0,nullptr,vertices.data(),0,0);
        afw_finished_player::Projection projection;projection.values=stream.items.front().transforms;
        std::vector<afw_finished_player::Draw> draws;for(const auto& item:stream.items){Check(item.transforms==projection.values,"per-draw projection differs");
            draws.push_back({item.vertices.Get(),item.raster.Get(),item.offset,item.count,item.viewport.MinDepth,item.viewport.MaxDepth});}
        afw_finished_player::ColorParameters params;auto bytes=Read(folder/"params.bin");Check(bytes.size()==sizeof(params),"color constants");memcpy(&params,bytes.data(),sizeof(params));
        afw_finished_player::Crop crop;bytes=Read(folder/"crop.bin");Check(bytes.size()==16,"crop");memcpy(&crop,bytes.data(),16);crop.sourceWidth=w;crop.eye=eye;
        const auto cameraFolder=inputs.parent_path()/"frame-fixtures"/("sample-"+std::to_string(sample/4-1)+"-eye-"+std::to_string(eye));
        auto loadCamera=[&](const char* file){auto b=Read(cameraFolder/file);afw_finished_world::Camera camera;Check(b.size()==sizeof(camera),"camera size");memcpy(&camera,b.data(),sizeof(camera));return camera;};
        const auto realCamera=loadCamera("current.bin"),targetCamera=loadCamera("target.bin"),oldCamera=loadCamera("history.bin");
        afw_finished_player::Projection derivedProjection;afw_finished_player::ColorParameters derivedParams;afw_finished_player::Crop derivedCrop;
        Check(afw_finished_player::Build(realCamera,targetCamera,&oldCamera,params.depthRange,derivedProjection,derivedParams,derivedCrop),"runtime camera derivation failed");
        for(unsigned j=0;j<24;++j)Check(std::abs(derivedProjection.values[j]-projection.values[j])<=3e-5f*std::max(1.f,std::abs(projection.values[j])),"runtime geometry transform differs");
        for(unsigned j=0;j<40;++j)Check(std::abs(derivedParams.values[j]-params.values[j])<=3e-5f*std::max(1.f,std::abs(params.values[j])),"runtime color transform differs");
        Check(derivedParams.history==params.history&&!memcmp(&derivedCrop,&crop,24),"runtime crop/history differs");
        // Use derived camera constants for the actual pixel equality checks.
        projection=derivedProjection;params=derivedParams;
        std::array<afw_finished_world::Plane,8> planes;const char* files[]{"current-world","current-depth","current-player-mask","history-world","history-depth","history-player-mask","world-color","world-depth"};
        for(unsigned j=0;j<8;++j)planes[j]=UploadPlane(d.Get(),folder/(std::string(files[j])+".afw"));
        const afw_finished_world::Images current{planes[1].srv.Get(),planes[0].srv.Get(),planes[2].srv.Get()},history{planes[4].srv.Get(),planes[3].srv.Get(),planes[5].srv.Get()};
        afw_finished_player::Player runtime;Check(runtime.Prepare(d.Get(),programs,w,h,crop.width,crop.height),"player setup");
        // Independently dispatch the existing offline shaders with the exact
        // float camera constants. Old JSON-derived origin subtraction differs
        // by a few millionths; do not mistake that for a GPU consumer mismatch.
        const auto oracleDir=out/name;fs::create_directories(oracleDir);
        HandGeometryColorReplay oracle(d.Get(),folder,"OpenCompositeSkyrimVR/tests/fixtures/finished-eye/player-geometry-color.hlsl",w,h,sample,eye,meta,false,true);
        c->UpdateSubresource(oracle.params.Get(),0,nullptr,&params,0,0);
        D3D11_TEXTURE2D_DESC ot{};ot.Width=w;ot.Height=h;ot.MipLevels=ot.ArraySize=ot.SampleDesc.Count=1;
        ot.Format=DXGI_FORMAT_R8G8B8A8_UNORM;ot.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> oracleColor,oracleDepth;ComPtr<ID3D11RenderTargetView> oracleRT;ComPtr<ID3D11DepthStencilView> oracleDS;
        HR(d->CreateTexture2D(&ot,nullptr,&oracleColor));HR(d->CreateRenderTargetView(oracleColor.Get(),nullptr,&oracleRT));ot.Format=DXGI_FORMAT_D32_FLOAT;ot.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        HR(d->CreateTexture2D(&ot,nullptr,&oracleDepth));HR(d->CreateDepthStencilView(oracleDepth.Get(),nullptr,&oracleDS));
        D3D11_DEPTH_STENCIL_DESC zd{};zd.DepthEnable=TRUE;zd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;zd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;ComPtr<ID3D11DepthStencilState> oracleZS;HR(d->CreateDepthStencilState(&zd,&oracleZS));
        c->ClearState();const float clear[4]{};c->ClearRenderTargetView(oracleRT.Get(),clear);c->ClearDepthStencilView(oracleDS.Get(),D3D11_CLEAR_DEPTH,1,0);c->OMSetRenderTargets(1,oracleRT.GetAddressOf(),oracleDS.Get());c->OMSetDepthStencilState(oracleZS.Get(),0);
        oracle.Bind(c.Get());stream.Replay(c.Get(),original,eye,w);c->ClearState();
        oracle.Composite(d.Get(),c.Get(),oracleColor.Get(),oracleDepth.Get(),oracleDir,eye);
        // Preserve a caller predicate, SO target, ranged CB and graphics/CS SRVs.
        ComPtr<ID3D11DeviceContext1> c1;HR(c.As(&c1));auto sentinel=Buffer(d.Get(),Bytes(512),D3D11_BIND_CONSTANT_BUFFER);
        auto streamSentinel=Buffer(d.Get(),Bytes(512),D3D11_BIND_STREAM_OUTPUT|D3D11_BIND_VERTEX_BUFFER);
        D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE,0};ComPtr<ID3D11Predicate> pred;HR(d->CreatePredicate(&q,&pred));c->Begin(pred.Get());c->End(pred.Get());
        auto bind=[&]{c->ClearState();c->SetPredication(pred.Get(),TRUE);UINT offset=32,first=0,num=16;c->SOSetTargets(1,streamSentinel.GetAddressOf(),&offset);
            c1->VSSetConstantBuffers1(7,1,sentinel.GetAddressOf(),&first,&num);c->PSSetShaderResources(9,1,planes[0].srv.GetAddressOf());c->CSSetShaderResources(11,1,planes[1].srv.GetAddressOf());};
        auto state=[&]{ComPtr<ID3D11Predicate> actual;BOOL value;c->GetPredication(&actual,&value);Check(actual==pred&&value,"predicate lost");
            ComPtr<ID3D11Buffer> buffer;c->SOGetTargets(1,&buffer);Check(buffer==streamSentinel,"SO lost");buffer.Reset();UINT first=9,num=0;c1->VSGetConstantBuffers1(7,1,&buffer,&first,&num);Check(buffer==sentinel&&first==0&&num==16,"ranged CB lost");
            ComPtr<ID3D11ShaderResourceView> v;c->PSGetShaderResources(9,1,&v);Check(v==planes[0].srv,"PS binding lost");v.Reset();c->CSGetShaderResources(11,1,&v);Check(v==planes[1].srv,"CS binding lost");c->ClearState();};
        bind();bool ok=runtime.Execute(projection,params,crop,draws.data(),UINT(draws.size()),current,&history,planes[6].srv.Get(),planes[7].srv.Get());Check(ok,runtime.Failure());state();
        const auto ref=reference/("sample-"+std::to_string(sample));const auto prefix="eye-"+std::to_string(eye);
        Check(Pixels(d.Get(),c.Get(),runtime.PlayerColor()->texture.Get())==Pixels(d.Get(),c.Get(),oracleColor.Get()),"player color differs from independent dispatcher");
        Check(Pixels(d.Get(),c.Get(),runtime.PlayerDepth()->texture.Get())==Pixels(d.Get(),c.Get(),oracleDepth.Get()),"player depth differs from independent dispatcher");
        Match(d.Get(),c.Get(),runtime.Color(),oracleDir/(prefix+"-composite-color.afw"));Match(d.Get(),c.Get(),runtime.Depth(),oracleDir/(prefix+"-composite-depth.afw"));
        const auto base=Pixels(d.Get(),c.Get(),runtime.Color()->texture.Get()),baseDepth=Pixels(d.Get(),c.Get(),runtime.Depth()->texture.Get());
        // Asymmetric per-eye UI with screen-varying color/alpha independently
        // verifies the packed-eye origin AND integer crop during composition.
        Bytes uiBytes(size_t(w)*2*h*4);for(UINT y=0;y<h;++y)for(UINT x=0;x<w*2;++x){auto* p=uiBytes.data()+(size_t(y)*w*2+x)*4;p[0]=uint8_t(x%43);p[1]=uint8_t(y%51);p[2]=uint8_t(x/w?71:13);p[3]=uint8_t((x+y)%3*127);}
        D3D11_TEXTURE2D_DESC ud{};ud.Width=w*2;ud.Height=h;ud.Format=DXGI_FORMAT_R8G8B8A8_UNORM;ud.MipLevels=ud.ArraySize=ud.SampleDesc.Count=1;ud.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA upload{uiBytes.data(),w*8,0};ComPtr<ID3D11Texture2D> ui;ComPtr<ID3D11ShaderResourceView> uiView;HR(d->CreateTexture2D(&ud,&upload,&ui));HR(d->CreateShaderResourceView(ui.Get(),nullptr,&uiView));
        crop.ui=1;bind();ok=runtime.Execute(projection,params,crop,draws.data(),UINT(draws.size()),current,&history,planes[6].srv.Get(),planes[7].srv.Get(),uiView.Get());Check(ok,runtime.Failure());state();
        const auto combined=Pixels(d.Get(),c.Get(),runtime.Color()->texture.Get());
        for(UINT y=0;y<crop.height;++y)for(UINT x=0;x<crop.width;++x){const size_t k=(size_t(y)*crop.width+x)*4,t=(size_t(y+crop.y)*w*2+x+crop.x+eye*w)*4;
            for(UINT channel=0;channel<4;++channel){const float expected=std::min(255.f,uiBytes[t+channel]+base[k+channel]*(uiBytes[t+3]/255.f));Check(std::abs(combined[k+channel]-expected)<=1.01f,"UI eye/crop/composition mismatch");}}
        Check(Pixels(d.Get(),c.Get(),runtime.Depth()->texture.Get())==baseDepth,"UI changed depth");
        auto bad=draws;bad[0].offset=UINT_MAX;bind();Check(!runtime.Execute(projection,params,crop,bad.data(),UINT(bad.size()),current,&history,planes[6].srv.Get(),planes[7].srv.Get(),uiView.Get())&&!runtime.Color(),"invalid vertex range exposed output");state();
        crop.ui=0;params.history=0;bind();Check(runtime.Execute(projection,params,crop,nullptr,0,current,nullptr,planes[6].srv.Get(),planes[7].srv.Get()),"empty current-only player frame failed");state();
        const auto worldBytes=Read(folder/"world-color.afw");
        Check(Pixels(d.Get(),c.Get(),runtime.Color()->texture.Get())==Bytes(worldBytes.begin()+36,worldBytes.end()),"empty player did not preserve world");
        std::cout<<"PASS "<<name<<" retainedDraws="<<draws.size()<<" exactPlayerAndWorld=1 uiEyeCrop=1 state=1 otherEyePoisoned=1 textureBytes="<<runtime.TextureBytes()<<'\n';++cases;
    }
    c->ClearState();for(UINT64 i=0;i<debug->GetNumStoredMessages();++i){SIZE_T n=0;HR(debug->GetMessage(i,nullptr,&n));Bytes b(n);auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());HR(debug->GetMessage(i,m,&n));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::ofstream(out/"result.json")<<"{\"complete\":true,\"cases\":"<<cases<<",\"nativeTargetGPUInputs\":0,\"performanceRepresentative\":false}\n";
    std::cout<<"PASS combined player/world/current-eye UI; no D3D warnings\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
