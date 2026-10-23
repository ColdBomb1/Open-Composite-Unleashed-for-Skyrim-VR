#pragma once
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWSourceInputsControl.h"
#include <wrl/client.h>
#include <mutex>
#include <atomic>

namespace afw_probe {
// Capture startup must not require AFW runtime readiness: native references
// intentionally keep that runtime disabled. Native Submit grants only the next
// frame, not permanent thread ownership: Skyrim changes Submit threads when a
// save finishes loading. Draw/setup workers cannot extend this grant.
class CaptureRendererWitness {
    std::mutex mutex_;
    DWORD owner_=0;
    uint32_t sequence_=0;
    bool ready_=false;
    std::atomic<bool> observed_{false};
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> depth_;
public:
    HRESULT Observe(const afw_source_inputs::SubmitV1& v){
        if(!afw_source_inputs::Valid(v))return E_INVALIDARG;
        std::lock_guard lock(mutex_);
        const auto caller=GetCurrentThreadId();
        // Both eyes submit the same sequence. A duplicate from another thread,
        // or an older submit, cannot steal/revoke the latest renderer witness.
        if(observed_ && int32_t(v.sequence-sequence_)<0)return E_INVALIDARG;
        if(observed_ && v.sequence==sequence_ && owner_!=caller)return RPC_E_WRONG_THREAD;
        if(!v.worldReady){owner_=caller;sequence_=v.sequence;observed_=true;ready_=false;return S_FALSE;}
        if(!v.mainDepth||v.context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return E_INVALIDARG;
        Microsoft::WRL::ComPtr<ID3D11Device> contextDevice,depthDevice;
        v.context->GetDevice(&contextDevice);v.mainDepth->GetDevice(&depthDevice);
        D3D11_TEXTURE2D_DESC d{};v.mainDepth->GetDesc(&d);
        if(contextDevice!=depthDevice||!d.Width||d.Width%2||!d.Height||d.ArraySize!=1||d.MipLevels!=1||d.SampleDesc.Count!=1||!(d.BindFlags&D3D11_BIND_DEPTH_STENCIL))return E_INVALIDARG;
        owner_=caller;sequence_=v.sequence;context_=v.context;depth_=v.mainDepth;observed_=true;ready_=true;return S_OK;
    }
    bool Observed() const {return observed_.load(std::memory_order_acquire);}
    bool Matches(ID3D11DeviceContext* c,uint32_t sequence,uint64_t depth){
        std::lock_guard lock(mutex_);
        return ready_&&owner_==GetCurrentThreadId()&&context_.Get()==c&&sequence_+1u==sequence&&
            reinterpret_cast<uint64_t>(depth_.Get())==depth;
    }
};
}
