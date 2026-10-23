#include "AFWCompactFeatureFixture.h"
#include "../src/AFWFinishedFrameWarp.h"
#include <limits>
using JSON=nlohmann::json;
static std::vector<uint8_t> Load(const JSON& file){
    auto text=Read(afw_compact_shader::LongPath(file.at("path").get<std::string>()));
    std::vector<uint8_t> bytes(text.begin(),text.end());afw_compact_shader::Digest hash{};
    Check(afw_compact_shader::Hash(bytes,hash)&&afw_compact_shader::Hex(hash)==file.at("sha256").get<std::string>(),"fixture digest");return bytes;
}
static Ptr<ID3D11Texture2D> Image(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,const std::vector<uint8_t>& bytes){
    Check(bytes.size()==size_t(w)*h*4,"plane length");D3D11_TEXTURE2D_DESC desc{};
    desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;desc.Format=format;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;D3D11_SUBRESOURCE_DATA data{bytes.data(),w*4};Ptr<ID3D11Texture2D> image;
    HR(d->CreateTexture2D(&desc,&data,&image),"plane texture");return image;
}
int main(int argc,char** argv)try{
    Check(argc==4,"hardware|warp job output");auto job=JSON::parse(Read(argv[2]));
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[1])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"debug queue");
    if(job.contains("compileSource")||job.contains("compileFile")){
        const auto root=job.contains("compileSource")?std::filesystem::path(job.at("compileSource").get<std::string>()):std::filesystem::path{};
        const auto source=job.contains("compileFile")?Read(job.at("compileFile").get<std::string>()):Read(root/"mesh.hlsl")+Read(root/"gather.hlsl");
        JSON programs=JSON::array();std::filesystem::create_directories(argv[3]);
        const auto entries=job.value("entries",std::vector<std::string>{"ScatterSeeds","GatherSeeds","Resolve","BuildSourceCameraMotion"});
        const auto definitions=job.value("macros",std::map<std::string,std::string>{});std::vector<D3D_SHADER_MACRO> macros;
        for(const auto& [name,value]:definitions)macros.push_back({name.c_str(),value.c_str()});macros.push_back({nullptr,nullptr});
        for(const auto& name:entries){const auto* entry=name.c_str();
            Ptr<ID3DBlob> code,error;auto hr=D3DCompile(source.data(),source.size(),"finished-source",macros.data(),nullptr,entry,"cs_5_0",
                D3DCOMPILE_PACK_MATRIX_ROW_MAJOR|D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
            if(FAILED(hr)&&error)std::cerr<<static_cast<char*>(error->GetBufferPointer());HR(hr,"compile source consumer");
            const auto bytes=Bytes(code.Get());afw_compact_shader::Digest hash{};Check(afw_compact_shader::Hash(bytes,hash),"compiled hash");
            const auto file=std::filesystem::absolute(std::filesystem::path(argv[3])/(std::string(entry)+".dxbc"));
            std::ofstream stream(file,std::ios::binary);stream.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());stream.close();Check(bool(stream),"compiled file");
            programs.push_back({{"entry",entry},{"path",file.string()},{"sha256",afw_compact_shader::Hex(hash)}});
        }
        std::ofstream(std::filesystem::path(argv[3])/"programs.json")<<programs.dump(2);return 0;
    }
    afw_compact_trial::FinishedFrameWarp consumer;std::array<afw_compact_shader::Bytes,4> shaders;
    for(UINT i=0;i<4;++i)shaders[i]=Load(job.at("programs").at(i));consumer.Enable(std::move(shaders));
    auto native=Image(d.Get(),1,1,DXGI_FORMAT_R8G8B8A8_UNORM,std::vector<uint8_t>(4));JSON results=JSON::array();
    for(const auto& f:job.at("frames")){
        const UINT w=f.at("width"),h=f.at("height"),eye=f.at("eye"),frame=f.at("frame");
        afw_compact_trial::FinishedFrameCamera::Layout layout;auto vertex=Load(f.at("vertex"));
        Check(afw_compact_trial::FinishedFrameCamera::Reflect(vertex,layout),"native camera reflected");
        std::cout<<JSON({{"frame",frame},{"cameraOffsets",layout.offsets},{"rowMajor",layout.rowMajor},{"constantBytes",layout.size}}).dump()<<'\n';
        auto constants=Load(f.at("camera"));afw_compact_trial::FinishedFrameCamera camera;
        Check(camera.Load(layout,constants,frame,1,int64_t(frame)*1000000,w,h,1-eye,f.at("minDepth"),f.at("maxDepth")),"native camera decoded");
        auto invalid=constants;float nan=std::numeric_limits<float>::quiet_NaN();memcpy(invalid.data()+layout.offsets[0],&nan,4);
        std::array<afw_finished_world::Camera,2> rejected;
        Check(!afw_compact_trial::FinishedFrameCamera::Decode(layout,invalid,frame,1,1,w,h,1-eye,0,1,rejected),"nonfinite camera rejected");
        Check(!afw_compact_trial::FinishedFrameCamera::Decode(layout,std::span(constants).first(16),frame,1,1,w,h,1-eye,0,1,rejected),"short camera rejected");
        auto world=Load(f.at("world")),composite=Load(f.at("composite"));
        auto color=Image(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,world);
        auto depth=Image(d.Get(),w,h,DXGI_FORMAT_R24G8_TYPELESS,Load(f.at("depth")));
        auto motion=Image(d.Get(),w,h,DXGI_FORMAT_R16G16_FLOAT,Load(f.at("motion")));
        auto ui=Image(d.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,Load(f.at("ui")));
        afw_compact_trial::FinishedFrameOutput output;Check(output.Begin(c.Get(),frame,frame,eye,w,h),"finished begin");
        Check(output.Post(c.Get(),"tonemap",nullptr,nullptr,0)&&output.Post(c.Get(),"fullscreen_vr",native.Get(),color.Get(),1),"world snapshot");
        c->UpdateSubresource(color.Get(),0,nullptr,composite.data(),w*4,0);
        Check(output.Post(c.Get(),"ui_composite",native.Get(),color.Get(),2)&&
            output.Seal(c.Get(),native.Get(),color.Get(),2,native.Get(),depth.Get(),native.Get(),motion.Get(),native.Get(),ui.Get()),"finished seal");
        Check(consumer.Prepare(c.Get(),w,h),"warp prepare");
        auto result=consumer.Execute(c.Get(),output,camera,true);
        Check(result["sourceLayout"]=="private_single_eye"&&result["nativeTargetInputs"]==0&&result["uiInputs"]==0,"private source contract");
        result["files"]=consumer.SavePending(c.Get(),argv[3],frame);results.push_back(result);
        bool threw=false;output.Reset();try{consumer.Execute(c.Get(),output,camera,false);}catch(...){threw=true;}Check(threw&&!consumer.Color()&&!consumer.Depth(),"stale source rejected");
    }
    c->ClearState();UINT warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T bytes=0;info->GetMessage(i,nullptr,&bytes);std::vector<char> data(bytes);
        auto msg=reinterpret_cast<D3D11_MESSAGE*>(data.data());info->GetMessage(i,msg,&bytes);
        if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<msg->pDescription<<'\n';}}
    Check(!warnings,"warp debug warnings");std::filesystem::create_directories(argv[3]);
    std::ofstream(std::filesystem::path(argv[3])/"result.json")<<JSON({{"passed",true},{"debugWarnings",warnings},{"results",results},
        {"privateSourcesOnly",true},{"nativeTargetInputs",0},{"productionReady",false}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
