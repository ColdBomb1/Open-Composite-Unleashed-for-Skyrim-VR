#ifdef OCU_FSR_SELF_TEST
#include "../../tests/FsrTestSupport.h"
#else
#include "stdafx.h"
#endif

#if defined(SUPPORT_DX) && defined(SUPPORT_DX11) && defined(OC_HAS_FSR3)

#include "Fsr3Upscaler.h"
#ifndef OCU_FSR_SELF_TEST
#include "../Misc/Config.h"
#endif
#include "TemporalInput.h"
#include <wrl/client.h>

// FidelityFX SDK headers (high-level API)
#include <ffx_api.h>
#include <ffx_api_types.h>
#include <ffx_upscale.h>
#include <dx12/ffx_api_dx12.h>

#include <cmath>
#include <algorithm>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

// ============================================================================
// Static jitter utilities (Halton[2,3] sequence — matches FSR 2/3 convention)
// ============================================================================

static float HaltonSequence(int index, int base)
{
	float f = 1.0f, r = 0.0f;
	while (index > 0) {
		f /= static_cast<float>(base);
		r += f * static_cast<float>(index % base);
		index /= base;
	}
	return r;
}

void Fsr3Upscaler::GetJitterOffset(float* outX, float* outY, int frameIndex, int phaseCount)
{
	phaseCount = std::max(1, phaseCount);
	int idx = ((frameIndex % phaseCount + phaseCount) % phaseCount) + 1; // 1-based for Halton
	*outX = HaltonSequence(idx, 2) - 0.5f;
	*outY = HaltonSequence(idx, 3) - 0.5f;
}

int Fsr3Upscaler::GetJitterPhaseCount(uint32_t renderWidth, uint32_t displayWidth)
{
	if (!renderWidth || !displayWidth) return 1;
	float ratio = static_cast<float>(displayWidth) / static_cast<float>(renderWidth);
	return std::max(1, static_cast<int>(8.0f * ratio * ratio + 0.5f));
}

// ============================================================================
// Lifecycle
// ============================================================================

Fsr3Upscaler::~Fsr3Upscaler()
{
	Shutdown();
}

bool Fsr3Upscaler::Initialize(ID3D11Device* d3d11Device)
{
	if (m_ready) return true;
	if (!d3d11Device) return false;
	if (m_d3d12Device) { Shutdown(); if (m_d3d12Device) return false; }
	m_syncFailed = false;

	m_d3d11Device = d3d11Device;

	// Need ID3D11Device5 for shared fences (Windows 10 1703+)
	HRESULT hr = d3d11Device->QueryInterface(IID_PPV_ARGS(&m_d3d11Device5));
	if (FAILED(hr)) {
		OOVR_LOG("FSR3: ID3D11Device5 not available (need Windows 10 1703+)");
		return false;
	}

	// Load FidelityFX loader DLL
	if (!LoadFfxDll()) {
		Shutdown();
		return false;
	}

	// Get DXGI adapter from DX11 device (to create DX12 device on same GPU)
	IDXGIDevice* dxgiDevice = nullptr;
	hr = d3d11Device->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3: QueryInterface(IDXGIDevice) failed (hr=0x%08X)", hr);
		Shutdown();
		return false;
	}

	IDXGIAdapter* adapter = nullptr;
	hr = dxgiDevice->GetAdapter(&adapter);
	dxgiDevice->Release();
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3: GetAdapter failed (hr=0x%08X)", hr);
		Shutdown();
		return false;
	}

	// Create DX12 device on same adapter
	bool ok = CreateDX12Device(adapter);
	adapter->Release();
	if (!ok) {
		Shutdown();
		return false;
	}

	// Create shared cross-API fence
	if (!CreateSharedFence()) {
		Shutdown();
		return false;
	}

	m_ready = true;
	OOVR_LOG("FSR3: Initialized — DX12 device + shared fence ready");
	return true;
}

void Fsr3Upscaler::Shutdown()
{
	m_ready = false;

	if (!DestroyFsrContexts()) {
		OOVR_LOG("FSR3: retaining in-flight resources after failed GPU drain");
		return;
	}
	DestroySharedTextures();

#ifdef OCU_FSR_SELF_TEST
    fsrTestRecorder.CheckMessages(m_d3d12Device);
#endif
	// Fence cleanup
	if (m_d3d11Fence) { m_d3d11Fence->Release(); m_d3d11Fence = nullptr; }
	if (m_d3d12Fence) { m_d3d12Fence->Release(); m_d3d12Fence = nullptr; }
	if (m_fenceSharedHandle) { CloseHandle(m_fenceSharedHandle); m_fenceSharedHandle = nullptr; }
	if (m_fenceEvent) { CloseHandle(m_fenceEvent); m_fenceEvent = nullptr; }
	m_fenceValue = 0;

	// DX12 command infrastructure
	for (int i = 0; i < 2; i++) {
		if (m_cmdList[i]) { m_cmdList[i]->Release(); m_cmdList[i] = nullptr; }
		if (m_cmdAlloc[i]) { m_cmdAlloc[i]->Release(); m_cmdAlloc[i] = nullptr; }
	}
	if (m_cmdQueue) { m_cmdQueue->Release(); m_cmdQueue = nullptr; }
	if (m_d3d12Device) { m_d3d12Device->Release(); m_d3d12Device = nullptr; }

	// DX11 QI refs
	if (m_d3d11Device5) { m_d3d11Device5->Release(); m_d3d11Device5 = nullptr; }
	m_d3d11Device = nullptr; // Not owned

	// FFX DLL
	if (m_ffxModule) { FreeLibrary(m_ffxModule); m_ffxModule = nullptr; }
	m_ffxCreateContext = nullptr;
	m_ffxDestroyContext = nullptr;
	m_ffxConfigure = nullptr;
	m_ffxQuery = nullptr;
	m_ffxDispatch = nullptr;
}

// ============================================================================
// Internal setup
// ============================================================================

bool Fsr3Upscaler::LoadFfxDll()
{
	// Load the upscaler DLL DIRECTLY — bypasses the loader's provider routing
	// which has a vtable mismatch crash (loader v2.1.0 vs upscaler v4.0.3).
	// The upscaler exports the same 5 high-level API functions as the loader,
	// so it works standalone without the loader intermediary.
	m_ffxModule = LoadLibraryW(L"amd_fidelityfx_upscaler_dx12.dll");
	if (!m_ffxModule) {
		OOVR_LOGF("FSR3: amd_fidelityfx_upscaler_dx12.dll not found (error %lu)", GetLastError());
		return false;
	}

	m_ffxCreateContext  = (PfnCreateContext)GetProcAddress(m_ffxModule, "ffxCreateContext");
	m_ffxDestroyContext = (PfnDestroyContext)GetProcAddress(m_ffxModule, "ffxDestroyContext");
	m_ffxConfigure      = (PfnConfigure)GetProcAddress(m_ffxModule, "ffxConfigure");
	m_ffxQuery          = (PfnQuery)GetProcAddress(m_ffxModule, "ffxQuery");
	m_ffxDispatch       = (PfnDispatch)GetProcAddress(m_ffxModule, "ffxDispatch");

	if (!m_ffxCreateContext || !m_ffxDestroyContext || !m_ffxDispatch) {
		OOVR_LOG("FSR3: Failed to resolve FFX function pointers from loader DLL");
		FreeLibrary(m_ffxModule);
		m_ffxModule = nullptr;
		return false;
	}

	wchar_t path[MAX_PATH]{};
	GetModuleFileNameW(m_ffxModule, path, MAX_PATH);
	OOVR_LOGF("FSR3: loaded provider %ls", path);
	return true;
}

bool Fsr3Upscaler::CreateDX12Device(IDXGIAdapter* adapter)
{
	HRESULT hr = D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_d3d12Device));
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3: D3D12CreateDevice failed (hr=0x%08X)", hr);
		return false;
	}

	// DIRECT command queue — FFX upscaler provider requires DIRECT type for its
	// internal dispatch table. COMPUTE type causes crash (unimplemented vtable slot).
	D3D12_COMMAND_QUEUE_DESC queueDesc = {};
	queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
	hr = m_d3d12Device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_cmdQueue));
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3: CreateCommandQueue(DIRECT) failed (hr=0x%08X)", hr);
		return false;
	}

	// Per-eye command allocators and command lists
	for (int i = 0; i < 2; i++) {
		hr = m_d3d12Device->CreateCommandAllocator(
		    D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_cmdAlloc[i]));
		if (FAILED(hr)) {
			OOVR_LOGF("FSR3: CreateCommandAllocator[%d] failed (hr=0x%08X)", i, hr);
			return false;
		}

		hr = m_d3d12Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
		    m_cmdAlloc[i], nullptr, IID_PPV_ARGS(&m_cmdList[i]));
		if (FAILED(hr)) {
			OOVR_LOGF("FSR3: CreateCommandList[%d] failed (hr=0x%08X)", i, hr);
			return false;
		}

		// Command lists start in recording state; close until first use
		if (FAILED(m_cmdList[i]->Close())) return false;
	}

	OOVR_LOG("FSR3: DX12 device + DIRECT queue created on same adapter");
	return true;
}

bool Fsr3Upscaler::CreateSharedFence()
{
	// Create fence on DX12 side
	HRESULT hr = m_d3d12Device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&m_d3d12Fence));
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3: CreateFence(SHARED) failed (hr=0x%08X)", hr);
		return false;
	}

	// Get shared HANDLE
	hr = m_d3d12Device->CreateSharedHandle(m_d3d12Fence, nullptr, GENERIC_ALL, nullptr, &m_fenceSharedHandle);
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3: CreateSharedHandle(fence) failed (hr=0x%08X)", hr);
		return false;
	}

	// Open on DX11 side
	hr = m_d3d11Device5->OpenSharedFence(m_fenceSharedHandle, IID_PPV_ARGS(&m_d3d11Fence));
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3: OpenSharedFence failed (hr=0x%08X)", hr);
		return false;
	}

	// CPU-side wait event (used for GPU drain in DestroyFsrContexts)
	m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!m_fenceEvent) return false;

	OOVR_LOG("FSR3: Cross-API shared fence created");
	return true;
}

// ============================================================================
// Shared texture management
// ============================================================================

bool Fsr3Upscaler::CreateSharedTexture(uint32_t width, uint32_t height, DXGI_FORMAT format,
    bool allowUAV, ID3D12Resource** outDX12, ID3D11Texture2D** outDX11, HANDLE* outHandle)
{
	// Strategy: Create on DX11 side (game's device, guaranteed working), share NT handle to DX12.
	// The reverse direction (DX12 create → DX11 OpenSharedResource1) fails E_INVALIDARG on some
	// driver/device combinations — the game's DX11 device may lack shared resource support.
	D3D11_TEXTURE2D_DESC texDesc = {};
	texDesc.Width = width;
	texDesc.Height = height;
	texDesc.MipLevels = 1;
	texDesc.ArraySize = 1;
	texDesc.Format = format;
	texDesc.SampleDesc.Count = 1;
	texDesc.Usage = D3D11_USAGE_DEFAULT;
	texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
	if (allowUAV)
		texDesc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
	texDesc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;

	HRESULT hr = m_d3d11Device->CreateTexture2D(&texDesc, nullptr, outDX11);
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3: DX11 CreateTexture2D(%ux%u fmt=%u flags=0x%X) failed (hr=0x%08X)",
		    width, height, format, texDesc.MiscFlags, hr);
		return false;
	}

	// Get NT shared handle from DX11 resource
	IDXGIResource1* dxgiRes = nullptr;
	hr = (*outDX11)->QueryInterface(IID_PPV_ARGS(&dxgiRes));
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3: QI for IDXGIResource1 failed (hr=0x%08X)", hr);
		(*outDX11)->Release(); *outDX11 = nullptr;
		return false;
	}

	hr = dxgiRes->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
	    nullptr, outHandle);
	dxgiRes->Release();
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3: CreateSharedHandle(%ux%u) failed (hr=0x%08X)", width, height, hr);
		(*outDX11)->Release(); *outDX11 = nullptr;
		return false;
	}

	// Open from DX12 side
	hr = m_d3d12Device->OpenSharedHandle(*outHandle, IID_PPV_ARGS(outDX12));
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3: DX12 OpenSharedHandle(%ux%u fmt=%u) failed (hr=0x%08X)",
		    width, height, format, hr);
		CloseHandle(*outHandle); *outHandle = nullptr;
		(*outDX11)->Release(); *outDX11 = nullptr;
		return false;
	}

	{ static int count = 0; if (count++ < 8) {
		D3D12_RESOURCE_DESC dx12Desc = (*outDX12)->GetDesc();
		OOVR_LOGF("FSR3: Shared texture OK (%ux%u fmt=%u uav=%d) DX12 flags=0x%X dim=%u",
		    width, height, format, allowUAV,
		    (unsigned)dx12Desc.Flags, (unsigned)dx12Desc.Dimension);
	}}
	return true;
}

void Fsr3Upscaler::DestroySharedTexture(ID3D12Resource** dx12, ID3D11Texture2D** dx11, HANDLE* handle)
{
	if (*dx11) { (*dx11)->Release(); *dx11 = nullptr; }
	if (handle && *handle) { CloseHandle(*handle); *handle = nullptr; }
	if (*dx12) { (*dx12)->Release(); *dx12 = nullptr; }
}

bool Fsr3Upscaler::WaitForFence(uint64_t value)
{
    if (!value) return true;
    const uint64_t complete = m_d3d12Fence->GetCompletedValue();
    if (complete == UINT64_MAX) return false; // device removed, not "all work finished"
    if (complete >= value) return true;
    HRESULT hr = m_d3d12Fence->SetEventOnCompletion(value, m_fenceEvent);
    if (FAILED(hr) || WaitForSingleObject(m_fenceEvent, 5000) != WAIT_OBJECT_0
        || m_d3d12Fence->GetCompletedValue() < value
        || m_d3d12Fence->GetCompletedValue() == UINT64_MAX) {
        OOVR_LOG("FSR3: GPU completion failed; stopping dispatch rather than reusing in-flight resources");
        m_ready = false; m_syncFailed = true;
        return false;
    }
    return true;
}
bool Fsr3Upscaler::Drain()
{
    if (!m_cmdQueue || !m_d3d12Fence) return true;
    // Initialization can fail before creating the event. No command or fence
    // signal has been submitted in that case, so there is nothing to drain.
    if (m_fenceValue==0 && !m_syncFailed) return true;
    if (FAILED(m_d3d12Device->GetDeviceRemovedReason())) return true; // no live GPU work
    // An immediate-context signal may still be batched by D3D11.
    ID3D11DeviceContext* ctx = nullptr;
    m_d3d11Device->GetImmediateContext(&ctx);
    ctx->Flush(); ctx->Release();
    const uint64_t value = ++m_fenceValue;
    if (FAILED(m_cmdQueue->Signal(m_d3d12Fence,value))) return false;
    return WaitForFence(value);
}
bool Fsr3Upscaler::EnsureSharedTextures(uint32_t w, uint32_t h,
    uint32_t outW, uint32_t outH, DXGI_FORMAT format)
{
    if (m_texturesReady && m_renderWidth==w && m_renderHeight==h
        && m_outputWidth==outW && m_outputHeight==outH && m_colorFormat==format) return true;
    if (!DestroyFsrContexts()) return false;
    DestroySharedTextures();
    for (auto& e : m_eye) {
        if (!CreateSharedTexture(w,h,format,false,&e.colorDX12,&e.colorDX11,&e.colorHandle)
            || !CreateSharedTexture(w,h,DXGI_FORMAT_R16G16_FLOAT,false,&e.mvDX12,&e.mvDX11,&e.mvHandle)
            || !CreateSharedTexture(w,h,DXGI_FORMAT_R32_FLOAT,false,&e.depthDX12,&e.depthDX11,&e.depthHandle)
            || !CreateSharedTexture(w,h,DXGI_FORMAT_R8_UNORM,false,&e.reactiveDX12,&e.reactiveDX11,&e.reactiveHandle)
            || !CreateSharedTexture(outW,outH,format,true,&e.outputDX12,&e.outputDX11,&e.outputHandle)) {
            DestroySharedTextures(); // partial allocations are never reusable
            return false;
        }
    }
    m_renderWidth=w; m_renderHeight=h; m_outputWidth=outW; m_outputHeight=outH;
    m_colorFormat=format; m_texturesReady=true;
    return true;
}
void Fsr3Upscaler::DestroySharedTextures()
{
    for (auto& e : m_eye) {
        DestroySharedTexture(&e.colorDX12,&e.colorDX11,&e.colorHandle);
        DestroySharedTexture(&e.mvDX12,&e.mvDX11,&e.mvHandle);
        DestroySharedTexture(&e.depthDX12,&e.depthDX11,&e.depthHandle);
        DestroySharedTexture(&e.reactiveDX12,&e.reactiveDX11,&e.reactiveHandle);
        DestroySharedTexture(&e.outputDX12,&e.outputDX11,&e.outputHandle);
        DestroySharedTexture(&e.warpOutputDX12,&e.warpOutputDX11,&e.warpOutputHandle);
        if (e.depthCopy) { e.depthCopy->Release(); e.depthCopy=nullptr; }
    }
    for (auto& history : m_history) history.Invalidate();
    m_eyeFence[0]=m_eyeFence[1]=0;
    m_renderWidth=m_renderHeight=m_outputWidth=m_outputHeight=0;
    m_colorFormat=DXGI_FORMAT_UNKNOWN; m_texturesReady=false;
}
bool Fsr3Upscaler::EnsureContext(int index, const DispatchParams& p)
{
    const uint32_t flags = FFX_UPSCALE_ENABLE_AUTO_EXPOSURE
        | (p.depthInverted ? FFX_UPSCALE_ENABLE_DEPTH_INVERTED : 0)
        | (p.colorSRGB ? FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE : 0)
        | (p.highDynamicRange ? FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE : 0)
        | (p.jitterCancellation ? FFX_UPSCALE_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION : 0)
        | (p.debugMode==1 ? FFX_UPSCALE_ENABLE_DEBUG_VISUALIZATION : 0);
    if (m_context[index] && m_contextFlags[index] != flags) {
        if (!Drain()) return false;
        if (m_ffxDestroyContext(&m_context[index],nullptr)!=0) return false;
        m_context[index]=nullptr; m_history[index].Invalidate(); m_configApplied[index]=false;
    }
    if (!m_context[index]) {
        ffxCreateContextDescUpscale desc{};
        desc.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        desc.flags=flags;
        desc.maxRenderSize={p.renderWidth,p.renderHeight};
        desc.maxUpscaleSize={p.outputWidth,p.outputHeight};
        ffxCreateContextDescUpscaleVersion version{};
        version.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
        version.version=FFX_UPSCALER_VERSION;
        ffxCreateBackendDX12Desc backend{};
        backend.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
        backend.device=m_d3d12Device;
        desc.header.pNext=&version.header; version.header.pNext=&backend.header;
        const auto rc=m_ffxCreateContext(&m_context[index],&desc.header,nullptr);
        if (rc!=0 || !m_context[index]) {
            OOVR_LOGF("FSR3: create context %d failed (%u)",index,rc);
            if (m_context[index] && m_ffxDestroyContext(&m_context[index],nullptr)!=0) {
                m_ready=false;
                return false;
            }
            m_context[index]=nullptr;
            return false;
        }
        m_contextFlags[index]=flags; m_history[index].Invalidate(); m_configApplied[index]=false;
        OOVR_LOGF("FSR3: context %d %ux%u -> %ux%u flags=0x%X API=%u.%u.%u",
            index,p.renderWidth,p.renderHeight,p.outputWidth,p.outputHeight,flags,
            FFX_UPSCALER_VERSION_MAJOR,FFX_UPSCALER_VERSION_MINOR,FFX_UPSCALER_VERSION_PATCH);
    }
    const std::array<float,5> config {
        oovr_global_configuration.Fsr3ShadingChangeScale(),
        oovr_global_configuration.Fsr3ReactivenessScale(),
        oovr_global_configuration.Fsr3AccumulationPerFrame(),
        oovr_global_configuration.Fsr3MinDisocclusionAccumulation(),
        oovr_global_configuration.Fsr3VelocityFactor()
    };
    if (m_ffxConfigure && (!m_configApplied[index] || config!=m_config[index])) {
        // Configuration can touch provider state; the prior dispatch must be done.
        if (!WaitForFence(m_eyeFence[index%2])) return false;
        constexpr uint64_t keys[] {
            FFX_API_CONFIGURE_UPSCALE_KEY_FSHADINGCHANGESCALE,
            FFX_API_CONFIGURE_UPSCALE_KEY_FREACTIVENESSSCALE,
            FFX_API_CONFIGURE_UPSCALE_KEY_FACCUMULATIONADDEDPERFRAME,
            FFX_API_CONFIGURE_UPSCALE_KEY_FMINDISOCCLUSIONACCUMULATION,
            FFX_API_CONFIGURE_UPSCALE_KEY_FVELOCITYFACTOR
        };
        for (unsigned i=0;i<config.size();++i) {
            if (!std::isfinite(config[i])) return false;
            float value=config[i];
            ffxConfigureDescUpscaleKeyValue desc{};
            desc.header.type=FFX_API_CONFIGURE_DESC_TYPE_UPSCALE_KEYVALUE;
            desc.key=keys[i]; desc.ptr=&value;
            const auto rc=m_ffxConfigure(&m_context[index],&desc.header);
            if (rc!=0) {
                OOVR_LOGF("FSR3: configuration %u failed (%u)",i,rc);
                return false; // retry, never claim the configuration was applied
            }
        }
        m_config[index]=config; m_configApplied[index]=true;
    }
    return true;
}
bool Fsr3Upscaler::DestroyFsrContexts()
{
    if (!Drain()) return false;
    bool ok=true;
    for (unsigned i=0;i<4;++i) {
        // Inspect handles themselves, including partially created contexts.
        if (m_context[i] && m_ffxDestroyContext) {
            if (m_ffxDestroyContext(&m_context[i],nullptr)!=0) { ok=false; continue; }
            m_context[i]=nullptr;
        }
        m_history[i].Invalidate(); m_configApplied[i]=false; m_contextFlags[i]=0;
    }
    return ok;
}
bool Fsr3Upscaler::Dispatch(int eye,ID3D11DeviceContext* ctx,const DispatchParams& p)
{ return DispatchInternal(eye,ctx,p,false); }
bool Fsr3Upscaler::DispatchWarp(int eye,ID3D11DeviceContext* ctx,const DispatchParams& p)
{ return DispatchInternal(eye,ctx,p,true); }
void Fsr3Upscaler::InvalidateHistory(int eye)
{ if (eye>=0 && eye<4) m_history[eye].Invalidate(); }

bool Fsr3Upscaler::DispatchInternal(int eyeIndex, ID3D11DeviceContext* ctx,
    const DispatchParams& p, bool warp)
{
    if (eyeIndex<0 || eyeIndex>1) return false;
    const int index=eyeIndex+(warp?2:0);
    dlss_contract::EvaluationAttempt attempt{m_history[index]};
    if (!m_ready || m_syncFailed || !ctx || ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE) return false;
    using namespace temporal_input;
    if (!Dimensions(p.renderWidth,p.renderHeight,p.outputWidth,p.outputHeight)
        || !Valid(p.color,p.colorSourceRegion,p.renderWidth,p.renderHeight,Kind::Color)
        || !Valid(p.motionVectors,p.mvSourceRegion,p.renderWidth,p.renderHeight,Kind::Motion)
        || !Valid(p.depth,p.depthSourceRegion,p.renderWidth,p.renderHeight,Kind::Depth)
        || (p.reactiveMask && !Valid(p.reactiveMask,p.reactiveSourceRegion,p.renderWidth,p.renderHeight,Kind::Mask))
        || !std::isfinite(p.jitterX) || !std::isfinite(p.jitterY)
        || !std::isfinite(p.mvScale) || p.mvScale==0
        || !std::isfinite(p.deltaTimeMs) || p.deltaTimeMs<=0
        || !std::isfinite(p.cameraNear) || !std::isfinite(p.cameraFar)
        || p.cameraNear<=0 || p.cameraFar<=p.cameraNear
        || !std::isfinite(p.cameraFovY) || p.cameraFovY<=0 || p.cameraFovY>=3.14159265f
        || !std::isfinite(p.viewToMeters) || p.viewToMeters<=0
        || !std::isfinite(p.preExposure) || p.preExposure<=0
        || !std::isfinite(p.sharpness) || p.sharpness<0 || p.sharpness>1
        || p.debugMode==2) return false;
    D3D11_TEXTURE2D_DESC colorDesc{}; p.color->GetDesc(&colorDesc);
    if (!EnsureSharedTextures(p.renderWidth,p.renderHeight,p.outputWidth,p.outputHeight,StorageFormat(colorDesc.Format))
        || !WaitForFence(m_eyeFence[eyeIndex]) || !EnsureContext(index,p)) return false;
    auto& eye=m_eye[eyeIndex];
    if (warp && !eye.warpOutputDX12 && !CreateSharedTexture(p.outputWidth,p.outputHeight,
        m_colorFormat,true,&eye.warpOutputDX12,&eye.warpOutputDX11,&eye.warpOutputHandle)) return false;

    Microsoft::WRL::ComPtr<ID3D11DeviceContext4> ctx4;
    if (FAILED(ctx->QueryInterface(IID_PPV_ARGS(&ctx4)))) return false;
    // A typed/depth-bound D32 source can only be copied as a whole subresource.
    // First reinterpret its bits in full-size R32 storage, then crop that copy.
    D3D11_TEXTURE2D_DESC depthDesc{}; p.depth->GetDesc(&depthDesc);
    ID3D11Texture2D* depth=p.depth;
    if (depthDesc.Format==DXGI_FORMAT_D32_FLOAT || (depthDesc.BindFlags&D3D11_BIND_DEPTH_STENCIL)) {
        D3D11_TEXTURE2D_DESC old{};
        if (eye.depthCopy) eye.depthCopy->GetDesc(&old);
        if (old.Width!=depthDesc.Width || old.Height!=depthDesc.Height) {
            if (eye.depthCopy) { eye.depthCopy->Release(); eye.depthCopy=nullptr; }
            depthDesc.Format=DXGI_FORMAT_R32_FLOAT; depthDesc.Usage=D3D11_USAGE_DEFAULT;
            depthDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE; depthDesc.MiscFlags=0; depthDesc.CPUAccessFlags=0;
            if (FAILED(m_d3d11Device->CreateTexture2D(&depthDesc,nullptr,&eye.depthCopy))) return false;
        }
        ctx->CopySubresourceRegion(eye.depthCopy,0,0,0,0,p.depth,0,nullptr);
        depth=eye.depthCopy;
    }
    const D3D11_BOX full{0,0,0,p.renderWidth,p.renderHeight,1};
    const auto copy=[&](ID3D11Texture2D* dst,ID3D11Texture2D* src,const D3D11_BOX* box) {
        ctx->CopySubresourceRegion(dst,0,0,0,0,src,0,box?box:&full);
    };
    copy(eye.colorDX11,p.color,p.colorSourceRegion);
    copy(eye.mvDX11,p.motionVectors,p.mvSourceRegion);
    copy(eye.depthDX11,depth,p.depthSourceRegion);
    if (p.reactiveMask) copy(eye.reactiveDX11,p.reactiveMask,p.reactiveSourceRegion);

    if(p.motionAudit&&!warp) {
        m_motionAudit.Poll(ctx,[](const fsr_motion_audit::Result& r){
            OOVR_LOGF("FSR3 MV pixels: eye=%u frame=%llu n=%u normalized=%u native=%u zero(raw/prepared/sdk)=%u/%u/%u nonfinite=%u/%u/%u meanPx=%.4f/%.4f/%.4f sdkXY=(%.4f,%.4f) copyMismatch=%u normalizeMaxPx=%.5f depthN=%u cameraMeanPx=%.4f cameraErrorMedianPx=%.4f cameraErrorP90Px=%.4f hash=%llX/%llX/%llX",
                r.meta.eye,(unsigned long long)r.meta.frame,r.pixels,unsigned(r.meta.normalized),unsigned(r.meta.nativeUsed),
                r.zero[0],r.zero[1],r.zero[2],r.nonfinite[0],r.nonfinite[1],r.nonfinite[2],
                r.meanLength[0],r.meanLength[1],r.meanLength[2],r.sdkMeanX,r.sdkMeanY,r.copyMismatch,
                r.normalizationErrorMax,r.depthValid,r.cameraMeanLength,r.cameraErrorMedian,r.cameraErrorP90,
                (unsigned long long)r.hash[0],(unsigned long long)r.hash[1],(unsigned long long)r.hash[2]);
        });
        if(m_history[index].NeedsReset(p.reset))m_auditFrames[eyeIndex]=0;
        else ++m_auditFrames[eyeIndex];
        // Start after 120 uninterrupted successful-history frames, then sample
        // every 30 frames. At most 64 samples/eye; never wait when buffers are full.
        if(m_auditFrames[eyeIndex]>=120&&m_auditFrames[eyeIndex]<=2010&&
            m_auditFrames[eyeIndex]%30==0&&m_auditQueued[eyeIndex]<64) {
            fsr_motion_audit::Inputs inputs{p.auditRawMotion,p.motionVectors,eye.mvDX11,eye.depthDX11,
                p.auditRawRegion.left,p.auditRawRegion.top,
                p.mvSourceRegion?p.mvSourceRegion->left:0,p.mvSourceRegion?p.mvSourceRegion->top:0};
            auto meta=p.auditMetadata;meta.eye=eyeIndex;meta.width=p.renderWidth;meta.height=p.renderHeight;
            meta.frame=m_auditFrames[eyeIndex];
            if(m_motionAudit.Enqueue(ctx,inputs,meta))++m_auditQueued[eyeIndex];
        }
        if(m_motionAudit.Failed()&&!m_auditFailureReported){
            OOVR_LOG("FSR3 MV pixel probe disabled after allocation/readback failure; no blocking fallback");
            m_auditFailureReported=true;
        }
    }

    const uint64_t inputsReady=++m_fenceValue;
    if (FAILED(ctx4->Signal(m_d3d11Fence,inputsReady))) return false;
    ctx->Flush(); // submit the signal before any CPU wait on dependent DX12 work
    if (FAILED(m_cmdQueue->Wait(m_d3d12Fence,inputsReady))
        || FAILED(m_cmdAlloc[eyeIndex]->Reset())
        || FAILED(m_cmdList[eyeIndex]->Reset(m_cmdAlloc[eyeIndex],nullptr))) return false;
    auto* list=m_cmdList[eyeIndex];
    ffxDispatchDescUpscale desc{};
    desc.header.type=FFX_API_DISPATCH_DESC_TYPE_UPSCALE; desc.commandList=list;
    desc.color=ffxApiGetResourceDX12(eye.colorDX12,FFX_API_RESOURCE_STATE_COMPUTE_READ);
    desc.depth=ffxApiGetResourceDX12(eye.depthDX12,FFX_API_RESOURCE_STATE_COMPUTE_READ);
    desc.depth.description.usage=FFX_API_RESOURCE_USAGE_DEPTHTARGET;
    desc.motionVectors=ffxApiGetResourceDX12(eye.mvDX12,FFX_API_RESOURCE_STATE_COMPUTE_READ);
    if (p.reactiveMask) desc.reactive=ffxApiGetResourceDX12(eye.reactiveDX12,FFX_API_RESOURCE_STATE_COMPUTE_READ);
    // No transparency/composition signal is available. It is not a second
    // name for the reactive mask; leave the optional input unbound.
    desc.output=ffxApiGetResourceDX12(warp?eye.warpOutputDX12:eye.outputDX12,
        FFX_API_RESOURCE_STATE_UNORDERED_ACCESS,FFX_API_RESOURCE_USAGE_UAV);
    desc.jitterOffset={p.jitterX,p.jitterY};
    desc.motionVectorScale={p.renderWidth*p.mvScale,p.renderHeight*p.mvScale};
    desc.renderSize={p.renderWidth,p.renderHeight}; desc.upscaleSize={p.outputWidth,p.outputHeight};
    desc.frameTimeDelta=p.deltaTimeMs;
    desc.cameraNear=p.cameraNear; desc.cameraFar=p.cameraFar; desc.cameraFovAngleVertical=p.cameraFovY;
    desc.reset=m_history[index].NeedsReset(p.reset); desc.preExposure=p.preExposure;
    desc.enableSharpening=p.sharpness>0; desc.sharpness=p.sharpness;
    desc.viewSpaceToMetersFactor=p.viewToMeters;
    desc.flags=(p.debugMode==1?FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW:0)
        | (p.colorSRGB?FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB:0);
    m_lastReset[index]=desc.reset;
    const auto rc=m_ffxDispatch(&m_context[index],&desc.header);
    const HRESULT closed=list->Close();
    if (rc!=0 || FAILED(closed)) {
        // The provider may have advanced CPU-side resource state for commands
        // that were never submitted. A history reset alone cannot undo that.
        if (m_ffxDestroyContext(&m_context[index],nullptr)==0) m_context[index]=nullptr;
        else m_ready=false;
        m_configApplied[index]=false;
        OOVR_LOGF("FSR3: dispatch/close failed (rc=%u hr=0x%08X)",rc,closed);
        return false;
    }
    ID3D12CommandList* lists[]{list}; m_cmdQueue->ExecuteCommandLists(1,lists);
    const uint64_t done=++m_fenceValue;
    if (FAILED(m_cmdQueue->Signal(m_d3d12Fence,done)) || FAILED(ctx4->Wait(m_d3d11Fence,done))) {
        m_ready=false; m_syncFailed=true; // submitted work must not be overwritten
        return false;
    }
    m_eyeFence[eyeIndex]=done;
#ifdef OCU_FSR_SELF_TEST
    fsrTestRecorder.Record(index,desc.reset,m_contextFlags[index],desc.flags,eye.depthDX11,
        desc.transparencyAndComposition.resource!=nullptr);
#endif
    attempt.Accept();
    return true;
}
ID3D11Texture2D* Fsr3Upscaler::GetOutputDX11(int eye) const
{ return eye>=0 && eye<2 && m_history[eye].valid ? m_eye[eye].outputDX11 : nullptr; }
ID3D11Texture2D* Fsr3Upscaler::GetWarpOutputDX11(int eye) const
{ return eye>=0 && eye<2 && m_history[eye+2].valid ? m_eye[eye].warpOutputDX11 : nullptr; }
#endif
