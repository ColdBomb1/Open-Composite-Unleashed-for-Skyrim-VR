#include "AFWCompactFeatureFixture.h"
#include "../src/AFWShaderDeclarations.h"
#include "../src/AFWCompactConstantDomain.h"
#include <nlohmann/json.hpp>

using JSON=nlohmann::json;
struct ScalarImage {Ptr<ID3D11Texture2D> texture;Ptr<ID3D11ShaderResourceView> srv;Ptr<ID3D11UnorderedAccessView> uav;UINT width=0,height=0;};
static ScalarImage Scalar(ID3D11Device* device,UINT w,UINT h){
    ScalarImage result;result.width=w;result.height=h;D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=1;
    d.Format=DXGI_FORMAT_R32_FLOAT;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    HR(device->CreateTexture2D(&d,nullptr,&result.texture),"scalar texture");HR(device->CreateShaderResourceView(result.texture.Get(),nullptr,&result.srv),"scalar SRV");
    HR(device->CreateUnorderedAccessView(result.texture.Get(),nullptr,&result.uav),"scalar UAV");return result;
}
static std::vector<float> ReadScalar(ID3D11Device* device,ID3D11DeviceContext* context,const ScalarImage& image){
    context->ClearState();D3D11_TEXTURE2D_DESC d{};image.texture->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(device->CreateTexture2D(&d,nullptr,&staging),"scalar staging");context->CopyResource(staging.Get(),image.texture.Get());
    D3D11_MAPPED_SUBRESOURCE m{};HR(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"scalar readback");std::vector<float> result(image.width*image.height);
    for(UINT y=0;y<image.height;++y)memcpy(result.data()+y*image.width,static_cast<const uint8_t*>(m.pData)+y*m.RowPitch,image.width*sizeof(float));
    context->Unmap(staging.Get(),0);return result;
}
static Ptr<ID3D11Buffer> PostConstants(ID3D11Device* d,std::span<const uint8_t> data){
    D3D11_BUFFER_DESC desc{};desc.ByteWidth=UINT(data.size());desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA initial{data.data()};
    Ptr<ID3D11Buffer> result;HR(d->CreateBuffer(&desc,&initial,&result),"post CB");return result;
}
template<class T,size_t N>static Ptr<ID3D11Buffer> PostConstants(ID3D11Device* d,const std::array<T,N>& v){return PostConstants(d,{reinterpret_cast<const uint8_t*>(v.data()),sizeof(v)});}
int main(int argc,char** argv)try{
    Check(argc==4,"usage: hardware|warp preparedJobs result.json");const bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");std::ifstream file(argv[2]);const auto jobs=JSON::parse(file);
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL feature{};
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,
        D3D11_SDK_VERSION,&d,&feature,&c),"device");Ptr<ID3D11InfoQueue> queue;HR(d.As(&queue),"debug queue");
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD=D3D11_FLOAT32_MAX;Ptr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler),"post sampler");
    constexpr UINT width=967,height=1633;constexpr uint64_t generation=138;const float color[4]{.25f,.5f,.75f,1};const float sentinel[4]{-1,-1,-1,-1};
    JSON results=JSON::array();size_t checked=0,varyingChecked=0;
    for(const auto& job:jobs){
        const auto raw=Read(afw_compact_shader::LongPath(std::filesystem::path(job["path"].get<std::string>())));
        const auto bytes=std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(raw.data()),raw.size());afw_compact_shader::Digest hash{};
        Check(afw_compact_shader::Hash(bytes,hash)&&afw_compact_shader::Hex(hash)==job["sha256"].get<std::string>(),"exact executed native bytecode");
        const auto declarations=afw_shader_declarations::Prepare(bytes);Check(declarations.valid,"native declarations");
        const UINT footprintX=job["outputPixelsPerGroup"][0],footprintY=job["outputPixelsPerGroup"][1];
        const auto kernel=afw_compact_work::Kernel::PrepareExact(bytes,{footprintX,footprintY});Check(kernel.Valid(),"qualified post footprint");
        Ptr<ID3D11ComputeShader> shader;HR(d->CreateComputeShader(bytes.data(),bytes.size(),nullptr,&shader),"unchanged native post shader");
        const auto role=job["role"].get<std::string>();const bool scalar=role.starts_with("volumetric");const bool copy=role=="copy_region";
        using namespace afw_compact_constants;
        const Domains nativeDomain{{width*2,height},{width*2,height}},compactDomain{{width,height},{width,height}};
        const std::vector<Field> fields=copy?std::vector<Field>{{0,Encoding::UInt32,Quantity::SourceOriginX},{4,Encoding::UInt32,Quantity::SourceOriginY},
            {8,Encoding::UInt32,Quantity::OutputWidth},{12,Encoding::UInt32,Quantity::OutputHeight},
            {16,Encoding::UInt32,Quantity::DestinationOriginX},{20,Encoding::UInt32,Quantity::DestinationOriginY}}:
            std::vector<Field>{{0,Encoding::Float32,Quantity::InputInverseWidth},{4,Encoding::Float32,Quantity::InputInverseHeight}};
        const auto dimensionRecipe=Recipe::Prepare(hash,32,fields);Check(dimensionRecipe.Valid(),"code-specific native dimension recipe");
        const std::array<Field,4> scalarFields{{{0,Encoding::Int32,Quantity::OutputWidth},{4,Encoding::Int32,Quantity::OutputHeight},
            {8,Encoding::Int32,Quantity::OutputWidthMinusOne},{12,Encoding::Int32,Quantity::OutputHeightMinusOne}}};
        const auto scalarRecipe=Recipe::Prepare(hash,16,scalarFields);
        std::array<uint8_t,32> nativeParameters{};
        if(copy){const std::array<UINT,8> v{0,0,width*2,height,0,0,0,0};memcpy(nativeParameters.data(),v.data(),32);}
        else{const std::array<float,8> v{1.f/(width*2),1.f/height,0,0,1,1,0,0};memcpy(nativeParameters.data(),v.data(),32);}
        std::array<uint8_t,32> compactParameters{};
        Check(dimensionRecipe.Rewrite(hash,nativeDomain,compactDomain,nativeParameters,compactParameters),"native dimensions validated before field-only rewrite");
        for(size_t offset=0;offset<32;offset+=4)if(std::ranges::none_of(fields,[&](const Field& f){return f.offset==offset;}))
            Check(memcmp(nativeParameters.data()+offset,compactParameters.data()+offset,4)==0,"unrelated material/matrix bytes preserved");
        auto wrongCode=hash;wrongCode[0]^=1;std::array<uint8_t,32> unchanged{};unchanged.fill(0xaa);auto rejected=unchanged;
        Check(!dimensionRecipe.Rewrite(wrongCode,nativeDomain,compactDomain,nativeParameters,rejected)&&rejected==unchanged,"changed code cannot reuse dimension ABI");
        auto unexpected=nativeParameters;unexpected[0]^=1;
        Check(!dimensionRecipe.Rewrite(hash,nativeDomain,compactDomain,unexpected,rejected)&&rejected==unchanged,"unexpected native upload is rejected transactionally");
        auto negative=nativeDomain;negative.input.originX=-1;
        Check(!dimensionRecipe.Rewrite(hash,negative,compactDomain,nativeParameters,rejected)&&rejected==unchanged,"negative pixel origin rejected before unsigned conversion");
        auto alias=nativeParameters;
        Check(dimensionRecipe.Rewrite(hash,nativeDomain,compactDomain,alias,alias)&&alias==compactParameters,"in-place rewrite preserves unrelated bytes");
        alias=unexpected;const auto aliasBefore=alias;
        Check(!dimensionRecipe.Rewrite(hash,nativeDomain,compactDomain,alias,alias)&&alias==aliasBefore,"in-place rejection preserves original upload");
        const std::array<Field,2> duplicate{{fields[0],fields[0]}};Check(!Recipe::Prepare(hash,32,duplicate).Valid(),"ambiguous field recipe rejected");
        auto nativeSource=Tex(d.Get(),width*2,height,1),nativeOutput=Tex(d.Get(),width*2,height,1);
        // Compact output mip uses odd allocation rounding, not an old dispatch
        // divided by two. Both physical cameras own image origin zero.
        auto compactSource=Tex(d.Get(),width,height,1),compactOutput=Tex(d.Get(),width*2+1,height*2+1,2);
        auto nativeScalar=Scalar(d.Get(),width*2,height),nativeScalarOut=Scalar(d.Get(),width*2,height);
        auto compactScalar=Scalar(d.Get(),width,height),compactScalarOut=Scalar(d.Get(),width,height);
        auto nativeDepth=Scalar(d.Get(),width*2,height),compactDepth=Scalar(d.Get(),width,height);
        Check(afw_compact_work::Tag(compactOutput.texture.Get(),afw_compact_work::Storage::CompactScene,generation)&&
              afw_compact_work::Tag(compactScalarOut.texture.Get(),afw_compact_work::Storage::CompactScene,generation),"owned compact targets");
        auto bind=[&](bool compact){
            c->ClearState();c->CSSetShader(shader.Get(),nullptr,0);auto s=sampler.Get();c->CSSetSamplers(0,1,&s);c->CSSetSamplers(1,1,&s);
            const auto params=PostConstants(d.Get(),compact?compactParameters:nativeParameters);auto b=params.Get();c->CSSetConstantBuffers(0,1,&b);
            Ptr<ID3D11Buffer> dimensions;if(scalar){
                const std::array<int,4> v{int(width*2),int(height),int(width*2-1),int(height-1)};std::array<uint8_t,16> nativeBytes{},compactBytes{};
                memcpy(nativeBytes.data(),v.data(),16);Check(scalarRecipe.Rewrite(hash,nativeDomain,compactDomain,nativeBytes,compactBytes),"scalar native dimension validation");
                dimensions=PostConstants(d.Get(),compact?compactBytes:nativeBytes);
                b=dimensions.Get();c->CSSetConstantBuffers(1,1,&b);}
            ID3D11ShaderResourceView* source=scalar?(compact?compactScalar.srv.Get():nativeScalar.srv.Get()):(compact?compactSource.srv.Get():nativeSource.srv.Get());
            c->CSSetShaderResources(0,1,&source);if(scalar){source=compact?compactDepth.srv.Get():nativeDepth.srv.Get();c->CSSetShaderResources(1,1,&source);}
            auto output=scalar?(compact?compactScalarOut.uav.Get():nativeScalarOut.uav.Get()):(compact?compactOutput.uavs[1].Get():nativeOutput.uavs[0].Get());
            c->CSSetUnorderedAccessViews(0,1,&output,nullptr);
        };
        c->ClearUnorderedAccessViewFloat(nativeSource.uavs[0].Get(),color);c->ClearUnorderedAccessViewFloat(nativeScalar.uav.Get(),color);
        std::vector<F4> cameraPixels;
        if(copy){cameraPixels.resize(width*2*height);for(UINT y=0;y<height;++y)for(UINT x=0;x<width*2;++x)
            cameraPixels[size_t(y)*width*2+x]={.15f+(x/width)*.4f+(x%width)*.00005f+y*.00001f,.3f+(x/width)*.2f,.75f,1};
            c->UpdateSubresource(nativeSource.texture.Get(),0,nullptr,cameraPixels.data(),width*2*sizeof(F4),0);}
        c->ClearUnorderedAccessViewFloat(nativeDepth.uav.Get(),color);c->ClearUnorderedAccessViewFloat(nativeOutput.uavs[0].Get(),sentinel);
        c->ClearUnorderedAccessViewFloat(nativeScalarOut.uav.Get(),sentinel);bind(false);
        const UINT nativeX=(width*2+footprintX-1)/footprintX,nativeY=(height+footprintY-1)/footprintY;c->Dispatch(nativeX,nativeY,1);
        const auto nativePixels=scalar?std::vector<F4>{}:Readback(d.Get(),c.Get(),nativeOutput,0);
        const auto nativeValues=scalar?ReadScalar(d.Get(),c.Get(),nativeScalarOut):std::vector<float>{};
        unsigned badNaive=0;JSON cameras=JSON::array();
        for(UINT eye=0;eye<2;++eye){
            const afw_compact_work::Frame frame{generation,eye,eye};auto out=scalar?compactScalarOut.uav.Get():compactOutput.uavs[1].Get();
            const auto plan=afw_compact_work::PlanDispatch(frame,out,kernel);Check(plan.valid&&plan.extent.width==width&&plan.extent.height==height,"actual compact mip plan");
            c->ClearUnorderedAccessViewFloat(compactSource.uavs[0].Get(),color);c->ClearUnorderedAccessViewFloat(compactScalar.uav.Get(),color);
            if(copy){std::vector<F4> sourcePixels(width*height);for(UINT y=0;y<height;++y)
                memcpy(sourcePixels.data()+size_t(y)*width,cameraPixels.data()+size_t(y)*width*2+eye*width,width*sizeof(F4));
                c->UpdateSubresource(compactSource.texture.Get(),0,nullptr,sourcePixels.data(),width*sizeof(F4),0);}
            c->ClearUnorderedAccessViewFloat(compactDepth.uav.Get(),color);c->ClearUnorderedAccessViewFloat(out,sentinel);bind(true);c->Dispatch(plan.x,plan.y,plan.z);
            const auto pixels=scalar?std::vector<F4>{}:Readback(d.Get(),c.Get(),compactOutput,1);
            const auto values=scalar?ReadScalar(d.Get(),c.Get(),compactScalarOut):std::vector<float>{};
            for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){
                const size_t local=size_t(y)*width+x,native=size_t(y)*width*2+eye*width+x;
                if(scalar){Near(values[local],nativeValues[native],"actual compact/native scalar post equality");Near(values[local],color[0],"complete scalar coverage");}
                else {Near(pixels[local].x,nativePixels[native].x,"actual compact/native post equality");Near(pixels[local].x,copy?cameraPixels[native].x:color[0],"complete RGBA coverage");
                    Near(pixels[local].y,nativePixels[native].y,"actual post green equality");Near(pixels[local].z,nativePixels[native].z,"actual post blue equality");}
                ++checked;
            }
            // Demonstrate the defect, with the same bytecode and constants:
            // numthreads includes halo lanes and can leave pixels unwritten.
            const auto naive=afw_compact_work::Kernel::Prepare(bytes);const auto wrong=afw_compact_work::PlanDispatch(frame,out,naive);
            if(wrong.x!=plan.x||wrong.y!=plan.y){
                c->ClearUnorderedAccessViewFloat(out,sentinel);bind(true);c->Dispatch(wrong.x,wrong.y,wrong.z);
                if(scalar){const auto bad=ReadScalar(d.Get(),c.Get(),compactScalarOut);badNaive+=unsigned(std::ranges::count(bad,-1.f));}
                else{const auto bad=Readback(d.Get(),c.Get(),compactOutput,1);badNaive+=unsigned(std::ranges::count_if(bad,[](const F4& p){return p.x==-1;}));}
            }
            cameras.push_back({{"physicalEye",eye},{"groups",{plan.x,plan.y,plan.z}},{"origin",{0,0}},{"extent",{width,height}}});
        }
        if(footprintX!=declarations.threads[0]||footprintY!=declarations.threads[1])Check(badNaive>0,"halo output footprint regression exposes holes");
        // Nonuniform camera-specific input also checks coordinate/group origins.
        // Packed horizontal filtering samples across its eye split; compact
        // filtering clamps at each camera boundary. Compare the interior and
        // record that border difference separately, never call it a full-scene
        // or stereo-border qualification.
        size_t varyingPixels=0,borderDifferences=0;
        if(!copy){
            std::vector<F4> colors(size_t(width)*2*height);std::vector<float> signals(colors.size());
            for(UINT y=0;y<height;++y)for(UINT x=0;x<width*2;++x){const float pattern=.1f+.35f*(x/width)+
                .13f*std::sin(float(x%width)*.067f)+.07f*std::cos(float(y)*.053f);
                colors[size_t(y)*width*2+x]={pattern,pattern*.75f+.1f,pattern*.5f+.2f,1};signals[size_t(y)*width*2+x]=pattern;}
            c->ClearState();c->UpdateSubresource(nativeSource.texture.Get(),0,nullptr,colors.data(),width*2*sizeof(F4),0);
            c->UpdateSubresource(nativeScalar.texture.Get(),0,nullptr,signals.data(),width*2*sizeof(float),0);
            bind(false);c->Dispatch(nativeX,nativeY,1);
            const auto nativeColour=scalar?std::vector<F4>{}:Readback(d.Get(),c.Get(),nativeOutput,0);
            const auto nativeSignal=scalar?ReadScalar(d.Get(),c.Get(),nativeScalarOut):std::vector<float>{};
            const UINT border=role=="gaussian_h"?9:role=="volumetric_h"?12:0;
            for(UINT eye=0;eye<2;++eye){
                std::vector<F4> localColors(size_t(width)*height);std::vector<float> localSignals(localColors.size());
                for(UINT y=0;y<height;++y){memcpy(localColors.data()+size_t(y)*width,colors.data()+size_t(y)*width*2+eye*width,width*sizeof(F4));
                    memcpy(localSignals.data()+size_t(y)*width,signals.data()+size_t(y)*width*2+eye*width,width*sizeof(float));}
                c->ClearState();c->UpdateSubresource(compactSource.texture.Get(),0,nullptr,localColors.data(),width*sizeof(F4),0);
                c->UpdateSubresource(compactScalar.texture.Get(),0,nullptr,localSignals.data(),width*sizeof(float),0);
                bind(true);const auto plan=afw_compact_work::PlanDispatch({generation,eye,eye},scalar?compactScalarOut.uav.Get():compactOutput.uavs[1].Get(),kernel);
                c->Dispatch(plan.x,plan.y,plan.z);
                const auto localColour=scalar?std::vector<F4>{}:Readback(d.Get(),c.Get(),compactOutput,1);
                const auto localSignal=scalar?ReadScalar(d.Get(),c.Get(),compactScalarOut):std::vector<float>{};
                for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){const size_t local=size_t(y)*width+x,native=size_t(y)*width*2+eye*width+x;
                    const float a=scalar?localSignal[local]:localColour[local].x,b=scalar?nativeSignal[native]:nativeColour[native].x;
                    if(x>=border&&x<width-border){Near(a,b,"nonuniform native/compact post interior");++varyingPixels;}
                    else if(std::abs(a-b)>3e-4f)++borderDifferences;
                }
            }
            varyingChecked+=varyingPixels;
        }
        results.push_back({{"role",role},{"sha256",job["sha256"]},{"numthreads",declarations.threads},{"outputPixelsPerGroup",{footprintX,footprintY}},
            {"nativeGroups",{nativeX,nativeY,1}},{"compactCameras",cameras},{"unwrittenPixelsWithNaiveNumthreads",badNaive},
            {"nativeBytecodeUnchanged",true},{"nonuniformInteriorPixelsCompared",varyingPixels},{"packedEyeBorderDifferences",borderDifferences},
            {"cameraBoundaryContentQualified",copy},{"distinctCameraColours",true}});
    }
    c->ClearState();c->Flush();for(UINT64 i=0;i<queue->GetNumStoredMessages();++i){SIZE_T size=0;queue->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
        auto message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,message,&size),"debug message");
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<message->pDescription<<'\n';throw std::runtime_error("D3D debug warning");}}
    JSON result={{"passed",true},{"device",warp?"warp":"hardware"},{"pixelsCompared",checked},{"nonuniformInteriorPixelsCompared",varyingChecked},{"programs",results},{"debugWarnings",0},
        {"nativeDimensionUploadsValidated",true},{"unrelatedConstantBytesPreserved",true},{"changedCodeAndUnexpectedUploadsRejected",true},
        {"realSceneContentQualified",false},{"wholePipelineReady",false},{"performanceMeasured",false}};
    std::ofstream(argv[3])<<result.dump(2)<<'\n';std::cout<<JSON({{"passed",true},{"pixelsCompared",checked},{"programs",results.size()}}).dump()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
