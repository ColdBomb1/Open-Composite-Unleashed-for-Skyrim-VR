#include "AFWCompactFeatureFixture.h"
#include "../src/AFWCompactSceneTrial.h"
using JSON=nlohmann::json;
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp fixture output");auto job=JSON::parse(Read(argv[2]));
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Check(afw_native_mirror::QueryGuard::AttachEarly(c.Get()),"query attach");
    auto row=job["program"];afw_compact_trial::Program program;
    program.original=afw_compact_trial::Binary(row["original"]);program.nativeRasterCoordinates=row.value("nativeRasterCoordinates",false);
    afw_compact_shader::Key key;key.nativeCode=afw_compact_trial::Parse(row["original"]["sha256"]);
    key.sourceTree=afw_compact_trial::Parse(job["sourceTree"]);key.compiler=afw_compact_trial::Parse(job["compiler"]);
    key.recipe=afw_compact_trial::Parse(row["recipe"]);key.stage=afw_compact_shader::Stage::Vertex;
    for(unsigned eye=0;eye<2;++eye)program.cameras[eye]={key,eye,afw_compact_trial::Binary(row["cameras"][eye])};
    std::map<std::string,afw_compact_trial::Program> programs{{row["original"]["sha256"],program}};
    Ptr<ID3D11VertexShader> shader;HR(d->CreateVertexShader(program.original.data(),program.original.size(),nullptr,&shader),"shader");
    auto state=job["state"];auto command=job["command"];
    std::vector<D3D11_INPUT_ELEMENT_DESC> elements;std::vector<afw_input_layout::Element> metadata;
    std::vector<std::string> semantics;for(auto& e:state["inputAssembler"]["elements"])semantics.push_back(e["semantic"]);
    unsigned n=0;for(auto& e:state["inputAssembler"]["elements"]){
        elements.push_back({semantics[n].c_str(),e["index"],DXGI_FORMAT(e["format"].get<UINT>()),e["slot"],e["offset"],D3D11_INPUT_CLASSIFICATION(e["classification"].get<UINT>()),e["step"]});
        afw_input_layout::Element m{};strcpy_s(m.semantic,semantics[n].c_str());m.index=e["index"];m.format=e["format"];m.slot=e["slot"];m.offset=e["offset"];m.classification=e["classification"];m.step=e["step"];metadata.push_back(m);++n;
    }
    Ptr<ID3D11InputLayout> layout;HR(d->CreateInputLayout(elements.data(),UINT(elements.size()),program.original.data(),program.original.size(),&layout),"layout");
    HR(layout->SetPrivateData(afw_input_layout::Layout,UINT(metadata.size()*sizeof(metadata[0])),metadata.data()),"layout metadata");
    std::map<ID3D11Buffer*,afw_compact_trial::Bytes> uploads;std::vector<Ptr<ID3D11Buffer>> buffers;
    auto buffer=[&](const std::vector<uint8_t>& bytes,UINT bind){D3D11_BUFFER_DESC desc{};desc.ByteWidth=UINT(bytes.size());desc.BindFlags=bind;D3D11_SUBRESOURCE_DATA data{bytes.data()};Ptr<ID3D11Buffer> b;HR(d->CreateBuffer(&desc,&data,&b),"buffer");buffers.push_back(b);return b;};
    for(auto& b:state["vs"]["bindings"]){std::vector<uint8_t> bytes(16);
        if(b.contains("capturePath")){auto text=Read(b["capturePath"].get<std::string>());bytes.assign(text.begin(),text.end());afw_compact_shader::Digest hash{};Check(afw_compact_shader::Hash(bytes,hash)&&afw_compact_shader::Hex(hash)==b["cpuContents"]["sha256"].get<std::string>(),"captured constant hash");}
        auto cb=buffer(bytes,D3D11_BIND_CONSTANT_BUFFER);uploads[cb.Get()]=bytes;auto raw=cb.Get();c->VSSetConstantBuffers(b["slot"],1,&raw);
    }
    const auto reader=[&](ID3D11Buffer* b)->const afw_compact_trial::Bytes*{auto f=uploads.find(b);return f==uploads.end()?nullptr:&f->second;};
    const bool pixelIdentity=job.contains("pixelProgram");std::string pixelHash;Ptr<ID3D11PixelShader> pixel;
    if(pixelIdentity){
        const auto& record=job["pixelProgram"];afw_compact_trial::Program p;
        p.original=afw_compact_trial::Binary(record["original"]);p.depthOnly=afw_compact_trial::Binary(record["depthOnly"]);
        Check(afw_compact_shader::DepthOnlyCompatible(p.original,p.depthOnly),"captured effect depth slice");
        pixelHash=record["original"]["sha256"];programs.emplace(pixelHash,p);
        HR(d->CreatePixelShader(p.original.data(),p.original.size(),nullptr,&pixel),"captured effect pixel shader");
        Ptr<ID3D11ShaderReflection> reflected;Check(afw_compact_shader::Reflection(p.original,afw_compact_shader::Stage::Pixel,reflected),"effect reflection");
        D3D11_SHADER_DESC desc{};reflected->GetDesc(&desc);
        for(UINT i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC bind{};reflected->GetResourceBindingDesc(i,&bind);
            if(bind.Type!=D3D_SIT_CBUFFER)continue;D3D11_SHADER_BUFFER_DESC cb{};reflected->GetConstantBufferByName(bind.Name)->GetDesc(&cb);
            std::vector<uint8_t> bytes((cb.Size+15)&~15u);
            for(const auto& captured:state["ps"]["bindings"])if(captured.value("type",99u)==0&&captured.value("slot",99u)==bind.BindPoint&&captured.contains("capturePath")){
                auto raw=Read(captured["capturePath"].get<std::string>());bytes.assign(raw.begin(),raw.end());
                afw_compact_shader::Digest digest{};Check(afw_compact_shader::Hash(bytes,digest)&&afw_compact_shader::Hex(digest)==captured["cpuContents"]["sha256"].get<std::string>(),"captured effect constants");}
            auto b=buffer(bytes,D3D11_BIND_CONSTANT_BUFFER);uploads[b.Get()]=bytes;auto raw=b.Get();c->PSSetConstantBuffers(bind.BindPoint,1,&raw);
        }
    }
    auto vb=buffer(std::vector<uint8_t>(1024*1024),D3D11_BIND_VERTEX_BUFFER);UINT stride=32,offset=0;auto raw=vb.Get();c->IASetVertexBuffers(0,1,&raw,&stride,&offset);
    auto ib=buffer(std::vector<uint8_t>(command["count"].get<UINT>()*2),D3D11_BIND_INDEX_BUFFER);c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->IASetInputLayout(layout.Get());c->VSSetShader(shader.Get(),nullptr,0);c->PSSetShader(pixel.Get(),nullptr,0);
    D3D11_TEXTURE2D_DESC td{};td.Width=7294;td.Height=3647;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
    Ptr<ID3D11Texture2D> depth;HR(d->CreateTexture2D(&td,nullptr,&depth),"depth");
    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    Ptr<ID3D11DepthStencilView> view;HR(d->CreateDepthStencilView(depth.Get(),&dv,&view),"dsv");c->OMSetRenderTargets(0,nullptr,view.Get());
    D3D11_VIEWPORT viewport{0,0,float(td.Width),float(td.Height),0,.99999797f};c->RSSetViewports(1,&viewport);
    const std::array<afw_native_targets::Slot,1> slots{{{afw_native_targets::Kind::Depth,0,depth}}};
    JSON results=JSON::array();
    for(UINT mask:{3u,1u,2u}){
        afw_compact_trial::Rules rules;rules.width=td.Width;rules.height=td.Height;rules.eyes=afw_compact_work::Eyes(mask);rules.keys[{1,0}]=td.Format;
        afw_compact_trial::NativeCoordinateDepth owner;Check(owner.Begin(c.Get(),rules,slots,100+mask,true,true,false,false,false,false,true),"owner begin");
        float clear=1;afw_native_resource::Operation op{afw_native_resource::Kind::ClearDepth};op.view=view.Get();op.flags=3;op.data=&clear;
        if(pixelIdentity){auto missingPrograms=programs;missingPrograms.erase(pixelHash);
            afw_compact_trial::NativeCoordinateDepth missing;Check(missing.Begin(c.Get(),rules,slots,200+mask,true,true,false,false,false,false,true),"missing pixel owner begin");
            missing.Operation(c.Get(),op);missing.Draw(c.Get(),rules,missingPrograms,state,command,reader);
            Check(missing.Report()["failure"]=="depth_pixel_identity","reproduce missing captured pixel identity");}
        owner.Operation(c.Get(),op);owner.Draw(c.Get(),rules,programs,state,command,reader);
        Check(!owner.Failed()&&owner.Report()["draws"]==1&&owner.Report()["cameraInstances"]==(mask==3?2:1),"captured state accepted for selected cameras");
        results.push_back({{"mask",mask},{"report",owner.Report()}});std::cout<<results.back().dump()<<'\n';
    }
    std::ofstream(argv[3])<<JSON({{"passed",true},{"capturedShaderLayoutConstants",true},{"syntheticVertexData",true},{"nativeMaterialIdentityTested",pixelIdentity},{"results",results}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
