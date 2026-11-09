#pragma once

#ifdef OC_HAS_DLSS

#include <d3d11.h>
#include <cstdint>
#include "DlssContracts.h"
#include "TemporalOutputMotion.h"
#include "DlssFoveation.h"

// NVIDIA DLSS NGX SDK headers (present only when libs/dlss/ is installed)
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>

/// DLSS 4 Super Resolution upscaler — native DX11 NGX API.
/// Simpler than Fsr3Upscaler: no DX12 device, no shared textures, no cross-API fence.
/// NGX manages its own internal DX12 device; all input/output is plain DX11 textures.
class DlssUpscaler {
public:
	DlssUpscaler() = default;
	~DlssUpscaler();

	DlssUpscaler(const DlssUpscaler&) = delete;
	DlssUpscaler& operator=(const DlssUpscaler&) = delete;

	/// Initialize NGX on the given DX11 device. Returns false on non-NVIDIA GPU or old driver.
	bool Initialize(ID3D11Device* d3d11Device);
	void Shutdown();
	bool IsReady() const { return m_ready; }

	/// Parameters for a single DLSS dispatch (mirrors Fsr3Upscaler::DispatchParams).
	struct DispatchParams {
		ID3D11Texture2D* color;              ///< Game's rendered color at render resolution
		const D3D11_BOX* colorSourceRegion;  ///< Per-eye sub-region (nullptr = full texture)
		ID3D11Texture2D* motionVectors;      ///< MV texture (R16G16_FLOAT, may be stereo-combined)
		const D3D11_BOX* mvSourceRegion;     ///< Per-eye sub-region (nullptr = full texture)
		ID3D11Texture2D* depth;              ///< Required hardware depth, normally R32_FLOAT
		const D3D11_BOX* depthSourceRegion;  ///< Per-eye sub-region (nullptr = full texture)
		float jitterX, jitterY;              ///< Sub-pixel jitter applied to camera this frame
		float deltaTimeMs;                   ///< Frame time in milliseconds
		uint32_t renderWidth, renderHeight;  ///< Input (game) resolution per eye
		uint32_t outputWidth, outputHeight;  ///< Target output (display) resolution per eye
		float cameraNear, cameraFar;         ///< Diagnostic provenance; NGX SR does not consume these
		float sharpness;                     ///< Legacy NGX sharpness; modern SR runtimes may ignore it
		bool reset;                          ///< True on camera teleport / scene change
		float mvScaleX, mvScaleY;            ///< UV-to-pixel conversion (renderW/H for UV-space MVs, 1.0 for pixel-space)
		ID3D11Texture2D* biasMask;           ///< Bias current color mask (R8_UNORM, render-res). Higher = prefer current frame over history.
		const D3D11_BOX* biasMaskSourceRegion; ///< Per-eye sub-region (nullptr = full texture)
		int debugMode;                       ///< 0=off, 2=bypass (raw game image)
		bool captureTemporalAFW = false;     ///< Diagnostic provenance; does not alter evaluation
		bool depthInverted = false;          ///< Skyrim's captured hardware depth is standard Z
		bool highDynamicRange = false;
		float preExposure = 1.0f;
		bool motionVectorsJittered = false;  ///< Camera motion excludes projection jitter
		bool resolveMotionAtOutputResolution = false; ///< Experimental ordinary DLSS: input remains undilated render-grid UV motion
		bool outputMotionSkyExtension = false; ///< Optional sky coverage only when the tight kernel contains no foreground
		uint32_t outputMotionSkyRadius = 4; ///< Output-pixel radius [4,12], used only when sky extension is enabled
		dlss_foveation::Settings foveation{}; ///< Ordinary native DLSS only; full-eye preparation is preserved.
        dlss_foveation::ExclusionInputs peripheralExclusions{};
        bool peripheralExclusionsRequired=false;
	};

	/// Override the DLSS quality preset for this upscaler instance.
	/// -1 = use global config (default), 0-5 = force specific preset.
	void SetPresetOverride(int preset) { m_presetOverride = preset; }

	/// Dispatch DLSS for one eye (0=left, 1=right). Synchronous — no 1-frame delay.
	/// Returns false on error; GetOutputDX11() returns the upscaled result.
	bool Dispatch(int eyeIdx, ID3D11DeviceContext* d3d11Ctx, const DispatchParams& params);

	/// Dispatch DLSS for ASW warp output (separate history; caller controls reset).
	/// Uses separate NGX handles (indices 2-3) to preserve game temporal history.
	bool DispatchWarp(int eyeIdx, ID3D11DeviceContext* d3d11Ctx, const DispatchParams& params);

	/// Get the DX11 texture containing the upscaled output for the given eye.
	ID3D11Texture2D* GetOutputDX11(int eyeIdx) const;

	/// Get the DX11 texture containing the upscaled warp output for the given eye.
	ID3D11Texture2D* GetWarpOutputDX11(int eyeIdx) const;
	/// Mark a missing normal/AFW evaluation; do not invalidate the other eye.
	void InvalidateHistory(int eyeIdx);
	bool LastDispatchReset(int eye) const { return eye>=0 && eye<4 && m_lastReset[eye]; }
	uint32_t LastFeatureFlags(int eye) const { return eye>=0 && eye<4 ? m_captureFeatureFlags[eye] : 0; }
	int LastModel(int eye) const { return eye>=0 && eye<4 ? m_captureModel[eye] : 0; }
	bool LastFoveationActive(int eye) const { return eye>=0 && eye<2 && m_foveatedActive[eye]; }
    bool LastPeripheralTemporalActive(int eye) const { return LastFoveationActive(eye)&&m_foveation.TemporalValid(eye); }
	dlss_foveation::Plan LastFoveationPlan(int eye) const { return eye>=0 && eye<4 ? m_foveatedPlan[eye] : dlss_foveation::Plan{}; }
	// Scratch from the most recent successful high-motion dispatch; snapshot
	// immediately, before evaluating the other eye. Never an eye history texture.
	ID3D11Texture2D* LastResolvedMotionDX11() const { return m_resolvedMotionValid ? m_outputMotion.Get() : nullptr; }

	// Jitter utilities — same Halton[2,3] sequence as FSR3.
	static void GetJitterOffset(float* outX, float* outY, int frameIndex, int phaseCount);
	static int  GetJitterPhaseCount(uint32_t renderWidth, uint32_t displayWidth);

private:
	bool DispatchImpl(int eyeIdx, ID3D11DeviceContext* ctx, const DispatchParams& params);
	dlss_foveation::Resources m_foveation;
	dlss_foveation::Plan m_foveatedPlan[4]{};
	bool m_foveatedActive[4]{}, m_foveatedFailed[4]{};
	bool EnsureFeature(int eyeIdx, ID3D11DeviceContext* ctx,
	    const DispatchParams& params);
	void DestroyFeature(int eyeIdx);
	bool EnsureOutputTexture(int eyeIdx, uint32_t outputW, uint32_t outputH, DXGI_FORMAT format);
	void DestroyOutputTexture(int eyeIdx);
	bool EnsureStagingTextures(uint32_t renderW, uint32_t renderH,
	    ID3D11Texture2D* colorSrc, ID3D11Texture2D* mvSrc, ID3D11Texture2D* depthSrc);
	void DestroyStagingTextures();

	int m_presetOverride = -1; // -1 = use global config
	bool m_ready = false;
	TemporalOutputMotion m_outputMotion;
	bool m_resolvedMotionValid = false;
	bool m_ngxInitialized = false;
	ID3D11Device* m_device = nullptr;   // NOT owned

	// NGX handles with private parameter maps: creation hints and mutable eval
	// state must not leak between views or survive a model/default transition.
	// [0-1] = game eyes (temporal accumulation), [2-3] = warp eyes (separate ASW history)
	static constexpr int kHandleCount = 4;
	NVSDK_NGX_Handle*    m_handle[kHandleCount]  = {};
	NVSDK_NGX_Parameter* m_params     = nullptr; // capabilities only
	NVSDK_NGX_Parameter* m_featureParams[kHandleCount] = {};
	dlss_contract::FeatureKey m_featureKey[kHandleCount] = {};
	dlss_contract::History m_history[kHandleCount] = {};
	uint32_t m_captureFeatureFlags[kHandleCount] = {};
	bool m_lastReset[kHandleCount] = {};
	bool m_lastOutputSkyExtension[kHandleCount] = {};
	uint32_t m_lastOutputSkyRadius[kHandleCount] = {};
	int m_capturePreset[kHandleCount] = {}, m_captureModel[kHandleCount] = {};

	// Per-eye output texture (display resolution, UA-bindable for DLSS write)
	// [0-1] = game output, [2-3] = warp output
	ID3D11Texture2D* m_output[kHandleCount] = {};
	DXGI_FORMAT m_outputFormat[kHandleCount] = {};

	// Staging textures for per-eye copy from stereo-combined inputs
	ID3D11Texture2D* m_stagingColor = nullptr;
	ID3D11Texture2D* m_stagingMV    = nullptr;
	ID3D11Texture2D* m_stagingDepth = nullptr;
	ID3D11Texture2D* m_depthCopy = nullptr; // full-size R32 copy before cropping depth-stencil input
	ID3D11Texture2D* m_stagingBias  = nullptr;
	uint32_t m_stagingW = 0, m_stagingH = 0;
	uint32_t m_stagingBiasW = 0, m_stagingBiasH = 0;
	DXGI_FORMAT m_stagingColorFmt  = DXGI_FORMAT_UNKNOWN;
	DXGI_FORMAT m_stagingMVFmt     = DXGI_FORMAT_UNKNOWN;
	DXGI_FORMAT m_stagingDepthFmt  = DXGI_FORMAT_UNKNOWN;

	// Cached dimensions for lazy re-creation
	uint32_t m_renderW[kHandleCount]  = {}, m_renderH[kHandleCount]  = {};
	uint32_t m_outputW[kHandleCount]  = {}, m_outputH[kHandleCount]  = {};

	// NGX feature creation can fail for unsupported preset/resolution tuples.
	// Cache failed tuples so we fall back instead of retrying expensive creation every frame.
	bool m_createFailed[kHandleCount] = {};
	dlss_contract::FeatureKey m_failedKey[kHandleCount] = {};
};

#endif // OC_HAS_DLSS
