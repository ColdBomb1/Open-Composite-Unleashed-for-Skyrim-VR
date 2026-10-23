#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

// Descriptor inspection only: never begin a session, acquire an image, or
// submit a frame. The temporary session/swapchains are destroyed on exit.
template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
static void Check(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}
struct Instance {XrInstance value=XR_NULL_HANDLE;~Instance(){if(value)xrDestroyInstance(value);}};
struct Session {XrSession value=XR_NULL_HANDLE;~Session(){if(value)xrDestroySession(value);}};
struct Swapchain {XrSwapchain value=XR_NULL_HANDLE;~Swapchain(){if(value)xrDestroySwapchain(value);}};
int main()try{
    const char* extension=XR_KHR_D3D11_ENABLE_EXTENSION_NAME;
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};ci.enabledExtensionCount=1;ci.enabledExtensionNames=&extension;
    std::strcpy(ci.applicationInfo.applicationName,"AFW descriptor inspection");ci.applicationInfo.apiVersion=XR_CURRENT_API_VERSION;
    Instance instance;Check(XR_SUCCEEDED(xrCreateInstance(&ci,&instance.value)),"xrCreateInstance");
    XrInstanceProperties props{XR_TYPE_INSTANCE_PROPERTIES};Check(XR_SUCCEEDED(xrGetInstanceProperties(instance.value,&props)),"runtime properties");
    std::cout<<"runtime="<<props.runtimeName<<" noBeginSession=1 noAcquireImage=1 noFrameSubmission=1\n";
    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};systemInfo.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system;Check(XR_SUCCEEDED(xrGetSystem(instance.value,&systemInfo,&system)),"xrGetSystem");
    PFN_xrGetD3D11GraphicsRequirementsKHR getRequirements=nullptr;
    Check(XR_SUCCEEDED(xrGetInstanceProcAddr(instance.value,"xrGetD3D11GraphicsRequirementsKHR",reinterpret_cast<PFN_xrVoidFunction*>(&getRequirements))),"requirements entry");
    XrGraphicsRequirementsD3D11KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    Check(XR_SUCCEEDED(getRequirements(instance.value,system,&requirements)),"graphics requirements");
    Ptr<IDXGIFactory1> factory;Check(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))),"DXGI factory");
    Ptr<IDXGIAdapter1> adapter;
    for(UINT i=0;;++i){Ptr<IDXGIAdapter1> candidate;if(factory->EnumAdapters1(i,&candidate)==DXGI_ERROR_NOT_FOUND)break;
        DXGI_ADAPTER_DESC1 desc{};Check(SUCCEEDED(candidate->GetDesc1(&desc)),"adapter desc");
        if(!std::memcmp(&desc.AdapterLuid,&requirements.adapterLuid,sizeof(LUID))){adapter=candidate;break;}}
    Check(bool(adapter),"runtime adapter missing");Ptr<ID3D11Device> device;
    Check(SUCCEEDED(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,&requirements.minFeatureLevel,1,D3D11_SDK_VERSION,&device,nullptr,nullptr)),"D3D11 device");
    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};binding.device=device.Get();
    XrSessionCreateInfo sc{XR_TYPE_SESSION_CREATE_INFO};sc.next=&binding;sc.systemId=system;
    Session session;Check(XR_SUCCEEDED(xrCreateSession(instance.value,&sc,&session.value)),"xrCreateSession");
    uint32_t count=0;Check(XR_SUCCEEDED(xrEnumerateSwapchainFormats(session.value,0,&count,nullptr)),"format count");
    std::vector<int64_t> formats(count);Check(XR_SUCCEEDED(xrEnumerateSwapchainFormats(session.value,count,&count,formats.data())),"formats");
    unsigned inspected=0;
    for(auto format:{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB}){
        bool available=false;for(auto f:formats)available|=f==format;
        if(!available){std::cout<<"requestedFormat="<<format<<" unavailable=1\n";continue;}
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};info.format=format;info.width=3594;info.height=2683;
        info.faceCount=info.arraySize=info.sampleCount=info.mipCount=1;
        info.usageFlags=XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT|XR_SWAPCHAIN_USAGE_SAMPLED_BIT|XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        Swapchain swapchain;Check(XR_SUCCEEDED(xrCreateSwapchain(session.value,&info,&swapchain.value)),"xrCreateSwapchain");
        Check(XR_SUCCEEDED(xrEnumerateSwapchainImages(swapchain.value,0,&count,nullptr)),"image count");
        std::vector<XrSwapchainImageD3D11KHR> images(count,{XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
        Check(XR_SUCCEEDED(xrEnumerateSwapchainImages(swapchain.value,count,&count,reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()))),"images");
        ++inspected;
        for(UINT i=0;i<count;++i){D3D11_TEXTURE2D_DESC d{};images[i].texture->GetDesc(&d);
            std::cout<<"requestedFormat="<<format<<" image="<<i<<" resourceFormat="<<d.Format<<" width="<<d.Width<<" height="<<d.Height
                <<" mips="<<d.MipLevels<<" arrays="<<d.ArraySize<<" samples="<<d.SampleDesc.Count<<" usage="<<d.Usage<<" bind="<<d.BindFlags<<" misc="<<d.MiscFlags<<'\n';}
    }
    Check(inspected>0,"no RGBA swapchain format available");
    std::cout<<"DESCRIPTOR PROBE PASS temporarySessionOnly=1\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
