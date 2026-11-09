#pragma once
#ifdef OC_HAS_FSR3
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <cstdint>
#include <array>
#include "DlssContracts.h"
#include "FsrMotionAudit.h"
#pragma warning(push)
#pragma warning(disable: 4005)
#include <ffx_api.h>
#pragma warning(pop)
class Fsr3Upscaler {
public:
    Fsr3Upscaler() = default;
    ~Fsr3Upscaler();
    Fsr3Upscaler(const Fsr3Upscaler&) = delete;
    Fsr3Upscaler& operator=(const Fsr3Upscaler&) = delete;
    bool Initialize(ID3D11Device*);
    void Shutdown();
    bool IsReady() const { return m_ready; }
    struct DispatchParams {
        ID3D11Texture2D* color = nullptr;
        const D3D11_BOX* colorSourceRegion = nullptr;
        ID3D11Texture2D* motionVectors = nullptr;
        const D3D11_BOX* mvSourceRegion = nullptr;
        ID3D11Texture2D* depth = nullptr;
        const D3D11_BOX* depthSourceRegion = nullptr;
        ID3D11Texture2D* reactiveMask = nullptr;
        const D3D11_BOX* reactiveSourceRegion = nullptr;
        float jitterX = 0, jitterY = 0, deltaTimeMs = 0;
        uint32_t renderWidth = 0, renderHeight = 0, outputWidth = 0, outputHeight = 0;
        float cameraNear = 0, cameraFar = 0, cameraFovY = 0, sharpness = 0;
        bool reset = false, jitterCancellation = false;
        float viewToMeters = 0, mvScale = 1;
        int debugMode = 0;
        // Submit color is tonemapped sRGB; Skyrim depth is standard Z.
        // These are part of the context key, not inferred from the texture type.
        bool depthInverted = false, colorSRGB = true, highDynamicRange = false;
        float preExposure = 1;
        // Opt-in bounded background probe; never changes inputs or history.
        bool motionAudit=false;
        ID3D11Texture2D* auditRawMotion=nullptr;
        D3D11_BOX auditRawRegion{};
        fsr_motion_audit::Metadata auditMetadata{};
    };
    // GPU ordered: current output is available to subsequent commands on this
    // immediate DX11 context. No previous-frame output or frame delay.
    bool Dispatch(int eye, ID3D11DeviceContext*, const DispatchParams&);
    bool DispatchWarp(int eye, ID3D11DeviceContext*, const DispatchParams&);
    ID3D11Texture2D* GetOutputDX11(int eye) const;
    ID3D11Texture2D* GetWarpOutputDX11(int eye) const;
    void InvalidateHistory(int eye);
    bool LastDispatchReset(int eye) const { return eye>=0 && eye<4 && m_lastReset[eye]; }
    uint32_t LastFeatureFlags(int eye) const { return eye>=0 && eye<4 ? m_contextFlags[eye] : 0; }
    static void GetJitterOffset(float*, float*, int frameIndex, int phaseCount);
    static int GetJitterPhaseCount(uint32_t renderWidth, uint32_t displayWidth);
private:
    fsr_motion_audit::Probe m_motionAudit;
    uint64_t m_auditFrames[2]{};
    unsigned m_auditQueued[2]{};
    bool m_auditFailureReported=false;
    bool LoadFfxDll();
    bool CreateDX12Device(IDXGIAdapter*);
    bool CreateSharedFence();
    bool WaitForFence(uint64_t);
    bool Drain();
    bool EnsureSharedTextures(uint32_t, uint32_t, uint32_t, uint32_t, DXGI_FORMAT);
    bool EnsureContext(int index, const DispatchParams&);
    bool DispatchInternal(int eye, ID3D11DeviceContext*, const DispatchParams&, bool warp);
    void DestroySharedTextures();
    bool DestroyFsrContexts();
    bool CreateSharedTexture(uint32_t, uint32_t, DXGI_FORMAT, bool,
        ID3D12Resource**, ID3D11Texture2D**, HANDLE*);
    void DestroySharedTexture(ID3D12Resource**, ID3D11Texture2D**, HANDLE*);
    bool m_ready = false, m_texturesReady = false, m_syncFailed = false;
    using PfnCreateContext = ffxReturnCode_t (*)(ffxContext*, ffxCreateContextDescHeader*, const ffxAllocationCallbacks*);
    using PfnDestroyContext = ffxReturnCode_t (*)(ffxContext*, const ffxAllocationCallbacks*);
    using PfnConfigure = ffxReturnCode_t (*)(ffxContext*, const ffxConfigureDescHeader*);
    using PfnQuery = ffxReturnCode_t (*)(ffxContext*, ffxQueryDescHeader*);
    using PfnDispatch = ffxReturnCode_t (*)(ffxContext*, const ffxDispatchDescHeader*);
    PfnCreateContext m_ffxCreateContext = nullptr;
    PfnDestroyContext m_ffxDestroyContext = nullptr;
    PfnConfigure m_ffxConfigure = nullptr;
    PfnQuery m_ffxQuery = nullptr;
    PfnDispatch m_ffxDispatch = nullptr;
    HMODULE m_ffxModule = nullptr;
    ID3D11Device* m_d3d11Device = nullptr; // borrowed
    ID3D11Device5* m_d3d11Device5 = nullptr;
    ID3D12Device* m_d3d12Device = nullptr;
    ID3D12CommandQueue* m_cmdQueue = nullptr;
    ID3D12CommandAllocator* m_cmdAlloc[2] = {};
    ID3D12GraphicsCommandList* m_cmdList[2] = {};
    ID3D12Fence* m_d3d12Fence = nullptr;
    ID3D11Fence* m_d3d11Fence = nullptr;
    HANDLE m_fenceSharedHandle = nullptr, m_fenceEvent = nullptr;
    uint64_t m_fenceValue = 0, m_eyeFence[2] = {};
    struct SharedEyeTextures {
        ID3D12Resource *colorDX12=nullptr, *mvDX12=nullptr, *depthDX12=nullptr, *reactiveDX12=nullptr;
        ID3D12Resource *outputDX12=nullptr, *warpOutputDX12=nullptr;
        ID3D11Texture2D *colorDX11=nullptr, *mvDX11=nullptr, *depthDX11=nullptr, *reactiveDX11=nullptr;
        ID3D11Texture2D *outputDX11=nullptr, *warpOutputDX11=nullptr;
        ID3D11Texture2D* depthCopy = nullptr; // full-size D32 -> R32 before cropping
        HANDLE colorHandle=nullptr, mvHandle=nullptr, depthHandle=nullptr, reactiveHandle=nullptr;
        HANDLE outputHandle=nullptr, warpOutputHandle=nullptr;
    } m_eye[2];
    // Real left/right, then synthetic left/right. Never share temporal history.
    ffxContext m_context[4] = {};
    uint32_t m_contextFlags[4] = {};
    bool m_configApplied[4] = {};
    bool m_lastReset[4] = {};
    std::array<float,5> m_config[4] = {};
    dlss_contract::History m_history[4];
    uint32_t m_renderWidth=0, m_renderHeight=0, m_outputWidth=0, m_outputHeight=0;
    DXGI_FORMAT m_colorFormat = DXGI_FORMAT_UNKNOWN;
};
#endif
