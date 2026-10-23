// A separate DLL deliberately owns a separate MinHook instance, like the
// backend. The plugin's observer must install after this render-target hook.
#include <d3d11.h>
#include <MinHook.h>
using RT=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,ID3D11RenderTargetView* const*,ID3D11DepthStencilView*);
static RT original=nullptr;static unsigned calls=0;
static void STDMETHODCALLTYPE Hook(ID3D11DeviceContext* c,UINT n,ID3D11RenderTargetView* const* r,ID3D11DepthStencilView* d){++calls;original(c,n,r,d);}
extern "C" __declspec(dllexport) bool InstallForeign(ID3D11DeviceContext* c){
    auto s=MH_Initialize();if(s!=MH_OK&&s!=MH_ERROR_ALREADY_INITIALIZED)return false;
    auto t=*reinterpret_cast<void***>(c);
    return MH_CreateHook(t[33],reinterpret_cast<void*>(Hook),reinterpret_cast<void**>(&original))==MH_OK&&MH_EnableHook(t[33])==MH_OK;
}
extern "C" __declspec(dllexport) unsigned ForeignCalls(){return calls;}
