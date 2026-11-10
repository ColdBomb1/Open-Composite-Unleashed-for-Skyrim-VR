// Prove shipped blobs exactly equal the existing release compilation contract.
#define main AFWUnusedReplayMain
#include "AFWRuntimeReplay.cpp"
#undef main
#include "AFWPrecompiledShaders.h"
#include <d3d11sdklayers.h>
int main(int argc,char**argv)try{
    if(argc!=2)throw std::runtime_error("provider.cpp");
    struct Entry {const char* symbol;const char* entry;const unsigned char* bytes;size_t size;};
    const Entry entries[]{
        {"s_warpShaderHLSL","CSNativeWorldDemand",afw_precompiled::repair_demand,sizeof(afw_precompiled::repair_demand)},
        {"s_stereoScatterShaderHLSL","CSBuildRepairQueue",afw_precompiled::repair_queue,sizeof(afw_precompiled::repair_queue)},
        {"s_stereoScatterShaderHLSL","CSQueuedDepth",afw_precompiled::queued_depth,sizeof(afw_precompiled::queued_depth)},
        {"s_warpShaderHLSL","CSNativeWorldLegacyDemand",afw_precompiled::legacy_demand,sizeof(afw_precompiled::legacy_demand)},
        {"s_stereoScatterShaderHLSL","CSQueuedDepthLegacy",afw_precompiled::legacy_queued_depth,sizeof(afw_precompiled::legacy_queued_depth)},
        {"s_stereoScatterShaderHLSL","CSBuildQueueArgs",afw_precompiled::queue_args,sizeof(afw_precompiled::queue_args)},
        {"s_stereoScatterShaderHLSL","CSBuildTargetQueue",afw_precompiled::target_queue,sizeof(afw_precompiled::target_queue)},
        {"s_stereoScatterShaderHLSL","CSQueuedColor",afw_precompiled::queued_color,sizeof(afw_precompiled::queued_color)},

        {"s_warpShaderHLSL","CSMain",afw_precompiled::warp,sizeof(afw_precompiled::warp)},
        {"s_warpShaderHLSL","CSNativeWorld",afw_precompiled::native_world,sizeof(afw_precompiled::native_world)},
        {"s_warpShaderHLSL","CSNativeHands",afw_precompiled::hands,sizeof(afw_precompiled::hands)},
        {"s_stereoScatterShaderHLSL","CSDepth",afw_precompiled::stereo_depth,sizeof(afw_precompiled::stereo_depth)},
        {"s_stereoScatterShaderHLSL","CSColor",afw_precompiled::stereo_color,sizeof(afw_precompiled::stereo_color)},
        {"s_stereoScatterShaderHLSL","CSBodyDepth",afw_precompiled::body_depth,sizeof(afw_precompiled::body_depth)},
        {"s_stereoScatterShaderHLSL","CSBodyResolve",afw_precompiled::body_color,sizeof(afw_precompiled::body_color)},
        {"s_afwCaptureAtlasShaderHLSL","CSMain",afw_precompiled::atlas,sizeof(afw_precompiled::atlas)}};
    const auto provider=Read(argv[1]);size_t bytes=0;
    for(const auto& e:entries){
        auto source=Embedded(provider,e.symbol);ComPtr<ID3DBlob> binary,diagnostics;
        Check(D3DCompile(source.data(),source.size(),"AFW build",nullptr,nullptr,e.entry,"cs_5_0",
            D3DCOMPILE_PACK_MATRIX_ROW_MAJOR|D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&binary,&diagnostics));
        if(binary->GetBufferSize()!=e.size||memcmp(binary->GetBufferPointer(),e.bytes,e.size))
            throw std::runtime_error(std::string("Precompiled bytecode differs: ")+e.symbol+"/"+e.entry);
        bytes+=e.size;
    }
    for(auto backend:{D3D_DRIVER_TYPE_HARDWARE,D3D_DRIVER_TYPE_WARP}){
        ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> ctx;
        Check(D3D11CreateDevice(nullptr,backend,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&ctx));
        ComPtr<ID3D11InfoQueue> messages;Check(device.As(&messages));
        for(const auto& e:entries){ComPtr<ID3D11ComputeShader> shader;Check(device->CreateComputeShader(e.bytes,e.size,nullptr,&shader));}
        for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;messages->GetMessage(i,nullptr,&n);std::vector<uint8_t> b(n);
            auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());Check(messages->GetMessage(i,m,&n));
            if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(m->pDescription);}
    }
    std::cout<<"PASS "<<(sizeof(entries)/sizeof(entries[0]))<<" byte-identical release shaders ("<<bytes<<" bytes); hardware and WARP debug creation\n";
    return 0;
}catch(const std::exception&e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
