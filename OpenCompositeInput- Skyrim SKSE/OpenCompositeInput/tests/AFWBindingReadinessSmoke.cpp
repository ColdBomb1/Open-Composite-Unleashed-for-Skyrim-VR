#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

// Load the production backend in the parser smoke's isolated DLL/config/log
// directory. No OpenVR export is called and no runtime/session is initialized.
int main(int argc,char** argv)try{
    if(argc!=4)throw std::runtime_error("usage: backendDLL expectedReady hardware|warp");
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
    const auto library=LoadLibraryW(std::filesystem::path(argv[1]).wstring().c_str());
    if(!library)throw std::runtime_error("production DLL load");
    using Ready=bool(__cdecl*)(ID3D11DeviceContext*);
    const auto ready=reinterpret_cast<Ready>(GetProcAddress(library,"OCUAFWRenderBindingsReadyV1"));
    if(!ready)throw std::runtime_error("production readiness export missing");
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context,deferred;
    const bool hardware=std::string(argv[3])=="hardware",expected=std::string(argv[2])=="1";
    if(FAILED(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,
        nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context))||
        FAILED(device->CreateDeferredContext(0,&deferred)))throw std::runtime_error("device/context");
    if(ready(nullptr)||ready(deferred.Get()))throw std::runtime_error("null/deferred context authorized");
    if(ready(context.Get())!=expected)throw std::runtime_error("configuration readiness mismatch");
    std::cout<<"BINDING EXPORT PASS device="<<argv[3]<<" immediateReady="<<expected
        <<" nullRejected=1 deferredRejected=1 productionDLL=1 vrInitialized=0\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
