#ifdef OCU_DLSS_SELF_TEST
#include "../../tests/DlssTestSupport.h"
#else
#include "stdafx.h"
#endif

#if defined(SUPPORT_DX) && defined(SUPPORT_DX11) && defined(OC_HAS_DLSS)

#include "DlssUpscaler.h"
#include "TemporalInput.h"
#ifndef OCU_DLSS_SELF_TEST
#include "../Misc/Config.h"
#include "../logging.h"
#include "../../DrvOpenXR/ASWProvider.h"
#endif

#include <cmath>
#include <algorithm>
#include <string>

static_assert(dlss_contract::kHDR == NVSDK_NGX_DLSS_Feature_Flags_IsHDR);
static_assert(dlss_contract::kMVLowRes == NVSDK_NGX_DLSS_Feature_Flags_MVLowRes);
static_assert(dlss_contract::kMVJittered == NVSDK_NGX_DLSS_Feature_Flags_MVJittered);
static_assert(dlss_contract::kDepthInverted == NVSDK_NGX_DLSS_Feature_Flags_DepthInverted);
static_assert(dlss_contract::kAutoExposure == NVSDK_NGX_DLSS_Feature_Flags_AutoExposure);

// ============================================================================
// Jitter utilities (Halton[2,3] — identical to Fsr3Upscaler implementation)
// ============================================================================

static float DlssHalton(int index, int base)
{
	float f = 1.0f, r = 0.0f;
	while (index > 0) {
		f /= static_cast<float>(base);
		r += f * static_cast<float>(index % base);
		index /= base;
	}
	return r;
}

void DlssUpscaler::GetJitterOffset(float* outX, float* outY, int frameIndex, int phaseCount)
{
	phaseCount = std::max(1, phaseCount);
	int idx = ((frameIndex % phaseCount + phaseCount) % phaseCount) + 1; // 1-based for Halton
	*outX = DlssHalton(idx, 2) - 0.5f;
	*outY = DlssHalton(idx, 3) - 0.5f;
}

int DlssUpscaler::GetJitterPhaseCount(uint32_t renderWidth, uint32_t displayWidth)
{
	if (!renderWidth || !displayWidth) return 1;
	float ratio = static_cast<float>(displayWidth) / static_cast<float>(renderWidth);
	return std::max(1, static_cast<int>(8.0f * ratio * ratio + 0.5f));
}

static int NormalizeDlssRenderPreset(int preset)
{
	switch (preset) {
	case NVSDK_NGX_DLSS_Hint_Render_Preset_Default:
	case NVSDK_NGX_DLSS_Hint_Render_Preset_J:
	case NVSDK_NGX_DLSS_Hint_Render_Preset_K:
	case NVSDK_NGX_DLSS_Hint_Render_Preset_L:
	case NVSDK_NGX_DLSS_Hint_Render_Preset_M:
		return preset;
	default:
		if (preset >= 10 && preset <= 64) {
			OOVR_LOGF("DLSS: Passing through custom render preset hint %d", preset);
			return preset;
		}
		OOVR_LOGF("DLSS: Unsupported render preset hint %d, using NGX default", preset);
		return NVSDK_NGX_DLSS_Hint_Render_Preset_Default;
	}
}

static const char* DlssRenderPresetName(int preset)
{
	switch (preset) {
	case NVSDK_NGX_DLSS_Hint_Render_Preset_Default: return "Default";
	case NVSDK_NGX_DLSS_Hint_Render_Preset_J:       return "J";
	case NVSDK_NGX_DLSS_Hint_Render_Preset_K:       return "K";
	case NVSDK_NGX_DLSS_Hint_Render_Preset_L:       return "L";
	case NVSDK_NGX_DLSS_Hint_Render_Preset_M:       return "M";
	default:                                        return "Custom";
	}
}

static void SetDlssRenderPresetHints(NVSDK_NGX_Parameter* params, int preset)
{
	if (!params)
		return;

	params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, preset);
	params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, preset);
	params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, preset);
	params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, preset);
	params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, preset);
	params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality, preset);
}

static void NVSDK_CONV DlssNgxLogCallback(const char* message, NVSDK_NGX_Logging_Level loggingLevel, NVSDK_NGX_Feature sourceComponent)
{
	if (!message || !message[0])
		return;

	OOVR_LOGF("NGX[%d/%d]: %s", static_cast<int>(sourceComponent), static_cast<int>(loggingLevel), message);
}

// ============================================================================
// Lifecycle
// ============================================================================

// Get the directory containing our DLL (openvr_api.dll / vrclient_x64.dll).
// NGX needs this to find nvngx_dlss.dll when deployed alongside our DLL
// rather than alongside the game executable.
static std::wstring GetOurDllDirectory()
{
	HMODULE hMod = nullptr;
	// Get handle to THIS DLL (not the exe) using the address of this function
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	    reinterpret_cast<LPCWSTR>(&GetOurDllDirectory), &hMod);
	if (!hMod) return L".";
	wchar_t path[MAX_PATH] = {};
	GetModuleFileNameW(hMod, path, MAX_PATH);
	// Strip filename, keep directory
	std::wstring dir(path);
	auto pos = dir.find_last_of(L"\\/");
	if (pos != std::wstring::npos) dir.resize(pos);
	return dir;
}

bool DlssUpscaler::Initialize(ID3D11Device* d3d11Device)
{
	if (!d3d11Device) return false;
	if (m_ready && m_device == d3d11Device) return true;
	Shutdown();
	m_device = d3d11Device;

	// Resolve directory containing our DLL — nvngx_dlss.dll should be deployed here.
	std::wstring dllDir = GetOurDllDirectory();

	// Tell NGX to also search our DLL directory for feature DLLs (nvngx_dlss.dll).
	// Without this, NGX only checks the game executable's directory and system paths.
	const wchar_t* featurePaths[] = { dllDir.c_str() };
	NVSDK_NGX_FeatureCommonInfo featureInfo = {};
	featureInfo.PathListInfo.Path = featurePaths;
	featureInfo.PathListInfo.Length = 1;
	if (oovr_global_configuration.DlssNgxVerboseLogging()) {
		featureInfo.LoggingInfo.LoggingCallback = DlssNgxLogCallback;
		featureInfo.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_VERBOSE;
		featureInfo.LoggingInfo.DisableOtherLoggingSinks = false;
		OOVR_LOG("DLSS: NGX verbose logging enabled");
	}

	OOVR_LOGF("DLSS: Initializing NGX — DLL dir: %ls", dllDir.c_str());

	// Use Init_with_ProjectID for custom engine integration. A valid GUID-format
	// project ID is required — the NGX core validates the format. AppId=0 with plain
	// Init only works for NVIDIA-registered titles.
	NVSDK_NGX_Result result = NVSDK_NGX_D3D11_Init_with_ProjectID(
	    "a0f57b54-1daf-4934-90ae-c4035c19df04",  // Open Composite Unleashed project GUID
	    NVSDK_NGX_ENGINE_TYPE_CUSTOM,
	    "1.0.0",
	    dllDir.c_str(),
	    d3d11Device,
	    &featureInfo);
	if (NVSDK_NGX_FAILED(result)) {
		OOVR_LOGF("DLSS: NGX Init failed (0x%08X) — no NVIDIA GPU or driver too old", (unsigned)result);
		m_device = nullptr;
		return false;
	}
	m_ngxInitialized = true;

	// Allocate the capability/parameter block.
	result = NVSDK_NGX_D3D11_GetCapabilityParameters(&m_params);
	if (NVSDK_NGX_FAILED(result)) {
		OOVR_LOGF("DLSS: GetCapabilityParameters failed (0x%08X)", (unsigned)result);
		Shutdown();
		return false;
	}

	// Log additional diagnostic info
	unsigned int needsUpdatedDriver = 0;
	m_params->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needsUpdatedDriver);
	unsigned int minDriverMajor = 0, minDriverMinor = 0;
	m_params->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &minDriverMajor);
	m_params->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &minDriverMinor);
	OOVR_LOGF("DLSS: NeedsUpdatedDriver=%u MinDriver=%u.%u", needsUpdatedDriver, minDriverMajor, minDriverMinor);

	// Confirm DLSS Super Sampling is supported on this GPU/driver.
	int dlssAvailable = 0;
	result = m_params->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &dlssAvailable);
	if (NVSDK_NGX_FAILED(result) || !dlssAvailable) {
		// Log feature discovery failure details to help diagnose missing nvngx_dlss.dll
		unsigned int featureSupported = 0;
		m_params->Get(NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &featureSupported);
		OOVR_LOGF("DLSS: SuperSampling not available (result=0x%08X available=%d featureInit=0x%08X)",
		    (unsigned)result, dlssAvailable, featureSupported);
		OOVR_LOGF("DLSS: Ensure nvngx_dlss.dll is deployed alongside openvr_api.dll at: %ls", dllDir.c_str());
		Shutdown();
		return false;
	}

	OOVR_LOG("DLSS: Initialization OK — DLSS Super Resolution ready");
	m_ready = true;
	return true;
}

void DlssUpscaler::Shutdown()
{
	m_ready = false;
	m_outputMotion.Reset();m_resolvedMotionValid=false;
	m_foveation.Reset();
	std::fill_n(m_foveatedActive,4,false);std::fill_n(m_foveatedFailed,4,false);
	std::fill_n(m_foveatedPlan,4,dlss_foveation::Plan{});
	for (int i = 0; i < kHandleCount; i++) {
		DestroyFeature(i);
		m_createFailed[i] = false;
	}
	DestroyStagingTextures();
	if (m_depthCopy) { m_depthCopy->Release(); m_depthCopy = nullptr; }
	for (int i = 0; i < kHandleCount; i++)
		DestroyOutputTexture(i);
	if (m_params) {
		NVSDK_NGX_D3D11_DestroyParameters(m_params);
		m_params = nullptr;
	}
	if (m_ngxInitialized)
		NVSDK_NGX_D3D11_Shutdown1(m_device);
	m_ngxInitialized = false;
	m_device = nullptr;
}

DlssUpscaler::~DlssUpscaler()
{
	Shutdown();
}

// ============================================================================
// Feature management
// ============================================================================

bool DlssUpscaler::EnsureOutputTexture(int eyeIdx, uint32_t outputW, uint32_t outputH, DXGI_FORMAT format)
{
	if (m_output[eyeIdx] &&
	    m_outputW[eyeIdx] == outputW && m_outputH[eyeIdx] == outputH && m_outputFormat[eyeIdx] == format)
		return true;

	DestroyOutputTexture(eyeIdx);

	D3D11_TEXTURE2D_DESC desc = {};
	desc.Width            = outputW;
	desc.Height           = outputH;
	desc.MipLevels        = 1;
	desc.ArraySize        = 1;
	desc.Format           = format;
	desc.SampleDesc.Count = 1;
	desc.Usage            = D3D11_USAGE_DEFAULT;
	desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;

	HRESULT hr = m_device->CreateTexture2D(&desc, nullptr, &m_output[eyeIdx]);
	if (FAILED(hr)) {
		OOVR_LOGF("DLSS: Failed to create output texture for eye %d (hr=0x%08X)", eyeIdx, (unsigned)hr);
		return false;
	}
	m_outputW[eyeIdx] = outputW;
	m_outputH[eyeIdx] = outputH;
	m_outputFormat[eyeIdx] = format;
	return true;
}

void DlssUpscaler::DestroyOutputTexture(int eyeIdx)
{
	if (m_output[eyeIdx]) { m_output[eyeIdx]->Release(); m_output[eyeIdx] = nullptr; }
	m_outputW[eyeIdx] = 0;
	m_outputH[eyeIdx] = 0;
}

bool DlssUpscaler::EnsureStagingTextures(uint32_t renderW, uint32_t renderH,
    ID3D11Texture2D* colorSrc, ID3D11Texture2D* mvSrc, ID3D11Texture2D* depthSrc)
{
	// Query source formats
	D3D11_TEXTURE2D_DESC colorDesc = {}, mvDesc = {}, depthDesc = {};
	if (colorSrc) colorSrc->GetDesc(&colorDesc);
	if (mvSrc)    mvSrc->GetDesc(&mvDesc);
	if (depthSrc) depthSrc->GetDesc(&depthDesc);

	DXGI_FORMAT newColorFmt = colorSrc ? temporal_input::StorageFormat(colorDesc.Format) : DXGI_FORMAT_R8G8B8A8_UNORM;
	DXGI_FORMAT newMVFmt    = mvSrc    ? mvDesc.Format    : DXGI_FORMAT_R16G16_FLOAT;
	DXGI_FORMAT newDepthFmt = depthSrc ? depthDesc.Format : DXGI_FORMAT_R32_FLOAT;
	// Typed D32 cannot be created with SHADER_RESOURCE binding. These formats
	// share the R32 family, so a per-eye bitwise copy to R32_FLOAT is compatible.
	if (newDepthFmt == DXGI_FORMAT_D32_FLOAT || newDepthFmt == DXGI_FORMAT_R32_TYPELESS)
		newDepthFmt = DXGI_FORMAT_R32_FLOAT;

	bool sizeMatch  = (m_stagingW == renderW && m_stagingH == renderH);
	bool colorMatch = (m_stagingColorFmt == newColorFmt);
	bool mvMatch    = (m_stagingMVFmt    == newMVFmt);
	bool depthMatch = (m_stagingDepthFmt == newDepthFmt);

	if (sizeMatch && colorMatch && mvMatch && depthMatch
	    && m_stagingColor && m_stagingMV && (!depthSrc || m_stagingDepth))
		return true; // All up-to-date

	DestroyStagingTextures();

	D3D11_TEXTURE2D_DESC sd = {};
	sd.Width            = renderW;
	sd.Height           = renderH;
	sd.MipLevels        = 1;
	sd.ArraySize        = 1;
	sd.SampleDesc.Count = 1;
	sd.Usage            = D3D11_USAGE_DEFAULT;
	sd.BindFlags        = D3D11_BIND_SHADER_RESOURCE;

	// Color staging
	if (colorSrc) {
		sd.Format = newColorFmt;
		if (FAILED(m_device->CreateTexture2D(&sd, nullptr, &m_stagingColor))) {
			OOVR_LOG("DLSS: Failed to create color staging texture");
			return false;
		}
	}
	// MV staging
	if (mvSrc) {
		sd.Format = newMVFmt;
		if (FAILED(m_device->CreateTexture2D(&sd, nullptr, &m_stagingMV))) {
			OOVR_LOG("DLSS: Failed to create MV staging texture");
			return false;
		}
	}
	// Depth staging
	if (depthSrc) {
		sd.Format = newDepthFmt;
		if (FAILED(m_device->CreateTexture2D(&sd, nullptr, &m_stagingDepth))) {
			OOVR_LOG("DLSS: Failed to create depth staging texture");
			return false;
		}
	}

	m_stagingW         = renderW;
	m_stagingH         = renderH;
	m_stagingColorFmt  = newColorFmt;
	m_stagingMVFmt     = newMVFmt;
	m_stagingDepthFmt  = newDepthFmt;
	return true;
}

void DlssUpscaler::DestroyStagingTextures()
{
	if (m_stagingColor) { m_stagingColor->Release(); m_stagingColor = nullptr; }
	if (m_stagingMV)    { m_stagingMV->Release();    m_stagingMV    = nullptr; }
	if (m_stagingDepth) { m_stagingDepth->Release(); m_stagingDepth = nullptr; }
	if (m_stagingBias)  { m_stagingBias->Release();  m_stagingBias  = nullptr; }
	m_stagingW = 0; m_stagingH = 0;
	m_stagingBiasW = 0; m_stagingBiasH = 0;
	m_stagingColorFmt = m_stagingMVFmt = m_stagingDepthFmt = DXGI_FORMAT_UNKNOWN;
}

bool DlssUpscaler::EnsureFeature(int eyeIdx, ID3D11DeviceContext* ctx,
    const DispatchParams& params)
{
	const uint32_t renderW = params.renderWidth, renderH = params.renderHeight;
	const uint32_t outputW = params.outputWidth, outputH = params.outputHeight;

	// Map config preset to NGX quality value
	// 0=Quality(67%) 1=Balanced(58%) 2=Performance(50%) 3=UltraPerf(33%) 4=DLAA(100%) 5=UltraQuality(77%)
	static const NVSDK_NGX_PerfQuality_Value presetMap[] = {
		NVSDK_NGX_PerfQuality_Value_MaxQuality,       // 0 = Quality
		NVSDK_NGX_PerfQuality_Value_Balanced,          // 1 = Balanced
		NVSDK_NGX_PerfQuality_Value_MaxPerf,           // 2 = Performance
		NVSDK_NGX_PerfQuality_Value_UltraPerformance,  // 3 = UltraPerf
		NVSDK_NGX_PerfQuality_Value_DLAA,              // 4 = DLAA (native res, AA only)
		NVSDK_NGX_PerfQuality_Value_MaxQuality,        // 5 = Ultra Quality (NGX has no UltraQuality mode; 0.77 scale comes from explicit render dims, not this hint)
	};
	int preset = (m_presetOverride >= 0) ? m_presetOverride : oovr_global_configuration.DlssPreset();
	int presetIdx = (renderW==outputW && renderH==outputH) ? 4 : std::max(0, std::min(5, preset));
	NVSDK_NGX_PerfQuality_Value perfQuality = presetMap[presetIdx];
	int renderPreset = NormalizeDlssRenderPreset(oovr_global_configuration.DlssRenderPreset());
	int modeOverride = oovr_global_configuration.DlssModeOverride();
	if (modeOverride < -1 || modeOverride > NVSDK_NGX_DLSS_Mode_DLSS)
		modeOverride = -1;
	D3D11_TEXTURE2D_DESC sourceDesc{}; params.color->GetDesc(&sourceDesc);
	const auto outputFormat = temporal_input::StorageFormat(sourceDesc.Format);
	uint32_t flags=dlss_contract::FeatureFlags(params.depthInverted, params.motionVectorsJittered, params.highDynamicRange,
	    params.resolveMotionAtOutputResolution);
#ifdef OCU_DLSS_SELF_TEST
    // Isolated experiment. No production setting or behavior change.
    if(oovr_global_configuration.outputResolutionMotion)flags&=~dlss_contract::kMVLowRes;
#endif
	const dlss_contract::FeatureKey key { renderW, renderH, outputW, outputH,
	    presetIdx, renderPreset, modeOverride,
	    flags, static_cast<uint32_t>(outputFormat) };
	if (m_handle[eyeIdx] && m_featureKey[eyeIdx] == key)
		return true;
	DestroyFeature(eyeIdx);

	if (m_createFailed[eyeIdx] && m_failedKey[eyeIdx] == key) {
		return false;
	}

	if (!EnsureOutputTexture(eyeIdx, outputW, outputH, outputFormat))
		return false;

	NVSDK_NGX_Result result = NVSDK_NGX_D3D11_AllocateParameters(&m_featureParams[eyeIdx]);
	if (NVSDK_NGX_FAILED(result) || !m_featureParams[eyeIdx]) {
		OOVR_LOGF("DLSS: AllocateParameters failed eye=%d (0x%08X)", eyeIdx, (unsigned)result);
		return false;
	}
	auto* featureParams = m_featureParams[eyeIdx];

	// Set creation parameters
	NVSDK_NGX_DLSS_Create_Params createParams = {};
	createParams.Feature.InWidth      = renderW;
	createParams.Feature.InHeight     = renderH;
	createParams.Feature.InTargetWidth  = outputW;
	createParams.Feature.InTargetHeight = outputH;
	createParams.Feature.InPerfQualityValue = perfQuality;
	// September 2026 capture: both native and AFW inputs use standard Z.
	// Declare the supplied convention; never infer it from the game name.
	createParams.InFeatureCreateFlags = key.flags;

	SetDlssRenderPresetHints(featureParams, renderPreset);
	if (modeOverride >= NVSDK_NGX_DLSS_Mode_Off && modeOverride <= NVSDK_NGX_DLSS_Mode_DLSS) {
		featureParams->Set(NVSDK_NGX_Parameter_DLSSMode, modeOverride);
		OOVR_LOGF("DLSS: DLSSMode override=%d", modeOverride);
	}

	result = NGX_D3D11_CREATE_DLSS_EXT(ctx, &m_handle[eyeIdx], featureParams, &createParams);
	if (NVSDK_NGX_FAILED(result)) {
		OOVR_LOGF("DLSS: CreateFeature failed for eye %d (0x%08X) render=%ux%u output=%ux%u",
		    eyeIdx, (unsigned)result, renderW, renderH, outputW, outputH);
		OOVR_LOGF("DLSS: suppressing repeated create retries for eye %d until resolution or preset changes", eyeIdx);
		DestroyFeature(eyeIdx);
		m_createFailed[eyeIdx] = true;
		m_failedKey[eyeIdx] = key;
		return false;
	}

	m_createFailed[eyeIdx] = false;
	m_featureKey[eyeIdx] = key;
	m_captureFeatureFlags[eyeIdx] = createParams.InFeatureCreateFlags;
	m_capturePreset[eyeIdx] = presetIdx;
	m_captureModel[eyeIdx] = renderPreset;
	m_renderW[eyeIdx] = renderW;  m_renderH[eyeIdx] = renderH;
	OOVR_LOGF("DLSS: Feature created eye=%d render=%ux%u output=%ux%u preset=%d renderPreset=%s(%d) flags=0x%X depth=%s motion=%s",
	    eyeIdx, renderW, renderH, outputW, outputH, presetIdx,
	    DlssRenderPresetName(renderPreset), renderPreset, key.flags,
	    params.depthInverted ? "inverted" : "standard",
	    params.motionVectorsJittered ? "jittered" : "unjittered");
	return true;
}

void DlssUpscaler::DestroyFeature(int eyeIdx)
{
	if (m_handle[eyeIdx])
		NVSDK_NGX_D3D11_ReleaseFeature(m_handle[eyeIdx]);
	m_handle[eyeIdx] = nullptr;
	if (m_featureParams[eyeIdx])
		NVSDK_NGX_D3D11_DestroyParameters(m_featureParams[eyeIdx]);
	m_featureParams[eyeIdx] = nullptr;
	m_history[eyeIdx].Invalidate();
	m_renderW[eyeIdx] = 0; m_renderH[eyeIdx] = 0;
}

void DlssUpscaler::InvalidateHistory(int eyeIdx)
{
	m_foveation.InvalidateTemporal(eyeIdx);
	if (eyeIdx >= 0 && eyeIdx < kHandleCount)
		m_history[eyeIdx].Invalidate();
}

// ============================================================================
// Dispatch
// ============================================================================

bool DlssUpscaler::Dispatch(int eyeIdx, ID3D11DeviceContext* ctx, const DispatchParams& params)
{
	if(eyeIdx<0 || eyeIdx>=kHandleCount)return false;
	auto selected=params;
	if(eyeIdx>=2 || params.captureTemporalAFW)selected.foveation.enabled=false;
	if(!selected.foveation.enabled)m_foveatedFailed[eyeIdx]=false;
	if(m_foveatedFailed[eyeIdx])selected.foveation.enabled=false;
	if(DispatchImpl(eyeIdx,ctx,selected))return true;
	if(!selected.foveation.enabled)return false;
	// Never present a stale center or retry an unsupported crop every frame.
	m_foveatedFailed[eyeIdx]=true;
	OOVR_LOGF("DLSS foveation: eye=%d falling back to full-eye DLSS until disabled/re-enabled",eyeIdx);
	selected.foveation.enabled=false;selected.reset=true;
	return DispatchImpl(eyeIdx,ctx,selected);
}

bool DlssUpscaler::DispatchImpl(int eyeIdx, ID3D11DeviceContext* ctx, const DispatchParams& params)
{
	m_resolvedMotionValid=false;
	if (eyeIdx < 0 || eyeIdx >= kHandleCount) return false;
	m_foveatedActive[eyeIdx]=false;
	dlss_contract::EvaluationAttempt attempt { m_history[eyeIdx] };
	if (!m_ready || !m_device || !ctx || ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE) return false;

	// Debug bypass: skip DLSS, return false so caller uses fallback
	if (params.debugMode == 2) return false;
	// Never let an invalid copy leave old pixels in staging and then report a
	// successful temporal input. Depth and motion are mandatory NGX SR inputs.
	using namespace temporal_input;
	if ((params.outputMotionSkyExtension && !params.resolveMotionAtOutputResolution)
	    || (params.outputMotionSkyExtension && (params.outputMotionSkyRadius<4 || params.outputMotionSkyRadius>12))
	    || (params.resolveMotionAtOutputResolution && (eyeIdx>=2 || params.captureTemporalAFW
	        || params.depthInverted || params.motionVectorsJittered))
	    || !Dimensions(params.renderWidth,params.renderHeight,params.outputWidth,params.outputHeight)
	    || !Valid(params.color, params.colorSourceRegion, params.renderWidth, params.renderHeight, Kind::Color)
	    || !Valid(params.motionVectors, params.mvSourceRegion, params.renderWidth, params.renderHeight, Kind::Motion)
	    || !Valid(params.depth, params.depthSourceRegion, params.renderWidth, params.renderHeight, Kind::Depth)
	    || (params.biasMask && !Valid(params.biasMask, params.biasMaskSourceRegion,
	        params.renderWidth, params.renderHeight, Kind::Mask))
	    || !std::isfinite(params.jitterX) || !std::isfinite(params.jitterY)
	    || !std::isfinite(params.mvScaleX) || !std::isfinite(params.mvScaleY)
	    || params.mvScaleX==0 || params.mvScaleY==0
	    || !std::isfinite(params.preExposure) || params.preExposure<=0
	    || !std::isfinite(params.sharpness)
	    || !std::isfinite(params.deltaTimeMs) || params.deltaTimeMs <= 0) {
		static unsigned s_invalidInputs = 0;
		if (s_invalidInputs++ < 10)
			OOVR_LOGF("DLSS: rejected invalid temporal inputs eye=%d render=%ux%u; next input resets history",
			    eyeIdx, params.renderWidth, params.renderHeight);
		return false;
	}

	const auto plan=dlss_foveation::MakePlan(params.renderWidth,params.renderHeight,params.outputWidth,params.outputHeight,params.foveation);
    const bool exclusionsReady=params.peripheralExclusions.player&&params.peripheralExclusions.ui;
    const bool temporalAllowed=!params.peripheralExclusionsRequired||exclusionsReady;
    if(!plan.active || !params.foveation.peripheralTemporal || params.motionVectorsJittered || !temporalAllowed)
        m_foveation.DisableTemporal(eyeIdx);
	auto featureParams=params;
	featureParams.renderWidth=plan.rw;featureParams.renderHeight=plan.rh;
	featureParams.outputWidth=plan.ow;featureParams.outputHeight=plan.oh;
	if (!EnsureFeature(eyeIdx, ctx, featureParams))
		return false;

	// Resolve sub-regions: if inputs are stereo-combined, copy per-eye region to staging
	ID3D11Texture2D* colorIn = params.color;
	ID3D11Texture2D* mvIn    = params.motionVectors;
	ID3D11Texture2D* depthIn = params.depth;
	ID3D11Texture2D* biasIn  = params.biasMask;
	D3D11_TEXTURE2D_DESC depthDesc = {};
	depthIn->GetDesc(&depthDesc);
	if (depthDesc.Format != DXGI_FORMAT_R32_FLOAT
	    || (depthDesc.BindFlags & D3D11_BIND_DEPTH_STENCIL)
	    || !(depthDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE)) {
		// D3D11 forbids partial copies FROM a depth-stencil resource. Copy the
		// whole subresource into the compatible R32 color family first, then
		// crop that non-depth resource below. Normal R32 input takes no extra copy.
		D3D11_TEXTURE2D_DESC copyDesc = {};
		if (m_depthCopy) m_depthCopy->GetDesc(&copyDesc);
		if (!m_depthCopy || copyDesc.Width != depthDesc.Width || copyDesc.Height != depthDesc.Height) {
			if (m_depthCopy) { m_depthCopy->Release(); m_depthCopy = nullptr; }
			copyDesc = {};
			copyDesc.Width = depthDesc.Width; copyDesc.Height = depthDesc.Height;
			copyDesc.MipLevels = 1; copyDesc.ArraySize = 1;
			copyDesc.Format = DXGI_FORMAT_R32_FLOAT; copyDesc.SampleDesc.Count = 1;
			copyDesc.Usage = D3D11_USAGE_DEFAULT; copyDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			if (FAILED(m_device->CreateTexture2D(&copyDesc, nullptr, &m_depthCopy)))
				return false;
		}
		ctx->CopySubresourceRegion(m_depthCopy, 0, 0, 0, 0, depthIn, 0, nullptr);
		depthIn = m_depthCopy;
	}

	D3D11_TEXTURE2D_DESC colorDesc{};params.color->GetDesc(&colorDesc);
    const bool stageColor=params.colorSourceRegion || colorDesc.Format!=StorageFormat(colorDesc.Format)
        || !(colorDesc.BindFlags&D3D11_BIND_SHADER_RESOURCE);
    if (stageColor || params.mvSourceRegion || params.depthSourceRegion) {
		// Need staging textures for sub-region copies
		if (!EnsureStagingTextures(params.renderWidth, params.renderHeight,
		    params.color, params.motionVectors, depthIn))
			return false;

		if (stageColor) {
			const D3D11_BOX full{0,0,0,params.renderWidth,params.renderHeight,1};
			ctx->CopySubresourceRegion(m_stagingColor, 0, 0, 0, 0,
			    params.color, 0, params.colorSourceRegion ? params.colorSourceRegion : &full);
			colorIn = m_stagingColor;
		}
		if (params.motionVectors && params.mvSourceRegion) {
			ctx->CopySubresourceRegion(m_stagingMV, 0, 0, 0, 0,
			    params.motionVectors, 0, params.mvSourceRegion);
			mvIn = m_stagingMV;
		}
		if (params.depth && params.depthSourceRegion) {
			ctx->CopySubresourceRegion(m_stagingDepth, 0, 0, 0, 0,
			    depthIn, 0, params.depthSourceRegion);
			depthIn = m_stagingDepth;
		}
	}
	// Bias mask sub-region copy (uses same stereo layout as depth)
	if (biasIn && params.biasMaskSourceRegion) {
		if (!m_stagingBias || m_stagingBiasW != params.renderWidth || m_stagingBiasH != params.renderHeight) {
			if (m_stagingBias) { m_stagingBias->Release(); m_stagingBias = nullptr; }
			D3D11_TEXTURE2D_DESC bd = {};
			bd.Width = params.renderWidth; bd.Height = params.renderHeight;
			bd.MipLevels = 1; bd.ArraySize = 1;
			bd.Format = DXGI_FORMAT_R8_UNORM;
			bd.SampleDesc.Count = 1;
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			if (FAILED(m_device->CreateTexture2D(&bd, nullptr, &m_stagingBias))) {
				m_stagingBias = nullptr;
				biasIn = nullptr; // Fall back to no bias
			} else {
				m_stagingBiasW = params.renderWidth;
				m_stagingBiasH = params.renderHeight;
			}
		}
		if (m_stagingBias) {
			ctx->CopySubresourceRegion(m_stagingBias, 0, 0, 0, 0,
			    biasIn, 0, params.biasMaskSourceRegion);
			biasIn = m_stagingBias;
		}
	}

	// Resolve after eye cropping, so no high-resolution lookup can cross eyes.
	// The input contract stays render-sized; only the SDK-facing scratch is larger.
    // Retain undilated, per-eye render-grid motion for peripheral TAA. The
    // subsequent output-resolution sky extension belongs to NGX alone.
    ID3D11Texture2D* temporalMotion=mvIn;
	float sdkScaleX=params.mvScaleX,sdkScaleY=params.mvScaleY;
	if(params.resolveMotionAtOutputResolution) {
	    if(!m_outputMotion.Resolve(m_device,ctx,mvIn,depthIn,params.renderWidth,params.renderHeight,
	        params.outputWidth,params.outputHeight,params.outputMotionSkyExtension,params.outputMotionSkyRadius)) {
	        static unsigned failures=0;
	        if(failures++<10)OOVR_LOGF("DLSS: output-resolution motion resolve failed eye=%d",eyeIdx);
	        return false;
	    }
	    mvIn=m_outputMotion.Get();
	    sdkScaleX=(params.mvScaleX/params.renderWidth)*params.outputWidth;
	    sdkScaleY=(params.mvScaleY/params.renderHeight)*params.outputHeight;
	}
	if(plan.active && params.resolveMotionAtOutputResolution) {
	    if(!m_foveation.CropMotion(m_device,ctx,plan,mvIn))return false;
	    mvIn=m_foveation.Motion();
	    // Motion retains full-eye UV units, but this feature's output grid has
	    // its own rounded scale. Multiplying by the cropped width alone is wrong.
	    sdkScaleX=params.mvScaleX*float(plan.ow)/plan.rw;
	    sdkScaleY=params.mvScaleY*float(plan.oh)/plan.rh;
	}
	// Build DLSS evaluate parameters and dispatch
	NVSDK_NGX_D3D11_DLSS_Eval_Params evalParams = {};
	evalParams.Feature.pInColor         = colorIn;
	evalParams.Feature.pInOutput        = m_output[eyeIdx];
	evalParams.pInDepth                 = depthIn;
	evalParams.pInMotionVectors         = mvIn;
	evalParams.pInBiasCurrentColorMask  = biasIn;  // Optional SDK hint; effect depends on model/runtime.
	evalParams.InJitterOffsetX          = params.jitterX;
	evalParams.InJitterOffsetY          = params.jitterY;
	evalParams.InReset                  = m_history[eyeIdx].NeedsReset(params.reset ||
	    plan!=m_foveatedPlan[eyeIdx] ||
	    params.outputMotionSkyExtension!=m_lastOutputSkyExtension[eyeIdx] ||
	    (params.outputMotionSkyExtension && params.outputMotionSkyRadius!=m_lastOutputSkyRadius[eyeIdx])) ? 1 : 0;
	evalParams.InFrameTimeDeltaInMsec   = std::max(1.0f, params.deltaTimeMs);
	evalParams.InMVScaleX               = sdkScaleX;
	evalParams.InMVScaleY               = sdkScaleY;
	evalParams.InPreExposure            = params.preExposure;
	evalParams.InExposureScale          = 1.0f;
	evalParams.Feature.InSharpness      = std::clamp(params.sharpness, 0.0f, 1.0f);
#ifdef OCU_DLSS_SELF_TEST
    if(oovr_global_configuration.legacySharpness>=0)
        evalParams.Feature.InSharpness=oovr_global_configuration.legacySharpness;
#endif

	// CRITICAL: InRenderSubrectDimensions tells DLSS the actual render area within the
	// input textures. Without this (0x0), DLSS sees an invalid empty region → 0xBAD00005.
	evalParams.InRenderSubrectDimensions.Width  = plan.rw;
	evalParams.InRenderSubrectDimensions.Height = plan.rh;
	if(plan.active) {
	    evalParams.InColorSubrectBase={plan.x,plan.y};
	    evalParams.InDepthSubrectBase={plan.x,plan.y};
	    evalParams.InBiasCurrentColorSubrectBase={plan.x,plan.y};
	    if(!params.resolveMotionAtOutputResolution)evalParams.InMVSubrectBase={plan.x,plan.y};
	}

	// DIAG: log the actual dispatch params once per ~30 stereo frames per eye
	{
		static int s_dlssDispDiag[kHandleCount] = {};
		int diagEye = (eyeIdx >= 0 && eyeIdx < kHandleCount) ? eyeIdx : 0;
		s_dlssDispDiag[diagEye]++;
		if (s_dlssDispDiag[diagEye] % 30 == 0) {
			OOVR_LOGF("DLSS-DISPATCH: eye=%d frame=%d jitter=(%.4f,%.4f) mvScale=(%.3f,%.3f) "
			          "render=%ux%u output=%ux%u dt=%.3fms sharp=%.3f reset=%d",
			    eyeIdx, s_dlssDispDiag[diagEye],
			    params.jitterX, params.jitterY,
			    sdkScaleX, sdkScaleY,
			    params.renderWidth, params.renderHeight,
			    params.outputWidth, params.outputHeight,
			    params.deltaTimeMs,
			    params.sharpness, evalParams.InReset);
		}
	}

	m_lastReset[eyeIdx] = evalParams.InReset != 0;
	NVSDK_NGX_Result result = NGX_D3D11_EVALUATE_DLSS_EXT(ctx, m_handle[eyeIdx], m_featureParams[eyeIdx], &evalParams);
	// Capture the resolved per-eye resources actually evaluated by NGX, not the
	// caller's potentially stereo-packed inputs. The NGX history is NOT reset.
	if (g_aswProvider && g_aswProvider->NativeCaptureArmed() && !plan.active) {
		ASWProvider::CaptureUpscaleParams cp = {};
		cp.kind = 1; cp.handleIndex = eyeIdx;
		cp.featureFlags = m_captureFeatureFlags[eyeIdx];
		cp.preset = m_capturePreset[eyeIdx]; cp.model = m_captureModel[eyeIdx];
		cp.jitter[0] = evalParams.InJitterOffsetX; cp.jitter[1] = evalParams.InJitterOffsetY;
		cp.mvScale[0] = evalParams.InMVScaleX; cp.mvScale[1] = evalParams.InMVScaleY;
		cp.deltaTimeMs = evalParams.InFrameTimeDeltaInMsec;
		cp.reset = evalParams.InReset; cp.temporalAFW = params.captureTemporalAFW;
		cp.dispatchOK = !NVSDK_NGX_FAILED(result);
		cp.renderW = params.renderWidth; cp.renderH = params.renderHeight;
		cp.outputW = params.outputWidth; cp.outputH = params.outputHeight;
		cp.nearZ = params.cameraNear; cp.farZ = params.cameraFar; cp.sharpness = params.sharpness;
		ID3D11Texture2D* inputs[5] = { colorIn, mvIn, depthIn, biasIn, m_output[eyeIdx] };
		g_aswProvider->CaptureUpscalerDispatch(eyeIdx % 2, ctx, cp, inputs);
	}
	if (NVSDK_NGX_FAILED(result)) {
		static int failCount = 0;
		if (failCount++ < 10)
			OOVR_LOGF("DLSS: EvaluateFeature failed eye=%d (0x%08X) render=%ux%u output=%ux%u "
			    "color=%p mv=%p depth=%p output=%p",
			    eyeIdx, (unsigned)result,
			    params.renderWidth, params.renderHeight,
			    params.outputWidth, params.outputHeight,
			    colorIn, mvIn, depthIn, m_output[eyeIdx]);
		return false;
	}

    if(plan.active && params.foveation.peripheralTemporal && !params.motionVectorsJittered && temporalAllowed) {
        if(!m_foveation.ResolvePeriphery(m_device,ctx,eyeIdx,plan,params.foveation,params.jitterX,params.jitterY,
            colorIn,temporalMotion,depthIn,params.mvScaleX,params.mvScaleY,params.deltaTimeMs,m_lastReset[eyeIdx],params.depthInverted,params.preExposure,
            exclusionsReady?&params.peripheralExclusions:nullptr)) {
            static unsigned failures=0;
            if(failures++<4)OOVR_LOGF("DLSS foveation: peripheral temporal unavailable eye=%d; using spatial periphery",eyeIdx);
        }
    }
	if(plan.active && !m_foveation.Compose(m_device,ctx,eyeIdx,plan,params.foveation,params.jitterX,params.jitterY,colorIn,m_output[eyeIdx]))return false;
	if(plan!=m_foveatedPlan[eyeIdx]) {
	    OOVR_LOGF("DLSS foveation: eye=%d active=%d full=%ux%u->%ux%u cropOrigin=(%u,%u) crop=%ux%u->%ux%u center=%.3f feather=%.3f horizontal=%.3f",
	        eyeIdx,int(plan.active),plan.fullRW,plan.fullRH,plan.fullOW,plan.fullOH,plan.x,plan.y,plan.rw,plan.rh,plan.ow,plan.oh,
	        params.foveation.centerScale,params.foveation.feather,params.foveation.horizontalScale);
	}
	m_foveatedPlan[eyeIdx]=plan;m_foveatedActive[eyeIdx]=plan.active;
	attempt.Accept();
	m_lastOutputSkyExtension[eyeIdx]=params.outputMotionSkyExtension;
	m_lastOutputSkyRadius[eyeIdx]=params.outputMotionSkyRadius;
	m_resolvedMotionValid=params.resolveMotionAtOutputResolution;
	{ static bool s = false; if (!s) { s = true;
		OOVR_LOGF("DLSS: First dispatch — render=%ux%u output=%ux%u jitter=%.3f,%.3f",
		    params.renderWidth, params.renderHeight,
		    params.outputWidth, params.outputHeight,
		    params.jitterX, params.jitterY);
	}}
	return true;
}

ID3D11Texture2D* DlssUpscaler::GetOutputDX11(int eyeIdx) const
{
	if(eyeIdx<0 || eyeIdx>=kHandleCount || !m_history[eyeIdx].valid)return nullptr;
	return m_foveatedActive[eyeIdx]?m_foveation.Output(eyeIdx):m_output[eyeIdx];
}

bool DlssUpscaler::DispatchWarp(int eyeIdx, ID3D11DeviceContext* ctx, const DispatchParams& params)
{
	// Warp DLSS uses handles [2-3] — separate temporal history from game handles [0-1].
	if (eyeIdx < 0 || eyeIdx > 1) return false;
	return Dispatch(eyeIdx + 2, ctx, params);
}

ID3D11Texture2D* DlssUpscaler::GetWarpOutputDX11(int eyeIdx) const
{
	return eyeIdx >= 0 && eyeIdx <= 1 ? GetOutputDX11(eyeIdx + 2) : nullptr;
}

#endif // OC_HAS_DLSS
