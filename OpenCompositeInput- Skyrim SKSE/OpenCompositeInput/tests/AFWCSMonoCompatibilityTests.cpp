#include "AFWCompactFeatureFixture.h"
#include "../src/AFWNativeCatalogReplay.h"
#include <optional>

// Execute the captured installed DeferredComposite program, not a rebuilt CS
// DLL. Compare native packed output with naive and adapted one-eye resources.
// This qualifies one post pass; it never grants whole-pipeline readiness.
using JSON = nlohmann::json;
static Ptr<ID3DBlob> RecipeCode(Includes& includes, const JSON& record, int eye) {
    const auto& recipe = record.at("recipe");
    const auto path = recipe.at("path").get<std::string>();
    const auto source = Read(includes.Path(path.c_str()));
    std::vector<std::pair<std::string, std::optional<std::string>>> owned;
    for (const auto& macro : recipe.at("macros")) {
        if (eye == -2 && macro.at("name") == "VR") continue;
        owned.emplace_back(macro.at("name").get<std::string>(), macro.at("value").is_null() ?
            std::nullopt : std::optional(macro.at("value").get<std::string>()));
    }
    if (eye >= 0) owned.emplace_back("AFW_COMPACT_EYE", std::to_string(eye));
    std::vector<D3D_SHADER_MACRO> macros;
    for (const auto& [name, value] : owned) macros.push_back({ name.c_str(), value ? value->c_str() : nullptr });
    macros.push_back({ nullptr, nullptr });
    Ptr<ID3DBlob> code, error;
    const auto name = "Data/Shaders/" + path;
    const auto hr = D3DCompile(source.data(), source.size(), name.c_str(), macros.data(), &includes,
        recipe.at("entry").get<std::string>().c_str(), recipe.at("profile").get<std::string>().c_str(),
        recipe.at("flags").get<UINT>(), 0, &code, &error);
    if (FAILED(hr) && error) std::cerr << static_cast<const char*>(error->GetBufferPointer()) << '\n';
    HR(hr, "captured recipe compile");
    return code;
}
static Ptr<ID3DBlob> CapturedCode(const JSON& record) {
    const auto bytes = Read(afw_compact_shader::LongPath(record.at("nativeBytecodeFile").get<std::string>()));
    Check(afw_native_replay::Hash({reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()}) ==
        record.at("nativeSHA256").get<std::string>(), "captured native identity");
    Ptr<ID3DBlob> code; HR(D3DCreateBlob(bytes.size(), &code), "captured blob");
    memcpy(code->GetBufferPointer(), bytes.data(), bytes.size()); return code;
}
static Ptr<ID3D11ShaderResourceView> Placeholder(ID3D11Device* device, D3D_SRV_DIMENSION dimension) {
    Ptr<ID3D11ShaderResourceView> view;
    if (dimension == D3D_SRV_DIMENSION_TEXTURE3D) {
        D3D11_TEXTURE3D_DESC desc{}; desc.Width=desc.Height=desc.Depth=4; desc.MipLevels=1;
        desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT; desc.Usage=D3D11_USAGE_DEFAULT;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE; std::array<F4,64> zero{};
        D3D11_SUBRESOURCE_DATA initial{zero.data(),4*sizeof(F4),16*sizeof(F4)};
        Ptr<ID3D11Texture3D> texture; HR(device->CreateTexture3D(&desc,&initial,&texture),"3D placeholder");
        HR(device->CreateShaderResourceView(texture.Get(),nullptr,&view),"3D placeholder view");
    } else {
        Check(dimension==D3D_SRV_DIMENSION_TEXTURECUBE,"owned placeholder dimension");
        D3D11_TEXTURE2D_DESC desc{}; desc.Width=desc.Height=4; desc.MipLevels=1; desc.ArraySize=6;
        desc.SampleDesc.Count=1; desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
        desc.Usage=D3D11_USAGE_DEFAULT; desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags=D3D11_RESOURCE_MISC_TEXTURECUBE; std::array<F4,16> zero{};
        std::array<D3D11_SUBRESOURCE_DATA,6> initial{};
        for(auto& subresource:initial) subresource={zero.data(),4*sizeof(F4),0};
        Ptr<ID3D11Texture2D> texture; HR(device->CreateTexture2D(&desc,initial.data(),&texture),"cube placeholder");
        HR(device->CreateShaderResourceView(texture.Get(),nullptr,&view),"cube placeholder view");
    }
    return view;
}
struct Output { std::vector<F4> color, normal, motion; UINT groupsX{}, groupsY{}; };
static Output Execute(ID3D11Device* device, ID3D11DeviceContext* context, ID3DBlob* code,
                      UINT eyeWidth, UINT height, bool packed, unsigned physicalEye) {
    const UINT width = packed ? eyeWidth*2 : eyeWidth;
    std::vector<F4> colors(width*height), normals(width*height,F4{.5f,.5f,.2f,1}), depths(width*height,F4{1}), zero(width*height);
    for(UINT y=0;y<height;++y) for(UINT x=0;x<width;++x) {
        const unsigned camera=packed ? x/eyeWidth : physicalEye;
        colors[y*width+x]={.1f+.1f*camera+.001f*(x%eyeWidth),.2f+.001f*y,.3f,1};
    }
    auto main=Tex(device,width,height,1,&colors), normalOut=Tex(device,width,height,1), motion=Tex(device,width,height,1);
    auto empty=Tex(device,width,height,1,&zero), depth=Tex(device,width,height,1,&depths);
    auto normal=Tex(device,width,height,1,&normals,DXGI_FORMAT_R16G16B16A16_UNORM);
    std::array<ID3D11ShaderResourceView*,15> inputs{};
    inputs[0]=empty.srv.Get(); inputs[2]=normal.srv.Get(); inputs[4]=depth.srv.Get(); inputs[5]=empty.srv.Get(); inputs[14]=empty.srv.Get();
    const auto reflection=Reflect(code); D3D11_SHADER_DESC desc{}; HR(reflection->GetDesc(&desc),"post reflection");
    std::vector<Ptr<ID3D11ShaderResourceView>> placeholders;
    for(UINT i=0;i<desc.BoundResources;++i) {
        D3D11_SHADER_INPUT_BIND_DESC binding{}; HR(reflection->GetResourceBindingDesc(i,&binding),"post binding");
        if(binding.Type!=D3D_SIT_TEXTURE || inputs.at(binding.BindPoint)) continue;
        Check(binding.BindCount==1,"single texture binding");
        if(binding.Dimension==D3D_SRV_DIMENSION_TEXTURE2D) inputs[binding.BindPoint]=empty.srv.Get();
        else {placeholders.push_back(Placeholder(device,binding.Dimension));inputs[binding.BindPoint]=placeholders.back().Get();}
    }
    auto constants=Defaults(code,width,height);
    // Asymmetric scale and translation distinguish wrong camera selection from
    // wrong packed UVs. Check both against the native reference and an analytic
    // sky motion-vector result. Leave feature switches and reflectance at zero;
    // this is a camera/extent test, not a lighting feature or temporal-history test.
    std::array<float,32> previous{};
    for(unsigned eye=0;eye<2;++eye) {
        auto* matrix=previous.data()+16*eye; matrix[0]=eye?.7f:.8f; matrix[5]=eye?1.2f:.9f;
        matrix[10]=matrix[15]=1; matrix[3]=eye?-.2f:.1f; matrix[7]=eye?.15f:-.05f;
    }
    constants.Set("CameraPreviousViewProjUnjittered",previous.data(),sizeof(previous));
    const UINT interior=1; constants.Set("InInterior",&interior,sizeof(interior));
    context->ClearState(); constants.Bind(device,context);
    D3D11_SAMPLER_DESC samplerDesc{}; samplerDesc.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
    samplerDesc.AddressU=samplerDesc.AddressV=samplerDesc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.MaxLOD=D3D11_FLOAT32_MAX; Ptr<ID3D11SamplerState> sampler;
    HR(device->CreateSamplerState(&samplerDesc,&sampler),"post sampler"); auto rawSampler=sampler.Get();
    context->CSSetSamplers(0,1,&rawSampler); context->CSSetShaderResources(0,UINT(inputs.size()),inputs.data());
    ID3D11UnorderedAccessView* outputs[]={main.uavs[0].Get(),normalOut.uavs[0].Get(),motion.uavs[0].Get()};
    context->CSSetUnorderedAccessViews(0,3,outputs,nullptr); Ptr<ID3D11ComputeShader> shader;
    HR(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader),"actual post shader");
    context->CSSetShader(shader.Get(),nullptr,0); UINT tx=0,ty=0,tz=0; reflection->GetThreadGroupSize(&tx,&ty,&tz);
    Check(tx==8&&ty==8&&tz==1,"captured dispatch coverage");
    Output result; result.groupsX=(width+tx-1)/tx; result.groupsY=(height+ty-1)/ty;
    context->Dispatch(result.groupsX,result.groupsY,1); context->ClearState();
    result.color=Readback(device,context,main); result.normal=Readback(device,context,normalOut);
    result.motion=Readback(device,context,motion); return result;
}
static float Difference(F4 a,F4 b,unsigned components) {
    float diff=0; for(unsigned i=0;i<components;++i) {
        const auto x=reinterpret_cast<const float*>(&a)[i], y=reinterpret_cast<const float*>(&b)[i];
        Check(std::isfinite(x)&&std::isfinite(y),"finite post output"); diff=std::max(diff,std::abs(x-y));
    } return diff;
}
static void AssertNoWarnings(ID3D11InfoQueue* queue) {
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i) {
        SIZE_T size=0; queue->GetMessage(i,nullptr,&size); std::vector<char> bytes(size);
        auto message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data()); HR(queue->GetMessage(i,message,&size),"debug message");
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING) {
            std::cerr<<message->pDescription<<'\n'; throw std::runtime_error("D3D warning");
        }
    }
}
int main(int argc,char** argv) try {
    Check(argc==5,"usage: stagedCameraSources cameraJobJSON hardware|warp outputJSON");
    const bool warp=std::string(argv[3])=="warp"; Check(warp||std::string(argv[3])=="hardware","device choice");
    std::ifstream jobFile(argv[2]); const auto job=JSON::parse(jobFile);
    JSON record; for(const auto& request:job.at("requests"))
        if(request.at("recipe").at("path")=="DeferredCompositeCS.hlsl") record=request;
    Check(!record.is_null(),"captured deferred recipe");
    Includes native,adapted; native.native=afw_compact_shader::LongPath(std::filesystem::path(argv[1])/"native");
    adapted.native=native.native; adapted.overlay=afw_compact_shader::LongPath(std::filesystem::path(argv[1])/"overlay");
    auto original=CapturedCode(record), reproduction=RecipeCode(native,record,-1);
    Check(afw_native_replay::Hash(Bytes(reproduction.Get()))==record.at("nativeSHA256").get<std::string>(),"exact native recipe");
    auto flat=RecipeCode(native,record,-2);
    Check(!afw_compact_shader::Compatible(Reflect(original.Get()).Get(),Reflect(flat.Get()).Get()),"global VR define removal breaks native ABI");
    std::array<Ptr<ID3DBlob>,2> variants={RecipeCode(adapted,record,0),RecipeCode(adapted,record,1)};
    for(const auto& variant:variants) Check(afw_compact_shader::Compatible(Reflect(original.Get()).Get(),Reflect(variant.Get()).Get()),"compact post ABI");
    Ptr<ID3D11Device> device; Ptr<ID3D11DeviceContext> context; D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,&level,&context),"device");
    Ptr<ID3D11InfoQueue> queue; HR(device.As(&queue),"debug queue");
    JSON rows=JSON::array(); size_t matchedPixels=0;
    for(auto [width,height]:std::array<std::pair<UINT,UINT>,3>{{{97,53},{53,97},{128,64}}}) {
        const auto reference=Execute(device.Get(),context.Get(),original.Get(),width,height,true,0);
        for(unsigned eye=0;eye<2;++eye) {
            const auto naive=Execute(device.Get(),context.Get(),original.Get(),width,height,false,eye);
            const auto compact=Execute(device.Get(),context.Get(),variants[eye].Get(),width,height,false,eye);
            size_t bad=0; float maxError=0;
            for(UINT y=0;y<height;++y) for(UINT x=0;x<width;++x) {
                const size_t index=y*width+x, packedIndex=y*(2*width)+x+eye*width;
                Near(compact.color[index].x,reference.color[packedIndex].x,"compact color reference");
                Check(Difference(compact.color[index],reference.color[packedIndex],4)<3e-4f,"compact color reference");
                Check(Difference(compact.normal[index],reference.normal[packedIndex],4)<3e-4f,"compact normal reference");
                const float error=Difference(compact.motion[index],reference.motion[packedIndex],2); maxError=std::max(maxError,error);
                Check(error<3e-4f,"compact motion reference");
                const float ndcX=2*(x+.5f)/width-1,ndcY=1-2*(y+.5f)/height;
                Near(compact.motion[index].x,.5f*((eye?-.3f:-.2f)*ndcX+(eye?-.2f:.1f)),"full selected-eye horizontal FOV");
                Near(compact.motion[index].y,-.5f*((eye?.2f:-.1f)*ndcY+(eye?.15f:-.05f)),"selected physical camera");
                bad+=Difference(naive.motion[index],reference.motion[packedIndex],2)>3e-4f; ++matchedPixels;
            }
            Check(bad>size_t(width)*height/2,"native VR on compact extent counterexample");
            Check(compact.groupsX<reference.groupsX&&compact.groupsY==reference.groupsY,"one-eye dispatch footprint");
            rows.push_back({{"eyeWidth",width},{"height",height},{"physicalEye",eye},{"nativeCompactWrongMotionPixels",bad},
                {"adaptedMatchedPixels",size_t(width)*height},{"adaptedMaxMotionError",maxError},
                {"nativePackedGroups",reference.groupsX*reference.groupsY},{"adaptedCompactGroups",compact.groupsX*compact.groupsY}});
        }
    }
    context->ClearState(); context->Flush(); AssertNoWarnings(queue.Get());
    JSON result={{"passed",true},{"device",warp?"warp":"hardware"},{"nativeSHA256",record.at("nativeSHA256")},
        {"recipe",record.at("recipe")},{"matchedPixels",matchedPixels},{"cases",rows},{"debugWarnings",0},
        {"globalVRDefineRemovalCompatibleABI",false},
        {"adaptedSHA256",{afw_native_replay::Hash(Bytes(variants[0].Get())),afw_native_replay::Hash(Bytes(variants[1].Get()))}},
        {"liveReady",false},{"gameLaunched",false},{"performanceMeasured",false},
        {"limitations",{"One captured deferred pass; feature switches off and sky depth selected to expose camera/UV semantics.",
          "No full renderer, upscaler, histories, geometry, UI, ENB or XR integration is qualified."}}};
    std::ofstream output(argv[4],std::ios::binary|std::ios::trunc); Check(bool(output),"result output"); output<<result.dump(2)<<'\n';
    std::cout<<JSON({{"passed",true},{"device",result["device"]},{"matchedPixels",matchedPixels},{"cases",rows.size()},
        {"debugWarnings",0},{"liveReady",false}}).dump()<<'\n'; return 0;
} catch(const std::exception& error) { std::cerr<<"CS mono compatibility: "<<error.what()<<'\n'; return 1; }
