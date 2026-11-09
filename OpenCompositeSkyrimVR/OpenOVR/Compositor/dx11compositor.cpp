#include "stdafx.h"

#if defined(SUPPORT_DX) && defined(SUPPORT_DX11)

#include "../Reimpl/BaseCompositor.h"
#include "../Reimpl/BaseInput.h"
#include "dx11compositor.h"
#include "RenderTargetBridgeControl.h"
#include "AFWRuntimeProfile.h"
#include "AFWDepthExtract.h"
#include "../../DrvOpenXR/AFWSourceCanvas.h"
#include "AFWSourceCanvasCapture.h"
#include "AFWSubmittedColorProbe.h"
#include "AFWSubmittedStageTrace.h"
#include "AFWSourceInputsControl.h"
#include "FsrFrameContracts.h"
#include "TemporalFrameAlignment.h"
#include "AFWFinishedEyeLive.h"
#include "AFWFinishedEyeTiming.h"
#include "AFWFinishedEyeCompare.h"
#include "AFWNativeReference.h"
#include "AFWRenderOnly.h"
#include "AFWPostAuditContract.h"
#include "AFWFinishedEyePlayerFrame.h"
#include "AFWFinishedEyeGeometryContract.h"
#include "AFWFinishedEyePipelineContract.h"
#include "AFWFinishedEyePresentation.h"
#include "AFWRenderBindingReadiness.h"
#include "AFWFinishedEyePrecompiled.h"
#include "player_vertex.h"
#include "player_color.h"
#include "player_compose.h"
#include "AFWHandGeometryCaptureContract.h"
#include "AFWBodyCaptureContract.h"
#include "AFWPlayerMaskContract.h"
#include "AFWNativePlayerProbeContract.h"
#include "AFWNativeSceneDepth.h"
#include "AFWRenderIsolation.h"
#include "AFWDepthProvenanceCapture.h"
#include "AFWDepthProvenanceContract.h"
#include "AFWMaterialOracleContract.h"
#include "AFWMenuBoundaryContract.h"
#include "AFWUILayer.h"
#include "AFWNativeMaterial.h"
#include "AFWNativeCoverage.h"
#include "AFWNativeHands.h"
#include "AFWNativeShadow.h"
#include "AFWNativeImageSpace.h"
#include "AFWNativeRuntimeContract.h"
#include "VRSGaze.h"
#include "VRSSceneScope.h"
#include "VRSShaderGuard.h"
#include "VRSAlphaCoverageScope.h"
#include "DepthExtract.h"
#include "RDMRenderDiagnostics.h"
#include "FoveationBlackoutRenderer.h"
#include "MenuLayerRenderer.h"
#include "SkyrimMenuTargets.h"
#include "PublishedBridge.h"

// Shared by the eye compositors; prepared before either eye can omit scene work.
static FoveationBlackoutRenderer s_blackoutRenderer;
static bool s_blackoutPresentationFailed = false;
static MenuLayerRenderer s_menuLayerRenderer;
// The scheduler may run after the game closes a popup but before this captured
// stereo frame has left the compositor. Keep that frame out of DAPA as well.
static std::atomic<bool> s_menuLayerFrameActive{false};
static bool s_menuLayerPresentationFailed = false;
static bool s_menuJitterPaused = false;
static std::uint64_t s_menuFrameId = 0;
struct MenuSubmittedEye {
	Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
	D3D11_TEXTURE2D_DESC desc{};
	D3D11_BOX region{};
	UINT outputWidth = 0, outputHeight = 0;
};
static MenuSubmittedEye s_menuSubmitted[2];
static unsigned s_menuSubmittedMask = 0;
static Microsoft::WRL::ComPtr<ID3D11Texture2D> s_menuAdmittedTexture;
static UINT s_menuRenderWidth = 0, s_menuRenderHeight = 0;


#include "../Misc/Config.h"
#include "../Misc/EffectFoveationState.h"
#include "../Misc/MipBiasHook.h"
#include "TemporalProjection.h"
#include "TemporalMotion.h"
#include "TemporalCapture.h"
#include "../Misc/xr_ext.h"
#include "generated/static_bases.gen.h"

#include <algorithm>
#include <cstddef>
#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <d3dcompiler.h> // For compiling shaders! D3DCompile
#include <string>
#include <filesystem>
#include <fstream>


#pragma comment(lib, "d3dcompiler.lib")

// ── Shader disk cache (same as ASWProvider) ──
static uint64_t FnvHash(const void* data, size_t len)
{
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = 0; i < len; i++) {
		h ^= ((const uint8_t*)data)[i];
		h *= 1099511628211ULL;
	}
	return h;
}

static bool CompileOrLoadCached(
    const char* source, size_t sourceLen, const char* entry, const char* target,
    DWORD flags, ID3DBlob** outBlob)
{
	uint64_t srcHash = FnvHash(source, sourceLen);
	uint64_t entryHash = FnvHash(entry, strlen(entry));
	uint64_t flagsHash = FnvHash(&flags, sizeof(flags));
	uint64_t cacheKey = srcHash ^ (entryHash * 31) ^ (flagsHash * 997);

	namespace fs = std::filesystem;
	wchar_t dllPath[MAX_PATH] = {};
	HMODULE hm = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	    (LPCWSTR)&CompileOrLoadCached, &hm);
	GetModuleFileNameW(hm, dllPath, MAX_PATH);
	fs::path cacheDir = fs::path(dllPath).parent_path() / ".shader_cache";
	char cacheName[64];
	snprintf(cacheName, sizeof(cacheName), "%s_%016llx.cso", entry, (unsigned long long)cacheKey);
	fs::path cachePath = cacheDir / cacheName;

	if (fs::exists(cachePath)) {
		std::ifstream f(cachePath, std::ios::binary | std::ios::ate);
		if (f.is_open()) {
			auto sz = f.tellg();
			if (sz > 0) {
				f.seekg(0);
				if (SUCCEEDED(D3DCreateBlob((SIZE_T)sz, outBlob))) {
					f.read((char*)(*outBlob)->GetBufferPointer(), sz);
					if (f.good())
						return true;
					(*outBlob)->Release();
					*outBlob = nullptr;
				}
			}
		}
	}

	ID3DBlob* errs = nullptr;
	HRESULT hr = D3DCompile(source, sourceLen, entry, nullptr, nullptr, entry, target, flags, 0, outBlob, &errs);
	if (FAILED(hr)) {
		if (errs) {
			OOVR_LOGF("Shader compile error (%s): %s", entry, (char*)errs->GetBufferPointer());
			errs->Release();
		}
		return false;
	}
	if (errs) errs->Release();

	try {
		fs::create_directories(cacheDir);
		std::ofstream f(cachePath, std::ios::binary);
		if (f.is_open())
			f.write((const char*)(*outBlob)->GetBufferPointer(), (*outBlob)->GetBufferSize());
	} catch (...) {}
	return true;
}

// AMD FidelityFX FSR 1.0 — CPU-side constant setup functions (FsrEasuCon, FsrRcasCon)
#define A_CPU
#include "fsr/ffx_a.h"
#include "fsr/ffx_fsr1.h"
#undef A_CPU

#ifdef OC_HAS_FSR3
#include "Fsr3Upscaler.h"
#endif

#ifdef OC_HAS_DLSS
#include "DlssUpscaler.h"
#endif

#include "../../DrvOpenXR/ASWProvider.h"
#include "../../DrvOpenXR/DapaProvider.h"
#include "../../DrvOpenXR/SpaceWarpProvider.h"
#include "../../DrvOpenXR/DapaMaskBridge.h"

#include <MinHook.h>


// Resolve the submitted eye region from OpenVR's normalized texture bounds.
// A non-null bounds pointer only means that a region was supplied; it does not
// imply that the texture contains both eyes side-by-side. In particular,
// external submit-time upscalers may provide one full texture per eye together
// with explicit { 0, 0, 1, 1 } bounds.
static bool ResolveSubmittedTextureRegion(
    const D3D11_TEXTURE2D_DESC& desc,
    const vr::VRTextureBounds_t* bounds,
    D3D11_BOX& region)
{
	if (desc.Width == 0 || desc.Height == 0)
		return false;

	float minU = 0.0f;
	float maxU = 1.0f;
	float minV = 0.0f;
	float maxV = 1.0f;
	if (bounds) {
		if (!std::isfinite(bounds->uMin) || !std::isfinite(bounds->uMax)
		    || !std::isfinite(bounds->vMin) || !std::isfinite(bounds->vMax)) {
			return false;
		}

		minU = std::clamp(std::min(bounds->uMin, bounds->uMax), 0.0f, 1.0f);
		maxU = std::clamp(std::max(bounds->uMin, bounds->uMax), 0.0f, 1.0f);
		minV = std::clamp(std::min(bounds->vMin, bounds->vMax), 0.0f, 1.0f);
		maxV = std::clamp(std::max(bounds->vMin, bounds->vMax), 0.0f, 1.0f);
	}

	// Match the normal submit copy's truncation policy. Computing the span
	// independently from the offset also keeps both halves of an odd-width
	// side-by-side texture the same size.
	auto toPixel = [](float normalized, uint32_t dimension) {
		return static_cast<uint32_t>(normalized * static_cast<float>(dimension));
	};

	const uint32_t regionWidth = toPixel(maxU - minU, desc.Width);
	const uint32_t regionHeight = toPixel(maxV - minV, desc.Height);
	region.left = toPixel(minU, desc.Width);
	region.top = toPixel(minV, desc.Height);
	region.right = std::min(desc.Width, region.left + regionWidth);
	region.bottom = std::min(desc.Height, region.top + regionHeight);
	region.front = 0;
	region.back = 1;
	return region.right > region.left && region.bottom > region.top;
}

// ============================================================================
// SKSE Render Target Bridge — shared memory for motion vectors + depth
// ============================================================================
#pragma pack(push, 1)
struct OCRenderTargetBridge {
	static constexpr uint32_t MAGIC = 0x56544F4D; // 'MOTV'
	static constexpr uint32_t VERSION = 3;

	uint32_t magic;
	uint32_t version;
	uint32_t byteSize;
	uint32_t publishSequence; // Odd = resource writer active, even = stable
	uint32_t status; // 0=not ready, 1=ready, 2=error
	uint32_t resourceReaders; // Pins published COM pointers through reader AddRef
	uint64_t resourceGeneration;
	uint32_t mvWidth;
	uint32_t mvHeight;
	uint32_t depthWidth;
	uint32_t depthHeight;

	uint64_t mvTexture; // ID3D11Texture2D*
	uint64_t mvSRV; // ID3D11ShaderResourceView*
	uint64_t mvUAV; // ID3D11UnorderedAccessView*

	uint64_t depthTexture; // ID3D11Texture2D*
	uint64_t depthSRV; // ID3D11ShaderResourceView*

	uint64_t d3dDevice; // ID3D11Device*
	uint64_t d3dContext; // ID3D11DeviceContext*

	// Camera data for locomotion-aware motion vectors (added v1.1)
	uint64_t worldToCamPtr; // float* → NiCamera::worldToCam[0][0] (row-major 4x4, 64 bytes)
	uint64_t playerPosPtr; // float* → PlayerCamera::pos.x (3 floats: x, y, z)
	uint64_t playerYawPtr; // float* → PlayerCamera::yaw (1 float, radians)
	uint8_t isMainMenu; // 1 = main menu active, 0 = gameplay
	uint8_t isLoadingScreen; // 1 = loading screen active, 0 = gameplay
	uint8_t _pad1[6]; // padding to align next uint64_t
	uint64_t viewFrustumPtr; // float* → NiFrustum (L,R,T,B,Near,Far + bool ortho)

	// RendererShadowState base address — compositor reads VP matrices at known offsets
	uint64_t rssBasePtr; // uintptr_t → BSGraphics::RendererShadowState singleton

	// Actor position for stick locomotion correction (moves only with stick, not head tracking)
	uint64_t actorPosPtr; // float* → PlayerCharacter::data.location.x (NiPoint3: x, y, z)
	uint64_t actorYawPtr; // float* → PlayerCharacter::data.angle.z (actor heading, radians)

	// Camera world position — includes actorPos + eye height + walk-cycle bob + HMD tracking
	uint64_t cameraPosPtr; // float* → NiCamera::world.translate.x (NiPoint3: x, y, z)

	// Actor MV data — pointers to NiAVObject root nodes for nearby actors.
	// OC reads world/previousWorld transforms directly via known offsets each frame.
	// NiAVObject offsets (VR): world.translate=+0xA0, previousWorld.translate=+0xD4,
	// worldBound.center=+0xE4, worldBound.radius=+0xF0
	static constexpr uint32_t MAX_ACTOR_MV = 32;
	uint32_t actorMvCount; // Number of valid entries
	uint32_t actorMvRefreshSeq; // Incremented on re-enumeration (SKSE writes)
	uint64_t actorMvRootPtrs[MAX_ACTOR_MV]; // NiAVObject* root node pointers
	uint32_t actorMvRequestRefresh; // OC sets to 1 to request SKSE re-enumerate
	uint32_t _padActorMv;

	// Stencil capture — R24G8_TYPELESS copy captured mid-frame by SKSE plugin's
	// ClearDepthStencilView hook (before the game clears stencil).
	uint64_t stencilCaptureTexture; // ID3D11Texture2D* (R24G8_TYPELESS, same size as depth)
	uint8_t stencilCapturedThisFrame; // 1 = valid capture for current frame
	uint8_t _padStencil[7];

	// Player first-person model — NiAVObject nodes for hand bounding sphere detection.
	uint64_t playerFirstPersonRootPtr; // NiAVObject* → player's 1st-person skeleton root
	uint64_t playerFPLeftHandPtr;      // NiAVObject* → left hand node
	uint64_t playerFPRightHandPtr;     // NiAVObject* → right hand node
	uint64_t playerFPWeaponPtr;        // NiAVObject* → weapon node

	// First-person render pass detection.
	uint8_t fpRenderFinished; // 1 = FP render done (set by hook, reset by compositor)
	uint8_t _padFPRender[7];
	uint64_t finishAccumulatingAddr; // BSShaderAccumulator::FinishAccumulating function address

	// Per-draw-call stencil injection — marks FP pixels with stencil=2
	uint8_t  fpStencilInjectionActive; // 1 = SetupGeometry hook is running, stencil=2 marks FP pixels
	uint8_t  fpStencilInjectNow;       // 1 = currently inside FP draw (set by SKSE, read by OC MinHook)
	uint8_t  _padFPStencil[6];
	uint32_t fpStencilDrawCount;       // Number of FP draw calls this frame (diagnostic)
	uint32_t fpStencilDrawCountTotal;  // Cumulative FP draws (diagnostic)

	// Player-mask texture and its independent producer/consumer lease.
	uint64_t preFPDepthTexture;        // ID3D11Texture2D* (R32_FLOAT, same size as scene depth)
	uint8_t  preFPDepthCaptured;       // 1 = valid capture for current frame
	uint8_t  _padPreFP[3];             // [0] = mask protocol; immutable after bridge publication
	uint32_t maskAccessGate;

	// FP geometry pointers — BSGeometry* addresses for positively-identified FP draws.
	// OC reads their worldBound LIVE at WarpFrame time (no stale data).
	uint64_t fpGeomPointers[16];       // Up to 16 BSGeometry* pointers
	uint32_t fpGeomCount;              // Number of valid pointers
	uint32_t maskFrameGeneration;
	uint32_t maskConflictSerial;
	uint32_t maskFrameConflictBaseline;

	// FP draw replay — pointer to heap-allocated FPReplayData (same process, read by OC).
	uint64_t fpReplayDataPtr;          // FPReplayData* (cast to uint64_t)

	// Menu state — DAPA suspends synthetic frames while a gameplay menu is open.
	uint8_t  isMenuOpen;               // 1 = a gameplay menu is open, 0 = gameplay
	uint8_t  isConsoleOpen;            // 1 = the game console menu is open (VR keyboard overlay sync)
	uint8_t  _padMenu[6];              // alignment

	// AFW render suppression control. OpenComposite publishes the authoritative
	// eye before returning from WaitGetPoses; OpenCompositeInput consumes it in
	// the game's stereo-instanced draw hook. Counters are diagnostics only.
	uint32_t afwControlSequence;
	uint32_t afwRenderSkipEnabled;
	uint32_t afwRenderEye;
	uint32_t afwStereoDrawsReduced; // Main-scene draws covered by single-eye viewport clipping.
};
#pragma pack(pop)
static_assert(sizeof(OCRenderTargetBridge) == 720);
static_assert(offsetof(OCRenderTargetBridge, publishSequence) % alignof(uint32_t) == 0);
static_assert(offsetof(OCRenderTargetBridge, resourceReaders) % alignof(uint32_t) == 0);
static_assert(offsetof(OCRenderTargetBridge, afwControlSequence) % alignof(uint32_t) == 0);
static_assert(offsetof(OCRenderTargetBridge, maskAccessGate) == 540);
static_assert(offsetof(OCRenderTargetBridge, maskFrameGeneration) == 676);
static_assert(offsetof(OCRenderTargetBridge, maskConflictSerial) == 680);
static_assert(offsetof(OCRenderTargetBridge, maskFrameConflictBaseline) == 684);

static PublishedBridge<OCRenderTargetBridge> s_pBridge;
static uint32_t s_dapaMaskCacheFrame = 0;
static uint32_t s_dapaMaskCacheConflicts = 0;

bool OCBridge_DapaMaskCacheValid()
{
	// Revalidate immediately before claiming a synthetic slot. A producer may
	// have reported a missed draw after the right-eye copy finished.
	DapaMaskBridge::Access<OCRenderTargetBridge> mask(
	    s_pBridge.Get(), DapaMaskBridge::AccessMode::Read);
	return mask.Clean() && mask.Frame() == s_dapaMaskCacheFrame &&
	    mask.ConflictSerial() == s_dapaMaskCacheConflicts;
}

static void OpenRenderTargetBridge();

// Real console state from the SKSE MenuOpenCloseEvent, via the bridge.
// Used by VRKeyboard to keep its console overlay in lockstep with the game
// instead of blind-toggling on tilde. Returns -1 when no bridge (non-Skyrim
// or plugin not connected yet) so the keyboard can fall back to its toggle.
// Deliberately does NOT require status == 1: that flag gates render-target
// readiness (motion vectors etc.), which has nothing to do with menu state.
int OCBridge_ConsoleState()
{
	OpenRenderTargetBridge(); // self-throttled; connects even when MV/FSR paths never ran
	if (!s_pBridge)
		return -1;
	return s_pBridge->isConsoleOpen ? 1 : 0;
}

// Read-only menu signal from the same bridge CSX/ASW already share. VRS uses
// it only as a safety gate: menus render at full shading rate. No bridge image,
// dimension, renderScale, depth, or motion-vector field is read or modified.
static bool OCBridge_CachedFoveationMenuPaused()
{
	// The view lives for the runtime's lifetime. Draw hooks only read the
	// published flags; never open a mapping or query the game from a draw.
	const auto* bridge = s_pBridge.Get();
	return bridge && (bridge->isMenuOpen || bridge->isMainMenu ||
	    bridge->isLoadingScreen || bridge->isConsoleOpen);
}

static int OCBridge_MenuState()
{
	OpenRenderTargetBridge();
	if (!s_pBridge)
		return -1;
	return OCBridge_CachedFoveationMenuPaused() ? 1 : 0;
}

bool OCBridge_DapaMenuPaused()
{
	OpenRenderTargetBridge();
	return s_menuLayerFrameActive.load(std::memory_order_acquire) ||
	    (s_pBridge && (s_pBridge->isMenuOpen != 0 ||
	    s_pBridge->isLoadingScreen != 0 || s_pBridge->isMainMenu != 0));
}

// Input eligibility is independent of render-resource readiness. Unknown menu
// state must not be treated as permission to synthesize locomotion.
int OCBridge_LocomotionState()
{
	OpenRenderTargetBridge();
	if (!s_pBridge) return -1;
	return s_pBridge->isMenuOpen || s_pBridge->isMainMenu ||
	    s_pBridge->isLoadingScreen || s_pBridge->isConsoleOpen ? 1 : 0;
}
static void OpenRenderTargetBridge()
{
	s_pBridge.Connect([]() -> OCRenderTargetBridge* {
		const HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE,
		    L"Local\\OpenCompositeRenderTargets");
		if (!mapping) return nullptr;

		auto* view = static_cast<OCRenderTargetBridge*>(
		    MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(OCRenderTargetBridge)));
		if (!view) {
			CloseHandle(mapping);
			return nullptr;
		}

		// The writer can still be initializing its header when the named mapping
		// first appears. Keep this view private until validation is complete.
		// Resource fields retain the existing v2 publish protocol below.
		if (view->magic != OCRenderTargetBridge::MAGIC ||
		    view->version != OCRenderTargetBridge::VERSION ||
		    view->byteSize < sizeof(OCRenderTargetBridge)) {
			OOVR_LOG("RT Bridge: Invalid magic/version/size — shared memory not ready or incompatible SKSE plugin");
			UnmapViewOfFile(view);
			CloseHandle(mapping);
			return nullptr;
		}

		// The mapped view retains the mapping object after its handle closes.
		// Keep the successful view alive for every input/render reader.
		CloseHandle(mapping);
		OOVR_LOG("RT Bridge: Connected to SKSE shared memory");
		return view;
	});
}

static uint32_t s_afwMaskNativeEyeBits = 0;
static uint32_t s_afwMaskControlSequence = 0;
static uint32_t s_materialOracleSequence = 0;
static bool s_materialOracleFrame = false;
static bool s_nativeMaterialActive = false;
static bool s_nativeHandsVisible = false;
static bool s_afwPlayerScopeOnly = false;
static uint32_t s_nativeMaterialSequence = 0;
static afw_native_shadow::Reader s_nativeShadowReader;
static afw_material::SubmitFn s_materialOracleSubmit = nullptr;
static afw_menu_boundary::ActiveFn s_menuBoundaryActive = nullptr;
static afw_menu_boundary::SubmitFn s_menuBoundarySubmit = nullptr;
static afw_menu_boundary::OutputFn s_menuBoundaryOutput = nullptr;
static bool s_nativeRuntimeActive = false;
static bool s_nativeRuntimeRequalify = false;
static bool s_nativeRuntimeDomainTracked = false;
static uint32_t s_nativeRuntimePreviousSequence = 0;
static afw_native_runtime::ResourceDomain s_nativeRuntimeDomain;
static afw_native_runtime::HistoryKey s_nativeHistoryKey;
static bool s_nativeHistoryFrameRejected = false;
static afw_depth_provenance::Capture s_depthProvenanceCapture;
static ID3D11DeviceContext* s_depthProvenanceContext = nullptr;
static uint32_t s_depthProvenanceSequence = 0;
static void UpdateAFWDepthProvenanceControl(bool eligible, uint32_t sequence, unsigned worldEye);
static void UpdateAFWNativeRuntimeControl(bool safeToSkip, uint32_t sequence,
    uint32_t sourceEye, bool diagnosticControlReady, uint32_t menuRecovery=0);

static afw_ui::Layers s_uiLayers;
// Native-reference capture has its own layer ownership and no skip permission.
static afw_ui::Layers s_sourceInputLayers;
// Independent observation cache: never changes AFW's ownership/history domain.
static afw_ui::Layers s_peripheralInputLayers;
static bool NativePeripheralTemporalRequested() {
    return (oovr_global_configuration.DlssEnabled()||oovr_global_configuration.DlaaEnabled()) &&
        oovr_global_configuration.DlssFoveated()&&oovr_global_configuration.DlssFoveatedPeripheralTemporal()&&
        !oovr_global_configuration.AFWEnabled()&&!oovr_global_configuration.ASWEnabled();
}
static bool FinishedEyeLiveRequested() {
	static const bool requested=[] {
		wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);
		std::error_code error;
		return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeWorld.request",error);
	}();
	return requested;
}
static bool s_finishedEyeLiveDone=false;
static bool FinishedEyeCompareRequested(){
    static const bool requested=[]{wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
        return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeCompare.request",error)&&!error;}();
    return FinishedEyeLiveRequested()&&requested;
}
static afw_finished_compare::Schedule s_finishedCompare;
static bool RenderOnlyRequested(){
    static const bool requested=[]{wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
        return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeRenderOnly.request",error)&&!error;}();
    return FinishedEyeLiveRequested()&&requested;
}
static afw_render_only::Schedule s_renderOnlySchedule;
static afw_render_only::Partner s_renderOnlyPartner;
static bool s_renderOnlyReady=false,s_renderOnlyFailed=false,s_renderOnlyTimingBegan=false,s_renderOnlyPairSelected=false;
static uint32_t s_renderOnlySequence=0;static uint64_t s_renderOnlyGeneration=0;
static afw_render_only::Mode s_renderOnlyMode=afw_render_only::Mode::Native;
static bool RenderOnlyEligible(){return s_renderOnlyReady&&!s_renderOnlyFailed&&s_pBridge&&s_pBridge->status==1&&
    !s_pBridge->isMainMenu&&!s_pBridge->isLoadingScreen&&!s_pBridge->isMenuOpen;}
static bool PostAuditRequested(){
    static const bool requested=[]{wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
        return std::filesystem::exists(std::filesystem::path(exe).parent_path()/afw_post_audit::Request,error)&&!error;}();
    return RenderOnlyRequested()&&requested;
}
static std::array<uint32_t,128> s_postAuditExcluded{};static uint32_t s_postAuditExcludedCount=0;
static bool PostAuditExcluded(uint32_t sequence){
    for(uint32_t i=0;i<s_postAuditExcludedCount;++i)if(s_postAuditExcluded[i]==sequence)return true;
    return false;
}
extern "C" __declspec(dllexport) bool __cdecl OCUAFWPostAuditQueryV1(
    ID3D11DeviceContext* context,afw_post_audit::State* state,bool exclude){
    using namespace afw_post_audit;
    if(!PostAuditRequested()||!context||!state||state->size!=sizeof(State)||state->version!=1)return false;
    *state={};state->complete=s_renderOnlySchedule.Complete();
    state->phase=s_renderOnlySchedule.Phase();state->mode=uint32_t(s_renderOnlySchedule.Current());
    state->ordinal=s_renderOnlySchedule.Frames()%512+1;
    if(state->complete)return true;
    if(!RenderOnlyEligible()||!s_renderOnlyTimingBegan||!s_pBridge||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
    state->sequence=s_pBridge->afwControlSequence;state->eye=state->sequence&1u;
    if(!state->sequence||!Wants(state->ordinal))return false;
    if(exclude&&!PostAuditExcluded(state->sequence)){
        if(s_postAuditExcludedCount==s_postAuditExcluded.size())return false;
        s_postAuditExcluded[s_postAuditExcludedCount++]=state->sequence;
        OOVR_LOGF("AFW PostExclude V123 seq=%u phase=%u mode=%u ordinal=%u eye=%u",state->sequence,state->phase,state->mode,state->ordinal,state->eye);
    }
    return true;
}
static void EndPostAudit(){
    if(!PostAuditRequested())return;
    static afw_post_audit::EndFn end=nullptr;
    if(!end)if(auto m=GetModuleHandleW(L"OpenCompositeInput.dll"))end=reinterpret_cast<afw_post_audit::EndFn>(GetProcAddress(m,afw_post_audit::EndExport));
    if(end)end();
}
static bool FinishedEyeLiveActive(){return FinishedEyeLiveRequested()&&!s_finishedEyeLiveDone&&
    (!FinishedEyeCompareRequested()||s_finishedCompare.CurrentAFW())&&
    (!RenderOnlyRequested()||(!s_renderOnlyFailed&&!s_renderOnlySchedule.Complete()&&s_renderOnlySchedule.Current()!=afw_render_only::Mode::Native));}
static bool FinishedEyeMonoPlayerRequested(){
	static const bool requested=[] {wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
		return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeMonoPlayer.request",error);}();
	return FinishedEyeLiveRequested()&&requested;
}
static bool FinishedEyeMonoDepthRequested(){
	static const bool requested=[] {wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
		return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeMonoDepth.request",error);}();
	return FinishedEyeMonoPlayerRequested()&&requested;
}
static bool FinishedEyeEngineRequested(){
    static const bool requested=[] {wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
        return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeEngine.request",error)&&!error;}();
    return FinishedEyeMonoDepthRequested()&&requested;
}
static bool FinishedEyePresentRequested(){
    static const bool requested=[] {wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
        return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyePresent.request",error)&&!error;}();
    return FinishedEyeEngineRequested()&&requested;
}
static afw_finished_present::Pair s_finishedPresentation;
static uint32_t s_finishedPresentedFrames=0,s_finishedPresentedEyes[2]{},s_finishedPresentedResets=0,s_finishedPresentedPostReset=0;
static std::unique_ptr<afw_source_canvas::Capture> s_sourceCanvasRecorder;
static bool s_uiHistoryMode=false;
static uint32_t s_uiDrawsAtControl=0;
static ID3D11DeviceContext* s_uiProducerContext=nullptr;
static uint32_t s_uiProducerSequence=0;
static bool s_uiProducerBound=false;
static std::atomic<uint32_t> s_uiGrantSequence{UINT32_MAX};
static bool AFWNativeRuntimeConfiguration();
static bool AFWJournalOnly()
{
	static afw_ui::JournalFn journal=nullptr;
	if(!journal)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))
		journal=reinterpret_cast<afw_ui::JournalFn>(GetProcAddress(module,afw_ui::JournalExport));
	return journal && journal();
}
extern "C" __declspec(dllexport) bool __cdecl OCUAFWUILayerMenuPermissionV1(uint32_t sequence)
{
	return sequence!=UINT32_MAX && s_uiGrantSequence.load(std::memory_order_acquire)==sequence && AFWJournalOnly();
}
static bool AFWMenuBlocksWorld()
{
	return !s_pBridge || (s_pBridge->isMenuOpen && !OCUAFWUILayerMenuPermissionV1(s_pBridge->afwControlSequence));
}
static bool NativeReferenceRequested(){
    static const bool requested=[] {wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
        return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"NativeFrameTiming.request",error)&&!error;}();
    return requested;
}
static afw_native_reference::Schedule s_nativeReferenceSchedule;
static bool s_nativeReferenceReady=false,s_nativeReferenceFailed=false;
static bool NativeReferenceEligible(){return s_nativeReferenceReady&&!s_nativeReferenceFailed&&s_pBridge&&s_pBridge->status==1&&
    !s_pBridge->isMainMenu&&!s_pBridge->isLoadingScreen&&!s_pBridge->isMenuOpen;}
static bool FinishedFrameTimingRequested(){
    static const bool requested=[] {wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::error_code error;
        return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"FinishedEyeTiming.request",error)&&!error;}();
    return (FinishedEyePresentRequested()||NativeReferenceRequested()||RenderOnlyRequested())&&requested;
}
static afw_finished_timing::Timer s_finishedFrameTiming;
static bool s_finishedNativeTimingObserved=false;
extern "C" __declspec(dllexport) bool __cdecl OCUAFWFinishedFrameTimingV1(
    afw_finished_timing::Op operation,ID3D11DeviceContext* context,uint32_t sequence,uint32_t eye){
    if(!FinishedFrameTimingRequested())return false;
    using namespace afw_finished_timing;
    if(operation==Op::Begin){
        s_finishedFrameTiming.Poll([](const Timer::Result& r){
            if(RenderOnlyRequested()){
                OOVR_LOGF("AFW RenderTiming V122 sample seq=%u mode=%s phase=%u ordinal=%u valid=%u disjoint=%u markers=%u reason=%u engineMs=%.6f boundaryCopiesMs=%.6f reconstructionMs=%.6f uploadsMs=%.6f totalMs=%.6f reference=ordinary_native settle=%u postAudit=%u",
                    r.sequence,afw_render_only::Name(afw_render_only::Schedule::At(r.phase)),r.phase,r.ordinal,unsigned(r.valid),unsigned(r.disjoint),r.bits,r.reason,
                    r.engine,r.boundaryCopies,r.reconstruction,r.uploads,r.total,unsigned(r.ordinal<=120),unsigned(PostAuditExcluded(r.sequence)));return;
            }
            if(NativeReferenceRequested()){
                OOVR_LOGF("AFW NativeTiming V119 sample seq=%u mode=ordinary_native phase=%u ordinal=%u valid=%u disjoint=%u markers=%u reason=%u engineMs=%.6f boundaryCopiesMs=%.6f reconstructionMs=%.6f uploadsMs=%.6f totalMs=%.6f reference=ordinary_native settle=%u",
                    r.sequence,r.phase,r.ordinal,unsigned(r.valid),unsigned(r.disjoint),r.bits,r.reason,
                    r.engine,r.boundaryCopies,r.reconstruction,r.uploads,r.total,unsigned(r.ordinal<=120));
                return;
            }
            OOVR_LOGF("AFW FinishedTiming V118 sample seq=%u mode=%s phase=%u ordinal=%u valid=%u disjoint=%u markers=%u reason=%u engineMs=%.6f boundaryCopiesMs=%.6f reconstructionMs=%.6f uploadsMs=%.6f totalMs=%.6f reference=overscan_canvas settle=%u",
                r.sequence,r.mode==1?"finished_afw":"canvas_native",r.phase,r.ordinal,unsigned(r.valid),unsigned(r.disjoint),r.bits,r.reason,
                r.engine,r.boundaryCopies,r.reconstruction,r.uploads,r.total,unsigned(r.ordinal<=120));
        });
        if(RenderOnlyRequested()){
            s_renderOnlyTimingBegan=false;
            if(!RenderOnlyEligible()||s_renderOnlySchedule.Complete()){s_finishedFrameTiming.Mark(Op::Cancel,context);return false;}
            s_renderOnlyTimingBegan=s_finishedFrameTiming.Begin(context,s_renderOnlySchedule.Current()!=afw_render_only::Mode::Native?1:0,s_renderOnlySchedule.Phase());
            return s_renderOnlyTimingBegan;
        }
        if(NativeReferenceRequested()){
            if(!NativeReferenceEligible()||s_nativeReferenceSchedule.Complete()){s_finishedFrameTiming.Mark(Op::Cancel,context);return false;}
            const bool began=s_finishedFrameTiming.Begin(context,0,s_nativeReferenceSchedule.Phase());
            if(began)s_finishedNativeTimingObserved=true;
            return began;
        }
        const auto canvas=afw_source_canvas::Snapshot();
        const bool eligible=s_pBridge&&canvas.ready&&!s_pBridge->isMainMenu&&!s_pBridge->isLoadingScreen&&!s_pBridge->isMenuOpen;
        if(!eligible||s_finishedEyeLiveDone||(FinishedEyeCompareRequested()&&s_finishedCompare.Complete())){s_finishedFrameTiming.Mark(Op::Cancel,context);return false;}
        const bool afw=FinishedEyeLiveActive();
        const bool began=s_finishedFrameTiming.Begin(context,afw?1:0,FinishedEyeCompareRequested()?s_finishedCompare.Phase():0);
        if(began&&!afw)s_finishedNativeTimingObserved=true;
        return began;
    }
    if(RenderOnlyRequested()&&operation==Op::Cancel)s_renderOnlyTimingBegan=false;
    const bool marked=s_finishedFrameTiming.Mark(operation,context,sequence,eye);
    if(RenderOnlyRequested()&&operation==Op::Upload)s_renderOnlySchedule.Upload(sequence,eye);
    if(NativeReferenceRequested()&&operation==Op::Upload){
        const auto phase=s_nativeReferenceSchedule.Phase();
        if(s_nativeReferenceSchedule.Upload(sequence,eye,NativeReferenceEligible()&&s_finishedNativeTimingObserved)&&
            s_nativeReferenceSchedule.Phase()!=phase)
            OOVR_LOGF("AFW NativeCompare V119 phase=%u frames=%u mode=ordinary_native block=512 settle=120 reference=ordinary_native completed=%u",
                s_nativeReferenceSchedule.Phase(),s_nativeReferenceSchedule.Frames(),unsigned(s_nativeReferenceSchedule.Complete()));
    }
    return marked;
}
extern "C" __declspec(dllexport) bool __cdecl OCUAFWUIStereoProducerV1(ID3D11DeviceContext* context,uint32_t sequence)
{
	return s_uiProducerBound && context==s_uiProducerContext && sequence==s_uiProducerSequence &&
	    s_uiGrantSequence.load(std::memory_order_acquire)==sequence;
}
extern "C" __declspec(dllexport) void __cdecl OCUAFWUILayerBoundaryV1(
    ID3D11DeviceContext* context,uint32_t sequence,uint64_t depth,bool before)
{
    if(NativePeripheralTemporalRequested()&&s_pBridge&&sequence==s_pBridge->afwControlSequence) {
        static bool boundaryValid=false;
        if(before)boundaryValid=s_peripheralInputLayers.BeforeNative(context,sequence,depth);
        else if(boundaryValid){s_peripheralInputLayers.After(context,sequence);boundaryValid=false;}
    }
	if(oovr_global_configuration.AFWSourceInputsTest() && s_pBridge && sequence==s_pBridge->afwControlSequence &&
	    ((FinishedEyeLiveActive()&&!s_pBridge->isMenuOpen) ||
	    (s_sourceCanvasRecorder && s_sourceCanvasRecorder->NeedsBoundary(GetTickCount64()) &&
	    bool(s_pBridge->isMenuOpen)==(s_sourceCanvasRecorder->Bursts()==2)))) {
		if(before){
			// Completed presentation consumes only this frame's physical world
            // eye and the other eye's UI. Ordinary captures retain both planes.
            const unsigned sourceEye=FinishedEyePresentRequested()&&FinishedEyeLiveActive()?sequence&1u:2u;
            OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::WorldCopyBegin,context,sequence,0);
            const bool valid=s_sourceInputLayers.Before(context,sequence,depth,false,false,sourceEye);
            OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::WorldCopyEnd,context,sequence,0);
			static std::string last;
			const std::string state=valid?"ready":s_sourceInputLayers.Failure();
			if(state!=last){last=state;OOVR_LOGF("AFW Inputs V98 R2: source world/UI boundary seq=%u state=%s",sequence,state.c_str());}
		}
		else {
            OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::UICopyBegin,context,sequence,0);
            s_sourceInputLayers.After(context,sequence);
            OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::UICopyEnd,context,sequence,0);
        }
	}
	if(!AFWNativeRuntimeConfiguration() || !s_pBridge || sequence!=s_pBridge->afwControlSequence)return;
	if(before) {
		const bool valid=s_uiLayers.Before(context,sequence,depth,s_pBridge->isMenuOpen!=0&&!afw_runtime::Open(),
		    !afw_runtime::copiedWorldBenchmarkOverride.load());
		static std::string last;
		if(!valid && last!=s_uiLayers.Failure()) {
			last=s_uiLayers.Failure();OOVR_LOGF("AFW UI layer v29: boundary rejected seq=%u reason=%s",sequence,last.c_str());
		}
	} else s_uiLayers.After(context,sequence);
}
bool OCBridge_CompositeAFWUI(ID3D11DeviceContext* context)
{
	afw_runtime::Scope timing(afw_runtime::UI);
	if(!s_uiHistoryMode)return true;
	if(!s_pBridge || !g_aswProvider || !s_uiLayers.Submitted(s_pBridge->afwControlSequence))return false;
	const bool result=g_aswProvider->CompositeCurrentUI(context,s_uiLayers.UI(),s_pBridge->isMenuOpen!=0&&!afw_runtime::Open());
	if(result)g_aswProvider->ObserveCurrentUIOutput(context,s_pBridge->afwControlSequence,s_menuBoundaryOutput);
	static uint32_t menuFrames=0;
	if(s_pBridge->isMenuOpen && (++menuFrames%120u)==1u)
		OOVR_LOGF("AFW UI layer v29: seq=%u journal=%d composed=%d skip=%u reducedDrawsThisFrame=%u copySamples=%u copyMeanMs=%.4f bytes=%llu",
		    s_pBridge->afwControlSequence,AFWJournalOnly(),result,s_pBridge->afwRenderSkipEnabled,
		    s_pBridge->afwStereoDrawsReduced-s_uiDrawsAtControl,s_uiLayers.timingSamples,
		    s_uiLayers.timingSamples?s_uiLayers.copyMs/s_uiLayers.timingSamples:0.0,
		    static_cast<unsigned long long>(s_uiLayers.copiedBytes));
	return result;
}

bool OCBridge_IsAFWMenuOpen()
{
	OpenRenderTargetBridge();
	return !s_pBridge || (s_pBridge->isMenuOpen && !(AFWJournalOnly() &&
	    (s_uiLayers.Ready(s_pBridge->afwControlSequence) || OCUAFWUILayerMenuPermissionV1(s_pBridge->afwControlSequence))));
}

bool OCBridge_ReadAFWRenderControl(uint32_t& sequence,uint32_t& eye)
{
    if(!s_pBridge||s_pBridge->status!=1||!s_pBridge->afwRenderSkipEnabled||s_pBridge->afwRenderEye>1||
        s_pBridge->isMainMenu||s_pBridge->isLoadingScreen)return false;
    sequence=s_pBridge->afwControlSequence;eye=s_pBridge->afwRenderEye;return true;
}
bool OCBridge_ReadBenchmarkFrame(uint32_t& sequence,bool native)
{
    if(!s_pBridge||s_pBridge->status!=1||bool(s_pBridge->afwRenderSkipEnabled)==native||
        s_pBridge->isMainMenu||s_pBridge->isLoadingScreen||s_pBridge->isMenuOpen)return false;
    sequence=s_pBridge->afwControlSequence;return sequence!=0;
}
void OCBridge_SetAFWRenderControl(bool enabled, uint32_t renderEye, uint32_t menuRecovery)
{
	OpenRenderTargetBridge();
	if (!s_pBridge) {
		s_nativeMaterialActive = s_nativeHandsVisible = false;
		s_uiGrantSequence.store(UINT32_MAX,std::memory_order_release);
		UpdateAFWNativeRuntimeControl(false, 0, 0, false);
		return;
	}

	s_uiDrawsAtControl=s_pBridge->afwStereoDrawsReduced;
	const bool uiReady=AFWNativeRuntimeConfiguration() && s_uiLayers.Ready(s_pBridge->afwControlSequence);
	const bool uiModeChanged=uiReady!=s_uiHistoryMode;
	if(uiModeChanged) {
		s_uiHistoryMode=uiReady;
		if(g_aswProvider)g_aswProvider->InvalidateCachedFrame();
		OOVR_LOGF("AFW UI layer v29: history domain preUI=%d; rebuilding complete native pair before skipping",uiReady);
	}
	s_uiGrantSequence.store(uiReady ? s_pBridge->afwControlSequence+1u : UINT32_MAX,std::memory_order_release);
	const bool menuBlocks=s_pBridge->isMenuOpen && !(uiReady && AFWJournalOnly());
	bool safeToSkip = enabled && !uiModeChanged && renderEye < 2
	    && !s_pBridge->isMainMenu
	    && !s_pBridge->isLoadingScreen
	    && !menuBlocks;

	// Optional diagnostics only. At most two isolated native stereo reference
	// frames per process, never a persistent full-world rendering workaround.
	static afw_material::ControlFn materialControl = nullptr;
	static uint32_t materialRetries = 0;
	static afw_material::OverrideBudget materialBudget;
	if (!materialControl && (materialRetries++ % 180u) == 0) {
		if (auto module = GetModuleHandleW(L"OpenCompositeInput.dll")) {
			materialControl = reinterpret_cast<afw_material::ControlFn>(GetProcAddress(module,afw_material::ControlExport));
			s_materialOracleSubmit = reinterpret_cast<afw_material::SubmitFn>(GetProcAddress(module,afw_material::SubmitExport));
			s_menuBoundaryActive = reinterpret_cast<afw_menu_boundary::ActiveFn>(GetProcAddress(module,afw_menu_boundary::ActiveExport));
			s_menuBoundarySubmit = reinterpret_cast<afw_menu_boundary::SubmitFn>(GetProcAddress(module,afw_menu_boundary::SubmitExport));
			s_menuBoundaryOutput = reinterpret_cast<afw_menu_boundary::OutputFn>(GetProcAddress(module,afw_menu_boundary::OutputExport));
		}
	}
	s_materialOracleFrame = false;
	s_nativeMaterialActive = false;
	s_nativeHandsVisible = false;
	if (materialControl && s_materialOracleSubmit) {
		afw_material::ControlV1 request;
		request.sequence=s_pBridge->afwControlSequence+1u;
		request.sourceEye=renderEye<2?renderEye:0;
		request.eligible=safeToSkip && s_pBridge->status==1 && oovr_global_configuration.AFWEnabled()
		    && oovr_global_configuration.AFWRenderSkip() && oovr_global_configuration.AFWNativeSceneDepth()
		    && !oovr_global_configuration.ASWCaptureEnabled() && !oovr_global_configuration.DlssEnabled()
		    && !oovr_global_configuration.DlaaEnabled() && !oovr_global_configuration.FsrEnabled()
		    && !oovr_global_configuration.FsrNativeAA();
		const auto reply=materialControl(&request);
		static afw_material::MaterialLeaseBudget materialLease;
		if (materialLease.Accept(request,reply,GetTickCount64())) {
			s_nativeMaterialActive=true; s_nativeMaterialSequence=request.sequence;
			s_nativeHandsVisible=reply==afw_material::NativeHandsVisible;
			if (reply==afw_material::NativeMaterialCapture) {
				s_materialOracleFrame=true; s_materialOracleSequence=request.sequence;
				OOVR_LOGF("AFW NativeMaterial: candidate capture seq=%u worldEye=%u; world color skipping remains active; NOT native goal",request.sequence,request.sourceEye);
			}
		}
		if (materialBudget.Accept(request,reply)) {
			safeToSkip=false; s_materialOracleFrame=true; s_materialOracleSequence=request.sequence;
			OOVR_LOGF("AFW MaterialOracle: native stereo reference %u/2 seq=%u",materialBudget.used,request.sequence);
		}
	}

	// Diagnostics initialize their opt-in marker state first and keep priority.
	// Persistent grants use a distinct reply/ABI and never consume timed budgets.
	UpdateAFWNativeRuntimeControl(safeToSkip, s_pBridge->afwControlSequence + 1u,
	    renderEye < 2 ? renderEye : 0, materialControl && s_materialOracleSubmit, menuRecovery);
	if (!s_nativeMaterialActive) s_nativeShadowReader.Reset();

	// Separate semantic collection from raster suppression. A capture/recovery
	// frame renders both eyes, but must not disable or relabel their ownership.
	static afw_player::PlayerFrameControlV1 playerControl = nullptr;
	static afw_player::PlayerMaskPolicyV1 playerPolicy = nullptr;
	static uint32_t playerControlRetries = 0;
	if (!playerControl && (playerControlRetries++ % 180u) == 0) {
		if (auto module = GetModuleHandleW(L"OpenCompositeInput.dll"))
			playerControl = reinterpret_cast<afw_player::PlayerFrameControlV1>(
			    GetProcAddress(module, afw_player::FrameControlExportName));
		if (playerControl) OOVR_LOG("AFW PlayerCapture v1: connected explicit native-eye collection control");
	}
	afw_player::FrameControlV1 control;
	control.sequence = s_pBridge->afwControlSequence + 1u;
	const bool sourceInputCapture=oovr_global_configuration.AFWSourceInputsTest() &&
	    (FinishedEyeLiveRequested()?FinishedEyeLiveActive():
	    (!s_sourceCanvasRecorder || (!s_sourceCanvasRecorder->Complete()&&!s_sourceCanvasRecorder->Stopped())));
	const bool renderOnlyCollection=RenderOnlyRequested()&&!s_renderOnlyFailed&&!s_renderOnlySchedule.Complete()&&s_renderOnlySchedule.Current()!=afw_render_only::Mode::Native;
	const bool collectPlayer = (oovr_global_configuration.AFWEnabled() || sourceInputCapture || renderOnlyCollection || NativePeripheralTemporalRequested()) && s_pBridge->status == 1
	    && !s_pBridge->isMainMenu && !s_pBridge->isLoadingScreen && !menuBlocks;
	if (!playerPolicy) if (auto module = GetModuleHandleW(L"OpenCompositeInput.dll"))
		playerPolicy = reinterpret_cast<afw_player::PlayerMaskPolicyV1>(GetProcAddress(module, afw_player::MaskPolicyExportName));
	afw_player::MaskPolicyV1 policy;
	policy.sequence = control.sequence;
	policy.scopeOnly = renderOnlyCollection || (collectPlayer && s_nativeRuntimeActive && s_nativeHandsVisible
	    && s_nativeMaterialSequence == control.sequence && !s_materialOracleFrame
	    && !(g_aswProvider && g_aswProvider->NativeCaptureArmed())
	    && !(s_menuBoundaryActive && s_menuBoundaryActive(control.sequence)));
	s_afwPlayerScopeOnly = playerPolicy && playerPolicy(&policy) == S_OK && policy.scopeOnly;
	control.nativeEyeBits = collectPlayer ? (renderOnlyCollection?(1u << (control.sequence&1u)):(safeToSkip ? (1u << renderEye) : 3u)) : 0u;
	const bool playerControlOK = playerControl && playerControl(&control) == S_OK;
	s_afwMaskNativeEyeBits = playerControlOK ? control.nativeEyeBits : (safeToSkip ? (1u << renderEye) : 0u);
	s_afwMaskControlSequence = control.sequence;
	// Log collection-mode changes, not the alternating native-eye parity.
	const uint32_t collectionMode = s_afwMaskNativeEyeBits == 3u ? 2u : (s_afwMaskNativeEyeBits ? 1u : 0u);
	static uint32_t lastCollectionMode = ~0u;
	if (collectionMode != lastCollectionMode) {
		OOVR_LOGF("AFW PlayerCapture v1: seq=%u nativeEyeBits=%u explicitControl=%d rasterSkip=%d",
		    control.sequence, s_afwMaskNativeEyeBits, playerControlOK ? 1 : 0, safeToSkip ? 1 : 0);
		lastCollectionMode = collectionMode;
	}

	// Publish the payload first and the sequence last. Both DLLs execute inside
	// SkyrimVR.exe and these fields are naturally aligned despite the packed ABI.
	InterlockedExchange(
	    reinterpret_cast<volatile LONG*>(&s_pBridge->afwRenderEye),
	    static_cast<LONG>(renderEye < 2 ? renderEye : 0));
	InterlockedExchange(
	    reinterpret_cast<volatile LONG*>(&s_pBridge->afwRenderSkipEnabled),
	    safeToSkip ? 1 : 0);
	const LONG sequence = InterlockedIncrement(
	    reinterpret_cast<volatile LONG*>(&s_pBridge->afwControlSequence));

	// Passive observation only, after normal render policy has been published.
	UpdateAFWDepthProvenanceControl(safeToSkip && s_nativeRuntimeActive && s_nativeHandsVisible,
	    static_cast<uint32_t>(sequence), renderEye < 2 ? renderEye : 0);

	static bool s_initialized = false;
	static bool s_lastEnabled = false;
	static uint32_t s_lastReducedDraws = 0;
	static int s_logCount = 0;
	const uint32_t reducedDraws = s_pBridge->afwStereoDrawsReduced;
	const bool stateChanged = !s_initialized || safeToSkip != s_lastEnabled;
	const bool beganReducing = reducedDraws > 0 && s_lastReducedDraws == 0;
	const bool periodic = safeToSkip && (static_cast<uint32_t>(sequence) % 300u) == 0;
	if ((s_logCount < 16 && (stateChanged || beganReducing)) || periodic) {
		OOVR_LOGF("AFW EyeSkip: control seq=%ld enabled=%d renderEye=%u reducedDraws=%u",
		    sequence, safeToSkip ? 1 : 0, renderEye,
		    reducedDraws);
		++s_logCount;
	}
	s_initialized = true;
	s_lastEnabled = safeToSkip;
	s_lastReducedDraws = reducedDraws;
}

struct OCBridgeResourceSnapshot {
	uint32_t status = 0;
	uint64_t generation = 0;
	uint32_t mvWidth = 0;
	uint32_t mvHeight = 0;
	uint32_t depthWidth = 0;
	uint32_t depthHeight = 0;
	ID3D11Texture2D* mvTexture = nullptr;
	ID3D11ShaderResourceView* mvSRV = nullptr;
	ID3D11UnorderedAccessView* mvUAV = nullptr;
	ID3D11Texture2D* depthTexture = nullptr;
	ID3D11ShaderResourceView* depthSRV = nullptr;
	ID3D11Device* d3dDevice = nullptr;
	ID3D11DeviceContext* d3dContext = nullptr;

	OCBridgeResourceSnapshot() = default;
	OCBridgeResourceSnapshot(const OCBridgeResourceSnapshot&) = delete;
	OCBridgeResourceSnapshot& operator=(const OCBridgeResourceSnapshot&) = delete;

	~OCBridgeResourceSnapshot()
	{
		Reset();
	}

	void Reset()
	{
		if (mvUAV)
			mvUAV->Release();
		if (mvSRV)
			mvSRV->Release();
		if (depthSRV)
			depthSRV->Release();
		if (mvTexture)
			mvTexture->Release();
		if (depthTexture)
			depthTexture->Release();
		if (d3dContext)
			d3dContext->Release();
		if (d3dDevice)
			d3dDevice->Release();

		status = 0;
		generation = 0;
		mvWidth = 0;
		mvHeight = 0;
		depthWidth = 0;
		depthHeight = 0;
		mvTexture = nullptr;
		mvSRV = nullptr;
		mvUAV = nullptr;
		depthTexture = nullptr;
		depthSRV = nullptr;
		d3dDevice = nullptr;
		d3dContext = nullptr;
	}

	bool Ready() const
	{
		return status == 1 &&
		       mvTexture &&
		       d3dDevice &&
		       d3dContext &&
		       mvWidth != 0 &&
		       mvHeight != 0 &&
		       (!depthTexture || (depthWidth != 0 && depthHeight != 0));
	}
};

static thread_local const OCBridgeResourceSnapshot* s_scopedBridgeResourceSnapshot = nullptr;

class ScopedBridgeResourceSnapshot
{
public:
	explicit ScopedBridgeResourceSnapshot(const OCBridgeResourceSnapshot* snapshot) :
		previous(s_scopedBridgeResourceSnapshot)
	{
		// Deliberately scope an empty snapshot after acquisition failure. Nested
		// calls must not acquire a newer generation halfway through one eye submit.
		s_scopedBridgeResourceSnapshot = snapshot;
	}

	~ScopedBridgeResourceSnapshot()
	{
		s_scopedBridgeResourceSnapshot = previous;
	}

	ScopedBridgeResourceSnapshot(const ScopedBridgeResourceSnapshot&) = delete;
	ScopedBridgeResourceSnapshot& operator=(const ScopedBridgeResourceSnapshot&) = delete;

private:
	const OCBridgeResourceSnapshot* previous;
};

static uint32_t ReadBridgeAtomic(const uint32_t& value)
{
	auto* atomicValue = reinterpret_cast<volatile LONG*>(const_cast<uint32_t*>(&value));
	return static_cast<uint32_t>(InterlockedCompareExchange(atomicValue, 0, 0));
}

template <class T>
static T* RetainBridgeSnapshotResource(uint64_t address)
{
	auto* resource = reinterpret_cast<T*>(static_cast<uintptr_t>(address));
	if (resource)
		resource->AddRef();
	return resource;
}

static bool AcquireBridgeResourceSnapshot(OCBridgeResourceSnapshot& snapshot)
{
	snapshot.Reset();
	OpenRenderTargetBridge();
	if (!s_pBridge)
		return false;

	for (uint32_t attempt = 0; attempt < 8; ++attempt) {
		const uint32_t beforeSequence = ReadBridgeAtomic(s_pBridge->publishSequence);
		if ((beforeSequence & 1u) != 0) {
			SwitchToThread();
			continue;
		}

		InterlockedIncrement(reinterpret_cast<volatile LONG*>(&s_pBridge->resourceReaders));
		MemoryBarrier();
		const uint32_t pinnedSequence = ReadBridgeAtomic(s_pBridge->publishSequence);
		if (pinnedSequence != beforeSequence || (pinnedSequence & 1u) != 0) {
			InterlockedDecrement(reinterpret_cast<volatile LONG*>(&s_pBridge->resourceReaders));
			continue;
		}

		// The writer cannot replace or release this generation until resourceReaders
		// returns to zero, so AddRef is safe even if publication starts concurrently.
		snapshot.status = s_pBridge->status;
		snapshot.generation = s_pBridge->resourceGeneration;
		snapshot.mvWidth = s_pBridge->mvWidth;
		snapshot.mvHeight = s_pBridge->mvHeight;
		snapshot.depthWidth = s_pBridge->depthWidth;
		snapshot.depthHeight = s_pBridge->depthHeight;
		snapshot.mvTexture = RetainBridgeSnapshotResource<ID3D11Texture2D>(s_pBridge->mvTexture);
		snapshot.mvSRV = RetainBridgeSnapshotResource<ID3D11ShaderResourceView>(s_pBridge->mvSRV);
		snapshot.mvUAV = RetainBridgeSnapshotResource<ID3D11UnorderedAccessView>(s_pBridge->mvUAV);
		snapshot.depthTexture = RetainBridgeSnapshotResource<ID3D11Texture2D>(s_pBridge->depthTexture);
		snapshot.depthSRV = RetainBridgeSnapshotResource<ID3D11ShaderResourceView>(s_pBridge->depthSRV);
		snapshot.d3dDevice = RetainBridgeSnapshotResource<ID3D11Device>(s_pBridge->d3dDevice);
		snapshot.d3dContext = RetainBridgeSnapshotResource<ID3D11DeviceContext>(s_pBridge->d3dContext);
		MemoryBarrier();
		InterlockedDecrement(reinterpret_cast<volatile LONG*>(&s_pBridge->resourceReaders));
		return true;
	}

	return false;
}

// OCU ASW — PC-side Asynchronous SpaceWarp (global g_aswProvider in ASWProvider.h)

static const OCBridgeResourceSnapshot& ReuseOrAcquireBridgeResourceSnapshot(
    OCBridgeResourceSnapshot& localSnapshot,
    bool acquireIfUnscoped = true)
{
	if (s_scopedBridgeResourceSnapshot)
		return *s_scopedBridgeResourceSnapshot;

	if (acquireIfUnscoped)
		AcquireBridgeResourceSnapshot(localSnapshot);
	else
		localSnapshot.Reset();
	return localSnapshot;
}

static void UpdateAFWDepthProvenanceControl(bool eligible, uint32_t sequence, unsigned worldEye)
{
	if (!s_depthProvenanceCapture.NeedsControl()) return;
	try {
		static const auto root = [] {
			wchar_t path[MAX_PATH]{};
			const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
			return length && length < MAX_PATH ? std::filesystem::path(path).parent_path() : std::filesystem::path{};
		}();
		if (root.empty()) return;
		OCBridgeResourceSnapshot snapshot;
		const auto& active = ReuseOrAcquireBridgeResourceSnapshot(snapshot);
		// Startup discovery may precede the actual render thread. Publish draw
		// observation identity only after the recorder has claimed its GPU owner.
		auto* captureContext = active.Ready() ? active.d3dContext : nullptr;
		s_depthProvenanceCapture.BeginFrame(captureContext, eligible && active.Ready(),
		    sequence, worldEye, active.Ready() ? active.depthTexture : nullptr, root);
		if (!s_depthProvenanceCapture.OnOwnerThread()) return;
		s_depthProvenanceContext = captureContext;
		s_depthProvenanceSequence = sequence;
		static bool loggedOwner = false;
		static unsigned loggedSelected = 0, loggedCompleted = 0;
		static bool loggedFailure = false;
		if (!loggedOwner) {
			OOVR_LOGF("AFW DepthProvenance v24: GPU owner=%lu discovery thread=%lu seq=%u context=%p; passive, render policy unchanged",
			    s_depthProvenanceCapture.OwnerThreadId(), s_depthProvenanceCapture.DiscoveryThreadId(), sequence, captureContext);
			loggedOwner = true;
		}
		const auto selected = s_depthProvenanceCapture.Selected();
		const auto completed = s_depthProvenanceCapture.Completed();
		if (selected != loggedSelected || completed != loggedCompleted) {
			OOVR_LOGF("AFW DepthProvenance v24: selected=%u completed=%u expected=2 seq=%u worldEye=%u",
			    selected, completed, sequence, worldEye);
			loggedSelected = selected; loggedCompleted = completed;
		}
		if (!loggedFailure && !s_depthProvenanceCapture.Failure().empty()) {
			OOVR_LOGF("AFW DepthProvenance v24: capture failed: %s (rendering unchanged)",
			    s_depthProvenanceCapture.Failure().c_str());
			loggedFailure = true;
		}
	} catch (...) {
		// An observer cannot change the already-published render control.
		if (s_depthProvenanceCapture.OnOwnerThread()) s_depthProvenanceContext = nullptr;
	}
}

// No GPU queries or filesystem polling in this policy. The live draw/Submit
// additionally validates its retained bridge resource generation and identities.
static bool AFWNativeRuntimeConfiguration()
{
    return s_pBridge && s_pBridge->status == 1
        && !s_pBridge->isMainMenu && !s_pBridge->isLoadingScreen
        && oovr_global_configuration.AFWNativeHands()
        && oovr_global_configuration.AFWEnabled()
        && oovr_global_configuration.AFWRenderSkip()
        && oovr_global_configuration.AFWNativeSceneDepth()
        && !oovr_global_configuration.ASWCaptureEnabled()
        && !oovr_global_configuration.DlssEnabled()
        && !oovr_global_configuration.DlaaEnabled()
        && !oovr_global_configuration.FsrEnabled()
        && !oovr_global_configuration.FsrNativeAA();
}
static bool AFWNativeRuntimePolicy(bool safeToSkip)
{
    return safeToSkip&&AFWNativeRuntimeConfiguration();
}

static afw_native_runtime::ResourceDomain NativeRuntimeDomain(
    const OCBridgeResourceSnapshot& snapshot)
{
    afw_native_runtime::ResourceDomain d;
    if (!snapshot.Ready() || !snapshot.depthTexture)
        return d;
    d.generation = snapshot.generation;
    d.context = reinterpret_cast<uint64_t>(snapshot.d3dContext);
    d.device = reinterpret_cast<uint64_t>(snapshot.d3dDevice);
    d.depth = reinterpret_cast<uint64_t>(snapshot.depthTexture);
    d.motion = reinterpret_cast<uint64_t>(snapshot.mvTexture);
    d.depthWidth = snapshot.depthWidth; d.depthHeight = snapshot.depthHeight;
    d.motionWidth = snapshot.mvWidth; d.motionHeight = snapshot.mvHeight;
    return d;
}

static void InvalidateAFWNativeHistoryFrame(bool requalify = false)
{
    s_nativeHistoryFrameRejected = true;
    // No visible player/mask is an ordinary unavailable frame, not a lifecycle
    // fault. Only a domain/sequence/policy mismatch restarts runtime qualification.
    if (requalify && s_nativeRuntimeActive) s_nativeRuntimeRequalify = true;
    if (g_aswProvider) g_aswProvider->InvalidateNativeHandsHistory();
}

static void UpdateAFWNativeRuntimeControl(bool safeToSkip, uint32_t sequence,
    uint32_t sourceEye, bool diagnosticControlReady, uint32_t menuRecovery)
{
    static afw_native_runtime::ControlFn runtimeControl = nullptr;
    static afw_native_runtime::ControlFnV2 runtimeControlV2 = nullptr;
    static uint64_t domainEpoch=1;
    static uint32_t retry = 0;
    if (!runtimeControl && (retry++ % 180u) == 0) {
        if (auto module = GetModuleHandleW(L"OpenCompositeInput.dll")) {
            runtimeControl = reinterpret_cast<afw_native_runtime::ControlFn>(
                GetProcAddress(module, afw_native_runtime::ControlExport));
            runtimeControlV2 = reinterpret_cast<afw_native_runtime::ControlFnV2>(
                GetProcAddress(module, afw_native_runtime::ControlExportV2));
        }
    }
    // These are the just-established diagnostic states, not last frame's runtime.
    const bool diagnosticsThisFrame = s_nativeMaterialActive || s_materialOracleFrame;
    const bool configurationReady=diagnosticControlReady&&!diagnosticsThisFrame&&AFWNativeRuntimeConfiguration();
    const bool baseEligible = configurationReady&&AFWNativeRuntimePolicy(safeToSkip);
    OCBridgeResourceSnapshot snapshot;
    if (configurationReady || s_nativeHandsVisible) AcquireBridgeResourceSnapshot(snapshot);
    const auto domain = NativeRuntimeDomain(snapshot);
    const bool resourceReady = afw_native_runtime::ValidDomain(domain);
    if (configurationReady && resourceReady) {
        if (s_nativeRuntimeDomainTracked &&
            (sequence != s_nativeRuntimePreviousSequence + uint32_t(1) ||
             !afw_native_runtime::SameDomain(s_nativeRuntimeDomain, domain)))
            s_nativeRuntimeRequalify = true;
        s_nativeRuntimeDomain = domain;
        s_nativeRuntimePreviousSequence = sequence;
        s_nativeRuntimeDomainTracked = true;
    } else {
        if(s_nativeRuntimeDomainTracked)s_nativeRuntimeRequalify=true;
        s_nativeRuntimeDomainTracked = false;
    }
    // Track the FULL domain through menus. Same depth pointer alone cannot
    // certify a new context, device, MV resource, generation, or viewport grid.
    if(s_nativeRuntimeRequalify) {if(!++domainEpoch)++domainEpoch;}
    const uint32_t recovery=configurationReady&&resourceReady&&!s_nativeRuntimeRequalify
        && menuRecovery>=1&&menuRecovery<=2 ? (baseEligible?menuRecovery:1u):0u;
    afw_native_runtime::ControlV1 request;
    request.sequence = sequence; request.sourceEye = sourceEye;
    request.enabled = oovr_global_configuration.AFWNativeHands() ? 1u : 0u;
    request.eligible = baseEligible && resourceReady && !s_nativeRuntimeRequalify;
    // Waiting may preserve initialization but can never grant rendering.
    if(recovery==1)request.eligible=0;
    afw_native_runtime::ControlV2 requestV2;
    requestV2.sequence=request.sequence;requestV2.sourceEye=request.sourceEye;
    requestV2.enabled=request.enabled;requestV2.eligible=request.eligible;
    requestV2.domainEpoch=configurationReady&&resourceReady?domainEpoch:0;
    requestV2.menuRecovery=recovery;
    // One explicit ineligible frame revokes Input's warmup/priming state. A
    // stable replacement domain can then qualify from fresh original evidence.
    s_nativeRuntimeRequalify = false;
    s_nativeRuntimeActive = false;
    const HRESULT reply = runtimeControlV2 ? runtimeControlV2(&requestV2) :
        runtimeControl ? runtimeControl(&request) : E_NOINTERFACE;
    const uint32_t expected = s_pBridge ? s_pBridge->afwControlSequence + 1u : 0u;
    if (afw_native_runtime::CanActivate(request, reply, expected,
            baseEligible && resourceReady && AFWNativeRuntimePolicy(safeToSkip))) {
        s_nativeRuntimeActive = true;
        s_nativeMaterialActive = s_nativeHandsVisible = true;
        s_nativeMaterialSequence = sequence;
    }
    afw_native_runtime::HistoryKey current;
    current.sequence = sequence;
    current.mode = s_nativeHandsVisible ? (s_nativeRuntimeActive ? 2u : 1u) : 0u;
    current.domain = domain;
    if ((s_nativeHistoryKey.mode || current.mode) &&
        !afw_native_runtime::HistoryContinuous(s_nativeHistoryKey, current)) {
        if (g_aswProvider) g_aswProvider->InvalidateNativeHandsHistory();
    }
    s_nativeHistoryKey = current;
    s_nativeHistoryFrameRejected = false;
    static bool logged = false, previousEnabled = false, previousActive = false;
    if ((!logged && request.enabled) || previousEnabled != bool(request.enabled)
        || previousActive != s_nativeRuntimeActive) {
        OOVR_LOGF("AFW NativeRuntime v26: seq=%u enabled=%u eligible=%u reply=%08X active=%d abi=%u recovery=%u domainEpoch=%llu; persistent opaque hands, world skipping unchanged",
            sequence, request.enabled, request.eligible, static_cast<unsigned>(reply),
            s_nativeRuntimeActive ? 1 : 0,runtimeControlV2?2u:1u,recovery,
            static_cast<unsigned long long>(requestV2.domainEpoch));
        logged = true; previousEnabled = request.enabled != 0; previousActive = s_nativeRuntimeActive;
    }
}

static bool ValidateAFWNativeHistoryDomain(ID3D11DeviceContext* context,
    uint32_t sequence, const OCBridgeResourceSnapshot& snapshot)
{
    if (!s_nativeHandsVisible || s_nativeHistoryFrameRejected)
        return false;
    const auto domain = NativeRuntimeDomain(snapshot);
    const bool valid = sequence == s_nativeHistoryKey.sequence && context
        && reinterpret_cast<uint64_t>(context) == domain.context
        && afw_native_runtime::SameDomain(s_nativeHistoryKey.domain, domain)
        && (!s_nativeRuntimeActive || AFWNativeRuntimePolicy(
            s_pBridge && s_pBridge->afwRenderSkipEnabled != 0));
    if (!valid) InvalidateAFWNativeHistoryFrame(true);
    return valid;
}

#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
#ifdef OC_HAS_FSR3
static Fsr3Upscaler* s_fsr3Upscaler = nullptr;
static std::chrono::steady_clock::time_point s_fsr3LastFrameTime;
static float s_fsr3CameraFovY = 1.57f; // Radians, updated from XR view each frame
#endif
static bool s_fsr3FirstDispatch = true;
static bool s_fsr3MainOutputFresh[2] = {};
static temporal_projection::Jitter s_submittedRasterJitter[2], s_previousRasterJitter[2];
static float s_fsr3RenderJitterX = 0.0f; // Jitter that was applied to current frame's rendering
static float s_fsr3RenderJitterY = 0.0f;
static uint8_t s_temporalJitterSubmittedEyeMask = 0;
static uint8_t s_bridgeTemporalResetEyeMask = 0;
static uint32_t s_fsr3ViewportW = 0; // FSR3 output viewport (for crop when swapchain > output)
static uint32_t s_fsr3ViewportH = 0;

#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
// ── Reactive mask resources (depth-edge detection for FSR3/DLSS ghosting reduction) ──
// Used as FSR3 reactive mask and DLSS pInBiasCurrentColorMask to reduce
// temporal accumulation at depth edges (foliage silhouettes, thin geometry).
static ID3D11ComputeShader* s_reactiveMaskCS = nullptr;
static ID3D11Texture2D* s_reactiveMaskTex = nullptr;
static ID3D11UnorderedAccessView* s_reactiveMaskUAV = nullptr;
static ID3D11ShaderResourceView* s_reactiveMaskDepthSRV = nullptr;
static ID3D11Texture2D* s_reactiveMaskDepthSRVTex = nullptr;
static ID3D11ShaderResourceView* s_reactiveMaskColorSRV = nullptr;
static ID3D11Texture2D* s_reactiveMaskColorSRVTex = nullptr;
static ID3D11Texture2D* s_reactiveMaskColorTex = nullptr;
static uint32_t s_reactiveMaskColorW = 0;
static uint32_t s_reactiveMaskColorH = 0;
static DXGI_FORMAT s_reactiveMaskColorFmt = DXGI_FORMAT_UNKNOWN;
static uint32_t s_reactiveMaskW = 0;
static uint32_t s_reactiveMaskH = 0;
#endif

// ── Depth extraction resources ──
// Skyrim VR's main depth-stencil is R24G8_TYPELESS (24-bit depth + 8-bit stencil).
// CopySubresourceRegion from R24G8 → R32F silently fails (different format families).
// We use a compute shader to read depth via R24_UNORM_X8_TYPELESS SRV → write R32_FLOAT.
static ID3D11ComputeShader* s_depthExtractCS = nullptr;
static ID3D11Buffer* s_depthExtractBounds = nullptr;
static ID3D11Texture2D* s_depthR32F = nullptr; // Full-size R32F copy of bridge depth
static ID3D11UnorderedAccessView* s_depthR32FUAV = nullptr;
static ID3D11ShaderResourceView* s_depthBridgeSRV = nullptr; // SRV on bridge depth (R24_UNORM_X8_TYPELESS)
static ID3D11Texture2D* s_depthBridgeSRVTex = nullptr; // Cached: which tex the SRV was created for
static uint32_t s_depthR32FWidth = 0;
static uint32_t s_depthR32FHeight = 0;
// Scene-target hooks used by fixed and eye-tracked foveation.
static bool s_renderTargetHooksInstalled = false;
static bool s_renderTargetHooksUsable = false;
// VRS is armed at WaitGetPoses, but only bound while Skyrim's actual stereo
// scene target is current. This prevents an atlas-sized resource from leaking
// into shadow, reflection, UI, and other differently sized render passes.
static VRSManager* s_vrsHookManager = nullptr;
static RDMRenderScope* s_densityMaskHookManager = nullptr;
static ID3D11Texture2D* s_vrsSceneTarget = nullptr; // observed game resource; not owned
static ID3D11DeviceContext* s_sceneHookContext = nullptr;
static ocu_vrs_scope::SceneScope s_vrsSceneScope;
static VRSAlphaCoverageScope s_vrsAlphaCoverageScope;
static std::uint32_t s_vrsSceneBindings = 0;
static bool s_vrsSceneEligible = false;
static std::uint32_t s_vrsProtectedBindings = 0;
static std::uint32_t s_vrsCoarseBindings = 0;
static std::uint32_t s_vrsUnclassifiedBindings = 0;
static std::uint32_t s_vrsTerrainDepthBindings = 0;
static void ResetVRSInputGeometry();
static bool s_vrsFrameArmed = false;
static bool s_vrsHookApplied = false;
static bool s_vrsPatternReady = false;
static void SyncVRSForShaderState(ID3D11DeviceContext* ctx)
{
	if (!s_vrsHookManager || ctx != s_sceneHookContext) return;
	const auto reasons = ocu_vrs_guard::CurrentReasons(ctx);
	const auto coarseHazards = ocu_vrs_guard::CurrentCoarseHazards(ctx);
	const bool alphaCoverage = s_vrsAlphaCoverageScope.ProtectsCurrentDraw(ctx);
	const bool scene = s_vrsFrameArmed && s_vrsSceneEligible;
	const auto* viewports = ocu_vrs_guard::CurrentViewports(ctx);
	const bool viewportReady = scene && viewports &&
	    s_vrsHookManager->UpdateActiveViewports(viewports->count, viewports->values);
	const bool shouldApply = scene && viewportReady && reasons == ocu_vrs_guard::Compatible &&
	    coarseHazards == ocu_vrs_guard::CoarseCompatible && !alphaCoverage;
	if (scene && (reasons || coarseHazards || alphaCoverage)) {
		++s_vrsProtectedBindings;
		if ((reasons & ocu_vrs_guard::Unclassified) || (coarseHazards & ocu_vrs_guard::CoarseUnclassified))
			++s_vrsUnclassifiedBindings;
		if (coarseHazards & ocu_vrs_guard::RasterDepthTextureLoad) ++s_vrsTerrainDepthBindings;
	}
	if (shouldApply && !s_vrsHookApplied)
		s_vrsHookApplied = s_vrsHookManager->ApplyStereo();
	else if (!shouldApply && s_vrsHookApplied) {
		s_vrsHookManager->Disable();
		s_vrsHookApplied = false;
	}
	if (shouldApply && s_vrsHookApplied) ++s_vrsCoarseBindings;
}

static void SyncVRSForRenderTargets(ID3D11DeviceContext* ctx, UINT numViews,
    ID3D11RenderTargetView* const* ppRTVs, ID3D11DepthStencilView* dsv)
{
	if (!s_vrsHookManager || ctx != s_sceneHookContext) return;
	s_vrsSceneEligible = s_vrsFrameArmed && s_vrsSceneScope.Matches(ctx, numViews, ppRTVs, dsv);
	if (s_vrsSceneEligible) ++s_vrsSceneBindings;
	SyncVRSForShaderState(ctx);
}

static void VRSShaderStateChanged(ID3D11DeviceContext* ctx, bool targetsChanged)
{
	if (!s_vrsHookManager || ctx != s_sceneHookContext) return;
	s_vrsAlphaCoverageScope.ShaderStateChanged(ctx, targetsChanged);
	if (!targetsChanged) {
		SyncVRSForShaderState(ctx);
		return;
	}
	// ClearState, command-list playback and context-state swaps can bypass the
	// individual target/shader setters and can change driver extension state.
	if (s_vrsHookApplied) s_vrsHookManager->Disable();
	s_vrsHookApplied = false;
	ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
	Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;
	ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, &depth);
	SyncVRSForRenderTargets(ctx, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, depth.Get());
	for (auto* view : views) if (view) view->Release();
}

static void DisarmSceneVRS()
{
	RDMRenderScope::SetDrawBoundaryCallback(nullptr, nullptr);
	if (s_vrsHookManager && s_vrsHookApplied)
		s_vrsHookManager->Disable();
	s_vrsFrameArmed = false;
	s_vrsAlphaCoverageScope.EndFrame();
	s_vrsHookApplied = false;
	s_vrsSceneScope.Reset();
	s_vrsSceneEligible = false;
	ocu_vrs_guard::UnwatchContext(s_sceneHookContext);
	if (s_densityMaskHookManager)
		s_densityMaskHookManager->EndFrame();
	s_densityMaskHookManager = nullptr;
}

static void CheckFoveationMenuBeforeDraw(ID3D11DeviceContext* ctx)
{
	if (ctx != s_sceneHookContext || !OCBridge_CachedFoveationMenuPaused()) return;
	// Stay disarmed for the remainder of this frame, even if the popup closes
	// again. The next BeginVRSGameFrame chooses a fresh gameplay profile.
	DisarmSceneVRS();
	ocu_effect_foveation::Clear();
	s_vrsPatternReady = false;
}
static ID3D11ShaderResourceView* s_preFPDepthSRV = nullptr; // SRV on bridge preFPDepth (separate from main depth SRV)
static ID3D11Texture2D* s_preFPDepthSRVTex = nullptr;

// ── FP mask via hardware stencil test ──
// Stencil=2 is injected by SKSE for FP draws. We read it by rendering a full-screen
// triangle with StencilFunc=EQUAL,ref=2 — only FP pixels pass → R8 mask.
static ID3D11Texture2D* s_stencilCopyDS = nullptr;
static ID3D11DepthStencilView* s_stencilTestDSV = nullptr;
static ID3D11Texture2D* s_fpMaskTex = nullptr;
static ID3D11RenderTargetView* s_fpMaskRTV = nullptr;
static ID3D11VertexShader* s_fullscreenVS = nullptr;
static ID3D11PixelShader* s_stencilTestPS = nullptr;
static ID3D11DepthStencilState* s_stencilTestDSS = nullptr;
static ID3D11RasterizerState* s_noCullRS = nullptr;
static uint32_t s_fpMaskWidth = 0, s_fpMaskHeight = 0;

static const char s_stencilTestShaderSrc[] = R"(
void VS(uint id : SV_VertexID, out float4 pos : SV_Position)
{
    float2 uv = float2((id << 1) & 2, id & 2);
    pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
}
float4 PS(float4 pos : SV_Position) : SV_Target { return 1.0; }
)";

static bool EnsureStencilTestResources(ID3D11Device* device, uint32_t w, uint32_t h)
{
	if (!s_fullscreenVS) {
		ID3DBlob* blob = nullptr;
		if (CompileOrLoadCached(s_stencilTestShaderSrc, sizeof(s_stencilTestShaderSrc) - 1,
		        "VS", "vs_5_0", 0, &blob)) {
			device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(),
			    nullptr, &s_fullscreenVS);
			blob->Release();
		}
		if (CompileOrLoadCached(s_stencilTestShaderSrc, sizeof(s_stencilTestShaderSrc) - 1,
		        "PS", "ps_5_0", 0, &blob)) {
			device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(),
			    nullptr, &s_stencilTestPS);
			blob->Release();
		}
	}

	if (!s_stencilTestDSS) {
		D3D11_DEPTH_STENCIL_DESC d = {};
		d.DepthEnable = FALSE;
		d.StencilEnable = TRUE;
		d.StencilReadMask = 0x02;  // Only check bit 1 (our FP bit; game uses bit 0)
		d.StencilWriteMask = 0x00;
		d.FrontFace.StencilFunc = D3D11_COMPARISON_EQUAL;
		d.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
		d.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
		d.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
		d.BackFace = d.FrontFace;
		device->CreateDepthStencilState(&d, &s_stencilTestDSS);
	}

	if (!s_noCullRS) {
		D3D11_RASTERIZER_DESC r = {};
		r.FillMode = D3D11_FILL_SOLID;
		r.CullMode = D3D11_CULL_NONE;
		r.DepthClipEnable = FALSE;
		device->CreateRasterizerState(&r, &s_noCullRS);
	}

	if (!s_fpMaskTex || s_fpMaskWidth != w || s_fpMaskHeight != h) {
		if (s_fpMaskTex) s_fpMaskTex->Release();
		if (s_fpMaskRTV) s_fpMaskRTV->Release();
		s_fpMaskTex = nullptr; s_fpMaskRTV = nullptr;

		D3D11_TEXTURE2D_DESC td = {};
		td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8_UNORM;
		td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		if (FAILED(device->CreateTexture2D(&td, nullptr, &s_fpMaskTex))) return false;

		D3D11_RENDER_TARGET_VIEW_DESC rv = {};
		rv.Format = DXGI_FORMAT_R8_UNORM;
		rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
		if (FAILED(device->CreateRenderTargetView(s_fpMaskTex, &rv, &s_fpMaskRTV))) return false;

		s_fpMaskWidth = w; s_fpMaskHeight = h;
		OOVR_LOGF("FPMask: Stencil test resources created %ux%u", w, h);
	}

	return s_fullscreenVS && s_stencilTestPS && s_stencilTestDSS &&
	       s_noCullRS && s_fpMaskTex && s_fpMaskRTV;
}

static bool ExtractFPMask(ID3D11DeviceContext* ctx, ID3D11Device* device,
    ID3D11Texture2D* gameDS, uint32_t w, uint32_t h)
{
	if (!EnsureStencilTestResources(device, w, h)) return false;

	// Create a read-only DSV directly on the game's live DS (no CopyResource —
	// NVIDIA doesn't preserve stencil in copies). The game's stencil is live here.
	// DSV is cached by texture pointer.
	if (s_stencilCopyDS != gameDS) {
		if (s_stencilTestDSV) { s_stencilTestDSV->Release(); s_stencilTestDSV = nullptr; }
		D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
		dv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
		dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
		dv.Flags = 0; // No read-only flags — DepthEnable=FALSE in our DSS prevents writes
		HRESULT hr = device->CreateDepthStencilView(gameDS, &dv, &s_stencilTestDSV);
		if (FAILED(hr)) {
			OOVR_LOGF("FPMask: CreateDSV on game DS failed hr=0x%08X", hr);
			return false;
		}
		s_stencilCopyDS = gameDS;
		OOVR_LOGF("FPMask: Created DSV (no read-only flag) on game DS %p", gameDS);
	}
	if (!s_stencilTestDSV) return false;

	// CPU readback: CopyResource to STAGING preserves stencil on NVIDIA (decompress
	// for CPU access). GPU DSV stencil test on game's compressed DS does NOT work.
	// Double-buffered: frame N copies DS → staging[N%2], Maps staging[(N-1)%2]
	// with DO_NOT_WAIT to avoid stalls. Mask is one frame behind (OK for ASW).
	extern int s_omDSSFPCount; // defined later, near Hook_OMSetDSS_OC
	static ID3D11Texture2D* s_staging[2] = {};
	static int s_frameIdx = 0;
	static bool s_stagingValid[2] = {};

	if (!s_staging[0]) {
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R24G8_TYPELESS; td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		for (int i = 0; i < 2; i++) {
			if (FAILED(device->CreateTexture2D(&td, nullptr, &s_staging[i]))) {
				OOVR_LOGF("FPMask: Failed to create staging[%d]", i);
				return false;
			}
		}
		OOVR_LOGF("FPMask: CPU readback staging %ux%u created", w, h);
	}

	int curBuf = s_frameIdx % 2;
	int prevBuf = (s_frameIdx + 1) % 2;

	// Copy game DS → current staging (GPU async)
	ctx->CopyResource(s_staging[curBuf], gameDS);
	s_stagingValid[curBuf] = true;

	// One-time SYNCHRONOUS diagnostic at frame 30 — bypass double-buffering
	if (s_frameIdx == 200) {
		D3D11_MAPPED_SUBRESOURCE mapped;
		HRESULT hr = ctx->Map(s_staging[curBuf], 0, D3D11_MAP_READ, 0, &mapped); // BLOCKING
		if (SUCCEEDED(hr)) {
			int hist[8] = {}; int nonZero = 0; int val255 = 0;
			for (uint32_t y = 0; y < h; y += 2) {
				const uint8_t* src = (const uint8_t*)mapped.pData + y * mapped.RowPitch;
				for (uint32_t x = 0; x < w; x += 2) {
					uint8_t s = src[x * 4 + 3];
					if (s < 8) hist[s]++;
					if (s != 0) nonZero++;
					if (s == 255) val255++;
				}
			}
			ctx->Unmap(s_staging[curBuf], 0);
			OOVR_LOGF("FPMask SYNC DIAG frame 200: nonzero=%d h[0]=%d h[1]=%d h[2]=%d h[3]=%d h[255]=%d omFP=%d",
			    nonZero, hist[0], hist[1], hist[2], hist[3], val255, s_omDSSFPCount);
		}
	}

	// Map PREVIOUS frame's staging (should be done by now)
	if (s_stagingValid[prevBuf] && s_frameIdx > 0) {
		D3D11_MAPPED_SUBRESOURCE mapped;
		HRESULT hr = ctx->Map(s_staging[prevBuf], 0, D3D11_MAP_READ,
		    D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
		if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
			static int s_skipLog = 0;
			if (s_skipLog++ < 3) OOVR_LOG("FPMask: Staging not ready, skip");
		} else if (SUCCEEDED(hr)) {
			int fpCount = 0;
			int hist[8] = {}; int nonZero = 0; int val255 = 0;
			uint8_t* maskBuf = new uint8_t[w * h];
			for (uint32_t y = 0; y < h; y++) {
				const uint8_t* src = (const uint8_t*)mapped.pData + y * mapped.RowPitch;
				uint8_t* dst = maskBuf + y * w;
				for (uint32_t x = 0; x < w; x++) {
					uint8_t stencil = src[x * 4 + 3];
					uint8_t fp = (stencil & 0x02) ? 255 : 0;
					dst[x] = fp;
					if (fp) fpCount++;
					if (stencil < 8) hist[stencil]++;
					if (stencil != 0) nonZero++;
					if (stencil == 255) val255++;
				}
			}
			ctx->Unmap(s_staging[prevBuf], 0);
			ctx->UpdateSubresource(s_fpMaskTex, 0, nullptr, maskBuf, w, 0);
			delete[] maskBuf;

			static int s_diagLog = 0;
			if (s_diagLog++ < 10)
				OOVR_LOGF("FPMask: frame %d: %d FP, nonzero=%d, h[0]=%d h[1]=%d h[2]=%d h[3]=%d h[255]=%d, omDSS_FP=%d",
				    s_frameIdx, fpCount, nonZero, hist[0], hist[1], hist[2], hist[3], val255, s_omDSSFPCount);
		}
	}

	s_frameIdx++;
	return true;
}

// ── First-person depth buffer detection via MinHook ──
// Skyrim VR renders first-person arms/weapons to a SEPARATE depth-stencil texture
// with zNear=1 (world uses zNear=13). The optional experimental ASW path detects
// that pass from output-merger depth-target changes.
// The warp shader uses the FP depth buffer to identify player model pixels:
// any pixel with valid depth in the FP DS = player character (hands, arms, weapons, shields).
static bool s_fpHooked = false;
static ID3D11DeviceContext* s_fpBindingsContext=nullptr;
static bool s_fpBindingsReady=false;
extern "C" __declspec(dllexport) bool __cdecl OCUAFWRenderBindingsReadyV1(ID3D11DeviceContext* context)
{
	const bool requested=afw_binding_readiness::HooksRequested(
		// A benchmark can temporarily suppress AFW; its later candidate still
		// installs target hooks. Wait for those planned hooks as before.
		oovr_global_configuration.AFWConfigured(), oovr_global_configuration.AFWRenderSkipConfigured(),
		oovr_global_configuration.ASWEnabled(), oovr_global_configuration.aswExperimentalMode);
	return afw_binding_readiness::Ready(context && context->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE,
		requested, s_fpHooked, context && context==s_fpBindingsContext, s_fpBindingsReady);
}
static bool s_afwRasterHooksInstalled = false;
static bool s_inFirstPersonPass = false;
static ID3D11Texture2D* s_fpDepthStencilTex = nullptr; // FP depth-stencil (game's live texture)
static ID3D11Texture2D* s_fpDepthCopy = nullptr;        // Our copy (persists after game clears)
static ID3D11ShaderResourceView* s_fpDepthSRV = nullptr; // SRV on our copy (not the game's live tex)
static ID3D11ComputeShader* s_fpDepthMaskCS = nullptr;
static ID3D11Texture2D* s_fpDepthMask = nullptr;         // R8_UINT: rasterized first-person coverage
static ID3D11UnorderedAccessView* s_fpDepthMaskUAV = nullptr;
static uint32_t s_fpDepthMaskWidth = 0;
static uint32_t s_fpDepthMaskHeight = 0;
// The first-person depth texture is double-wide and copied once per game frame.
// Both per-eye cache submissions consume that same copy, so convert it to R8 only
// once and let the second eye reuse the completed mask.
static uint64_t s_fpDepthCopySerial = 0;
static uint64_t s_fpDepthMaskSerial = UINT64_MAX;

static const char s_fpDepthMaskHLSL[] = R"(
Texture2D<float> FirstPersonDepth : register(t0);
RWTexture2D<uint> FirstPersonMask : register(u0);

[numthreads(8, 8, 1)]
void CS_FirstPersonDepthMask(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    FirstPersonDepth.GetDimensions(width, height);
    if (id.x >= width || id.y >= height)
        return;

    // SkyrimVR clears this standard-Z target to 1 and only the separate
    // first-person pass writes smaller values. Keep the test deliberately
    // binary: this is geometry identity, not a tunable near-depth heuristic.
    float depth = FirstPersonDepth.Load(int3(id.xy, 0));
    FirstPersonMask[id.xy] = (depth >= 0.0 && depth < 0.999999) ? 1u : 0u;
}
)";

// ── BSShaderAccumulator::FinishAccumulating hook via MinHook ──
// Detects when first-person rendering completes. The `firstPerson` bool at offset 0x128
// indicates whether the accumulator was for first-person geometry.
using FinishAccum_fn = void(__fastcall*)(void*);
static FinishAccum_fn s_origFinishAccum = nullptr;
static bool s_fpFinishAccumHooked = false;

// Note: FinishAccumulatingPostResolveDepth takes (void* this, uint32_t flags)
using FinishAccumFlags_fn = void(__fastcall*)(void*, uint32_t);
static FinishAccumFlags_fn s_origFinishAccumPost = nullptr;

static void __fastcall Hook_FinishAccumPost(void* accumulator, uint32_t flags)
{
	s_origFinishAccumPost(accumulator, flags);

	auto base = reinterpret_cast<uintptr_t>(accumulator);
	// Scan bytes around offset 0x128 for the firstPerson flag and nearby render mode
	bool fp128 = *reinterpret_cast<bool*>(base + 0x128);
	uint32_t rm150 = *reinterpret_cast<uint32_t*>(base + 0x150); // SE renderMode
	uint32_t rm178 = *reinterpret_cast<uint32_t*>(base + 0x178); // VR renderMode
	static int s_log = 0;
	if (s_log < 20) {
		s_log++;
		OOVR_LOGF("FinishAccumPost: accum=%p fp@128=%d rm@150=%u rm@178=%u flags=0x%X",
		    accumulator, (int)fp128, rm150, rm178, flags);
	}
	if ((fp128 || rm178 == 22) && s_pBridge)
		s_pBridge->fpRenderFinished = 1;
}

static void InstallFinishAccumHook()
{
	// 2026-05-05 (Wondernuttz): hook install temporarily disabled.
	//
	// PR #16's MinHook patch on BSShaderAccumulator::FinishAccumulating crashed
	// with deterministic 2-3 minute CTD on modlists running Community Shaders.
	// CS patches the same shader-pipeline code; two MinHook patches in
	// overlapping function bodies don't chain cleanly, corrupting register
	// state which surfaces later as `cmp [rdi+0x10], ebx` with rdi=0x30
	// in sksevr_1_4_15.dll+0x5B8B. Reproduced by Davey on MGO 3.9.0.3 CS
	// variant; resolved by disabling either CS or this hook.
	//
	// fpRenderFinished is currently set-but-never-read elsewhere in the
	// codebase, so skipping the hook is a no-op for current functionality.
	// Once a coexistence strategy with CS lands (vtable hook, deferred
	// install, or CS-aware fallback), restore the body below.
	OOVR_LOGF("FinishAccumPost: hook install SKIPPED (CS coexistence pending fix)");
	return;

	if (s_fpFinishAccumHooked || !s_pBridge || !s_pBridge->finishAccumulatingAddr)
		return;

	void* target = reinterpret_cast<void*>(static_cast<uintptr_t>(s_pBridge->finishAccumulatingAddr));
	MH_STATUS st = MH_Initialize();
	if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) return;

	st = MH_CreateHook(target, (void*)&Hook_FinishAccumPost, (void**)&s_origFinishAccumPost);
	if (st == MH_OK) st = MH_EnableHook(target);
	if (st != MH_OK) {
		OOVR_LOGF("FinishAccumPost: MH_CreateHook failed (%d) at %p", (int)st, target);
	} else {
		s_fpFinishAccumHooked = true;
		OOVR_LOGF("FinishAccumPost: Hooked at %p (PostResolveDepth, slot 0x2B)", target);
	}
}

// ── OMSetDepthStencilState MinHook: inject stencil bit 1 during FP draws ──
// CS caches the original OMSetDSS function pointer and bypasses vtable hooks.
// MinHook patches the function body, intercepting ALL callers including CS.
static bool s_omSetDSSHooked = false;
using OMSetDSS_fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11DepthStencilState*, UINT);
static OMSetDSS_fn s_origOMSetDSS = nullptr;

// DSS cache: maps original DSS → modified DSS with stencil bit 1 write
struct DSSCacheEntry { ID3D11DepthStencilState* original; ID3D11DepthStencilState* modified; };
static DSSCacheEntry s_dssCache[16] = {};
static int s_dssCacheCount = 0;

static ID3D11DepthStencilState* GetOrCreateModifiedDSS_OC(ID3D11Device* device, ID3D11DepthStencilState* original)
{
	for (int i = 0; i < s_dssCacheCount; i++)
		if (s_dssCache[i].original == original) return s_dssCache[i].modified;

	D3D11_DEPTH_STENCIL_DESC desc;
	original->GetDesc(&desc);
	desc.StencilEnable = TRUE;
	desc.StencilWriteMask = desc.StencilWriteMask | 0x02; // Add bit 1 to existing mask
	desc.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
	desc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
	desc.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
	desc.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
	desc.BackFace = desc.FrontFace;

	ID3D11DepthStencilState* modified = nullptr;
	ID3D11Device* dev = nullptr;
	original->GetDevice(&dev);
	if (!dev) return nullptr;
	HRESULT hr = dev->CreateDepthStencilState(&desc, &modified);
	dev->Release();
	if (FAILED(hr)) return nullptr;

	if (s_dssCacheCount < 16)
		s_dssCache[s_dssCacheCount++] = { original, modified };
	else { modified->Release(); return nullptr; }

	OOVR_LOGF("FPStencil: OC created modified DSS #%d (depthEn=%d depthFunc=%d +stencil bit1)",
	    s_dssCacheCount, desc.DepthEnable, desc.DepthFunc);
	return modified;
}

// (declared earlier as extern, defined here)
int s_omDSSFPCount = 0;
int s_omDSSTotalCount = 0;

// OMSetDSS hook: pure passthrough — exists only to get s_origOMSetDSS trampoline
// (clean path to real d3d11 function, bypassing CS wrappers)
static void STDMETHODCALLTYPE Hook_OMSetDSS_OC(ID3D11DeviceContext* ctx,
    ID3D11DepthStencilState* dss, UINT ref)
{
	s_origOMSetDSS(ctx, dss, ref);
}

// Draw call MinHooks: wrap the ACTUAL GPU draw with stencil DSS injection.
// CS-agnostic — MinHook patches d3d11.dll function body, not vtable.
// Hook BOTH DrawIndexed (slot 12) and DrawIndexedInstanced (slot 20) since
// the game/CS may use either.
using DrawIndexed_fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
static DrawIndexed_fn s_origDrawIndexed = nullptr;

using DrawIndexedInstanced_fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
static DrawIndexedInstanced_fn s_origDrawIndexedInstanced = nullptr;

static int s_drawIndexedCallCount = 0;
static int s_drawIndexedInstancedCallCount = 0;
static bool s_afwMainEyeViewportActive = false;
static uint32_t s_afwMainEyeViewport = 0;

static void CountAFWViewportDraw()
{
	if (s_afwMainEyeViewportActive && s_pBridge
		&& s_pBridge->afwRenderSkipEnabled != 0
		&& s_pBridge->afwRenderEye == s_afwMainEyeViewport) {
		InterlockedIncrement(reinterpret_cast<volatile LONG*>(&s_pBridge->afwStereoDrawsReduced));
	}
}

// Shared logic for stencil injection around any draw call
static bool InjectFPStencil(ID3D11DeviceContext* ctx)
{
	if (!s_pBridge || !s_pBridge->fpStencilInjectNow) return false;

	ID3D11DepthStencilState* curDSS = nullptr;
	UINT curRef = 0;
	ctx->OMGetDepthStencilState(&curDSS, &curRef);
	auto* modDSS = curDSS ? GetOrCreateModifiedDSS_OC(nullptr, curDSS) : nullptr;
	if (!modDSS) { if (curDSS) curDSS->Release(); return false; }

	s_omDSSFPCount++;
	s_origOMSetDSS(ctx, modDSS, curRef | 0x02);
	// Caller does the actual draw
	// Then caller calls RestoreFPStencil
	return true; // curDSS is NOT released — caller must restore+release
}

// Stored for restore after draw
static ID3D11DepthStencilState* s_savedInjectDSS = nullptr;
static UINT s_savedInjectRef = 0;

static void STDMETHODCALLTYPE Hook_DrawIndexed_OC(ID3D11DeviceContext* ctx,
    UINT indexCount, UINT startIndex, INT baseVertex)
{
	s_drawIndexedCallCount++;
	CountAFWViewportDraw();
	if (s_drawIndexedCallCount <= 3 || s_drawIndexedCallCount == 1000)
		OOVR_LOGF("FPStencil: DrawIndexed #%d injectNow=%d",
		    s_drawIndexedCallCount, s_pBridge ? (int)s_pBridge->fpStencilInjectNow : -1);

	if (s_pBridge && s_pBridge->fpStencilInjectNow) {
		// Get current DSS (whatever game/CS set), modify for stencil bit 1
		ID3D11DepthStencilState* curDSS = nullptr;
		UINT curRef = 0;
		ctx->OMGetDepthStencilState(&curDSS, &curRef);
		auto* modDSS = curDSS ? GetOrCreateModifiedDSS_OC(nullptr, curDSS) : nullptr;
		if (modDSS) {
			s_omDSSFPCount++;
			// Use trampoline to bypass ALL hooks (including our own OMSetDSS)
			ctx->OMSetDepthStencilState(modDSS, curRef | 0x02);
			s_origDrawIndexed(ctx, indexCount, startIndex, baseVertex);
			ctx->OMSetDepthStencilState(curDSS, curRef); // restore
			if (curDSS) curDSS->Release();

			static int s_fpLog = 0;
			if (s_fpLog++ < 5)
				OOVR_LOGF("FPStencil: DrawIndexed FP inject #%d dss=%p→%p ref=%u→%u",
				    s_omDSSFPCount, curDSS, modDSS, curRef, curRef | 0x02);
			return;
		}
		if (curDSS) curDSS->Release();
	}
	s_origDrawIndexed(ctx, indexCount, startIndex, baseVertex);
}

static void STDMETHODCALLTYPE Hook_DrawIndexedInstanced_OC(ID3D11DeviceContext* ctx,
    UINT indexCountPerInstance, UINT instanceCount, UINT startIndex, INT baseVertex, UINT startInstance)
{
	s_drawIndexedInstancedCallCount++;
	CountAFWViewportDraw();
	if (s_drawIndexedInstancedCallCount <= 3 || s_drawIndexedInstancedCallCount == 1000)
		OOVR_LOGF("FPStencil: DrawIndexedInstanced #%d injectNow=%d",
		    s_drawIndexedInstancedCallCount, s_pBridge ? (int)s_pBridge->fpStencilInjectNow : -1);

	if (s_pBridge && s_pBridge->fpStencilInjectNow) {
		ID3D11DepthStencilState* curDSS = nullptr;
		UINT curRef = 0;
		ctx->OMGetDepthStencilState(&curDSS, &curRef);
		auto* modDSS = curDSS ? GetOrCreateModifiedDSS_OC(nullptr, curDSS) : nullptr;
		if (modDSS) {
			s_omDSSFPCount++;
			ctx->OMSetDepthStencilState(modDSS, curRef | 0x02);
			s_origDrawIndexedInstanced(ctx, indexCountPerInstance, instanceCount, startIndex, baseVertex, startInstance);
			ctx->OMSetDepthStencilState(curDSS, curRef);
			if (curDSS) curDSS->Release();

			static int s_fpLog2 = 0;
			if (s_fpLog2++ < 5)
				OOVR_LOGF("FPStencil: DrawIndexedInstanced FP inject #%d ref=%u→%u",
				    s_omDSSFPCount, curRef, curRef | 0x02);
			return;
		}
		if (curDSS) curDSS->Release();
	}
	s_origDrawIndexedInstanced(ctx, indexCountPerInstance, instanceCount, startIndex, baseVertex, startInstance);
}

static void InstallOMSetDSSHook()
{
	OCBridgeResourceSnapshot bridgeResources;
	const auto& activeBridgeResources = ReuseOrAcquireBridgeResourceSnapshot(bridgeResources);
	if (s_omSetDSSHooked ||
	    !activeBridgeResources.Ready())
		return;

	auto* ctx = activeBridgeResources.d3dContext;
	auto vtable = *reinterpret_cast<void***>(ctx);

	MH_STATUS st = MH_Initialize();
	if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) return;

	// Hook DrawIndexed (slot 12) AND DrawIndexedInstanced (slot 20)
	// OMSetDSS is NOT hooked — MinHook passthrough broke game's stencil writes.
	// Instead, DSS is set via ctx->OMSetDepthStencilState() inside draw hooks.
	void* drawTarget = vtable[12];
	st = MH_CreateHook(drawTarget, (void*)&Hook_DrawIndexed_OC, (void**)&s_origDrawIndexed);
	if (st == MH_OK) st = MH_EnableHook(drawTarget);
	if (st != MH_OK) {
		OOVR_LOGF("FPStencil: MH_CreateHook DrawIndexed failed (%d) at %p", (int)st, drawTarget);
	} else {
		OOVR_LOGF("FPStencil: DrawIndexed MinHook at %p", drawTarget);
	}

	void* drawInstTarget = vtable[20]; // DrawIndexedInstanced
	st = MH_CreateHook(drawInstTarget, (void*)&Hook_DrawIndexedInstanced_OC, (void**)&s_origDrawIndexedInstanced);
	if (st == MH_OK) st = MH_EnableHook(drawInstTarget);
	if (st != MH_OK) {
		OOVR_LOGF("FPStencil: MH_CreateHook DrawIndexedInstanced failed (%d) at %p", (int)st, drawInstTarget);
	} else {
		OOVR_LOGF("FPStencil: DrawIndexedInstanced MinHook at %p", drawInstTarget);
	}

	s_omSetDSSHooked = true;
}

// ── OMSetRenderTargets hook: detect FP DS binding and copy when unbound ──
using OMSetRT_fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
static OMSetRT_fn s_origOMSetRT = nullptr;
static bool s_fpDSWasBound = false; // true when FP DS was bound last OMSetRT call
static bool s_fpRTUAVCall = false;  // true when Hook_OMSetRenderTargets is called from RTUAV wrapper
static bool s_afwNativeProbeQueried = false; // inert in runs without the opt-in probe

// The output-merger hook scopes AFW raster suppression to the live bridge
// kMAIN depth target. Rasterizer and scissor state are restored on every exit.
static void UpdateAFWRasterScopeForTarget(ID3D11DeviceContext* ctx, bool isMainDepth);

static void STDMETHODCALLTYPE Hook_OMSetRenderTargets(
    ID3D11DeviceContext* ctx, UINT numViews, ID3D11RenderTargetView* const* ppRTVs, ID3D11DepthStencilView* pDSV)
{
	if (!s_fpRTUAVCall) RDMRenderScope::NotifyBeforeDepthStateBoundary(ctx);
	// Invalidate the previous target classification on EVERY binding, including
	// the diagnostic early return. A new frame/target cannot inherit a UI lease.
	s_uiProducerBound=false;
	// Do not let original-shader diagnostic scratch depth impersonate Skyrim's
	// same-sized FP depth buffer or trigger its readbacks/first-person state.
	if (pDSV && s_afwNativeProbeQueried) {
		ID3D11Resource* resource = nullptr;
		pDSV->GetResource(&resource);
		uint32_t tag = 0; UINT size = sizeof(tag);
		const bool diagnostic = resource && SUCCEEDED(resource->GetPrivateData(
		    afw_native_probe::PrivateDepthGuid, &size, &tag)) && size == sizeof(tag) && tag == 1;
		if (resource) resource->Release();
		if (diagnostic) {
			if (!s_fpRTUAVCall) s_origOMSetRT(ctx,numViews,ppRTVs,pDSV);
			UpdateAFWRasterScopeForTarget(ctx,false);
			return;
		}
	}
	// Check if the DSV being bound is the FP DS or the main DS
	bool isMainDS = false;
	OCBridgeResourceSnapshot bridgeResources;
	const auto& activeBridgeResources = ReuseOrAcquireBridgeResourceSnapshot(bridgeResources);
	if (s_pBridge &&
	    !s_pBridge->isMainMenu &&
	    !s_pBridge->isLoadingScreen &&
	    activeBridgeResources.Ready() &&
	    activeBridgeResources.depthTexture) {
		ID3D11Texture2D* mainDS = activeBridgeResources.depthTexture;
		ID3D11Texture2D* dsvTex = nullptr;

		if (pDSV) {
			ID3D11Resource* res = nullptr;
			pDSV->GetResource(&res);
			if (res) {
				res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&dsvTex);
				res->Release();
			}
		}

		// Only experimental ASW consumes this legacy private-depth copy.
		// AFW uses explicit renderer coverage; matching any same-sized non-main
		// DS here misidentifies retained depth/shadow targets and reallocates a
		// full-SBS copy repeatedly. Keep main-target/raster-scope tracking below.
		const bool useFirstPersonDepth = oovr_global_configuration.ASWEnabled()
			&& oovr_global_configuration.aswExperimentalMode;
		bool isFPDS = false;
		if (dsvTex) {
			D3D11_TEXTURE2D_DESC td, mainDesc;
			dsvTex->GetDesc(&td);
			mainDS->GetDesc(&mainDesc);
			static int s_omLog = 0;
			if (s_omLog < 20) {
				s_omLog++;
				OOVR_LOGF("OMRT_DSV: %p %ux%u fmt=%u (mainDS=%p %ux%u fmt=%u) same=%d",
				    dsvTex, td.Width, td.Height, td.Format,
				    mainDS, mainDesc.Width, mainDesc.Height, mainDesc.Format,
				    (int)(dsvTex == mainDS));
			}
			isMainDS = dsvTex == mainDS;
			if (useFirstPersonDepth && !isMainDS) {
				isFPDS = (td.Width == mainDesc.Width && td.Height == mainDesc.Height
				    && td.Format == mainDesc.Format);
			}

			// First time seeing FP DS: capture the pointer
			if (isFPDS && dsvTex != s_fpDepthStencilTex) {
				if (s_fpDepthStencilTex) s_fpDepthStencilTex->Release();
				s_fpDepthStencilTex = dsvTex;
				dsvTex->AddRef(); // we keep a ref via s_fpDepthStencilTex
				if (s_fpDepthCopy) { s_fpDepthCopy->Release(); s_fpDepthCopy = nullptr; }
				if (s_fpDepthSRV) { s_fpDepthSRV->Release(); s_fpDepthSRV = nullptr; }
				s_fpDepthMaskSerial = UINT64_MAX;
				OOVR_LOGF("FPDepth: Captured FP DS %p %ux%u (mainDS=%p)",
				    dsvTex, td.Width, td.Height, mainDS);
			}
		}

		// When FP DS was bound and is now being UNBOUND: copy depth data.
		// This is the exact moment after FP draws complete.
		if (useFirstPersonDepth && s_fpDSWasBound && !isFPDS && s_fpDepthStencilTex) {
			// Create copy texture once
			if (!s_fpDepthCopy) {
				D3D11_TEXTURE2D_DESC fpDesc;
				s_fpDepthStencilTex->GetDesc(&fpDesc);
				D3D11_TEXTURE2D_DESC copyDesc = fpDesc;
				copyDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
				copyDesc.MiscFlags = 0;
				ID3D11Device* dev = nullptr;
				ctx->GetDevice(&dev);
				if (dev) {
					dev->CreateTexture2D(&copyDesc, nullptr, &s_fpDepthCopy);
					dev->Release();
					if (s_fpDepthCopy)
						OOVR_LOGF("FPDepth: Copy texture %ux%u created", fpDesc.Width, fpDesc.Height);
				}
			}
			if (s_fpDepthCopy) {
				ctx->CopyResource(s_fpDepthCopy, s_fpDepthStencilTex);
				++s_fpDepthCopySerial;

				// One-shot readback to verify
				static int s_readback = 0;
				if (s_readback++ == 200) {
					D3D11_TEXTURE2D_DESC rd;
					s_fpDepthStencilTex->GetDesc(&rd);
					D3D11_TEXTURE2D_DESC stg = {};
					stg.Width = rd.Width; stg.Height = rd.Height;
					stg.MipLevels = 1; stg.ArraySize = 1;
					stg.Format = rd.Format; stg.SampleDesc.Count = 1;
					stg.Usage = D3D11_USAGE_STAGING;
					stg.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
					ID3D11Device* dev = nullptr;
					ctx->GetDevice(&dev);
					if (dev) {
						ID3D11Texture2D* cpu = nullptr;
						if (SUCCEEDED(dev->CreateTexture2D(&stg, nullptr, &cpu))) {
							ctx->CopyResource(cpu, s_fpDepthStencilTex);
							D3D11_MAPPED_SUBRESOURCE m;
							if (SUCCEEDED(ctx->Map(cpu, 0, D3D11_MAP_READ, 0, &m))) {
								int nz = 0, zeros = 0;
								const uint8_t* data = (const uint8_t*)m.pData;
								uint32_t cx = rd.Width / 4, cy = rd.Height / 2;
								for (int i = 0; i < 1000; i++) {
									uint32_t x = cx + (i % 50) - 25;
									uint32_t y = cy + (i / 50) - 10;
									if (x >= rd.Width || y >= rd.Height) continue;
									const uint8_t* px = data + y * m.RowPitch + x * 4;
									uint32_t d24 = px[0] | (px[1] << 8) | (px[2] << 16);
									if (d24 == 0) zeros++;
									else nz++;
								}
								OOVR_LOGF("FPDepth OMRT readback: nonzero=%d zeros=%d (at FP→other transition)",
								    nz, zeros);
								ctx->Unmap(cpu, 0);
							}
							cpu->Release();
						}
						dev->Release();
					}
				}
			}
		}

		s_fpDSWasBound = useFirstPersonDepth && isFPDS;
		s_inFirstPersonPass = useFirstPersonDepth && isFPDS;
		if (dsvTex) dsvTex->Release();
	}

	// Only call original if this is a direct OMSetRenderTargets call (not from RTUAV wrapper).
	// The RTUAV wrapper calls its own original.
	if (!s_fpRTUAVCall)
		s_origOMSetRT(ctx, numViews, ppRTVs, pDSV);
	if (!s_fpRTUAVCall && ctx == s_sceneHookContext) {
		SyncVRSForRenderTargets(ctx, numViews, ppRTVs, pDSV);
		RDMRenderScope::NotifyTargets(ctx);
	}

	const bool stereoUI=s_pBridge && isMainDS && s_uiHistoryMode &&
	    s_uiGrantSequence.load(std::memory_order_acquire)==s_pBridge->afwControlSequence &&
	    s_uiLayers.ProducerTarget(ctx,s_pBridge->afwControlSequence,
	        reinterpret_cast<uint64_t>(activeBridgeResources.depthTexture),numViews,ppRTVs);
	s_uiProducerContext=ctx;s_uiProducerSequence=s_pBridge?s_pBridge->afwControlSequence:0;
	s_uiProducerBound=stereoUI;
	if(stereoUI) {
		static unsigned receipts=0;
		if(receipts++<6)OOVR_LOGF("AFW UI producer v30: seq=%u sharedMainDepth=1 exactUIOutput=1 stereoRaster=1 worldSkip=%u",
		    s_pBridge->afwControlSequence,s_pBridge->afwRenderSkipEnabled);
	}
	UpdateAFWRasterScopeForTarget(ctx, isMainDS && !stereoUI);
}

// ── Rasterizer/scissor hooks ──
using RSSetState_fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11RasterizerState*);
static RSSetState_fn s_origRSSetState = nullptr;
using RSSetScissorRects_fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, const D3D11_RECT*);
static RSSetScissorRects_fn s_origRSSetScissorRects = nullptr;

struct AFWRasterizerCacheEntry {
	ID3D11RasterizerState* original = nullptr;
	ID3D11RasterizerState* scissorEnabled = nullptr;
};
static AFWRasterizerCacheEntry s_afwRasterizerCache[64] = {};
static UINT s_afwRasterizerCacheCount = 0;
static bool s_afwRasterScopeActive = false;
static ID3D11DeviceContext* s_afwRasterScopeContext = nullptr;
static D3D11_RECT s_afwRasterTargetRect = {};
static ID3D11RasterizerState* s_afwLastRequestedRasterizer = nullptr;
static bool s_afwLastRequestedRasterizerUsedScissor = false;
static D3D11_RECT s_afwLastRequestedScissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
static UINT s_afwLastRequestedScissorCount = 0;

static bool AFWRasterSuppressionRequested()
{
	return s_pBridge
		&& s_pBridge->afwRenderSkipEnabled != 0
		&& s_pBridge->afwRenderEye < 2
		&& !s_pBridge->isMainMenu
		&& !s_pBridge->isLoadingScreen
		&& !AFWMenuBlocksWorld();
}

// The game still submits both eye textures when AFW suppresses one eye's main
// raster work. Upscalers must follow the same authoritative-eye selection or
// they would spend a full evaluation on the intentionally omitted eye.
static bool AFWSingleEyeRenderActive()
{
	return oovr_global_configuration.AFWEnabled()
		&& oovr_global_configuration.AFWRenderSkip()
		&& s_pBridge && s_pBridge->afwRenderEye < 2
		&& !s_pBridge->isMainMenu && !s_pBridge->isLoadingScreen && !AFWMenuBlocksWorld()
		// Native reference rendering is diagnostic only. Do not turn AFW's
		// continuous native/warp DLSS history into two independent histories.
		&& (AFWRasterSuppressionRequested()
		    || (g_aswProvider && g_aswProvider->NativeCaptureArmed()));
}

static bool AFWOmittedSubmitEye(int eye)
{
	return AFWSingleEyeRenderActive()
		&& static_cast<uint32_t>(eye) != s_pBridge->afwRenderEye;
}

static ID3D11RasterizerState* GetAFWScissorRasterizer(ID3D11RasterizerState* original)
{
	if (!original)
		return nullptr;

	D3D11_RASTERIZER_DESC desc = {};
	original->GetDesc(&desc);
	if (desc.ScissorEnable)
		return original;

	for (UINT i = 0; i < s_afwRasterizerCacheCount; ++i) {
		if (s_afwRasterizerCache[i].original == original)
			return s_afwRasterizerCache[i].scissorEnabled;
	}
	if (s_afwRasterizerCacheCount >= _countof(s_afwRasterizerCache))
		return original;

	ID3D11Device* device = nullptr;
	original->GetDevice(&device);
	if (!device)
		return original;
	desc.ScissorEnable = TRUE;
	ID3D11RasterizerState* enabled = nullptr;
	const HRESULT hr = device->CreateRasterizerState(&desc, &enabled);
	device->Release();
	if (FAILED(hr) || !enabled)
		return original;

	original->AddRef();
	s_afwRasterizerCache[s_afwRasterizerCacheCount++] = { original, enabled };
	OOVR_LOGF("AFW EyeSkip: cloned rasterizer %p -> %p with scissor enabled (cache=%u)",
		original, enabled, s_afwRasterizerCacheCount);
	return enabled;
}

static void RememberAFWRasterizer(ID3D11RasterizerState* rasterizer)
{
	s_afwLastRequestedRasterizerUsedScissor = false;
	if (rasterizer) {
		D3D11_RASTERIZER_DESC desc = {};
		rasterizer->GetDesc(&desc);
		s_afwLastRequestedRasterizerUsedScissor = desc.ScissorEnable != FALSE;
	}
	if (rasterizer)
		rasterizer->AddRef();
	if (s_afwLastRequestedRasterizer)
		s_afwLastRequestedRasterizer->Release();
	s_afwLastRequestedRasterizer = rasterizer;
}

static void RememberAFWScissors(UINT count, const D3D11_RECT* scissors)
{
	if (!scissors)
		count = 0;
	if (count > D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE)
		count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
	s_afwLastRequestedScissorCount = count;
	for (UINT i = 0; i < count; ++i)
		s_afwLastRequestedScissors[i] = scissors[i];
}

static D3D11_RECT GetAFWEyeRect()
{
	D3D11_RECT eye = s_afwRasterTargetRect;
	const LONG middle = eye.left + (eye.right - eye.left) / 2;
	if (s_pBridge && s_pBridge->afwRenderEye == 0)
		eye.right = middle;
	else
		eye.left = middle;
	return eye;
}

extern "C" __declspec(dllexport) bool __cdecl OCUAFWNativeSceneDepthEnabledV1()
{
	return oovr_global_configuration.AFWEnabled() && oovr_global_configuration.AFWRenderSkip()
	    && oovr_global_configuration.AFWNativeSceneDepth();
}

extern "C" __declspec(dllexport) bool __cdecl OCUAFWDepthProvenanceActiveV1(
    ID3D11DeviceContext* ctx, uint32_t sequence)
{
	return s_depthProvenanceCapture.Active() && ctx == s_depthProvenanceContext
	    && sequence == s_depthProvenanceSequence;
}

extern "C" __declspec(dllexport) void __cdecl OCUAFWDepthProvenanceObserveV1(
    ID3D11DeviceContext* ctx, uint32_t sequence, uint32_t kind)
{
	if (!OCUAFWDepthProvenanceActiveV1(ctx, sequence) || kind > 5) return;
	static constexpr const char* kinds[]{"world-DrawIndexed", "world-Draw", "world-DrawIndexedInstanced",
	    "world-DrawInstanced", "world-DrawIndexedInstancedIndirect", "world-DrawInstancedIndirect"};
	s_depthProvenanceCapture.ObserveDraw(ctx, false, kinds[kind], s_afwLastRequestedRasterizer);
}

extern "C" __declspec(dllexport) HRESULT __cdecl OCUAFWNativeSceneDepthDrawV1(
    ID3D11DeviceContext* ctx, const afw_scene_depth::RequestV1* request)
{
	if (!request || !afw_scene_depth::Valid(*request) || !ctx) return E_INVALIDARG;
	static thread_local bool issuing = false;
	if (issuing || !OCUAFWNativeSceneDepthEnabledV1() || !s_afwRasterScopeActive ||
	    s_afwRasterScopeContext != ctx || !AFWRasterSuppressionRequested() ||
	    s_pBridge->status != 1 || s_pBridge->fpStencilInjectNow ||
	    request->sequence != s_pBridge->afwControlSequence ||
	    !s_origRSSetState || !s_origRSSetScissorRects) return S_FALSE;
	OCBridgeResourceSnapshot bridgeResources;
	const auto& active = ReuseOrAcquireBridgeResourceSnapshot(bridgeResources);
	if (s_nativeRuntimeActive && !ValidateAFWNativeHistoryDomain(ctx,request->sequence,active))
		return S_FALSE;
	if (!active.Ready() || reinterpret_cast<uint64_t>(active.depthTexture) != request->mainDepthIdentity)
		return S_FALSE;
	const auto reject = afw_scene_depth::Classify(ctx,request->mainDepthIdentity);
	static uint64_t accepted=0;
	static uint64_t rejected[static_cast<size_t>(afw_scene_depth::Reject::Count)]{};
	if (reject != afw_scene_depth::Reject::None) {
		const auto i=static_cast<size_t>(reject);
		if (++rejected[i] <= 3)
			OOVR_LOGF("AFW NativeSceneDepth: rejected reason=%u seq=%u (ordinary AFW draw retained)",
			    static_cast<unsigned>(reject),request->sequence);
		return S_FALSE;
	}
	struct Guard { bool& value; Guard(bool& v):value(v){value=true;} ~Guard(){value=false;} } guard(issuing);
	// Observe inside Issue, after the original raster is installed. The original
	// callback still runs exactly once; no diagnostic rendering exception is granted.
	struct ObservedCall { ID3D11DeviceContext* context; const afw_scene_depth::RequestV1* original; };
	ObservedCall observedCall{ctx, request};
	afw_scene_depth::RequestV1 observed = *request;
	if (OCUAFWDepthProvenanceActiveV1(ctx, request->sequence)) {
		observed.user = &observedCall;
		observed.draw = [](void* user) {
			const auto& call = *static_cast<ObservedCall*>(user);
			s_depthProvenanceCapture.ObserveDraw(call.context, true, "retained-Utility",
			    s_afwLastRequestedRasterizer);
			call.original->draw(call.original->user);
		};
	}
	const auto result=afw_scene_depth::Issue(ctx,observed,s_afwLastRequestedRasterizer,
	    s_afwLastRequestedScissorCount,s_afwLastRequestedScissors,s_origRSSetState,s_origRSSetScissorRects);
	if (result == S_OK && (++accepted <= 6 || accepted % 100000 == 0))
		OOVR_LOGF("AFW NativeSceneDepth: retained original stereo depth draw seq=%u worldEye=%u total=%llu; color still skipped, visibility not certified",
		    request->sequence,s_pBridge->afwRenderEye,static_cast<unsigned long long>(accepted));
	return result;
}

extern "C" __declspec(dllexport) HRESULT __cdecl OCUAFWNativeShadowDrawV1(
    ID3D11DeviceContext* ctx, const afw_native_shadow::RequestV1* request)
{
	if (!request || !afw_native_shadow::Valid(*request) || !ctx) return E_INVALIDARG;
	static thread_local bool issuing=false;
	if (issuing || !s_nativeMaterialActive || request->sequence!=s_nativeMaterialSequence ||
	    !OCUAFWNativeSceneDepthEnabledV1() || !s_afwRasterScopeActive || s_afwRasterScopeContext!=ctx ||
	    !AFWRasterSuppressionRequested() || s_pBridge->status!=1 || s_pBridge->fpStencilInjectNow ||
	    request->sequence!=s_pBridge->afwControlSequence || !s_origRSSetState || !s_origRSSetScissorRects)return S_FALSE;
	OCBridgeResourceSnapshot snapshot;
	const auto& active=ReuseOrAcquireBridgeResourceSnapshot(snapshot);
	if (!active.Ready() || reinterpret_cast<uint64_t>(active.depthTexture)!=request->mainDepthIdentity)return S_FALSE;
	// Runtime grants additionally stay inside their original resource domain.
	if (s_nativeRuntimeActive && !ValidateAFWNativeHistoryDomain(ctx,request->sequence,active))return S_FALSE;
	// Independently learned at the original player reader, not an arbitrary
	// target supplied by the caller. SKSE additionally requires current original
	// depth/shadow clears, retained depth and the Utility producer scope.
	const auto reason=s_nativeShadowReader.Classify(ctx,*request);
	if (reason!=afw_native_shadow::Reject::None)return S_FALSE;
	struct Guard {bool& b;Guard(bool& v):b(v){b=true;}~Guard(){b=false;}} guard(issuing);
	const auto hr=afw_scene_depth::Issue(ctx,request->Original(),s_afwLastRequestedRasterizer,
	    s_afwLastRequestedScissorCount,s_afwLastRequestedScissors,s_origRSSetState,s_origRSSetScissorRects);
	static uint64_t issued=0;
	if (hr==S_OK && (++issued<=6 || issued%1000==0))
		OOVR_LOGF("AFW NativeShadow: retained original shadow-mask draw seq=%u worldEye=%u total=%llu; exact reader resource, world color still skipped",
		    request->sequence,s_pBridge->afwRenderEye,static_cast<unsigned long long>(issued));
	return hr;
}

extern "C" __declspec(dllexport) HRESULT __cdecl OCUAFWNativeMaterialDrawV1(
    ID3D11DeviceContext* ctx, const afw_native_material::RequestV1* request)
{
	if (!request || !afw_scene_depth::Valid(*request) || !ctx) return E_INVALIDARG;
	static thread_local bool issuing=false;
	if (issuing || !s_nativeMaterialActive || request->sequence!=s_nativeMaterialSequence ||
	    !OCUAFWNativeSceneDepthEnabledV1() || !s_afwRasterScopeActive || s_afwRasterScopeContext!=ctx ||
	    !AFWRasterSuppressionRequested() || s_pBridge->status!=1 || s_pBridge->fpStencilInjectNow ||
	    request->sequence!=s_pBridge->afwControlSequence || !s_origRSSetState || !s_origRSSetScissorRects)return S_FALSE;
	OCBridgeResourceSnapshot snapshot;
	const auto& active=ReuseOrAcquireBridgeResourceSnapshot(snapshot);
	if (!active.Ready() || reinterpret_cast<uint64_t>(active.depthTexture)!=request->mainDepthIdentity)return S_FALSE;
	afw_native_material::Targets targets;
	if (s_nativeRuntimeActive && !ValidateAFWNativeHistoryDomain(ctx,request->sequence,active))return S_FALSE;
	const auto reason=afw_native_material::Classify(ctx,request->mainDepthIdentity,targets);
	static uint64_t rejected[static_cast<unsigned>(afw_native_material::Reject::Count)]{};
	if (reason!=afw_native_material::Reject::None) {
		if (++rejected[static_cast<unsigned>(reason)]<=3)
			OOVR_LOGF("AFW NativeMaterial: rejected reason=%u seq=%u",static_cast<unsigned>(reason),request->sequence);
		return S_FALSE;
	}
	static afw_native_material::Epoch epoch;
	const auto prepared=epoch.Prepare(ctx,*request,s_pBridge->afwRenderEye,targets);
	if (prepared!=S_OK) return prepared;
	s_nativeShadowReader.Observe(ctx,request->sequence,request->mainDepthIdentity,targets.width,targets.height);
	struct Guard { bool& b;Guard(bool& v):b(v){b=true;}~Guard(){b=false;} } guard(issuing);
	const auto hr=afw_scene_depth::Issue(ctx,*request,s_afwLastRequestedRasterizer,
	    s_afwLastRequestedScissorCount,s_afwLastRequestedScissors,s_origRSSetState,s_origRSSetScissorRects);
	static uint64_t issued=0;
	if (hr==S_OK && (++issued<=6 || issued%5000==0))
		OOVR_LOGF("AFW NativeMaterial: original player draw seq=%u worldEye=%u total=%llu epochs=%llu; game-owned clears, original downstream shading, no native-layer consumer",
		    request->sequence,s_pBridge->afwRenderEye,static_cast<unsigned long long>(issued),static_cast<unsigned long long>(epoch.epochs));
	return hr;
}

extern "C" __declspec(dllexport) HRESULT __cdecl OCUAFWNativeImageSpaceDrawV1(
    ID3D11DeviceContext* ctx,const afw_native_image_space::RequestV1* request)
{
	if (!request || !afw_native_image_space::Valid(*request) || !ctx) return E_INVALIDARG;
	static thread_local bool issuing=false;
	if (issuing || !s_nativeMaterialActive || !s_nativeHandsVisible || request->sequence!=s_nativeMaterialSequence ||
	    !OCUAFWNativeSceneDepthEnabledV1() || !s_afwRasterScopeActive || s_afwRasterScopeContext!=ctx ||
	    !AFWRasterSuppressionRequested() || s_pBridge->status!=1 || s_pBridge->fpStencilInjectNow ||
	    request->sequence!=s_pBridge->afwControlSequence || !s_origRSSetState || !s_origRSSetScissorRects)return S_FALSE;
	OCBridgeResourceSnapshot snapshot;
	const auto& active=ReuseOrAcquireBridgeResourceSnapshot(snapshot);
	if (!active.Ready() || reinterpret_cast<uint64_t>(active.depthTexture)!=request->mainDepthIdentity)return S_FALSE;
	if (s_nativeRuntimeActive && !ValidateAFWNativeHistoryDomain(ctx,request->sequence,active))return S_FALSE;
	struct Guard {bool& value;explicit Guard(bool& v):value(v){value=true;}~Guard(){value=false;}} guard(issuing);
	afw_native_image_space::Reject reason=afw_native_image_space::Reject::None;
	const auto result=afw_native_image_space::Issue(ctx,*request,s_afwLastRequestedRasterizer,
	    s_afwLastRequestedScissorCount,s_afwLastRequestedScissors,s_origRSSetState,s_origRSSetScissorRects,&reason);
	// Separate counters keep the first HDR receipts from hiding the newly
	// scoped fog pass. Valid() has already excluded None/unknown enum values.
	static uint64_t accepted[4]{};
	static uint64_t rejected[4][static_cast<unsigned>(afw_native_image_space::Reject::Count)]{};
	const auto pass=static_cast<unsigned>(request->pass);
	if (result==S_OK) {
		if (++accepted[pass]<=6)
			OOVR_LOGF("AFW NativeImageSpace: retained original %s transfer seq=%u worldEye=%u pass=%u total=%llu; original raster/stencil, world color still skipped",
			    request->pass==afw_native_image_space::Pass::SAOCompositeFog?"Fog":"HDR",
			    request->sequence,s_pBridge->afwRenderEye,pass,static_cast<unsigned long long>(accepted[pass]));
	} else if (reason!=afw_native_image_space::Reject::None && ++rejected[pass][static_cast<unsigned>(reason)]<=3) {
		OOVR_LOGF("AFW NativeImageSpace: rejected reason=%u seq=%u pass=%u (ordinary AFW draw retained)",
		    static_cast<unsigned>(reason),request->sequence,static_cast<unsigned>(request->pass));
	}
	return result;
}

extern "C" __declspec(dllexport) HRESULT __cdecl OCUAFWNativeCoverageDrawV1(
    ID3D11DeviceContext* ctx,const afw_native_coverage::RequestV1* request)
{
	if (!request || !afw_native_coverage::Valid(*request) || !ctx) return E_INVALIDARG;
	const auto& r=request->original;
	static thread_local bool issuing=false;
	if (issuing || !s_nativeMaterialActive || r.sequence!=s_nativeMaterialSequence ||
	    !OCUAFWNativeSceneDepthEnabledV1() || !s_afwRasterScopeActive || s_afwRasterScopeContext!=ctx ||
	    !AFWRasterSuppressionRequested() || s_pBridge->status!=1 || s_pBridge->fpStencilInjectNow ||
	    r.sequence!=s_pBridge->afwControlSequence || !s_origRSSetState || !s_origRSSetScissorRects || !s_origOMSetRT)return S_FALSE;
	OCBridgeResourceSnapshot snapshot;
	const auto& active=ReuseOrAcquireBridgeResourceSnapshot(snapshot);
	if (!active.Ready() || reinterpret_cast<uint64_t>(active.depthTexture)!=r.mainDepthIdentity)return S_FALSE;
	if (s_nativeRuntimeActive && !ValidateAFWNativeHistoryDomain(ctx,r.sequence,active))return S_FALSE;
	afw_native_material::Targets targets;
	if (!afw_native_coverage::Classify(ctx,*request,targets))return S_FALSE;
	static afw_native_material::Epoch epoch;
	const auto prepared=epoch.Prepare(ctx,r,s_pBridge->afwRenderEye,targets);
	if (prepared!=S_OK)return prepared;
	struct Guard{bool& b;Guard(bool& v):b(v){b=true;}~Guard(){b=false;}}guard(issuing);
	return afw_native_coverage::Issue(ctx,*request,s_afwLastRequestedRasterizer,
	    s_afwLastRequestedScissorCount,s_afwLastRequestedScissors,s_origRSSetState,s_origRSSetScissorRects,s_origOMSetRT);
}

extern "C" __declspec(dllexport) HRESULT __cdecl OCUAFWQueryGameRasterV1(
    ID3D11DeviceContext* ctx, afw_native_probe::RasterV1* state)
{
	if (!state || !afw_native_probe::Valid(*state) || !ctx) return E_INVALIDARG;
	if (!s_afwRasterScopeActive || s_afwRasterScopeContext != ctx ||
	    !AFWRasterSuppressionRequested() || state->sequence != s_pBridge->afwControlSequence ||
	    ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return S_FALSE;
	ID3D11DepthStencilView* dsv = nullptr;
	ctx->OMGetRenderTargets(0, nullptr, &dsv);
	ID3D11Resource* resource = nullptr;
	if (dsv) { dsv->GetResource(&resource); dsv->Release(); }
	const bool matches = resource && reinterpret_cast<uint64_t>(resource) == state->mainDepthIdentity;
	if (resource) resource->Release();
	if (!matches) return S_FALSE;
	s_afwNativeProbeQueried = true;
	state->rasterizer = s_afwLastRequestedRasterizer;
	if (state->rasterizer) state->rasterizer->AddRef();
	state->worldEye = s_pBridge->afwRenderEye;
	state->scissorCount = s_afwLastRequestedScissorCount;
	for (UINT i = 0; i < state->scissorCount; ++i) state->scissors[i] = s_afwLastRequestedScissors[i];
	return S_OK;
}

static void ApplyAFWScissors(ID3D11DeviceContext* ctx)
{
	if (!ctx || !s_origRSSetScissorRects || !s_afwRasterScopeActive)
		return;

	const D3D11_RECT eye = GetAFWEyeRect();
	// A rasterizer that originally had scissoring disabled may coexist with any
	// stale rectangle left by an earlier pass. Skyrim intentionally ignores that
	// rectangle. Once AFW enables scissoring on the cloned state, using the stale
	// value produces a camera/world-dependent shrinking window. Such states must
	// use the full rendered-eye half instead. Preserve game rectangles only for
	// states that originally opted into scissoring.
	if (!s_afwLastRequestedRasterizerUsedScissor) {
		s_origRSSetScissorRects(ctx, 1, &eye);
		return;
	}
	if (s_afwLastRequestedScissorCount == 0) {
		s_origRSSetScissorRects(ctx, 0, nullptr);
		return;
	}

	D3D11_RECT clipped[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
	for (UINT i = 0; i < s_afwLastRequestedScissorCount; ++i) {
		clipped[i] = s_afwLastRequestedScissors[i];
		if (eye.left > clipped[i].left) clipped[i].left = eye.left;
		if (eye.top > clipped[i].top) clipped[i].top = eye.top;
		if (eye.right < clipped[i].right) clipped[i].right = eye.right;
		if (eye.bottom < clipped[i].bottom) clipped[i].bottom = eye.bottom;
		if (clipped[i].right < clipped[i].left) clipped[i].right = clipped[i].left;
		if (clipped[i].bottom < clipped[i].top) clipped[i].bottom = clipped[i].top;
	}
	s_origRSSetScissorRects(ctx, s_afwLastRequestedScissorCount, clipped);
}

static void RestoreAFWRasterScope()
{
	if (!s_afwRasterScopeActive || !s_afwRasterScopeContext)
		return;

	if (s_origRSSetState)
		s_origRSSetState(s_afwRasterScopeContext, s_afwLastRequestedRasterizer);
	if (s_origRSSetScissorRects)
		s_origRSSetScissorRects(s_afwRasterScopeContext,
			s_afwLastRequestedScissorCount,
			s_afwLastRequestedScissorCount ? s_afwLastRequestedScissors : nullptr);

	s_afwRasterScopeActive = false;
	s_afwRasterScopeContext = nullptr;
	s_afwLastRequestedScissorCount = 0;
	s_afwLastRequestedRasterizerUsedScissor = false;
	if (s_afwLastRequestedRasterizer) {
		s_afwLastRequestedRasterizer->Release();
		s_afwLastRequestedRasterizer = nullptr;
	}
}

static bool ActivateAFWRasterScope(ID3D11DeviceContext* ctx)
{
	if (!ctx || !s_origRSSetState || !s_origRSSetScissorRects
		|| !AFWRasterSuppressionRequested())
		return false;

	OCBridgeResourceSnapshot bridgeResources;
	const auto& activeBridgeResources = ReuseOrAcquireBridgeResourceSnapshot(bridgeResources);
	if (!activeBridgeResources.Ready() || !activeBridgeResources.depthTexture)
		return false;
	D3D11_TEXTURE2D_DESC targetDesc = {};
	activeBridgeResources.depthTexture->GetDesc(&targetDesc);

	if (s_afwRasterScopeActive && s_afwRasterScopeContext != ctx)
		RestoreAFWRasterScope();

	s_afwRasterTargetRect = { 0, 0, static_cast<LONG>(targetDesc.Width), static_cast<LONG>(targetDesc.Height) };
	if (!s_afwRasterScopeActive) {
		s_afwRasterScopeActive = true;
		s_afwRasterScopeContext = ctx;

		ID3D11RasterizerState* currentRasterizer = nullptr;
		ctx->RSGetState(&currentRasterizer);
		RememberAFWRasterizer(currentRasterizer);
		if (currentRasterizer)
			currentRasterizer->Release();

		UINT scissorCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
		D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
		ctx->RSGetScissorRects(&scissorCount, scissors);
		RememberAFWScissors(scissorCount, scissors);
	}

	ID3D11RasterizerState* enabled = GetAFWScissorRasterizer(s_afwLastRequestedRasterizer);
	s_origRSSetState(ctx, enabled);
	ApplyAFWScissors(ctx);
	s_afwMainEyeViewportActive = true;
	s_afwMainEyeViewport = s_pBridge->afwRenderEye;

	static int s_activationLogs = 0;
	if (s_activationLogs++ < 16) {
		const D3D11_RECT eye = GetAFWEyeRect();
		OOVR_LOGF("AFW EyeSkip: active kMAIN raster scope eye=%u target=%ux%u rect=(%ld,%ld)-(%ld,%ld) rs=%p",
			s_pBridge->afwRenderEye, targetDesc.Width, targetDesc.Height,
			eye.left, eye.top, eye.right, eye.bottom, enabled);
	}
	return true;
}

static void UpdateAFWRasterScopeForTarget(ID3D11DeviceContext* ctx, bool isMainDepth)
{
	if (!ctx || !s_origRSSetState || !s_origRSSetScissorRects)
		return;

	if (isMainDepth && AFWRasterSuppressionRequested()) {
		ActivateAFWRasterScope(ctx);
		return;
	}

	RestoreAFWRasterScope();
	s_afwMainEyeViewportActive = false;
}

static void STDMETHODCALLTYPE Hook_RSSetState(
	ID3D11DeviceContext* ctx, ID3D11RasterizerState* rasterizer)
{
	if (s_afwRasterScopeActive && s_afwRasterScopeContext == ctx
		&& AFWRasterSuppressionRequested()) {
		RememberAFWRasterizer(rasterizer);
		s_origRSSetState(ctx, GetAFWScissorRasterizer(rasterizer));
		ApplyAFWScissors(ctx);
		return;
	}
	if (s_afwRasterScopeActive && s_afwRasterScopeContext == ctx)
		RestoreAFWRasterScope();
	s_origRSSetState(ctx, rasterizer);
}

static void STDMETHODCALLTYPE Hook_RSSetScissorRects(
	ID3D11DeviceContext* ctx, UINT count, const D3D11_RECT* scissors)
{
	if (s_afwRasterScopeActive && s_afwRasterScopeContext == ctx
		&& AFWRasterSuppressionRequested()) {
		RememberAFWScissors(count, scissors);
		ApplyAFWScissors(ctx);
		return;
	}
	if (s_afwRasterScopeActive && s_afwRasterScopeContext == ctx)
		RestoreAFWRasterScope();
	s_origRSSetScissorRects(ctx, count, scissors);
}

static void InstallAFWRasterHooks(ID3D11Device* device)
{
	if (s_afwRasterHooksInstalled || !device)
		return;

	ID3D11DeviceContext* ctx = nullptr;
	device->GetImmediateContext(&ctx);
	if (!ctx)
		return;

	auto vtable = *reinterpret_cast<void***>(ctx);
	MH_STATUS st = MH_Initialize();
	if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
		OOVR_LOGF("AFW EyeSkip: MH_Initialize failed (%d)", (int)st);
		ctx->Release();
		return;
	}

	st = MH_CreateHook(vtable[43], (void*)&Hook_RSSetState, (void**)&s_origRSSetState);
	if (st == MH_OK)
		st = MH_EnableHook(vtable[43]);
	if (st != MH_OK) {
		OOVR_LOGF("AFW EyeSkip: RSSetState hook failed (%d) at %p", (int)st, vtable[43]);
	} else {
		OOVR_LOGF("AFW EyeSkip: RSSetState hooked at %p", vtable[43]);
	}

	if (st == MH_OK)
		st = MH_CreateHook(vtable[45], (void*)&Hook_RSSetScissorRects, (void**)&s_origRSSetScissorRects);
	if (st == MH_OK)
		st = MH_EnableHook(vtable[45]);
	if (st != MH_OK) {
		OOVR_LOGF("AFW EyeSkip: RSSetScissorRects hook failed (%d) at %p", (int)st, vtable[45]);
	} else {
		OOVR_LOGF("AFW EyeSkip: RSSetScissorRects hooked at %p", vtable[45]);
	}

	if (st == MH_OK) {
		s_afwRasterHooksInstalled = true;
		OOVR_LOGF("AFW EyeSkip: rasterizer/scissor hooks active");
	}
	ctx->Release();
}

// Get or create a depth SRV (R24_UNORM_X8_TYPELESS) on the FP depth-stencil texture.
// Uses the same depth extraction compute shader as the main depth path.
static ID3D11ShaderResourceView* GetOrCreateFPDepthSRV(ID3D11Device* device)
{
	if (!s_fpDepthCopy) return nullptr;
	if (s_fpDepthSRV) return s_fpDepthSRV;

	D3D11_TEXTURE2D_DESC td;
	s_fpDepthCopy->GetDesc(&td);

	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MipLevels = 1;

	HRESULT hr = device->CreateShaderResourceView(s_fpDepthCopy, &srvDesc, &s_fpDepthSRV);
	if (FAILED(hr)) {
		OOVR_LOGF("FPDepth: CreateSRV failed (hr=0x%08X)", hr);
		return nullptr;
	}
	OOVR_LOGF("FPDepth: SRV created for FP DS %ux%u", td.Width, td.Height);
	return s_fpDepthSRV;
}

static bool EnsureFPDepthMaskResources(ID3D11Device* device,
    uint32_t width, uint32_t height)
{
	if (!device || width == 0 || height == 0)
		return false;
	if (!s_fpDepthMaskCS) {
		ID3DBlob* blob = nullptr;
		if (!CompileOrLoadCached(s_fpDepthMaskHLSL,
		        sizeof(s_fpDepthMaskHLSL) - 1,
		        "CS_FirstPersonDepthMask", "cs_5_0", 0, &blob))
			return false;
		const HRESULT hr = device->CreateComputeShader(blob->GetBufferPointer(),
		    blob->GetBufferSize(), nullptr, &s_fpDepthMaskCS);
		blob->Release();
		if (FAILED(hr)) {
			OOVR_LOGF("FPDepth: Create first-person mask shader failed (hr=0x%08X)", hr);
			return false;
		}
	}

	if (s_fpDepthMask && s_fpDepthMaskWidth == width
	    && s_fpDepthMaskHeight == height)
		return true;
	if (s_fpDepthMaskUAV) {
		s_fpDepthMaskUAV->Release();
		s_fpDepthMaskUAV = nullptr;
	}
	if (s_fpDepthMask) {
		s_fpDepthMask->Release();
		s_fpDepthMask = nullptr;
	}

	D3D11_TEXTURE2D_DESC desc = {};
	desc.Width = width;
	desc.Height = height;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_R8_UINT;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
	HRESULT hr = device->CreateTexture2D(&desc, nullptr, &s_fpDepthMask);
	if (FAILED(hr)) {
		OOVR_LOGF("FPDepth: Create R8 mask %ux%u failed (hr=0x%08X)",
		    width, height, hr);
		return false;
	}
	D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
	uavDesc.Format = DXGI_FORMAT_R8_UINT;
	uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
	hr = device->CreateUnorderedAccessView(s_fpDepthMask, &uavDesc,
	    &s_fpDepthMaskUAV);
	if (FAILED(hr)) {
		OOVR_LOGF("FPDepth: Create R8 mask UAV failed (hr=0x%08X)", hr);
		s_fpDepthMask->Release();
		s_fpDepthMask = nullptr;
		return false;
	}
	s_fpDepthMaskWidth = width;
	s_fpDepthMaskHeight = height;
	s_fpDepthMaskSerial = UINT64_MAX;
	OOVR_LOGF("FPDepth: authoritative R8 first-person mask %ux%u created",
	    width, height);
	return true;
}

static bool ExtractFPDepthMask(ID3D11DeviceContext* context,
    ID3D11ShaderResourceView* depthSRV, uint32_t width, uint32_t height)
{
	if (!context || !depthSRV || !s_fpDepthMaskCS || !s_fpDepthMaskUAV)
		return false;

	ID3D11ComputeShader* oldCS = nullptr;
	ID3D11ShaderResourceView* oldSRV = nullptr;
	ID3D11UnorderedAccessView* oldUAV = nullptr;
	context->CSGetShader(&oldCS, nullptr, nullptr);
	context->CSGetShaderResources(0, 1, &oldSRV);
	context->CSGetUnorderedAccessViews(0, 1, &oldUAV);

	context->CSSetShader(s_fpDepthMaskCS, nullptr, 0);
	context->CSSetShaderResources(0, 1, &depthSRV);
	context->CSSetUnorderedAccessViews(0, 1, &s_fpDepthMaskUAV, nullptr);
	context->Dispatch((width + 7) / 8, (height + 7) / 8, 1);

	ID3D11ShaderResourceView* nullSRV = nullptr;
	ID3D11UnorderedAccessView* nullUAV = nullptr;
	context->CSSetShaderResources(0, 1, &nullSRV);
	context->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
	context->CSSetShader(oldCS, nullptr, 0);
	context->CSSetShaderResources(0, 1, &oldSRV);
	context->CSSetUnorderedAccessViews(0, 1, &oldUAV, nullptr);
	if (oldCS) oldCS->Release();
	if (oldSRV) oldSRV->Release();
	if (oldUAV) oldUAV->Release();
	return true;
}

static bool InstallSceneTargetHooks(ID3D11Device* device)
{
	if (s_renderTargetHooksInstalled) return s_renderTargetHooksUsable;
	InstallAFWRasterHooks(device);

	ID3D11DeviceContext* ctx = nullptr;
	device->GetImmediateContext(&ctx);
	if (!ctx) return false;

	auto vtable = *reinterpret_cast<void***>(ctx);

	MH_STATUS st = MH_Initialize();
	if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
		OOVR_LOGF("FPDepth: MH_Initialize failed (%d)", (int)st);
		ctx->Release();
		return false;
	}

	// Hook OMSetRenderTargets (vtable slot 33)
	st = MH_CreateHook(vtable[33], (void*)&Hook_OMSetRenderTargets, (void**)&s_origOMSetRT);
	if (st == MH_OK) st = MH_EnableHook(vtable[33]);
	const bool rtReady=st==MH_OK;
	const bool omRTHookOk = st == MH_OK;
	if (st != MH_OK) {
		OOVR_LOGF("FPDepth: OMSetRenderTargets hook failed (%d)", (int)st);
	} else {
		OOVR_LOGF("FPDepth: OMSetRenderTargets hooked at %p", vtable[33]);
	}

	// Also hook OMSetRenderTargetsAndUnorderedAccessViews (vtable slot 34)
	// — many games use this variant instead of slot 33
	using OMSetRTUAV_fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*,
	    ID3D11DepthStencilView*, UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*);
	static OMSetRTUAV_fn s_origOMSetRTUAV = nullptr;
	// We'll forward to the same logic via a wrapper that extracts the DSV
	struct RTUAVHook {
		static void STDMETHODCALLTYPE Hook(ID3D11DeviceContext* ctx, UINT numRTVs,
		    ID3D11RenderTargetView* const* ppRTVs, ID3D11DepthStencilView* pDSV,
		    UINT uavStart, UINT numUAVs, ID3D11UnorderedAccessView* const* ppUAVs, const UINT* pInitial)
		{
			RDMRenderScope::NotifyBeforeDepthStateBoundary(ctx);
			if(numRTVs==D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) {
				// The sentinel does not unbind color/depth. Classify the actual
				// retained targets so a UAV-only update cannot lose the UI lease.
				s_origOMSetRTUAV(ctx,numRTVs,ppRTVs,pDSV,uavStart,numUAVs,ppUAVs,pInitial);
				ID3D11RenderTargetView* retained[8]{};ID3D11DepthStencilView* depth=nullptr;
				ctx->OMGetRenderTargets(8,retained,&depth);
				s_fpRTUAVCall=true;Hook_OMSetRenderTargets(ctx,8,retained,depth);s_fpRTUAVCall=false;
				if(ctx==s_sceneHookContext) { SyncVRSForRenderTargets(ctx,8,retained,depth); RDMRenderScope::NotifyTargets(ctx); }
				for(auto* view:retained)if(view)view->Release();if(depth)depth->Release();
				return;
			}
			s_fpRTUAVCall = true;
			Hook_OMSetRenderTargets(ctx, numRTVs, ppRTVs, pDSV);
			s_fpRTUAVCall = false;
			s_origOMSetRTUAV(ctx, numRTVs, ppRTVs, pDSV, uavStart, numUAVs, ppUAVs, pInitial);
			if (ctx != s_sceneHookContext) return;
			ocu_vrs_scope::WithRenderTargets(ctx, numRTVs, ppRTVs, pDSV,
			    [ctx](UINT count, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView* depth) {
				    SyncVRSForRenderTargets(ctx, count, views, depth);
				    RDMRenderScope::NotifyTargets(ctx);
			    });
		}
	};
	st = MH_CreateHook(vtable[34], (void*)&RTUAVHook::Hook, (void**)&s_origOMSetRTUAV);
	if (st == MH_OK) st = MH_EnableHook(vtable[34]);
	s_fpBindingsContext=ctx;s_fpBindingsReady=rtReady&&st==MH_OK;
	const bool omRTUAVHookOk = st == MH_OK;
	if (st != MH_OK) {
		OOVR_LOGF("FPDepth: OMSetRTAndUAV hook failed (%d)", (int)st);
	} else {
		OOVR_LOGF("FPDepth: OMSetRTAndUAV hooked at %p", vtable[34]);
	}

	s_renderTargetHooksInstalled = true;
	s_renderTargetHooksUsable = omRTHookOk && omRTUAVHookOk;
    if (s_renderTargetHooksUsable)
        RDMRenderScope::RegisterTargetObserver(vtable[33], vtable[34]);
	ctx->Release();
    return s_renderTargetHooksUsable;
}

// ── Stencil extraction resources ──
// Extract stencil channel from R24G8_TYPELESS depth-stencil into a separate R8_UINT texture.
// Used by ASW to identify hands/weapons/UI by stencil value instead of fragile depth threshold.
static ID3D11ComputeShader* s_stencilExtractCS = nullptr;
static ID3D11Texture2D* s_stencilR8 = nullptr;        // Full-size R8_UINT copy of stencil
static ID3D11UnorderedAccessView* s_stencilR8UAV = nullptr;
static ID3D11Texture2D* s_stencilStagingDS = nullptr;  // kept for fallback (unused with MinHook approach)
static ID3D11ShaderResourceView* s_stencilBridgeSRV = nullptr; // SRV on staging copy (X24_TYPELESS_G8_UINT)
static ID3D11Texture2D* s_stencilBridgeSRVTex = nullptr;       // Cached: which game tex was copied
static uint32_t s_stencilR8Width = 0;
static uint32_t s_stencilR8Height = 0;

static constexpr auto& s_depthExtractHLSL = afw_depth_extract::Shader;

// Stencil extraction shader: reads stencil channel via X24_TYPELESS_G8_UINT SRV → R8_UINT output.
// The SRV reads the 8-bit stencil from the G8 channel of R24G8_TYPELESS depth-stencil textures.
static constexpr char s_stencilExtractHLSL[] = R"HLSL(
Texture2D<uint2>       StencilIn  : register(t0);  // X24_TYPELESS_G8_UINT view
RWTexture2D<uint>      StencilOut : register(u0);  // R8_UINT output

[numthreads(8, 8, 1)]
void CS_StencilExtract(uint3 id : SV_DispatchThreadID)
{
    uint w, h;
    StencilOut.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    StencilOut[id.xy] = StencilIn.Load(int3(id.xy, 0)).y;
}
)HLSL";

// CPU-side stencil extraction: read R24G8 via staging texture, extract stencil byte,
// write to R8_UINT. Needed because X24_TYPELESS_G8_UINT SRV reads return 0 on some GPUs.
static ID3D11Texture2D* s_stencilCPUStagingTex = nullptr;  // STAGING texture for CPU readback
static uint32_t s_stencilCPUStagingW = 0, s_stencilCPUStagingH = 0;

static bool ExtractStencilCPU(ID3D11DeviceContext* context, ID3D11Device* device,
    ID3D11Texture2D* capturedDS, ID3D11Texture2D* outputR8,
    uint32_t width, uint32_t height)
{
	// Create/recreate CPU staging texture if needed
	if (!s_stencilCPUStagingTex || s_stencilCPUStagingW != width || s_stencilCPUStagingH != height) {
		if (s_stencilCPUStagingTex) { s_stencilCPUStagingTex->Release(); s_stencilCPUStagingTex = nullptr; }

		D3D11_TEXTURE2D_DESC td = {};
		td.Width = width;
		td.Height = height;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R24G8_TYPELESS;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_STAGING;
		td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

		HRESULT hr = device->CreateTexture2D(&td, nullptr, &s_stencilCPUStagingTex);
		if (FAILED(hr)) {
			OOVR_LOGF("StencilCPU: CreateTexture2D staging failed (hr=0x%08X)", hr);
			return false;
		}
		s_stencilCPUStagingW = width;
		s_stencilCPUStagingH = height;
		OOVR_LOGF("StencilCPU: Staging %ux%u created", width, height);
	}

	// Copy captured DS → CPU staging
	context->CopyResource(s_stencilCPUStagingTex, capturedDS);

	// Map, extract stencil bytes, write to R8_UINT via UpdateSubresource
	D3D11_MAPPED_SUBRESOURCE mapped;
	HRESULT hr = context->Map(s_stencilCPUStagingTex, 0, D3D11_MAP_READ, 0, &mapped);
	if (FAILED(hr))
		return false;

	// Allocate temporary buffer for R8 stencil data
	std::vector<uint8_t> stencilData(width * height);
	const uint8_t* src = static_cast<const uint8_t*>(mapped.pData);
	for (uint32_t y = 0; y < height; y++) {
		const uint8_t* row = src + y * mapped.RowPitch;
		for (uint32_t x = 0; x < width; x++) {
			// R24G8: 4 bytes per pixel, stencil is byte 3 (bits 24-31)
			stencilData[y * width + x] = row[x * 4 + 3];
		}
	}
	context->Unmap(s_stencilCPUStagingTex, 0);

	// Upload to R8_UINT output texture
	D3D11_BOX box = { 0, 0, 0, width, height, 1 };
	context->UpdateSubresource(outputR8, 0, &box, stencilData.data(), width, 0);

	return true;
}

#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
// ── Reactive mask compute shader ──
// Depth-edge detection: adds reactiveness at object silhouettes (tree branches
// against sky) to reduce FSR3/DLSS temporal ghosting on thin geometry.
static constexpr char s_reactiveMaskHLSL[] = R"HLSL(
Texture2D<float>       DepthIn     : register(t0);
Texture2D<float4>      ColorIn     : register(t1);
RWTexture2D<float>     ReactiveOut : register(u0);

cbuffer ReactiveCB : register(b0) {
    float4 edgeParams;       // base, depthEdgeBoost, depthEdgeThreshold, depthEdgeScale
    float4 depthColorParams; // depthFalloffStart, depthFalloffEnd, colorBoost, colorThreshold
    float4 colorParams;      // colorScale, colorWidth, colorHeight, unused
    int4   depthOffsetPx;    // depthOffset.xy, unused.zw
};

float Luma(float3 c) {
    return dot(c, float3(0.299, 0.587, 0.114));
}

[numthreads(8, 8, 1)]
void CS_ReactiveMask(uint3 id : SV_DispatchThreadID)
{
    uint w, h;
    ReactiveOut.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;

    int2 depthCoord = int2(id.xy) + depthOffsetPx.xy;
    float center = DepthIn.Load(int3(depthCoord, 0));
    float maxDiff = 0.0;
    static const int2 depthOffsets[8] = {
        int2(-1, 0), int2(1, 0), int2(0,-1), int2(0, 1),
        int2(-3, 0), int2(3, 0), int2(0,-3), int2(0, 3),
    };
    [unroll] for (int i = 0; i < 8; i++) {
        int2 coord = clamp(depthCoord + depthOffsets[i], depthOffsetPx.xy, depthOffsetPx.xy + int2(w-1, h-1));
        maxDiff = max(maxDiff, abs(center - DepthIn.Load(int3(coord, 0))));
    }
    float edge = saturate((maxDiff - edgeParams.z) * edgeParams.w) * edgeParams.y;

    float colorEdge = 0.0;
    uint colorW = (uint)colorParams.y;
    uint colorH = (uint)colorParams.z;
    if (depthColorParams.z > 0.0 && colorW > 0 && colorH > 0) {
        float2 colorScale = float2((float)colorW / (float)w, (float)colorH / (float)h);
        int2 cxy = clamp(int2((float2(id.xy) + 0.5) * colorScale), int2(0, 0), int2(colorW - 1, colorH - 1));
        float centerL = Luma(ColorIn.Load(int3(cxy, 0)).rgb);
        float maxLumaDiff = 0.0;
        static const int2 colorOffsets[8] = {
            int2(-1, 0), int2(1, 0), int2(0,-1), int2(0, 1),
            int2(-2, 0), int2(2, 0), int2(0,-2), int2(0, 2),
        };
        [unroll] for (int i = 0; i < 8; i++) {
            int2 coord = clamp(cxy + colorOffsets[i], int2(0, 0), int2(colorW - 1, colorH - 1));
            maxLumaDiff = max(maxLumaDiff, abs(centerL - Luma(ColorIn.Load(int3(coord, 0)).rgb)));
        }
        colorEdge = saturate((maxLumaDiff - depthColorParams.w) * colorParams.x) * depthColorParams.z;
    }

    // Distance falloff: reduce bias for distant pixels so the upscaler trusts
    // history more, counteracting jitter-induced wobble on mountains/landscapes.
    // Standard-Z: higher depth = farther. Falloff ramps from 1 to 0 between start..end.
    float distFade = (depthColorParams.y > depthColorParams.x)
        ? 1.0 - saturate((center - depthColorParams.x) / (depthColorParams.y - depthColorParams.x))
        : 1.0;

    ReactiveOut[id.xy] = min((edgeParams.x + edge + colorEdge) * distFade, 0.95);
}
)HLSL";
static ID3D11Buffer* s_reactiveMaskCB = nullptr;

#endif // OC_HAS_FSR3 || OC_HAS_DLSS (reactive mask)

// ── Camera MV resources (compute per-pixel camera motion from depth + pose deltas) ──
// Replaces Skyrim's zero-valued MVs for static geometry during character locomotion.
// Uses depth buffer + current/previous view-projection matrices to compute per-pixel
// screen-space motion in UV space — directly usable by FSR3 temporal upscaler.
static ID3D11ComputeShader* s_cameraMVCS = nullptr;
static ID3D11ComputeShader* s_temporalMVCS = nullptr;
static ID3D11Texture2D* s_cameraMVTex = nullptr;
static ID3D11UnorderedAccessView* s_cameraMVUAV = nullptr;
static ID3D11Texture2D* s_cameraMVResidualTex = nullptr;
static ID3D11UnorderedAccessView* s_cameraMVResidualUAV = nullptr;
static ID3D11Texture2D* s_cameraMVFallbackMaskTex = nullptr;
static ID3D11UnorderedAccessView* s_cameraMVFallbackMaskUAV = nullptr;
static ID3D11Buffer* s_cameraMVStatsBuffer = nullptr;
static ID3D11UnorderedAccessView* s_cameraMVStatsUAV = nullptr;
static ID3D11Buffer* s_cameraMVStatsReadback = nullptr;
static ID3D11ShaderResourceView* s_cameraMVDepthSRV = nullptr;
static ID3D11Texture2D* s_cameraMVDepthSRVTex = nullptr;
static ID3D11Buffer* s_cameraMVCB = nullptr;
static uint32_t s_cameraMVW = 0, s_cameraMVH = 0;

// Per-eye previous VP matrix for camera MV computation (column-major float[16])
static float s_prevVP[2][16] = {};
static bool s_hasPrevVP[2] = { false, false };

// Per-eye previous warp pose for computing warp-to-warp MVs (separate DLSS temporal history).
static XrPosef s_prevWarpPose[2] = {};
static bool s_hasPrevWarpPose[2] = { false, false };

#ifdef OC_HAS_DLSS
// Set only after this submitted eye successfully completed the normal DLSS
// evaluation. The authoritative AFW eye reuses that output instead of paying
// for a second warp-DLSS evaluation of identical current-frame color.
static bool s_dlssMainOutputFresh[2] = { false, false };
// AFW feeds each eye's normal DLSS handle on every game generation: a native
// authoritative input, then a reconstructed input, alternating. Track the real
// generation interval independently of the normal path, which only runs for
// each eye every other generation under render suppression.
static std::chrono::steady_clock::time_point s_dlssAFWLastFrameTime;
static float s_dlssAFWFrameDeltaMs = 11.1f;
#endif

#ifdef OC_HAS_FSR3
// Per-eye previous warp pose for FSR3's separate ASW temporal history.
static XrPosef s_fsr3PrevWarpPose[2] = {};
static bool s_fsr3HasPrevWarpPose[2] = { false, false };
#endif

// Per-eye warp DLSS jitter index (independent from game jitter)
static int s_warpJitterIndex[2] = { 0, 0 };

// Locomotion injection for camera MVs: world-space deltas.
// Skyrim uses camera-relative rendering (VP origin shifts with player each frame),
// so prevVP * inv(curVP) captures rotation but NOT camera translation.
// We inject the delta into curVP before computing clipToClip.
//
// Horizontal (dx, dy): from actorPos (PlayerCharacter::data.location) — captures
// stick locomotion. HMD horizontal tracking is small enough to ignore.
//
// Vertical (dz): from NiCamera::world.translate.z — the engine updates this each
// frame with the full camera world position: actorPos + eye height + walk-cycle
// camera bob + HMD physical tracking. Direct float read — no matrix extraction.
static float s_cmvPrevActorPos[3] = {};
static bool s_cmvHasPrevActorPos = false;
static float s_cmvPrevCamZ = 0.0f;  // Previous NiCamera::world.translate.z
static bool s_cmvHasPrevCamZ = false;
static float s_cmvLocoDx = 0.0f, s_cmvLocoDy = 0.0f, s_cmvLocoDz = 0.0f; // Shared: computed on eye 0, reused for eye 1

// AFW has its own camera-MV cadence. Keep this state separate from the DLSS/
// FSR path so combined locomotion + stick yaw works when no upscaler is active.
static float s_afwPrevActorPos[2] = {};
static bool s_afwHasPrevActorPos = false;
static float s_afwPrevCamZ = 0.0f;
static bool s_afwHasPrevCamZ = false;
static float s_afwLocoDx = 0.0f, s_afwLocoDy = 0.0f, s_afwLocoDz = 0.0f;

// Inject locomotion translation into a column-major VP matrix.
// adjustedVP = VP * T^{-1} where T = translation by (dx, dy, dz).
// In column-major column-vector convention, only column 3 changes:
//   VP[12+i] -= dx*VP[0+i] + dy*VP[4+i] + dz*VP[8+i]  for i in {0,1,2,3}
static void InjectLocoIntoVP(float vp[16], float dx, float dy, float dz)
{
	for (int i = 0; i < 4; i++) {
		vp[12 + i] -= dx * vp[0 + i] + dy * vp[4 + i] + dz * vp[8 + i];
	}
}

// Extract camera world position from NiCamera worldToCam (4x4 row-major with uniform scale).
// worldToCam = [s·R^T | -s·R^T·pos; row3]  where s = 1/worldScale (≈2 in Skyrim VR).
// pos[j] = -Σᵢ(M[i][j] · t[i]) / ||row0||²
static void ExtractCamPosFromW2C(const float* w, float outPos[3])
{
	// w is 16 floats row-major: w[row*4+col]
	float s2 = w[0] * w[0] + w[1] * w[1] + w[2] * w[2]; // ||row0||²
	if (s2 < 1e-6f) {
		outPos[0] = outPos[1] = outPos[2] = 0;
		return;
	}
	for (int j = 0; j < 3; j++) {
		// M^T column j dotted with translation column: Σᵢ M[i][j] * M[i][3]
		outPos[j] = -(w[0 * 4 + j] * w[3] + w[1 * 4 + j] * w[7] + w[2 * 4 + j] * w[11]) / s2;
	}
}

// Per-eye pose/fov captured in outer Invoke, consumed by camera MV in inner Invoke
static XrPosef s_fsr3EyePose[2] = {};
static XrFovf s_fsr3EyeFov[2] = {};

#include "LegacyCameraMotion.h"

#include "TemporalMVDilation.h"
#include "TemporalSkyMotionExtension.h"

static ID3D11ComputeShader* s_mvDilateCS = nullptr;
static ID3D11ComputeShader* s_mvDilateSkyCS = nullptr;
static ID3D11Texture2D* s_mvDilateTex = nullptr;         // Dilated MV output
static ID3D11UnorderedAccessView* s_mvDilateUAV = nullptr;
static ID3D11ShaderResourceView* s_mvDilateMVSRV = nullptr;   // SRV for undilated MVs (s_cameraMVTex)
static ID3D11ShaderResourceView* s_mvDilateDepthSRV = nullptr;
static ID3D11Texture2D* s_mvDilateDepthSRVTex = nullptr;
static ID3D11Buffer* s_mvDilateCB = nullptr;
static uint32_t s_mvDilateW = 0, s_mvDilateH = 0;

// Lazily compile the depth extraction CS and create output texture + UAV.
// Returns true if depth extraction is available.
static bool EnsureDepthExtractResources(ID3D11Device* device, uint32_t depthW, uint32_t depthH)
{
    if (!s_depthExtractBounds) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(afw_depth_extract::Bounds);
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(device->CreateBuffer(&desc, nullptr, &s_depthExtractBounds))) return false;
    }
	// Compile CS once
	if (!s_depthExtractCS) {
		ID3DBlob* blob = nullptr;
		if (!CompileOrLoadCached(afw_depth_extract::Shader, sizeof(afw_depth_extract::Shader) - 1,
		        "CS_DepthExtract", "cs_5_0", 0, &blob))
			return false;
		HRESULT hr = device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &s_depthExtractCS);
		blob->Release();
		if (FAILED(hr)) {
			OOVR_LOGF("DepthExtract: CreateComputeShader failed (hr=0x%08X)", hr);
			return false;
		}
	}

	// Create/recreate R32F output texture if dimensions changed
	if (!s_depthR32F || s_depthR32FWidth != depthW || s_depthR32FHeight != depthH) {
		if (s_depthR32FUAV) {
			s_depthR32FUAV->Release();
			s_depthR32FUAV = nullptr;
		}
		if (s_depthR32F) {
			s_depthR32F->Release();
			s_depthR32F = nullptr;
		}

		D3D11_TEXTURE2D_DESC td = {};
		td.Width = depthW;
		td.Height = depthH;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R32_FLOAT;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;

		HRESULT hr = device->CreateTexture2D(&td, nullptr, &s_depthR32F);
		if (FAILED(hr)) {
			OOVR_LOGF("DepthExtract: CreateTexture2D(%ux%u R32F) failed (hr=0x%08X)", depthW, depthH, hr);
			return false;
		}

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
		uavDesc.Format = DXGI_FORMAT_R32_FLOAT;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		hr = device->CreateUnorderedAccessView(s_depthR32F, &uavDesc, &s_depthR32FUAV);
		if (FAILED(hr)) {
			OOVR_LOGF("DepthExtract: CreateUAV failed (hr=0x%08X)", hr);
			s_depthR32F->Release();
			s_depthR32F = nullptr;
			return false;
		}

		s_depthR32FWidth = depthW;
		s_depthR32FHeight = depthH;
		OOVR_LOGF("DepthExtract: R32F output %ux%u created", depthW, depthH);
	}

	return true;
}

// Create an SRV on the bridge depth texture with R24_UNORM_X8_TYPELESS format.
// The SRV is cached and recreated when the bridge texture pointer changes.
static ID3D11ShaderResourceView* GetOrCreateDepthSRV(ID3D11Device* device, ID3D11Texture2D* depthTex,
    DXGI_FORMAT depthFmt, uint32_t depthW, uint32_t depthH)
{
	if (s_depthBridgeSRVTex == depthTex && s_depthBridgeSRV)
		return s_depthBridgeSRV;

	// Texture changed — release old SRV
	if (s_depthBridgeSRV) {
		s_depthBridgeSRV->Release();
		s_depthBridgeSRV = nullptr;
	}
	s_depthBridgeSRVTex = nullptr;

	// Determine the SRV format based on the depth texture format
	DXGI_FORMAT srvFmt = DXGI_FORMAT_UNKNOWN;
	if (depthFmt == DXGI_FORMAT_R24G8_TYPELESS || depthFmt == DXGI_FORMAT_D24_UNORM_S8_UINT)
		srvFmt = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
	else if (depthFmt == DXGI_FORMAT_R32G8X24_TYPELESS || depthFmt == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
		srvFmt = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
	else if (depthFmt == DXGI_FORMAT_R32_TYPELESS || depthFmt == DXGI_FORMAT_D32_FLOAT)
		srvFmt = DXGI_FORMAT_R32_FLOAT;
	else {
		OOVR_LOGF("DepthExtract: Unsupported depth format %u — cannot create SRV", depthFmt);
		return nullptr;
	}

	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.Format = srvFmt;
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MipLevels = 1;

	HRESULT hr = device->CreateShaderResourceView(depthTex, &srvDesc, &s_depthBridgeSRV);
	if (FAILED(hr)) {
		OOVR_LOGF("DepthExtract: CreateSRV(fmt=%u on depth fmt=%u) failed (hr=0x%08X) — trying bridge SRV",
		    srvFmt, depthFmt, hr);
		// Fall back: use the SKSE bridge's pre-created depthSRV
		OCBridgeResourceSnapshot bridgeResources;
		const auto& activeBridgeResources = ReuseOrAcquireBridgeResourceSnapshot(bridgeResources);
		if (activeBridgeResources.Ready() &&
		    activeBridgeResources.depthTexture == depthTex &&
		    activeBridgeResources.depthSRV) {
			s_depthBridgeSRV = activeBridgeResources.depthSRV;
			s_depthBridgeSRV->AddRef();
			s_depthBridgeSRVTex = depthTex;
			OOVR_LOG("DepthExtract: Using bridge depthSRV as fallback");
			return s_depthBridgeSRV;
		}
		return nullptr;
	}

	s_depthBridgeSRVTex = depthTex;
	OOVR_LOGF("DepthExtract: SRV created (srvFmt=%u depthFmt=%u %ux%u)", srvFmt, depthFmt, depthW, depthH);
	return s_depthBridgeSRV;
}

// Run depth extraction CS: bridge depth → R32F output texture
static bool ExtractDepthToR32F(ID3D11DeviceContext* context, ID3D11ShaderResourceView* depthSRV,
    uint32_t width, uint32_t height, const D3D11_BOX* region = nullptr)
{
    afw_depth_extract::Bounds bounds{};
    return afw_depth_extract::Select(width, height, region, bounds)
        && afw_depth_extract::Run(context, s_depthExtractCS, depthSRV,
            s_depthR32FUAV, s_depthExtractBounds, bounds);
}

static void InstallFPDepthHook(ID3D11Device* device) { InstallSceneTargetHooks(device); }

static bool SafeGetTextureDesc(ID3D11Texture2D* tex,D3D11_TEXTURE2D_DESC* desc);
static std::array<std::unique_ptr<afw_submitted_color::StageTrace>,2> s_submittedStages;
static std::array<bool,2> s_submittedStagesReported{};
static std::filesystem::path s_submittedStagesRoot;
static void ArmSubmittedStages(unsigned phase,uint32_t sequence){
    if(phase>1||s_submittedStages[phase])return;
    if(s_submittedStagesRoot.empty()){
        wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);
        s_submittedStagesRoot=std::filesystem::path(exe).parent_path()/"AFWCaptures"/
            ("SubmittedStagesV114-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    }
    s_submittedStages[phase]=std::make_unique<afw_submitted_color::StageTrace>(s_submittedStagesRoot/(phase?"after-menu":"before-menu"));
    s_submittedStages[phase]->Arm(sequence);
    OOVR_LOGF("AFW SubmittedStages V114 ARMED phase=%u firstSeq=%u root=%s stages=before-ui/game-final/xr-copy pairs=2 noGPUWait=1 performanceRepresentative=0",
        phase,s_submittedStages[phase]->First(),s_submittedStagesRoot.string().c_str());
}
static void PollSubmittedStages(ID3D11DeviceContext* context){
    for(unsigned phase=0;phase<2;++phase)if(auto* trace=s_submittedStages[phase].get()){
        trace->Poll(context);
        if(!s_submittedStagesReported[phase]&&(trace->Complete()||trace->FailureReady(s_pBridge?s_pBridge->afwControlSequence:0))){
            s_submittedStagesReported[phase]=true;
            OOVR_LOGF("AFW SubmittedStages V114 %s phase=%u firstSeq=%u root=%s sourceUnchanged=1 performanceRepresentative=0",
                trace->Complete()?"COMPLETE":"STOPPED",phase,trace->First(),s_submittedStagesRoot.string().c_str());
            for(auto stage:{afw_submitted_color::Stage::BeforeUI,afw_submitted_color::Stage::GameFinal,afw_submitted_color::Stage::XR}){
                const auto& p=trace->Get(stage);
                OOVR_LOGF("AFW SubmittedStages V114 stage=%u phase=%u complete=%u error=%s whiteEyes=%u whiteSources=%u whitePartners=%u",
                    unsigned(stage),phase,unsigned(p.Complete()),p.Error().c_str(),p.WhiteEyes(),p.WhiteSources(),p.WhitePartners());
            }
        }
    }
}
static void TraceSubmittedStage(afw_submitted_color::Stage stage,ID3D11Device* device,ID3D11DeviceContext* context,
    unsigned eye,ID3D11Texture2D* texture,const D3D11_BOX& box,const OCBridgeResourceSnapshot& resources,DXGI_FORMAT declaredFormat=DXGI_FORMAT_UNKNOWN){
    if(!FinishedEyeEngineRequested()||!s_pBridge||!resources.Ready()||s_pBridge->isMenuOpen||s_pBridge->isLoadingScreen||s_pBridge->isMainMenu)return;
    const auto sequence=s_pBridge->afwControlSequence;
    static afw_finished_pipeline::ReadFn read=nullptr;
    if(!read)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))read=reinterpret_cast<afw_finished_pipeline::ReadFn>(GetProcAddress(module,afw_finished_pipeline::ExportName));
    for(auto& trace:s_submittedStages)if(trace&&trace->Wants(sequence)&&read){
        afw_finished_geometry::RequestV1 request;request.context=context;request.mainDepth=resources.depthTexture;
        request.sequence=sequence;request.sourceEye=sequence&1u;request.operation=afw_finished_geometry::Operation::Get;
        afw_finished_pipeline::ReceiptV1 receipt;
        if(read(&request,&receipt)==S_OK){
            if(stage==afw_submitted_color::Stage::XR&&eye==0&&sequence==trace->First()){
                D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
                OOVR_LOGF("AFW SubmittedStages V114 XR descriptor resourceFormat=%u declaredFormat=%u width=%u height=%u mips=%u arrays=%u samples=%u box=%u/%u",
                    unsigned(d.Format),unsigned(declaredFormat),d.Width,d.Height,d.MipLevels,d.ArraySize,d.SampleDesc.Count,box.right,box.bottom);
            }
            trace->Add(stage,device,context,texture,box,receipt,eye,declaredFormat);
        }
    }
}
static void RunFinishedEyeLive(ID3D11Device* device,ID3D11DeviceContext* context,unsigned eye,
    const vr::Texture_t* texture,const vr::VRTextureBounds_t* bounds,const OCBridgeResourceSnapshot& resources,bool ready)
{
    const unsigned physicalSubmitEye=eye;
    const uint32_t timingSequence=s_pBridge?s_pBridge->afwControlSequence:0;
    const bool timingFirst=physicalSubmitEye==0&&OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::BeforeWarp,context,timingSequence,0);
    struct TimingLeave {ID3D11DeviceContext* context;uint32_t sequence;uint64_t generation;bool active;
        ~TimingLeave(){if(active)OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::AfterWarp,context,sequence,
            s_pBridge&&s_finishedPresentation.Current(context,sequence,generation)?1:0);}} timingLeave{context,timingSequence,resources.generation,timingFirst};

    using namespace afw_finished_world;
    static Live live;
    static afw_finished_player::Player player;
    static afw_finished_geometry::ControlFn geometry=nullptr;
    if(!geometry)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))geometry=reinterpret_cast<afw_finished_geometry::ControlFn>(GetProcAddress(module,afw_finished_geometry::ExportName));
    static afw_scene_depth::TrialGpuTimer timer;
    static Microsoft::WRL::ComPtr<ID3D11Texture2D> privateDepth;
    static uint64_t sceneEpoch=1;
    static bool inScene=false,announced=false;
    static unsigned frames=0,eyes[2]{},histories=0,resets=0,waiting=0,timingCount=0;
    static unsigned playerFrames=0,playerHistory=0,projectionDraws=0;
    static unsigned selectedPlayerDraws=0,postResetFrames=0;
    static unsigned selectedDepthDraws=0,selectedDepthFrames[2]{};
    static uint64_t selectedDepthVertices=0;
    static uint64_t retainedVertices=0;
    static uint32_t priorGeometrySequence=0;
    static bool priorGeometry=false;
    static std::array<float,2> priorDepthRange{0,1};
    static std::array<float,4096> timings{};
    const bool mono=FinishedEyeMonoPlayerRequested();
    const bool monoDepth=FinishedEyeMonoDepthRequested();
    const bool engine=FinishedEyeEngineRequested();
    const bool present=FinishedEyePresentRequested();
    static afw_finished_pipeline::ReadFn readPipeline=nullptr;
    if(engine&&!readPipeline)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))
        readPipeline=reinterpret_cast<afw_finished_pipeline::ReadFn>(GetProcAddress(module,afw_finished_pipeline::ExportName));
    static uint64_t worldConfirmed=0,worldDepthConfirmed=0,deferredReduced=0,nativeGroups=0,issuedGroups=0;
    static unsigned pipelineEyes[2]{},pipelinePending=0;
    if(engine&&!present)PollSubmittedStages(context);
    if(present&&eye==0)s_finishedPresentation.Reset();
    auto cancelGeometry=[&]{if(!geometry)return;afw_finished_geometry::RequestV1 cancel;
        cancel.context=context;cancel.operation=afw_finished_geometry::Operation::Cancel;afw_finished_geometry::ResultV1 result;
        const auto hr=geometry(&cancel,&result);if(FAILED(hr))OOVR_LOGF("AFW FinishedEye V115 cancel failed hr=%08X",unsigned(hr));};
    auto stop=[&](const char* why){s_finishedEyeLiveDone=true;live.Invalidate();player.Invalidate();s_finishedPresentation.Reset();
        cancelGeometry();
        OOVR_LOGF("AFW FinishedEye V115 STOPPED frames=%u reason=%s presentation=%u",frames,why,unsigned(present));};
    if(!announced){announced=true;if(FinishedEyeCompareRequested())OOVR_LOG("AFW FinishedCompare V118 phase=0 frames=0 mode=canvas_native block=512 settle=120 reference=overscan_canvas completed=0");OOVR_LOGF("AFW FinishedEye V115: source-only world/player/UI output presentation=%u enginePolicy=%u selectedPlayerLighting=%u selectedPlayerDepth=%u noFrameTimeComparison=1",unsigned(present),unsigned(engine),unsigned(mono),unsigned(monoDepth));}
    if(s_finishedEyeLiveDone)return;
    if(oovr_global_configuration.AFWEnabled()||!oovr_global_configuration.AFWSourceInputsTest()){stop("requires_native_source_inputs_configuration");return;}
    const bool sceneEligible=ready&&s_pBridge&&s_pBridge->status==1&&!s_pBridge->isMainMenu&&!s_pBridge->isLoadingScreen&&!s_pBridge->isMenuOpen&&
        s_pBridge->rssBasePtr&&s_pBridge->cameraPosPtr;
    if(!sceneEligible)OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Cancel,context,0,0);
    const bool eligible=sceneEligible&&FinishedEyeLiveActive();
    const bool nextEligible=sceneEligible&&(!FinishedEyeCompareRequested()||s_finishedCompare.UpcomingAFW());
    struct CompareLeave {uint32_t sequence;bool eligible;
        ~CompareLeave(){if(!FinishedEyeCompareRequested()||s_finishedEyeLiveDone)return;
            const auto phase=s_finishedCompare.Phase();if(!s_finishedCompare.Advance(sequence,eligible))return;
            if(s_finishedCompare.Phase()!=phase){
                OOVR_LOGF("AFW FinishedCompare V118 phase=%u frames=%u mode=%s block=%u settle=120 reference=overscan_canvas completed=%u",
                    s_finishedCompare.Phase(),s_finishedCompare.Frames(),s_finishedCompare.CurrentAFW()?"finished_afw":"canvas_native",
                    afw_finished_compare::Schedule::Block,unsigned(s_finishedCompare.Complete()));
                if(s_finishedCompare.Complete())s_finishedEyeLiveDone=true;
            }
        }} compareLeave{timingSequence,sceneEligible&&physicalSubmitEye==1&&s_finishedNativeTimingObserved};
    if(!geometry){if(eligible)stop("geometry_export_missing");return;}
    if(engine&&!readPipeline){if(eligible)stop("pipeline_export_missing");return;}
    // Advance collection only after both original eye submissions. The current
    // borrowed stream is consumed before this scope ends; no CPU/GPU wait.
    struct NextGeometry {afw_finished_geometry::ControlFn fn;afw_finished_geometry::RequestV1 request;unsigned eye;
        ~NextGeometry(){if(eye!=1)return;afw_finished_geometry::ResultV1 result;
            if(s_finishedEyeLiveDone)request.operation=afw_finished_geometry::Operation::Cancel;
            const auto hr=fn(&request,&result);if(FAILED(hr)&&!s_finishedEyeLiveDone){s_finishedEyeLiveDone=true;
                OOVR_LOGF("AFW FinishedEye V115 STOPPED reason=geometry_next_frame hr=%08X detail=%s nativeXRPath=1 offscreenOutput=1",unsigned(hr),result.failure);}}};
    afw_finished_geometry::RequestV1 next;next.context=context;next.mainDepth=resources.depthTexture;
    next.sequence=s_pBridge?s_pBridge->afwControlSequence+1u:0;next.sourceEye=next.sequence&1u;
    next.operation=nextEligible?(monoDepth?afw_finished_geometry::Operation::BeginSelectedEyeDepth:
        mono?afw_finished_geometry::Operation::BeginSelectedEye:afw_finished_geometry::Operation::Begin):afw_finished_geometry::Operation::Cancel;
    NextGeometry advance{geometry,next,eye};
    if(!eligible){if(inScene){live.Invalidate();player.Invalidate();priorGeometry=false;postResetFrames=0;++sceneEpoch;++resets;inScene=false;
        if(present){++s_finishedPresentedResets;s_finishedPresentedPostReset=0;}}return;}
    inScene=true;
    const auto sequence=s_pBridge->afwControlSequence;
    if(engine&&!present)for(const auto& trace:s_submittedStages)if(trace&&trace->FailureReady(sequence)){
        stop(trace->Stopped()?"color_stage_trace_failed":"color_stage_trace_missed_frame");return;
    }
    if(!s_sourceInputLayers.Current(sequence)){
        if(eye==0&&++waiting%300==1)OOVR_LOGF("AFW FinishedEye V115 waiting seq=%u reason=%s",sequence,s_sourceInputLayers.Failure());
        live.Invalidate();return;
    }
    D3D11_TEXTURE2D_DESC colorDesc{},depthDesc{},mvDesc{};D3D11_BOX colorBox{};
    auto* color=static_cast<ID3D11Texture2D*>(texture->handle);
    const auto canvas=afw_source_canvas::Snapshot();
    if(!canvas.ready||!SafeGetTextureDesc(color,&colorDesc)||!ResolveSubmittedTextureRegion(colorDesc,bounds,colorBox)||
        !SafeGetTextureDesc(resources.depthTexture,&depthDesc)||!SafeGetTextureDesc(resources.mvTexture,&mvDesc)){
        stop("source_resource_or_canvas");return;
    }
    if(!s_sourceInputLayers.Submit(context,sequence,eye,reinterpret_cast<uint64_t>(resources.depthTexture),color,colorBox,bounds&&bounds->vMin>bounds->vMax)){
        stop("world_UI_submit_identity");return;
    }
    // Preserve matching original color at the final UI boundary and game
    // submit. The XR copy is sampled separately before swapchain release.
    if(engine&&!present){
        TraceSubmittedStage(afw_submitted_color::Stage::BeforeUI,device,context,eye,s_sourceInputLayers.World(),colorBox,resources);
        TraceSubmittedStage(afw_submitted_color::Stage::GameFinal,device,context,eye,color,colorBox,resources);
    }
    if(present){
        // Skyrim's final source and both UI planes already exist in the packed
        // texture at the first Submit. Build before XR can release eye zero,
        // including frames whose authoritative eye is submitted second.
        if(eye!=0)return;
        eye=sequence&1u;
        if(!s_sourceInputLayers.OwnsSource(sequence,eye)){stop("source_UI_ownership");return;}
        if(!s_finishedPresentation.Begin(context,sequence,resources.generation,eye)){stop("presentation_begin");return;}
    }else if(eye!=(sequence&1u))return;
    afw_finished_geometry::RequestV1 get;get.context=context;get.mainDepth=resources.depthTexture;
    get.sequence=sequence;get.sourceEye=eye;get.operation=afw_finished_geometry::Operation::Get;
    afw_finished_geometry::ResultV1 geometryResult;const auto geometryStatus=geometry(&get,&geometryResult);
    if(geometryStatus!=S_OK){live.Invalidate();player.Invalidate();priorGeometry=false;
        if(FAILED(geometryStatus)){OOVR_LOGF("AFW FinishedEye V115 geometry failed hr=%08X detail=%s",unsigned(geometryStatus),geometryResult.failure);stop("geometry_producer");}
        else if(++waiting%300==1)OOVR_LOGF("AFW FinishedEye V115 waiting seq=%u geometry_pending=1",sequence);
        return;}
    if(geometryResult.byteSize!=sizeof(geometryResult)||geometryResult.version!=1||geometryResult.sequence!=sequence||geometryResult.sourceEye!=eye||geometryResult.count>48||(geometryResult.count&&!geometryResult.draws)){stop("geometry_packet");return;}
    uint64_t selectedVertices=0;for(unsigned i=0;i<geometryResult.count;++i)selectedVertices+=geometryResult.draws[i].count;
    if(selectedVertices*(mono?1u:2u)!=geometryResult.vertices){stop("geometry_instance_accounting");return;}
    afw_finished_geometry::ResultV1 depthResult;
    if(monoDepth){get.operation=afw_finished_geometry::Operation::GetDepth;
        if(geometry(&get,&depthResult)!=S_OK||depthResult.byteSize!=sizeof(depthResult)||depthResult.version!=1||
            depthResult.sequence!=sequence||depthResult.sourceEye!=eye||depthResult.draws||depthResult.count>48){stop("player_depth_packet");return;}}
    afw_finished_pipeline::ReceiptV1 pipeline;
    if(engine){
        get.operation=afw_finished_geometry::Operation::Get;
        const HRESULT status=readPipeline(&get,&pipeline);
        if(FAILED(status)){stop("pipeline_producer");return;}
        if(status!=S_OK){
            if(++pipelinePending%128==1)OOVR_LOGF("AFW FinishedPipeline V115 waiting seq=%u completedPlayerFrame=0 pending=%u receiptSeq=%u receiptEye=%u depths=%u worlds=%u restored=%u failures=%llu",
                sequence,pipelinePending,pipeline.sequence,pipeline.eye,pipeline.depthCalls,pipeline.worldCalls,pipeline.restored,static_cast<unsigned long long>(pipeline.failures));
            if(pipelinePending>=600)stop("pipeline_frame_not_observed");return;
        }
        if(pipeline.byteSize!=sizeof(pipeline)||pipeline.version!=1||pipeline.sequence!=sequence||pipeline.eye!=eye||
            !pipeline.complete||!pipeline.restored||pipeline.failures||pipeline.depthCalls!=1||pipeline.worldCalls!=1){stop("pipeline_packet");return;}
        if(!pipeline.worldConfirmed||!pipeline.depthConfirmed||!pipeline.deferredReduced||pipeline.issuedGroups>=pipeline.nativeGroups){
            OOVR_LOGF("AFW FinishedPipeline V115 missing_work seq=%u eye=%u world=%llu depth=%llu deferred=%llu nativeGroups=%llu issuedGroups=%llu",
                sequence,eye,static_cast<unsigned long long>(pipeline.worldConfirmed),static_cast<unsigned long long>(pipeline.depthConfirmed),
                static_cast<unsigned long long>(pipeline.deferredReduced),static_cast<unsigned long long>(pipeline.nativeGroups),static_cast<unsigned long long>(pipeline.issuedGroups));
            stop("pipeline_reduction_missing");return;
        }
        pipelinePending=0;
    }
    std::array<Camera,2> cameras;
    for(unsigned physical=0;physical<2;++physical){
        afw_finished_eye::Canvas p;afw_finished_eye::Fov display;
        if(!afw_source_canvas::ResolveSubmittedEye(canvas,physical,colorBox.right-colorBox.left,colorBox.bottom-colorBox.top,p,display)||
            depthDesc.Width!=p.width*2||depthDesc.Height!=p.height||mvDesc.Width!=depthDesc.Width||mvDesc.Height!=depthDesc.Height){stop("source_grid");return;}
        auto& c=cameras[physical];c.eye=physical;c.sequence=sequence;c.generation=resources.generation;c.sceneEpoch=sceneEpoch;c.displayTime=xr_gbl->nextPredictedFrameTime;
        c.sourceWidth=p.width;c.sourceHeight=p.height;c.crop={p.realLeft,p.realTop,p.realWidth,p.realHeight};
        c.renderFov={float(p.render.left),float(p.render.right),float(p.render.up),float(p.render.down)};
        c.displayFov={float(display.left),float(display.right),float(display.up),float(display.down)};
        const auto* rss=reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(s_pBridge->rssBasePtr));
        const auto* camera=rss+0x3E0+physical*0x250;
        memcpy(c.view.data(),camera+0x30,64);memcpy(c.vp.data(),camera+0x130,64);memcpy(c.previousVP.data(),camera+0x170,64);
        memcpy(c.origin.data(),rss+0x3A4+physical*12,12);memcpy(c.previousOrigin.data(),rss+0x3BC+physical*12,12);
    }
    const auto& real=cameras[eye];const auto& target=cameras[eye^1];
    const bool setup=!live.Matches(device,real.sourceWidth,real.sourceHeight,target.crop[2],target.crop[3]);
    if(setup){
        using namespace afw_finished_precompiled;
        const Programs programs{{scatter,sizeof(scatter)},{gather,sizeof(gather)},{resolve,sizeof(resolve)}};
        if(!live.Prepare(device,programs,{camera,sizeof(camera)},real.sourceWidth,real.sourceHeight,target.crop[2],target.crop[3])){stop(live.Failure());return;}
        const afw_finished_player::Programs playerPrograms{{player_vertex,sizeof(player_vertex)},{player_color,sizeof(player_color)},{player_compose,sizeof(player_compose)}};
        if(!player.Prepare(device,playerPrograms,real.sourceWidth,real.sourceHeight,target.crop[2],target.crop[3])){stop(player.Failure());return;}
        priorGeometry=false;
        timer.Init(device);
        OOVR_LOGF("AFW FinishedEye V115 prepared source=%ux%u output=%ux%u textureBytes=%llu shadersPrecompiled=7",real.sourceWidth,real.sourceHeight,target.crop[2],target.crop[3],static_cast<unsigned long long>(live.TextureBytes()+player.TextureBytes()));
    }
    D3D11_TEXTURE2D_DESC old{};if(privateDepth)privateDepth->GetDesc(&old);
    if(!privateDepth||old.Width!=depthDesc.Width||old.Height!=depthDesc.Height||old.Format!=depthDesc.Format){
        privateDepth.Reset();auto d=depthDesc;
        if(d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1){stop("depth_layout");return;}
        d.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=d.MiscFlags=0;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&privateDepth))){stop("depth_allocation");return;}
    }
    context->CopyResource(privateDepth.Get(),resources.depthTexture);
    const D3D11_BOX dataBox{eye*real.sourceWidth,0,0,(eye+1)*real.sourceWidth,real.sourceHeight,1};
    auto* srv=GetOrCreateDepthSRV(device,privateDepth.Get(),depthDesc.Format,depthDesc.Width,depthDesc.Height);
    if(!srv||!EnsureDepthExtractResources(device,depthDesc.Width,depthDesc.Height)||
        !ExtractDepthToR32F(context,srv,depthDesc.Width,depthDesc.Height,&dataBox)){stop("source_depth_extraction");return;}
    static afw_player::ResolvePlayerMaskV1 resolveMask=nullptr;
    if(!resolveMask)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))
        resolveMask=reinterpret_cast<afw_player::ResolvePlayerMaskV1>(GetProcAddress(module,afw_player::ExportName));
    afw_player::RequestV1 request;request.sequence=sequence;request.eye=eye;request.mainDepthIdentity=reinterpret_cast<uint64_t>(resources.depthTexture);
    request.finalDepth=s_depthR32F;request.rect=dataBox;afw_player::ResultV1 result;
    const HRESULT hr=resolveMask?resolveMask(context,&request,&result):E_NOINTERFACE;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> mask;mask.Attach(result.mask);
    if(hr!=S_OK||!afw_player::Usable(request,result)){
        live.Invalidate();if(++waiting%300==1)OOVR_LOGF("AFW FinishedEye V115 waiting seq=%u playerMask=%u hr=%08X",sequence,unsigned(result.status),unsigned(hr));return;
    }
    // Component timing includes selected source copies, camera motion, world,
    // player geometry projection and target-eye UI composition. It excludes
    // upstream native rendering/geometry retention, UI boundary copies, depth
    // extraction/mask resolve and
    // XR submission. This is extra diagnostic work, NOT AFW frame-time savings.
    const auto sample=timer.BeginFrame(GetTickCount64(),!setup&&!FinishedFrameTimingRequested());
    if(sample.beginTick&&timingCount<timings.size())timings[timingCount++]=sample.ms;
    const bool ok=live.Execute(real,target,s_sourceInputLayers.World(),s_depthR32F,resources.mvTexture,mask.Get(),100000000);
    if(!ok){
        timer.EndFrame();
        // Descriptor-only diagnostics: no image readback and no per-frame log.
        // Keep the failing producer plane identifiable if its layout changes.
        auto describe=[](const char* name,ID3D11Texture2D* t){D3D11_TEXTURE2D_DESC d{};if(t)t->GetDesc(&d);
            OOVR_LOGF("AFW FinishedEye V115 input=%s grid=%ux%u format=%u mip=%u array=%u samples=%u",name,d.Width,d.Height,unsigned(d.Format),d.MipLevels,d.ArraySize,d.SampleDesc.Count);};
        describe("world",s_sourceInputLayers.World());describe("depth",s_depthR32F);
        describe("motion",resources.mvTexture);describe("player_mask",mask.Get());
        stop(live.Failure());return;
    }
    std::array<afw_finished_player::Draw,48> playerDraws;
    std::array<float,4> depthRange{0,1,priorDepthRange[0],priorDepthRange[1]};
    for(unsigned i=0;i<geometryResult.count;++i){const auto& draw=geometryResult.draws[i];
        if(i&&(draw.minDepth!=depthRange[0]||draw.maxDepth!=depthRange[1])){timer.EndFrame();stop("player_mixed_depth_ranges");return;}
        depthRange[0]=draw.minDepth;depthRange[1]=draw.maxDepth;playerDraws[i]={draw.vertices,draw.raster,draw.offset,draw.count,draw.minDepth,draw.maxDepth};}
    auto current=live.CurrentSource(),history=live.HistorySource();const auto* oldCamera=priorGeometry&&priorGeometrySequence+1u==sequence?live.HistoryCamera():nullptr;
    afw_finished_player::Projection projection;afw_finished_player::ColorParameters playerParams;afw_finished_player::Crop crop;
    const bool playerOK=afw_finished_player::Build(real,target,oldCamera,depthRange,projection,playerParams,crop)&&
        player.Execute(projection,playerParams,crop,playerDraws.data(),geometryResult.count,current,oldCamera?&history:nullptr,live.Color()->srv.Get(),live.Depth()->srv.Get(),s_sourceInputLayers.UI());
    timer.EndFrame();
    if(!playerOK){OOVR_LOGF("AFW FinishedEye V115 player failure=%s",player.Failure());stop("player_consumer");return;}
    if(present){
        const afw_finished_present::Crop displayCrop{target.crop[0],target.crop[1],target.crop[2],target.crop[3],target.sourceWidth,target.sourceHeight};
        if(!player.Color()||!s_finishedPresentation.Publish(player.Color()->texture.Get(),displayCrop)){stop("presentation_publish");return;}
    }
    priorGeometry=true;priorGeometrySequence=sequence;priorDepthRange={depthRange[0],depthRange[1]};
    playerFrames+=geometryResult.count>0;playerHistory+=playerParams.history;projectionDraws+=geometryResult.count;
    retainedVertices+=geometryResult.vertices;if(mono)selectedPlayerDraws+=geometryResult.count;if(resets)++postResetFrames;
    if(monoDepth){selectedDepthDraws+=depthResult.count;selectedDepthVertices+=depthResult.vertices;selectedDepthFrames[eye]+=depthResult.count>0;}
    if(engine){++pipelineEyes[eye];worldConfirmed+=pipeline.worldConfirmed;worldDepthConfirmed+=pipeline.depthConfirmed;
        deferredReduced+=pipeline.deferredReduced;nativeGroups+=pipeline.nativeGroups;issuedGroups+=pipeline.issuedGroups;}
    ++frames;++eyes[eye];histories+=!strcmp(live.HistoryReason(),"ready");
    // Sampling schedule only; renderer readiness remains receipt-driven.
    if(engine&&!present&&!resets&&frames==256)ArmSubmittedStages(0,sequence);
    if(engine&&!present&&resets&&postResetFrames==64){
        if(!s_submittedStages[0]){stop("menu_before_first_color_batch");return;}
        ArmSubmittedStages(1,sequence);
    }
    if(frames<=2||frames%256==0){
        if(engine)OOVR_LOGF("AFW FinishedPipeline V115 progress frames=%u eyes=%u/%u worldConfirmed=%llu depthConfirmed=%llu deferredReduced=%llu nativeGroups=%llu issuedGroups=%llu restored=1 failures=0 postProcessing=retained XR=%s offscreen=%u",
            frames,pipelineEyes[0],pipelineEyes[1],static_cast<unsigned long long>(worldConfirmed),static_cast<unsigned long long>(worldDepthConfirmed),
            static_cast<unsigned long long>(deferredReduced),static_cast<unsigned long long>(nativeGroups),static_cast<unsigned long long>(issuedGroups),present?"finished-partner":"native",unsigned(!present));
        auto ordered=timings;std::sort(ordered.begin(),ordered.begin()+timingCount);
        const float median=timingCount?ordered[timingCount/2]:0;
        OOVR_LOGF("AFW FinishedEye V115 progress frames=%u eyes=%u/%u history=%u lastHistory=%s resets=%u componentSamples=%u componentMedianMs=%.4f enginePolicy=%u nativePlayerStereo=%u selectedPlayerDraws=%u retainedVertices=%llu targetNativeInputs=0 displayedNewWarp=%u",
            frames,eyes[0],eyes[1],histories,live.HistoryReason(),resets,timingCount,median,unsigned(engine),unsigned(!mono),selectedPlayerDraws,static_cast<unsigned long long>(retainedVertices),unsigned(present));
        if(monoDepth)OOVR_LOGF("AFW FinishedEye V115 depth progress frames=%u eyes=%u/%u selectedDepthDraws=%u selectedDepthVertices=%llu selectedPlayerDepthStereo=0 otherUtilityNative=1 worldDepthPolicy=audited_if_engine",
            frames,selectedDepthFrames[0],selectedDepthFrames[1],selectedDepthDraws,static_cast<unsigned long long>(selectedDepthVertices));
    }
    // Allow a menu opened later in the run to reset/re-prime the new selected
    // draw mode. Stop at a bounded cap even if no menu is opened.
    const bool stageTraceComplete=engine&&s_submittedStages[0]&&s_submittedStages[1]&&
        s_submittedStages[0]->Complete()&&s_submittedStages[1]->Complete();
    // V112 already exercised 1536 frames. Finish this color diagnostic as soon
    // as both capture batches are saved, with a cap for incomplete captures.
    if(!present&&((engine&&frames>=512&&postResetFrames>=64&&stageTraceComplete)||
        (!engine&&frames>=1536&&(!mono||postResetFrames>=64))||frames==4096)){s_finishedEyeLiveDone=true;
        if(engine&&!stageTraceComplete){stop("color_stage_trace_incomplete");return;}
        if(monoDepth&&(!selectedDepthFrames[0]||!selectedDepthFrames[1])){stop("selected_player_depth_missing");return;}
        if(engine&&(!pipelineEyes[0]||!pipelineEyes[1])){stop("pipeline_eye_missing");return;}
        cancelGeometry(); // Also cancels when the selected submit is eye zero.
        if(engine)OOVR_LOGF("AFW FinishedPipeline V115 COMPLETE frames=%u eyes=%u/%u worldConfirmed=%llu depthConfirmed=%llu deferredReduced=%llu nativeGroups=%llu issuedGroups=%llu restored=1 failures=0 postProcessing=retained XR=%s offscreen=%u",
            frames,pipelineEyes[0],pipelineEyes[1],static_cast<unsigned long long>(worldConfirmed),static_cast<unsigned long long>(worldDepthConfirmed),
            static_cast<unsigned long long>(deferredReduced),static_cast<unsigned long long>(nativeGroups),static_cast<unsigned long long>(issuedGroups),present?"finished-partner":"native",unsigned(!present));
        if(monoDepth)OOVR_LOGF("AFW FinishedEye V115 depth COMPLETE frames=%u eyes=%u/%u selectedDepthDraws=%u selectedDepthVertices=%llu selectedPlayerDepthStereo=0 otherUtilityNative=1 worldDepthPolicy=audited_if_engine",
            frames,selectedDepthFrames[0],selectedDepthFrames[1],selectedDepthDraws,static_cast<unsigned long long>(selectedDepthVertices));
        OOVR_LOGF("AFW FinishedEye V115 COMPLETE frames=%u eyes=%u/%u history=%u resets=%u playerFrames=%u playerHistory=%u projectionDraws=%u uiFrames=%u componentSamples=%u nativePlayerStereo=%u selectedPlayerDraws=%u retainedVertices=%llu postResetFrames=%u nativeXRPath=1 offscreenOutput=1 noPerformanceComparison=1",frames,eyes[0],eyes[1],histories,resets,playerFrames,playerHistory,projectionDraws,frames,timingCount,unsigned(!mono),selectedPlayerDraws,static_cast<unsigned long long>(retainedVertices),postResetFrames);
        live.Invalidate();}
}

static void RecordFinishedEyePresentation(ID3D11DeviceContext* context,unsigned eye,const OCBridgeResourceSnapshot& resources){
    if(!FinishedEyePresentRequested()||!s_pBridge||!s_finishedPresentation.Current(context,s_pBridge->afwControlSequence,resources.generation))return;
    const auto sequence=s_pBridge->afwControlSequence;
    if(!s_finishedPresentation.Submitted(context,sequence,resources.generation,eye))
        OOVR_ABORTF("AFW FinishedPresent V115: duplicate or unordered XR submission seq=%u eye=%u",sequence,eye);
    ++s_finishedPresentedEyes[eye];
    if(!s_finishedPresentation.Complete())return;
    ++s_finishedPresentedFrames;if(s_finishedPresentedResets)++s_finishedPresentedPostReset;
    if(s_finishedPresentedFrames<=2||s_finishedPresentedFrames%256==0)
        OOVR_LOGF("AFW FinishedPresent V115 progress frames=%u eyes=%u/%u seq=%u sourceEye=%u resets=%u postResetFrames=%u partnerPostProcessing=0 readback=0 performanceRepresentative=0",
            s_finishedPresentedFrames,s_finishedPresentedEyes[0],s_finishedPresentedEyes[1],sequence,s_finishedPresentation.SourceEye(),s_finishedPresentedResets,s_finishedPresentedPostReset);
    if(!FinishedEyeCompareRequested()&&((s_finishedPresentedFrames>=1536&&s_finishedPresentedPostReset>=64)||s_finishedPresentedFrames>=4096)){
        using namespace afw_finished_geometry;
        auto module=GetModuleHandleW(L"OpenCompositeInput.dll");
        auto cancel=module?reinterpret_cast<ControlFn>(GetProcAddress(module,ExportName)):nullptr;
        RequestV1 request;request.context=context;request.operation=Operation::Cancel;ResultV1 result;
        if(!cancel||FAILED(cancel(&request,&result)))OOVR_ABORTF("AFW FinishedPresent V115: failed to withdraw diagnostic after complete eye pair");
        s_finishedEyeLiveDone=true;s_finishedPresentation.Reset();
        OOVR_LOGF("AFW FinishedPresent V115 COMPLETE frames=%u eyes=%u/%u resets=%u postResetFrames=%u sourceOriginal=1 partnerCompleted=1 partnerPostProcessing=0 noReadback=1 performanceRepresentative=0",
            s_finishedPresentedFrames,s_finishedPresentedEyes[0],s_finishedPresentedEyes[1],s_finishedPresentedResets,s_finishedPresentedPostReset);
    }
}

static void ObserveNativeReference(ID3D11DeviceContext* context,unsigned eye,const vr::Texture_t* texture,
    const vr::VRTextureBounds_t* bounds,const XrCompositionLayerProjectionView& layer,bool resourcesReady,bool after=false)
{
    if(!NativeReferenceRequested()||s_nativeReferenceSchedule.Complete()||s_nativeReferenceFailed)return;
    static unsigned observed=0;static UINT widths[2]{},heights[2]{};
    static bool announced=false;
    const auto fail=[&](const char* reason){s_nativeReferenceFailed=true;s_nativeReferenceReady=false;
        OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Cancel,context,0,0);
        OOVR_LOGF("AFW NativeCompare V119 STOPPED reason=%s renderingUnchanged=1",reason);};
    if(!announced){announced=true;
        if(oovr_global_configuration.AFWEnabled()||oovr_global_configuration.AFWSourceCanvasTest()||
            oovr_global_configuration.AFWSourceInputsTest()||oovr_global_configuration.ASWEnabled()||
            oovr_global_configuration.DlssEnabled()||oovr_global_configuration.DlaaEnabled()||
            oovr_global_configuration.FsrEnabled()||oovr_global_configuration.FsrNativeAA()||
            oovr_global_configuration.CasEnabled()||oovr_global_configuration.InvertUsingShaders()||
            FinishedEyeLiveRequested()||FinishedEyePresentRequested()||FinishedEyeCompareRequested()){
            fail("conflicting_configuration");return;
        }
        OOVR_LOG("AFW NativeCompare V119 phase=0 frames=0 mode=ordinary_native block=512 settle=120 reference=ordinary_native completed=0");
    }
    const bool gameplay=resourcesReady&&s_pBridge&&s_pBridge->status==1&&!s_pBridge->isMainMenu&&
        !s_pBridge->isLoadingScreen&&!s_pBridge->isMenuOpen;
    if(!gameplay){s_nativeReferenceSchedule.Source(0,0,false);OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Cancel,context,0,0);return;}
    if(s_pBridge->afwRenderSkipEnabled||s_pBridge->afwStereoDrawsReduced){fail("native_eye_reduction_observed");return;}
    D3D11_TEXTURE2D_DESC d{};D3D11_BOX box{};
    const auto& output=layer.subImage.imageRect;
    if(eye>1||!texture||!SafeGetTextureDesc(static_cast<ID3D11Texture2D*>(texture->handle),&d)||
        !ResolveSubmittedTextureRegion(d,bounds,box)||d.Width%2||box.left!=eye*(d.Width/2)||box.top||
        box.right-box.left!=d.Width/2||box.bottom!=d.Height){
        fail("source_or_display_not_native_grid");return;
    }
    if(!after){
        const auto sequence=s_pBridge->afwControlSequence;
        s_nativeReferenceSchedule.Source(sequence,eye,NativeReferenceEligible()&&s_finishedNativeTimingObserved);
        if(eye==0&&OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::BeforeWarp,context,sequence,0))
            OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::AfterWarp,context,sequence,0);
        return;
    }
    // Layer rectangles are assigned AFTER the ordinary copy. Certify the
    // actual submitted rectangle here, never infer it from the source size.
    if(output.offset.x||output.offset.y||output.extent.width!=LONG(d.Width/2)||output.extent.height!=LONG(d.Height)){
        fail("source_or_display_not_native_grid");return;
    }
    const auto bit=1u<<eye;
    if((observed&bit)&&(widths[eye]!=d.Width/2||heights[eye]!=d.Height)){fail("native_grid_changed");return;}
    if(!(observed&bit)){
        widths[eye]=d.Width/2;heights[eye]=d.Height;observed|=bit;
        OOVR_LOGF("AFW NativeOutput V119 eye=%u source=%ux%u output=%ux%u crop=0,0,%u,%u fov=%.9f,%.9f,%.9f,%.9f originalStereo=1 canvas=0 skip=0 reducedDraws=0 postprocess=original",
            eye,widths[eye],heights[eye],unsigned(output.extent.width),unsigned(output.extent.height),widths[eye],heights[eye],
            double(tanf(layer.fov.angleLeft)),double(tanf(layer.fov.angleRight)),double(tanf(layer.fov.angleUp)),double(tanf(layer.fov.angleDown)));
        if(observed==3){if(widths[0]!=widths[1]||heights[0]!=heights[1]){fail("unequal_native_grids");return;}s_nativeReferenceReady=true;}
    }
}

static void ObserveRenderOnly(ID3D11DeviceContext* context,unsigned eye,const vr::Texture_t* texture,
    const vr::VRTextureBounds_t* bounds,XrCompositionLayerProjectionView& layer,const OCBridgeResourceSnapshot& resources,bool ready,bool after=false)
{
    if(!RenderOnlyRequested())return;
    using namespace afw_render_only;using namespace afw_finished_geometry;
    static ControlFn geometry=nullptr;static afw_finished_pipeline::ReadDepthFn pipeline=nullptr;
    static unsigned observed=0;static UINT widths[2]{},heights[2]{};
    static std::array<XrFovf,2> fovs{};static bool announced=false;
    static uint32_t receiptEyes[6][2]{},lastLogPhase=~0u;
    if(!geometry||!pipeline)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll")){
        geometry=reinterpret_cast<ControlFn>(GetProcAddress(module,ExportName));
        pipeline=reinterpret_cast<afw_finished_pipeline::ReadDepthFn>(GetProcAddress(module,afw_finished_pipeline::DepthExportName));}
    const auto cancel=[&]{if(geometry){RequestV1 q;q.context=context;ResultV1 r;
        if(FAILED(geometry(&q,&r)))OOVR_ABORTF("AFW RenderOnly V122 could not restore selected renderer");}};
    const auto fail=[&](const char* reason){s_renderOnlyFailed=true;s_renderOnlyPairSelected=false;cancel();
        OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Cancel,context,0,0);
        OOVR_LOGF("AFW RenderOnly V122 STOPPED frames=%u reason=%s",s_renderOnlySchedule.Frames(),reason);};
    if(!announced){announced=true;
        if(oovr_global_configuration.AFWEnabled()||oovr_global_configuration.AFWSourceCanvasTest()||
            oovr_global_configuration.AFWSourceInputsTest()||oovr_global_configuration.ASWEnabled()||
            oovr_global_configuration.DlssEnabled()||oovr_global_configuration.DlaaEnabled()||
            oovr_global_configuration.FsrEnabled()||oovr_global_configuration.FsrNativeAA()||
            oovr_global_configuration.CasEnabled()||oovr_global_configuration.InvertUsingShaders()||
            FinishedEyePresentRequested()||FinishedEyeCompareRequested()||NativeReferenceRequested()||!FinishedEyeEngineRequested()){
            fail("conflicting_configuration");return;}
        OOVR_LOG("AFW RenderCompare V122 phase=0 frames=0 mode=ordinary_native block=512 settle=120 completed=0");}
    if(s_renderOnlyFailed||s_renderOnlySchedule.Complete())return;
    const bool gameplay=ready&&resources.depthTexture&&s_pBridge&&s_pBridge->status==1&&
        !s_pBridge->isMainMenu&&!s_pBridge->isLoadingScreen&&!s_pBridge->isMenuOpen;
    if(!gameplay){s_renderOnlySchedule.Source(0,0,false);s_renderOnlyPairSelected=false;cancel();
        OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Cancel,context,0,0);return;}
    if(!geometry||!pipeline){fail("producer_exports_missing");return;}
    const auto sequence=s_pBridge->afwControlSequence;const auto mode=s_renderOnlySchedule.Current();
    D3D11_TEXTURE2D_DESC d{};D3D11_BOX box{};
    if(eye>1||!texture||!SafeGetTextureDesc(static_cast<ID3D11Texture2D*>(texture->handle),&d)||
        !ResolveSubmittedTextureRegion(d,bounds,box)||d.Width%2||box.left!=eye*(d.Width/2)||box.top||
        box.right-box.left!=d.Width/2||box.bottom!=d.Height){fail("source_not_native_grid");return;}
    D3D11_TEXTURE2D_DESC depth{};resources.depthTexture->GetDesc(&depth);
    if(depth.Width!=d.Width||depth.Height!=d.Height){fail("depth_color_grid_mismatch");return;}
    if(!after){
        if(eye==0){EndPostAudit();s_renderOnlyPairSelected=false;s_renderOnlySequence=sequence;s_renderOnlyGeneration=resources.generation;
            s_renderOnlyMode=mode;
            if(mode==Mode::Native){RequestV1 q;q.context=context;q.mainDepth=resources.depthTexture;q.sequence=sequence;q.sourceEye=sequence&1u;q.operation=Operation::Get;ResultV1 g;
                if(geometry(&q,&g)!=S_FALSE||s_pBridge->afwRenderSkipEnabled||s_pBridge->afwStereoDrawsReduced){fail("native_reduction_observed");return;}}
            if(mode!=Mode::Native){
                RequestV1 q;q.context=context;q.mainDepth=resources.depthTexture;q.sequence=sequence;q.sourceEye=sequence&1u;q.operation=Operation::Get;
                ResultV1 g;const auto gh=geometry(&q,&g);
                if(FAILED(gh)){fail("geometry_producer_failed");return;}
                if(gh==S_OK){afw_finished_pipeline::ReceiptV2 r;const auto hr=pipeline(&q,&r);const auto& f=r.frame;
                    if(hr!=S_OK||f.sequence!=sequence||f.eye!=(sequence&1u)||!afw_finished_pipeline::DepthCertified(r)||
                        !f.worldConfirmed||!f.deferredReduced||f.issuedGroups>=f.nativeGroups||g.vertices||g.draws){
                        OOVR_LOGF("AFW RenderOnly V122 invalid_receipt seq=%u eye=%u status=%08X closed=%u observer=%u qualified=%llu mono=%llu retained=%llu rejected=%llu failures=%llu depth=%llu world=%llu deferred=%llu",
                            sequence,sequence&1u,unsigned(hr),r.depthClosed,r.depthObserverReady,r.depthQualified,r.depthMono,r.depthRetained,r.depthRejected,r.depthFailures,f.depthConfirmed,f.worldConfirmed,f.deferredReduced);
                        fail("selected_pipeline_not_certified");return;}
                    s_renderOnlyPairSelected=true;
                    if(++receiptEyes[s_renderOnlySchedule.Phase()][f.eye]<=2||sequence%128<=1)OOVR_LOGF("AFW RenderReceipt V122 seq=%u eye=%u phase=%u depthClosed=%u depthObserver=%u depthQualified=%llu depthMono=%llu depthRetained=%llu depthRejected=%llu depthFailures=%llu world=%llu deferred=%llu nativeGroups=%llu issuedGroups=%llu playerColor=%u playerRetainedVertices=%u restored=%u",
                        sequence,f.eye,s_renderOnlySchedule.Phase(),r.depthClosed,r.depthObserverReady,r.depthQualified,r.depthMono,r.depthRetained,r.depthRejected,r.depthFailures,f.worldConfirmed,f.deferredReduced,f.nativeGroups,f.issuedGroups,g.count,g.vertices,f.restored);
                }
            }
            if(mode!=Mode::Native&&!s_renderOnlyPairSelected)OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Cancel,context,0,0);
            if(OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::BeforeWarp,context,sequence,0))
                OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::AfterWarp,context,sequence,unsigned(s_renderOnlyPairSelected));
        }
        s_renderOnlySchedule.Source(sequence,eye,RenderOnlyEligible()&&s_renderOnlyTimingBegan&&
            (mode==Mode::Native||s_renderOnlyPairSelected));
        return;
    }
    auto& output=layer.subImage.imageRect;
    if(s_renderOnlyPairSelected&&eye!=unsigned(sequence&1u)&&mode==Mode::Blank)output={{0,0},{1,1}};
    const bool blank=s_renderOnlyPairSelected&&eye!=unsigned(sequence&1u)&&mode==Mode::Blank;
    if(output.offset.x||output.offset.y||output.extent.width!=LONG(blank?1:d.Width/2)||output.extent.height!=LONG(blank?1:d.Height)){
        fail("submitted_rectangle_mismatch");return;}
    const auto bit=1u<<eye;
    if(observed&bit){const auto& f=fovs[eye];
        if(widths[eye]!=d.Width/2||heights[eye]!=d.Height||f.angleLeft!=layer.fov.angleLeft||f.angleRight!=layer.fov.angleRight||
            f.angleUp!=layer.fov.angleUp||f.angleDown!=layer.fov.angleDown){fail("native_grid_or_projection_changed");return;}}
    else{widths[eye]=d.Width/2;heights[eye]=d.Height;fovs[eye]=layer.fov;observed|=bit;}
    if(observed==3){if(widths[0]!=widths[1]||heights[0]!=heights[1]){fail("unequal_source_grids");return;}s_renderOnlyReady=true;}
    const auto phase=s_renderOnlySchedule.Phase();
    if(eye==1&&observed==3&&phase!=lastLogPhase){lastLogPhase=phase;
        for(unsigned e=0;e<2;++e)if(observed&(1u<<e))OOVR_LOGF("AFW RenderOutput V122 phase=%u eye=%u source=%ux%u realOutput=%ux%u fov=%.9f,%.9f,%.9f,%.9f canvas=0 history=0 reconstruction=0 playerSO=0 partner=%s",
            phase,e,widths[e],heights[e],widths[e],heights[e],double(tanf(fovs[e].angleLeft)),double(tanf(fovs[e].angleRight)),double(tanf(fovs[e].angleUp)),double(tanf(fovs[e].angleDown)),mode==Mode::Blank?"black_1x1":mode==Mode::Solid?"gray_native_grid":"original");}
    if(s_renderOnlySchedule.Output(sequence,eye,RenderOnlyEligible())&&phase!=s_renderOnlySchedule.Phase())
        OOVR_LOGF("AFW RenderCompare V122 phase=%u frames=%u mode=%s block=512 settle=120 completed=%u partnerAllocations=%u",
            s_renderOnlySchedule.Phase(),s_renderOnlySchedule.Frames(),Name(s_renderOnlySchedule.Current()),unsigned(s_renderOnlySchedule.Complete()),s_renderOnlyPartner.Allocations());
    if(eye==1){RequestV1 q;q.context=context;q.mainDepth=resources.depthTexture;
        q.sequence=sequence+1u;q.sourceEye=q.sequence&1u;
        q.operation=RenderOnlyEligible()&&!s_renderOnlySchedule.Complete()&&s_renderOnlySchedule.Current()!=Mode::Native?
            Operation::BeginSelectedEyeRenderOnly:Operation::Cancel;
        ResultV1 r;if(FAILED(geometry(&q,&r))){fail("next_frame_arming_failed");return;}}
}

static void CaptureSourceCanvas(ID3D11Device* device,ID3D11DeviceContext* context,unsigned eye,
    const vr::Texture_t* texture,const vr::VRTextureBounds_t* bounds,const XrCompositionLayerProjectionView& layer,
    const OCBridgeResourceSnapshot& resources,bool ready)
{
    if(!oovr_global_configuration.AFWSourceCanvasTest())return;
    auto& recorder=s_sourceCanvasRecorder;
    const bool inputs=oovr_global_configuration.AFWSourceInputsTest();
    static const bool geometryRequested=[] {
        wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);
        return std::filesystem::exists(std::filesystem::path(exe).parent_path()/"HandGeometryCapture.request");
    }();
    static afw_hand_geometry::ControlFn geometryControl=nullptr;
    static unsigned reported=0;static bool terminalReported=false;
    try {
        if(inputs){
            static afw_source_inputs::SubmitFn witness=nullptr;
            if(!witness)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))
                witness=reinterpret_cast<afw_source_inputs::SubmitFn>(GetProcAddress(module,afw_source_inputs::ExportName));
            afw_source_inputs::SubmitV1 submit;submit.context=context;submit.mainDepth=resources.depthTexture;
            submit.sequence=s_pBridge?s_pBridge->afwControlSequence:0;
            submit.worldReady=ready&&s_pBridge&&!s_pBridge->isMainMenu&&!s_pBridge->isLoadingScreen;
            const HRESULT hr=witness?witness(&submit):E_NOINTERFACE;
            static HRESULT previous=E_PENDING;
            if(hr!=previous){previous=hr;OOVR_LOGF("AFW Inputs V98 R2: capture startup witness hr=%08X seq=%u world=%u",unsigned(hr),submit.sequence,submit.worldReady);}
        }
        if(FinishedEyeLiveRequested()){
            RunFinishedEyeLive(device,context,eye,texture,bounds,resources,ready);return;
        }
        if(!recorder){
            wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);
            const auto parent=std::filesystem::path(exe).parent_path()/"AFWCaptures";
            std::filesystem::create_directories(parent);
            const auto root=parent/(std::string(inputs?"SourceInputsV98-":"SourceCanvasV96-")+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
            recorder=std::make_unique<afw_source_canvas::Capture>(root,std::array<uint64_t,3>{8000,22000,36000},geometryRequested?2u:3u);
            OOVR_LOGF("AFW Canvas V96: recorder=%s bursts=%u framesPerBurst=4 nativeReference=1 performanceRepresentative=0",root.string().c_str(),recorder->BurstLimit());
        }
        recorder->Poll(context);
        const auto geometry=[&](afw_hand_geometry::Operation operation,uint32_t sequence){
            if(!geometryControl)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))
                geometryControl=reinterpret_cast<afw_hand_geometry::ControlFn>(GetProcAddress(module,afw_hand_geometry::ExportName));
            afw_hand_geometry::ControlV1 v;v.context=context;v.mainDepth=resources.depthTexture;v.sequence=sequence;v.operation=operation;
            return geometryControl?geometryControl(&v):E_NOINTERFACE;
        };
        if(geometryRequested && (!inputs||FAILED(geometry(afw_hand_geometry::Operation::Poll,0)))){
            recorder->Abort("hand geometry observer unavailable or failed; see its failure.txt");
            if(!terminalReported){terminalReported=true;OOVR_LOGF("AFW Canvas V96: capture STOPPED reason=%s",recorder->Error().c_str());}return;
        }
        if(recorder->Bursts()!=reported){reported=recorder->Bursts();OOVR_LOGF("AFW Canvas V96: burst %u/%u queued for disk",reported,recorder->BurstLimit());}
        if(!terminalReported&&(recorder->Complete()||recorder->Stopped())){
            terminalReported=true;OOVR_LOGF("AFW Canvas V96: capture %s reason=%s",recorder->Complete()?"COMPLETE":"STOPPED",recorder->Error().c_str());
        }
        const auto canvas=afw_source_canvas::Snapshot();
        const bool eligible=ready&&canvas.ready&&s_pBridge&&!s_pBridge->isMainMenu&&!s_pBridge->isLoadingScreen&&
            s_pBridge->rssBasePtr&&s_pBridge->cameraPosPtr&&s_pBridge->actorPosPtr&&
            (!inputs||bool(s_pBridge->isMenuOpen)==(recorder->Bursts()==2));
        const bool boundaryReady=!inputs||(s_pBridge&&s_sourceInputLayers.Current(s_pBridge->afwControlSequence));
        const auto now=GetTickCount64();
        const bool needsGeometry=geometryRequested&&recorder->Bursts()<2;
        const auto armNextGeometry=[&]{
            if(needsGeometry&&eye==1&&eligible&&boundaryReady&&recorder->NeedsBoundary(now))
                if(geometry(afw_hand_geometry::Operation::Arm,s_pBridge->afwControlSequence+1)!=S_OK)
                    recorder->Abort("hand geometry next-frame selection failed");
        };
        static uint64_t lastWaiting=0;
        if(inputs&&eye==0&&eligible&&!boundaryReady&&recorder->NeedsBoundary(now)&&now-lastWaiting>=10000){
            lastWaiting=now;OOVR_LOGF("AFW Inputs V98 R2: waiting for current world/UI boundary seq=%u reason=%s",s_pBridge->afwControlSequence,s_sourceInputLayers.Failure());
        }
        bool geometryReady=true;
        if(needsGeometry&&eye==0&&eligible&&boundaryReady&&recorder->NeedsBoundary(now)){
            const auto hr=geometry(afw_hand_geometry::Operation::Ready,s_pBridge?s_pBridge->afwControlSequence:0);
            if(FAILED(hr)){recorder->Abort("hand geometry source-frame readiness failed");return;}
            geometryReady=hr==S_OK;
        }else if(needsGeometry&&eye==0)geometryReady=false;
        if(!recorder->Wants(eye,eligible,resources.generation,now,boundaryReady&&geometryReady)){armNextGeometry();return;}
        D3D11_TEXTURE2D_DESC colorDesc{},depthDesc{},mvDesc{};D3D11_BOX colorBox{};
        afw_finished_eye::Canvas p;afw_finished_eye::Fov displayFov;
        auto* color=static_cast<ID3D11Texture2D*>(texture->handle);
        if(!SafeGetTextureDesc(color,&colorDesc)||!ResolveSubmittedTextureRegion(colorDesc,bounds,colorBox)||
            !SafeGetTextureDesc(resources.depthTexture,&depthDesc)||!SafeGetTextureDesc(resources.mvTexture,&mvDesc)||
            !afw_source_canvas::ResolveSubmittedEye(canvas,eye,colorBox.right-colorBox.left,colorBox.bottom-colorBox.top,p,displayFov)||
            colorBox.top!=0||depthDesc.Width!=p.width*2||depthDesc.Height!=p.height||
            mvDesc.Width!=depthDesc.Width||mvDesc.Height!=depthDesc.Height){
            OOVR_LOGF("AFW Canvas V96: capture grid mismatch eye=%u colorBox=%u,%u,%u,%u depth=%ux%u motion=%ux%u recommended=%ux%u",
                eye,colorBox.left,colorBox.top,colorBox.right,colorBox.bottom,depthDesc.Width,depthDesc.Height,
                mvDesc.Width,mvDesc.Height,canvas.width,canvas.height);
            recorder->Abort("producer grid mismatch");return;
        }
        const auto* camera=reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(s_pBridge->rssBasePtr))+0x3E0+eye*0x250;
        const auto* view=reinterpret_cast<const float*>(camera+0x30);
        const auto* vp=reinterpret_cast<const float*>(camera+0x130);
        const auto* origin=reinterpret_cast<const float*>(static_cast<uintptr_t>(s_pBridge->cameraPosPtr));
        const auto* actor=reinterpret_cast<const float*>(static_cast<uintptr_t>(s_pBridge->actorPosPtr));
        for(unsigned i=0;i<16;++i)if(!std::isfinite(view[i])||!std::isfinite(vp[i])){recorder->Abort("nonfinite renderer camera");return;}
        for(unsigned i=0;i<3;++i)if(!std::isfinite(origin[i])||!std::isfinite(actor[i])){recorder->Abort("nonfinite camera origin");return;}
        auto* privateDepth=recorder->CopyDepth(device,context,resources.depthTexture);
        const D3D11_BOX dataBox{eye*p.width,0,0,(eye+1)*p.width,p.height,1};
        auto* srv=privateDepth?GetOrCreateDepthSRV(device,privateDepth,depthDesc.Format,depthDesc.Width,depthDesc.Height):nullptr;
        if(!srv||!EnsureDepthExtractResources(device,depthDesc.Width,depthDesc.Height)||
            !ExtractDepthToR32F(context,srv,depthDesc.Width,depthDesc.Height,&dataBox)){recorder->Abort("source depth extraction failed");return;}
        Microsoft::WRL::ComPtr<ID3D11Texture2D> uiTexture,playerMask;
        afw_player::ResultV1 maskResult;
        bool maskUsable=false;
        if(inputs){
            if(!s_sourceInputLayers.Submit(context,s_pBridge->afwControlSequence,eye,
                reinterpret_cast<uint64_t>(resources.depthTexture),color,colorBox,bounds&&bounds->vMin>bounds->vMax)){
                recorder->Abort("pre-UI world/submit identity mismatch");return;
            }
            Microsoft::WRL::ComPtr<ID3D11Resource> uiResource;
            s_sourceInputLayers.UI()->GetResource(&uiResource);
            if(FAILED(uiResource.As(&uiTexture))){recorder->Abort("UI layer texture missing");return;}
            static afw_player::ResolvePlayerMaskV1 resolve=nullptr;
            if(!resolve)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))
                resolve=reinterpret_cast<afw_player::ResolvePlayerMaskV1>(GetProcAddress(module,afw_player::ExportName));
            afw_player::RequestV1 request;request.sequence=s_pBridge->afwControlSequence;request.eye=eye;
            request.mainDepthIdentity=reinterpret_cast<uint64_t>(resources.depthTexture);request.finalDepth=s_depthR32F;request.rect=dataBox;
            const auto hr=resolve?resolve(context,&request,&maskResult):E_NOINTERFACE;
            playerMask.Attach(maskResult.mask);
            maskUsable=hr==S_OK&&afw_player::Usable(request,maskResult);
            if(!maskUsable&&!s_pBridge->isMenuOpen){
                OOVR_LOGF("AFW Inputs V98: player mask unavailable seq=%u eye=%u hr=%08X status=%u draws=%u+%u unsupported=%u failures=%u",
                    request.sequence,eye,unsigned(hr),unsigned(maskResult.status),maskResult.strictDraws,maskResult.prepassedDraws,
                    maskResult.unsupportedDraws,maskResult.failureFlags);
                recorder->Abort("gameplay player ownership unavailable");return;
            }
        }
        const auto& f=layer.fov;
        std::ostringstream meta;meta.imbue(std::locale::classic());meta.precision(10);
        meta<<"{\"schema\":"<<(inputs?98:96)<<",\"eye\":"<<eye<<",\"frame\":"<<recorder->Serial()<<",\"resourceGeneration\":"<<resources.generation
            <<",\"displayTime\":"<<xr_gbl->nextPredictedFrameTime<<",\"menuOpen\":"<<unsigned(s_pBridge->isMenuOpen)
            <<",\"sourceWidth\":"<<p.width<<",\"sourceHeight\":"<<p.height<<",\"crop\":["<<p.realLeft<<','<<p.realTop<<','<<p.realWidth<<','<<p.realHeight<<']'
            <<",\"sourceCanvasCompact\":"<<(canvas.compact?"true":"false")
            <<",\"renderFov\":["<<p.render.left<<','<<p.render.right<<','<<p.render.up<<','<<p.render.down<<']'
            <<",\"displayFov\":["<<displayFov.left<<','<<displayFov.right<<','<<displayFov.up<<','<<displayFov.down<<']'
            <<",\"nativeFov\":["<<tanf(f.angleLeft)<<','<<tanf(f.angleRight)<<','<<tanf(f.angleUp)<<','<<tanf(f.angleDown)<<']'
            <<",\"recommendedSourceSize\":["<<canvas.width<<','<<canvas.height<<']'
            <<",\"flipV\":"<<(bounds&&bounds->vMin>bounds->vMax?"true":"false")
            <<",\"controlSequence\":"<<s_pBridge->afwControlSequence
            <<",\"finishedColorIncludesUI\":true,\"separateWorldUIAvailable\":"<<(inputs?"true":"false")
            <<",\"semanticHandMaskAvailable\":"<<(maskUsable?"true":"false")
            <<",\"playerMaskCoverageScope\":\"observed-player-lighting\",\"playerMaskStatus\":"<<unsigned(maskResult.status)
            <<",\"playerMaskDraws\":["<<maskResult.strictDraws<<','<<maskResult.prepassedDraws<<','<<maskResult.unsupportedDraws<<','<<maskResult.failureFlags<<']'
            // Packed storage does not scale vectors: MotionBlur.hlsli writes
            // (currentNDC - previousNDC) * (-.5,.5), in per-eye UV units.
            <<",\"motionTextureLayout\":\"packed-stereo\",\"motionUVSpace\":\"per-eye\"";
        auto array=[&](const char* name,const float* values,unsigned count){meta<<",\""<<name<<"\":[";for(unsigned i=0;i<count;++i)meta<<(i?",":"")<<values[i];meta<<']';};
        array("rendererView",view,16);array("rendererVP",vp,16);array("cameraPosition",origin,3);array("actorPosition",actor,3);
        if(inputs){
            array("rendererPreviousVP",reinterpret_cast<const float*>(camera+0x170),16);
            const auto* rss=reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(s_pBridge->rssBasePtr));
            array("rendererPosAdjust",reinterpret_cast<const float*>(rss+0x3A4+eye*12),3);
            array("rendererPreviousPosAdjust",reinterpret_cast<const float*>(rss+0x3BC+eye*12),3);
        }
        const float pose[]={layer.pose.orientation.x,layer.pose.orientation.y,layer.pose.orientation.z,layer.pose.orientation.w,
            layer.pose.position.x,layer.pose.position.y,layer.pose.position.z};array("pose",pose,7);meta<<"}\n";
        const bool added=recorder->Add(device,context,eye,color,colorBox,s_depthR32F,resources.mvTexture,dataBox,meta.str(),
            inputs?s_sourceInputLayers.World():nullptr,uiTexture.Get(),maskUsable?playerMask.Get():nullptr);
        if(needsGeometry&&eye==1&&added&&geometry(afw_hand_geometry::Operation::Commit,s_pBridge->afwControlSequence)!=S_OK){
            recorder->Abort("hand geometry source-pair commit failed");return;
        }
        armNextGeometry();
    }catch(...){
        if(FinishedEyeLiveRequested()){
            if(!s_finishedEyeLiveDone)OOVR_LOG("AFW FinishedEye V109 STOPPED reason=exception nativeXRPath=1 offscreenOutput=1");
            s_finishedEyeLiveDone=true;
        }else if(recorder)recorder->Abort("exception recording producer");else OOVR_LOG("AFW Canvas V96: recorder initialization failed");
    }
}

// ── Stencil extraction ──

// Lazily compile the stencil extraction CS and create output R8_UINT texture + staging DS copy.
static bool EnsureStencilExtractResources(ID3D11Device* device, uint32_t w, uint32_t h,
    DXGI_FORMAT depthFmt)
{
	if (!s_stencilExtractCS) {
		ID3DBlob* blob = nullptr;
		if (!CompileOrLoadCached(s_stencilExtractHLSL, sizeof(s_stencilExtractHLSL) - 1,
		        "CS_StencilExtract", "cs_5_0", 0, &blob))
			return false;
		HRESULT hr = device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &s_stencilExtractCS);
		blob->Release();
		if (FAILED(hr)) {
			OOVR_LOGF("StencilExtract: CreateComputeShader failed (hr=0x%08X)", hr);
			return false;
		}
	}

	if (!s_stencilR8 || s_stencilR8Width != w || s_stencilR8Height != h) {
		if (s_stencilR8UAV) { s_stencilR8UAV->Release(); s_stencilR8UAV = nullptr; }
		if (s_stencilR8) { s_stencilR8->Release(); s_stencilR8 = nullptr; }
		if (s_stencilStagingDS) { s_stencilStagingDS->Release(); s_stencilStagingDS = nullptr; }
		if (s_stencilBridgeSRV) { s_stencilBridgeSRV->Release(); s_stencilBridgeSRV = nullptr; }
		s_stencilBridgeSRVTex = nullptr;

		// R8_UINT output texture
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = w;
		td.Height = h;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8_UINT;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;

		HRESULT hr = device->CreateTexture2D(&td, nullptr, &s_stencilR8);
		if (FAILED(hr)) {
			OOVR_LOGF("StencilExtract: CreateTexture2D(%ux%u R8_UINT) failed (hr=0x%08X)", w, h, hr);
			return false;
		}

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
		uavDesc.Format = DXGI_FORMAT_R8_UINT;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		hr = device->CreateUnorderedAccessView(s_stencilR8, &uavDesc, &s_stencilR8UAV);
		if (FAILED(hr)) {
			OOVR_LOGF("StencilExtract: CreateUAV failed (hr=0x%08X)", hr);
			s_stencilR8->Release();
			s_stencilR8 = nullptr;
			return false;
		}

		// Staging R24G8_TYPELESS copy — reading stencil via SRV on the game's own
		// depth-stencil returns 0 on some GPUs. CopyResource to our own texture
		// with BIND_DEPTH_STENCIL + BIND_SHADER_RESOURCE ensures the driver
		// allocates the stencil plane and allows SRV access.
		DXGI_FORMAT stagingFmt = DXGI_FORMAT_R24G8_TYPELESS;
		if (depthFmt == DXGI_FORMAT_R32G8X24_TYPELESS || depthFmt == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
			stagingFmt = DXGI_FORMAT_R32G8X24_TYPELESS;
		td.Format = stagingFmt;
		td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
		hr = device->CreateTexture2D(&td, nullptr, &s_stencilStagingDS);
		if (FAILED(hr)) {
			OOVR_LOGF("StencilExtract: CreateTexture2D staging(%ux%u fmt=%u) failed (hr=0x%08X)",
			    w, h, stagingFmt, hr);
			// Non-fatal: we can still try SRV on original texture
			s_stencilStagingDS = nullptr;
		} else {
			OOVR_LOGF("StencilExtract: Staging DS copy %ux%u fmt=%u created", w, h, stagingFmt);
		}

		s_stencilR8Width = w;
		s_stencilR8Height = h;
		OOVR_LOGF("StencilExtract: R8_UINT output %ux%u created", w, h);
	}

	return true;
}

// Create X24_TYPELESS_G8_UINT SRV on the given depth-stencil texture (SKSE staging copy
// or our own staging copy). The texture must already contain stencil data.
static ID3D11ShaderResourceView* GetOrCreateStencilSRV(ID3D11Device* device,
    ID3D11DeviceContext* context, ID3D11Texture2D* stencilSrcTex,
    DXGI_FORMAT depthFmt, uint32_t depthW, uint32_t depthH)
{
	// Recreate SRV if source texture changed
	if (s_stencilBridgeSRVTex != stencilSrcTex || !s_stencilBridgeSRV) {
		if (s_stencilBridgeSRV) {
			s_stencilBridgeSRV->Release();
			s_stencilBridgeSRV = nullptr;
		}
		s_stencilBridgeSRVTex = nullptr;

		DXGI_FORMAT srvFmt = DXGI_FORMAT_UNKNOWN;
		if (depthFmt == DXGI_FORMAT_R24G8_TYPELESS || depthFmt == DXGI_FORMAT_D24_UNORM_S8_UINT)
			srvFmt = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
		else if (depthFmt == DXGI_FORMAT_R32G8X24_TYPELESS || depthFmt == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
			srvFmt = DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
		else
			return nullptr;

		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
		srvDesc.Format = srvFmt;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MipLevels = 1;

		HRESULT hr = device->CreateShaderResourceView(stencilSrcTex, &srvDesc, &s_stencilBridgeSRV);
		if (FAILED(hr)) {
			OOVR_LOGF("StencilExtract: CreateSRV(fmt=%u) failed (hr=0x%08X)", srvFmt, hr);
			return nullptr;
		}

		s_stencilBridgeSRVTex = stencilSrcTex;
		OOVR_LOGF("StencilExtract: SRV created (srvFmt=%u depthFmt=%u %ux%u)", srvFmt, depthFmt, depthW, depthH);
	}

	return s_stencilBridgeSRV;
}

// Run stencil extraction CS: stencil SRV → R8_UINT output texture
static bool ExtractStencilToR8(ID3D11DeviceContext* context, ID3D11Device* device,
    ID3D11ShaderResourceView* stencilSRV, uint32_t width, uint32_t height)
{
	ID3D11ComputeShader* oldCS = nullptr;
	ID3D11ShaderResourceView* oldSRV = nullptr;
	ID3D11UnorderedAccessView* oldUAV = nullptr;
	context->CSGetShader(&oldCS, nullptr, nullptr);
	context->CSGetShaderResources(0, 1, &oldSRV);
	context->CSGetUnorderedAccessViews(0, 1, &oldUAV);

	context->CSSetShader(s_stencilExtractCS, nullptr, 0);
	context->CSSetShaderResources(0, 1, &stencilSRV);
	context->CSSetUnorderedAccessViews(0, 1, &s_stencilR8UAV, nullptr);

	uint32_t groupsX = (width + 7) / 8;
	uint32_t groupsY = (height + 7) / 8;
	context->Dispatch(groupsX, groupsY, 1);

	context->CSSetShader(oldCS, nullptr, 0);
	context->CSSetShaderResources(0, 1, &oldSRV);
	context->CSSetUnorderedAccessViews(0, 1, &oldUAV, nullptr);
	if (oldCS) oldCS->Release();
	if (oldSRV) oldSRV->Release();
	if (oldUAV) oldUAV->Release();

	return true;
}

// ── Reactive mask generation ──



static bool EnsureReactiveMaskResources(ID3D11Device* device, uint32_t w, uint32_t h)
{
	if (!s_reactiveMaskCS) {
		ID3DBlob* blob = nullptr;
		if (!CompileOrLoadCached(s_reactiveMaskHLSL, sizeof(s_reactiveMaskHLSL) - 1,
		        "CS_ReactiveMask", "cs_5_0", 0, &blob))
			return false;
		HRESULT hr = device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &s_reactiveMaskCS);
		blob->Release();
		if (FAILED(hr)) {
			OOVR_LOGF("ReactiveMask: CreateComputeShader failed (hr=0x%08X)", hr);
			return false;
		}
	}

	if (!s_reactiveMaskTex || s_reactiveMaskW != w || s_reactiveMaskH != h) {
		if (s_reactiveMaskUAV) {
			s_reactiveMaskUAV->Release();
			s_reactiveMaskUAV = nullptr;
		}
		if (s_reactiveMaskTex) {
			s_reactiveMaskTex->Release();
			s_reactiveMaskTex = nullptr;
		}

		D3D11_TEXTURE2D_DESC td = {};
		td.Width = w;
		td.Height = h;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8_UNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		HRESULT hr = device->CreateTexture2D(&td, nullptr, &s_reactiveMaskTex);
		if (FAILED(hr)) {
			OOVR_LOGF("ReactiveMask: CreateTexture2D(%ux%u) failed (hr=0x%08X)", w, h, hr);
			return false;
		}

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
		uavDesc.Format = DXGI_FORMAT_R8_UNORM;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		hr = device->CreateUnorderedAccessView(s_reactiveMaskTex, &uavDesc, &s_reactiveMaskUAV);
		if (FAILED(hr)) {
			s_reactiveMaskTex->Release();
			s_reactiveMaskTex = nullptr;
			return false;
		}
		s_reactiveMaskW = w;
		s_reactiveMaskH = h;
	}

	if (!s_reactiveMaskCB) {
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = 64;
		bd.Usage = D3D11_USAGE_DYNAMIC;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		HRESULT hr = device->CreateBuffer(&bd, nullptr, &s_reactiveMaskCB);
		if (FAILED(hr))
			return false;
	}
	return true;
}

static bool EnsureReactiveMaskColorCopyResources(ID3D11Device* device, uint32_t w, uint32_t h,
    DXGI_FORMAT format)
{
	if (s_reactiveMaskColorTex && s_reactiveMaskColorW == w && s_reactiveMaskColorH == h
	    && s_reactiveMaskColorFmt == format)
		return true;

	if (s_reactiveMaskColorSRV) {
		s_reactiveMaskColorSRV->Release();
		s_reactiveMaskColorSRV = nullptr;
	}
	s_reactiveMaskColorSRVTex = nullptr;
	if (s_reactiveMaskColorTex) {
		s_reactiveMaskColorTex->Release();
		s_reactiveMaskColorTex = nullptr;
	}

	D3D11_TEXTURE2D_DESC td = {};
	td.Width = w;
	td.Height = h;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = format;
	td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

	HRESULT hr = device->CreateTexture2D(&td, nullptr, &s_reactiveMaskColorTex);
	if (FAILED(hr)) {
		static int s_log = 0;
		if (s_log++ < 5)
			OOVR_LOGF("ReactiveMask: Create color copy %ux%u fmt=%u failed hr=0x%08X",
			    w, h, format, hr);
		return false;
	}

	s_reactiveMaskColorW = w;
	s_reactiveMaskColorH = h;
	s_reactiveMaskColorFmt = format;
	return true;
}

static ID3D11ShaderResourceView* GetOrCreateReactiveMaskDepthSRV(ID3D11Device* device, ID3D11Texture2D* depthR32F)
{
	if (s_reactiveMaskDepthSRVTex == depthR32F && s_reactiveMaskDepthSRV)
		return s_reactiveMaskDepthSRV;
	if (s_reactiveMaskDepthSRV) {
		s_reactiveMaskDepthSRV->Release();
		s_reactiveMaskDepthSRV = nullptr;
	}
	s_reactiveMaskDepthSRVTex = nullptr;

	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MipLevels = 1;
	HRESULT hr = device->CreateShaderResourceView(depthR32F, &srvDesc, &s_reactiveMaskDepthSRV);
	if (FAILED(hr))
		return nullptr;
	s_reactiveMaskDepthSRVTex = depthR32F;
	return s_reactiveMaskDepthSRV;
}

static ID3D11ShaderResourceView* GetOrCreateReactiveMaskColorSRV(ID3D11Device* device, ID3D11Texture2D* colorTex)
{
	if (!device || !colorTex)
		return nullptr;
	if (s_reactiveMaskColorSRVTex == colorTex && s_reactiveMaskColorSRV)
		return s_reactiveMaskColorSRV;
	if (s_reactiveMaskColorSRV) {
		s_reactiveMaskColorSRV->Release();
		s_reactiveMaskColorSRV = nullptr;
	}
	s_reactiveMaskColorSRVTex = nullptr;

	D3D11_TEXTURE2D_DESC td = {};
	colorTex->GetDesc(&td);

	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MipLevels = 1;
	srvDesc.Texture2D.MostDetailedMip = 0;
	switch (td.Format) {
	case DXGI_FORMAT_R8G8B8A8_TYPELESS:
	case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
		srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		break;
	case DXGI_FORMAT_B8G8R8A8_TYPELESS:
	case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
		srvDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		break;
	case DXGI_FORMAT_B8G8R8X8_TYPELESS:
	case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
		srvDesc.Format = DXGI_FORMAT_B8G8R8X8_UNORM;
		break;
	case DXGI_FORMAT_R10G10B10A2_TYPELESS:
		srvDesc.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
		break;
	case DXGI_FORMAT_R16G16B16A16_TYPELESS:
		srvDesc.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
		break;
	default:
		srvDesc.Format = td.Format;
		break;
	}

	HRESULT hr = device->CreateShaderResourceView(colorTex, &srvDesc, &s_reactiveMaskColorSRV);
	if (FAILED(hr)) {
		static int s_log = 0;
		if (s_log++ < 5)
			OOVR_LOGF("ReactiveMask: Create color SRV failed texFmt=%u viewFmt=%u hr=0x%08X",
			    td.Format, srvDesc.Format, hr);
		return nullptr;
	}
	s_reactiveMaskColorSRVTex = colorTex;
	return s_reactiveMaskColorSRV;
}

static bool GenerateReactiveMask(ID3D11DeviceContext* context, ID3D11ShaderResourceView* depthSRV,
    ID3D11ShaderResourceView* colorSRV, uint32_t width, uint32_t height,
    uint32_t colorWidth, uint32_t colorHeight, int depthOffsetX, int depthOffsetY,
    float baseReactiveness, float edgeBoost, float edgeThreshold, float edgeScale,
    float colorBoost, float colorThreshold, float colorScale,
    float depthFalloffStart = 0.0f, float depthFalloffEnd = 0.0f)
{
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (FAILED(context->Map(s_reactiveMaskCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
	{
		float* cb = (float*)mapped.pData;
		cb[0] = baseReactiveness;
		cb[1] = edgeBoost;
		cb[2] = edgeThreshold;
		cb[3] = edgeScale;
		cb[4] = depthFalloffStart;
		cb[5] = depthFalloffEnd;
		cb[6] = (colorSRV && colorWidth > 0 && colorHeight > 0) ? colorBoost : 0.0f;
		cb[7] = colorThreshold;
		cb[8] = colorScale;
		cb[9] = (float)colorWidth;
		cb[10] = (float)colorHeight;
		cb[11] = 0.0f;
		int* icb = reinterpret_cast<int*>(cb);
		icb[12] = depthOffsetX;
		icb[13] = depthOffsetY;
		icb[14] = 0;
		icb[15] = 0;
		context->Unmap(s_reactiveMaskCB, 0);
	}

	ID3D11ComputeShader* oldCS = nullptr;
	ID3D11ShaderResourceView* oldSRVs[2] = {};
	ID3D11UnorderedAccessView* oldUAV = nullptr;
	ID3D11Buffer* oldCB = nullptr;
	context->CSGetShader(&oldCS, nullptr, nullptr);
	context->CSGetShaderResources(0, 2, oldSRVs);
	context->CSGetUnorderedAccessViews(0, 1, &oldUAV);
	context->CSGetConstantBuffers(0, 1, &oldCB);

	ID3D11ShaderResourceView* srvs[2] = { depthSRV, colorSRV };
	context->CSSetShader(s_reactiveMaskCS, nullptr, 0);
	context->CSSetShaderResources(0, 2, srvs);
	context->CSSetUnorderedAccessViews(0, 1, &s_reactiveMaskUAV, nullptr);
	context->CSSetConstantBuffers(0, 1, &s_reactiveMaskCB);
	context->Dispatch((width + 7) / 8, (height + 7) / 8, 1);

	context->CSSetShader(oldCS, nullptr, 0);
	context->CSSetShaderResources(0, 2, oldSRVs);
	context->CSSetUnorderedAccessViews(0, 1, &oldUAV, nullptr);
	context->CSSetConstantBuffers(0, 1, &oldCB);
	if (oldCS)
		oldCS->Release();
	for (auto* oldSRV : oldSRVs)
		if (oldSRV)
			oldSRV->Release();
	if (oldUAV)
		oldUAV->Release();
	if (oldCB)
		oldCB->Release();
	return true;
}

static ID3D11Texture2D* GenerateASWWarpReactiveMask(ID3D11Device* device,
    ID3D11DeviceContext* context, ID3D11Texture2D* depthR32F,
    ID3D11Texture2D* warpedColor, uint32_t width, uint32_t height,
    bool dlssBias)
{
	if (!oovr_global_configuration.ASWUpscalerReactiveMask()
	    || !device || !context || !depthR32F || !warpedColor)
		return nullptr;
	if (!EnsureReactiveMaskResources(device, width, height))
		return nullptr;

	ID3D11ShaderResourceView* depthSRV = GetOrCreateReactiveMaskDepthSRV(device, depthR32F);
	if (!depthSRV)
		return nullptr;
	ID3D11ShaderResourceView* colorSRV = GetOrCreateReactiveMaskColorSRV(device, warpedColor);

	const float base = dlssBias ? oovr_global_configuration.DlssBiasBase()
	                            : oovr_global_configuration.Fsr3ReactiveBase();
	const float edgeBoost = dlssBias ? oovr_global_configuration.DlssBiasEdgeBoost()
	                                 : oovr_global_configuration.Fsr3ReactiveEdgeBoost();
	const float depthFalloffStart = dlssBias ? oovr_global_configuration.DlssBiasDepthFalloffStart()
	                                         : oovr_global_configuration.Fsr3ReactiveDepthFalloffStart();
	const float depthFalloffEnd = dlssBias ? oovr_global_configuration.DlssBiasDepthFalloffEnd()
	                                       : oovr_global_configuration.Fsr3ReactiveDepthFalloffEnd();
	const float colorBoost = dlssBias ? 0.0f : oovr_global_configuration.Fsr3ReactiveColorBoost();

	const bool generated = GenerateReactiveMask(context, depthSRV, colorSRV,
	    width, height, width, height, 0, 0,
	    base, edgeBoost, 0.005f, 30.0f,
	    colorBoost,
	    oovr_global_configuration.Fsr3ReactiveColorThreshold(),
	    oovr_global_configuration.Fsr3ReactiveColorScale(),
	    depthFalloffStart, depthFalloffEnd);

	return generated ? s_reactiveMaskTex : nullptr;
}

// ── Camera MV matrix helpers + generation ──
// All matrices are column-major float[16]: m[col*4 + row]

// Double-precision 4x4 matrix multiply: out = A * B (column-major)
// Used on the CPU to compute clip-to-clip reprojection matrix without float32 cancellation.
static void Mat4Mul_d(const double A[16], const double B[16], double out[16])
{
	for (int c = 0; c < 4; c++)
		for (int r = 0; r < 4; r++) {
			double s = 0;
			for (int k = 0; k < 4; k++)
				s += A[k * 4 + r] * B[c * 4 + k];
			out[c * 4 + r] = s;
		}
}

// Double-precision 4x4 matrix inverse (column-major, cofactor method)
static bool Mat4Inv_d(const double m[16], double out[16])
{
	double a00 = m[0], a01 = m[1], a02 = m[2], a03 = m[3];
	double a10 = m[4], a11 = m[5], a12 = m[6], a13 = m[7];
	double a20 = m[8], a21 = m[9], a22 = m[10], a23 = m[11];
	double a30 = m[12], a31 = m[13], a32 = m[14], a33 = m[15];
	double b00 = a00 * a11 - a01 * a10, b01 = a00 * a12 - a02 * a10, b02 = a00 * a13 - a03 * a10;
	double b03 = a01 * a12 - a02 * a11, b04 = a01 * a13 - a03 * a11, b05 = a02 * a13 - a03 * a12;
	double b06 = a20 * a31 - a21 * a30, b07 = a20 * a32 - a22 * a30, b08 = a20 * a33 - a23 * a30;
	double b09 = a21 * a32 - a22 * a31, b10 = a21 * a33 - a23 * a31, b11 = a22 * a33 - a23 * a32;
	double det = b00 * b11 - b01 * b10 + b02 * b09 + b03 * b08 - b04 * b07 + b05 * b06;
	if (fabs(det) < 1e-20)
		return false;
	double id = 1.0 / det;
	out[0] = (a11 * b11 - a12 * b10 + a13 * b09) * id;
	out[1] = (-a01 * b11 + a02 * b10 - a03 * b09) * id;
	out[2] = (a31 * b05 - a32 * b04 + a33 * b03) * id;
	out[3] = (-a21 * b05 + a22 * b04 - a23 * b03) * id;
	out[4] = (-a10 * b11 + a12 * b08 - a13 * b07) * id;
	out[5] = (a00 * b11 - a02 * b08 + a03 * b07) * id;
	out[6] = (-a30 * b05 + a32 * b02 - a33 * b01) * id;
	out[7] = (a20 * b05 - a22 * b02 + a23 * b01) * id;
	out[8] = (a10 * b10 - a11 * b08 + a13 * b06) * id;
	out[9] = (-a00 * b10 + a01 * b08 - a03 * b06) * id;
	out[10] = (a30 * b04 - a31 * b02 + a33 * b00) * id;
	out[11] = (-a20 * b04 + a21 * b02 - a23 * b00) * id;
	out[12] = (-a10 * b09 + a11 * b07 - a12 * b06) * id;
	out[13] = (a00 * b09 - a01 * b07 + a02 * b06) * id;
	out[14] = (-a30 * b03 + a31 * b01 - a32 * b00) * id;
	out[15] = (a20 * b03 - a21 * b01 + a22 * b00) * id;
	return true;
}

// Compute clip-to-clip reprojection matrix M = prevVP * inv(curVP) in double precision.
// The resulting float32 matrix M ≈ Identity (for small frame-to-frame changes), so the
// shader's float32 multiply M * clipPos has no catastrophic cancellation.
static bool ComputeClipToClip(const float curVP[16], const float prevVP[16], float out[16])
{
	double curVP_d[16], invCurVP_d[16], prevVP_d[16], M_d[16];
	for (int i = 0; i < 16; i++) {
		curVP_d[i] = (double)curVP[i];
		prevVP_d[i] = (double)prevVP[i];
	}
	if (!Mat4Inv_d(curVP_d, invCurVP_d))
		return false;
	Mat4Mul_d(prevVP_d, invCurVP_d, M_d);
	for (int i = 0; i < 16; i++)
		out[i] = (float)M_d[i];
	return true;
}

static bool EnsureCameraMVResources(ID3D11Device* device, uint32_t w, uint32_t h)
{
	// Compile CS once
	if (!s_cameraMVCS) {
		ID3DBlob* blob = nullptr;
		if (!CompileOrLoadCached(kLegacyCameraMotionHLSL, sizeof(kLegacyCameraMotionHLSL) - 1,
		        "CS_CameraMV", "cs_5_0", 0, &blob))
			return false;
		HRESULT hr = device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &s_cameraMVCS);
		blob->Release();
		if (FAILED(hr)) {
			OOVR_LOGF("CameraMV: CreateComputeShader failed (hr=0x%08X)", hr);
			return false;
		}
	}

	// Create/recreate R16G16_FLOAT output texture if dimensions changed
	if (!s_cameraMVTex || !s_cameraMVResidualTex || !s_cameraMVFallbackMaskTex || s_cameraMVW != w || s_cameraMVH != h) {
		if (s_cameraMVUAV) {
			s_cameraMVUAV->Release();
			s_cameraMVUAV = nullptr;
		}
		if (s_cameraMVTex) {
			s_cameraMVTex->Release();
			s_cameraMVTex = nullptr;
		}
		if (s_cameraMVResidualUAV) {
			s_cameraMVResidualUAV->Release();
			s_cameraMVResidualUAV = nullptr;
		}
		if (s_cameraMVResidualTex) {
			s_cameraMVResidualTex->Release();
			s_cameraMVResidualTex = nullptr;
		}
		if (s_cameraMVFallbackMaskUAV) {
			s_cameraMVFallbackMaskUAV->Release();
			s_cameraMVFallbackMaskUAV = nullptr;
		}
		if (s_cameraMVFallbackMaskTex) {
			s_cameraMVFallbackMaskTex->Release();
			s_cameraMVFallbackMaskTex = nullptr;
		}

		D3D11_TEXTURE2D_DESC td = {};
		td.Width = w;
		td.Height = h;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R16G16_FLOAT;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		HRESULT hr = device->CreateTexture2D(&td, nullptr, &s_cameraMVTex);
		if (FAILED(hr)) {
			OOVR_LOGF("CameraMV: CreateTexture2D(%ux%u) failed (hr=0x%08X)", w, h, hr);
			return false;
		}
		hr = device->CreateTexture2D(&td, nullptr, &s_cameraMVResidualTex);
		if (FAILED(hr)) {
			OOVR_LOGF("CameraMV: CreateResidualTexture2D(%ux%u) failed (hr=0x%08X)", w, h, hr);
			s_cameraMVTex->Release();
			s_cameraMVTex = nullptr;
			return false;
		}
		D3D11_TEXTURE2D_DESC maskTd = td;
		maskTd.Format = DXGI_FORMAT_R16_FLOAT;
		hr = device->CreateTexture2D(&maskTd, nullptr, &s_cameraMVFallbackMaskTex);
		if (FAILED(hr)) {
			OOVR_LOGF("CameraMV: CreateFallbackMaskTexture2D(%ux%u) failed (hr=0x%08X)", w, h, hr);
			s_cameraMVTex->Release();
			s_cameraMVTex = nullptr;
			s_cameraMVResidualTex->Release();
			s_cameraMVResidualTex = nullptr;
			return false;
		}

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
		uavDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		hr = device->CreateUnorderedAccessView(s_cameraMVTex, &uavDesc, &s_cameraMVUAV);
		if (FAILED(hr)) {
			OOVR_LOGF("CameraMV: CreateUAV failed (hr=0x%08X)", hr);
			s_cameraMVTex->Release();
			s_cameraMVTex = nullptr;
			return false;
		}
		hr = device->CreateUnorderedAccessView(s_cameraMVResidualTex, &uavDesc, &s_cameraMVResidualUAV);
		if (FAILED(hr)) {
			OOVR_LOGF("CameraMV: CreateResidualUAV failed (hr=0x%08X)", hr);
			s_cameraMVUAV->Release();
			s_cameraMVUAV = nullptr;
			s_cameraMVTex->Release();
			s_cameraMVTex = nullptr;
			s_cameraMVResidualTex->Release();
			s_cameraMVResidualTex = nullptr;
			return false;
		}
		D3D11_UNORDERED_ACCESS_VIEW_DESC maskUavDesc = {};
		maskUavDesc.Format = DXGI_FORMAT_R16_FLOAT;
		maskUavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		hr = device->CreateUnorderedAccessView(s_cameraMVFallbackMaskTex, &maskUavDesc, &s_cameraMVFallbackMaskUAV);
		if (FAILED(hr)) {
			OOVR_LOGF("CameraMV: CreateFallbackMaskUAV failed (hr=0x%08X)", hr);
			s_cameraMVUAV->Release();
			s_cameraMVUAV = nullptr;
			s_cameraMVResidualUAV->Release();
			s_cameraMVResidualUAV = nullptr;
			s_cameraMVTex->Release();
			s_cameraMVTex = nullptr;
			s_cameraMVResidualTex->Release();
			s_cameraMVResidualTex = nullptr;
			s_cameraMVFallbackMaskTex->Release();
			s_cameraMVFallbackMaskTex = nullptr;
			return false;
		}
		s_cameraMVW = w;
		s_cameraMVH = h;
		OOVR_LOGF("CameraMV: R16G16_FLOAT output + residual + fallback mask %ux%u created", w, h);
	}

	if (!s_cameraMVStatsBuffer || !s_cameraMVStatsUAV || !s_cameraMVStatsReadback) {
		if (s_cameraMVStatsUAV) {
			s_cameraMVStatsUAV->Release();
			s_cameraMVStatsUAV = nullptr;
		}
		if (s_cameraMVStatsBuffer) {
			s_cameraMVStatsBuffer->Release();
			s_cameraMVStatsBuffer = nullptr;
		}
		if (s_cameraMVStatsReadback) {
			s_cameraMVStatsReadback->Release();
			s_cameraMVStatsReadback = nullptr;
		}

		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = 8 * sizeof(uint32_t);
		bd.Usage = D3D11_USAGE_DEFAULT;
		bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
		bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		bd.StructureByteStride = sizeof(uint32_t);
		HRESULT hr = device->CreateBuffer(&bd, nullptr, &s_cameraMVStatsBuffer);
		if (FAILED(hr)) {
			OOVR_LOGF("CameraMV: CreateStatsBuffer failed (hr=0x%08X)", hr);
			return false;
		}

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
		uavDesc.Format = DXGI_FORMAT_UNKNOWN;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		uavDesc.Buffer.NumElements = 8;
		hr = device->CreateUnorderedAccessView(s_cameraMVStatsBuffer, &uavDesc, &s_cameraMVStatsUAV);
		if (FAILED(hr)) {
			OOVR_LOGF("CameraMV: CreateStatsUAV failed (hr=0x%08X)", hr);
			return false;
		}

		D3D11_BUFFER_DESC rb = bd;
		rb.Usage = D3D11_USAGE_STAGING;
		rb.BindFlags = 0;
		rb.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		hr = device->CreateBuffer(&rb, nullptr, &s_cameraMVStatsReadback);
		if (FAILED(hr)) {
			OOVR_LOGF("CameraMV: CreateStatsReadback failed (hr=0x%08X)", hr);
			return false;
		}
	}

	// Create constant buffer once (128 bytes = 8 * 16)
	if (!s_cameraMVCB) {
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = 128; // clipToClip + render/depth/jitter/MV params + stats flag
		bd.Usage = D3D11_USAGE_DYNAMIC;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		HRESULT hr = device->CreateBuffer(&bd, nullptr, &s_cameraMVCB);
		if (FAILED(hr)) {
			OOVR_LOGF("CameraMV: CreateBuffer(CB) failed (hr=0x%08X)", hr);
			return false;
		}
	}
	return true;
}

static ID3D11ShaderResourceView* GetOrCreateCameraMVDepthSRV(ID3D11Device* device, ID3D11Texture2D* depthR32F)
{
	if (s_cameraMVDepthSRVTex == depthR32F && s_cameraMVDepthSRV)
		return s_cameraMVDepthSRV;
	if (s_cameraMVDepthSRV) {
		s_cameraMVDepthSRV->Release();
		s_cameraMVDepthSRV = nullptr;
	}
	s_cameraMVDepthSRVTex = nullptr;
	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MipLevels = 1;
	HRESULT hr = device->CreateShaderResourceView(depthR32F, &srvDesc, &s_cameraMVDepthSRV);
	if (FAILED(hr)) {
		OOVR_LOGF("CameraMV: CreateSRV failed (hr=0x%08X)", hr);
		return nullptr;
	}
	s_cameraMVDepthSRVTex = depthR32F;
	return s_cameraMVDepthSRV;
}

static void LogCameraMVStats(ID3D11DeviceContext* context, uint32_t outputW, uint32_t outputH, int eye)
{
	if (!s_cameraMVStatsBuffer || !s_cameraMVStatsReadback)
		return;

	context->CopyResource(s_cameraMVStatsReadback, s_cameraMVStatsBuffer);

	D3D11_MAPPED_SUBRESOURCE mapped = {};
	HRESULT hr = context->Map(s_cameraMVStatsReadback, 0, D3D11_MAP_READ, 0, &mapped);
	if (FAILED(hr) || !mapped.pData)
		return;

	const uint32_t* s = reinterpret_cast<const uint32_t*>(mapped.pData);
	uint32_t invalidDepth = s[0];
	uint32_t validDepth = s[1];
	uint32_t cameraActive = s[2];
	uint32_t bridgeZero = s[3];
	uint32_t bridgeTooWeak = s[4];
	uint32_t bridgeUsed = s[5];
	uint32_t fallbackUsed = s[6];
	uint32_t total = s[7];
	context->Unmap(s_cameraMVStatsReadback, 0);

	float denom = total ? (float)total : 1.0f;
	float validDenom = validDepth ? (float)validDepth : 1.0f;
	OOVR_LOGF("CameraMV-STATS: eye=%d %ux%u total=%u validDepth=%u(%.1f%%) invalidDepth=%u(%.1f%%) "
	          "cameraActive=%u(%.1f%% valid) bridgeZero=%u(%.1f%% valid) bridgeTooWeak=%u(%.1f%% valid) "
	          "bridgeUsed=%u(%.1f%% valid) fallbackUsed=%u(%.1f%% valid)",
	    eye, outputW, outputH,
	    total,
	    validDepth, 100.0f * (float)validDepth / denom,
	    invalidDepth, 100.0f * (float)invalidDepth / denom,
	    cameraActive, 100.0f * (float)cameraActive / validDenom,
	    bridgeZero, 100.0f * (float)bridgeZero / validDenom,
	    bridgeTooWeak, 100.0f * (float)bridgeTooWeak / validDenom,
	    bridgeUsed, 100.0f * (float)bridgeUsed / validDenom,
	    fallbackUsed, 100.0f * (float)fallbackUsed / validDenom);
}

// Generate camera-derived motion vectors from depth + clip-to-clip reprojection matrix.
static bool GenerateCameraMVs(ID3D11DeviceContext* context, ID3D11ShaderResourceView* depthSRV,
    uint32_t outputW, uint32_t outputH,
    const float clipToClip[16],
    int depthOffsetX, int depthOffsetY, float jitterDeltaUVx, float jitterDeltaUVy,
    float currJitterUVx, float currJitterUVy,
    ID3D11ShaderResourceView* gameMVSRV, int gameMVOffsetX, int gameMVOffsetY,
    bool useGameMV, bool enableStats, int eyeForStats, bool temporal = false)
{
	// Update constant buffer: clipToClip + params = 112 bytes
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (FAILED(context->Map(s_cameraMVCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
	{
		float* cb = (float*)mapped.pData;
		int32_t* cbi = (int32_t*)mapped.pData;
		uint32_t* cbu = (uint32_t*)mapped.pData;
		memcpy(cb, clipToClip, 64);           // offset 0: clipToClip
		cb[16] = (float)outputW;              // offset 64: renderSize
		cb[17] = (float)outputH;
		cbi[18] = depthOffsetX;               // offset 72: depthOffset
		cbi[19] = depthOffsetY;
		cb[20] = jitterDeltaUVx;              // offset 80: jitterDeltaUV
		cb[21] = jitterDeltaUVy;
		cb[22] = currJitterUVx;               // offset 88: currJitterUV
		cb[23] = currJitterUVy;
		cbi[24] = gameMVOffsetX;              // offset 96: gameMVOffset
		cbi[25] = gameMVOffsetY;
		cbu[26] = useGameMV ? 1u : 0u;       // offset 104: useGameMV
		cbu[27] = 0u;                         // offset 108: pad
		cbu[28] = enableStats ? 1u : 0u;      // offset 112: enableStats
		cbu[29] = cbu[30] = cbu[31] = 0u;
		context->Unmap(s_cameraMVCB, 0);
	}

	// Save current CS state
	ID3D11ComputeShader* oldCS = nullptr;
	ID3D11ShaderResourceView* oldSRVs[2] = { nullptr, nullptr };
	ID3D11UnorderedAccessView* oldUAVs[4] = { nullptr, nullptr, nullptr, nullptr };
	ID3D11Buffer* oldCB = nullptr;
	context->CSGetShader(&oldCS, nullptr, nullptr);
	context->CSGetShaderResources(0, 2, oldSRVs);
	context->CSGetUnorderedAccessViews(0, 4, oldUAVs);
	context->CSGetConstantBuffers(0, 1, &oldCB);

	if (enableStats && s_cameraMVStatsUAV) {
		UINT zero[4] = { 0, 0, 0, 0 };
		context->ClearUnorderedAccessViewUint(s_cameraMVStatsUAV, zero);
	}

	context->CSSetShader(temporal ? s_temporalMVCS : s_cameraMVCS, nullptr, 0);
	ID3D11ShaderResourceView* srvs[2] = { depthSRV, gameMVSRV };
	context->CSSetShaderResources(0, 2, srvs);
	ID3D11UnorderedAccessView* uavs[4] = { s_cameraMVUAV, s_cameraMVResidualUAV, s_cameraMVFallbackMaskUAV, s_cameraMVStatsUAV };
	context->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
	context->CSSetConstantBuffers(0, 1, &s_cameraMVCB);
	context->Dispatch((outputW + 7) / 8, (outputH + 7) / 8, 1);

	ID3D11UnorderedAccessView* nullUAVs[4] = { nullptr, nullptr, nullptr, nullptr };
	context->CSSetUnorderedAccessViews(0, 4, nullUAVs, nullptr);
	if (enableStats)
		LogCameraMVStats(context, outputW, outputH, eyeForStats);

	// Restore CS state
	context->CSSetShader(oldCS, nullptr, 0);
	context->CSSetShaderResources(0, 2, oldSRVs);
	context->CSSetUnorderedAccessViews(0, 4, oldUAVs, nullptr);
	context->CSSetConstantBuffers(0, 1, &oldCB);
	if (oldCS) oldCS->Release();
	if (oldSRVs[0]) oldSRVs[0]->Release();
	if (oldSRVs[1]) oldSRVs[1]->Release();
	if (oldUAVs[0]) oldUAVs[0]->Release();
	if (oldUAVs[1]) oldUAVs[1]->Release();
	if (oldUAVs[2]) oldUAVs[2]->Release();
	if (oldUAVs[3]) oldUAVs[3]->Release();
	if (oldCB) oldCB->Release();
	return true;
}

// ── MV Dilation (5x5 closest-depth) ──


// The renderer matrices already contain projection jitter. Reconstruct from the
// raster pixel with those matrices and remove only the jitter displacement from
// the final motion. This also keeps the depth and motion samples co-located.
static temporal_projection::Lens ReadTemporalLens(int eye)
{
    temporal_projection::Lens lens{};
    if (s_pBridge && s_pBridge->rssBasePtr) {
        const auto* camera=reinterpret_cast<const uint8_t*>(
            static_cast<uintptr_t>(s_pBridge->rssBasePtr))+0x3E0+eye*0x250;
        temporal_projection::ExtractLens(reinterpret_cast<const float*>(camera+0x30),
            reinterpret_cast<const float*>(camera+0x130),lens);
    }
    return lens;
}
static ID3D11Texture2D* BuildTemporalMotion(ID3D11Device* device,ID3D11DeviceContext* context,
    ID3D11Texture2D* depth,ID3D11Texture2D* motion,ID3D11ShaderResourceView* motionSRV,
    uint32_t width,uint32_t height,int eye)
{
    if (!depth || !s_pBridge || !s_pBridge->rssBasePtr
        || !oovr_global_configuration.Fsr3CameraMV()) return nullptr;
    D3D11_TEXTURE2D_DESC dd{},md{};depth->GetDesc(&dd);
    if (motion)motion->GetDesc(&md);
    if(dd.Height!=height || (dd.Width!=width && dd.Width!=width*2))return nullptr;
    const int depthX=dd.Width==width*2?eye*width:0;
    const bool nativeValid=motionSRV && md.Format==DXGI_FORMAT_R16G16_FLOAT
        && md.Height==height && (md.Width==width || md.Width==width*2);
    const int motionX=md.Width==width*2?eye*width:0;
    const auto* rss=reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(s_pBridge->rssBasePtr));
    const auto* camera=rss+0x3E0+eye*0x250;
    float transform[16]{};
    if(!temporal_projection::ClipToPrevious(
        reinterpret_cast<const float*>(camera+0x130),reinterpret_cast<const float*>(camera+0x170),
        reinterpret_cast<const float*>(rss+0x3A4+eye*12),reinterpret_cast<const float*>(rss+0x3BC+eye*12),
        transform) || !EnsureCameraMVResources(device,width,height))return nullptr;
    if(!s_temporalMVCS) {
        ComPtr<ID3DBlob> blob;
        if(!CompileOrLoadCached(kTemporalMotionHLSL,sizeof(kTemporalMotionHLSL)-1,
            "CS_TemporalMV","cs_5_0",0,&blob))return nullptr;
        if(FAILED(device->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),
            nullptr,&s_temporalMVCS)))return nullptr;
    }
    auto* depthSRV=GetOrCreateCameraMVDepthSRV(device,depth);
    if(!depthSRV)return nullptr;
    const auto current=s_submittedRasterJitter[eye],previous=s_previousRasterJitter[eye];
    if(!GenerateCameraMVs(context,depthSRV,width,height,transform,depthX,0,
        previous.x-current.x,previous.y-current.y,0,0,motionSRV,motionX,0,
        nativeValid && oovr_global_configuration.ActorMV(),false,eye,true))return nullptr;
    return s_cameraMVTex; // raw, undilated motion: each SDK does its own dilation
}

static bool EnsureMVDilateResources(ID3D11Device* device, uint32_t w, uint32_t h, bool extendSky=false)
{
	if (!s_mvDilateCS) {
		ID3DBlob* blob = nullptr;
		if (!CompileOrLoadCached(kTemporalMVDilationHLSL, sizeof(kTemporalMVDilationHLSL) - 1,
		        "CS_MVDilate", "cs_5_0", 0, &blob))
			return false;
		HRESULT hr = device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &s_mvDilateCS);
		blob->Release();
		if (FAILED(hr)) return false;
	}

	if (extendSky && !s_mvDilateSkyCS) {
		ComPtr<ID3DBlob> blob;
		if (!CompileOrLoadCached(kTemporalSkyMotionExtensionHLSL,sizeof(kTemporalSkyMotionExtensionHLSL)-1,
		    "CS_MVDilateSky","cs_5_0",0,&blob)) return false;
		if (FAILED(device->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&s_mvDilateSkyCS))) return false;
	}

	if (!s_mvDilateTex || s_mvDilateW != w || s_mvDilateH != h) {
		if (s_mvDilateUAV) { s_mvDilateUAV->Release(); s_mvDilateUAV = nullptr; }
		if (s_mvDilateMVSRV) { s_mvDilateMVSRV->Release(); s_mvDilateMVSRV = nullptr; }
		if (s_mvDilateTex) { s_mvDilateTex->Release(); s_mvDilateTex = nullptr; }

		D3D11_TEXTURE2D_DESC td = {};
		td.Width = w; td.Height = h;
		td.MipLevels = 1; td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R16G16_FLOAT;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		if (FAILED(device->CreateTexture2D(&td, nullptr, &s_mvDilateTex)))
			return false;

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
		uavDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		if (FAILED(device->CreateUnorderedAccessView(s_mvDilateTex, &uavDesc, &s_mvDilateUAV))) {
			s_mvDilateTex->Release(); s_mvDilateTex = nullptr;
			return false;
		}

		s_mvDilateW = w; s_mvDilateH = h;
	}

	if (!s_mvDilateCB) {
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = 16; // depthOffset(8) + resolution(8)
		bd.Usage = D3D11_USAGE_DYNAMIC;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(device->CreateBuffer(&bd, nullptr, &s_mvDilateCB)))
			return false;
	}

	return true;
}

// Create SRV for undilated camera MVs (s_cameraMVTex) — needed as input to dilation
static ID3D11ShaderResourceView* GetOrCreateMVDilateMVSRV(ID3D11Device* device, ID3D11Texture2D* mvTex)
{
	// Recreate if source texture changed
	if (s_mvDilateMVSRV) {
		ID3D11Resource* res = nullptr;
		s_mvDilateMVSRV->GetResource(&res);
		bool same = (res == mvTex);
		if (res) res->Release();
		if (same) return s_mvDilateMVSRV;
		s_mvDilateMVSRV->Release();
		s_mvDilateMVSRV = nullptr;
	}

	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MipLevels = 1;
	if (FAILED(device->CreateShaderResourceView(mvTex, &srvDesc, &s_mvDilateMVSRV)))
		return nullptr;
	return s_mvDilateMVSRV;
}

static ID3D11ShaderResourceView* GetOrCreateMVDilateDepthSRV(ID3D11Device* device, ID3D11Texture2D* depthR32F)
{
	if (s_mvDilateDepthSRVTex == depthR32F && s_mvDilateDepthSRV)
		return s_mvDilateDepthSRV;
	if (s_mvDilateDepthSRV) { s_mvDilateDepthSRV->Release(); s_mvDilateDepthSRV = nullptr; }
	s_mvDilateDepthSRVTex = nullptr;

	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MipLevels = 1;
	if (FAILED(device->CreateShaderResourceView(depthR32F, &srvDesc, &s_mvDilateDepthSRV)))
		return nullptr;
	s_mvDilateDepthSRVTex = depthR32F;
	return s_mvDilateDepthSRV;
}

static bool DilateCameraMVs(ID3D11DeviceContext* context,
    ID3D11ShaderResourceView* mvSRV, ID3D11ShaderResourceView* depthSRV,
    uint32_t w, uint32_t h, int depthOffsetX, int depthOffsetY, bool extendSky=false)
{
	if (extendSky && !s_mvDilateSkyCS) return false;
	// Update constant buffer
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (FAILED(context->Map(s_mvDilateCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
	{
		int32_t* cb = (int32_t*)mapped.pData;
		cb[0] = depthOffsetX;
		cb[1] = depthOffsetY;
		cb[2] = (int32_t)w;
		cb[3] = (int32_t)h;
		context->Unmap(s_mvDilateCB, 0);
	}

	// Save state
	ID3D11ComputeShader* oldCS = nullptr;
	ID3D11ShaderResourceView* oldSRV[2] = {};
	ID3D11UnorderedAccessView* oldUAV = nullptr;
	ID3D11Buffer* oldCB = nullptr;
	context->CSGetShader(&oldCS, nullptr, nullptr);
	context->CSGetShaderResources(0, 2, oldSRV);
	context->CSGetUnorderedAccessViews(0, 1, &oldUAV);
	context->CSGetConstantBuffers(0, 1, &oldCB);

	// Dispatch
	context->CSSetShader(extendSky?s_mvDilateSkyCS:s_mvDilateCS, nullptr, 0);
	ID3D11ShaderResourceView* srvs[2] = { mvSRV, depthSRV };
	context->CSSetShaderResources(0, 2, srvs);
	context->CSSetUnorderedAccessViews(0, 1, &s_mvDilateUAV, nullptr);
	context->CSSetConstantBuffers(0, 1, &s_mvDilateCB);
	context->Dispatch((w + 7) / 8, (h + 7) / 8, 1);

	// Restore state
	context->CSSetShader(oldCS, nullptr, 0);
	context->CSSetShaderResources(0, 2, oldSRV);
	context->CSSetUnorderedAccessViews(0, 1, &oldUAV, nullptr);
	context->CSSetConstantBuffers(0, 1, &oldCB);
	if (oldCS) oldCS->Release();
	if (oldSRV[0]) oldSRV[0]->Release();
	if (oldSRV[1]) oldSRV[1]->Release();
	if (oldUAV) oldUAV->Release();
	if (oldCB) oldCB->Release();
	return true;
}

// Diagnostic reconstruction of dd80f73's ordinary DLSS motion path, with its
// original native-vector heuristic and jitter convention. Deliberately does not
// use renderer-origin correction. Never used by FSR or AFW. The diagnostic
// profile disables locomotion injection, as did the backed-up deployment.
static ID3D11Texture2D* BuildLegacyDlssMotion(ID3D11Device* device,ID3D11DeviceContext* context,
    ID3D11Texture2D* depth,ID3D11Texture2D* motion,ID3D11ShaderResourceView* motionSRV,
    uint32_t width,uint32_t height,int eye)
{
    extern float g_fsr3JitterX,g_fsr3JitterY;
    if(!depth || !s_pBridge || !s_pBridge->rssBasePtr || eye<0 || eye>1
        || !oovr_global_configuration.Fsr3CameraMV()
        || oovr_global_configuration.Fsr3LocoInjection())return nullptr;
    D3D11_TEXTURE2D_DESC dd{},md{};depth->GetDesc(&dd);if(motion)motion->GetDesc(&md);
    if(dd.Height!=height || (dd.Width!=width && dd.Width!=width*2))return nullptr;
    const auto* rss=reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(s_pBridge->rssBasePtr));
    const float* current=reinterpret_cast<const float*>(rss+0x3E0+eye*0x250+0x130);
    // Independent state: do not change the legacy AFW/ASW camera history.
    static float previous[2][16]{};static bool ready[2]{};
    float transform[16]{};const bool valid=ready[eye] && ComputeClipToClip(current,previous[eye],transform);
    memcpy(previous[eye],current,sizeof(previous[eye]));ready[eye]=true;
    if(!valid || !EnsureCameraMVResources(device,width,height))return nullptr;
    auto* ds=GetOrCreateCameraMVDepthSRV(device,depth);if(!ds)return nullptr;
    const bool native=motionSRV && md.Format==DXGI_FORMAT_R16G16_FLOAT && md.Height==height
        && (md.Width==width || md.Width==width*2) && oovr_global_configuration.ActorMV();
    const int dx=dd.Width==width*2?eye*width:0;
    // Isolate only jitter subtraction, AFTER the original shader chooses its
    // motion. Its legacy delta convention adds X and subtracts Y; adapt signs
    // to subtract (previous raster - current raster) from BOTH motion axes.
    float removeX=0,removeY=0;
    if(oovr_global_configuration.DlssLegacyRemoveMotionJitter()) {
        removeX=s_submittedRasterJitter[eye].x-s_previousRasterJitter[eye].x;
        removeY=s_previousRasterJitter[eye].y-s_submittedRasterJitter[eye].y;
    }
    if(!GenerateCameraMVs(context,ds,width,height,transform,dx,0,removeX,removeY,
        g_fsr3JitterX/width,g_fsr3JitterY/height,motionSRV,md.Width==width*2?eye*width:0,0,
        native,false,eye,false))return nullptr;
    if(EnsureMVDilateResources(device,width,height)) {
        auto* ms=GetOrCreateMVDilateMVSRV(device,s_cameraMVTex);
        auto* dz=GetOrCreateMVDilateDepthSRV(device,depth);
        if(ms && dz && DilateCameraMVs(context,ms,dz,width,height,dx,0))return s_mvDilateTex;
    }
    return s_cameraMVTex;
}

#ifdef OC_HAS_FSR3
// ── Debug visualization shaders ──
// Mode 3: Depth → grayscale (reversed-Z: near=1=white, far=0=black)
// Mode 4: Motion vectors → RG color (red=horizontal, green=vertical, abs scaled)
static ID3D11PixelShader* s_debugDepthPS = nullptr;
static ID3D11PixelShader* s_debugMvPS = nullptr;
static ID3D11PixelShader* s_debugResidualMvPS = nullptr;
static ID3D11PixelShader* s_debugReactivePS = nullptr;

// Shared constant buffer layout for debug viz: maps screen UV to a sub-region of the source texture
static constexpr char s_debugCBHLSL[] = R"HLSL(
cbuffer DebugCB : register(b0) {
    float2 uvMin;   // top-left UV of the sub-region in the source texture
    float2 uvMax;   // bottom-right UV of the sub-region
};
)HLSL";

static constexpr char s_debugDepthHLSL[] = R"HLSL(
cbuffer DebugCB : register(b0) { float2 uvMin; float2 uvMax; };
Texture2D<float> DepthTex : register(t0);
struct VsOut { float4 pos : SV_POSITION; float2 tex : TEXCOORD0; };
float4 PS_DebugDepth(VsOut input) : SV_TARGET
{
    float2 sampleUV = uvMin + input.tex * (uvMax - uvMin);
    uint w, h;
    DepthTex.GetDimensions(w, h);
    float d = DepthTex.Load(int3(sampleUV * float2(w, h), 0));
    // Reversed-Z: 1=near, 0=far → display as-is (white=near, black=far)
    return float4(d, d, d, 1.0);
}
)HLSL";

static constexpr char s_debugMvHLSL[] = R"HLSL(
cbuffer DebugCB : register(b0) { float2 uvMin; float2 uvMax; };
Texture2D<float2> MVTex : register(t0);
struct VsOut { float4 pos : SV_POSITION; float2 tex : TEXCOORD0; };
float4 PS_DebugMV(VsOut input) : SV_TARGET
{
    float2 sampleUV = uvMin + input.tex * (uvMax - uvMin);
    uint w, h;
    MVTex.GetDimensions(w, h);
    float2 mv = MVTex.Load(int3(sampleUV * float2(w, h), 0));
    // Signed display: 0.5=zero, >0.5=positive (bright), <0.5=negative (dark)
    // Scale: UV-space values ~0.001-0.025 → amplify 20x around 0.5 midpoint
    float r = saturate(0.5 + mv.x * 20.0);
    float g = saturate(0.5 + mv.y * 20.0);
    // Blue channel: magnitude (helps see any non-zero MVs when standing still)
    float b = saturate(length(mv) * 100.0);
    return float4(r, g, b, 1.0);
}
)HLSL";

static constexpr char s_debugResidualMvHLSL[] = R"HLSL(
cbuffer DebugCB : register(b0) { float2 uvMin; float2 uvMax; };
Texture2D<float2> MVTex : register(t0);
struct VsOut { float4 pos : SV_POSITION; float2 tex : TEXCOORD0; };
float4 PS_DebugResidualMV(VsOut input) : SV_TARGET
{
    float2 sampleUV = uvMin + input.tex * (uvMax - uvMin);
    uint w, h;
    MVTex.GetDimensions(w, h);
    float2 mv = MVTex.Load(int3(sampleUV * float2(w, h), 0));

    // Residual/local MVs are much smaller than full camera MVs. Keep zero dark
    // and scale aggressively so wind/NPC/local animation stands out.
    float mag = saturate(length(mv) * 800.0);
    float r = lerp(0.08, saturate(0.5 + mv.x * 250.0), mag);
    float g = lerp(0.08, saturate(0.5 + mv.y * 250.0), mag);
    float b = max(0.08, mag);
    return float4(r, g, b, 1.0);
}
)HLSL";

static constexpr char s_debugReactiveHLSL[] = R"HLSL(
cbuffer DebugCB : register(b0) { float2 uvMin; float2 uvMax; };
Texture2D<float> ReactiveTex : register(t0);
struct VsOut { float4 pos : SV_POSITION; float2 tex : TEXCOORD0; };
float4 PS_DebugReactive(VsOut input) : SV_TARGET
{
    float2 sampleUV = uvMin + input.tex * (uvMax - uvMin);
    uint w, h;
    ReactiveTex.GetDimensions(w, h);
    float v = ReactiveTex.Load(int3(sampleUV * float2(w, h), 0));
    float amplified = saturate(v * 5.0);
    return float4(amplified, v > 0.02 ? 0.18 : 0.0, 1.0 - amplified, 1.0);
}
)HLSL";

static ID3D11Buffer* s_debugCB = nullptr;

static void EnsureDebugShaders(ID3D11Device* device)
{
	auto compilePS = [&](const char* src, size_t len, const char* entry, ID3D11PixelShader** out) {
		if (*out)
			return;
		ID3DBlob* blob = nullptr;
		if (!CompileOrLoadCached(src, len, entry, "ps_5_0", 0, &blob))
			return;
		device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, out);
		blob->Release();
	};
	compilePS(s_debugDepthHLSL, sizeof(s_debugDepthHLSL) - 1, "PS_DebugDepth", &s_debugDepthPS);
	compilePS(s_debugMvHLSL, sizeof(s_debugMvHLSL) - 1, "PS_DebugMV", &s_debugMvPS);
	compilePS(s_debugResidualMvHLSL, sizeof(s_debugResidualMvHLSL) - 1, "PS_DebugResidualMV", &s_debugResidualMvPS);
	compilePS(s_debugReactiveHLSL, sizeof(s_debugReactiveHLSL) - 1, "PS_DebugReactive", &s_debugReactivePS);

	if (!s_debugCB) {
		D3D11_BUFFER_DESC cbd = {};
		cbd.ByteWidth = 16; // float2 uvMin + float2 uvMax = 4 floats = 16 bytes
		cbd.Usage = D3D11_USAGE_DYNAMIC;
		cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		device->CreateBuffer(&cbd, nullptr, &s_debugCB);
	}
}
#endif // OC_HAS_FSR3 (debug viz)

// Validate a raw texture pointer from the SKSE shared-memory bridge.
// The bridge stores void* pointers to game render targets WITHOUT AddRef —
// when the game releases the RT (VD session restart, resolution change, etc.),
// the NVIDIA driver decommits the backing pages. VirtualQuery detects this
// before we dereference the stale pointer and crash the driver.
static bool ValidateBridgeTexture(const void* ptr, const char* name)
{
	if (!ptr)
		return false;
	MEMORY_BASIC_INFORMATION mbi = {};
	if (!VirtualQuery(ptr, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) {
		static int count = 0;
		if (count++ < 10 || count % 500 == 0)
			OOVR_LOGF("FSR3: %s texture at %p is STALE (state=0x%lX) — skipping FSR3 dispatch",
			    name, ptr, mbi.State);
		return false;
	}
	return true;
}

// Safely call GetDesc on a bridge texture pointer, catching access violations
// from TOCTOU race conditions (pointer valid at VirtualQuery but freed before
// GetDesc). Must be in a separate function — __try/__except cannot coexist
// with C++ objects that have destructors (MSVC error C2712).
static bool SafeGetTextureDesc(ID3D11Texture2D* tex, D3D11_TEXTURE2D_DESC* outDesc)
{
	__try {
		tex->GetDesc(outDesc);
		return true;
	} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION
	        ? EXCEPTION_EXECUTE_HANDLER
	        : EXCEPTION_CONTINUE_SEARCH) {
		return false;
	}
}

// Safely call CopySubresourceRegion with a bridge texture as source.
// Closes the TOCTOU gap: texture can be freed between VirtualQuery/GetDesc
// and the actual copy. The D3D11 runtime dereferences the source texture
// internally, so a stale pointer causes an AV here too.
static bool SafeCopyFromBridgeTexture(ID3D11DeviceContext* ctx,
    ID3D11Resource* dst, UINT dstSub, UINT dstX, UINT dstY, UINT dstZ,
    ID3D11Resource* src, UINT srcSub, const D3D11_BOX* srcBox)
{
	__try {
		ctx->CopySubresourceRegion(dst, dstSub, dstX, dstY, dstZ, src, srcSub, srcBox);
		return true;
	} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION
	        ? EXCEPTION_EXECUTE_HANDLER
	        : EXCEPTION_CONTINUE_SEARCH) {
		static int count = 0;
		if (count++ < 10)
			OOVR_LOG("TOCTOU: Bridge texture freed during CopySubresourceRegion — skipping");
		return false;
	}
}

// Global jitter state — accessed by XrHMD.cpp for projection matrix injection
int g_fsr3FrameIndex = 0;
float g_fsr3JitterX = 0.0f;
float g_fsr3JitterY = 0.0f;
bool g_fsr3JitterEnabled = false;
int g_fsr3JitterPhaseCount = 0;
// Camera near/far — captured from game's GetProjectionMatrix in XrHMD.cpp
float g_fsr3CameraNear = 5.0f;
float g_fsr3CameraFar = 100000.0f;

// The native recorder deliberately never enables AFW/ASW. A request is consumed
// once, followed by a gameplay warmup, bounded GPU copies, and a completion query.
static temporal_capture::Recorder s_nativeTemporalCapture;
static temporal_capture::Crop s_nativeTemporalCrop;
static bool NativeTemporalCaptureRequested(ID3D11DeviceContext* context)
{
    using State=temporal_capture::Recorder::State;
    static auto nextPoll=std::chrono::steady_clock::time_point{};
    static State reported=State::Idle;
    s_nativeTemporalCapture.Poll(context);
    const auto state=s_nativeTemporalCapture.state;
    if(state!=reported) {
        reported=state;
        if(state==State::Complete || state==State::Failed)
            OOVR_LOGF("TEMPORAL CAPTURE: %s (%s) %s",state==State::Complete?"COMPLETE":"FAILED",
                s_nativeTemporalCapture.Folder().string().c_str(),s_nativeTemporalCapture.error.c_str());
        else if(state==State::Recording)
            OOVR_LOGF("TEMPORAL CAPTURE: recording %u native stereo frames",s_nativeTemporalCapture.Planned());
    }
    if(state==State::Waiting)return false;
    if(state==State::Armed || state==State::Recording)return true;
    const auto now=std::chrono::steady_clock::now();
    if(now<nextPoll)return false;
    nextPoll=now+std::chrono::milliseconds(500);
    wchar_t exe[MAX_PATH]{};if(!GetModuleFileNameW(nullptr,exe,MAX_PATH))return false;
    const auto game=std::filesystem::path(exe).parent_path();
    const auto request=game/L"TemporalCapture.request";
    std::error_code ec;if(!std::filesystem::exists(request,ec))return false;
    uint32_t count=0;double warmup=0;temporal_capture::Crop crop;
    std::ifstream settings(request);
    const bool validRequest=temporal_capture::ParseRequest(settings,count,warmup,crop);settings.close();
    // Consume only this explicit request, never a capture or another tool's marker.
    if(!std::filesystem::remove(request,ec) || ec)return false;
    if(!validRequest) {
        OOVR_LOG("TEMPORAL CAPTURE: expected count 8..64, warmup 0..60, optionally roi x0 y0 w0 h0 x1 y1 w1 h1");return false;
    }
    MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
    if(!GlobalMemoryStatusEx(&memory))return false;
    const auto disk=std::filesystem::space(game,ec);if(ec)return false;
    const uint64_t diskBudget=disk.available>(2ull<<30)?disk.available-(2ull<<30):0;
    const uint64_t budget=(std::min)({6ull<<30,uint64_t(memory.ullAvailPhys/3),diskBudget});
    const auto time=std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};localtime_s(&local,&time);std::ostringstream name;
    name<<(crop.enabled?"NativeROI-":"Native-")<<std::put_time(&local,"%Y%m%d-%H%M%S")<<'-'<<GetTickCount64();
    const auto folder=game/L"TemporalCaptures"/name.str();
    std::filesystem::create_directories(folder,ec);if(ec)return false;
    std::filesystem::copy_file(game/L"opencomposite.ini",folder/L"opencomposite.ini",ec);
    s_nativeTemporalCrop=crop;
    s_nativeTemporalCapture.Arm(folder,count,warmup,budget,crop.enabled);
    OOVR_LOGF("TEMPORAL CAPTURE: armed for up to %u stereo frames after %.1fs of gameplay; ROI=%d; AFW/ASW must be off",count,warmup,int(crop.enabled));
    return true;
}

template<class Params>
static void CaptureNativeTemporal(ID3D11DeviceContext* context,int eye,const char* provider,const Params& p,
    ID3D11Texture2D* output,ID3D11Texture2D* rawMotion,const D3D11_BOX* rawRegion,
    ID3D11Texture2D* mask,const D3D11_BOX* maskRegion,float scaleX,float scaleY,bool jittered,
    bool actualReset,uint32_t featureFlags,bool nonLinearSRGB,int dlssModel=0,
    ID3D11Texture2D* resolvedOutputMotion=nullptr)
{
    try {
        if(!NativeTemporalCaptureRequested(context))return;
        const bool eligible=s_pBridge && !s_pBridge->isMainMenu && !s_pBridge->isLoadingScreen
            // The legacy diagnostic must measure menu-triggered resets rather
            // than exclude those frames from the evidence. Record menuOpen below.
            && (!s_pBridge->isMenuOpen || (strcmp(provider,"dlss")==0
                && oovr_global_configuration.DlssLegacyInputDiagnostic()))
            && !oovr_global_configuration.AFWEnabled()
            && !oovr_global_configuration.ASWEnabled();
        if(s_nativeTemporalCrop.enabled && !eligible) {
            // Menus/loading can use different surfaces. Preserve the recorder's
            // warmup/rejection policy before attempting any gameplay ROI mapping.
            s_nativeTemporalCapture.Record(context,g_fsr3FrameIndex,eye,provider,false,{},"{}");return;
        }
        const bool outputMotion=resolvedOutputMotion!=nullptr;
        temporal_capture::Sources sources{{{p.color,p.colorSourceRegion},
            {p.depth,p.depthSourceRegion},{outputMotion?resolvedOutputMotion:p.motionVectors,outputMotion?nullptr:p.mvSourceRegion},
            {rawMotion,rawRegion},{mask,maskRegion},{output,nullptr}}};
        std::array<D3D11_BOX,6> cropBoxes{};temporal_capture::Region outputCrop{};
        if(s_nativeTemporalCrop.enabled) {
            temporal_capture::Sources cropped;
            if(!temporal_capture::CropSources(sources,s_nativeTemporalCrop.eye[eye],
                p.renderWidth,p.renderHeight,p.outputWidth,p.outputHeight,cropBoxes,cropped,outputCrop,outputMotion)) {
                s_nativeTemporalCapture.Abort("ROI outside eye or incompatible source dimensions");return;
            }
            sources=cropped;
        }
        std::ostringstream m;m<<std::setprecision(10)
            <<"{\"renderSize\":["<<p.renderWidth<<','<<p.renderHeight<<"],\"outputSize\":["<<p.outputWidth<<','<<p.outputHeight
            <<"],\"jitterPixels\":["<<p.jitterX<<','<<p.jitterY<<"],\"motionScale\":["<<scaleX<<','<<scaleY
            <<"],\"motionContainsJitter\":"<<(jittered?"true":"false")<<",\"deltaTimeMs\":"<<p.deltaTimeMs
            <<",\"reset\":"<<(actualReset?"true":"false")<<",\"featureFlags\":"<<featureFlags
            <<",\"nearZ\":"<<p.cameraNear<<",\"farZ\":"<<p.cameraFar<<",\"sharpness\":"<<p.sharpness
            <<",\"dlssPreset\":"<<oovr_global_configuration.DlssPreset()
            <<",\"dlssModel\":"<<dlssModel
            <<",\"motionAtOutputResolution\":"<<(outputMotion?"true":"false")
            <<",\"outputMotionSkyRadius\":"<<((outputMotion && oovr_global_configuration.DlssOutputMotionSkyExtension())?oovr_global_configuration.DlssOutputMotionSkyRadius():0)
            <<",\"motionSize\":["<<(outputMotion?p.outputWidth:p.renderWidth)<<','<<(outputMotion?p.outputHeight:p.renderHeight)<<']'
            <<",\"legacyDlssInputs\":"<<((strcmp(provider,"dlss")==0 && oovr_global_configuration.DlssLegacyInputDiagnostic()
                && !oovr_global_configuration.AFWEnabled())?"true":"false")
            <<",\"menuOpen\":"<<((s_pBridge && s_pBridge->isMenuOpen)?"true":"false")
            <<",\"legacySdkJitter\":"<<((strcmp(provider,"dlss")==0 && oovr_global_configuration.DlssLegacyInputDiagnostic()
                && oovr_global_configuration.DlssLegacySdkJitter() && !oovr_global_configuration.AFWEnabled())?"true":"false")
            <<",\"legacyRemoveMotionJitter\":"<<((strcmp(provider,"dlss")==0 && oovr_global_configuration.DlssLegacyInputDiagnostic()
                && oovr_global_configuration.DlssLegacyRemoveMotionJitter() && !oovr_global_configuration.AFWEnabled())?"true":"false")
            <<",\"rasterJitterPixels\":["<<s_submittedRasterJitter[eye].x*p.renderWidth
                <<','<<s_submittedRasterJitter[eye].y*p.renderHeight<<']'
            <<",\"hasMask\":"<<(mask?"true":"false")
            <<",\"preExposure\":"<<p.preExposure<<",\"highDynamicRange\":"<<(p.highDynamicRange?"true":"false")
            <<",\"fsrNonLinearSRGBFlag\":"<<(nonLinearSRGB?"true":"false")
            <<",\"depthInverted\":"<<(p.depthInverted?"true":"false");
        if(s_nativeTemporalCrop.enabled) {
            const auto& r=s_nativeTemporalCrop.eye[eye];const auto& o=outputCrop;
            m<<",\"captureRegions\":{\"input\":["<<r.x<<','<<r.y<<','<<r.w<<','<<r.h
             <<"],\"output\":["<<o.x<<','<<o.y<<','<<o.w<<','<<o.h<<"]}";
        }
        auto array=[&](const char* label,const float* values,unsigned count) {
            m<<",\""<<label<<"\":[";for(unsigned i=0;i<count;++i){if(i)m<<',';
                if(std::isfinite(values[i]))m<<values[i];else m<<"null";}m<<']';
        };
        if(s_pBridge && s_pBridge->rssBasePtr) {
            const auto* rss=reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(s_pBridge->rssBasePtr));
            const auto* camera=rss+0x3E0+eye*0x250;
            array("view",reinterpret_cast<const float*>(camera+0x30),16);
            array("currentVP",reinterpret_cast<const float*>(camera+0x130),16);
            array("previousVP",reinterpret_cast<const float*>(camera+0x170),16);
            array("currentOrigin",reinterpret_cast<const float*>(rss+0x3A4+eye*12),3);
            array("previousOrigin",reinterpret_cast<const float*>(rss+0x3BC+eye*12),3);
            const auto lens=ReadTemporalLens(eye);m<<",\"fovY\":"<<lens.fovY;
        }
        m<<'}';
        s_nativeTemporalCapture.Record(context,g_fsr3FrameIndex,eye,provider,eligible,sources,m.str());
    } catch(const std::exception& ex) {
        OOVR_LOGF("TEMPORAL CAPTURE: aborted: %s",ex.what());
        s_nativeTemporalCapture=temporal_capture::Recorder{};
    }
}

#endif // defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)

#ifdef OC_HAS_FSR3
static bool Fsr3TemporalRequested()
{
	return oovr_global_configuration.FsrEnabled();
}

static float Fsr3EffectiveRenderScale()
{
	return oovr_global_configuration.FsrNativeAA()
	    ? 1.0f
	    : oovr_global_configuration.FsrRenderScale();
}
#else
static bool Fsr3TemporalRequested()
{
	return oovr_global_configuration.FsrEnabled()
	    && oovr_global_configuration.FsrRenderScale() < 0.99f;
}

static float Fsr3EffectiveRenderScale()
{
	return oovr_global_configuration.FsrRenderScale();
}
#endif

static std::string TrimLower(std::string value)
{
	value.erase(value.begin(), std::find_if(value.begin(), value.end(), [](unsigned char c) {
		return !std::isspace(c);
	}));
	value.erase(std::find_if(value.rbegin(), value.rend(), [](unsigned char c) {
		return !std::isspace(c);
	}).base(), value.end());
	std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
		return (char)std::tolower(c);
	});
	return value;
}

static bool TryParseFloat(const std::string& value, float& out)
{
	errno = 0;
	char* end = nullptr;
	float parsed = std::strtof(value.c_str(), &end);
	while (end && std::isspace((unsigned char)*end))
		end++;
	if (end == value.c_str() || !end || *end != '\0' || errno == ERANGE || !std::isfinite(parsed))
		return false;
	out = parsed;
	return true;
}

enum class MipBiasUpscaler {
	None,
	Fsr3,
	Dlss,
};

static bool TemporalUpscalerRequestedForMipBias(float& renderScale, MipBiasUpscaler& upscaler)
{
	renderScale = Fsr3EffectiveRenderScale();
	upscaler = MipBiasUpscaler::None;

#ifdef OC_HAS_FSR3
	if (Fsr3TemporalRequested()) {
		renderScale = Fsr3EffectiveRenderScale();
		upscaler = MipBiasUpscaler::Fsr3;
		return true;
	}
#endif

#ifdef OC_HAS_DLSS
	if (oovr_global_configuration.DlssEnabled()) {
		renderScale = oovr_global_configuration.FsrRenderScale();
		upscaler = MipBiasUpscaler::Dlss;
		return true;
	}
#endif

	return false;
}

static bool GetConfiguredMipBias(float& lodBias)
{
	if (!oovr_global_configuration.MipBiasEnabled())
		return false;

	std::string mipBiasMode = TrimLower(oovr_global_configuration.MipBias());
	if (mipBiasMode == "off" || mipBiasMode == "false" || mipBiasMode == "disabled"
	    || mipBiasMode == "none") {
		return false;
	}

	if (!mipBiasMode.empty() && mipBiasMode != "auto" && mipBiasMode != "default") {
		if (TryParseFloat(mipBiasMode, lodBias))
			return true;

		static bool warned = false;
		if (!warned) {
			OOVR_LOGF("MipBias: invalid mipBias value '%s'; falling back to auto", mipBiasMode.c_str());
			warned = true;
		}
	}

	float renderScale = 1.0f;
	MipBiasUpscaler upscaler = MipBiasUpscaler::None;
	if (!TemporalUpscalerRequestedForMipBias(renderScale, upscaler))
		return false;

	renderScale = std::clamp(renderScale, 0.1f, 1.0f);
	float upscalerOffset = 0.0f;
	if (upscaler == MipBiasUpscaler::Fsr3)
		upscalerOffset = oovr_global_configuration.Fsr3MipBiasOffset();
	else if (upscaler == MipBiasUpscaler::Dlss)
		upscalerOffset = oovr_global_configuration.DlssMipBiasOffset();

	lodBias = std::log2(renderScale)
	    + oovr_global_configuration.MipBiasOffset()
	    + upscalerOffset;
	return true;
}

static void UpdateMipBiasForUpscaler(ID3D11DeviceContext* ctx)
{
	float lodBias = 0.0f;
	bool enabled = GetConfiguredMipBias(lodBias);
#ifdef OC_HAS_FSR3
	// SampleBias adds the shader operand to the sampler's MipLODBias. A shader
	// consumer of ExternalUpscalerState already owns this adjustment; applying
	// the sampler fallback as well doubles it. Keep the published bias intact.
	// Explicitly opt in: module presence alone cannot establish shader support.
	if (enabled && oovr_global_configuration.Fsr3MipBiasViaShaders()
	    && Fsr3TemporalRequested() && !oovr_global_configuration.DlssEnabled()
	    && !oovr_global_configuration.DlaaEnabled()
	    && !oovr_global_configuration.AFWEnabled() && !oovr_global_configuration.ASWEnabled()) {
		enabled = false;
		static bool reported = false;
		if (!reported) {
			OOVR_LOGF("FSR3 mip bias: shader-owned %.3f; duplicate sampler override disabled", lodBias);
			reported = true;
		}
	}
#endif
	if (enabled && InitMipBiasHook(ctx)) {
		ConfigureMipBiasHook(true, lodBias);
	} else if (IsMipBiasHookActive()) {
		ConfigureMipBiasHook(false, 0.0f);
	}
}

#ifdef OC_HAS_DLSS
static DlssUpscaler* s_dlssUpscaler = nullptr;

/// Callback for ASWProvider::SubmitWarpedOutput — runs DLSS spatial upscaling on
/// the render-res warp output so every displayed frame goes through DLSS.
/// Uses separate warp NGX handles (indices 2-3) so ASW frames cannot corrupt
/// the game DLSS temporal accumulation history.
// ── Warp DLSS: VP matrix construction from OpenXR pose + FOV ──

// Build a column-major 4x4 view-projection matrix from XrPosef + XrFovf.
// Convention: clip = VP * v_world (column-major, column-vector).
// Projection uses standard DirectX Z mapping: Z_ndc = 0 at near, 1 at far.
static void BuildVPFromPoseFov(const XrPosef& pose, const XrFovf& fov,
    float nearZ, float farZ, float outVP[16])
{
	// View matrix = inverse of the pose (world→view)
	float qx = pose.orientation.x, qy = pose.orientation.y;
	float qz = pose.orientation.z, qw = pose.orientation.w;
	float px = pose.position.x, py = pose.position.y, pz = pose.position.z;

	// Rotation matrix from quaternion
	float r00 = 1-2*(qy*qy+qz*qz), r01 = 2*(qx*qy-qz*qw), r02 = 2*(qx*qz+qy*qw);
	float r10 = 2*(qx*qy+qz*qw), r11 = 1-2*(qx*qx+qz*qz), r12 = 2*(qy*qz-qx*qw);
	float r20 = 2*(qx*qz-qy*qw), r21 = 2*(qy*qz+qx*qw), r22 = 1-2*(qx*qx+qy*qy);

	// V = [R^T | -R^T * t] (column-major storage)
	float V[16];
	V[0]=r00; V[4]=r01; V[8] =r02; V[12]=-(r00*px+r01*py+r02*pz);
	V[1]=r10; V[5]=r11; V[9] =r12; V[13]=-(r10*px+r11*py+r12*pz);
	V[2]=r20; V[6]=r21; V[10]=r22; V[14]=-(r20*px+r21*py+r22*pz);
	V[3]=0;   V[7]=0;   V[11]=0;   V[15]=1;

	// Projection from asymmetric FOV (column-major)
	float tanL = tanf(fov.angleLeft), tanR = tanf(fov.angleRight);
	float tanU = tanf(fov.angleUp),   tanD = tanf(fov.angleDown);
	float w = tanR - tanL, h = tanU - tanD;

	float P[16] = {};
	P[0]  = 2.0f/w;             // P[0][0]
	P[5]  = 2.0f/h;             // P[1][1]
	P[8]  = (tanR+tanL)/w;      // P[2][0] — asymmetric X offset
	P[9]  = (tanU+tanD)/h;      // P[2][1] — asymmetric Y offset
	P[10] = -farZ/(farZ-nearZ); // P[2][2]
	P[14] = -(farZ*nearZ)/(farZ-nearZ); // P[3][2]
	P[11] = -1.0f;              // P[2][3] — perspective divide

	// VP = P * V (column-major)
	for (int c = 0; c < 4; c++)
		for (int r = 0; r < 4; r++) {
			float sum = 0;
			for (int k = 0; k < 4; k++)
				sum += P[k*4+r] * V[c*4+k];
			outVP[c*4+r] = sum;
		}
}

// General 4x4 matrix inverse (column-major). Returns false if singular.
static bool InvertMatrix4x4(const float m[16], float inv[16])
{
	float A[16];
	// Cofactor expansion
	A[0]  =  m[5]*(m[10]*m[15]-m[11]*m[14]) - m[9]*(m[6]*m[15]-m[7]*m[14]) + m[13]*(m[6]*m[11]-m[7]*m[10]);
	A[1]  = -(m[1]*(m[10]*m[15]-m[11]*m[14]) - m[9]*(m[2]*m[15]-m[3]*m[14]) + m[13]*(m[2]*m[11]-m[3]*m[10]));
	A[2]  =  m[1]*(m[6]*m[15]-m[7]*m[14]) - m[5]*(m[2]*m[15]-m[3]*m[14]) + m[13]*(m[2]*m[7]-m[3]*m[6]);
	A[3]  = -(m[1]*(m[6]*m[11]-m[7]*m[10]) - m[5]*(m[2]*m[11]-m[3]*m[10]) + m[9]*(m[2]*m[7]-m[3]*m[6]));
	A[4]  = -(m[4]*(m[10]*m[15]-m[11]*m[14]) - m[8]*(m[6]*m[15]-m[7]*m[14]) + m[12]*(m[6]*m[11]-m[7]*m[10]));
	A[5]  =  m[0]*(m[10]*m[15]-m[11]*m[14]) - m[8]*(m[2]*m[15]-m[3]*m[14]) + m[12]*(m[2]*m[11]-m[3]*m[10]);
	A[6]  = -(m[0]*(m[6]*m[15]-m[7]*m[14]) - m[4]*(m[2]*m[15]-m[3]*m[14]) + m[12]*(m[2]*m[7]-m[3]*m[6]));
	A[7]  =  m[0]*(m[6]*m[11]-m[7]*m[10]) - m[4]*(m[2]*m[11]-m[3]*m[10]) + m[8]*(m[2]*m[7]-m[3]*m[6]);
	A[8]  =  m[4]*(m[9]*m[15]-m[11]*m[13]) - m[8]*(m[5]*m[15]-m[7]*m[13]) + m[12]*(m[5]*m[11]-m[7]*m[9]);
	A[9]  = -(m[0]*(m[9]*m[15]-m[11]*m[13]) - m[8]*(m[1]*m[15]-m[3]*m[13]) + m[12]*(m[1]*m[11]-m[3]*m[9]));
	A[10] =  m[0]*(m[5]*m[15]-m[7]*m[13]) - m[4]*(m[1]*m[15]-m[3]*m[13]) + m[12]*(m[1]*m[7]-m[3]*m[5]);
	A[11] = -(m[0]*(m[5]*m[11]-m[7]*m[9]) - m[4]*(m[1]*m[11]-m[3]*m[9]) + m[8]*(m[1]*m[7]-m[3]*m[5]));
	A[12] = -(m[4]*(m[9]*m[14]-m[10]*m[13]) - m[8]*(m[5]*m[14]-m[6]*m[13]) + m[12]*(m[5]*m[10]-m[6]*m[9]));
	A[13] =  m[0]*(m[9]*m[14]-m[10]*m[13]) - m[8]*(m[1]*m[14]-m[2]*m[13]) + m[12]*(m[1]*m[10]-m[2]*m[9]);
	A[14] = -(m[0]*(m[5]*m[14]-m[6]*m[13]) - m[4]*(m[1]*m[14]-m[2]*m[13]) + m[12]*(m[1]*m[6]-m[2]*m[5]));
	A[15] =  m[0]*(m[5]*m[10]-m[6]*m[9]) - m[4]*(m[1]*m[10]-m[2]*m[9]) + m[8]*(m[1]*m[6]-m[2]*m[5]);

	float det = m[0]*A[0] + m[4]*A[1] + m[8]*A[2] + m[12]*A[3];
	if (fabsf(det) < 1e-12f) return false;
	float invDet = 1.0f / det;
	for (int i = 0; i < 16; i++) inv[i] = A[i] * invDet;
	return true;
}

// Column-major 4x4 multiply: out = A * B
static void MulMatrix4x4(const float A[16], const float B[16], float out[16])
{
	for (int c = 0; c < 4; c++)
		for (int r = 0; r < 4; r++) {
			float sum = 0;
			for (int k = 0; k < 4; k++)
				sum += A[k*4+r] * B[c*4+k];
			out[c*4+r] = sum;
		}
}

static bool ComputeWarpPoseClipToClip(const XrPosef& prev, const XrPosef& cur,
    const XrFovf& fov, float nearZ, float farZ, float clipToClip[16])
{
	if (!clipToClip || fabsf(farZ - nearZ) < 1e-6f)
		return false;
	if (fabsf(nearZ) < 1e-6f || fabsf(farZ) < 1e-6f)
		return false;

	// Compute deltaV = V_prev * inv(V_cur).
	// This maps current warp view to previous warp view using relative poses only.
	float pqx=prev.orientation.x, pqy=prev.orientation.y, pqz=prev.orientation.z, pqw=prev.orientation.w;
	float Rp00=1-2*(pqy*pqy+pqz*pqz), Rp01=2*(pqx*pqy-pqz*pqw), Rp02=2*(pqx*pqz+pqy*pqw);
	float Rp10=2*(pqx*pqy+pqz*pqw), Rp11=1-2*(pqx*pqx+pqz*pqz), Rp12=2*(pqy*pqz-pqx*pqw);
	float Rp20=2*(pqx*pqz-pqy*pqw), Rp21=2*(pqy*pqz+pqx*pqw), Rp22=1-2*(pqx*pqx+pqy*pqy);

	float cqx=cur.orientation.x, cqy=cur.orientation.y, cqz=cur.orientation.z, cqw=cur.orientation.w;
	float Rc00=1-2*(cqy*cqy+cqz*cqz), Rc01=2*(cqx*cqy-cqz*cqw), Rc02=2*(cqx*cqz+cqy*cqw);
	float Rc10=2*(cqx*cqy+cqz*cqw), Rc11=1-2*(cqx*cqx+cqz*cqz), Rc12=2*(cqy*cqz-cqx*cqw);
	float Rc20=2*(cqx*cqz-cqy*cqw), Rc21=2*(cqy*cqz+cqx*cqw), Rc22=1-2*(cqx*cqx+cqy*cqy);

	float d00=Rp00*Rc00+Rp10*Rc10+Rp20*Rc20, d01=Rp00*Rc01+Rp10*Rc11+Rp20*Rc21, d02=Rp00*Rc02+Rp10*Rc12+Rp20*Rc22;
	float d10=Rp01*Rc00+Rp11*Rc10+Rp21*Rc20, d11=Rp01*Rc01+Rp11*Rc11+Rp21*Rc21, d12=Rp01*Rc02+Rp11*Rc12+Rp21*Rc22;
	float d20=Rp02*Rc00+Rp12*Rc10+Rp22*Rc20, d21=Rp02*Rc01+Rp12*Rc11+Rp22*Rc21, d22=Rp02*Rc02+Rp12*Rc12+Rp22*Rc22;

	float dpx=cur.position.x-prev.position.x, dpy=cur.position.y-prev.position.y, dpz=cur.position.z-prev.position.z;
	float dt0=Rp00*dpx+Rp10*dpy+Rp20*dpz;
	float dt1=Rp01*dpx+Rp11*dpy+Rp21*dpz;
	float dt2=Rp02*dpx+Rp12*dpy+Rp22*dpz;

	float dV[16] = {};
	dV[0]=d00; dV[4]=d01; dV[8] =d02; dV[12]=dt0;
	dV[1]=d10; dV[5]=d11; dV[9] =d12; dV[13]=dt1;
	dV[2]=d20; dV[6]=d21; dV[10]=d22; dV[14]=dt2;
	dV[3]=0;   dV[7]=0;   dV[11]=0;   dV[15]=1;

	float tanL = tanf(fov.angleLeft), tanR = tanf(fov.angleRight);
	float tanU = tanf(fov.angleUp),   tanD = tanf(fov.angleDown);
	float w = tanR - tanL, h = tanU - tanD;
	if (fabsf(w) < 1e-6f || fabsf(h) < 1e-6f)
		return false;

	float P[16] = {};
	P[0]=2.0f/w;  P[8]=(tanR+tanL)/w;
	P[5]=2.0f/h;  P[9]=(tanU+tanD)/h;
	P[10]=-farZ/(farZ-nearZ); P[14]=-(farZ*nearZ)/(farZ-nearZ);
	P[11]=-1.0f;

	float Pi[16] = {};
	Pi[0]=w/2.0f;  Pi[12]=(tanR+tanL)/2.0f;
	Pi[5]=h/2.0f;  Pi[13]=(tanU+tanD)/2.0f;
	Pi[14]=-1.0f;
	Pi[11]=-(farZ-nearZ)/(farZ*nearZ); Pi[15]=1.0f/nearZ;

	float temp[16];
	MulMatrix4x4(dV, Pi, temp);
	MulMatrix4x4(P, temp, clipToClip);
	return true;
}

static bool DlssWarpUpscaleCallback(const ASWProvider::WarpUpscaleParams& p, ID3D11Texture2D** outResult)
{
	if (!s_dlssUpscaler || !s_dlssUpscaler->IsReady() || !outResult
	    || p.eye < 0 || p.eye > 1)
		return false;
	*outResult = nullptr;

	const bool continuousAFWHistory = AFWSingleEyeRenderActive();
	auto missingEvaluation = [&]() {
		s_dlssUpscaler->InvalidateHistory(continuousAFWHistory ? p.eye : p.eye + 2);
		return false;
	};

	// PrepareAlternateFrame sends the newly rendered eye through an identity
	// warp only to normalize OpenVR bounds. Its normal DLSS output already has
	// the correct color, eye, dimensions and temporal history, so reuse it.
	if (continuousAFWHistory && !p.temporalAFW) {
		if (!s_dlssMainOutputFresh[p.eye])
			return missingEvaluation();
		*outResult = s_dlssUpscaler->GetOutputDX11(p.eye);
		static bool s_loggedAuthoritativeReuse = false;
		if (!s_loggedAuthoritativeReuse && *outResult) {
			s_loggedAuthoritativeReuse = true;
			OOVR_LOG("AFW DLSS: reusing authoritative eye's normal DLSS output; two-pass path active");
		}
		return *outResult != nullptr;
	}

	if (!p.warpedColor || !p.ctx)
		return missingEvaluation();

	ID3D11Device* dev = nullptr;
	p.ctx->GetDevice(&dev);
	if (!dev) return missingEvaluation();

	// 1. Build clipToClip for warp-to-warp temporal alignment.
	//    Warp DLSS has its own temporal history from previous warp frames.
	//    MVs describe: where was each pixel of the current warp in the previous warp?
	//    Built from OpenXR VP matrices (convention-independent for clipToClip since Z-flip cancels).
	float clipToClip[16];
	bool hasValidMVs = false;

	if (s_hasPrevWarpPose[p.eye]) {
		// Compute deltaV = V_prev * inv(V_cur) directly from poses.
		// This gives a view-space transform (cur view → prev view) using only
		// the relative pose change, avoiding large absolute positions.
		//
		// V = [R^T | -R^T*p; 0|1], inv(V) = [R | p; 0|1]
		// deltaV = V_prev * inv(V_cur)
		//        = [Rp^T * Rc | Rp^T * (pc - pp); 0|1]
		const auto& prev = s_prevWarpPose[p.eye];
		const auto& cur  = p.warpPose;

		// Prev rotation matrix (from quaternion)
		float pqx=prev.orientation.x, pqy=prev.orientation.y, pqz=prev.orientation.z, pqw=prev.orientation.w;
		float Rp00=1-2*(pqy*pqy+pqz*pqz), Rp01=2*(pqx*pqy-pqz*pqw), Rp02=2*(pqx*pqz+pqy*pqw);
		float Rp10=2*(pqx*pqy+pqz*pqw), Rp11=1-2*(pqx*pqx+pqz*pqz), Rp12=2*(pqy*pqz-pqx*pqw);
		float Rp20=2*(pqx*pqz-pqy*pqw), Rp21=2*(pqy*pqz+pqx*pqw), Rp22=1-2*(pqx*pqx+pqy*pqy);

		// Cur rotation matrix
		float cqx=cur.orientation.x, cqy=cur.orientation.y, cqz=cur.orientation.z, cqw=cur.orientation.w;
		float Rc00=1-2*(cqy*cqy+cqz*cqz), Rc01=2*(cqx*cqy-cqz*cqw), Rc02=2*(cqx*cqz+cqy*cqw);
		float Rc10=2*(cqx*cqy+cqz*cqw), Rc11=1-2*(cqx*cqx+cqz*cqz), Rc12=2*(cqy*cqz-cqx*cqw);
		float Rc20=2*(cqx*cqz-cqy*cqw), Rc21=2*(cqy*cqz+cqx*cqw), Rc22=1-2*(cqx*cqx+cqy*cqy);

		// deltaRot = Rp^T * Rc (3x3)
		float d00=Rp00*Rc00+Rp10*Rc10+Rp20*Rc20, d01=Rp00*Rc01+Rp10*Rc11+Rp20*Rc21, d02=Rp00*Rc02+Rp10*Rc12+Rp20*Rc22;
		float d10=Rp01*Rc00+Rp11*Rc10+Rp21*Rc20, d11=Rp01*Rc01+Rp11*Rc11+Rp21*Rc21, d12=Rp01*Rc02+Rp11*Rc12+Rp21*Rc22;
		float d20=Rp02*Rc00+Rp12*Rc10+Rp22*Rc20, d21=Rp02*Rc01+Rp12*Rc11+Rp22*Rc21, d22=Rp02*Rc02+Rp12*Rc12+Rp22*Rc22;

		// deltaTranslation = Rp^T * (pc - pp)
		float dpx=cur.position.x-prev.position.x, dpy=cur.position.y-prev.position.y, dpz=cur.position.z-prev.position.z;
		float dt0=Rp00*dpx+Rp10*dpy+Rp20*dpz;
		float dt1=Rp01*dpx+Rp11*dpy+Rp21*dpz;
		float dt2=Rp02*dpx+Rp12*dpy+Rp22*dpz;

		// deltaV in column-major: maps cur view → prev view
		float dV[16] = {};
		dV[0]=d00; dV[4]=d01; dV[8] =d02; dV[12]=dt0;
		dV[1]=d10; dV[5]=d11; dV[9] =d12; dV[13]=dt1;
		dV[2]=d20; dV[6]=d21; dV[10]=d22; dV[14]=dt2;
		dV[3]=0;   dV[7]=0;   dV[11]=0;   dV[15]=1;

		// clipToClip = P * deltaV * P^{-1}
		float tanL = tanf(p.cachedFov.angleLeft), tanR = tanf(p.cachedFov.angleRight);
		float tanU = tanf(p.cachedFov.angleUp),   tanD = tanf(p.cachedFov.angleDown);
		float w = tanR - tanL, h = tanU - tanD;
		float n = p.nearZ, f = p.farZ;

		float P[16] = {};
		P[0]=2.0f/w;  P[8]=(tanR+tanL)/w;
		P[5]=2.0f/h;  P[9]=(tanU+tanD)/h;
		P[10]=-f/(f-n); P[14]=-(f*n)/(f-n);
		P[11]=-1.0f;

		float Pi[16] = {};
		Pi[0]=w/2.0f;  Pi[12]=(tanR+tanL)/2.0f;
		Pi[5]=h/2.0f;  Pi[13]=(tanU+tanD)/2.0f;
		Pi[14]=-1.0f;
		Pi[11]=-(f-n)/(f*n); Pi[15]=1.0f/n;

		float temp[16];
		MulMatrix4x4(dV, Pi, temp);
		MulMatrix4x4(P, temp, clipToClip);
		hasValidMVs = true;
	}

	// First warp frame or inversion failed — use identity (zero MVs, reset DLSS)
	if (!hasValidMVs) {
		memset(clipToClip, 0, sizeof(clipToClip));
		clipToClip[0] = clipToClip[5] = clipToClip[10] = clipToClip[15] = 1.0f;
	}

	// Store current warp pose for next frame's warp-to-warp MVs
	s_prevWarpPose[p.eye] = p.warpPose;
	s_hasPrevWarpPose[p.eye] = true;

	// Under AFW this reconstructed input immediately follows the authoritative
	// native source in the same per-eye DLSS history, and it retains that source's
	// projection phase. Legacy ASW keeps its proven zero-jitter private history.
	float warpJitterX = continuousAFWHistory ? p.sourceJitterX : 0.0f;
	float warpJitterY = continuousAFWHistory ? p.sourceJitterY : 0.0f;

	// 2. Get warp MVs. Prefer the simple-mode shader-produced texture (which
	// includes both head and game-MV contributions — correct for locomotion /
	// stick turns / NPC motion). Fall back to GenerateCameraMVs (head-only)
	// for the legacy/complex paths.
	ID3D11Texture2D* mvTex = nullptr;
	bool aswProvidedMVs = false;
	if (g_aswProvider) {
		mvTex = g_aswProvider->GetWarpMVTex(p.eye);
		aswProvidedMVs = (mvTex != nullptr);
	}

	if (!aswProvidedMVs) {
		if (!EnsureCameraMVResources(dev, p.renderW, p.renderH)) {
			dev->Release();
			return missingEvaluation();
		}

		ID3D11ShaderResourceView* depthSRV = GetOrCreateCameraMVDepthSRV(dev, p.cachedDepth);
		if (!depthSRV) {
			dev->Release();
			return missingEvaluation();
		}

		// No jitter in warp output → zero jitter delta and zero current jitter
		const bool generated = GenerateCameraMVs(p.ctx, depthSRV, p.renderW, p.renderH,
		    clipToClip,
		    0, 0,           // depthOffset: 0 (per-eye texture)
		    0.0f, 0.0f,     // jitterDeltaUV: 0 (no jitter in warp)
		    0.0f, 0.0f,     // currJitterUV: 0 (no jitter in warp)
		    nullptr, 0, 0,  // no game MVs
		    false, false, p.eye);
		if (!generated) { dev->Release(); return false; }
		mvTex = s_cameraMVTex;
	}

	ID3D11Texture2D* warpBiasMask = GenerateASWWarpReactiveMask(dev, p.ctx,
	    p.cachedDepth, p.warpedColor, p.renderW, p.renderH, true);

	// 3. Dispatch DLSS — warp handles, independent from game accumulation
	DlssUpscaler::DispatchParams params = {};
	params.color = p.warpedColor;
	params.colorSourceRegion = nullptr;
	params.motionVectors = mvTex;
	params.mvSourceRegion = nullptr;
	params.depth = p.cachedDepth;
	params.depthSourceRegion = nullptr;
	params.jitterX = warpJitterX;
	params.jitterY = warpJitterY;
	if (continuousAFWHistory) {
		params.deltaTimeMs = s_dlssAFWFrameDeltaMs;
	} else {
		static std::chrono::steady_clock::time_point s_lastWarpDispatch[2];
		const auto warpNow = std::chrono::steady_clock::now();
		float warpDeltaMs = 22.2f;
		if (s_lastWarpDispatch[p.eye].time_since_epoch().count() > 0) {
			const auto delta = std::chrono::duration_cast<std::chrono::microseconds>(
			    warpNow - s_lastWarpDispatch[p.eye]);
			warpDeltaMs = std::clamp(delta.count() / 1000.0f, 1.0f, 100.0f);
		}
		s_lastWarpDispatch[p.eye] = warpNow;
		params.deltaTimeMs = warpDeltaMs;
	}
	params.renderWidth = p.renderW;
	params.renderHeight = p.renderH;
	params.outputWidth = p.outputW;
	params.outputHeight = p.outputH;
	params.cameraNear = p.nearZ;
	params.cameraFar = p.farZ;
	params.sharpness = oovr_global_configuration.DlssSharpness();
	// Optional spatial-only ASW upscaler mode. Synthetic ASW frames do not have
	// the same jittered source history as real game frames, so accumulated warp
	// history can drift on thin alpha-tested foliage while moving.
	const uint8_t historyEyeBit = static_cast<uint8_t>(1u << p.eye);
	params.reset = oovr_global_configuration.ASWUpscalerReset()
	    || (!hasValidMVs && !aswProvidedMVs)
	    || (continuousAFWHistory
	        && (s_bridgeTemporalResetEyeMask & historyEyeBit) != 0);
	params.mvScaleX = (float)p.renderW;
	params.mvScaleY = (float)p.renderH;
	params.biasMask = warpBiasMask;
	params.biasMaskSourceRegion = nullptr;
	params.debugMode = 0;

	dev->Release();

	if (oovr_global_configuration.ASWUpscalerReset()) {
		static bool s_loggedReset = false;
		if (!s_loggedReset) {
			s_loggedReset = true;
			OOVR_LOG("ASW: DLSS warp upscaler reset enabled (spatial-only ASW upscaling)");
		}
	}
	if (warpBiasMask) {
		static bool s_loggedMask = false;
		if (!s_loggedMask) {
			s_loggedMask = true;
			OOVR_LOG("ASW: DLSS warp upscaler edge bias mask enabled");
		}
	}

	// AFW alternates native and reconstructed inputs through one continuous
	// per-eye history. Legacy injected ASW retains its separate warp handles.
	params.captureTemporalAFW = p.temporalAFW;
	const bool dispatched = continuousAFWHistory
	    ? s_dlssUpscaler->Dispatch(p.eye, p.ctx, params)
	    : s_dlssUpscaler->DispatchWarp(p.eye, p.ctx, params);
	if (!dispatched) {
		static int s_warpFail = 0;
		if (s_warpFail++ < 5)
			OOVR_LOGF("DLSS warp: DispatchWarp failed eye=%d render=%ux%u output=%ux%u",
			    p.eye, p.renderW, p.renderH, p.outputW, p.outputH);
		return false;
	}

	if (continuousAFWHistory)
		s_bridgeTemporalResetEyeMask &= static_cast<uint8_t>(~historyEyeBit);
	*outResult = continuousAFWHistory
	    ? s_dlssUpscaler->GetOutputDX11(p.eye)
	    : s_dlssUpscaler->GetWarpOutputDX11(p.eye);
	return (*outResult != nullptr);
}
#endif

#ifdef OC_HAS_FSR3
// FSR3 warp upscale callback — separate ASW history, matching the DLSS callback model.
static bool Fsr3WarpUpscaleCallback(const ASWProvider::WarpUpscaleParams& p,
    ID3D11Texture2D** outResult)
{
	if (!s_fsr3Upscaler || p.eye<0 || p.eye>1) return false;
    struct Attempt {
        Fsr3Upscaler* upscaler;int eye;bool accepted=false;
        ~Attempt() { if (!accepted) upscaler->InvalidateHistory(eye+2); }
    } attempt{s_fsr3Upscaler,p.eye};
    if (!s_fsr3Upscaler->IsReady() || !p.warpedColor || !p.ctx || !outResult) return false;
	*outResult = nullptr;

	ID3D11Device* dev = nullptr;
	p.ctx->GetDevice(&dev);
	if (!dev) return false;

	float clipToClip[16];
	bool hasValidMVs = false;
	if (s_fsr3HasPrevWarpPose[p.eye]) {
		hasValidMVs = ComputeWarpPoseClipToClip(s_fsr3PrevWarpPose[p.eye], p.warpPose,
		    p.cachedFov, p.nearZ, p.farZ, clipToClip);
	}
	if (!hasValidMVs) {
		memset(clipToClip, 0, sizeof(clipToClip));
		clipToClip[0] = clipToClip[5] = clipToClip[10] = clipToClip[15] = 1.0f;
	}
	s_fsr3PrevWarpPose[p.eye] = p.warpPose;
	s_fsr3HasPrevWarpPose[p.eye] = true;

	ID3D11Texture2D* mvTex = nullptr;
	bool aswProvidedMVs = false;
	if (g_aswProvider) {
		mvTex = g_aswProvider->GetWarpMVTex(p.eye);
		aswProvidedMVs = (mvTex != nullptr);
	}

	if (!aswProvidedMVs) {
		if (!EnsureCameraMVResources(dev, p.renderW, p.renderH)) {
			dev->Release();
			return false;
		}

		ID3D11ShaderResourceView* depthSRV = GetOrCreateCameraMVDepthSRV(dev, p.cachedDepth);
		if (!depthSRV) {
			dev->Release();
			return false;
		}

		const bool generated = GenerateCameraMVs(p.ctx, depthSRV, p.renderW, p.renderH,
		    clipToClip,
		    0, 0,
		    0.0f, 0.0f,
		    0.0f, 0.0f,
		    nullptr, 0, 0,
		    false, false, p.eye);
		if (!generated) { dev->Release(); return false; }
		mvTex = s_cameraMVTex;
	}

	ID3D11Texture2D* warpReactiveMask = GenerateASWWarpReactiveMask(dev, p.ctx,
	    p.cachedDepth, p.warpedColor, p.renderW, p.renderH, false);

	Fsr3Upscaler::DispatchParams params = {};
	params.color = p.warpedColor;
	params.colorSourceRegion = nullptr;
	params.motionVectors = mvTex;
	params.mvSourceRegion = nullptr;
	params.depth = p.cachedDepth;
	params.depthSourceRegion = nullptr;
	params.reactiveMask = warpReactiveMask;
	params.reactiveSourceRegion = nullptr;
	params.jitterX = 0.0f;
	params.jitterY = 0.0f;
	static std::chrono::steady_clock::time_point previousWarp[2];
    const auto warpNow=std::chrono::steady_clock::now();
    params.deltaTimeMs=previousWarp[p.eye].time_since_epoch().count()>0
        ? std::clamp(std::chrono::duration<float,std::milli>(warpNow-previousWarp[p.eye]).count(),1.f,100.f)
        : 22.2f;
    previousWarp[p.eye]=warpNow;
	params.renderWidth = p.renderW;
	params.renderHeight = p.renderH;
	params.outputWidth = p.outputW;
	params.outputHeight = p.outputH;
	params.cameraNear = p.nearZ;
	params.cameraFar = p.farZ;
	params.cameraFovY = 2.0f * atanf((tanf(p.cachedFov.angleUp)-tanf(p.cachedFov.angleDown))*0.5f);
	params.sharpness = oovr_global_configuration.Fsr3Sharpness();
	params.reset = oovr_global_configuration.ASWUpscalerReset()
	    || (!hasValidMVs && !aswProvidedMVs);
	params.jitterCancellation = false;
	params.mvScale = 1.0f;
	params.viewToMeters = oovr_global_configuration.Fsr3ViewToMeters();

	dev->Release();

	if (oovr_global_configuration.ASWUpscalerReset()) {
		static bool s_loggedReset = false;
		if (!s_loggedReset) {
			s_loggedReset = true;
			OOVR_LOG("ASW: FSR3 warp upscaler reset enabled (spatial-only ASW upscaling)");
		}
	}
	if (warpReactiveMask) {
		static bool s_loggedMask = false;
		if (!s_loggedMask) {
			s_loggedMask = true;
			OOVR_LOG("ASW: FSR3 warp upscaler reactive mask enabled");
		}
	}

	if (!s_fsr3Upscaler->DispatchWarp(p.eye, p.ctx, params)) {
		static int s_warpFail = 0;
		if (s_warpFail++ < 5)
			OOVR_LOGF("FSR3 warp: DispatchWarp failed eye=%d render=%ux%u output=%ux%u mv=%s reset=%d",
			    p.eye, p.renderW, p.renderH, p.outputW, p.outputH,
			    mvTex ? (aswProvidedMVs ? "asw" : "generated") : "none",
			    params.reset ? 1 : 0);
		return false;
	}

	*outResult = s_fsr3Upscaler->GetWarpOutputDX11(p.eye);
	attempt.accepted=(*outResult != nullptr);
	return attempt.accepted;
}
#endif

// Shader HLSL headers are embedded as Win32 resources (avoids MSVC string literal size limits)
#include "../resources.h"

EXTERN_C IMAGE_DOS_HEADER __ImageBase;
#define HINST_THISCOMPONENT ((HINSTANCE) & __ImageBase)

static std::string LoadHLSLResource(int resourceId)
{
	HRSRC hRes = FindResource(HINST_THISCOMPONENT, MAKEINTRESOURCE(resourceId), MAKEINTRESOURCE(RES_T_HLSL));
	if (!hRes)
		return "";
	HGLOBAL hData = LoadResource(HINST_THISCOMPONENT, hRes);
	if (!hData)
		return "";
	DWORD size = SizeofResource(HINST_THISCOMPONENT, hRes);
	const char* data = static_cast<const char*>(LockResource(hData));
	return std::string(data, size);
}

constexpr char fs_shader_code[] = R"_(
Texture2D shaderTexture : register(t0);

SamplerState SampleType : register(s0);

struct psIn {
	float4 pos : SV_POSITION;
	float2 tex : TEXCOORD0;
};

psIn vs_fs(uint vI : SV_VERTEXID)
{
	psIn output;
    output.tex = float2(vI&1,vI>>1);
    output.pos = float4((output.tex.x-0.5f)*2,-(output.tex.y-0.5f)*2,0,1);
	output.tex.y = 1.0f - output.tex.y;
	return output;
}

float4 ps_fs(psIn inputPS) : SV_TARGET
{
	float4 textureColor = shaderTexture.Sample(SampleType, inputPS.tex);
	return textureColor;
})_";

// ── DLAA: Directionally Localized Anti-Aliasing ──
// Based on Dmitry Andreev's algorithm (LucasArts, GDC 2011).
// Ported from BlueSkyDefender's ReShade implementation (CC BY 3.0).
// Two-pass post-process: PreFilter detects edges, then short+long edge AA smooths jaggies.
constexpr char dlaa_shader_code[] = R"_(
cbuffer DLAACB : register(b0) {
	float2 rcpFrame;    // 1.0/width, 1.0/height
	float dlaaLambda;   // edge sensitivity (default 3.0)
	float dlaaEpsilon;  // luminance threshold (default 0.1)
};

Texture2D srcTex : register(t0);
Texture2D preTex : register(t1);  // pre-filtered texture (pass 2 only)
SamplerState pointSamp : register(s0);

struct VsOut {
	float4 pos : SV_POSITION;
	float2 uv  : TEXCOORD0;
};

VsOut vs_dlaa(uint id : SV_VERTEXID) {
	VsOut o;
	o.uv  = float2(id & 1, id >> 1);
	o.pos = float4((o.uv.x - 0.5) * 2.0, -(o.uv.y - 0.5) * 2.0, 0, 1);
	return o;
}

// Luminance via green channel (perceptually dominant)
float LI(float3 v) { return dot(v.ggg, float3(0.333, 0.333, 0.333)); }

// Helper: sample source texture at pixel offset
float4 LP(float2 uv, float ox, float oy) {
	return srcTex.SampleLevel(pointSamp, uv + float2(ox, oy) * rcpFrame, 0);
}

// ── Pass 1: PreFilter — compute edge luminance, store in alpha ──
float4 ps_dlaa_pre(VsOut input) : SV_TARGET {
	float4 center = LP(input.uv,  0,  0);
	float4 left   = LP(input.uv, -1,  0);
	float4 right  = LP(input.uv,  1,  0);
	float4 top    = LP(input.uv,  0, -1);
	float4 bottom = LP(input.uv,  0,  1);

	float4 edges = 4.0 * abs((left + right + top + bottom) - 4.0 * center);
	float edgesLum = LI(edges.rgb);

	return float4(center.rgb, edgesLum);
}

// Helper: sample pre-filtered texture at pixel offset
float4 SLP(float2 uv, float ox, float oy) {
	return preTex.SampleLevel(pointSamp, uv + float2(ox, oy) * rcpFrame, 0);
}

// ── Pass 2: DLAA — short edge + long edge anti-aliasing ──
float4 ps_dlaa_main(VsOut input) : SV_TARGET {
	// dlaaLambda and dlaaEpsilon come from DLAACB constant buffer

	// Short edge filter: sample center + 4 neighbors from pre-filtered texture
	float4 Center = SLP(input.uv, 0, 0);
	float4 Left   = SLP(input.uv, -1.0, 0);
	float4 Right  = SLP(input.uv,  1.0, 0);
	float4 Up     = SLP(input.uv,  0, -1.0);
	float4 Down   = SLP(input.uv,  0,  1.0);

	float4 combH = 2.0 * (Left + Right);
	float4 combV = 2.0 * (Up + Down);

	float4 CenterDiffH = abs(combH - 4.0 * Center) / 4.0;
	float4 CenterDiffV = abs(combV - 4.0 * Center) / 4.0;

	float4 blurredH = (combH + 2.0 * Center) / 6.0;
	float4 blurredV = (combV + 2.0 * Center) / 6.0;

	float LumH  = LI(CenterDiffH.rgb);
	float LumV  = LI(CenterDiffV.rgb);
	float LumHB = LI(blurredH.rgb);
	float LumVB = LI(blurredV.rgb);

	float satAmountH = saturate((dlaaLambda * LumH - dlaaEpsilon) / LumVB);
	float satAmountV = saturate((dlaaLambda * LumV - dlaaEpsilon) / LumHB);

	// Apply short edge AA
	float4 DLAA = lerp(Center, blurredH, satAmountV);
	DLAA = lerp(DLAA, blurredV, satAmountH * 0.5);

	// Long edge filter: 16 additional samples along H and V axes
	float4 HNeg  = Left;
	float4 HNegA = SLP(input.uv, -3.5, 0.0);
	float4 HNegB = SLP(input.uv, -5.5, 0.0);
	float4 HNegC = SLP(input.uv, -7.5, 0.0);
	float4 HPos  = Right;
	float4 HPosA = SLP(input.uv,  3.5, 0.0);
	float4 HPosB = SLP(input.uv,  5.5, 0.0);
	float4 HPosC = SLP(input.uv,  7.5, 0.0);

	float4 VNeg  = Up;
	float4 VNegA = SLP(input.uv, 0.0, -3.5);
	float4 VNegB = SLP(input.uv, 0.0, -5.5);
	float4 VNegC = SLP(input.uv, 0.0, -7.5);
	float4 VPos  = Down;
	float4 VPosA = SLP(input.uv, 0.0,  3.5);
	float4 VPosB = SLP(input.uv, 0.0,  5.5);
	float4 VPosC = SLP(input.uv, 0.0,  7.5);

	float4 AvgBlurH = (HNeg + HNegA + HNegB + HNegC + HPos + HPosA + HPosB + HPosC) / 8.0;
	float4 AvgBlurV = (VNeg + VNegA + VNegB + VNegC + VPos + VPosA + VPosB + VPosC) / 8.0;

	// Edge activation from alpha channel (pre-computed edge luminance)
	float EAH = saturate(AvgBlurH.a * 2.0 - 1.0);
	float EAV = saturate(AvgBlurV.a * 2.0 - 1.0);

	float longEdge = abs(EAH - EAV) + abs(LumH + LumV);

	if (longEdge > 0.2) {
		// Re-read original pixels for accurate blending
		float4 left_  = LP(input.uv, -1, 0);
		float4 right_ = LP(input.uv,  1, 0);
		float4 up_    = LP(input.uv,  0, -1);
		float4 down_  = LP(input.uv,  0,  1);

		float LongBlurLumH = LI(AvgBlurH.rgb);
		float LongBlurLumV = LI(AvgBlurV.rgb);

		float centerLI = LI(Center.rgb);
		float leftLI   = LI(left_.rgb);
		float rightLI  = LI(right_.rgb);
		float upLI     = LI(up_.rgb);
		float downLI   = LI(down_.rgb);

		float blurUp    = saturate(0.0 + (LongBlurLumH - upLI)     / (centerLI - upLI + 0.0001));
		float blurLeft  = saturate(0.0 + (LongBlurLumV - leftLI)   / (centerLI - leftLI + 0.0001));
		float blurDown  = saturate(1.0 + (LongBlurLumH - centerLI) / (centerLI - downLI + 0.0001));
		float blurRight = saturate(1.0 + (LongBlurLumV - centerLI) / (centerLI - rightLI + 0.0001));

		float4 UDLR = float4(blurLeft, blurRight, blurUp, blurDown);
		if (UDLR.r == 0 && UDLR.g == 0 && UDLR.b == 0 && UDLR.a == 0)
			UDLR = float4(1, 1, 1, 1);

		float4 V = lerp(left_,  Center, UDLR.x);
		V = lerp(right_, V, UDLR.y);
		float4 H = lerp(up_,    Center, UDLR.z);
		H = lerp(down_,  H, UDLR.w);

		DLAA = lerp(DLAA, V, EAV);
		DLAA = lerp(DLAA, H, EAH);
	}

	return float4(DLAA.rgb, 1.0);
}
)_";

// ── FSR upscale: AMD FidelityFX Super Resolution 1.0 (MIT license) ──
// Official AMD EASU + RCAS shaders, compiled from embedded ffx_a.h + ffx_fsr1.h at runtime.
// Pixel shader wrappers provide Gather/Load callbacks and entry points.

// EASU wrapper: edge-adaptive 12-tap Lanczos upscaler using Gather operations
// VrsRadius: x=projCenterX, y=projCenterY, z=innerRadiusSq, w=flag (>0.5=enabled)
// When VRS radius matching is active:
//   - Inside inner radius: full 12-tap EASU (clean 1x1 pixels)
//   - Beyond inner radius: cheap bilinear (avoids shimmer from VRS-degraded input)
static const char fsr_easu_wrapper[] = R"_(
cbuffer CB : register(b0) { uint4 Const0; uint4 Const1; uint4 Const2; uint4 Const3; float4 VrsRadius; };
Texture2D InputTexture : register(t0);
SamplerState samLinearClamp : register(s0);
AF4 FsrEasuRF(AF2 p) { return InputTexture.GatherRed(samLinearClamp, p); }
AF4 FsrEasuGF(AF2 p) { return InputTexture.GatherGreen(samLinearClamp, p); }
AF4 FsrEasuBF(AF2 p) { return InputTexture.GatherBlue(samLinearClamp, p); }
struct VsOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VsOut vs_fsr(uint id : SV_VERTEXID) {
	VsOut o;
	o.uv = float2(id & 1, id >> 1);
	o.pos = float4((o.uv.x - 0.5) * 2.0, -(o.uv.y - 0.5) * 2.0, 0, 1);
	return o;
}
float4 ps_easu(VsOut input) : SV_TARGET {
	// VRS radius matching: outside the VRS inner radius, use bilinear instead of EASU
	if (VrsRadius.w > 0.5) {
		float2 dc = input.uv - VrsRadius.xy;
		float distSq = dot(dc, dc);
		if (distSq > VrsRadius.z) {
			return InputTexture.SampleLevel(samLinearClamp, input.uv, 0);
		}
	}
	AF3 c;
	FsrEasuF(c, AU2(input.pos.xy), Const0, Const1, Const2, Const3);
	return float4(c, 1.0);
}
)_";

// RCAS wrapper: robust contrast-adaptive sharpening (5-tap cross)
// VrsRadius matching: skip sharpening outside VRS inner radius (sharpening VRS-degraded pixels amplifies artifacts)
static const char fsr_rcas_wrapper[] = R"_(
cbuffer CB : register(b0) { uint4 Const0; uint4 Const1; uint4 Const2; uint4 Const3; float4 VrsRadius; };
Texture2D InputTexture : register(t0);
SamplerState samLinearClamp : register(s0);
AF4 FsrRcasLoadF(ASU2 p) { return InputTexture.Load(int3(p, 0)); }
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}
struct VsOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VsOut vs_fsr(uint id : SV_VERTEXID) {
	VsOut o;
	o.uv = float2(id & 1, id >> 1);
	o.pos = float4((o.uv.x - 0.5) * 2.0, -(o.uv.y - 0.5) * 2.0, 0, 1);
	return o;
}
float4 ps_rcas(VsOut input) : SV_TARGET {
	// VRS radius matching: outside the VRS inner radius, skip sharpening (just pass through)
	if (VrsRadius.w > 0.5) {
		float2 dc = input.uv - VrsRadius.xy;
		if (dot(dc, dc) > VrsRadius.z) {
			return InputTexture.Load(int3(input.pos.xy, 0));
		}
	}
	AF1 r, g, b;
	FsrRcasF(r, g, b, AU2(input.pos.xy), Const0);
	return float4(r, g, b, 1.0);
}
)_";

static void XTrace(LPCSTR lpszFormat, ...)
{
	va_list args;
	va_start(args, lpszFormat);
	int nBuf;
	char szBuffer[512]; // get rid of this hard-coded buffer
	nBuf = _vsnprintf_s(szBuffer, 511, lpszFormat, args);
	OutputDebugStringA(szBuffer);
	OOVR_LOG(szBuffer);
	va_end(args);
}

#define ERR(msg)                                                                                                                                       \
	{                                                                                                                                                  \
		std::string str = "Hit DX11-related error " + string(msg) + " at " __FILE__ ":" + std::to_string(__LINE__) + " func " + std::string(__func__); \
		OOVR_LOG(str.c_str());                                                                                                                         \
		OOVR_MESSAGE(str.c_str(), "Errored func!");                                                                                                    \
		/**((int*)NULL) = 0;*/                                                                                                                         \
		throw str;                                                                                                                                     \
	}

void DX11Compositor::ThrowIfFailed(HRESULT test)
{
	if ((test) != S_OK) {
		OOVR_FAILED_DX_ABORT(device->GetDeviceRemovedReason());
		throw "ThrowIfFailed err";
	}
}

ID3DBlob* d3d_compile_shader(const char* hlsl, const char* entrypoint, const char* target)
{
	DWORD flags = D3DCOMPILE_PACK_MATRIX_COLUMN_MAJOR | D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_WARNINGS_ARE_ERRORS;
#ifdef _DEBUG
	flags |= D3DCOMPILE_SKIP_OPTIMIZATION | D3DCOMPILE_DEBUG;
#else
	flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif

	ID3DBlob *compiled = nullptr;
	if (!CompileOrLoadCached(hlsl, strlen(hlsl), entrypoint, target, flags, &compiled))
		OOVR_ABORTF("Error: Shader compile failed for %s", entrypoint);
	return compiled;
}

ID3D11RenderTargetView* d3d_make_rtv(ID3D11Device* d3d_device, XrBaseInStructure& swapchain_img, const DXGI_FORMAT& format)
{
	ID3D11RenderTargetView* result = nullptr;

	// Get information about the swapchain image that OpenXR made for us
	XrSwapchainImageD3D11KHR& d3d_swapchain_img = (XrSwapchainImageD3D11KHR&)swapchain_img;

	// Create a render target view resource for the swapchain image
	D3D11_RENDER_TARGET_VIEW_DESC target_desc = {};
	target_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
	target_desc.Format = format;
	target_desc.Texture2D.MipSlice = 0;
	OOVR_FAILED_DX_ABORT(d3d_device->CreateRenderTargetView(d3d_swapchain_img.texture, &target_desc, &result));

	return result;
}

DX11Compositor::DX11Compositor(ID3D11Texture2D* initial)
{
	initial->GetDevice(&device);
	device->GetImmediateContext(&context);
	OOVR_LOGF("Foveation shader guard v1: game-device shader capture %s",
	    ocu_vrs_guard::InstallShaderCapture(device) ? "installed" : "unavailable");
	UpdateMipBiasForUpscaler(context);

	// Shaders for inverting copy
	ID3DBlob* fs_vert_shader_blob = d3d_compile_shader(fs_shader_code, "vs_fs", "vs_5_0");
	ID3DBlob* fs_pixel_shader_blob = d3d_compile_shader(fs_shader_code, "ps_fs", "ps_5_0");
	OOVR_FAILED_DX_ABORT(device->CreateVertexShader(fs_vert_shader_blob->GetBufferPointer(), fs_vert_shader_blob->GetBufferSize(), nullptr, &fs_vshader));
	OOVR_FAILED_DX_ABORT(device->CreatePixelShader(fs_pixel_shader_blob->GetBufferPointer(), fs_pixel_shader_blob->GetBufferSize(), nullptr, &fs_pshader));

	// Create a texture sampler state description.
	D3D11_SAMPLER_DESC samplerDesc;
	samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.MipLODBias = 0.0f;
	samplerDesc.MaxAnisotropy = 4;
	samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
	samplerDesc.BorderColor[0] = 0;
	samplerDesc.BorderColor[1] = 0;
	samplerDesc.BorderColor[2] = 0;
	samplerDesc.BorderColor[3] = 0;
	samplerDesc.MinLOD = 0;
	samplerDesc.MaxLOD = 0;

	// Create the texture sampler state.
	OOVR_FAILED_DX_ABORT(device->CreateSamplerState(&samplerDesc, &quad_sampleState));

	// ── DLAA shader init (two-pass: pre-filter + directional AA) ──
	if (oovr_global_configuration.DlaaEnabled() || oovr_global_configuration.BlueSkyDefenderEnabled()) {
		ID3DBlob* dlaa_vs_blob = d3d_compile_shader(dlaa_shader_code, "vs_dlaa", "vs_5_0");
		ID3DBlob* dlaa_pre_blob = d3d_compile_shader(dlaa_shader_code, "ps_dlaa_pre", "ps_5_0");
		ID3DBlob* dlaa_main_blob = d3d_compile_shader(dlaa_shader_code, "ps_dlaa_main", "ps_5_0");
		if (dlaa_vs_blob && dlaa_pre_blob && dlaa_main_blob) {
			HRESULT hr1 = device->CreateVertexShader(dlaa_vs_blob->GetBufferPointer(), dlaa_vs_blob->GetBufferSize(), nullptr, &dlaa_vshader);
			HRESULT hr2 = device->CreatePixelShader(dlaa_pre_blob->GetBufferPointer(), dlaa_pre_blob->GetBufferSize(), nullptr, &dlaa_pre_pshader);
			HRESULT hr3 = device->CreatePixelShader(dlaa_main_blob->GetBufferPointer(), dlaa_main_blob->GetBufferSize(), nullptr, &dlaa_main_pshader);
			dlaa_vs_blob->Release();
			dlaa_pre_blob->Release();
			dlaa_main_blob->Release();

			if (SUCCEEDED(hr1) && SUCCEEDED(hr2) && SUCCEEDED(hr3)) {
				// Constant buffer: float2 rcpFrame + float2 pad = 16 bytes
				D3D11_BUFFER_DESC cbd = {};
				cbd.ByteWidth = 16;
				cbd.Usage = D3D11_USAGE_DYNAMIC;
				cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
				cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

				// Point sampler for DLAA (we use SampleLevel with point filtering)
				D3D11_SAMPLER_DESC psd = {};
				psd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
				psd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
				psd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
				psd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
				psd.MaxLOD = 0;

				if (SUCCEEDED(device->CreateBuffer(&cbd, nullptr, &dlaa_cbuffer)) && SUCCEEDED(device->CreateSamplerState(&psd, &dlaa_pointSampler))) {
					dlaaReady = true;
					OOVR_LOG("DLAA/PostAA: Shaders compiled and ready");
				}
			}
		} else {
			if (dlaa_vs_blob)
				dlaa_vs_blob->Release();
			if (dlaa_pre_blob)
				dlaa_pre_blob->Release();
			if (dlaa_main_blob)
				dlaa_main_blob->Release();
		}
		if (!dlaaReady) {
			OOVR_LOG("DLAA/PostAA: Shader compilation failed — falling back to no AA");
		}
	}

	// ── FSR upscale shader init: AMD FidelityFX EASU + RCAS (two-pass) ──
	// Compile shaders when either FSR (EASU upscaling) or CAS (RCAS sharpening) is enabled
	if (oovr_global_configuration.FsrEnabled() || oovr_global_configuration.CasEnabled()) {
		// Load AMD FidelityFX headers from Win32 resources
		std::string ffx_a_src = LoadHLSLResource(RES_O_FFX_A);
		std::string ffx_fsr1_src = LoadHLSLResource(RES_O_FFX_FSR1);
		if (ffx_a_src.empty() || ffx_fsr1_src.empty()) {
			OOVR_LOG("FSR: Failed to load AMD FidelityFX HLSL resources");
		}

		// Build shader sources by concatenating AMD headers + our pixel shader wrappers
		std::string easu_hlsl = std::string("#define A_GPU 1\n#define A_HLSL 1\n#define FSR_EASU_F 1\n")
		    + ffx_a_src + "\n" + ffx_fsr1_src + "\n" + fsr_easu_wrapper;
		std::string rcas_hlsl = std::string("#define A_GPU 1\n#define A_HLSL 1\n#define FSR_RCAS_F 1\n#define FSR_RCAS_DENOISE 1\n")
		    + ffx_a_src + "\n" + ffx_fsr1_src + "\n" + fsr_rcas_wrapper;

		ID3DBlob* fsr_vs_blob = d3d_compile_shader(easu_hlsl.c_str(), "vs_fsr", "vs_5_0");
		ID3DBlob* easu_ps_blob = d3d_compile_shader(easu_hlsl.c_str(), "ps_easu", "ps_5_0");
		ID3DBlob* rcas_ps_blob = d3d_compile_shader(rcas_hlsl.c_str(), "ps_rcas", "ps_5_0");
		if (fsr_vs_blob && easu_ps_blob && rcas_ps_blob) {
			HRESULT hr1 = device->CreateVertexShader(fsr_vs_blob->GetBufferPointer(), fsr_vs_blob->GetBufferSize(), nullptr, &fsr_vshader);
			HRESULT hr2 = device->CreatePixelShader(easu_ps_blob->GetBufferPointer(), easu_ps_blob->GetBufferSize(), nullptr, &fsr_pshader);
			HRESULT hr3 = device->CreatePixelShader(rcas_ps_blob->GetBufferPointer(), rcas_ps_blob->GetBufferSize(), nullptr, &cas_pshader);
			fsr_vs_blob->Release();
			easu_ps_blob->Release();
			rcas_ps_blob->Release();

			if (SUCCEEDED(hr1) && SUCCEEDED(hr2) && SUCCEEDED(hr3)) {
				D3D11_BUFFER_DESC cbd = {};
				cbd.ByteWidth = 80; // AMD FSR: 4x uint4 (64 bytes) + VrsRadius float4 (16 bytes)
				cbd.Usage = D3D11_USAGE_DYNAMIC;
				cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
				cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
				if (SUCCEEDED(device->CreateBuffer(&cbd, nullptr, &fsr_cbuffer))) {
					fsrReady = true;
					OOVR_LOGF("FSR/CAS shaders initialized (fsr=%s scale=%.2f, cas=%s sharpness=%.2f)",
					    oovr_global_configuration.FsrEnabled() ? "on" : "off",
					    oovr_global_configuration.FsrRenderScale(),
					    oovr_global_configuration.CasEnabled() ? "on" : "off",
					    oovr_global_configuration.CasSharpness());
				}
			}
		}
		if (!fsrReady) {
			OOVR_LOG("FSR AMD shader compilation failed — falling back to normal rendering");
		}
	}

	// Alpha-fix shader: forces alpha=1.0 on swapchain after FSR3 output.
	// VirtualDesktop-OpenXR doesn't clear alpha for layer 0 (assumes app writes alpha=1.0),
	// but FSR3 preserves the game's alpha values which can be < 1.0 in Creation Engine.
	// The OVR compositor uses premultiplied alpha, so alpha < 1.0 = semi-transparent ghosting.
	if (!alphaFix_pshader) {
		static const char* alphaFixSrc = "float4 main() : SV_Target { return float4(0, 0, 0, 1); }";
		ID3DBlob* blob = d3d_compile_shader(alphaFixSrc, "main", "ps_5_0");
		if (blob) {
			device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &alphaFix_pshader);
			blob->Release();
		}
	}
	if (!alphaFix_blendState) {
		D3D11_BLEND_DESC bd = {};
		bd.RenderTarget[0].BlendEnable = FALSE;
		bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
		device->CreateBlendState(&bd, &alphaFix_blendState);
	}

	// NOTE: VRS is NOT initialized here — it's lazily initialized in the outer Invoke()
	// only on the dxcomp compositor. This prevents temporary compositors from calling
	// NvAPI_Initialize/Disable/Unload and interfering with the active VRS state.
}

DX11Compositor::~DX11Compositor()
{
	// [KB-DIAG] Log which compositor is being destroyed and check proximity to dxcomp
	bool iAmDxcomp = (BaseCompositor::dxcomp == this);
	if (iAmDxcomp) {
		RDMRenderScope::SetDrawInterceptor(nullptr, nullptr);
		s_menuLayerRenderer.ResetFrame(true);
		s_menuLayerFrameActive.store(false, std::memory_order_release);
		s_menuLayerPresentationFailed = false;
		s_menuJitterPaused = false;
		s_menuSubmitted[0] = {}; s_menuSubmitted[1] = {};
		s_menuSubmittedMask = 0;
		s_menuAdmittedTexture.Reset();
	}
	ID3D11Device* preDtorDev = nullptr;
	if (BaseCompositor::dxcomp && !iAmDxcomp) {
		preDtorDev = BaseCompositor::dxcomp->GetDevice();
	}
	OOVR_LOGF("[KB-DIAG] ~DX11Compositor: this=0x%llX dxcomp=0x%llX iAmDxcomp=%d dev=0x%llX dxcomp->dev=0x%llX chain=0x%llX",
	    (unsigned long long)(uintptr_t)this,
	    (unsigned long long)(uintptr_t)BaseCompositor::dxcomp,
	    (int)iAmDxcomp,
	    (unsigned long long)(uintptr_t)device,
	    (unsigned long long)(uintptr_t)preDtorDev,
	    (unsigned long long)(uintptr_t)chain);

	// This is Skyrim/ENB's shared immediate context.  Drain outstanding work before
	// releasing OCU resources, but do not erase the application's pipeline state.
	// ClearState here broke the companion-window render whenever an overlay-owned
	// compositor was destroyed (garbage on Steam Link, black on VDXR).
	if (context) {
		context->Flush();
	}
	if (iAmDxcomp) {
		ShutdownMipBiasHook();
	}
	ReleaseFsr3PostAASRVs();

	for (auto&& rtv : swapchain_rtvs)
		rtv->Release();

	swapchain_rtvs.clear();

	for (auto&& tex : resolvedMSAATextures)
		tex->Release();

	resolvedMSAATextures.clear();

	// Cached SRV cleanup
	if (cachedSrcSRV)
		cachedSrcSRV->Release();
	for (auto&& srv : resolvedMSAA_SRVs)
		if (srv)
			srv->Release();
	resolvedMSAA_SRVs.clear();

	// DLAA cleanup
	if (dlaa_vshader)
		dlaa_vshader->Release();
	if (dlaa_pre_pshader)
		dlaa_pre_pshader->Release();
	if (dlaa_main_pshader)
		dlaa_main_pshader->Release();
	if (dlaa_cbuffer)
		dlaa_cbuffer->Release();
	if (dlaaIntermediateRTV)
		dlaaIntermediateRTV->Release();
	if (dlaaIntermediateSRV)
		dlaaIntermediateSRV->Release();
	if (dlaaIntermediate)
		dlaaIntermediate->Release();
	if (dlaaOutputRTV)
		dlaaOutputRTV->Release();
	if (dlaaOutputSRV)
		dlaaOutputSRV->Release();
	if (dlaaOutput)
		dlaaOutput->Release();
	if (dlaa_pointSampler)
		dlaa_pointSampler->Release();

	// FSR cleanup
	if (fsr_vshader)
		fsr_vshader->Release();
	if (fsr_pshader)
		fsr_pshader->Release();
	if (cas_pshader)
		cas_pshader->Release();
	if (fsr_cbuffer)
		fsr_cbuffer->Release();
	if (alphaFix_pshader)
		alphaFix_pshader->Release();
	if (alphaFix_blendState)
		alphaFix_blendState->Release();

	// VRS cleanup: only the dxcomp compositor should call Shutdown (which calls Disable).
	// Non-dxcomp compositors must NOT call Disable() or it will turn off VRS mid-frame.
	if (iAmDxcomp) {
		if (s_vrsHookManager == &vrsManager) {
			DisarmSceneVRS();
			s_vrsHookManager = nullptr;
			s_vrsSceneTarget = nullptr;
		}
		if (s_densityMaskHookManager == &densityMaskManager) {
			DisarmSceneVRS();
			s_densityMaskHookManager = nullptr;
			s_vrsSceneTarget = nullptr;
		}
		vrsManager.Shutdown();
		densityMaskManager.Shutdown();
		s_sceneHookContext = nullptr;
		ResetVRSInputGeometry();
	}

#ifdef OC_HAS_FSR3
	// FSR3 cleanup: destroy upscaler when the dxcomp compositor dies (session restart).
	// The upscaler holds shared DX11↔DX12 textures tied to THIS device — they become
	// stale pointers after the device is released. Must be recreated with the new
	// session's device. Matches VRS cleanup pattern (dxcomp-only).
	if (iAmDxcomp && s_fsr3Upscaler) {
		OOVR_LOG("FSR3: Shutting down upscaler (dxcomp destroyed — VR session restart)");
		delete s_fsr3Upscaler;
		s_fsr3Upscaler = nullptr;
		s_fsr3FirstDispatch = true;
		s_fsr3ViewportW = 0;
		s_fsr3ViewportH = 0;
		s_hasPrevVP[0] = s_hasPrevVP[1] = false;
		s_cmvHasPrevCamZ = false;
	}
#endif
#ifdef OC_HAS_DLSS
	if (iAmDxcomp && s_dlssUpscaler) {
		OOVR_LOG("DLSS: Shutting down upscaler (dxcomp destroyed — VR session restart)");
		delete s_dlssUpscaler;
		s_dlssUpscaler = nullptr;
		s_fsr3FirstDispatch = true;
		s_fsr3ViewportW = 0;
		s_fsr3ViewportH = 0;
		s_hasPrevVP[0] = s_hasPrevVP[1] = false;
		s_cmvHasPrevCamZ = false;
	}
#endif

	// OCU ASW cleanup: compute shader + XR swapchains tied to this session
	if (iAmDxcomp && g_aswProvider) {
		OOVR_LOG("ASW: Shutting down (dxcomp destroyed — VR session restart)");
		delete g_aswProvider;
		g_aswProvider = nullptr;
	}
	if (iAmDxcomp && g_dapaProvider) {
		delete g_dapaProvider;
		g_dapaProvider = nullptr;
	}

	context->Release();
	device->Release();

	// [KB-DIAG] Check dxcomp health after device/context Release
	if (BaseCompositor::dxcomp && !iAmDxcomp) {
		ID3D11Device* postRelDev = BaseCompositor::dxcomp->GetDevice();
		OOVR_LOGF("[KB-DIAG] ~DX11Compositor post-Release: dxcomp->dev=0x%llX (was 0x%llX)",
		    (unsigned long long)(uintptr_t)postRelDev,
		    (unsigned long long)(uintptr_t)preDtorDev);
		if (postRelDev && reinterpret_cast<uintptr_t>(postRelDev) <= 0xFFFF) {
			OOVR_LOGF("[KB-DIAG] *** CORRUPTION in ~DX11Compositor *** dxcomp->dev=0x%llX AFTER device->Release()",
			    (unsigned long long)(uintptr_t)postRelDev);
		}
	}

	// Prevent dangling dxcomp after this compositor is destroyed
	if (iAmDxcomp)
		BaseCompositor::dxcomp = nullptr;
}

void DX11Compositor::CheckCreateSwapChain(const vr::Texture_t* texture, const vr::VRTextureBounds_t* bounds, bool cube)
{
	XrSwapchainCreateInfo& desc = createInfo;

	auto* src = (ID3D11Texture2D*)texture->handle;

	D3D11_TEXTURE2D_DESC srcDesc;
	src->GetDesc(&srcDesc);
#ifdef OC_HAS_FSR3
	OCBridgeResourceSnapshot localBridgeResources;
	const auto& bridgeResources =
	    ReuseOrAcquireBridgeResourceSnapshot(localBridgeResources,
	        Fsr3TemporalRequested() && !cube && !isOverlay);
	ScopedBridgeResourceSnapshot bridgeResourceScope(&bridgeResources);
	const bool bridgeResourcesReady = bridgeResources.Ready();
#endif

	if (bounds) {
		if (std::fabs(bounds->uMax - bounds->uMin) > 0.1)
			srcDesc.Width = uint32_t(float(srcDesc.Width) * std::fabs(bounds->uMax - bounds->uMin));
		if (std::fabs(bounds->vMax - bounds->vMin) > 0.1)
			srcDesc.Height = uint32_t(float(srcDesc.Height) * std::fabs(bounds->vMax - bounds->vMin));
	}

	if (cube) {
		// LibOVR can only use square cubemaps, while SteamVR can use any shape
		// Note we use CopySubresourceRegion later on, so this won't cause problems with that
		srcDesc.Height = srcDesc.Width = std::min(srcDesc.Height, srcDesc.Width);
	}

	// ── FSR: determine output dimensions (skip for overlay textures) ──
	bool fsrActive = fsrReady && Fsr3TemporalRequested() && !cube && !isOverlay;
#ifdef OC_HAS_FSR3
	// FSR 3 can handle stereo-combined textures (bounds present); FSR 1 cannot
	if (fsrActive && bounds) {
		fsrActive = s_fsr3Upscaler && s_fsr3Upscaler->IsReady()
		    && bridgeResourcesReady && bridgeResources.mvTexture
		    && oovr_global_configuration.MotionVectorsEnabled();
	}
#else
	if (bounds)
		fsrActive = false;
#endif
	// DLSS also needs swapchain inflation (same logic as FSR)
#ifdef OC_HAS_DLSS
	bool dlssNeedsInflation = !fsrActive && s_dlssUpscaler && s_dlssUpscaler->IsReady()
	    && oovr_global_configuration.DlssEnabled()
	    && !cube && !isOverlay;
#else
	bool dlssNeedsInflation = false;
#endif

	uint32_t outWidth = srcDesc.Width;
	uint32_t outHeight = srcDesc.Height;
	if (fsrActive || dlssNeedsInflation) {
		// FSR / DLSS: inflate swapchain to display resolution so the
		// upscaler has room to write the full-res output.
		float invScale = 1.0f / std::max(0.33f, Fsr3EffectiveRenderScale());
		outWidth = (uint32_t)(srcDesc.Width * invScale);
		outHeight = (uint32_t)(srcDesc.Height * invScale);
	}
	bool fsrConfigured = fsrActive || dlssNeedsInflation;

	// Check if existing chain is compatible (compare against OUTPUT dimensions)
	bool usable = false;
	if (chain != NULL) {
		if (fsrConfigured) {
			// FSR: chain was created at output size, input may differ from chain dims
			usable = (outWidth == createInfo.width && outHeight == createInfo.height
			    && srcDesc.Width == fsrInputWidth && srcDesc.Height == fsrInputHeight
			    && srcDesc.Format == createInfoFormat);
		} else {
			usable = CheckChainCompatible(srcDesc, texture->eColorSpace);
		}
	}

	if (!usable) {
		OOVR_LOG("Generating new swap chain");

		if (bounds)
			OOVR_LOGF("Bounds: uMin %f uMax %f vMin %f vMax %f", bounds->uMin, bounds->uMax, bounds->vMin, bounds->vMax);
		OOVR_LOGF("Texture desc format: %d", srcDesc.Format);
		OOVR_LOGF("Texture desc bind flags: %d", srcDesc.BindFlags);
		OOVR_LOGF("Texture desc MiscFlags: %d", srcDesc.MiscFlags);
		OOVR_LOGF("Texture desc Usage: %d", srcDesc.Usage);
		OOVR_LOGF("Texture desc width: %d", srcDesc.Width);
		OOVR_LOGF("Texture desc height: %d", srcDesc.Height);
		if (fsrActive || dlssNeedsInflation)
			OOVR_LOGF("%s output: %dx%d (scale %.2f%s)", dlssNeedsInflation ? "DLSS" : "FSR",
			    outWidth, outHeight, Fsr3EffectiveRenderScale(),
			    oovr_global_configuration.FsrNativeAA() ? ", native AA" : "");

		// Preserve Skyrim/ENB's shared immediate-context state.  Flushing orders
		// outstanding work before old OCU swapchain resources are retired without
		// blanking the application's companion-window pipeline.
		if (chain || !swapchain_rtvs.empty()) {
			context->Flush();
			OOVR_LOG("D3D11: retiring swapchain resources without clearing application context state");
		} else {
			OOVR_LOG("D3D11: first swapchain creation preserves the game's immediate-context state");
		}

#ifdef OC_HAS_FSR3
		// If FSR3 is active, drain its DX12 queue too — shared textures cross both APIs
		if (s_fsr3Upscaler && s_fsr3Upscaler->IsReady()) {
			ReleaseFsr3PostAASRVs();
			s_fsr3Upscaler->Shutdown();
			delete s_fsr3Upscaler;
			s_fsr3Upscaler = nullptr;
			s_fsr3FirstDispatch = true;
			s_fsr3ViewportW = 0;
			s_fsr3ViewportH = 0;
			s_hasPrevVP[0] = s_hasPrevVP[1] = false;
			s_cmvHasPrevCamZ = false;
		}
#endif
#ifdef OC_HAS_DLSS
		if (s_dlssUpscaler && s_dlssUpscaler->IsReady()) {
			delete s_dlssUpscaler;
			s_dlssUpscaler = nullptr;
			s_fsr3FirstDispatch = true;
			s_fsr3ViewportW = 0;
			s_fsr3ViewportH = 0;
			s_hasPrevVP[0] = s_hasPrevVP[1] = false;
			s_cmvHasPrevCamZ = false;
		}
#endif

		// First, delete the old chain if necessary
		if (chain) {
			OOVR_FAILED_XR_ABORT(xrDestroySwapchain(chain));
			chain = XR_NULL_HANDLE;
		}

		for (auto&& rtv : swapchain_rtvs)
			rtv->Release();

		swapchain_rtvs.clear();

		for (auto&& tex : resolvedMSAATextures)
			tex->Release();

		resolvedMSAATextures.clear();

		// Invalidate cached game texture SRV
		if (cachedSrcSRV) {
			cachedSrcSRV->Release();
			cachedSrcSRV = nullptr;
		}
		cachedSrcTex = nullptr;
		for (auto&& srv : resolvedMSAA_SRVs)
			if (srv)
				srv->Release();
		resolvedMSAA_SRVs.clear();

		// Figure out what format we need to use
		DxgiFormatInfo info = {};
		if (!GetFormatInfo(srcDesc.Format, info)) {
			OOVR_ABORTF("Unknown (by OC) DXGI texture format %d", srcDesc.Format);
		}
		bool useLinearFormat;
		switch (texture->eColorSpace) {
		case vr::ColorSpace_Gamma:
			useLinearFormat = false;
			break;
		case vr::ColorSpace_Linear:
			useLinearFormat = true;
			break;
		default:
			// As per the docs for the auto mode, at eight bits per channel or less it assumes gamma
			// (using such small channels for linear colour would result in significant banding)
			useLinearFormat = info.bpc > 8;
			break;
		}

		DXGI_FORMAT type = useLinearFormat ? info.linear : info.srgb;

		if (type == DXGI_FORMAT_UNKNOWN) {
			OOVR_ABORTF("Invalid DXGI target format found: useLinear=%d type=DXGI_FORMAT_UNKNOWN fmt=%d", useLinearFormat, srcDesc.Format);
		}

		// Set aside the old format for checking later
		createInfoFormat = srcDesc.Format;

		// Track FSR input dimensions for compatibility checks
		fsrInputWidth = srcDesc.Width;
		fsrInputHeight = srcDesc.Height;

		// Make eye render buffer (FSR: output at full resolution)
		desc = { XR_TYPE_SWAPCHAIN_CREATE_INFO };
		// TODO desc.Type = cube ? ovrTexture_Cube : ovrTexture_2D;
		desc.faceCount = cube ? 6 : 1;
		desc.width = outWidth;
		desc.height = outHeight;
		desc.format = type;
		desc.mipCount = srcDesc.MipLevels;
		desc.sampleCount = 1;
		desc.arraySize = 1;
		desc.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;

		XrResult result = xrCreateSwapchain(xr_session.get(), &desc, &chain);
		if (!XR_SUCCEEDED(result))
			OOVR_ABORTF("Cannot create DX texture swap chain: err %d", result);

		// Go through the images and retrieve them - this will be used later in Invoke, since OpenXR doesn't
		// have a convenient way to request one specific image.
		uint32_t imageCount;
		OOVR_FAILED_XR_ABORT(xrEnumerateSwapchainImages(chain, 0, &imageCount, nullptr));

		imagesHandles = std::vector<XrSwapchainImageD3D11KHR>(imageCount, { XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR });
		OOVR_FAILED_XR_ABORT(xrEnumerateSwapchainImages(chain,
		    imagesHandles.size(), &imageCount, (XrSwapchainImageBaseHeader*)imagesHandles.data()));

		OOVR_FALSE_ABORT(imageCount == imagesHandles.size());

		swapchain_rtvs.resize(imageCount, nullptr);

		for (uint32_t i = 0; i < imageCount; i++) {
			swapchain_rtvs[i] = d3d_make_rtv(device, (XrBaseInStructure&)imagesHandles[i], type);
		}

		if (srcDesc.SampleDesc.Count > 1) {
			OOVR_LOGF("Creating resolver textures for MSAA source with sample count x%d", srcDesc.SampleDesc.Count);
			D3D11_TEXTURE2D_DESC resDesc = srcDesc;
			resDesc.SampleDesc.Count = 1;

			resolvedMSAATextures.resize(imageCount, nullptr);

			resolvedMSAA_SRVs.resize(imageCount, nullptr);
			for (uint32_t i = 0; i < imageCount; i++) {
				device->CreateTexture2D(&resDesc, nullptr, &resolvedMSAATextures[i]);
				device->CreateShaderResourceView(resolvedMSAATextures[i], nullptr, &resolvedMSAA_SRVs[i]);
			}
		}

		// ── DLAA / CAS staging textures (output resolution, skip for overlays) ──
		// dlaaOutput is used as staging for both DLAA and CAS post-passes
		// (both need to copy swapchain content before reading+writing it).
		bool needStagingTextures = !isOverlay &&
		    (dlaaReady || oovr_global_configuration.CasEnabled()
		        || oovr_global_configuration.BlueSkyDefenderEnabled());
		if (needStagingTextures) {
			// Release old textures
			if (dlaaIntermediateRTV) {
				dlaaIntermediateRTV->Release();
				dlaaIntermediateRTV = nullptr;
			}
			if (dlaaIntermediateSRV) {
				dlaaIntermediateSRV->Release();
				dlaaIntermediateSRV = nullptr;
			}
			if (dlaaIntermediate) {
				dlaaIntermediate->Release();
				dlaaIntermediate = nullptr;
			}
			if (dlaaOutputRTV) {
				dlaaOutputRTV->Release();
				dlaaOutputRTV = nullptr;
			}
			if (dlaaOutputSRV) {
				dlaaOutputSRV->Release();
				dlaaOutputSRV = nullptr;
			}
			if (dlaaOutput) {
				dlaaOutput->Release();
				dlaaOutput = nullptr;
			}

			// DLAA operates at the output resolution (display-res when upscaler active,
			// render-res when no upscaler). This ensures DLAA can process FSR3/DLSS output.
			uint32_t dw = outWidth;
			uint32_t dh = outHeight;

			// Intermediate: RGBA8 (RGB = pre-filtered color, A = edge luminance)
			D3D11_TEXTURE2D_DESC diDesc = {};
			diDesc.Width = dw;
			diDesc.Height = dh;
			diDesc.MipLevels = 1;
			diDesc.ArraySize = 1;
			diDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			diDesc.SampleDesc.Count = 1;
			diDesc.Usage = D3D11_USAGE_DEFAULT;
			diDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS;

			// Output/staging: match swapchain's actual texture format (may be TYPELESS).
			// Used as staging for CAS and DLAA post-passes.
			D3D11_TEXTURE2D_DESC doDesc = diDesc;
			{
				D3D11_TEXTURE2D_DESC swapDesc;
				imagesHandles[0].texture->GetDesc(&swapDesc);
				doDesc.Format = swapDesc.Format;
			}

			HRESULT hr1 = device->CreateTexture2D(&diDesc, nullptr, &dlaaIntermediate);
			HRESULT hr2 = device->CreateTexture2D(&doDesc, nullptr, &dlaaOutput);
			if (SUCCEEDED(hr1) && SUCCEEDED(hr2)) {
				device->CreateShaderResourceView(dlaaIntermediate, nullptr, &dlaaIntermediateSRV);
				// dlaaOutput may be TYPELESS (matching swapchain) — need explicit SRGB for views
				// so hardware correctly decodes gamma (swapchain content is SRGB-encoded).
				D3D11_SHADER_RESOURCE_VIEW_DESC outSrvDesc = {};
				outSrvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
				outSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				outSrvDesc.Texture2D.MipLevels = 1;
				device->CreateShaderResourceView(dlaaOutput, &outSrvDesc, &dlaaOutputSRV);
				D3D11_RENDER_TARGET_VIEW_DESC rtvDesc = {};
				rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
				rtvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				device->CreateRenderTargetView(dlaaIntermediate, &rtvDesc, &dlaaIntermediateRTV);
				rtvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				device->CreateRenderTargetView(dlaaOutput, &rtvDesc, &dlaaOutputRTV);
				dlaaWidth = dw;
				dlaaHeight = dh;
				OOVR_LOGF("DLAA textures created: %dx%d", dw, dh);
			} else {
				OOVR_LOG("DLAA texture creation failed — disabling DLAA");
				dlaaReady = false;
			}
		}

		// TODO do we need to release the images at some point, or does the swapchain do that for us?
	}
}

// VRS + FSR radius matching: these statics are set by the outer Invoke (with eye param)
// and read by the inner Invoke (FSR code) to pass per-eye projection centers to shaders.
static float s_vrsOpticalX[2] = { 0.5f, 0.5f };
static float s_vrsOpticalY[2] = { 0.5f, 0.5f };
static float s_vrsProjX[2] = { 0.5f, 0.5f };
static float s_vrsProjY[2] = { 0.5f, 0.5f };
static float s_vrsTanL[2] = {};
static float s_vrsTanR[2] = {};
static float s_vrsTanU[2] = {};
static float s_vrsTanD[2] = {};
static ocu_vrs_gaze::Center s_vrsSmoothedGaze[2];
static bool s_vrsHasSmoothedGaze = false;
static std::int64_t s_vrsLastGazeQpc = 0;
static int s_vrsRenderWidth[2] = {};
static int s_vrsRenderHeight[2] = {};
static Microsoft::WRL::ComPtr<ID3D11Texture2D> s_vrsRenderTexture[2];
static VRSManager::EyeRegion s_vrsEyeRegion[2];
static std::uint8_t s_vrsGeometryMask = 0;
static bool s_vrsInitialFrameDone = false;
static std::uint32_t s_vrsGazeDiagnosticCounter = 0;
static int s_currentEyeIdx = 0;

static void ResetVRSInputGeometry()
{
	s_vrsRenderTexture[0].Reset();
	s_vrsRenderTexture[1].Reset();
	s_vrsGeometryMask = 0;
}

static bool OCUMenusUseTemporalUpscaling()
{
	// AFW and native foveated DLSS already own their per-eye UI boundary.
	// Never let two draw interceptors suppress or composite the same menu.
	if (oovr_global_configuration.AFWEnabled() || NativePeripheralTemporalRequested()) return false;
	return Fsr3TemporalRequested() ||
	    (oovr_global_configuration.DlssEnabled() &&
	     (oovr_global_configuration.FsrRenderScale() < .99f || oovr_global_configuration.DlssPreset() == 4));
}

static ocu_menu::CanSeparateFn s_canSeparateMenu = nullptr;
static bool s_menuSeparationBlockedThisFrame = true;

static bool CaptureSeparatedMenuDraw(ID3D11DeviceContext* ctx, void (*draw)(void*), void* token)
{
	// A physical menu may open after frame admission. Flush already captured
	// pixels before allowing its native draw; do not resume capture mid-frame.
	if (s_menuSeparationBlockedThisFrame || !s_canSeparateMenu || !s_canSeparateMenu()) {
		s_menuSeparationBlockedThisFrame = true;
		s_menuLayerRenderer.BeforeClear(ctx, nullptr);
		return false;
	}
	if (!OCBridge_CachedFoveationMenuPaused() && !s_menuLayerRenderer.HasLayer()) return false;
	const bool captured = s_menuLayerRenderer.Capture(ctx, draw, token);
	if (captured) {
		s_menuLayerFrameActive.store(true, std::memory_order_release);
		static bool reported = false;
		if (!reported) {
			reported = true;
			OOVR_LOG("Menu separation v1: first projected/HUD menu draw captured for post-upscale composition");
		}
	}
	return captured;
}

static void PreserveSeparatedMenuCopy(ID3D11DeviceContext* ctx, ID3D11Resource* dst, ID3D11Resource* src, bool whole)
{
	s_menuLayerRenderer.BeforeCopy(ctx, dst, src, whole);
}

static void PreserveSeparatedMenuResource(ID3D11DeviceContext* ctx, ID3D11Resource* resource)
{
	s_menuLayerRenderer.BeforeClear(ctx, resource);
}

static void BeginSeparatedMenuFrame(ID3D11Device* device, ID3D11DeviceContext* context, bool menuOpen,
    const std::vector<ID3D11RenderTargetView*>& outputs)
{
	RDMRenderScope::SetDrawInterceptor(nullptr, nullptr);
	const auto previousStats = s_menuLayerRenderer.Stats();
	if (oovr_global_configuration.DebugLogging() && previousStats.candidates) {
		static ULONGLONG lastReport = 0;
		const auto now = GetTickCount64();
		if (now - lastReport >= 5000) {
			lastReport = now;
			OOVR_LOGF("Menu separation: candidates=%u captured=%u restored=%u retained=%d lastRejection=%s",
			    previousStats.candidates, previousStats.captures, previousStats.restores,
			    s_menuLayerRenderer.HasLayer(), previousStats.lastRejection);
		}
	}
	auto module = menuOpen && OCUMenusUseTemporalUpscaling() ? GetModuleHandleW(L"OpenCompositeInput.dll") : nullptr;
	s_canSeparateMenu = module ? reinterpret_cast<ocu_menu::CanSeparateFn>(
		GetProcAddress(module, ocu_menu::CanSeparateExportName)) : nullptr;
	s_menuSeparationBlockedThisFrame = !s_canSeparateMenu || !s_canSeparateMenu();
	s_menuLayerRenderer.ResetFrame(!menuOpen || s_menuSeparationBlockedThisFrame);
	s_menuLayerFrameActive.store(false, std::memory_order_release);
	// An incompatible target ends this popup's separation, not future menus.
	if (!menuOpen) s_menuLayerPresentationFailed = false;
	s_menuAdmittedTexture.Reset();
	++s_menuFrameId;
	const unsigned pair = s_menuSubmittedMask;
	s_menuSubmittedMask = 0;
	auto left = std::move(s_menuSubmitted[0]);
	auto right = std::move(s_menuSubmitted[1]);
	s_menuSubmitted[0] = {}; s_menuSubmitted[1] = {};
	if (!menuOpen || s_menuSeparationBlockedThisFrame || !OCUMenusUseTemporalUpscaling() || s_menuLayerPresentationFailed) return;
	// Main/loading and physical world-space menu geometry keep the native path.
	if (!s_pBridge || s_pBridge->isMainMenu || s_pBridge->isLoadingScreen) return;
	if (pair != 3 || !left.texture || left.texture != right.texture ||
	    left.desc.SampleDesc.Count != 1 || left.desc.ArraySize != 1 ||
	    left.desc.Width % 2 || left.desc.Width != right.desc.Width || left.desc.Height != right.desc.Height ||
	    left.region.left != 0 || left.region.right != left.desc.Width / 2 ||
	    right.region.left != left.desc.Width / 2 || right.region.right != left.desc.Width ||
	    left.region.top != 0 || right.region.top != 0 ||
	    left.region.bottom != left.desc.Height || right.region.bottom != left.desc.Height ||
	    !left.outputWidth || !left.outputHeight || left.outputWidth != right.outputWidth ||
	    left.outputHeight != right.outputHeight) return;
	auto acquire = module ? reinterpret_cast<ocu_menu::AcquireFn>(GetProcAddress(module, ocu_menu::AcquireExportName)) : nullptr;
	if (!acquire) return;
	ocu_menu::Targets targets;
	if (!acquire(&targets)) return;
	bool prepared = targets.context == context && !outputs.empty() && s_menuLayerRenderer.Initialize(device, context) &&
	    s_menuLayerRenderer.BeginFrame(s_menuFrameId, left.desc.Width, left.desc.Height,
	        left.outputWidth * 2, left.outputHeight, targets);
	D3D11_VIEWPORT outputViewport{0, 0, float(left.outputWidth), float(left.outputHeight), 0, 1};
	if (prepared) for (auto* output : outputs)
		prepared = s_menuLayerRenderer.CanComposite(context, output, outputViewport) && prepared;
	for (auto* source : targets.sources) if (source) source->Release();
	for (auto* destination : targets.destinations) if (destination) destination->Release();
	if (targets.context) targets.context->Release();
	if (!prepared || !RDMRenderScope::SetDrawInterceptor(context, CaptureSeparatedMenuDraw,
	        PreserveSeparatedMenuCopy, PreserveSeparatedMenuResource)) {
		s_menuLayerRenderer.ResetFrame();
	} else {
		s_menuAdmittedTexture = left.texture;
		s_menuRenderWidth = left.desc.Width; s_menuRenderHeight = left.desc.Height;
	}
}

void DX11Compositor::BeginVRSGameFrame()
{
	rdmDiagnosticSchedule.BeginFrame();
	// Reuse the existing menu/bridge lookup before expiring coverage: this call
	// can establish the first bridge connection during this very frame boundary.
	const bool menuOpen = OCBridge_MenuState() == 1;
	// WaitGetPoses begins every real frame, including native/backoff/menu frames
	// that never enter DAPA's cache path. Expire the producer mask here so its
	// first owned draw clears old pixels, and a frame with no owned draws cannot
	// reuse old coverage. A conflicting producer/reader invalidates only this
	// real frame's mask; the next boundary retries without waiting.
	DapaMaskBridge::BeginFrame(s_pBridge.Get());
	// Publish a fresh disabled frame before any early return. Effect consumers
	// use the same gaze policy without depending on a GPU backend or upscaler.
	ocu_effect_foveation::BeginFrame();
	// Only the two submissions since the previous frame boundary may form a pair.
	const auto submittedEyeMask = s_vrsGeometryMask;
	s_vrsGeometryMask = 0;
	s_vrsSceneBindings = 0;
	s_vrsProtectedBindings = s_vrsUnclassifiedBindings = s_vrsCoarseBindings = 0;
	s_vrsTerrainDepthBindings = 0;
	s_sceneHookContext = context;
	// Always expire previous-frame reconstruction, even when gaze disappears,
	// menus open, geometry is unavailable, or the selected backend changes.
	DisarmSceneVRS();
	densityMaskManager.EndFrame();
	BeginSeparatedMenuFrame(device, context, menuOpen, swapchain_rtvs);
	s_menuJitterPaused = menuOpen && !oovr_global_configuration.AFWEnabled();
#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
	if (s_menuJitterPaused) {
		// Start the menu frame without world-camera jitter. Resetting temporal
		// history at Submit alone cannot undo jitter in a captured UI projection.
		g_fsr3JitterEnabled = false;
		g_fsr3JitterX = g_fsr3JitterY = 0;
		s_fsr3RenderJitterX = s_fsr3RenderJitterY = 0;
		s_temporalJitterSubmittedEyeMask = 0;
	}
#endif
	if (!oovr_global_configuration.VrsAnyEnabled() || menuOpen) {
		DisarmSceneVRS();
		s_vrsSceneTarget = nullptr;
		vrsManager.Disable();
		s_vrsPatternReady = false;
		s_vrsHasSmoothedGaze = false;
		return;
	}

	const bool hasStereoGeometry = submittedEyeMask == 0x3 &&
	    s_vrsRenderTexture[0] != nullptr &&
	    s_vrsRenderTexture[0].Get() == s_vrsRenderTexture[1].Get() &&
	    s_vrsRenderWidth[0] == s_vrsRenderWidth[1] &&
	    s_vrsRenderHeight[0] == s_vrsRenderHeight[1] &&
	    s_vrsRenderWidth[0] > 0 && s_vrsRenderHeight[0] > 0;
	// Eye output layout is independent of gaze availability. Fixed foveation
	// and gaze-loss fallback must also reach the validated scene-depth path
	// when an upscaler submits a separate texture for each eye.
	const bool hasSubmittedEyeGeometry =
	    submittedEyeMask == 0x3 && s_vrsRenderTexture[0] && s_vrsRenderTexture[1] &&
	    s_vrsRenderWidth[0] > 0 && s_vrsRenderHeight[0] > 0 &&
	    s_vrsRenderWidth[1] > 0 && s_vrsRenderHeight[1] > 0;
	static int lastGeometryStatus = -1;
	auto reportGeometry = [&](int status, const char* description) {
		if (lastGeometryStatus == status) return;
		lastGeometryStatus = status;
		OOVR_LOGF("Foveation geometry v3: %s; submittedMask=0x%X left=%dx%d right=%dx%d",
		    description, unsigned(submittedEyeMask), s_vrsRenderWidth[0], s_vrsRenderHeight[0],
		    s_vrsRenderWidth[1], s_vrsRenderHeight[1]);
	};
	if (!hasSubmittedEyeGeometry) {
		DisarmSceneVRS();
		vrsManager.Disable();
		s_vrsPatternReady = false;
		s_vrsHasSmoothedGaze = false;
		reportGeometry(0, "waiting for both submitted eyes; scene foveation withheld");
		return;
	}

	bool gazeUsed = false;
	XrTime effectGazeSampleTime = 0;
	float nextCenterX[2] = { s_vrsOpticalX[0], s_vrsOpticalX[1] };
	float nextCenterY[2] = { s_vrsOpticalY[0], s_vrsOpticalY[1] };
	if (oovr_global_configuration.VrsEyeTracked()) {
		if (BaseInput* input = GetUnsafeBaseInput()) {
			XrVector3f gazeDirection{};
			XrPosef eyeViewPoses[2] = {
				{ { 0, 0, 0, 1 }, { 0, 0, 0 } },
				{ { 0, 0, 0, 1 }, { 0, 0, 0 } }
			};
			XrTime gazeSampleTime = 0;
			if (input->SampleEyeGazeDirection(xr_gbl->nextPredictedFrameTime,
			        gazeDirection, eyeViewPoses, gazeSampleTime)) {
				ocu_vrs_gaze::Center target[2];
				ocu_vrs_gaze::Direction eyeLocal[2];
				gazeUsed = ocu_vrs_gaze::ProjectViewSpace(
				               gazeDirection.x, gazeDirection.y, gazeDirection.z,
				               eyeViewPoses[0].orientation.x, eyeViewPoses[0].orientation.y,
				               eyeViewPoses[0].orientation.z, eyeViewPoses[0].orientation.w,
				               s_vrsTanL[0], s_vrsTanR[0], s_vrsTanU[0], s_vrsTanD[0],
				               target[0], &eyeLocal[0]) &&
				    ocu_vrs_gaze::ProjectViewSpace(
				        gazeDirection.x, gazeDirection.y, gazeDirection.z,
				        eyeViewPoses[1].orientation.x, eyeViewPoses[1].orientation.y,
				        eyeViewPoses[1].orientation.z, eyeViewPoses[1].orientation.w,
				        s_vrsTanL[1], s_vrsTanR[1], s_vrsTanU[1], s_vrsTanD[1],
				        target[1], &eyeLocal[1]);
				if (gazeUsed) {
					effectGazeSampleTime = gazeSampleTime;
					const auto now = ocu_effect_foveation::ClockTicks();
					LARGE_INTEGER frequency{};
					QueryPerformanceFrequency(&frequency);
					const float dt = frequency.QuadPart > 0 && now > s_vrsLastGazeQpc ?
					    static_cast<float>(double(now - s_vrsLastGazeQpc) / double(frequency.QuadPart)) : 0.0f;
					s_vrsLastGazeQpc = now;
					for (int gazeEye = 0; gazeEye < 2; ++gazeEye) {
						s_vrsSmoothedGaze[gazeEye] = ocu_vrs_gaze::Smooth(
						    s_vrsSmoothedGaze[gazeEye], target[gazeEye], dt, s_vrsHasSmoothedGaze);
						nextCenterX[gazeEye] = s_vrsSmoothedGaze[gazeEye].x;
						nextCenterY[gazeEye] = s_vrsSmoothedGaze[gazeEye].y;
					}
					s_vrsHasSmoothedGaze = true;
					if (oovr_debug_logging_enabled() &&
					    (s_vrsGazeDiagnosticCounter++ % 600u) == 0u) {
						OOVR_LOGF(
						    "VRS live gaze at pre-render boundary: eyeDirL=(%.3f,%.3f,%.3f), eyeDirR=(%.3f,%.3f,%.3f), leftUV=(%.3f,%.3f), rightUV=(%.3f,%.3f), sampleTime=%s",
						    eyeLocal[0].x, eyeLocal[0].y, eyeLocal[0].z,
						    eyeLocal[1].x, eyeLocal[1].y, eyeLocal[1].z,
						    nextCenterX[0], nextCenterY[0], nextCenterX[1], nextCenterY[1],
						    gazeSampleTime == 0 ? "unavailable" : "runtime-provided");
					}
				}
			}
		}
	}

	const auto vrsMode = ocu_vrs_gaze::SelectMode(
	    oovr_global_configuration.VrsEyeTracked(),
	    oovr_global_configuration.VrsFixedEnabled(), gazeUsed, false);
	if (vrsMode != ocu_vrs_gaze::Mode::EyeTracked)
		s_vrsHasSmoothedGaze = false;

	const auto profileRadii = oovr_global_configuration.FoveationRadii(
	    vrsMode == ocu_vrs_gaze::Mode::EyeTracked);
	const bool customEyeRates = vrsMode == ocu_vrs_gaze::Mode::EyeTracked &&
	    oovr_global_configuration.VrsEyeCustomRates();
	const auto profileRates = oovr_global_configuration.FoveationRates(
	    vrsMode == ocu_vrs_gaze::Mode::EyeTracked);
	static int s_lastVrsMode = -1;
	const int modeValue = static_cast<int>(vrsMode);
	if (modeValue != s_lastVrsMode) {
		const char* modeName = vrsMode == ocu_vrs_gaze::Mode::EyeTracked ? "eye-tracked" :
		    (vrsMode == ocu_vrs_gaze::Mode::Fixed ? "fixed-center (explicit)" :
		                                              "off (gaze unavailable; Fixed disabled)");
		OOVR_LOGF("Foveation mode: %s; profile inner=%.2f mid=%.2f", modeName,
		    profileRadii.inner, profileRadii.mid);
		if (vrsMode == ocu_vrs_gaze::Mode::EyeTracked)
			OOVR_LOGF("Eye-tracked rates (effective): %s/%s/%s; compatibility cap=%s",
			    ocu_foveation::RateName(profileRates.inner), ocu_foveation::RateName(profileRates.mid),
			    ocu_foveation::RateName(profileRates.outer),
			    oovr_global_configuration.VrsEyeCompatibilityMode() ? "on" : "off");
		s_lastVrsMode = modeValue;
	}

	if (vrsMode == ocu_vrs_gaze::Mode::Off) {
		DisarmSceneVRS();
		vrsManager.Disable();
		s_vrsPatternReady = false;
		return;
	}

	std::string shapeBackend = oovr_global_configuration.FoveatedBackend();
	std::transform(shapeBackend.begin(), shapeBackend.end(), shapeBackend.begin(),
	    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	const float horizontalScale = vrsMode == ocu_vrs_gaze::Mode::EyeTracked && shapeBackend != "effects" ?
	    oovr_global_configuration.VrsEyeHorizontalScale() : 1.f;
	for (int eye = 0; eye < 2; ++eye) {
		if (vrsMode == ocu_vrs_gaze::Mode::EyeTracked)
			ocu_foveation::OffsetCenter(nextCenterX[eye], nextCenterY[eye], eye,
			    oovr_global_configuration.VrsEyeHorizontalOffset(), oovr_global_configuration.VrsEyeVerticalOffset());
		s_vrsProjX[eye] = nextCenterX[eye];
		s_vrsProjY[eye] = nextCenterY[eye];
	}

	ocu_effect_foveation::Snapshot effectProfile{};
	effectProfile.mode = vrsMode == ocu_vrs_gaze::Mode::EyeTracked ?
	    ocu_effect_foveation::Mode::EyeTracked : ocu_effect_foveation::Mode::Fixed;
	effectProfile.shape = ocu_effect_foveation::Shape::UVRadialHalfExtent;
	effectProfile.publicationQpc = ocu_effect_foveation::ClockTicks();
	effectProfile.predictedDisplayTime = xr_gbl->nextPredictedFrameTime;
	effectProfile.gazeSampleTime = effectGazeSampleTime;
	effectProfile.innerRadius = profileRadii.inner;
	effectProfile.midRadius = profileRadii.mid;
	for (int eye = 0; eye < 2; ++eye) {
		effectProfile.centerUV[eye][0] = nextCenterX[eye];
		effectProfile.centerUV[eye][1] = nextCenterY[eye];
		effectProfile.fovTangents[eye][0] = s_vrsTanL[eye];
		effectProfile.fovTangents[eye][1] = s_vrsTanR[eye];
		effectProfile.fovTangents[eye][2] = s_vrsTanU[eye];
		effectProfile.fovTangents[eye][3] = s_vrsTanD[eye];
	}
	ocu_effect_foveation::GetState().Publish(effectProfile, horizontalScale);

	std::string requestedBackend = oovr_global_configuration.FoveatedBackend();
	std::transform(requestedBackend.begin(), requestedBackend.end(), requestedBackend.begin(),
	    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	if (requestedBackend != "auto" && requestedBackend != "vrs" && requestedBackend != "rdm" && requestedBackend != "effects") {
		static bool loggedBadBackend = false;
		if (!loggedBadBackend) {
			loggedBadBackend = true;
			OOVR_LOGF("Foveation: unknown backend '%s'; using Auto", requestedBackend.c_str());
		}
		requestedBackend = "auto";
	}

	if (requestedBackend == "effects") {
		DisarmSceneVRS();
		vrsManager.Disable();
		s_vrsPatternReady = false;
		static bool loggedEffectOnly = false;
		if (!loggedEffectOnly) {
			loggedEffectOnly = true;
			OOVR_LOG("Foveation: effects-only profile published; scene remains full rate. Requires an enabled compatible renderer effect consumer");
		}
		return;
	}

	// Separate upscaled eye outputs do not describe Skyrim's render atlas.
	// The bridge identifies the original stereo depth allocation; live viewports
	// supply its active render extent when a temporal upscaler changes scale.
	Microsoft::WRL::ComPtr<ID3D11Texture2D> separateEyeSceneDepth;
	D3D11_TEXTURE2D_DESC separateEyeSceneDesc{};
	if (!hasStereoGeometry) {
		OCBridgeResourceSnapshot geometryResources;
		if (AcquireBridgeResourceSnapshot(geometryResources) && geometryResources.Ready() &&
		    geometryResources.d3dDevice == device && geometryResources.d3dContext == context &&
		    geometryResources.depthTexture) {
			geometryResources.depthTexture->GetDesc(&separateEyeSceneDesc);
			if (separateEyeSceneDesc.ArraySize == 1 && separateEyeSceneDesc.SampleDesc.Count == 1 &&
			    separateEyeSceneDesc.Width >= 2 && (separateEyeSceneDesc.Width % 2) == 0 &&
			    separateEyeSceneDesc.Height > 0 && (separateEyeSceneDesc.BindFlags & D3D11_BIND_DEPTH_STENCIL))
				separateEyeSceneDepth = geometryResources.depthTexture;
		}
		if (!separateEyeSceneDepth) {
			reportGeometry(2, "separate eye outputs without valid scene depth; scene foveation withheld, profile available to shader effects");
			return;
		}
		reportGeometry(3, "separate eye outputs using validated stereo scene depth");
	} else {
		reportGeometry(1, "shared stereo eye output");
	}

	const bool mayUseVrs = requestedBackend != "rdm";
	if (mayUseVrs && !vrsManager.IsAvailable() && !vrsManager.WasInitializationAttempted()) {
		if (vrsManager.Initialize(device))
			OOVR_LOG("Foveation: NVIDIA hardware VRS backend initialized");
		else
			OOVR_LOG("Foveation: NVIDIA hardware VRS unavailable for this device session");
	}
	const bool useHardwareVrs = mayUseVrs && vrsManager.IsAvailable();
	const bool useDensityMask = requestedBackend == "rdm" ||
	    (requestedBackend == "auto" && !useHardwareVrs);
	if (requestedBackend == "vrs" && !useHardwareVrs) {
		DisarmSceneVRS();
		s_vrsPatternReady = false;
		return;
	}

	if (!InstallSceneTargetHooks(device)) {
		DisarmSceneVRS();
		vrsManager.Disable();
		s_vrsPatternReady = false;
		OOVR_LOG("Foveation: render-target scoping hooks unavailable; backend withheld to protect non-scene passes");
		return;
	}

	s_vrsSceneTarget = hasStereoGeometry ? s_vrsRenderTexture[0].Get() : nullptr;
	s_vrsFrameArmed = true;
	s_vrsHookApplied = false;

	static int s_lastBackend = -1;
	ocu_foveation::BlackoutFrame blackout;
	const auto prepareBlackout = [&](int leftWidth, int leftHeight, int rightWidth, int rightHeight) {
		if (!oovr_global_configuration.VrsEyeBlackoutCull() ||
		    !oovr_global_configuration.VrsEyeAnyBlackout() ||
		    vrsMode != ocu_vrs_gaze::Mode::EyeTracked || s_blackoutPresentationFailed ||
		    !s_blackoutRenderer.Initialize(device)) return;
		blackout.mask.middle = oovr_global_configuration.VrsEyeMiddleBlackout();
		blackout.mask.outer = oovr_global_configuration.VrsEyeOuterBlackout();
		blackout.mask.cutoff = oovr_global_configuration.VrsEyePeripheralMask();
		blackout.mask.cutoffRadius = oovr_global_configuration.VrsEyePeripheralMaskRadius(profileRadii.mid);
		blackout.inner = profileRadii.inner;
		blackout.middle = profileRadii.mid;
		blackout.horizontalScale = horizontalScale;
		blackout.frameId = ocu_effect_foveation::GetState().ReadForPresentation(
		    ocu_effect_foveation::ClockTicks()).frameId;
		const int sizes[2][2] = {{leftWidth, leftHeight}, {rightWidth, rightHeight}};
		for (int eye = 0; eye < 2; ++eye) {
			blackout.centers[eye][0] = s_vrsProjX[eye];
			blackout.centers[eye][1] = s_vrsProjY[eye];
			for (int axis = 0; axis < 2; ++axis) {
				blackout.sceneEyeSize[eye][axis] = float(sizes[eye][axis]);
				if (oovr_global_configuration.ASWEnabled()) {
					// Render a border covering DAPA's bounded source search. CacheFrame
					// independently checks this against the actual source dimensions.
					const int submitted = axis == 0 ? s_vrsEyeRegion[eye].width : s_vrsEyeRegion[eye].height;
					const float guard = (std::max)(.125f * sizes[eye][axis],
					    65.f * sizes[eye][axis] / (std::max)(1, submitted)) + 2.f;
					blackout.mask.guardPixels = (std::max)(blackout.mask.guardPixels, guard);
				}
			}
		}
	};
	if (useHardwareVrs) {
		if (!ocu_vrs_guard::WatchContext(context, &VRSShaderStateChanged)) {
			DisarmSceneVRS();
			s_vrsPatternReady = false;
			OOVR_LOG_LIMITEDF(5000, "VRS coverage guard v1: context hooks unavailable; hardware VRS not armed");
			return;
		}
		s_densityMaskHookManager = nullptr;
		densityMaskManager.EndFrame();
		int renderWidth = s_vrsRenderWidth[0];
		int renderHeight = s_vrsRenderHeight[0];
		VRSManager::EyeRegion eyeRegions[2] = { s_vrsEyeRegion[0], s_vrsEyeRegion[1] };
		ID3D11Texture2D* sceneDepth = nullptr;
		if (separateEyeSceneDepth) {
			sceneDepth = separateEyeSceneDepth.Get();
			renderWidth = static_cast<int>(separateEyeSceneDesc.Width);
			renderHeight = static_cast<int>(separateEyeSceneDesc.Height);
			eyeRegions[0] = {0, 0, renderWidth / 2, renderHeight};
			eyeRegions[1] = {renderWidth / 2, 0, renderWidth / 2, renderHeight};
		}
		OCBridgeResourceSnapshot sceneResources;
		if (!separateEyeSceneDepth && AcquireBridgeResourceSnapshot(sceneResources) && sceneResources.Ready() &&
		    sceneResources.d3dDevice == device && sceneResources.d3dContext == context &&
		    sceneResources.depthTexture) {
			D3D11_TEXTURE2D_DESC depthDesc{};
			sceneResources.depthTexture->GetDesc(&depthDesc);
			if (depthDesc.ArraySize == 1 && depthDesc.SampleDesc.Count == 1 &&
			    depthDesc.Width && depthDesc.Height && (depthDesc.BindFlags & D3D11_BIND_DEPTH_STENCIL)) {
				sceneDepth = sceneResources.depthTexture;
				renderWidth = int(depthDesc.Width);
				renderHeight = int(depthDesc.Height);
				for (int e = 0; e < 2; ++e)
					eyeRegions[e] = ocu_vrs_scope::ScaleRegion(s_vrsEyeRegion[e],
					    s_vrsRenderWidth[0], s_vrsRenderHeight[0], renderWidth, renderHeight);
			}
		}
		s_vrsSceneScope.Arm(context, sceneDepth, s_vrsSceneTarget, renderWidth, renderHeight);
		if (sceneDepth && !s_vrsAlphaCoverageScope.Arm(context, sceneDepth, &SyncVRSForShaderState)) {
			DisarmSceneVRS();
			s_vrsPatternReady = false;
			OOVR_LOG_LIMITEDF(5000, "VRS cutout-material-guard-v1: draw observer unavailable; hardware VRS not armed");
			return;
		}
		static ID3D11Texture2D* lastLoggedDepth = nullptr;
		static int lastLoggedWidth = 0, lastLoggedHeight = 0;
		if (lastLoggedDepth != sceneDepth || lastLoggedWidth != renderWidth || lastLoggedHeight != renderHeight) {
			OOVR_LOGF("Foveation scene scope v2: source=%s render=%dx%d submitted=%dx%d bridgeGeneration=%llu",
			    sceneDepth ? "main-depth" : "submitted-color fallback", renderWidth, renderHeight,
			    s_vrsRenderWidth[0], s_vrsRenderHeight[0], (unsigned long long)sceneResources.generation);
			lastLoggedDepth = sceneDepth;
			lastLoggedWidth = renderWidth;
			lastLoggedHeight = renderHeight;
		}
		vrsManager.SetProjectionCenters(s_vrsProjX[0], s_vrsProjY[0],
		    s_vrsProjX[1], s_vrsProjY[1]);
		vrsManager.SetHorizontalScale(horizontalScale);
		prepareBlackout(eyeRegions[0].width, eyeRegions[0].height,
		    eyeRegions[1].width, eyeRegions[1].height);
		vrsManager.SetBlackout(blackout.mask);
		if (!vrsManager.UpdateStereoPattern(renderWidth, renderHeight,
		        eyeRegions[0], eyeRegions[1], profileRadii.inner, profileRadii.mid, profileRates)) {
			DisarmSceneVRS();
			s_vrsPatternReady = false;
			return;
		}
		s_vrsHookManager = &vrsManager;
		ID3D11RenderTargetView* currentRTVs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
		Microsoft::WRL::ComPtr<ID3D11DepthStencilView> currentDepth;
		context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, currentRTVs, &currentDepth);
		SyncVRSForRenderTargets(context, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, currentRTVs, currentDepth.Get());
		for (auto* rtv : currentRTVs) {
			if (rtv)
				rtv->Release();
		}
		if (s_lastBackend != 0) {
			OOVR_LOG("Foveation backend: NVIDIA hardware VRS");
			s_lastBackend = 0;
		}
	} else if (useDensityMask) {
        s_vrsHookManager = nullptr;
        vrsManager.Disable();
        OCBridgeResourceSnapshot sceneResources;
        ID3D11Texture2D* sceneDepth = nullptr;
        int width = s_vrsRenderWidth[0], height = s_vrsRenderHeight[0];
        DensityMaskManager::EyeRegion regions[2] = {
            {s_vrsEyeRegion[0].left, s_vrsEyeRegion[0].top, s_vrsEyeRegion[0].width, s_vrsEyeRegion[0].height},
            {s_vrsEyeRegion[1].left, s_vrsEyeRegion[1].top, s_vrsEyeRegion[1].width, s_vrsEyeRegion[1].height}
        };
        if (separateEyeSceneDepth) {
            sceneDepth = separateEyeSceneDepth.Get();
            width = static_cast<int>(separateEyeSceneDesc.Width);
            height = static_cast<int>(separateEyeSceneDesc.Height);
            regions[0] = {0, 0, width / 2, height};
            regions[1] = {width / 2, 0, width / 2, height};
        }
        if (!separateEyeSceneDepth && AcquireBridgeResourceSnapshot(sceneResources) && sceneResources.Ready() &&
            sceneResources.d3dDevice == device && sceneResources.d3dContext == context && sceneResources.depthTexture) {
            D3D11_TEXTURE2D_DESC d{}; sceneResources.depthTexture->GetDesc(&d);
            if (d.ArraySize == 1 && d.SampleDesc.Count == 1 && d.Width && d.Height) {
                sceneDepth = sceneResources.depthTexture; width = int(d.Width); height = int(d.Height);
                for (auto& region : regions) region = ocu_vrs_scope::ScaleRegion(region,
                    s_vrsRenderWidth[0], s_vrsRenderHeight[0], width, height);
            }
        }
        const float centers[4] = {s_vrsProjX[0], s_vrsProjY[0], s_vrsProjX[1], s_vrsProjY[1]};
        prepareBlackout(regions[0].width, regions[0].height, regions[1].width, regions[1].height);
        const bool captureDiagnostics = rdmDiagnosticSchedule.Schedule(
            OcuLogging::NowMs(), oovr_global_configuration.DebugLogging());
        if (!densityMaskManager.Arm(context, sceneDepth, s_vrsSceneTarget, width, height, regions[0], regions[1],
                {profileRadii.inner, profileRadii.mid,
                    vrsMode == ocu_vrs_gaze::Mode::EyeTracked ? oovr_global_configuration.VrsEyeCompatibilityMode() : oovr_global_configuration.VrsCompatibilityMode(),
                    customEyeRates, profileRates, horizontalScale, blackout.mask}, centers, captureDiagnostics)) {
            DisarmSceneVRS(); s_vrsPatternReady = false;
            OOVR_LOG_LIMITEDF(5000, "RDM handoff v2: context/geometry/ownership guide unavailable for this frame");
            return;
        }
        s_densityMaskHookManager = &densityMaskManager;
		if (s_lastBackend != 1) {
			OOVR_LOG("Foveation backend: cross-vendor Radial Density Mask");
			s_lastBackend = 1;
		}
	}
	if (!RDMRenderScope::SetDrawBoundaryCallback(context, &CheckFoveationMenuBeforeDraw)) {
		DisarmSceneVRS();
		vrsManager.Disable();
		s_vrsPatternReady = false;
		OOVR_LOG_LIMITEDF(5000, "Foveation: menu draw guard unavailable; scene foveation withheld");
		return;
	}
	if (blackout.Active() && !ocu_effect_foveation::GetState().LatchBlackout(blackout)) {
		DisarmSceneVRS();
		densityMaskManager.EndFrame();
		vrsManager.Disable();
		s_vrsPatternReady = false;
		return;
	}
	s_vrsPatternReady = true;
	if (blackout.Active())
		OOVR_LOG_LIMITEDF(5000, "Foveation blackout culling armed: backend=%s guard=%.1fpx; final mask latched to rendered frame",
		    useHardwareVrs ? "VRS" : "RDM", blackout.mask.guardPixels);

	if (!s_vrsInitialFrameDone) {
		OOVR_LOG("Foveation menu-draw-guard-v1: popup/pause protection at frame admission and before scene draws");
		OOVR_LOGF("Foveation: first pre-render stereo atlas armed — target %dx%d, eye regions %dx%d + %dx%d",
		    s_vrsRenderWidth[0], s_vrsRenderHeight[0],
		    s_vrsEyeRegion[0].width, s_vrsEyeRegion[0].height,
		    s_vrsEyeRegion[1].width, s_vrsEyeRegion[1].height);
		s_vrsInitialFrameDone = true;
	}
}

void DX11Compositor::ReleaseFsr3PostAASRVs()
{
	for (int i = 0; i < 2; i++) {
		if (fsr3PostAASrcSRV[i]) {
			fsr3PostAASrcSRV[i]->Release();
			fsr3PostAASrcSRV[i] = nullptr;
		}
		fsr3PostAASrcTex[i] = nullptr;
	}
}

ID3D11ShaderResourceView* DX11Compositor::GetOrCreateFsr3PostAASRV(int eyeIdx, ID3D11Texture2D* src)
{
	if (eyeIdx < 0 || eyeIdx > 1 || !src)
		return nullptr;

	if (fsr3PostAASrcTex[eyeIdx] == src && fsr3PostAASrcSRV[eyeIdx])
		return fsr3PostAASrcSRV[eyeIdx];

	if (fsr3PostAASrcSRV[eyeIdx]) {
		fsr3PostAASrcSRV[eyeIdx]->Release();
		fsr3PostAASrcSRV[eyeIdx] = nullptr;
	}
	fsr3PostAASrcTex[eyeIdx] = src;

	D3D11_TEXTURE2D_DESC td = {};
	src->GetDesc(&td);

	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MipLevels = 1;
	srvDesc.Texture2D.MostDetailedMip = 0;

	// FSR3 is configured with NON_LINEAR_COLOR_SRGB and writes gamma-encoded
	// color into an UNORM texture. Sample as UNORM so this post-AA pass preserves
	// the existing brightness and does not introduce an sRGB decode/encode pair.
	switch (td.Format) {
	case DXGI_FORMAT_R8G8B8A8_TYPELESS:
	case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
		srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		break;
	case DXGI_FORMAT_B8G8R8A8_TYPELESS:
	case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
		srvDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		break;
	default:
		srvDesc.Format = td.Format;
		break;
	}

	HRESULT hr = device->CreateShaderResourceView(src, &srvDesc, &fsr3PostAASrcSRV[eyeIdx]);
	if (FAILED(hr)) {
		OOVR_LOGF("FSR3 PostAA: CreateSRV failed eye=%d texFmt=%u viewFmt=%u hr=0x%08X",
		    eyeIdx, td.Format, srvDesc.Format, hr);
		fsr3PostAASrcTex[eyeIdx] = nullptr;
		return nullptr;
	}

	return fsr3PostAASrcSRV[eyeIdx];
}

bool DX11Compositor::ApplyFsr3PostAA(ID3D11Texture2D* src, int eyeIdx, int currentIndex, uint32_t width, uint32_t height)
{
	if (!oovr_global_configuration.BlueSkyDefenderEnabled() || !dlaaReady
	    || !src || !dlaaIntermediate || !dlaaOutput
	    || !dlaaIntermediateSRV || !dlaaIntermediateRTV || !dlaaOutputRTV
	    || !dlaa_vshader || !dlaa_pre_pshader || !dlaa_main_pshader
	    || !dlaa_cbuffer || !dlaa_pointSampler)
		return false;

	ID3D11ShaderResourceView* srcSRV = GetOrCreateFsr3PostAASRV(eyeIdx, src);
	if (!srcSRV)
		return false;

	D3D11_MAPPED_SUBRESOURCE mapped = {};
	if (FAILED(context->Map(dlaa_cbuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		return false;

	uint32_t safeWidth = width ? width : 1;
	uint32_t safeHeight = height ? height : 1;
	float cbData[4] = {
		1.0f / safeWidth,
		1.0f / safeHeight,
		oovr_global_configuration.BlueSkyDefenderLambda(),
		oovr_global_configuration.BlueSkyDefenderEpsilon()
	};
	memcpy(mapped.pData, cbData, sizeof(cbData));
	context->Unmap(dlaa_cbuffer, 0);

	UINT numViewports = 0;
	context->RSGetViewports(&numViewports, nullptr);
	D3D11_VIEWPORT savedViewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
	if (numViewports)
		context->RSGetViewports(&numViewports, savedViewports);

	UINT numScissors = 0;
	context->RSGetScissorRects(&numScissors, nullptr);
	D3D11_RECT savedScissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
	if (numScissors)
		context->RSGetScissorRects(&numScissors, savedScissors);

	ID3D11RasterizerState* savedRS = nullptr;
	context->RSGetState(&savedRS);
	D3D11_PRIMITIVE_TOPOLOGY savedTopology;
	context->IAGetPrimitiveTopology(&savedTopology);

	context->RSSetState(nullptr);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
	context->OMSetBlendState(nullptr, nullptr, 0xffffffff);

	D3D11_VIEWPORT vp = {};
	vp.Width = (float)width;
	vp.Height = (float)height;
	vp.MaxDepth = 1.0f;
	context->RSSetViewports(1, &vp);
	D3D11_RECT scissor = { 0, 0, (LONG)width, (LONG)height };
	context->RSSetScissorRects(1, &scissor);

	context->VSSetShader(dlaa_vshader, nullptr, 0);
	context->PSSetSamplers(0, 1, &dlaa_pointSampler);
	context->PSSetConstantBuffers(0, 1, &dlaa_cbuffer);

	context->OMSetRenderTargets(1, &dlaaIntermediateRTV, nullptr);
	context->PSSetShaderResources(0, 1, &srcSRV);
	context->PSSetShader(dlaa_pre_pshader, nullptr, 0);
	context->Draw(4, 0);

	ID3D11RenderTargetView* nullRTV = nullptr;
	context->OMSetRenderTargets(1, &nullRTV, nullptr);

	context->OMSetRenderTargets(1, &dlaaOutputRTV, nullptr);
	ID3D11ShaderResourceView* srvs[2] = { srcSRV, dlaaIntermediateSRV };
	context->PSSetShaderResources(0, 2, srvs);
	context->PSSetShader(dlaa_main_pshader, nullptr, 0);
	context->Draw(4, 0);

	ID3D11ShaderResourceView* nullSRVs[2] = { nullptr, nullptr };
	context->PSSetShaderResources(0, 2, nullSRVs);
	context->OMSetRenderTargets(1, &nullRTV, nullptr);

	D3D11_BOX box = { 0, 0, 0, width, height, 1 };
	context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
	    0, 0, 0, dlaaOutput, 0, &box);

	context->IASetPrimitiveTopology(savedTopology);
	if (numViewports)
		context->RSSetViewports(numViewports, savedViewports);
	if (numScissors)
		context->RSSetScissorRects(numScissors, savedScissors);
	context->RSSetState(savedRS);
	if (savedRS)
		savedRS->Release();

	static bool s_logged = false;
	if (!s_logged) {
		s_logged = true;
		OOVR_LOGF("BlueSkyDefender PostAA: enabled at %ux%u lambda=%.2f epsilon=%.3f",
		    width, height,
		    oovr_global_configuration.BlueSkyDefenderLambda(),
		    oovr_global_configuration.BlueSkyDefenderEpsilon());
	}

	return true;
}

void DX11Compositor::Invoke(const vr::Texture_t* texture, const vr::VRTextureBounds_t* bounds)
{
	auto* src = (ID3D11Texture2D*)texture->handle;

	// OpenXR swap chain doesn't support weird formats like DXGI_FORMAT_BC1_TYPELESS
	D3D11_TEXTURE2D_DESC srcDesc;
	src->GetDesc(&srcDesc);
	if (srcDesc.Format == DXGI_FORMAT_BC1_TYPELESS) {
		if (chain) {
			OOVR_FAILED_XR_ABORT(xrDestroySwapchain(chain));
			chain = XR_NULL_HANDLE;
		}
		return;
	}

#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
	bool bridgeResourcesNeeded = false;
#ifdef OC_HAS_FSR3
	bridgeResourcesNeeded = bridgeResourcesNeeded ||
	    (!isOverlay && Fsr3TemporalRequested());
#endif
#ifdef OC_HAS_DLSS
	bridgeResourcesNeeded = bridgeResourcesNeeded ||
	    (!isOverlay && oovr_global_configuration.DlssEnabled());
#endif
	OCBridgeResourceSnapshot localBridgeResources;
	const auto& bridgeResources =
	    ReuseOrAcquireBridgeResourceSnapshot(localBridgeResources,
	        bridgeResourcesNeeded);
	ScopedBridgeResourceSnapshot bridgeResourceScope(&bridgeResources);
	const bool bridgeResourcesReady = bridgeResources.Ready();
#endif

	CheckCreateSwapChain(texture, bounds, false);

	// Cache a view of Skyrim's submitted texture only when a shader path will
	// actually sample it. This preserves the 3.1 optimization for inversion,
	// FSR, CAS, and DLAA without changing resource lifetime on the ordinary
	// CopySubresourceRegion path. The unconditional reference is the leading
	// suspect in the 4.x ENB/companion-window mirror regression and is not used
	// by the plain-copy path.
	const bool cachedSourceNeeded = !isOverlay &&
	    ((bounds && bounds->vMin > bounds->vMax &&
	         oovr_global_configuration.InvertUsingShaders()) ||
	        oovr_global_configuration.FsrEnabled() ||
	        oovr_global_configuration.CasEnabled() ||
	        oovr_global_configuration.DlaaEnabled());
	if (!cachedSourceNeeded) {
		if (cachedSrcSRV) {
			cachedSrcSRV->Release();
			cachedSrcSRV = nullptr;
		}
		cachedSrcTex = nullptr;
	} else if (src != cachedSrcTex) {
		if (cachedSrcSRV) {
			cachedSrcSRV->Release();
			cachedSrcSRV = nullptr;
		}
		const HRESULT hr = device->CreateShaderResourceView(src, nullptr, &cachedSrcSRV);
		cachedSrcTex = SUCCEEDED(hr) ? src : nullptr;
		if (FAILED(hr)) {
			OOVR_LOGF("D3D11: source SRV creation failed (hr=0x%08X)",
			    static_cast<unsigned>(hr));
		}
	}

	// First reserve an image from the swapchain
	XrSwapchainImageAcquireInfo acquireInfo{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
	uint32_t currentIndex = 0;
	OOVR_FAILED_XR_ABORT(xrAcquireSwapchainImage(chain, &acquireInfo, &currentIndex));

	// Wait until the swapchain is ready - this makes sure the compositor isn't writing to it
	// We don't have to pass in currentIndex since it uses the oldest acquired-but-not-waited-on
	// image, so we should be careful with concurrency here.
	// XR_TIMEOUT_EXPIRED is considered successful but swapchain still can't be used so need to handle that
	XrSwapchainImageWaitInfo waitInfo{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
	waitInfo.timeout = 500000000; // time out in nano seconds - 500ms
	XrResult res;
	OOVR_FAILED_XR_ABORT(res = xrWaitSwapchainImage(chain, &waitInfo));

	if (res == XR_TIMEOUT_EXPIRED)
		OOVR_ABORTF("xrWaitSwapchainImage timeout");

	// Copy the source to the destination image
	// Use SOURCE texture dimensions for region (not swapchain — they differ when FSR upscales)
	D3D11_BOX sourceRegion{};
	if (!ResolveSubmittedTextureRegion(srcDesc, bounds, sourceRegion))
		OOVR_ABORTF("Invalid submitted eye texture region");
	float menuEyeUV[4] = {0, 0, 1, 1};
	bool menuRestoredInInput = false;
	if (!isOverlay && s_menuLayerRenderer.HasLayer()) {
		D3D11_VIEWPORT fullOutput{0, 0, float(createInfo.width), float(createInfo.height), 0, 1};
		const UINT half = s_menuRenderWidth / 2, eyeLeft = UINT(s_currentEyeIdx) * half;
		const bool sameAtlas = src == s_menuAdmittedTexture.Get() &&
		    srcDesc.Width == s_menuRenderWidth && srcDesc.Height == s_menuRenderHeight;
		if (sameAtlas && sourceRegion.left >= eyeLeft && sourceRegion.right <= eyeLeft + half) {
			menuEyeUV[0] = float(sourceRegion.left - eyeLeft) / half;
			menuEyeUV[1] = float(sourceRegion.top) / s_menuRenderHeight;
			menuEyeUV[2] = float(sourceRegion.right - eyeLeft) / half;
			menuEyeUV[3] = float(sourceRegion.bottom) / s_menuRenderHeight;
		} else {
			// Preserve this frame per-eye even if another renderer switched to
			// separate eye textures. Do not squeeze a stereo atlas into one eye.
			s_menuLayerPresentationFailed = true;
			OOVR_LOG("Menu separation v1: submit layout changed; finishing retained UI per-eye, subsequent capture disabled");
		}
		if (!s_menuLayerRenderer.CanComposite(context, swapchain_rtvs[currentIndex], fullOutput)) {
			// Repair only this submitted eye before filtering. The other eye
			// retains its own layer until its submission, including split textures.
			Microsoft::WRL::ComPtr<ID3D11RenderTargetView> sourceView;
			HRESULT result = device->CreateRenderTargetView(src, nullptr, &sourceView);
			if (FAILED(result)) {
				DxgiFormatInfo format{};
				if (GetFormatInfo(srcDesc.Format, format)) {
					D3D11_RENDER_TARGET_VIEW_DESC view{};
					view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
					view.Format = texture->eColorSpace == vr::ColorSpace_Linear ? format.linear : format.srgb;
					result = device->CreateRenderTargetView(src, &view, &sourceView);
				}
			}
			D3D11_VIEWPORT sourceViewport{float(sourceRegion.left), float(sourceRegion.top),
			    float(sourceRegion.right - sourceRegion.left), float(sourceRegion.bottom - sourceRegion.top), 0, 1};
			menuRestoredInInput = SUCCEEDED(result) && s_menuLayerRenderer.Composite(context, sourceView.Get(),
			    s_currentEyeIdx, sourceViewport, false, menuEyeUV, true);
			s_menuLayerPresentationFailed = true;
			OOVR_LOGF("Menu separation v1: output contract changed; eye=%d input restored=%d; subsequent capture disabled",
			    s_currentEyeIdx, menuRestoredInInput);
		}
	}

    if(!isOverlay&&RenderOnlyRequested()&&s_renderOnlyPairSelected&&s_pBridge&&
        s_renderOnlySequence==s_pBridge->afwControlSequence&&s_currentEyeIdx!=(s_renderOnlySequence&1u)){
        if(!s_renderOnlyPartner.Write(context,imagesHandles[currentIndex].texture,static_cast<DXGI_FORMAT>(createInfo.format),
            s_renderOnlyGeneration,s_renderOnlyMode))OOVR_ABORTF("AFW RenderOnly V122 partner allocation/format mismatch");
        OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Upload,context,s_renderOnlySequence,s_currentEyeIdx);
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        OOVR_FAILED_XR_ABORT(xrReleaseSwapchainImage(chain,&release));return;
    }
    if(!isOverlay&&FinishedEyePresentRequested()&&s_pBridge){
        OCBridgeResourceSnapshot local;
        const auto& resources=ReuseOrAcquireBridgeResourceSnapshot(local,true);
        if(s_finishedPresentation.Wants(context,s_pBridge->afwControlSequence,resources.generation,s_currentEyeIdx)){
            if(!s_finishedPresentation.CopyPartner(context,s_pBridge->afwControlSequence,resources.generation,s_currentEyeIdx,
                imagesHandles[currentIndex].texture,static_cast<DXGI_FORMAT>(createInfo.format)))
                OOVR_ABORTF("AFW FinishedPresent V115: completed partner does not match XR allocation");
            // The finished partner bypasses the normal upload tail; mark the
            // same ordered timestamp boundary before releasing this XR image.
            OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Upload,context,s_pBridge->afwControlSequence,s_currentEyeIdx);
            XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            OOVR_FAILED_XR_ABORT(xrReleaseSwapchainImage(chain,&release));
            return; // Completed color never enters upscaling, AA, CAS or sharpening.
        }
    }

#ifdef OC_HAS_FSR3
	// FSR3 debug modes are only visible when the temporal FSR3 submit path is
	// allowed to run. Log the gates so a config fallback is obvious in the SKSE log.
	{
		static int s_fsr3GateDiagCount = 0;
		const int fsr3DbgMode = oovr_global_configuration.Fsr3DebugMode();
		if (fsr3DbgMode != 0
		    && oovr_global_configuration.FsrEnabled()
		    && Fsr3TemporalRequested()
		    && !isOverlay) {
			const bool upscalerReady = s_fsr3Upscaler && s_fsr3Upscaler->IsReady();
			const bool bridgeReady = bridgeResourcesReady;
			const bool hasMV = bridgeReady && bridgeResources.mvTexture;
			const bool mvValid = hasMV && ValidateBridgeTexture(bridgeResources.mvTexture, "MV");
			const bool motionVectorsEnabled = oovr_global_configuration.MotionVectorsEnabled();
			const bool swapchainReady = !swapchain_rtvs.empty();
			const bool wouldEnterFsr3 = upscalerReady && bridgeReady && hasMV && mvValid
			    && motionVectorsEnabled && swapchainReady;
			if (!wouldEnterFsr3 && (s_fsr3GateDiagCount < 8 || (s_fsr3GateDiagCount % 300) == 0)) {
				OOVR_LOGF("FSR3-GATE: debug=%d skipped (ready=%d bridge=%d mv=%d mvValid=%d motionVectorsEnabled=%d swapchain=%d bounds=%d)",
				    fsr3DbgMode,
				    upscalerReady ? 1 : 0,
				    bridgeReady ? 1 : 0,
				    hasMV ? 1 : 0,
				    mvValid ? 1 : 0,
				    motionVectorsEnabled ? 1 : 0,
				    swapchainReady ? 1 : 0,
				    bounds ? 1 : 0);
			}
			s_fsr3GateDiagCount++;
		}
	}
#endif

	bool copiedWithVerticalFlip = false;
	// Bounds describe an inverted image so copy texture using pixel shader inverting on copy
	if (bounds && bounds->vMin > bounds->vMax && oovr_global_configuration.InvertUsingShaders() && !swapchain_rtvs.empty()) {
		auto* src = (ID3D11Texture2D*)texture->handle;

		context->OMSetBlendState(nullptr, nullptr, 0xffffffff);

		UINT numViewPorts = 0;
		context->RSGetViewports(&numViewPorts, nullptr);
		D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
		if (numViewPorts)
			context->RSGetViewports(&numViewPorts, viewports);

		UINT numScissors = 0;
		context->RSGetScissorRects(&numScissors, nullptr);
		D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
		if (numScissors)
			context->RSGetScissorRects(&numScissors, scissors);

		ID3D11RasterizerState* pRSState;
		context->RSGetState(&pRSState);
		context->RSSetState(nullptr);

		D3D11_VIEWPORT viewport = CD3D11_VIEWPORT(src, swapchain_rtvs[currentIndex]);
		context->RSSetViewports(1, &viewport);
		D3D11_RECT rects[1];
		rects[0].top = 0;
		rects[0].left = 0;
		rects[0].bottom = createInfo.height;
		rects[0].right = createInfo.width;
		context->RSSetScissorRects(1, rects);

		// Set up for rendering
		context->OMSetRenderTargets(1, &swapchain_rtvs[currentIndex], nullptr);
		float clear_colour[4] = { 0.f, 0.f, 0.f, 0.f };
		context->ClearRenderTargetView(swapchain_rtvs[currentIndex], clear_colour);

		// Set the active shaders and constant buffers.
		context->PSSetShaderResources(0, 1, &cachedSrcSRV);
		context->VSSetShader(fs_vshader, nullptr, 0);
		context->PSSetShader(fs_pshader, nullptr, 0);
		context->PSSetSamplers(0, 1, &quad_sampleState);

		// Set up the mesh's information
		D3D11_PRIMITIVE_TOPOLOGY currTopology;
		context->IAGetPrimitiveTopology(&currTopology);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
		context->Draw(4, 0);
		copiedWithVerticalFlip = true;
		context->IASetPrimitiveTopology(currTopology);

		if (numViewPorts)
			context->RSSetViewports(numViewPorts, viewports);
		if (numScissors)
			context->RSSetScissorRects(numScissors, scissors);

		context->RSSetState(pRSState);
	}
#ifdef OC_HAS_FSR3
	// ── FSR 3 temporal upscaling path (DX12 interop) ──
	// Takes priority over FSR 1 when the SKSE bridge provides motion vectors + depth.
	else if (s_fsr3Upscaler && s_fsr3Upscaler->IsReady()
	    && bridgeResourcesReady && bridgeResources.mvTexture
	    && ValidateBridgeTexture(bridgeResources.mvTexture, "MV")
	    && oovr_global_configuration.MotionVectorsEnabled()
	    && oovr_global_configuration.FsrEnabled()
	    && Fsr3TemporalRequested()
	    && !isOverlay && !swapchain_rtvs.empty()) {

		{
			static int s_fsr3Hits = 0;
			s_fsr3Hits++;
			if (s_fsr3Hits <= 4 || s_fsr3Hits % 200 == 0)
				OOVR_LOGF("FSR3: dispatch path hit #%d — eye=%d bounds=%s", s_fsr3Hits, s_currentEyeIdx, bounds ? "yes" : "no");
		}

// ╔══════════════════════════════════════════════════════════════════╗
// ║ [DIAG] FSR3 BYPASS — skip DX12 dispatch, copy render-res       ║
// ║ directly to display-res swapchain. If ghost disappears,        ║
// ║ FSR3/DX12 interop is the problem. Remove this block to         ║
// ║ re-enable FSR3.                                                ║
// ╚══════════════════════════════════════════════════════════════════╝
#define FSR3_BYPASS_FOR_DIAG 0
#if FSR3_BYPASS_FOR_DIAG
		{
			// Clear swapchain to black first (display res is larger than render res)
			float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			context->ClearRenderTargetView(swapchain_rtvs[currentIndex], black);

			// Copy render-res per-eye region to top-left of display-res swapchain
			if (bounds) {
				uint32_t eyeL = (uint32_t)(bounds->uMin * srcDesc.Width);
				uint32_t eyeR = (uint32_t)(bounds->uMax * srcDesc.Width);
				uint32_t eyeT = 0, eyeB = srcDesc.Height;
				if (bounds->vMin > bounds->vMax) {
					eyeT = (uint32_t)(bounds->vMax * srcDesc.Height);
					eyeB = (uint32_t)(bounds->vMin * srcDesc.Height);
				} else {
					eyeT = (uint32_t)(bounds->vMin * srcDesc.Height);
					eyeB = (uint32_t)(bounds->vMax * srcDesc.Height);
				}
				D3D11_BOX box = { eyeL, eyeT, 0, eyeR, eyeB, 1 };
				context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
				    0, 0, 0, src, 0, &box);
			} else {
				context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
				    0, 0, 0, src, 0, nullptr);
			}
			{
				static bool s = false;
				if (!s) {
					s = true;
					OOVR_LOG("FSR3-BYPASS: Skipping DX12 dispatch — direct render-res copy to swapchain");
				}
			}
		}
#else
		// ── Normal FSR3 dispatch path (not bypassed) ──
		{

			ID3D11Texture2D* fsrSrc = src;

			// Resolve MSAA first if needed
			if (srcDesc.SampleDesc.Count > 1 && !resolvedMSAATextures.empty()) {
				context->ResolveSubresource(resolvedMSAATextures[currentIndex], 0, src, 0, srcDesc.Format);
				fsrSrc = resolvedMSAATextures[currentIndex];
			}

			D3D11_TEXTURE2D_DESC fsrSrcDesc;
			fsrSrc->GetDesc(&fsrSrcDesc);

			// Per-eye color region: extract from stereo-combined texture when bounds is present
			D3D11_BOX colorRegion = {};
			D3D11_BOX* colorRegionPtr = nullptr;
			uint32_t perEyeRenderW = fsrSrcDesc.Width;
			uint32_t perEyeRenderH = fsrSrcDesc.Height;
			if (bounds) {
				colorRegion.left = (uint32_t)(bounds->uMin * fsrSrcDesc.Width);
				colorRegion.right = (uint32_t)(bounds->uMax * fsrSrcDesc.Width);
				if (bounds->vMin <= bounds->vMax) {
					colorRegion.top = (uint32_t)(bounds->vMin * fsrSrcDesc.Height);
					colorRegion.bottom = (uint32_t)(bounds->vMax * fsrSrcDesc.Height);
				} else {
					colorRegion.top = (uint32_t)(bounds->vMax * fsrSrcDesc.Height);
					colorRegion.bottom = (uint32_t)(bounds->vMin * fsrSrcDesc.Height);
				}
				colorRegion.front = 0;
				colorRegion.back = 1;
				colorRegionPtr = &colorRegion;
				perEyeRenderW = colorRegion.right - colorRegion.left;
				perEyeRenderH = colorRegion.bottom - colorRegion.top;
			}

			// Get MV + depth textures from SKSE bridge. These are raw pointers into the
			// game's renderer — they can become stale if the renderer resets (e.g., load
			// screen) between the VirtualQuery check above and the GetDesc call here.
			// SafeGetTextureDesc catches use-after-free and we fall back to a direct copy.
			auto* mvTex = bridgeResources.mvTexture;
			auto* depthTex = bridgeResources.depthTexture;
			if (depthTex && !ValidateBridgeTexture(depthTex, "Depth"))
				depthTex = nullptr;

			D3D11_TEXTURE2D_DESC mvDesc;
			if (!SafeGetTextureDesc(mvTex, &mvDesc)) {
				OOVR_LOG("FSR3: Bridge MV texture became stale (TOCTOU race) — fallback copy this frame");
				goto fsr3_fallback_copy;
			}
			{ // Scoped block — goto fsr3_fallback_copy jumps past this entire scope

					// ── Depth format conversion ──
				// Skyrim's depth-stencil is typically R24G8_TYPELESS (D24_UNORM_S8_UINT).
				// CopySubresourceRegion from D24/R24G8 → R32F silently fails (incompatible format families).
				// Extract depth via compute shader when needed, replacing depthTex with the R32F output.
				if (depthTex) {
					D3D11_TEXTURE2D_DESC depthDesc;
					if (SafeGetTextureDesc(depthTex, &depthDesc)) {
						bool needsExtract = (depthDesc.Format != DXGI_FORMAT_R32_FLOAT
						    && depthDesc.Format != DXGI_FORMAT_D32_FLOAT
						    && depthDesc.Format != DXGI_FORMAT_R32_TYPELESS);

						if (needsExtract) {
							if (EnsureDepthExtractResources(device, depthDesc.Width, depthDesc.Height)) {
								auto* depthSRV = GetOrCreateDepthSRV(device, depthTex,
								    depthDesc.Format, depthDesc.Width, depthDesc.Height);
								if (depthSRV) {
									ExtractDepthToR32F(context, depthSRV, depthDesc.Width, depthDesc.Height);
									depthTex = s_depthR32F; // Use extracted R32F for FSR3 + debug modes
									{
										static bool s = false;
										if (!s) {
											s = true;
											OOVR_LOGF("DepthExtract: Converted depth fmt=%u → R32F (%ux%u)",
											    depthDesc.Format, depthDesc.Width, depthDesc.Height);
										}
									}
								} else {
									{
										static bool s = false;
										if (!s) {
											s = true;
											OOVR_LOGF("DepthExtract: Failed to create SRV for fmt=%u — depth unavailable", depthDesc.Format);
										}
									}
									depthTex = nullptr;
								}
							} else {
								{
									static bool s = false;
									if (!s) {
										s = true;
										OOVR_LOG("DepthExtract: Failed to init resources — depth unavailable");
									}
								}
								depthTex = nullptr;
							}
						}
						// else: R32_FLOAT/D32_FLOAT/R32_TYPELESS → copy-compatible with R32F, no extraction needed
					}
				}

				// ── Reactive mask generation (depth-edge detection) ──
				// Generates per-pixel reactiveness from depth discontinuities. This tells
				// FSR3 to favor current-frame data at depth edges (tree branches against sky),
				// reducing temporal ghosting on thin geometry.
				ID3D11Texture2D* reactiveMaskTex = nullptr;
				if (depthTex && fsr_frame::HasReactiveContributions(
                    oovr_global_configuration.Fsr3ReactiveBase(),
                    oovr_global_configuration.Fsr3ReactiveEdgeBoost(),
                    oovr_global_configuration.Fsr3ReactiveColorBoost())) {
					D3D11_TEXTURE2D_DESC dDesc;
					depthTex->GetDesc(&dDesc);
					int reactiveDepthOffX = 0;
					int reactiveDepthOffY = 0;
					bool reactiveDepthStereo = (dDesc.Width >= perEyeRenderW * 2 - 4);
					if (reactiveDepthStereo && s_currentEyeIdx == 1)
						reactiveDepthOffX = (int)(dDesc.Width / 2);

					ID3D11ShaderResourceView* rmColorSRV = nullptr;
					if (oovr_global_configuration.Fsr3ReactiveColorBoost()>0 &&
                        EnsureReactiveMaskColorCopyResources(device, perEyeRenderW, perEyeRenderH, fsrSrcDesc.Format)) {
						if (colorRegionPtr) {
							context->CopySubresourceRegion(s_reactiveMaskColorTex, 0,
							    0, 0, 0, fsrSrc, 0, colorRegionPtr);
						} else {
							D3D11_BOX colorBox = { 0, 0, 0, perEyeRenderW, perEyeRenderH, 1 };
							context->CopySubresourceRegion(s_reactiveMaskColorTex, 0,
							    0, 0, 0, fsrSrc, 0, &colorBox);
						}
						rmColorSRV = GetOrCreateReactiveMaskColorSRV(device, s_reactiveMaskColorTex);
					}

					if (EnsureReactiveMaskResources(device, perEyeRenderW, perEyeRenderH)) {
						auto* rmDepthSRV = GetOrCreateReactiveMaskDepthSRV(device, depthTex);
						if (rmDepthSRV) {
							const bool generated = GenerateReactiveMask(context, rmDepthSRV, rmColorSRV,
							    perEyeRenderW, perEyeRenderH,
							    perEyeRenderW, perEyeRenderH,
							    reactiveDepthOffX, reactiveDepthOffY,
							    oovr_global_configuration.Fsr3ReactiveBase(),
							    oovr_global_configuration.Fsr3ReactiveEdgeBoost(),
							    0.005f, // edge threshold
							    30.0f,  // edge scale
							    oovr_global_configuration.Fsr3ReactiveColorBoost(),
							    oovr_global_configuration.Fsr3ReactiveColorThreshold(),
							    oovr_global_configuration.Fsr3ReactiveColorScale(),
							    oovr_global_configuration.Fsr3ReactiveDepthFalloffStart(),
							    oovr_global_configuration.Fsr3ReactiveDepthFalloffEnd());
							reactiveMaskTex = generated ? s_reactiveMaskTex : nullptr;
							{
								static bool s = false;
								if (!s) {
									s = true;
									OOVR_LOGF("ReactiveMask: FSR3 per-eye %ux%u colorSRV=%d depthOff=(%d,%d) base=%.3f edge=%.3f color=%.3f",
									    perEyeRenderW, perEyeRenderH, rmColorSRV ? 1 : 0,
									    reactiveDepthOffX, reactiveDepthOffY,
									    oovr_global_configuration.Fsr3ReactiveBase(),
									    oovr_global_configuration.Fsr3ReactiveEdgeBoost(),
									    oovr_global_configuration.Fsr3ReactiveColorBoost());
								}
							}
						}
					}
				}

                temporal_alignment::Frame alignmentFrame;
                if(!oovr_global_configuration.AFWEnabled()&&!oovr_global_configuration.ASWEnabled()
                    &&s_pBridge&&s_pBridge->rssBasePtr) {
                    const auto* rss=reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(s_pBridge->rssBasePtr));
                    const auto* camera=rss+0x3E0+s_currentEyeIdx*0x250;
                    memcpy(alignmentFrame.view.data(),camera+0x30,64);
                    memcpy(alignmentFrame.currentVP.data(),camera+0x130,64);
                    memcpy(alignmentFrame.previousVP.data(),camera+0x170,64);
                    memcpy(alignmentFrame.origin.data(),rss+0x3A4+s_currentEyeIdx*12,12);
                    memcpy(alignmentFrame.previousOrigin.data(),rss+0x3BC+s_currentEyeIdx*12,12);
                    const auto q=s_fsr3EyePose[s_currentEyeIdx].orientation;
                    alignmentFrame.orientation={q.x,q.y,q.z,q.w};
                    alignmentFrame.jitter=s_submittedRasterJitter[s_currentEyeIdx];
                    alignmentFrame.generation=bridgeResources.generation;
                    alignmentFrame.width=perEyeRenderW;alignmentFrame.height=perEyeRenderH;
                }
                ID3D11Texture2D* cameraMVTex=BuildTemporalMotion(device,context,depthTex,
                    mvTex,bridgeResources.mvSRV,perEyeRenderW,perEyeRenderH,s_currentEyeIdx);

				// MV region: detect if stereo-combined (double width) or per-eye
				// (used as fallback when camera MVs are not available)
				bool mvStereoCombined = (mvDesc.Width >= perEyeRenderW * 2 - 4); // Allow small rounding error
				D3D11_BOX mvRegion = {};
				if (mvStereoCombined) {
					// Stereo-combined: each eye in its own half
					uint32_t mvEyeWidth = mvDesc.Width / 2;
					mvRegion.left = (s_currentEyeIdx == 0) ? 0 : mvEyeWidth;
					mvRegion.right = mvRegion.left + mvEyeWidth;
				} else {
					// Per-eye: engine overwrites MV RT for each eye, use full texture
					mvRegion.left = 0;
					mvRegion.right = mvDesc.Width;
				}
				mvRegion.top = 0;
				mvRegion.bottom = mvDesc.Height;
				mvRegion.front = 0;
				mvRegion.back = 1;

				// Frame delta time — both eyes of a stereo pair should use the same dt.
				// Measured on left eye (eye 0); right eye reuses it. Without this fix,
				// right eye would measure ~1ms (time since left eye dispatch, not real frame time).
				static float s_fsr3StereoFrameDeltaMs = 11.1f;
				auto now = std::chrono::steady_clock::now();
				if (s_currentEyeIdx == 0) {
					float deltaMs = 11.1f; // Default ~90fps
					if (s_fsr3LastFrameTime.time_since_epoch().count() > 0) {
						auto delta = std::chrono::duration_cast<std::chrono::microseconds>(now - s_fsr3LastFrameTime);
						deltaMs = std::max(1.0f, std::min(100.0f, delta.count() / 1000.0f));
					}
					s_fsr3StereoFrameDeltaMs = deltaMs;
					s_fsr3LastFrameTime = now;
				}
				float deltaMs = s_fsr3StereoFrameDeltaMs;
                // Preserve the AFW/ASW cadence path; ordinary stereo consumes
                // one interval for both eyes even when right is submitted first.
                const bool nativeFsr=!oovr_global_configuration.AFWEnabled()&&!oovr_global_configuration.ASWEnabled();
                if(nativeFsr&&s_pBridge) {
                    static fsr_frame::StereoClock clock;
                    deltaMs=clock.Observe(bridgeResources.generation,s_pBridge->afwControlSequence,
                        std::chrono::duration<double,std::milli>(now.time_since_epoch()).count());
                }

				// Build dispatch parameters
				Fsr3Upscaler::DispatchParams fsr3Params = {};
				fsr3Params.color = fsrSrc;
				fsr3Params.colorSourceRegion = colorRegionPtr;
				if (cameraMVTex) {
					fsr3Params.motionVectors = cameraMVTex;
					fsr3Params.mvSourceRegion = nullptr; // Camera MVs are already per-eye, no sub-region
				} else {
					fsr3Params.motionVectors = mvTex;
					fsr3Params.mvSourceRegion = &mvRegion;
				}
				fsr3Params.depth = depthTex;
				// Depth is stereo-combined (same layout as color): extract per-eye region
				D3D11_BOX depthRegion = {};
				D3D11_BOX* depthRegionPtr = nullptr;
				if (depthTex && bounds) {
					D3D11_TEXTURE2D_DESC depthDesc;
					if (!SafeGetTextureDesc(depthTex, &depthDesc)) {
						OOVR_LOG("FSR3: Bridge depth texture became stale — disabling depth for this frame");
						depthTex = nullptr;
					} else {
						bool depthStereoCombined = (depthDesc.Width >= perEyeRenderW * 2 - 4);
						if (depthStereoCombined) {
							uint32_t depthEyeW = depthDesc.Width / 2;
							depthRegion.left = (s_currentEyeIdx == 0) ? 0 : depthEyeW;
							depthRegion.right = depthRegion.left + depthEyeW;
							depthRegion.top = 0;
							depthRegion.bottom = depthDesc.Height;
							depthRegion.front = 0;
							depthRegion.back = 1;
							depthRegionPtr = &depthRegion;
						}
					}
				}
				fsr3Params.depth = depthTex; // validation above may have rejected a stale bridge pointer
				fsr3Params.depthSourceRegion = depthRegionPtr;
				fsr3Params.reactiveMask = reactiveMaskTex;
				fsr3Params.reactiveSourceRegion = nullptr; // Reactive mask is generated per-eye
				fsr3Params.jitterX = s_fsr3RenderJitterX; // Use the jitter that was applied to rendering
				fsr3Params.jitterY = s_fsr3RenderJitterY;
				fsr3Params.deltaTimeMs = deltaMs;
				fsr3Params.renderWidth = perEyeRenderW;
				fsr3Params.renderHeight = perEyeRenderH;
				float fsr3InvScale = 1.0f / std::max(0.33f, Fsr3EffectiveRenderScale());
				uint32_t perEyeDisplayW = (uint32_t)(perEyeRenderW * fsr3InvScale);
				uint32_t perEyeDisplayH = (uint32_t)(perEyeRenderH * fsr3InvScale);
				perEyeDisplayW = std::min(perEyeDisplayW, (uint32_t)createInfo.width);
				perEyeDisplayH = std::min(perEyeDisplayH, (uint32_t)createInfo.height);
				fsr3Params.outputWidth = perEyeDisplayW;
				fsr3Params.outputHeight = perEyeDisplayH;
				const auto lens=ReadTemporalLens(s_currentEyeIdx);
                fsr3Params.cameraNear = lens.nearZ;
                fsr3Params.cameraFar = lens.farZ;
                fsr3Params.cameraFovY = lens.fovY;
				fsr3Params.sharpness = oovr_global_configuration.Fsr3Sharpness();
				const uint8_t bridgeResetEyeBit =
				    static_cast<uint8_t>(1u << s_currentEyeIdx);
				fsr3Params.reset = s_fsr3FirstDispatch
				    || (s_bridgeTemporalResetEyeMask & bridgeResetEyeBit) != 0
				    || (s_pBridge && (s_pBridge->isMainMenu || s_pBridge->isLoadingScreen));
				// Camera MVs are generated in unjittered UV space, matching the DLSS path.
				// FSR3 still receives the jitter offset separately; context-level jitter
				// cancellation should only be enabled for MV sources that already include jitter.
				fsr3Params.jitterCancellation = cameraMVTex == nullptr;
				fsr3Params.viewToMeters = oovr_global_configuration.Fsr3ViewToMeters();
				fsr3Params.mvScale = oovr_global_configuration.MotionVectorScale();
				fsr3Params.motionAudit=nativeFsr&&oovr_global_configuration.Fsr3MotionAudit();
				if(fsr3Params.motionAudit) {
					fsr3Params.auditRawMotion=mvTex;fsr3Params.auditRawRegion=mvRegion;
					auto& audit=fsr3Params.auditMetadata;
					audit.normalized=cameraMVTex!=nullptr;
					audit.nativeUsed=!cameraMVTex||oovr_global_configuration.ActorMV();
					audit.jitterDelta[0]=s_previousRasterJitter[s_currentEyeIdx].x-s_submittedRasterJitter[s_currentEyeIdx].x;
					audit.jitterDelta[1]=s_previousRasterJitter[s_currentEyeIdx].y-s_submittedRasterJitter[s_currentEyeIdx].y;
					audit.cameraValid=alignmentFrame.width&&temporal_projection::ClipToPrevious(
						alignmentFrame.currentVP.data(),alignmentFrame.previousVP.data(),
						alignmentFrame.origin.data(),alignmentFrame.previousOrigin.data(),audit.transform);
				}
				int fsr3DbgMode = oovr_global_configuration.Fsr3DebugMode();
				fsr3Params.debugMode = fsr3DbgMode;

				// Mode 2: Bypass FSR3 — copy raw game render to swapchain (no upscaling)
				if (fsr3DbgMode == 2) {
					float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
					context->ClearRenderTargetView(swapchain_rtvs[currentIndex], black);
					if (colorRegionPtr) {
						context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
						    0, 0, 0, fsrSrc, 0, colorRegionPtr);
					} else {
						context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
						    0, 0, 0, fsrSrc, 0, nullptr);
					}
					{
						static bool s = false;
						if (!s) {
							s = true;
							OOVR_LOG("FSR3-DEBUG: Mode 2 — bypass, raw game render to swapchain");
						}
					}
					goto fsr3_end;
				}

				// Mode 3: Depth visualization — render depth as grayscale via shader
				// Mode 4: Final MV visualization — render motion vectors as RG color via shader
				// Mode 5: Residual MV visualization — show game/object MV minus camera MV
				// Mode 6: Raw bridge MV visualization — no camera reconstruction, depth gate, or dilation
				// Mode 7: Bridge fallback mask — white where camera MV replaced missing/weak bridge MV
				// Mode 8: Reactive mask — white where FSR3 is biased toward current-frame data
				// When camera MVs are available, show those (what FSR3 actually uses);
				// otherwise fall back to the game's bridge MV texture.
				// (CopySubresourceRegion from R32F/R16G16F → R8G8B8A8 silently fails)
				if ((fsr3DbgMode == 3 && depthTex) || fsr3DbgMode == 4 || fsr3DbgMode == 5
				    || fsr3DbgMode == 6 || fsr3DbgMode == 7 || fsr3DbgMode == 8) {
					EnsureDebugShaders(device);
					bool residualMode = (fsr3DbgMode == 5);
					bool rawBridgeMode = (fsr3DbgMode == 6);
					bool fallbackMaskMode = (fsr3DbgMode == 7);
					bool reactiveMode = (fsr3DbgMode == 8);
					ID3D11PixelShader* vizPS = reactiveMode ? s_debugReactivePS
					                         : ((fsr3DbgMode == 3 || fallbackMaskMode) ? s_debugDepthPS
					                         : ((residualMode || rawBridgeMode) ? s_debugResidualMvPS : s_debugMvPS));
					ID3D11Texture2D* vizTex = nullptr;
					if (fsr3DbgMode == 3)
						vizTex = depthTex;
					else if (rawBridgeMode)
						vizTex = mvTex;
					else if (fallbackMaskMode)
						vizTex = s_cameraMVFallbackMaskTex;
					else if (reactiveMode)
						vizTex = reactiveMaskTex;
					else if (residualMode)
						vizTex = s_cameraMVResidualTex;
					else
						vizTex = cameraMVTex ? cameraMVTex : mvTex;

					if (!vizTex) {
						static int missingVizLog = 0;
						if (missingVizLog++ < 10)
							OOVR_LOGF("FSR3-DEBUG: Mode %d has no source texture (depth=%d reactive=%d cameraMV=%d)",
							    fsr3DbgMode, depthTex ? 1 : 0, reactiveMaskTex ? 1 : 0, cameraMVTex ? 1 : 0);
					}

					if (vizPS && vizTex) {
						// Compute sub-region UVs for the per-eye portion
						// Camera MVs are already per-eye (no sub-region needed)
						D3D11_TEXTURE2D_DESC vizDesc;
						vizTex->GetDesc(&vizDesc);
						float uvMin[2] = { 0.0f, 0.0f };
						float uvMax[2] = { 1.0f, 1.0f };
						D3D11_BOX* regionPtr = nullptr;
						if (fsr3DbgMode == 3)
							regionPtr = depthRegionPtr;
						else if (rawBridgeMode)
							regionPtr = &mvRegion;
						else if (fsr3DbgMode == 4 && !cameraMVTex)
							regionPtr = &mvRegion;
						if (regionPtr) {
							uvMin[0] = (float)regionPtr->left / vizDesc.Width;
							uvMin[1] = (float)regionPtr->top / vizDesc.Height;
							uvMax[0] = (float)regionPtr->right / vizDesc.Width;
							uvMax[1] = (float)regionPtr->bottom / vizDesc.Height;
						}

						// Update debug constant buffer
						// NOTE: The full-screen VS does tex.y = 1.0f - tex.y (D3D bottom-up convention).
						// This means input.tex.y=0 is at the BOTTOM of the screen (= top of texture).
						// To correctly map screen → texture sub-region, swap uvMin.y and uvMax.y.
						if (s_debugCB) {
							D3D11_MAPPED_SUBRESOURCE mapped;
							if (SUCCEEDED(context->Map(s_debugCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
								float* cb = (float*)mapped.pData;
								cb[0] = uvMin[0];
								cb[1] = uvMax[1]; // uvMin: x normal, y swapped
								cb[2] = uvMax[0];
								cb[3] = uvMin[1]; // uvMax: x normal, y swapped
								context->Unmap(s_debugCB, 0);
							}
						}

						// Create SRV with explicit format (handles typeless textures)
						ID3D11ShaderResourceView* vizSRV = nullptr;
						D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
						srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
						srvDesc.Texture2D.MipLevels = 1;
						// Use known format based on mode
						if (fsr3DbgMode == 3) {
							srvDesc.Format = DXGI_FORMAT_R32_FLOAT; // depthTex is always R32F after extraction
						} else if (fallbackMaskMode) {
							srvDesc.Format = DXGI_FORMAT_R16_FLOAT;
						} else if (reactiveMode) {
							srvDesc.Format = DXGI_FORMAT_R8_UNORM;
						} else {
							srvDesc.Format = DXGI_FORMAT_R16G16_FLOAT; // MV texture from bridge
						}
						HRESULT srvHr = device->CreateShaderResourceView(vizTex, &srvDesc, &vizSRV);
						if (FAILED(srvHr)) {
							// Fallback: try with default format
							srvHr = device->CreateShaderResourceView(vizTex, nullptr, &vizSRV);
						}
						if (FAILED(srvHr) || !vizSRV) {
							{
								static int errCnt = 0;
								if (errCnt++ < 10)
									OOVR_LOGF("FSR3-DEBUG: CreateSRV for mode %d failed (hr=0x%08X fmt=%u texFmt=%u)",
									    fsr3DbgMode, srvHr, srvDesc.Format, vizDesc.Format);
							}
						}
						if (vizSRV) {
							// Set up viewport to fill swapchain
							D3D11_TEXTURE2D_DESC swapDesc;
							imagesHandles[currentIndex].texture->GetDesc(&swapDesc);
							D3D11_VIEWPORT vp = {};
							vp.Width = (float)swapDesc.Width;
							vp.Height = (float)swapDesc.Height;
							vp.MaxDepth = 1.0f;

							float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
							context->ClearRenderTargetView(swapchain_rtvs[currentIndex], black);

							// Save state
							D3D11_PRIMITIVE_TOPOLOGY savedTopo;
							context->IAGetPrimitiveTopology(&savedTopo);
							UINT numVP = 0;
							context->RSGetViewports(&numVP, nullptr);
							D3D11_VIEWPORT savedVP[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
							if (numVP)
								context->RSGetViewports(&numVP, savedVP);
							UINT numSR = 0;
							context->RSGetScissorRects(&numSR, nullptr);
							D3D11_RECT savedSR[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
							if (numSR)
								context->RSGetScissorRects(&numSR, savedSR);
							ID3D11RasterizerState* savedRS = nullptr;
							context->RSGetState(&savedRS);

							// Render full-screen quad
							// Reset rasterizer state: game may leave ScissorEnable=true with a
							// small scissor rect that clips our quad to nothing (causes black).
							context->RSSetState(nullptr);
							D3D11_RECT sr = { 0, 0, (LONG)swapDesc.Width, (LONG)swapDesc.Height };
							context->RSSetScissorRects(1, &sr);
							context->RSSetViewports(1, &vp);
							context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
							context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
							context->OMSetRenderTargets(1, &swapchain_rtvs[currentIndex], nullptr);
							context->VSSetShader(fs_vshader, nullptr, 0);
							context->PSSetShader(vizPS, nullptr, 0);
							context->PSSetShaderResources(0, 1, &vizSRV);
							context->PSSetConstantBuffers(0, 1, &s_debugCB);
							context->PSSetSamplers(0, 1, &quad_sampleState);
							context->Draw(4, 0);

							// Unbind and restore
							ID3D11ShaderResourceView* nullSRV = nullptr;
							context->PSSetShaderResources(0, 1, &nullSRV);
							ID3D11RenderTargetView* nullRTV = nullptr;
							context->OMSetRenderTargets(1, &nullRTV, nullptr);
							context->IASetPrimitiveTopology(savedTopo);
							if (numVP)
								context->RSSetViewports(numVP, savedVP);
							if (numSR)
								context->RSSetScissorRects(numSR, savedSR);
							context->RSSetState(savedRS);
							if (savedRS)
								savedRS->Release();

							vizSRV->Release();

							{
								static int vizLog = 0;
								if (vizLog++ < 3)
									OOVR_LOGF("FSR3-DEBUG: Mode %d — %s viz OK (region=%.2f,%.2f → %.2f,%.2f texFmt=%u %ux%u)",
									    fsr3DbgMode, fsr3DbgMode == 3 ? "depth" : (reactiveMode ? "reactive mask" : (fallbackMaskMode ? "bridge fallback mask" : (rawBridgeMode ? "raw bridge MV" : (residualMode ? "residual MV" : "final MV")))),
									    uvMin[0], uvMin[1], uvMax[0], uvMax[1],
									    vizDesc.Format, vizDesc.Width, vizDesc.Height);
							}
						}
					}
					goto fsr3_end;
				}

				bool fsr3Ok = s_fsr3Upscaler->Dispatch(s_currentEyeIdx, context, fsr3Params);
				s_fsr3MainOutputFresh[s_currentEyeIdx] = fsr3Ok;
				s_fsr3FirstDispatch = false;
				if (fsr3Ok)
					s_bridgeTemporalResetEyeMask &= static_cast<uint8_t>(~bridgeResetEyeBit);

				// Sync both eyes: if left eye wasn't ready (warmup), force right eye to use
				// fallback too, so both eyes transition to FSR3 output on the same stereo frame.
				if(!nativeFsr) {
					static bool s_fsr3LeftEyeReady = false;
					if (s_currentEyeIdx == 0) {
						s_fsr3LeftEyeReady = fsr3Ok;
					} else if (fsr3Ok && !s_fsr3LeftEyeReady) {
						fsr3Ok = false;
					}
				}
                // Native outputs are independently ordered by the DX11/DX12
                // fence. Last frame's left-eye success says nothing about this
                // frame's right eye. The non-native legacy path above is kept.
                if(nativeFsr) {
                    static temporal_alignment::Monitor alignment[2];
                    const auto observed=alignment[s_currentEyeIdx].Observe(alignmentFrame,fsr3Ok,
                        fsr3Ok&&s_fsr3Upscaler->LastDispatchReset(s_currentEyeIdx));
                    struct AlignmentStats {
                        unsigned frames=0,samples=0,rotating=0,vpMismatch=0,originMismatch=0,jitterMismatch=0;
                        double vpMax=0,originMax=0,jitterMax=0,engineRotationMax=0,xrRotationMax=0,rotationStepDifferenceMax=0;
                    };
                    static AlignmentStats alignmentStats[2];auto& a=alignmentStats[s_currentEyeIdx];++a.frames;
                    if(observed.compared) {
                        ++a.samples;a.rotating+=observed.engineRotationDegrees>.03;
                        a.vpMismatch+=observed.previousVPError>1e-4;a.originMismatch+=observed.previousOriginError>1e-3;
                        a.jitterMismatch+=observed.jitterCompared&&observed.jitterErrorPixels>.05;
                        a.vpMax=std::max(a.vpMax,observed.previousVPError);a.originMax=std::max(a.originMax,observed.previousOriginError);
                        a.jitterMax=std::max(a.jitterMax,observed.jitterErrorPixels);
                        a.engineRotationMax=std::max(a.engineRotationMax,observed.engineRotationDegrees);
                        a.xrRotationMax=std::max(a.xrRotationMax,observed.submittedRotationDegrees);
                        a.rotationStepDifferenceMax=std::max(a.rotationStepDifferenceMax,std::abs(observed.engineRotationDegrees-observed.submittedRotationDegrees));
                    }
                    if(a.frames==600) {
                        OOVR_LOGF("FSR3 alignment: eye=%d seq=%u jitterFrame=%d samples=%u rotating=%u vpMismatch=%u originMismatch=%u jitterMismatch=%u vpMax=%.6g originMax=%.6g jitterMaxPx=%.6g engineRotMaxDeg=%.5f xrRotMaxDeg=%.5f rotStepDifferenceMaxDeg=%.5f",
                            s_currentEyeIdx,s_pBridge?s_pBridge->afwControlSequence:0,g_fsr3FrameIndex,a.samples,a.rotating,
                            a.vpMismatch,a.originMismatch,a.jitterMismatch,a.vpMax,a.originMax,a.jitterMax,
                            a.engineRotationMax,a.xrRotationMax,a.rotationStepDifferenceMax);
                        a={};
                    }
                    struct Status {unsigned frames=0,failures=0,resets=0,badLens=0;int active=-1;unsigned transitions=0;};
                    static Status status[2];auto& st=status[s_currentEyeIdx];
                    ++st.frames;st.failures+=!fsr3Ok;st.resets+=fsr3Ok&&s_fsr3Upscaler->LastDispatchReset(s_currentEyeIdx);
                    st.badLens+=!(lens.nearZ>0&&lens.farZ>lens.nearZ&&lens.fovY>0);
                    if((st.active!=int(fsr3Ok)&&st.transitions++<20)||st.frames%600==0) {
                        OOVR_LOGF("FSR3 native status: eye=%d active=%d frames=%u failures=%u resets=%u badLens=%u dt=%.3f near=%.6f far=%.3f fov=%.6f correctedMotion=%d reactive=%d sdkJitterCancellation=%d velocityFactor=%.3f",
                            s_currentEyeIdx,int(fsr3Ok),st.frames,st.failures,st.resets,st.badLens,deltaMs,
                            lens.nearZ,lens.farZ,lens.fovY,int(cameraMVTex!=nullptr),int(reactiveMaskTex!=nullptr),
                            int(fsr3Params.jitterCancellation),oovr_global_configuration.Fsr3VelocityFactor());
                    }
                    st.active=int(fsr3Ok);
                }

				if (fsr3Ok) {
					ID3D11Texture2D* fsr3Output = s_fsr3Upscaler->GetOutputDX11(s_currentEyeIdx);
					CaptureNativeTemporal(context,s_currentEyeIdx,"fsr",fsr3Params,fsr3Output,mvTex,&mvRegion,
					    fsr3Params.reactiveMask,fsr3Params.reactiveSourceRegion,
					    perEyeRenderW*fsr3Params.mvScale,perEyeRenderH*fsr3Params.mvScale,fsr3Params.jitterCancellation,
					    s_fsr3Upscaler->LastDispatchReset(s_currentEyeIdx),s_fsr3Upscaler->LastFeatureFlags(s_currentEyeIdx),fsr3Params.colorSRGB);
					if (!ApplyFsr3PostAA(fsr3Output, s_currentEyeIdx, currentIndex, perEyeDisplayW, perEyeDisplayH)) {
						// FSR3 has built-in RCAS sharpening — direct copy unless post-AA is enabled.
						context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
						    0, 0, 0, fsr3Output, 0, nullptr);
					}

					// Set viewport to display resolution — FSR3 filled the full swapchain
					s_fsr3ViewportW = perEyeDisplayW;
					s_fsr3ViewportH = perEyeDisplayH;

					{
						static bool s = false;
						if (!s) {
							s = true;
							OOVR_LOGF("FSR3: First output — upscale %ux%u→%ux%u, swapchain %ux%u",
							    perEyeRenderW, perEyeRenderH, perEyeDisplayW, perEyeDisplayH,
							    createInfo.width, createInfo.height);
						}
					}
				} else {
					// Async pipeline warmup: no output yet. Copy render-res game content
					// as fallback into the display-res swapchain.
					// Set viewport to render resolution so the render-res content fills the
					// viewport correctly. Without this, PostSubmit would use createInfo
					// (display res), causing a mismatch where the render-res image only fills
					// part of the viewport — visible as one eye at lower res on the first frame.
					if (colorRegionPtr) {
						context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
						    0, 0, 0, fsrSrc, 0, colorRegionPtr);
					} else {
						D3D11_BOX srcBox = { 0, 0, 0, perEyeRenderW, perEyeRenderH, 1 };
						context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
						    0, 0, 0, fsrSrc, 0, &srcBox);
					}
					s_fsr3ViewportW = perEyeRenderW;
					s_fsr3ViewportH = perEyeRenderH;
					{
						static bool s = false;
						if (!s) {
							s = true;
							OOVR_LOGF("FSR3: Dispatch warmup — fallback render-res copy (%ux%u) to display-res swapchain", perEyeRenderW, perEyeRenderH);
						}
					}
				}
			} // end scoped block (goto fsr3_fallback_copy jumps past here)
			goto fsr3_end;

		// Reached via goto when bridge MV texture becomes stale between VirtualQuery
		// and GetDesc (TOCTOU race). Copy render-res content so we don't show black.
		fsr3_fallback_copy: {
			if (colorRegionPtr) {
				context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
				    0, 0, 0, fsrSrc, 0, colorRegionPtr);
			} else {
				D3D11_BOX srcBox = { 0, 0, 0, perEyeRenderW, perEyeRenderH, 1 };
				context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
				    0, 0, 0, fsrSrc, 0, &srcBox);
			}
			s_fsr3ViewportW = perEyeRenderW;
			s_fsr3ViewportH = perEyeRenderH;
			{
				static bool s = false;
				if (!s) {
					s = true;
					OOVR_LOG("FSR3: Stale bridge texture — fallback render-res copy");
				}
			}
		}
		fsr3_end:;
		} // close #else block
#endif // FSR3_BYPASS_FOR_DIAG
	}
#endif
#ifdef OC_HAS_DLSS
	// ── DLSS 4 Super Resolution path (native DX11 NGX, no DX12 interop) ──
	else if (s_dlssUpscaler && s_dlssUpscaler->IsReady()
	    && bridgeResourcesReady && bridgeResources.mvTexture
	    && ValidateBridgeTexture(bridgeResources.mvTexture, "MV")
	    && oovr_global_configuration.DlssEnabled()
	    && !isOverlay && !swapchain_rtvs.empty()
	    && !AFWOmittedSubmitEye(s_currentEyeIdx)) {

		{
			static bool s_dlssFirstLog = false;
			if (!s_dlssFirstLog) {
				s_dlssFirstLog = true;
				OOVR_LOGF("DLSS: dispatch path active, eye=%d", s_currentEyeIdx);
			}
		}

		ID3D11Texture2D* dlssSrc = src;
		// Resolve MSAA first if needed
		if (srcDesc.SampleDesc.Count > 1 && !resolvedMSAATextures.empty()) {
			context->ResolveSubresource(resolvedMSAATextures[currentIndex], 0, src, 0, srcDesc.Format);
			dlssSrc = resolvedMSAATextures[currentIndex];
		}
		D3D11_TEXTURE2D_DESC dlssSrcDesc;
		dlssSrc->GetDesc(&dlssSrcDesc);

		// Per-eye color sub-region
		D3D11_BOX dlssColorRegion = {};
		D3D11_BOX* dlssColorRegionPtr = nullptr;
		uint32_t dlssRenderW = dlssSrcDesc.Width;
		uint32_t dlssRenderH = dlssSrcDesc.Height;
		if (bounds) {
			dlssColorRegion.left = (uint32_t)(bounds->uMin * dlssSrcDesc.Width);
			dlssColorRegion.right = (uint32_t)(bounds->uMax * dlssSrcDesc.Width);
			if (bounds->vMin <= bounds->vMax) {
				dlssColorRegion.top = (uint32_t)(bounds->vMin * dlssSrcDesc.Height);
				dlssColorRegion.bottom = (uint32_t)(bounds->vMax * dlssSrcDesc.Height);
			} else {
				dlssColorRegion.top = (uint32_t)(bounds->vMax * dlssSrcDesc.Height);
				dlssColorRegion.bottom = (uint32_t)(bounds->vMin * dlssSrcDesc.Height);
			}
			dlssColorRegion.front = 0;
			dlssColorRegion.back = 1;
			dlssColorRegionPtr = &dlssColorRegion;
			dlssRenderW = dlssColorRegion.right - dlssColorRegion.left;
			dlssRenderH = dlssColorRegion.bottom - dlssColorRegion.top;
		}

		// MV + depth from SKSE bridge
		auto* dlssMVTex = bridgeResources.mvTexture;
		auto* dlssDepthTex = bridgeResources.depthTexture;
		if (dlssDepthTex && !ValidateBridgeTexture(dlssDepthTex, "Depth"))
			dlssDepthTex = nullptr;

		D3D11_TEXTURE2D_DESC dlssMVDesc;
		bool dlssBridgeOk = SafeGetTextureDesc(dlssMVTex, &dlssMVDesc);

		if (dlssBridgeOk) {
			// MV stereo-combined sub-region
			bool dlssMVStereo = (dlssMVDesc.Width >= dlssRenderW * 2 - 4);
			D3D11_BOX dlssMVRegion = {};
			if (dlssMVStereo) {
				uint32_t mvEyeW = dlssMVDesc.Width / 2;
				dlssMVRegion.left = (s_currentEyeIdx == 0) ? 0 : mvEyeW;
				dlssMVRegion.right = dlssMVRegion.left + mvEyeW;
			} else {
				dlssMVRegion.left = 0;
				dlssMVRegion.right = dlssMVDesc.Width;
			}
			dlssMVRegion.top = 0;
			dlssMVRegion.bottom = dlssMVDesc.Height;
			dlssMVRegion.front = 0;
			dlssMVRegion.back = 1;

			// Depth sub-region
			D3D11_BOX dlssDepthRegion = {};
			D3D11_BOX* dlssDepthRegionPtr = nullptr;
			if (dlssDepthTex) {
				D3D11_TEXTURE2D_DESC dlssDepthDesc;
				if (SafeGetTextureDesc(dlssDepthTex, &dlssDepthDesc)) {
					bool depthStereo = (dlssDepthDesc.Width >= dlssRenderW * 2 - 4);
					dlssDepthRegion.left = (depthStereo && s_currentEyeIdx == 1) ? dlssDepthDesc.Width / 2 : 0;
					dlssDepthRegion.right = dlssDepthRegion.left + (depthStereo ? dlssDepthDesc.Width / 2 : dlssDepthDesc.Width);
					dlssDepthRegion.top = 0;
					dlssDepthRegion.bottom = dlssDepthDesc.Height;
					dlssDepthRegion.front = 0;
					dlssDepthRegion.back = 1;
					dlssDepthRegionPtr = &dlssDepthRegion;
				} else {
					dlssDepthTex = nullptr;
				}
			}

			// ── Depth format conversion for DLSS ──
			// Skyrim's depth-stencil is R24G8_TYPELESS (D24_UNORM_S8_UINT).
			// CopySubresourceRegion to R32F silently fails. Extract via compute shader.
			if (dlssDepthTex) {
				D3D11_TEXTURE2D_DESC dlssDepthFmtDesc;
				if (SafeGetTextureDesc(dlssDepthTex, &dlssDepthFmtDesc)) {
					bool needsExtract = (dlssDepthFmtDesc.Format != DXGI_FORMAT_R32_FLOAT
					    && dlssDepthFmtDesc.Format != DXGI_FORMAT_D32_FLOAT
					    && dlssDepthFmtDesc.Format != DXGI_FORMAT_R32_TYPELESS);
					if (needsExtract) {
						if (EnsureDepthExtractResources(device, dlssDepthFmtDesc.Width, dlssDepthFmtDesc.Height)) {
							auto* depthSRV = GetOrCreateDepthSRV(device, dlssDepthTex,
							    dlssDepthFmtDesc.Format, dlssDepthFmtDesc.Width, dlssDepthFmtDesc.Height);
							if (depthSRV) {
								ExtractDepthToR32F(context, depthSRV, dlssDepthFmtDesc.Width, dlssDepthFmtDesc.Height);
								dlssDepthTex = s_depthR32F;
								{
									static bool s = false;
									if (!s) {
										s = true;
										OOVR_LOGF("DLSS DepthExtract: Converted depth fmt=%u → R32F (%ux%u)",
										    dlssDepthFmtDesc.Format, dlssDepthFmtDesc.Width, dlssDepthFmtDesc.Height);
									}
								}
							}
						}
					}
				}
			}

            const bool legacyDlssInputs=oovr_global_configuration.DlssLegacyInputDiagnostic()
                && !oovr_global_configuration.AFWEnabled();
            ID3D11Texture2D* dlssCameraMVTex=legacyDlssInputs
                ? BuildLegacyDlssMotion(device,context,dlssDepthTex,dlssMVTex,bridgeResources.mvSRV,
                    dlssRenderW,dlssRenderH,s_currentEyeIdx)
                : BuildTemporalMotion(device,context,dlssDepthTex,
                    dlssMVTex,bridgeResources.mvSRV,dlssRenderW,dlssRenderH,s_currentEyeIdx);

            // Reversible investigation of the foliage regression: restore only
            // the former low-resolution 5x5 nearest-depth motion selection.
            // Retain corrected native motion/jitter and the SDK's MVLowRes flag.
            // The AFW authoritative and generated-eye paths remain unchanged.
            const bool outputResolutionMotion=dlssCameraMVTex && !legacyDlssInputs
                && oovr_global_configuration.DlssOutputResolutionMotion()
                && !oovr_global_configuration.AFWEnabled() && !oovr_global_configuration.ASWEnabled();
            // Output-motion mode resolves directly from the undilated native
            // field inside DlssUpscaler, after per-eye depth cropping.
            if (dlssCameraMVTex && !legacyDlssInputs && !outputResolutionMotion && oovr_global_configuration.DlssMotionDilation()
                && !oovr_global_configuration.AFWEnabled()) {
                bool applied=false;
                const bool extendSky=oovr_global_configuration.DlssSkyMotionExtension();
                if (EnsureMVDilateResources(device,dlssRenderW,dlssRenderH,extendSky)) {
                    auto* mvSRV=GetOrCreateMVDilateMVSRV(device,dlssCameraMVTex);
                    auto* depthSRV=GetOrCreateMVDilateDepthSRV(device,dlssDepthTex);
                    if (mvSRV && depthSRV && DilateCameraMVs(context,mvSRV,depthSRV,
                        dlssRenderW,dlssRenderH,
                        dlssDepthRegionPtr?dlssDepthRegionPtr->left:0,
                        dlssDepthRegionPtr?dlssDepthRegionPtr->top:0,extendSky)) {
                        dlssCameraMVTex=s_mvDilateTex;
                        applied=true;
                    }
                }
                static int lastStatus[2]={-1,-1};
                const int status=int(applied)+2*int(extendSky);
                if(lastStatus[s_currentEyeIdx]!=status) {
                    OOVR_LOGF("DLSS motion dilation diagnostic: eye=%d applied=%d kernel=5x5 skyExtension=%d",
                        s_currentEyeIdx,int(applied),int(extendSky));
                    lastStatus[s_currentEyeIdx]=status;
                }
            }

            // Optional diagnostic bias, confined to this eye's depth domain.
            ID3D11Texture2D* dlssBiasMaskTex=nullptr;
            D3D11_BOX* dlssBiasMaskRegionPtr=nullptr;
            if (dlssDepthTex && (oovr_global_configuration.DlssBiasBase()>0
                || oovr_global_configuration.DlssBiasEdgeBoost()>0)
                && EnsureReactiveMaskResources(device,dlssRenderW,dlssRenderH)) {
                auto* depthSRV=GetOrCreateReactiveMaskDepthSRV(device,dlssDepthTex);
                if (depthSRV && GenerateReactiveMask(context,depthSRV,nullptr,
                    dlssRenderW,dlssRenderH,dlssRenderW,dlssRenderH,
                    dlssDepthRegionPtr?dlssDepthRegionPtr->left:0,
                    dlssDepthRegionPtr?dlssDepthRegionPtr->top:0,
                    oovr_global_configuration.DlssBiasBase(),
                    oovr_global_configuration.DlssBiasEdgeBoost(),.005f,30.f,0.f,
                    oovr_global_configuration.Fsr3ReactiveColorThreshold(),
                    oovr_global_configuration.Fsr3ReactiveColorScale(),
                    oovr_global_configuration.DlssBiasDepthFalloffStart(),
                    oovr_global_configuration.DlssBiasDepthFalloffEnd()))
                    dlssBiasMaskTex=s_reactiveMaskTex;
            }

			// Per-eye display resolution (same render-scale logic as FSR3)
			float dlssInvScale = 1.0f / std::max(0.33f, oovr_global_configuration.FsrRenderScale());
			uint32_t dlssDisplayW = std::min((uint32_t)(dlssRenderW * dlssInvScale), (uint32_t)createInfo.width);
			uint32_t dlssDisplayH = std::min((uint32_t)(dlssRenderH * dlssInvScale), (uint32_t)createInfo.height);

			// Frame delta time (left eye measurement, shared across stereo pair)
			static std::chrono::steady_clock::time_point s_dlssLastFrameTime;
			static float s_dlssFrameDeltaMs = 11.1f;
			{
				auto now = std::chrono::steady_clock::now();
				if (s_currentEyeIdx == 0) {
					if (s_dlssLastFrameTime.time_since_epoch().count() > 0) {
						auto delta = std::chrono::duration_cast<std::chrono::microseconds>(now - s_dlssLastFrameTime);
						s_dlssFrameDeltaMs = std::max(1.0f, std::min(100.0f, delta.count() / 1000.0f));
					}
					s_dlssLastFrameTime = now;
				}
			}

			// Build and dispatch
			DlssUpscaler::DispatchParams dlssParams = {};
			dlssParams.color = dlssSrc;
			dlssParams.colorSourceRegion = dlssColorRegionPtr;
			if (dlssCameraMVTex) {
				dlssParams.motionVectors = dlssCameraMVTex;
				dlssParams.mvSourceRegion = nullptr; // Camera MVs are already per-eye
				// Camera MVs are UV-space (0-1). DLSS InMVScale converts to pixel space.
				float dlssMvScale = oovr_global_configuration.DlssMvScale();
				dlssParams.mvScaleX = (float)dlssRenderW * dlssMvScale;
				dlssParams.mvScaleY = (float)dlssRenderH * dlssMvScale;
			} else {
				dlssParams.motionVectors = dlssMVTex;
				dlssParams.mvSourceRegion = dlssMVStereo ? &dlssMVRegion : nullptr;
				// Bridge MVs are also per-eye UV displacements (the camera-MV
				// shader compares them directly with UV camera flow). The config
				// value is a multiplier, not UV-to-pixel conversion by itself.
				float s = oovr_global_configuration.MotionVectorScale();
				dlssParams.mvScaleX = dlss_contract::UVToPixelScale(dlssRenderW, s);
				dlssParams.mvScaleY = dlss_contract::UVToPixelScale(dlssRenderH, s);
			}
			dlssParams.depth = dlssDepthTex;
			dlssParams.depthSourceRegion = dlssDepthRegionPtr;
			const bool legacySdkJitter=legacyDlssInputs && oovr_global_configuration.DlssLegacySdkJitter();
			dlssParams.jitterX = legacySdkJitter ? g_fsr3JitterX : s_fsr3RenderJitterX;
			dlssParams.jitterY = legacySdkJitter ? g_fsr3JitterY : s_fsr3RenderJitterY;
			dlssParams.motionVectorsJittered = !legacyDlssInputs && dlssCameraMVTex == nullptr;
			dlssParams.resolveMotionAtOutputResolution = outputResolutionMotion;
			dlssParams.outputMotionSkyExtension = outputResolutionMotion && oovr_global_configuration.DlssOutputMotionSkyExtension();
			dlssParams.outputMotionSkyRadius = oovr_global_configuration.DlssOutputMotionSkyRadius();
			// Keep AFW/ASW and existing full-eye capture contracts unchanged.
			dlssParams.foveation.enabled = oovr_global_configuration.DlssFoveated()
			    && !legacyDlssInputs && !oovr_global_configuration.AFWEnabled() && !oovr_global_configuration.ASWEnabled()
			    && !NativeTemporalCaptureRequested(context) && !(g_aswProvider && g_aswProvider->NativeCaptureArmed());
			dlssParams.foveation.centerScale = oovr_global_configuration.DlssFoveatedCenterScale();
			dlssParams.foveation.feather = oovr_global_configuration.DlssFoveatedFeather();
			dlssParams.foveation.horizontalScale = oovr_global_configuration.DlssFoveatedHorizontalScale();
            dlssParams.foveation.sharpCenter = oovr_global_configuration.DlssFoveatedSharpCenter();
            dlssParams.foveation.peripheralAA = oovr_global_configuration.DlssFoveatedPeripheralAA();
            dlssParams.foveation.peripheralTemporal = oovr_global_configuration.DlssFoveatedPeripheralTemporal();
			dlssParams.deltaTimeMs = AFWSingleEyeRenderActive()
			    ? s_dlssAFWFrameDeltaMs : s_dlssFrameDeltaMs;
			dlssParams.renderWidth = dlssRenderW;
			dlssParams.renderHeight = dlssRenderH;
			dlssParams.outputWidth = dlssDisplayW;
			dlssParams.outputHeight = dlssDisplayH;
			dlssParams.cameraNear = g_fsr3CameraNear;
			dlssParams.cameraFar = g_fsr3CameraFar;
			dlssParams.sharpness = oovr_global_configuration.DlssSharpness();
			dlssParams.biasMask = dlssBiasMaskTex;
			dlssParams.biasMaskSourceRegion = dlssBiasMaskRegionPtr;
			const uint8_t bridgeResetEyeBit =
			    static_cast<uint8_t>(1u << s_currentEyeIdx);
			dlssParams.reset = s_fsr3FirstDispatch
			    || (s_bridgeTemporalResetEyeMask & bridgeResetEyeBit) != 0
			    || (s_pBridge && (s_pBridge->isMainMenu || s_pBridge->isLoadingScreen
                    || (legacyDlssInputs && s_pBridge->isMenuOpen)));
			if(legacyDlssInputs) {
                static int previousReset[2]={-1,-1};
                if(previousReset[s_currentEyeIdx]!=int(dlssParams.reset)) {
                    OOVR_LOGF("DLSS legacy input diagnostic: eye=%d reset=%d menuOpen=%d motionReady=%d legacySdkJitter=%d removeMotionJitter=%d",
                        s_currentEyeIdx,int(dlssParams.reset),int(s_pBridge && s_pBridge->isMenuOpen),int(dlssCameraMVTex!=nullptr),int(legacySdkJitter),int(oovr_global_configuration.DlssLegacyRemoveMotionJitter()));
                    previousReset[s_currentEyeIdx]=int(dlssParams.reset);
                }
            }
			dlssParams.debugMode = 0;
			s_fsr3FirstDispatch = false;

            Microsoft::WRL::ComPtr<ID3D11Texture2D> peripheralPlayer,peripheralUI;
            if(dlssParams.foveation.enabled&&dlssParams.foveation.peripheralTemporal) {
                // Missing/partial/current-frame-mismatched coverage uses spatial
                // periphery; never keep collecting unprotected hand/UI history.
                dlssParams.peripheralExclusionsRequired=true;
                const bool uiReady=s_pBridge&&dlssColorRegionPtr&&dlssDepthRegionPtr&&
                    s_peripheralInputLayers.SubmitNative(context,s_pBridge->afwControlSequence,s_currentEyeIdx,
                        reinterpret_cast<uint64_t>(bridgeResources.depthTexture),dlssSrc,dlssColorRegion,
                        bounds&&bounds->vMin>bounds->vMax);
                if(uiReady) {
                    Microsoft::WRL::ComPtr<ID3D11Resource> resource;
                    s_peripheralInputLayers.UI()->GetResource(&resource);resource.As(&peripheralUI);
                }
                static afw_player::ResolvePlayerMaskV1 resolvePeripheralPlayer=nullptr;
                if(!resolvePeripheralPlayer)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))
                    resolvePeripheralPlayer=reinterpret_cast<afw_player::ResolvePlayerMaskV1>(GetProcAddress(module,afw_player::ExportName));
                bool playerReady=false;uint32_t playerStatus=0,playerFailures=0;
                if(uiReady&&resolvePeripheralPlayer&&s_afwMaskControlSequence==s_pBridge->afwControlSequence&&
                    (s_afwMaskNativeEyeBits&(1u<<s_currentEyeIdx))&&!s_afwPlayerScopeOnly) {
                    afw_player::RequestV1 request;request.sequence=s_pBridge->afwControlSequence;request.eye=s_currentEyeIdx;
                    request.mainDepthIdentity=reinterpret_cast<uint64_t>(bridgeResources.depthTexture);
                    request.finalDepth=dlssDepthTex;request.rect=dlssDepthRegion;
                    afw_player::ResultV1 result;const auto hr=resolvePeripheralPlayer(context,&request,&result);
                    playerStatus=uint32_t(result.status);playerFailures=result.failureFlags;
                    peripheralPlayer.Attach(result.mask);playerReady=hr==S_OK&&afw_player::Usable(request,result);
                }
                if(playerReady&&peripheralUI) {
                    dlssParams.peripheralExclusions={peripheralPlayer.Get(),peripheralUI.Get(),
                        dlssDepthRegion.left,dlssDepthRegion.top,dlssColorRegion.left,dlssColorRegion.top};
                }
                static int previousCoverage[2]{-1,-1};static const char* previousBoundary[2]{"",""};
                static uint32_t previousPlayerStatus[2]{},previousPlayerFailures[2]{};
                const int coverage=(uiReady?1:0)|(playerReady?2:0);const char* boundary=s_peripheralInputLayers.Failure();
                if(previousCoverage[s_currentEyeIdx]!=coverage||std::strcmp(previousBoundary[s_currentEyeIdx],boundary)||
                    previousPlayerStatus[s_currentEyeIdx]!=playerStatus||previousPlayerFailures[s_currentEyeIdx]!=playerFailures){
                    previousCoverage[s_currentEyeIdx]=coverage;previousBoundary[s_currentEyeIdx]=boundary;
                    previousPlayerStatus[s_currentEyeIdx]=playerStatus;previousPlayerFailures[s_currentEyeIdx]=playerFailures;
                    OOVR_LOGF("DLSS peripheral coverage: eye=%u UI=%d player=%d mode=%s boundary=%s playerStatus=%u playerFailures=%08X",
                        s_currentEyeIdx,int(uiReady),int(playerReady),coverage==3?"protected-temporal":"spatial-fallback",boundary,playerStatus,playerFailures);}
            }
			bool dlssOk = s_dlssUpscaler->Dispatch(s_currentEyeIdx, context, dlssParams);
            if(dlssParams.foveation.enabled&&dlssParams.foveation.peripheralTemporal) {
                static int previousActive[2]{-1,-1};
                const int active=dlssOk&&s_dlssUpscaler->LastPeripheralTemporalActive(s_currentEyeIdx);
                if(previousActive[s_currentEyeIdx]!=active){previousActive[s_currentEyeIdx]=active;
                    OOVR_LOGF("DLSS peripheral temporal: eye=%u active=%d",s_currentEyeIdx,active);}
            }
			{
				static int previousMotionMode[2]={-1,-1};
				static uint32_t previousSkyRadius[2]={};
				const int mode=outputResolutionMotion?(dlssParams.outputMotionSkyExtension?2:1):0;
				if(previousMotionMode[s_currentEyeIdx]!=mode || previousSkyRadius[s_currentEyeIdx]!=dlssParams.outputMotionSkyRadius) {
					OOVR_LOGF("DLSS output-motion diagnostic: eye=%d requested=%d active=%d resolveAndDispatchOK=%d kernel=%s skyRadius=%u",
					    s_currentEyeIdx,int(oovr_global_configuration.DlssOutputResolutionMotion()),mode,int(dlssOk),
					    mode==2?"3x3-output+sky":mode==1?"3x3-output":"existing-render-motion",dlssParams.outputMotionSkyRadius);
					previousMotionMode[s_currentEyeIdx]=mode;
					previousSkyRadius[s_currentEyeIdx]=dlssParams.outputMotionSkyRadius;
				}
			}
			if (dlssOk)
				s_bridgeTemporalResetEyeMask &= static_cast<uint8_t>(~bridgeResetEyeBit);

			// Ordinary stereo needs both eyes to transition together. Under AFW only
			// the authoritative eye is evaluated here; its partner uses warp DLSS.
			if (!AFWSingleEyeRenderActive()) {
				static bool s_dlssLeftEyeReady = false;
				if (s_currentEyeIdx == 0) {
					s_dlssLeftEyeReady = dlssOk;
				} else if (dlssOk && !s_dlssLeftEyeReady) {
					dlssOk = false; // Force right eye fallback if left eye failed
				}
			}
			s_dlssMainOutputFresh[s_currentEyeIdx] = dlssOk;

			if (dlssOk) {
				ID3D11Texture2D* dlssOutput = s_dlssUpscaler->GetOutputDX11(s_currentEyeIdx);
				CaptureNativeTemporal(context,s_currentEyeIdx,"dlss",dlssParams,dlssOutput,dlssMVTex,
				    dlssMVStereo?&dlssMVRegion:nullptr,dlssParams.biasMask,dlssParams.biasMaskSourceRegion,
				    outputResolutionMotion?(dlssParams.mvScaleX/dlssRenderW)*dlssDisplayW:dlssParams.mvScaleX,
				    outputResolutionMotion?(dlssParams.mvScaleY/dlssRenderH)*dlssDisplayH:dlssParams.mvScaleY,dlssParams.motionVectorsJittered,
				    s_dlssUpscaler->LastDispatchReset(s_currentEyeIdx),s_dlssUpscaler->LastFeatureFlags(s_currentEyeIdx),false,
				    s_dlssUpscaler->LastModel(s_currentEyeIdx),s_dlssUpscaler->LastResolvedMotionDX11());
				context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
				    0, 0, 0, dlssOutput, 0, nullptr);
				s_fsr3ViewportW = dlssDisplayW;
				s_fsr3ViewportH = dlssDisplayH;
				{
					static bool s = false;
					if (!s) {
						s = true;
						OOVR_LOGF("DLSS: First output %ux%u→%ux%u swapchain %ux%u",
						    dlssRenderW, dlssRenderH, dlssDisplayW, dlssDisplayH,
						    createInfo.width, createInfo.height);
					}
				}
			} else {
				// Dispatch failed — copy render-res content as fallback
				if (dlssColorRegionPtr) {
					context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
					    0, 0, 0, dlssSrc, 0, dlssColorRegionPtr);
				} else {
					D3D11_BOX srcBox = { 0, 0, 0, dlssRenderW, dlssRenderH, 1 };
					context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
					    0, 0, 0, dlssSrc, 0, &srcBox);
				}
				s_fsr3ViewportW = dlssRenderW;
				s_fsr3ViewportH = dlssRenderH;
			}
		} else {
			// Stale bridge texture — copy render-res content as fallback
			{
				static bool s = false;
				if (!s) {
					s = true;
					OOVR_LOG("DLSS: Stale bridge texture — fallback copy");
				}
			}
			if (dlssColorRegionPtr) {
				context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
				    0, 0, 0, dlssSrc, 0, dlssColorRegionPtr);
			} else {
				D3D11_BOX srcBox = { 0, 0, 0, dlssRenderW, dlssRenderH, 1 };
				context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
				    0, 0, 0, dlssSrc, 0, &srcBox);
			}
			s_fsr3ViewportW = dlssRenderW;
			s_fsr3ViewportH = dlssRenderH;
		}
	}
#endif
	else if (fsrReady && oovr_global_configuration.CasEnabled() && !isOverlay
	    && oovr_global_configuration.CasSharpness() > 0.0f
	    && !bounds && !swapchain_rtvs.empty()) {
		// ── CAS-only path: RCAS sharpening at native resolution (no upscaling) ──
		ID3D11Texture2D* casSrc = src;

		// Resolve MSAA first if needed
		if (srcDesc.SampleDesc.Count > 1 && !resolvedMSAATextures.empty()) {
			context->ResolveSubresource(resolvedMSAATextures[currentIndex], 0, src, 0, srcDesc.Format);
			casSrc = resolvedMSAATextures[currentIndex];
		}

		// ── DLAA pre-pass (before CAS): anti-alias at native resolution ──
		if (dlaaReady && oovr_global_configuration.DlaaEnabled() && dlaaIntermediate && dlaaOutput) {
			ID3D11ShaderResourceView* srcSRV = (casSrc == src) ? cachedSrcSRV : resolvedMSAA_SRVs[currentIndex];

			D3D11_MAPPED_SUBRESOURCE mapped;
			if (SUCCEEDED(context->Map(dlaa_cbuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
				float cbData[4] = { 1.0f / dlaaWidth, 1.0f / dlaaHeight, oovr_global_configuration.DlaaLambda(), oovr_global_configuration.DlaaEpsilon() };
				memcpy(mapped.pData, cbData, 16);
				context->Unmap(dlaa_cbuffer, 0);
			}

			D3D11_PRIMITIVE_TOPOLOGY prevTopo;
			context->IAGetPrimitiveTopology(&prevTopo);
			context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
			context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
			D3D11_VIEWPORT dv = {};
			dv.Width = (float)dlaaWidth;
			dv.Height = (float)dlaaHeight;
			dv.MaxDepth = 1.0f;
			context->RSSetViewports(1, &dv);
			D3D11_RECT dr = { 0, 0, (LONG)dlaaWidth, (LONG)dlaaHeight };
			context->RSSetScissorRects(1, &dr);

			context->OMSetRenderTargets(1, &dlaaIntermediateRTV, nullptr);
			context->PSSetShaderResources(0, 1, &srcSRV);
			context->VSSetShader(dlaa_vshader, nullptr, 0);
			context->PSSetShader(dlaa_pre_pshader, nullptr, 0);
			context->PSSetSamplers(0, 1, &dlaa_pointSampler);
			context->PSSetConstantBuffers(0, 1, &dlaa_cbuffer);
			context->Draw(4, 0);

			ID3D11RenderTargetView* nullRTV = nullptr;
			context->OMSetRenderTargets(1, &nullRTV, nullptr);

			context->OMSetRenderTargets(1, &dlaaOutputRTV, nullptr);
			ID3D11ShaderResourceView* srvs[2] = { srcSRV, dlaaIntermediateSRV };
			context->PSSetShaderResources(0, 2, srvs);
			context->PSSetShader(dlaa_main_pshader, nullptr, 0);
			context->Draw(4, 0);

			ID3D11ShaderResourceView* nullSRVs[2] = { nullptr, nullptr };
			context->PSSetShaderResources(0, 2, nullSRVs);
			context->OMSetRenderTargets(1, &nullRTV, nullptr);
			context->IASetPrimitiveTopology(prevTopo);

			casSrc = dlaaOutput;
		}

		// Use cached SRV: dlaaOutputSRV if DLAA ran, cachedSrcSRV for game tex, or pre-created MSAA SRV
		ID3D11ShaderResourceView* gameSRV;
		if (casSrc == dlaaOutput)
			gameSRV = dlaaOutputSRV;
		else if (casSrc == src)
			gameSRV = cachedSrcSRV;
		else
			gameSRV = resolvedMSAA_SRVs[currentIndex];

		UINT numViewPorts = 0;
		context->RSGetViewports(&numViewPorts, nullptr);
		D3D11_VIEWPORT savedViewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
		if (numViewPorts)
			context->RSGetViewports(&numViewPorts, savedViewports);

		UINT numScissors = 0;
		context->RSGetScissorRects(&numScissors, nullptr);
		D3D11_RECT savedScissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
		if (numScissors)
			context->RSGetScissorRects(&numScissors, savedScissors);

		ID3D11RasterizerState* savedRSState = nullptr;
		context->RSGetState(&savedRSState);
		context->RSSetState(nullptr);

		D3D11_PRIMITIVE_TOPOLOGY savedTopology;
		context->IAGetPrimitiveTopology(&savedTopology);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
		context->OMSetBlendState(nullptr, nullptr, 0xffffffff);

		D3D11_TEXTURE2D_DESC casSrcDesc;
		casSrc->GetDesc(&casSrcDesc);

		// Update constant buffer for RCAS-only pass (AMD FsrRcasCon)
		D3D11_MAPPED_SUBRESOURCE mapped;
		if (SUCCEEDED(context->Map(fsr_cbuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
			AU1* con = (AU1*)mapped.pData;
			memset(con, 0, 80); // Clear full buffer including VrsRadius
			float sharpLin = std::max(0.001f, std::min(1.0f, oovr_global_configuration.CasSharpness()));
			float stops = -log2f(sharpLin);
			FsrRcasCon(con, stops);
			context->Unmap(fsr_cbuffer, 0);
		}

		D3D11_VIEWPORT vp = {};
		vp.Width = (float)createInfo.width;
		vp.Height = (float)createInfo.height;
		vp.MaxDepth = 1.0f;
		context->RSSetViewports(1, &vp);

		D3D11_RECT scissorRect = { 0, 0, (LONG)createInfo.width, (LONG)createInfo.height };
		context->RSSetScissorRects(1, &scissorRect);

		// Single pass: game texture → RCAS → swapchain
		context->OMSetRenderTargets(1, &swapchain_rtvs[currentIndex], nullptr);
		context->PSSetShaderResources(0, 1, &gameSRV);
		context->VSSetShader(fsr_vshader, nullptr, 0);
		context->PSSetShader(cas_pshader, nullptr, 0);
		context->PSSetConstantBuffers(0, 1, &fsr_cbuffer);
		context->Draw(4, 0);

		ID3D11ShaderResourceView* nullSRV = nullptr;
		context->PSSetShaderResources(0, 1, &nullSRV);

		context->IASetPrimitiveTopology(savedTopology);

		if (numViewPorts)
			context->RSSetViewports(numViewPorts, savedViewports);
		if (numScissors)
			context->RSSetScissorRects(numScissors, savedScissors);
		context->RSSetState(savedRSState);
	} else if (dlaaReady && oovr_global_configuration.DlaaEnabled() && !isOverlay
	    && dlaaIntermediate && dlaaOutput && !bounds && !swapchain_rtvs.empty()) {
		// ── DLAA-only path (no FSR/CAS) ──
		ID3D11Texture2D* dlaaSrc = src;
		if (srcDesc.SampleDesc.Count > 1 && !resolvedMSAATextures.empty()) {
			context->ResolveSubresource(resolvedMSAATextures[currentIndex], 0, src, 0, srcDesc.Format);
			dlaaSrc = resolvedMSAATextures[currentIndex];
		}

		ID3D11ShaderResourceView* srcSRV = (dlaaSrc == src) ? cachedSrcSRV : resolvedMSAA_SRVs[currentIndex];

		D3D11_MAPPED_SUBRESOURCE mapped;
		if (SUCCEEDED(context->Map(dlaa_cbuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
			float cbData[4] = { 1.0f / dlaaWidth, 1.0f / dlaaHeight, 0, 0 };
			memcpy(mapped.pData, cbData, 16);
			context->Unmap(dlaa_cbuffer, 0);
		}

		UINT numViewPorts = 0;
		context->RSGetViewports(&numViewPorts, nullptr);
		D3D11_VIEWPORT savedVPs[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
		if (numViewPorts)
			context->RSGetViewports(&numViewPorts, savedVPs);
		UINT numScissors = 0;
		context->RSGetScissorRects(&numScissors, nullptr);
		D3D11_RECT savedSR[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
		if (numScissors)
			context->RSGetScissorRects(&numScissors, savedSR);
		ID3D11RasterizerState* savedRS = nullptr;
		context->RSGetState(&savedRS);
		context->RSSetState(nullptr);

		D3D11_PRIMITIVE_TOPOLOGY savedTopo;
		context->IAGetPrimitiveTopology(&savedTopo);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
		context->OMSetBlendState(nullptr, nullptr, 0xffffffff);

		D3D11_VIEWPORT dv = {};
		dv.Width = (float)dlaaWidth;
		dv.Height = (float)dlaaHeight;
		dv.MaxDepth = 1.0f;
		context->RSSetViewports(1, &dv);
		D3D11_RECT dr = { 0, 0, (LONG)dlaaWidth, (LONG)dlaaHeight };
		context->RSSetScissorRects(1, &dr);

		// Pass 1: PreFilter
		context->OMSetRenderTargets(1, &dlaaIntermediateRTV, nullptr);
		context->PSSetShaderResources(0, 1, &srcSRV);
		context->VSSetShader(dlaa_vshader, nullptr, 0);
		context->PSSetShader(dlaa_pre_pshader, nullptr, 0);
		context->PSSetSamplers(0, 1, &dlaa_pointSampler);
		context->PSSetConstantBuffers(0, 1, &dlaa_cbuffer);
		context->Draw(4, 0);

		ID3D11RenderTargetView* nullRTV = nullptr;
		context->OMSetRenderTargets(1, &nullRTV, nullptr);

		// Pass 2: Main AA → swapchain directly
		D3D11_VIEWPORT sv = {};
		sv.Width = (float)createInfo.width;
		sv.Height = (float)createInfo.height;
		sv.MaxDepth = 1.0f;
		context->RSSetViewports(1, &sv);
		D3D11_RECT sr = { 0, 0, (LONG)createInfo.width, (LONG)createInfo.height };
		context->RSSetScissorRects(1, &sr);

		context->OMSetRenderTargets(1, &swapchain_rtvs[currentIndex], nullptr);
		ID3D11ShaderResourceView* srvs[2] = { srcSRV, dlaaIntermediateSRV };
		context->PSSetShaderResources(0, 2, srvs);
		context->PSSetShader(dlaa_main_pshader, nullptr, 0);
		context->Draw(4, 0);

		ID3D11ShaderResourceView* nullSRVs[2] = { nullptr, nullptr };
		context->PSSetShaderResources(0, 2, nullSRVs);

		context->IASetPrimitiveTopology(savedTopo);
		if (numViewPorts)
			context->RSSetViewports(numViewPorts, savedVPs);
		if (numScissors)
			context->RSSetScissorRects(numScissors, savedSR);
		context->RSSetState(savedRS);
	} else {
		// ── Normal copy path (no FSR/CAS/DLAA) ──
		// Clear swapchain to black when it's larger than source (FSR configured but not yet active)
		// to avoid garbage pixels in the unused region during loading/transition
		if (bounds && !swapchain_rtvs.empty() && createInfo.width != srcDesc.Width) {
			float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			context->ClearRenderTargetView(swapchain_rtvs[currentIndex], black);
		}
		if (srcDesc.SampleDesc.Count > 1) {
			D3D11_TEXTURE2D_DESC resDesc = srcDesc;
			resDesc.SampleDesc.Count = 1;
			context->ResolveSubresource(resolvedMSAATextures[currentIndex], 0, src, 0, resDesc.Format);
			context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0, 0, 0, 0, resolvedMSAATextures[currentIndex], 0, &sourceRegion);
		} else {
			context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0, 0, 0, 0, src, 0, &sourceRegion);
		}
#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
		// When swapchain is display-res but content is render-res, set viewport to match
		// actual content size so PostSubmit doesn't stretch the small image across the full viewport
		if (createInfo.width != (sourceRegion.right - sourceRegion.left)) {
			s_fsr3ViewportW = sourceRegion.right - sourceRegion.left;
			s_fsr3ViewportH = sourceRegion.bottom - sourceRegion.top;
		}
#endif
	}

	// ── Unsharp Mask sharpening post-pass ──
	// Simple and effective: blur → subtract from original → add scaled difference.
	// casSharpness controls intensity (0 = off, 1 = strong, 2+ = extreme).
	if (oovr_global_configuration.CasEnabled() && !isOverlay
	    && oovr_global_configuration.CasSharpness() > 0.0f
	    && dlaaOutput && !swapchain_rtvs.empty()) {

		// Lazy-compile unsharp mask compute shader
		static ID3D11ComputeShader* s_unsharpCS = nullptr;
		static bool s_compileFailed = false;
		if (!s_unsharpCS && !s_compileFailed) {
			static const char hlsl[] = R"(
Texture2D<float4> Input : register(t0);  // SRGB SRV — reads return linear values
RWTexture2D<float4> Output : register(u0);  // UNORM UAV — must write SRGB-encoded
cbuffer CB : register(b0) { float strength; float3 _pad; };

// Linear → sRGB encoding (D3D11 UAVs don't support auto SRGB encode)
float3 LinearToSRGB(float3 c) {
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(abs(c), 1.0/2.4) - 0.055;
    return (c <= 0.0031308) ? lo : hi;
}

[numthreads(8, 8, 1)]
void CS(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    Output.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;

    float3 center = Input.Load(int3(id.xy, 0)).rgb;

    // Luma-weighted unsharp mask — sharpens luminance only (no color fringing)
    // 5-tap cross blur
    float3 blur = center;
    blur += Input.Load(int3(id.xy + int2(-1, 0), 0)).rgb;
    blur += Input.Load(int3(id.xy + int2( 1, 0), 0)).rgb;
    blur += Input.Load(int3(id.xy + int2( 0,-1), 0)).rgb;
    blur += Input.Load(int3(id.xy + int2( 0, 1), 0)).rgb;
    blur *= 0.2;

    // Sharpen in linear space
    float3 sharp = saturate(center + strength * (center - blur));

    Output[id.xy] = float4(LinearToSRGB(sharp), Input.Load(int3(id.xy, 0)).a);
}
)";
			ID3DBlob* blob = nullptr;
			ID3DBlob* errs = nullptr;
			HRESULT hr = D3DCompile(hlsl, sizeof(hlsl) - 1, "UnsharpMask", nullptr, nullptr,
			    "CS", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &errs);
			if (SUCCEEDED(hr) && blob) {
				device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(),
				    nullptr, &s_unsharpCS);
				blob->Release();
			} else {
				s_compileFailed = true;
				if (errs) { OOVR_LOGF("Unsharp CS compile failed: %s", (char*)errs->GetBufferPointer()); }
			}
			if (errs) errs->Release();

			// Also create a CB for the strength parameter
			if (s_unsharpCS) {
				OOVR_LOG("Unsharp mask shader compiled OK");
			}
		}

		static ID3D11Buffer* s_unsharpCB = nullptr;
		if (s_unsharpCS && !s_unsharpCB) {
			D3D11_BUFFER_DESC cbd = {};
			cbd.ByteWidth = 16;
			cbd.Usage = D3D11_USAGE_DYNAMIC;
			cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			device->CreateBuffer(&cbd, nullptr, &s_unsharpCB);
		}

		if (s_unsharpCS && s_unsharpCB) {
			uint32_t sharpW = s_fsr3ViewportW > 0 ? s_fsr3ViewportW : createInfo.width;
			uint32_t sharpH = s_fsr3ViewportH > 0 ? s_fsr3ViewportH : createInfo.height;

			// Copy swapchain → staging
			D3D11_BOX box = { 0, 0, 0, sharpW, sharpH, 1 };
			context->CopySubresourceRegion(dlaaOutput, 0, 0, 0, 0,
			    imagesHandles[currentIndex].texture, 0, &box);

			// Update strength CB
			D3D11_MAPPED_SUBRESOURCE mapped;
			if (SUCCEEDED(context->Map(s_unsharpCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
				float* cb = (float*)mapped.pData;
				cb[0] = oovr_global_configuration.CasSharpness();
				cb[1] = cb[2] = cb[3] = 0;
				context->Unmap(s_unsharpCB, 0);
			}

			// Write to dlaaOutput itself as both input AND output — wait, can't do that.
			// Instead: read from dlaaOutput (staging copy of swapchain), write to
			// dlaaIntermediate (separate texture), then copy intermediate → swapchain.
			ID3D11UnorderedAccessView* sharpUAV = nullptr;
			{
				D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
				uavDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
				device->CreateUnorderedAccessView(dlaaIntermediate, &uavDesc, &sharpUAV);
			}

			if (sharpUAV) {
				ID3D11ComputeShader* oldCS = nullptr;
				context->CSGetShader(&oldCS, nullptr, nullptr);

				context->CSSetShader(s_unsharpCS, nullptr, 0);
				context->CSSetShaderResources(0, 1, &dlaaOutputSRV);
				context->CSSetUnorderedAccessViews(0, 1, &sharpUAV, nullptr);
				context->CSSetConstantBuffers(0, 1, &s_unsharpCB);
				context->Dispatch((sharpW + 7) / 8, (sharpH + 7) / 8, 1);

				// Unbind
				ID3D11ShaderResourceView* nullSRV = nullptr;
				ID3D11UnorderedAccessView* nullUAV = nullptr;
				context->CSSetShaderResources(0, 1, &nullSRV);
				context->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
				context->CSSetShader(oldCS, nullptr, 0);
				if (oldCS) oldCS->Release();

				// Copy sharpened result back to swapchain
				context->CopySubresourceRegion(imagesHandles[currentIndex].texture, 0,
				    0, 0, 0, dlaaIntermediate, 0, &box);
				context->Flush();
				sharpUAV->Release();
			}
		}
	}

	// Preserve ordinary copy/submission work in both comparison arms. Clearing
	// the partner is presentation only, explicitly outside the render interval.
	if(!isOverlay && oovr_global_configuration.AFWRenderIsolation() && afw_isolation::state.Blank(s_currentEyeIdx)) {
		const float black[4]={0,0,0,1};
		context->ClearRenderTargetView(swapchain_rtvs[currentIndex],black);
	}
    if(!isOverlay&&FinishedEyeEngineRequested()){
        OCBridgeResourceSnapshot traceResources;
        const auto& resources=ReuseOrAcquireBridgeResourceSnapshot(traceResources,true);
        const D3D11_BOX submittedBox{0,0,0,sourceRegion.right-sourceRegion.left,sourceRegion.bottom-sourceRegion.top,1};
        TraceSubmittedStage(afw_submitted_color::Stage::XR,device,context,s_currentEyeIdx,
            imagesHandles[currentIndex].texture,submittedBox,resources,static_cast<DXGI_FORMAT>(createInfo.format));
    }
	// Fill deliberately omitted pixels after every filter, in the acquired eye
	// itself. A newer gaze sample or unavailable overlay must not expose them.
	const auto blackout = ocu_effect_foveation::GetState().ReadBlackout();
	if (!isOverlay && blackout.Active()) {
		D3D11_VIEWPORT viewport{};
		viewport.Width = float(bounds && s_fsr3ViewportW > 0 ? s_fsr3ViewportW : createInfo.width);
		viewport.Height = float(bounds && s_fsr3ViewportH > 0 ? s_fsr3ViewportH : createInfo.height);
		viewport.MaxDepth = 1.f;
		// Match the physical row inversion above. Swapping OpenXR FOV angles
		// without flipping the copied texture leaves scene UV coordinates intact.
		if (!s_blackoutRenderer.Apply(context, swapchain_rtvs[currentIndex], blackout,
		        s_currentEyeIdx, viewport, copiedWithVerticalFlip)) {
			// This image already contains omissions. Hide it and render complete
			// frames thereafter if presentation resources fail unexpectedly.
			const float black[4] = {0.f, 0.f, 0.f, 1.f};
			Microsoft::WRL::ComPtr<ID3D11Predicate> predicate;
			BOOL predicateValue = FALSE;
			context->GetPredication(&predicate, &predicateValue);
			context->SetPredication(nullptr, FALSE);
			context->ClearRenderTargetView(swapchain_rtvs[currentIndex], black);
			context->SetPredication(predicate.Get(), predicateValue);
			s_blackoutPresentationFailed = true;
			OOVR_LOG("Foveation blackout presentation failed; image hidden and subsequent scene culling disabled");
		}
	}

	// UI bypasses reconstruction, sharpening and the scene's foveation blackout.
	// The viewport can be render-sized during a temporal warmup/failure; fit the
	// retained layer to that actual viewport rather than cropping menu corners.
	if (!isOverlay && s_menuLayerRenderer.HasLayer() && !menuRestoredInInput) {
		D3D11_VIEWPORT menuViewport{};
		menuViewport.Width = float(bounds && s_fsr3ViewportW ? s_fsr3ViewportW : createInfo.width);
		menuViewport.Height = float(bounds && s_fsr3ViewportH ? s_fsr3ViewportH : createInfo.height);
		menuViewport.MaxDepth = 1.f;
		if (!s_menuLayerRenderer.Composite(context, swapchain_rtvs[currentIndex], s_currentEyeIdx,
		        menuViewport, copiedWithVerticalFlip, menuEyeUV)) {
			s_menuLayerPresentationFailed = true;
			OOVR_LOG("Menu separation v1: output composition failed; subsequent frames retain native menu draws");
		}
	}

	// Release the swapchain - OpenXR will use the last-released image in a swapchain
	// No manual Flush() needed — xrReleaseSwapchainImage handles GPU synchronization internally.
    if(!isOverlay)OCUAFWFinishedFrameTimingV1(afw_finished_timing::Op::Upload,context,
        s_pBridge?s_pBridge->afwControlSequence:0,s_currentEyeIdx);
	XrSwapchainImageReleaseInfo releaseInfo{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
	OOVR_FAILED_XR_ABORT(xrReleaseSwapchainImage(chain, &releaseInfo));
}

void DX11Compositor::InvokeCubemap(const vr::Texture_t* textures)
{
	CheckCreateSwapChain(&textures[0], nullptr, true);

#ifdef OC_XR_PORT
	ID3D11Texture2D* tex = nullptr;
	ERR("TODO cubemap");
#else
	int currentIndex = 0;
	OOVR_FAILED_OVR_ABORT(ovr_GetTextureSwapChainCurrentIndex(OVSS, chain, &currentIndex));

	OOVR_FAILED_OVR_ABORT(ovr_GetTextureSwapChainBufferDX(OVSS, chain, currentIndex, IID_PPV_ARGS(&tex)));
#endif

	ID3D11Texture2D* faceSrc;

	// Front
	faceSrc = (ID3D11Texture2D*)textures[0].handle;
	context->CopySubresourceRegion(tex, 5, 0, 0, 0, faceSrc, 0, nullptr);

	// Back
	faceSrc = (ID3D11Texture2D*)textures[1].handle;
	context->CopySubresourceRegion(tex, 4, 0, 0, 0, faceSrc, 0, nullptr);

	// Left
	faceSrc = (ID3D11Texture2D*)textures[2].handle;
	context->CopySubresourceRegion(tex, 0, 0, 0, 0, faceSrc, 0, nullptr);

	// Right
	faceSrc = (ID3D11Texture2D*)textures[3].handle;
	context->CopySubresourceRegion(tex, 1, 0, 0, 0, faceSrc, 0, nullptr);

	// Top
	faceSrc = (ID3D11Texture2D*)textures[4].handle;
	context->CopySubresourceRegion(tex, 2, 0, 0, 0, faceSrc, 0, nullptr);

	// Bottom
	faceSrc = (ID3D11Texture2D*)textures[5].handle;
	context->CopySubresourceRegion(tex, 3, 0, 0, 0, faceSrc, 0, nullptr);

	tex->Release();
}

void DX11Compositor::Invoke(XruEye eye, const vr::Texture_t* texture, const vr::VRTextureBounds_t* ptrBounds,
    vr::EVRSubmitFlags submitFlags, XrCompositionLayerProjectionView& layer)
{
	// Capture is game-only. Seal the stereo layer before any submit-time draws.
	RDMRenderScope::SetDrawInterceptor(nullptr, nullptr);
	// All game-side effects must already be complete before the first Submit.
	// Prevent later compositor/overlay work from consuming an old active profile.
	ocu_effect_foveation::Clear();
	const vr::Texture_t* gameTexture = texture;
#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
	// Reset upscaler viewport crop — set by FSR3/DLSS dispatch if it runs this frame
	s_fsr3ViewportW = 0;
	s_fsr3ViewportH = 0;
#endif

	// VRS was bound at WaitGetPoses, before Skyrim rendered this frame. Clear it
	// before OCU's compositor/upscaler passes so coarse shading never touches UI,
	// motion/depth processing, or the OpenXR submission copy.
	if (s_vrsFrameArmed && s_vrsHookManager) {
		const auto shaders = ocu_vrs_guard::Counts();
		OOVR_LOG_LIMITEDF(5000, "VRS coverage guard v1 terrain-depth-guard-v1 frame: source=%s sceneBindings=%u coarseStateChanges=%u fullRateStateChanges=%u unclassifiedStateChanges=%u terrainDepthStateChanges=%u capturedShaders=(compatible=%llu protected=%llu unknown=%llu terrainDepth=%llu)",
		    s_vrsSceneScope.UsesDepth() ? "main-depth" : "submitted-color fallback", s_vrsSceneBindings,
		    s_vrsCoarseBindings, s_vrsProtectedBindings, s_vrsUnclassifiedBindings, s_vrsTerrainDepthBindings,
		    (unsigned long long)shaders.compatible, (unsigned long long)shaders.protectedShaders,
		    (unsigned long long)shaders.unclassified, (unsigned long long)shaders.rasterDepthTextureLoad);
		const auto alpha = s_vrsAlphaCoverageScope.Stats();
		OOVR_LOG_LIMITEDF(5000, "VRS cutout-material-guard-v1 frame: depthDraws=%u materials=%u protectedDraws=%u stateQueries=%u resets=%u unknownCommandLists=%u untrackedDepthDraws=%u ambiguousDraws=%u",
		    alpha.depthDraws, alpha.materials, alpha.protectedDraws, alpha.stateQueries, alpha.resets,
		    alpha.unknownCommandLists, alpha.untrackedDepthDraws, alpha.ambiguousDraws);
	}
	DisarmSceneVRS();
	if (vrsManager.IsAvailable())
		vrsManager.Disable();
	if (!oovr_global_configuration.VrsAnyEnabled()) {
		s_vrsPatternReady = false;
		s_vrsHasSmoothedGaze = false;
	}

	// Set current eye index for FSR radius matching (inner Invoke reads this)
	s_currentEyeIdx = (eye == XruEyeLeft) ? 0 : 1;
#ifdef OC_HAS_DLSS
	// A stale normal-DLSS output must never be mistaken for this submitted eye.
	s_dlssMainOutputFresh[s_currentEyeIdx] = false;
#endif
    LogRDMFrame(densityMaskManager, rdmDiagnosticSchedule.ConsumeReport());

#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
    if (!isOverlay) {
        s_fsr3MainOutputFresh[s_currentEyeIdx]=false;
        s_submittedRasterJitter[s_currentEyeIdx]=temporal_projection::Read(s_currentEyeIdx);
        D3D11_TEXTURE2D_DESC desc{};
        static_cast<ID3D11Texture2D*>(texture->handle)->GetDesc(&desc);
        D3D11_BOX region{};
        if (ResolveSubmittedTextureRegion(desc,ptrBounds,region)) {
            // Both SDKs consume raster displacement (verified by the accumulation test).
            s_fsr3RenderJitterX=s_submittedRasterJitter[s_currentEyeIdx].x*(region.right-region.left);
            s_fsr3RenderJitterY=s_submittedRasterJitter[s_currentEyeIdx].y*(region.bottom-region.top);
        }
    }
#endif
	// The render-target bridge is only consumed by the temporal upscalers and
	// space-warp paths.  The ordinary compositor must not pin seven bridge COM
	// resources twice per frame when all of those features are disabled.
	bool bridgeResourcesNeeded = oovr_global_configuration.ASWEnabled() ||
	    oovr_global_configuration.AFWEnabled() || oovr_global_configuration.AFWSourceCanvasTest() || NativeReferenceRequested() || RenderOnlyRequested() ||
	    g_aswProvider != nullptr || g_dapaProvider != nullptr ||
	    (g_spaceWarpProvider && g_spaceWarpProvider->IsReady());
#ifdef OC_HAS_FSR3
	bridgeResourcesNeeded = bridgeResourcesNeeded || Fsr3TemporalRequested();
#endif
#ifdef OC_HAS_DLSS
	bridgeResourcesNeeded = bridgeResourcesNeeded ||
	    (oovr_global_configuration.DlssEnabled());
#endif

	OCBridgeResourceSnapshot bridgeResources;
	const bool bridgeSnapshotValid = bridgeResourcesNeeded &&
	    AcquireBridgeResourceSnapshot(bridgeResources);
	ScopedBridgeResourceSnapshot bridgeResourceScope(&bridgeResources);
	const bool bridgeResourcesReady = bridgeSnapshotValid && bridgeResources.Ready();
#ifdef OC_HAS_DLSS
	// The ordinary DLSS block only sees the authoritative eye under AFW, so its
	// per-eye timer measures two generations. Measure the actual AFW generation
	// cadence here, where both submitted eyes still pass through every frame.
	if (AFWSingleEyeRenderActive() && s_currentEyeIdx == 0) {
		const auto now = std::chrono::steady_clock::now();
		if (s_dlssAFWLastFrameTime.time_since_epoch().count() > 0) {
			const auto delta = std::chrono::duration_cast<std::chrono::microseconds>(
			    now - s_dlssAFWLastFrameTime);
			s_dlssAFWFrameDeltaMs = std::clamp(
			    delta.count() / 1000.0f, 1.0f, 100.0f);
		}
		s_dlssAFWLastFrameTime = now;
	}
#endif
	#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
    if (!isOverlay && s_pBridge) {
        static int previousMenu[2]={-1,-1};
        const int menu=(s_pBridge->isMenuOpen?1:0)|(s_pBridge->isMainMenu?2:0)|(s_pBridge->isLoadingScreen?4:0);
        if (previousMenu[s_currentEyeIdx]!=menu)
            s_bridgeTemporalResetEyeMask|=static_cast<uint8_t>(1u<<s_currentEyeIdx);
        previousMenu[s_currentEyeIdx]=menu;
    }
#endif
    #if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
    if (!isOverlay && bridgeResourcesReady &&
        (Fsr3TemporalRequested() || oovr_global_configuration.DlssEnabled())) {
        const auto lens=ReadTemporalLens(s_currentEyeIdx);
        if (lens.nearZ>0 && lens.farZ>lens.nearZ) {
            g_fsr3CameraNear=lens.nearZ;g_fsr3CameraFar=lens.farZ;
        }
    }
#endif
    static uint64_t s_activeBridgeGeneration = 0;
	if (bridgeSnapshotValid &&
	    bridgeResources.generation != 0 &&
	    bridgeResources.generation != s_activeBridgeGeneration) {
		s_activeBridgeGeneration = bridgeResources.generation;
#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
		// A recreated MV/depth set is a temporal discontinuity. Neither eye may
		// carry history or jitter bookkeeping across this generation boundary.
		s_fsr3FirstDispatch = true;
		s_temporalJitterSubmittedEyeMask = 0;
		s_bridgeTemporalResetEyeMask = 0x3u;
#endif
		if (g_aswProvider) {
			// Issue 2's stereo cache tracks successful eye copies. Invalidate its
			// in-progress pair so generations can never be mixed.
			g_aswProvider->InvalidateCachedFrame();
		}
		OOVR_LOGF(
		    "RT Bridge v3: generation=%llu status=%u MV=%ux%u depth=%ux%u "
		    "(temporal history reset)",
		    static_cast<unsigned long long>(bridgeResources.generation),
		    bridgeResources.status,
		    bridgeResources.mvWidth,
		    bridgeResources.mvHeight,
		    bridgeResources.depthWidth,
		    bridgeResources.depthHeight);
	}

#ifdef OC_HAS_FSR3
	// Capture per-eye pose and FOV for camera MV computation (inner Invoke reads these)
	s_fsr3EyePose[s_currentEyeIdx] = layer.pose;
	s_fsr3EyeFov[s_currentEyeIdx] = layer.fov;
#endif

#ifdef OC_HAS_FSR3
	// ── FSR 3: lazy-init upscaler and update per-frame jitter ──
	if (Fsr3TemporalRequested()) {
		// Try to open the SKSE render target bridge (MV + depth)
		OpenRenderTargetBridge();

		// Lazy-init the FSR 3 upscaler (DX12 device + FidelityFX DLLs)
		if (!s_fsr3Upscaler && bridgeResourcesReady) {
			s_fsr3Upscaler = new Fsr3Upscaler();
			if (!s_fsr3Upscaler->Initialize(device)) {
				OOVR_LOG("FSR3: Initialization failed — falling back to FSR 1");
				delete s_fsr3Upscaler;
				s_fsr3Upscaler = nullptr;
			}
		}


		// Save jitter and camera FOV for the current submitted eye.
		// IMPORTANT: Do NOT compute next-frame jitter here — right eye's GetProjectionRaw
		// hasn't been called yet and would pick up the wrong (next) jitter value.
		if (s_fsr3Upscaler && s_fsr3Upscaler->IsReady()) {
			// No jitter on main menu / loading screen — spatial-only upscale (reset=true).
			// Also no jitter when motion vectors are OFF: the FSR3 temporal dispatch is gated
			// on MotionVectorsEnabled() (see the entry condition ~4595), so with MVs off it is
			// skipped and nothing resolves the sub-pixel jitter — the game would render jittered
			// frames that never get reconstructed, showing as shimmer/jitter while moving.
			if (!oovr_global_configuration.MotionVectorsEnabled()
			    || s_menuJitterPaused || (s_pBridge && (s_pBridge->isMainMenu || s_pBridge->isLoadingScreen))) {
				g_fsr3JitterEnabled = false;
				s_temporalJitterSubmittedEyeMask = 0;
			} else {
				// Save the jitter that was applied to THIS frame's rendering
				// (g_fsr3JitterX/Y advance after the previous complete stereo frame)
				// Applied jitter was captured before changing next-frame enable state.

#if FSR3_BYPASS_FOR_DIAG
				g_fsr3JitterEnabled = false; // No jitter when bypassing FSR3
#else
				g_fsr3JitterEnabled = true;
#endif

				// Capture vertical FOV from OpenXR view
				s_fsr3CameraFovY = fabsf(layer.fov.angleUp) + fabsf(layer.fov.angleDown);
			}
		}
	} else if (!oovr_global_configuration.DlssEnabled()) {
		// Only disable jitter if DLSS isn't handling it either
		g_fsr3JitterEnabled = false;
		s_temporalJitterSubmittedEyeMask = 0;
	}
#endif

#ifdef OC_HAS_DLSS
	// ── DLSS: save jitter and enable on left eye ──
	if (oovr_global_configuration.DlssEnabled()
	    && s_dlssUpscaler && s_dlssUpscaler->IsReady()) {
		if (s_menuJitterPaused || (s_pBridge && (s_pBridge->isMainMenu || s_pBridge->isLoadingScreen))) {
			g_fsr3JitterEnabled = false;
			s_temporalJitterSubmittedEyeMask = 0;
		} else {
			// Applied jitter was captured before changing next-frame enable state.

			g_fsr3JitterEnabled = true;
		}
	} else if (!oovr_global_configuration.FsrEnabled()
	    && !(s_dlssUpscaler && s_dlssUpscaler->IsReady())) {
		g_fsr3JitterEnabled = false;
		s_temporalJitterSubmittedEyeMask = 0;
	}

	// ── DLSS 4: lazy-init upscaler ──
	// DLSS is mutually exclusive with FSR3 — only one activates at a time.
	if (oovr_global_configuration.DlssEnabled()) {
		static bool s_dlssInitFailed = false; // Prevent retrying every frame (~300ms per attempt)
		OpenRenderTargetBridge();
		if (!s_dlssUpscaler && !s_dlssInitFailed && bridgeResourcesReady) {
			s_dlssUpscaler = new DlssUpscaler();
			if (!s_dlssUpscaler->Initialize(device)) {
				OOVR_LOG("DLSS: Initialization failed — falling back to FSR 1. Check log for details.");
				delete s_dlssUpscaler;
				s_dlssUpscaler = nullptr;
				s_dlssInitFailed = true;
			}
		}
	}
#endif

	// Accepted AFW provider; upstream DAPA initializes independently below.
	// The bridge MV texture currently supplies the render dimensions even though
	// the first AFW shader only samples color and depth.
	if (oovr_global_configuration.AFWEnabled()) {
		OpenRenderTargetBridge();
		if (!g_aswProvider && bridgeResourcesReady) {
			// Get eye resolution — use display-res when upscaler is active so
			// ASW staging textures match the upscaled output resolution.
			auto* src = (ID3D11Texture2D*)texture->handle;
			D3D11_TEXTURE2D_DESC srcDesc;
			D3D11_BOX submittedRegion = {};
			if (SafeGetTextureDesc(src, &srcDesc)
			    && ResolveSubmittedTextureRegion(srcDesc, ptrBounds, submittedRegion)) {
				uint32_t renderEyeW = submittedRegion.right - submittedRegion.left;
				uint32_t renderEyeH = submittedRegion.bottom - submittedRegion.top;
				uint32_t aswEyeW = renderEyeW;
				uint32_t aswEyeH = renderEyeH;

				// If an upscaler is active, initialize ASW at display resolution
				float renderScale = Fsr3EffectiveRenderScale();
				bool upscalerActive = false;
				bool dlssEn = false;
				bool fsr3Temporal = false;
#ifdef OC_HAS_FSR3
				fsr3Temporal = Fsr3TemporalRequested();
				upscalerActive = upscalerActive || fsr3Temporal;
#endif
#ifdef OC_HAS_DLSS
				dlssEn = oovr_global_configuration.DlssEnabled();
				upscalerActive = upscalerActive || (!fsr3Temporal && dlssEn
				    && s_dlssUpscaler && s_dlssUpscaler->IsReady()
				    && renderScale < 0.99f);
#endif
				OOVR_LOGF("ASW INIT_DIAG: renderScale=%.3f dlssEnabled=%d upscalerActive=%d render=%ux%u swapchain=%ux%u",
				    renderScale, dlssEn ? 1 : 0, upscalerActive ? 1 : 0,
				    renderEyeW, renderEyeH, (uint32_t)createInfo.width, (uint32_t)createInfo.height);
				if (upscalerActive) {
					float invScale = 1.0f / std::max(0.33f, renderScale);
					aswEyeW = (uint32_t)(renderEyeW * invScale);
					aswEyeH = (uint32_t)(renderEyeH * invScale);
					// Don't clamp to current swapchain — it may not be inflated yet
					// (swapchain inflation happens on first upscaler dispatch).
					OOVR_LOGF("ASW: Upscaler active — initializing at display-res %ux%u (render %ux%u, scale %.2f)",
					    aswEyeW, aswEyeH, renderEyeW, renderEyeH, renderScale);
				}

				// ASW selection is intentionally limited to OCU PC-side ASW:
				// default Alpha legacy, or the experimental shader when aswExperimentalMode=true.
				bool useMetaSpaceWarp = false;

				if (useMetaSpaceWarp) {
					// XR_FB_space_warp: runtime handles reprojection on headset
					g_spaceWarpProvider = new SpaceWarpProvider();
					if (!g_spaceWarpProvider->Initialize(aswEyeW, aswEyeH)) {
						OOVR_LOG("ASW: Meta space warp init failed — falling back to custom ASW");
						delete g_spaceWarpProvider;
						g_spaceWarpProvider = nullptr;
						useMetaSpaceWarp = false;
					} else {
						OOVR_LOG("ASW: Using Meta XR_FB_space_warp (runtime-side reprojection)");
					}
				}

				if (!useMetaSpaceWarp) {
					// Custom PC-side ASW
					// Upscaler ASW uses render-res warp plus registered upscale callbacks.
					// The ASW cache remains render-res; callbacks upscale injected frames.
					// DLSS and FSR3 each register their own callback below.
					uint32_t aswRenderW = renderEyeW, aswRenderH = renderEyeH;
					g_aswProvider = new ASWProvider();
					if (!g_aswProvider->Initialize(device, aswRenderW, aswRenderH, aswEyeW, aswEyeH)) {
						OOVR_LOG("ASW: Custom ASW initialization failed — disabling");
						delete g_aswProvider;
						g_aswProvider = nullptr;
					} else {
						OOVR_LOG("ASW: Using custom PC-side ASW");
#ifdef OC_HAS_DLSS
						// Register DLSS warp upscale callback when DLSS is active.
						// This makes SubmitWarpedOutput run DLSS spatial upscaling on
						// each eye's render-res warp output before copying to the output swapchain.
						if (!fsr3Temporal && dlssEn && s_dlssUpscaler && s_dlssUpscaler->IsReady()) {
							g_aswProvider->SetWarpUpscaleCallback(&DlssWarpUpscaleCallback);
							OOVR_LOG("ASW: DLSS warp upscale callback registered");
						}
#endif
#ifdef OC_HAS_FSR3
						if (fsr3Temporal && s_fsr3Upscaler && s_fsr3Upscaler->IsReady()) {
							g_aswProvider->SetWarpUpscaleCallback(&Fsr3WarpUpscaleCallback);
							OOVR_LOG("ASW: FSR3 warp upscale callback registered");
						}
#endif
					}
				}
			}
		}
	}

	// OCU ASW: lazy-init (needs bridge MV for texture dimensions + eye resolution)
	if (oovr_global_configuration.ASWEnabled() && !oovr_global_configuration.AFWEnabled()) {
		OpenRenderTargetBridge();
		if (!g_dapaProvider && bridgeResourcesReady) {
			// Start at the submitted eye size; CacheFrame adapts to later size changes.
			auto* src = (ID3D11Texture2D*)texture->handle;
			D3D11_TEXTURE2D_DESC srcDesc;
			D3D11_BOX submittedRegion = {};
			if (SafeGetTextureDesc(src, &srcDesc)
			    && ResolveSubmittedTextureRegion(srcDesc, ptrBounds, submittedRegion)) {
				uint32_t renderEyeW = submittedRegion.right - submittedRegion.left;
				uint32_t renderEyeH = submittedRegion.bottom - submittedRegion.top;
                g_dapaProvider = new DapaProvider();
                if (!g_dapaProvider->Initialize(device, renderEyeW, renderEyeH)) {
                    OOVR_LOG("DAPA: initialization failed — disabling");
                    delete g_dapaProvider;
                    g_dapaProvider = nullptr;
                } else {
                    OOVR_LOG("DAPA: Using PC-side depth/parallax reprojection");
                }
			}
		}
	}

	// Copy the texture across
    if(!isOverlay)ObserveRenderOnly(context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResources,bridgeResourcesReady);
    if(!isOverlay)ObserveNativeReference(context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResourcesReady);
    if(FinishedEyePresentRequested())
        CaptureSourceCanvas(device,context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResources,bridgeResourcesReady);
	Invoke(texture, ptrBounds);
    if(FinishedEyePresentRequested())RecordFinishedEyePresentation(context,static_cast<unsigned>(eye),bridgeResources);
    else CaptureSourceCanvas(device,context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResources,bridgeResourcesReady);

    // Identify the real native renderer for next frame's UI observation. The
    // companion's passive witness does not require AFW material readiness and
    // cannot grant eye skipping. No capture is armed by this call.
    if(!isOverlay&&NativePeripheralTemporalRequested()&&s_pBridge) {
        static afw_source_inputs::SubmitFn witness=nullptr;
        if(!witness)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))
            witness=reinterpret_cast<afw_source_inputs::SubmitFn>(GetProcAddress(module,afw_source_inputs::ExportName));
        afw_source_inputs::SubmitV1 submit;submit.context=context;submit.mainDepth=bridgeResources.depthTexture;
        submit.sequence=s_pBridge->afwControlSequence;
        submit.worldReady=bridgeResourcesReady&&s_pBridge->status==1&&!s_pBridge->isMainMenu&&!s_pBridge->isLoadingScreen;
        const HRESULT hr=witness?witness(&submit):E_NOINTERFACE;
        static HRESULT previous=E_PENDING;
        if(hr!=previous){previous=hr;OOVR_LOGF("DLSS peripheral UI observer: witness=%08X seq=%u world=%u",unsigned(hr),submit.sequence,submit.worldReady);}
    }

#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
    if (!isOverlay) s_previousRasterJitter[s_currentEyeIdx]=s_submittedRasterJitter[s_currentEyeIdx];
#endif
#ifdef OC_HAS_FSR3
    if (!isOverlay && s_fsr3Upscaler && !s_fsr3MainOutputFresh[s_currentEyeIdx])
        s_fsr3Upscaler->InvalidateHistory(s_currentEyeIdx);
#endif

#ifdef OC_HAS_DLSS
	// A displayed fallback has no matching NGX history update. Reset that eye
	// when temporal inputs resume, but NOT an AFW omission: its generated input
	// is evaluated later through this same handle and must retain the history.
	if (!isOverlay && s_dlssUpscaler && !s_dlssMainOutputFresh[s_currentEyeIdx]
	    && !AFWOmittedSubmitEye(s_currentEyeIdx)) {
		s_dlssUpscaler->InvalidateHistory(s_currentEyeIdx);
	}
	// The next authoritative render must produce motion relative to the previous
	// displayed AFW target, not relative to the last time this eye was rasterized.
	// Advance the normal DLSS camera transform on the omitted submission even
	// though no DLSS evaluation ran for it. Skyrim updates the RSS view-projection
	// matrix for both eyes before the compositor receives their textures.
	if (s_dlssUpscaler && s_dlssUpscaler->IsReady()
	    && AFWOmittedSubmitEye(s_currentEyeIdx)
	    && s_pBridge && s_pBridge->rssBasePtr) {
		const float* rssVPRM = reinterpret_cast<const float*>(
		    reinterpret_cast<const uint8_t*>(
		        static_cast<uintptr_t>(s_pBridge->rssBasePtr))
		    + 0x3E0 + s_currentEyeIdx * 0x250 + 0x130);
		memcpy(s_prevVP[s_currentEyeIdx], rssVPRM,
		    sizeof(s_prevVP[s_currentEyeIdx]));
		s_hasPrevVP[s_currentEyeIdx] = true;
	}
#endif

	// External render-scale mismatch (e.g. Community Shaders VR render scale):
	// set in the ASW cache block below when the game's submitted eye size stops
	// matching the MV render target eye size. Legacy (parallax-only) ASW handles
	// this ADAPTIVELY — CacheFrame resizes its color path to the submitted size
	// and samples depth by UV — so it keeps running. Only the experimental mode
	// (whose MV-correction paths assume matched resolutions) is paused.
	static bool s_aswExternalScaleMismatch = false;

	// OCU ASW: pause warping during loading screens and the main menu
	// (prevents warping stale pre-loading/logo content into a double projection).
	if (g_aswProvider && s_pBridge) {
		g_aswProvider->SetPaused(s_pBridge->isLoadingScreen != 0 || s_pBridge->isMainMenu != 0
		    || (s_aswExternalScaleMismatch && oovr_global_configuration.ASWEnabled()
		        && oovr_global_configuration.aswExperimentalMode));
	}

	// OCU Meta Space Warp: submit MV + depth to runtime via XR_FB_space_warp.
	// Accumulate per-eye regions; submit both eyes when eye 1 arrives.
	layer.next = nullptr;
	if (g_spaceWarpProvider && g_spaceWarpProvider->IsReady()
	    && bridgeResourcesReady && bridgeResources.mvTexture
	    && !s_pBridge->isMainMenu && !s_pBridge->isLoadingScreen
	    && ValidateBridgeTexture(bridgeResources.mvTexture, "SpaceWarp-MV")) {

		static D3D11_BOX s_swMvRegions[2] = {};
		static D3D11_BOX s_swDepthRegions[2] = {};
		static uint64_t s_swGeneration = 0;
		static uint8_t s_swEyeMask = 0;
		static bool s_swDepthValid[2] = {};

		int eyeIdx = s_currentEyeIdx;
		if (s_swGeneration != bridgeResources.generation) {
			s_swGeneration = bridgeResources.generation;
			s_swEyeMask = 0;
			s_swDepthValid[0] = false;
			s_swDepthValid[1] = false;
		}
		if (eyeIdx == 0) {
			// A failed left-eye validation must not leave the previous stereo
			// pair's mask/depth state available to a later right eye.
			s_swEyeMask = 0;
			s_swDepthValid[0] = false;
			s_swDepthValid[1] = false;
		}
		auto* mvTex = bridgeResources.mvTexture;
		D3D11_TEXTURE2D_DESC mvDesc;
		if (SafeGetTextureDesc(mvTex, &mvDesc)) {
			uint32_t mvEyeW = mvDesc.Width / 2;

			s_swMvRegions[eyeIdx].left = eyeIdx * mvEyeW;
			s_swMvRegions[eyeIdx].right = s_swMvRegions[eyeIdx].left + mvEyeW;
			s_swMvRegions[eyeIdx].top = 0;
			s_swMvRegions[eyeIdx].bottom = mvDesc.Height;
			s_swMvRegions[eyeIdx].front = 0;
			s_swMvRegions[eyeIdx].back = 1;
			s_swEyeMask |= static_cast<uint8_t>(1u << eyeIdx);

			// Extract depth to R32F (same as custom ASW path)
			auto* depthTex = bridgeResources.depthTexture;
			if (depthTex && !ValidateBridgeTexture(depthTex, "SpaceWarp-Depth"))
				depthTex = nullptr;

			s_swDepthValid[eyeIdx] = false;
			if (depthTex) {
				D3D11_TEXTURE2D_DESC depthDesc;
				if (SafeGetTextureDesc(depthTex, &depthDesc)) {
					if (EnsureDepthExtractResources(device, depthDesc.Width, depthDesc.Height)) {
						auto* depthSRV = GetOrCreateDepthSRV(device, depthTex,
						    depthDesc.Format, depthDesc.Width, depthDesc.Height);
						if (depthSRV && ExtractDepthToR32F(context, depthSRV,
						        depthDesc.Width, depthDesc.Height)) {
							s_swDepthValid[eyeIdx] = true;
							uint32_t depthEyeW = depthDesc.Width / 2;
							s_swDepthRegions[eyeIdx].left = eyeIdx * depthEyeW;
							s_swDepthRegions[eyeIdx].right = s_swDepthRegions[eyeIdx].left + depthEyeW;
							s_swDepthRegions[eyeIdx].top = 0;
							s_swDepthRegions[eyeIdx].bottom = depthDesc.Height;
							s_swDepthRegions[eyeIdx].front = 0;
							s_swDepthRegions[eyeIdx].back = 1;
						}
					}
				}
			}

			// Submit both eyes when right eye arrives
			if (eyeIdx == 1 && s_swEyeMask == 0x3) {
				auto* depthForSubmit =
				    (s_swDepthValid[0] && s_swDepthValid[1]) ? s_depthR32F : nullptr;
				bool ok = g_spaceWarpProvider->SubmitFrame(context,
				    mvTex, s_swMvRegions,
				    depthForSubmit, s_swDepthRegions,
				    g_fsr3CameraNear, g_fsr3CameraFar);
				s_swEyeMask = 0;
				static int s_log = 0;
				if (s_log++ < 5)
					OOVR_LOGF("SpaceWarp: SubmitFrame result=%d near=%.2f far=%.1f",
					    ok ? 1 : 0, g_fsr3CameraNear, g_fsr3CameraFar);
			}
		}
	}

	// OCU ASW: poll for async shader compilation completion (non-blocking).
	// Must be outside the IsReady() gate — shaders compile in background while
	// IsReady() returns false. This check costs ~0 when not compiling.
	if (g_aswProvider && !g_aswProvider->IsReady())
		g_aswProvider->TryFinishShaderCompilation();

	// OCU ASW: cache frame data (color + MV + depth + pose) for warping
	// Skip caching during main menu / loading screen — MV and depth data are invalid,
	// and warping menu content causes visual glitches on save load.
	if (g_aswProvider && g_aswProvider->IsReady()
	    && g_aswProvider->IsInjectionWanted() // auto-native: no injection → skip cache copies
	    && !afw_runtime::nativeBenchmarkOverride.load(std::memory_order_relaxed)
	    && bridgeResourcesReady && bridgeResources.mvTexture
	    && !s_pBridge->isMainMenu && !s_pBridge->isLoadingScreen
	    && ValidateBridgeTexture(bridgeResources.mvTexture, "ASW-MV")) {
		afw_runtime::Scope timing(afw_runtime::Cache);
		const bool aswExperimental = oovr_global_configuration.ASWEnabled()
		    && oovr_global_configuration.aswExperimentalMode;

		auto* mvTex = bridgeResources.mvTexture;
		auto* depthTex = bridgeResources.depthTexture;
		if (depthTex && !ValidateBridgeTexture(depthTex, "ASW-Depth"))
			depthTex = nullptr;

		D3D11_TEXTURE2D_DESC mvDesc;
		bool mvDescOk = SafeGetTextureDesc(mvTex, &mvDesc);

		// External render-scale guard: compare the game's submitted eye width
		// against the MV render target eye width. Normally identical (both are
		// the game's render resolution). A mod like Community Shaders VR render
		// scale renders reduced-res and upscales at submit, so the submitted
		// frame is display-res while MV/depth stay render-res — ASW would warp
		// with mis-scaled motion data. Pause synthetic frames and skip caching
		// until the sizes agree again (the SKSE bridge re-captures recreated
		// render targets within ~1s).
		if (mvDescOk) {
			D3D11_TEXTURE2D_DESC gameDesc;
			D3D11_BOX submittedRegion = {};
			if (SafeGetTextureDesc((ID3D11Texture2D*)texture->handle, &gameDesc)
			    && ResolveSubmittedTextureRegion(gameDesc, ptrBounds, submittedRegion)) {
				uint32_t gameEyeW = submittedRegion.right - submittedRegion.left;
				uint32_t mvEyeWChk = mvDesc.Width / 2;
				bool mismatch = (mvEyeWChk + 16 < gameEyeW) || (gameEyeW + 16 < mvEyeWChk);
				if (mismatch != s_aswExternalScaleMismatch) {
					s_aswExternalScaleMismatch = mismatch;
					OOVR_LOGF("ASW: external render-scale %s (game eye %u px, MV eye %u px)%s",
					    mismatch ? "MISMATCH detected" : "mismatch cleared", gameEyeW, mvEyeWChk,
					    mismatch
					        ? (aswExperimental ? " — experimental ASW paused" : " — adaptive mixed-res warp")
					        : " — normal path");
				}
			}
		}

		// Legacy parallax ASW proceeds with mixed resolutions (adaptive cache);
		// only experimental mode skips caching while mismatched.
		if (mvDescOk && !(s_aswExternalScaleMismatch && aswExperimental)) {
			uint32_t mvEyeW = mvDesc.Width / 2;
			int eyeIdx = s_currentEyeIdx;

			// Build per-eye MV region (bridge texture is stereo-combined)
			D3D11_BOX mvRegion = {};
			mvRegion.left = eyeIdx * mvEyeW;
			mvRegion.right = mvRegion.left + mvEyeW;
			mvRegion.top = 0;
			mvRegion.bottom = mvDesc.Height;
			mvRegion.front = 0;
			mvRegion.back = 1;
			ID3D11Texture2D* afwCameraMVTex = nullptr;
			D3D11_BOX afwCameraMVRegion = {};

			// Cache color for ASW. When DLSS is active, the warp upscale callback
			// handles upscaling render-res warp output to display-res.
			// When FSR3 is active, ASW is initialized at display-res (outputWidth)
			// and we cache FSR3's upscaled output directly.
			ID3D11Texture2D* colorSrc = (ID3D11Texture2D*)texture->handle;
			D3D11_TEXTURE2D_DESC colorDesc;
			D3D11_BOX colorRegion = {};
			const bool colorFlipV = ptrBounds && ptrBounds->vMin > ptrBounds->vMax;

#ifdef OC_HAS_FSR3
			// Warp-source selection, gated on motion vectors:
			//  - MV OFF: warp the FSR3 display-res output (crisp). No temporal MVs means
			//    no warp-of-warp, so caching the already-upscaled frame is safe and sharp.
			//  - MV ON: DON'T cache the upscaled output — fall through to the render-res game
			//    frame (colorSrc stays texture->handle) so ASW warps the pre-upscale image and
			//    the runtime upscales the warp. Softer, but it breaks the double-image
			//    (warp-of-warp) that only occurs when FSR3 temporal MVs are active.
			if (!g_aswProvider->HasWarpUpscaleCallback()
			    && !oovr_global_configuration.MotionVectorsEnabled()
			    && !colorFlipV
			    && s_fsr3Upscaler && s_fsr3Upscaler->IsReady()
			    && oovr_global_configuration.FsrEnabled()) {
				ID3D11Texture2D* fsr3Out = s_fsr3Upscaler->GetOutputDX11(eyeIdx);
				if (fsr3Out) {
					colorSrc = fsr3Out;
					if (SafeGetTextureDesc(colorSrc, &colorDesc)) {
						colorRegion = { 0, 0, 0, colorDesc.Width, colorDesc.Height, 1 };
					}
				}
			}
#endif
			if (colorRegion.right == 0 && SafeGetTextureDesc(colorSrc, &colorDesc)) {
				ResolveSubmittedTextureRegion(colorDesc, ptrBounds, colorRegion);
			}

			// Extract bridge depth (R24G8_TYPELESS) to R32F via compute shader.
			// CopySubresourceRegion silently produces zeros for depth-stencil textures
			// due to GPU-internal depth compression. SRV read via CS works correctly.
			// AFW render suppression needs rasterizer hooks independently of the
			// experimental ASW first-person depth path.
			if (oovr_global_configuration.AFWEnabled()
			    && oovr_global_configuration.AFWRenderSkip()) {
				InstallAFWRasterHooks(device);
				// Reuse experimental ASW's output-merger target tracking so suppression
				// is scoped to the live kMAIN depth target and restored on every exit.
				InstallFPDepthHook(device);
			}

			// Experimental ASW paths use first-person depth hooks and extra mask data.
			// Default legacy ASW intentionally avoids these hooks to match Alpha-X-1.0.0.
			if (aswExperimental) {
				InstallFPDepthHook(device);
				InstallFinishAccumHook();
				// InstallOMSetDSSHook(); // Disabled — MinHook on Draw* broke NVIDIA stencil. Using depth comparison instead.
			}

			ID3D11Texture2D* aswDepthSrc = nullptr;
			// Owned until both outputs have been copied into this eye's cache slot.
			Microsoft::WRL::ComPtr<ID3D11Texture2D> afwFusedDepth, afwFusedHandsMask;
			ID3D11Texture2D* afwFirstPersonMaskSrc = nullptr;
			D3D11_BOX depthRegion = {};
			if (depthTex) {
				D3D11_TEXTURE2D_DESC depthDesc;
				if (SafeGetTextureDesc(depthTex, &depthDesc)) {
					if (EnsureDepthExtractResources(device, depthDesc.Width, depthDesc.Height)) {
						uint32_t depthEyeW = depthDesc.Width / 2;
						depthRegion.left = eyeIdx * depthEyeW;
						depthRegion.right = depthRegion.left + depthEyeW;
						depthRegion.top = 0;
						depthRegion.bottom = depthDesc.Height;
						depthRegion.front = 0;
						depthRegion.back = 1;

						// Extract kPOST_ZPREPASS_COPY (world-only depth) to R32F, cache per-slot.
						// Must happen BEFORE main depth extraction (both use s_depthR32F).
						if (aswExperimental && s_pBridge->stencilCapturedThisFrame && s_pBridge->stencilCaptureTexture) {
							static ID3D11ShaderResourceView* s_zPrepassSRV = nullptr;
							static ID3D11Texture2D* s_zPrepassSRVTex = nullptr;
							auto* zPreTex = reinterpret_cast<ID3D11Texture2D*>(
							    static_cast<uintptr_t>(s_pBridge->stencilCaptureTexture));
							// Create SRV once (or recreate if texture changes)
							if (zPreTex != s_zPrepassSRVTex) {
								if (s_zPrepassSRV) { s_zPrepassSRV->Release(); s_zPrepassSRV = nullptr; }
								D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
								sd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
								sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
								sd.Texture2D.MipLevels = 1;
								HRESULT hr = device->CreateShaderResourceView(zPreTex, &sd, &s_zPrepassSRV);
								s_zPrepassSRVTex = SUCCEEDED(hr) ? zPreTex : nullptr;
								static int s_log = 0;
								if (s_log++ < 3)
									OOVR_LOGF("ASW: zPrepass SRV created: %s (tex=%p)",
										SUCCEEDED(hr) ? "OK" : "FAILED", zPreTex);
							}
							// Extract zPrepass to R32F for the legacy experimental path.
							// AFW's first-person identity cache below accepts only the
							// renderer's explicit R8_UINT geometry mask.
							if (s_zPrepassSRV && ExtractDepthToR32F(context, s_zPrepassSRV,
							        depthDesc.Width, depthDesc.Height)) {
								static int s_log2 = 0;
								if (s_log2++ < 3)
									OOVR_LOGF("ASW: zPrepass R32F extracted (eye=%d)", eyeIdx);
							}
						}

						// Hold the exact FP mask until CacheFrame has selected/published
						// this eye's generation slot. Copying before CacheFrame can put it
						// in the wrong ring entry or lose it during an adaptive resize.
						if (aswExperimental
						    && !oovr_global_configuration.AFWEnabled()
						    && s_pBridge->fpStencilInjectionActive
						    && s_pBridge->preFPDepthTexture) {
							afwFirstPersonMaskSrc = reinterpret_cast<ID3D11Texture2D*>(
							    static_cast<uintptr_t>(s_pBridge->preFPDepthTexture));
						}

						// Normal AFW consumers (camera field, player visibility, cache)
						// read only this eye's rectangle. Full-frame diagnostics and
						// experimental ASW keep the original complete extraction.
						const bool regionalDepth = oovr_global_configuration.AFWEnabled()
						    && !(depthDesc.Width & 1u) && mvDescOk
						    && mvEyeW == depthEyeW && mvDesc.Height == depthDesc.Height
						    && !aswExperimental && !oovr_global_configuration.ASWCaptureEnabled()
						    && !g_aswProvider->NativeCaptureArmed() && !s_materialOracleFrame
						    && !(s_menuBoundaryActive && s_menuBoundaryActive(s_pBridge->afwControlSequence))
						    && !OCUAFWDepthProvenanceActiveV1(context, s_pBridge->afwControlSequence);
						afw_runtime::Scope extraction(afw_runtime::DepthExtract);
						if (regionalDepth && s_nativeHandsVisible
						    && s_nativeMaterialSequence==s_pBridge->afwControlSequence
						    && ValidateAFWNativeHistoryDomain(context,s_pBridge->afwControlSequence,bridgeResources)) {
							static afw_native_hands::ExtractFn extractHandsDepth=nullptr;
							if(!extractHandsDepth)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))
								extractHandsDepth=reinterpret_cast<afw_native_hands::ExtractFn>(GetProcAddress(module,afw_native_hands::ExtractExportName));
							afw_native_hands::ExtractRequestV1 request;
							request.sequence=s_pBridge->afwControlSequence;request.eye=eyeIdx;
							request.mainDepthIdentity=reinterpret_cast<uint64_t>(depthTex);
							request.mainDepth=depthTex;request.rect=depthRegion;
							afw_native_hands::ExtractResultV1 result;
							const auto hr=extractHandsDepth?extractHandsDepth(context,&request,&result):S_FALSE;
							// Consume/release producer references even on a rejected result.
							afwFusedDepth.Attach(result.depth);afwFusedHandsMask.Attach(result.mask);
							if(hr==S_OK && afw_native_hands::Usable(request,result))aswDepthSrc=afwFusedDepth.Get();
							else {afwFusedDepth.Reset();afwFusedHandsMask.Reset();}
							static uint32_t fusedLogs[2]{};
							if(++fusedLogs[eyeIdx]<=2 || fusedLogs[eyeIdx]%600==0)
								OOVR_LOGF("AFW DepthHands V78 seq=%u eye=%d fused=%d hr=%08X precompiled=1",request.sequence,eyeIdx,aswDepthSrc?1:0,static_cast<unsigned>(hr));
						}
						auto* depthSRV = aswDepthSrc ? nullptr : GetOrCreateDepthSRV(device, depthTex,
						    depthDesc.Format, depthDesc.Width, depthDesc.Height);
						if (!aswDepthSrc && depthSRV && ExtractDepthToR32F(context, depthSRV,
						        depthDesc.Width, depthDesc.Height, regionalDepth ? &depthRegion : nullptr)) {
							aswDepthSrc = s_depthR32F;
							static uint32_t depthLogs[2]{};
							if (++depthLogs[eyeIdx] <= 2 || depthLogs[eyeIdx] % 600 == 0)
								OOVR_LOGF("AFW DepthExtract V71 eye=%d regional=%d pixels=%llu", eyeIdx, regionalDepth ? 1 : 0,
								    static_cast<unsigned long long>(regionalDepth ? depthEyeW : depthDesc.Width) * depthDesc.Height);
						}
					}
				}
			}

			// Pass FP depth-stencil texture pointer to experimental ASW paths only.
			if (aswExperimental && s_fpDepthCopy)
				g_aswProvider->SetFPDepthTex(s_fpDepthCopy);

			// Compute clipToClipNoLoco for this eye from RSS VP matrices.
			g_aswProvider->SetCaptureCamera(eyeIdx, nullptr, nullptr, nullptr);
			// MUST be done BEFORE CacheFrame — CacheFrame(eye=1) advances m_buildSlot,
			// so SetClipToClipNoLoco after CacheFrame would write to the wrong slot.
			if ((aswExperimental || oovr_global_configuration.AFWEnabled())
			    && s_pBridge->rssBasePtr) {
				static float s_aswPrevVP[2][16] = {};
				static bool s_aswHasPrevVP[2] = { false, false };

				const float* rssVPRM = reinterpret_cast<const float*>(
				    reinterpret_cast<const uint8_t*>(
				        static_cast<uintptr_t>(s_pBridge->rssBasePtr))
				    + 0x3E0 + eyeIdx * 0x250 + 0x130);
				float curVP[16];
				memcpy(curVP, rssVPRM, sizeof(curVP));
				g_aswProvider->SetCaptureCamera(eyeIdx, curVP,
				    s_aswHasPrevVP[eyeIdx] ? s_aswPrevVP[eyeIdx] : nullptr, nullptr);

				// RSS is camera-relative, so its VP delta contains stick/head rotation
				// but not actor translation. Measure the current generation's world-space
				// locomotion once on eye 0 and reuse it for eye 1, matching the proven
				// DLSS/FSR camera-MV path without depending on that path being enabled.
				if (oovr_global_configuration.AFWEnabled() && eyeIdx == 0) {
					s_afwLocoDx = s_afwLocoDy = s_afwLocoDz = 0.0f;
					if (s_pBridge->actorPosPtr) {
						const float* actorPos = reinterpret_cast<const float*>(
						    static_cast<uintptr_t>(s_pBridge->actorPosPtr));
						const float px = actorPos[0];
						const float py = actorPos[1];
						if (s_afwHasPrevActorPos) {
							const float dx = px - s_afwPrevActorPos[0];
							const float dy = py - s_afwPrevActorPos[1];
							const float dist2 = dx * dx + dy * dy;
							if (dist2 > 0.0001f && dist2 < 225.0f) {
								s_afwLocoDx = dx;
								s_afwLocoDy = dy;
							}
						}
						s_afwPrevActorPos[0] = px;
						s_afwPrevActorPos[1] = py;
						s_afwHasPrevActorPos = true;
					}
					if (s_pBridge->cameraPosPtr) {
						const float* cameraPos = reinterpret_cast<const float*>(
						    static_cast<uintptr_t>(s_pBridge->cameraPosPtr));
						const float cameraZ = cameraPos[2];
						if (s_afwHasPrevCamZ) {
							const float dz = cameraZ - s_afwPrevCamZ;
							if (fabsf(dz) < 50.0f)
								s_afwLocoDz = dz;
						}
						s_afwPrevCamZ = cameraZ;
						s_afwHasPrevCamZ = true;
					}
				}

				if (s_aswHasPrevVP[eyeIdx]) {
					const float captureOriginDelta[3] = { s_afwLocoDx, s_afwLocoDy, s_afwLocoDz };
					g_aswProvider->SetCaptureGeometry(eyeIdx,
					    reinterpret_cast<const float*>(reinterpret_cast<const uint8_t*>(
					        static_cast<uintptr_t>(s_pBridge->rssBasePtr)) + 0x3E0 + eyeIdx * 0x250 + 0x30),
					    reinterpret_cast<const float*>(static_cast<uintptr_t>(s_pBridge->actorPosPtr)),
					    reinterpret_cast<const float*>(static_cast<uintptr_t>(s_pBridge->cameraPosPtr)),
					    captureOriginDelta);
					// No-loco c2c: head rotation + head translation only
					float c2cNoLoco[16];
					if (ComputeClipToClip(curVP, s_aswPrevVP[eyeIdx], c2cNoLoco)) {
						g_aswProvider->SetClipToClipNoLoco(eyeIdx, c2cNoLoco);

						// The AFW yaw field must carry locomotion in the same per-pixel,
						// depth-aware projection. A flat pose translation is not equivalent
						// once yaw and translation occur together.
						float afwCameraC2C[16];
						memcpy(afwCameraC2C, c2cNoLoco, sizeof(afwCameraC2C));
						if (oovr_global_configuration.AFWEnabled()
						    && (s_afwLocoDx != 0.0f || s_afwLocoDy != 0.0f || s_afwLocoDz != 0.0f)) {
							float curVPWithAFWLoco[16];
							memcpy(curVPWithAFWLoco, curVP, sizeof(curVPWithAFWLoco));
							InjectLocoIntoVP(curVPWithAFWLoco,
							    s_afwLocoDx, s_afwLocoDy, s_afwLocoDz);
							ComputeClipToClip(curVPWithAFWLoco,
							    s_aswPrevVP[eyeIdx], afwCameraC2C);
						}

						// AFW needs a camera-first field that is independent of Skyrim's
						g_aswProvider->SetCaptureCamera(eyeIdx, nullptr, nullptr, afwCameraC2C);
						// raw geometry MVs. Generate the same RSS/depth current->previous
						// field used by the DLSS/FSR paths, then copy it into this cache
						// generation below. During alternating-eye reconstruction the
						// previous generation predicts the next step of a steady turn.
						// The omitted eye contributes current native hands/depth, but its
						// camera-MV texture is never temporal history: next frame uses
						// this frame's authoritative eye. Keep both camera matrices above.
						// Explicit native-oracle captures retain the complete input set.
						const bool omitCameraField = AFWOmittedSubmitEye(eyeIdx)
						    && !g_aswProvider->NativeCaptureArmed();
						if (oovr_global_configuration.AFWEnabled() && aswDepthSrc
						    && !omitCameraField
						    && EnsureCameraMVResources(device, mvEyeW, mvDesc.Height)) {
							auto* cmvDepthSRV = GetOrCreateCameraMVDepthSRV(device, aswDepthSrc);
							bool cameraGenerated=false;
							if(cmvDepthSRV) {
								afw_runtime::Scope cameraTiming(afw_runtime::CameraMotion);
								cameraGenerated=GenerateCameraMVs(context, cmvDepthSRV,
							        mvEyeW, mvDesc.Height, afwCameraC2C,
							        static_cast<int>(depthRegion.left),
							        static_cast<int>(depthRegion.top),
							        0.0f, 0.0f, 0.0f, 0.0f,
							        nullptr, 0, 0, false, false, eyeIdx);
							}
							if(cameraGenerated) {
								afwCameraMVTex = s_cameraMVTex;
								afwCameraMVRegion = {
									0, 0, 0, mvEyeW, mvDesc.Height, 1
								};
								static int s_afwCameraMVLog = 0;
								if (s_afwCameraMVLog++ < 6) {
									OOVR_LOGF("AFW: generated camera-first MV eye=%d %ux%u depthOffset=(%u,%u) loco=(%.4f,%.4f,%.4f)",
									    eyeIdx, mvEyeW, mvDesc.Height,
									    depthRegion.left, depthRegion.top,
									    s_afwLocoDx, s_afwLocoDy, s_afwLocoDz);
								}
							}
						}
					} else {
						g_aswProvider->SetClipToClipNoLoco(eyeIdx, nullptr);
					}

					// Full c2c WITH locomotion: inject actorPos delta into curVP
					// (same as camera MV code), giving depth-aware locomotion parallax.
					// Gated by fsr3LocoInjection (off by default — same double-count as FSR path).
					float curVPWithLoco[16];
					memcpy(curVPWithLoco, curVP, sizeof(curVPWithLoco));
					if (oovr_global_configuration.Fsr3LocoInjection()
					    && (s_cmvLocoDx != 0.0f || s_cmvLocoDy != 0.0f || s_cmvLocoDz != 0.0f)) {
						InjectLocoIntoVP(curVPWithLoco, s_cmvLocoDx, s_cmvLocoDy, s_cmvLocoDz);
					}
					float c2cWithLoco[16];
					if (ComputeClipToClip(curVPWithLoco, s_aswPrevVP[eyeIdx], c2cWithLoco)) {
						g_aswProvider->SetClipToClipWithLoco(eyeIdx, c2cWithLoco);
					}
				} else {
					g_aswProvider->SetClipToClipNoLoco(eyeIdx, nullptr);
				}
				memcpy(s_aswPrevVP[eyeIdx], curVP, sizeof(curVP));
				s_aswHasPrevVP[eyeIdx] = true;

				// Project VR controller positions to screen UV for ASW hand detection.
				// Controller positions from g_aimPoses are in OpenVR tracking space.
				// Compute position relative to head, rotate by inverse head orientation → view space,
				// then project via FOV tangents to screen UV.
				if (g_aswProvider->GetControllerValid(0) && g_aswProvider->GetControllerValid(1)) {
					XrPosef headPose = layer.pose;
					// Inverse head rotation (quaternion conjugate)
					XrQuaternionf qi = { -headPose.orientation.x, -headPose.orientation.y,
					    -headPose.orientation.z, headPose.orientation.w };
					float luv[2], ruv[2];
					bool bothValid = true;
					for (int h = 0; h < 2; h++) {
						const float* cp = g_aswProvider->GetControllerPos(h);
						float cx = cp[0], cy = cp[1], cz = cp[2];
						// Relative to head in tracking space
						float rx = cx - headPose.position.x;
						float ry = cy - headPose.position.y;
						float rz = cz - headPose.position.z;
						// Rotate by inverse head orientation → view space
						float qx = qi.x, qy = qi.y, qz = qi.z, qw = qi.w;
						float tx = 2.0f * (qy * rz - qz * ry);
						float ty = 2.0f * (qz * rx - qx * rz);
						float tz = 2.0f * (qx * ry - qy * rx);
						float vx = rx + qw * tx + (qy * tz - qz * ty);
						float vy = ry + qw * ty + (qz * tx - qx * tz);
						float vz = rz + qw * tz + (qx * ty - qy * tx);
						// OpenXR: -Z forward. Project to tangent angles.
						if (vz > -0.01f) { bothValid = false; break; }
						float tanX = vx / (-vz);
						float tanY = vy / (-vz); // +Y up in both OpenXR and FOV tangent space
						float fovL = tanf(layer.fov.angleLeft);
						float fovR = tanf(layer.fov.angleRight);
						float fovU = tanf(layer.fov.angleUp);
						float fovD = tanf(layer.fov.angleDown);
						float u = (tanX - fovL) / (fovR - fovL);
						float v = (tanY - fovU) / (fovD - fovU);
						if (h == 0) { luv[0] = u; luv[1] = v; }
						else { ruv[0] = u; ruv[1] = v; }
					}
					if (bothValid) {
						// Offset circles downward: controller tracking point is at the grip,
						// but rendered hands extend below (hand + wrist + forearm).
						float vOffset = 0.07f; // shift down in UV space
						luv[1] += vOffset;
						ruv[1] += vOffset;
						float handRadius = 0.18f; // UV units — covers hand + forearm
						g_aswProvider->SetSlotControllerUV(eyeIdx, luv, ruv, handRadius);
						static int s_ctrlLog = 0;
						if (s_ctrlLog++ < 5)
							OOVR_LOGF("CtrlUV: eye=%d L=(%.3f,%.3f) R=(%.3f,%.3f) r=%.3f",
							    eyeIdx, luv[0], luv[1], ruv[0], ruv[1], handRadius);
					}
				}
			}

			// Store NiCamera / FP replay state for experimental ASW paths only.
			if (aswExperimental && s_pBridge->cameraPosPtr) {
				const float* camPos = reinterpret_cast<const float*>(
				    static_cast<uintptr_t>(s_pBridge->cameraPosPtr));
				g_aswProvider->SetSlotCameraPosZ(camPos[2]);
				// Pass live pointer + view matrix so WarpFrame can read at warp time
				g_aswProvider->SetCameraPosPtr(s_pBridge->cameraPosPtr);
				if (s_pBridge->playerFirstPersonRootPtr)
					g_aswProvider->SetFirstPersonRootPtr(s_pBridge->playerFirstPersonRootPtr);
				if (s_pBridge->rssBasePtr) {
					g_aswProvider->SetRSSViewMatPtr(reinterpret_cast<const float*>(
					    reinterpret_cast<const uint8_t*>(
					        static_cast<uintptr_t>(s_pBridge->rssBasePtr))
					    + 0x3E0 + 1 * 0x250 + 0x30));
				}
				// FP draw replay data (heap-allocated in SKSE, same process)
				if (s_pBridge->fpReplayDataPtr) {
					g_aswProvider->SetFPReplayPtr(
					    reinterpret_cast<FPReplayData*>(
					        static_cast<uintptr_t>(s_pBridge->fpReplayDataPtr)));
				}
			}

			// Menu state — skip MV corrections when a menu is open
			g_aswProvider->SetMenuOpen(s_pBridge->isMenuOpen != 0);
			// Preserve the actual projection jitter of the native source. Reconstructed
			// AFW color retains this phase and warp DLSS consumes it later.
			g_aswProvider->SetSlotJitter(eyeIdx,
			    s_fsr3RenderJitterX, s_fsr3RenderJitterY);

			// Capture-only diagnostic: original submitted color + this exact extracted
			// main depth, paired with SKSE's player draw mask before any warp cache.
			// No reconstruction input or production bridge field is changed.
			// The opt-in final-color probe must see the omitted eye too, without
			// requesting a native world frame. Input rejects unselected sequences.
			const bool menuBoundaryDiagnostic = s_menuBoundaryActive && s_menuBoundarySubmit
			    && s_menuBoundaryActive(s_pBridge->afwControlSequence);
			const bool nativeHandsDiagnostic = s_nativeHandsVisible
			    && s_nativeMaterialSequence == s_pBridge->afwControlSequence
			    && s_materialOracleSubmit;
			if (oovr_global_configuration.AFWEnabled() && aswDepthSrc
			    && (eyeIdx == static_cast<int>(s_pBridge->afwRenderEye)
			        || nativeHandsDiagnostic || menuBoundaryDiagnostic
			        || (s_materialOracleFrame && s_materialOracleSequence==s_pBridge->afwControlSequence))) {
				static afw_capture::CaptureBodyPairV1 captureBodyPair = nullptr;
				static uint32_t retry = 0;
				if (!captureBodyPair && (retry++ % 180u) == 0) {
					if (auto module = GetModuleHandleW(L"OpenCompositeInput.dll")) {
						captureBodyPair = reinterpret_cast<afw_capture::CaptureBodyPairV1>(
						    GetProcAddress(module, afw_capture::ExportName));
						if (captureBodyPair) OOVR_LOG("AFW BodyPair: connected capture-only SKSE callback v1");
					}
				}
				if (captureBodyPair || nativeHandsDiagnostic || menuBoundaryDiagnostic || (s_materialOracleFrame && s_materialOracleSubmit)) {
					afw_capture::NativeFrameV1 frame;
					frame.sequence = s_pBridge->afwControlSequence;
					frame.eye = static_cast<uint32_t>(eyeIdx);
					frame.color = static_cast<ID3D11Texture2D*>(texture->handle);
					frame.depth = aswDepthSrc;
					frame.mainDepthIdentity = reinterpret_cast<uint64_t>(depthTex);
					frame.depthRect = depthRegion;
					frame.colorSpace = static_cast<uint32_t>(texture->eColorSpace);
					frame.flags = colorFlipV ? afw_capture::ColorFlipV : 0;
					if (g_fsr3JitterEnabled) {
						frame.flags |= afw_capture::OCJitterEnabled;
						frame.jitterX = s_fsr3RenderJitterX;
						frame.jitterY = s_fsr3RenderJitterY;
					}
					if (s_pBridge->rssBasePtr) {
						memcpy(frame.viewProjection, reinterpret_cast<const uint8_t*>(
						    static_cast<uintptr_t>(s_pBridge->rssBasePtr)) + 0x3E0 + eyeIdx * 0x250 + 0x130,
						    sizeof(frame.viewProjection));
						frame.flags |= afw_capture::ViewProjectionValid;
					}
					D3D11_TEXTURE2D_DESC nativeDesc{};
					if (SafeGetTextureDesc(frame.color, &nativeDesc)
					    && ResolveSubmittedTextureRegion(nativeDesc, ptrBounds, frame.colorRect)) {
						if (captureBodyPair && eyeIdx == static_cast<int>(s_pBridge->afwRenderEye)) captureBodyPair(context, &frame);
						if (nativeHandsDiagnostic || (s_materialOracleFrame && s_materialOracleSequence==frame.sequence && s_materialOracleSubmit))
							s_materialOracleSubmit(context,&frame);
						if (menuBoundaryDiagnostic) s_menuBoundarySubmit(context,&frame);
					}
				}
			}

			if (aswDepthSrc && OCUAFWDepthProvenanceActiveV1(context, s_pBridge->afwControlSequence)) {
				try {
					std::ostringstream facts;
					facts.precision(9);
					facts << "sequence=" << s_pBridge->afwControlSequence << "\nsubmit_eye=" << eyeIdx
					    << "\nworld_eye=" << s_pBridge->afwRenderEye
					    << "\nrender_skip=" << s_pBridge->afwRenderSkipEnabled
					    << "\nnative_hands=" << s_nativeHandsVisible
					    << "\nmain_depth_identity=" << reinterpret_cast<uint64_t>(depthTex)
					    << "\ncamera_near_scalar=" << g_fsr3CameraNear << "\ncamera_far_scalar=" << g_fsr3CameraFar
					    << "\nnot_native_world_goal=1\n";
					auto values = [&](const char* name, const float* data, unsigned count) {
						facts << name << "=";
						if (data) for (unsigned i=0; i<count; ++i) facts << (i ? "," : "") << data[i];
						else facts << "unavailable";
						facts << "\n";
					};
					if (s_pBridge->rssBasePtr) {
						const auto* camera = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(s_pBridge->rssBasePtr))
						    + 0x3E0 + eyeIdx * 0x250;
						values("rss_view", reinterpret_cast<const float*>(camera+0x30), 16);
						values("rss_view_projection", reinterpret_cast<const float*>(camera+0x130), 16);
					}
					values("actor_position", reinterpret_cast<const float*>(static_cast<uintptr_t>(s_pBridge->actorPosPtr)), 3);
					values("camera_position", reinterpret_cast<const float*>(static_cast<uintptr_t>(s_pBridge->cameraPosPtr)), 3);
					s_depthProvenanceCapture.FinalDepth(context, static_cast<unsigned>(eyeIdx), aswDepthSrc, facts.str());
				} catch (...) { /* Passive diagnostic failure cannot invalidate the real cache. */ }
			}

			bool uiPairValid=false;
			if(oovr_global_configuration.AFWEnabled() && s_uiLayers.Current(s_pBridge->afwControlSequence)) {
				D3D11_TEXTURE2D_DESC submittedDesc{};D3D11_BOX submittedRect{};
				auto* original=static_cast<ID3D11Texture2D*>(texture->handle);
				uiPairValid=SafeGetTextureDesc(original,&submittedDesc) && ResolveSubmittedTextureRegion(submittedDesc,ptrBounds,submittedRect)
				    && s_uiLayers.Submit(context,s_pBridge->afwControlSequence,eyeIdx,reinterpret_cast<uint64_t>(depthTex),original,submittedRect,colorFlipV);
			}
			afw_world::Lease worldSnapshot;
			if(s_uiHistoryMode && uiPairValid){
				worldSnapshot=s_uiLayers.WorldSnapshot();
				if(worldSnapshot){
					colorSrc=worldSnapshot->Color(eyeIdx);
					colorRegion.right-=colorRegion.left;colorRegion.left=0;
				}else colorSrc=s_uiLayers.World();
			}
			bool aswEyeCached = false;
			if (s_uiHistoryMode && !uiPairValid) {
				g_aswProvider->InvalidateCachedFrame();
			} else if (!aswDepthSrc) {
				g_aswProvider->InvalidateCachedFrame();
				static int s_aswNoDepthLog = 0;
				if (s_aswNoDepthLog++ < 5)
					OOVR_LOGF("ASW: skipping cache for eye %d because depth extraction is unavailable", eyeIdx);
			} else if (colorRegion.right <= colorRegion.left || colorRegion.bottom <= colorRegion.top) {
				static int s_aswBadColorRegionLog = 0;
				if (s_aswBadColorRegionLog++ < 5)
					OOVR_LOGF("ASW: skipping cache for eye %d because submitted texture bounds are invalid", eyeIdx);
			} else {
				afw_runtime::Scope cacheTextures(afw_runtime::CacheTextures);
				aswEyeCached = g_aswProvider->CacheFrame(eyeIdx, context,
				    colorSrc, &colorRegion,
				    colorFlipV,
				    mvTex, &mvRegion,
				    afwCameraMVTex,
				    afwCameraMVTex ? &afwCameraMVRegion : nullptr,
				    aswDepthSrc, &depthRegion,
				    layer.pose, layer.fov,
				    g_fsr3CameraNear, g_fsr3CameraFar,worldSnapshot,s_pBridge->afwControlSequence);
			}

			// Store predicted display time for this cache slot (for MV extrapolation timing).
			// After CacheFrame eye 1, buildSlot has advanced — use publishedSlot instead.
			if (s_nativeHandsVisible && !aswEyeCached) InvalidateAFWNativeHistoryFrame();
			if (aswEyeCached) {
				// Native-eye ownership only. The old pre-FP depth copy classified
				// almost every world pixel as player coverage; never use it for AFW.
				if (oovr_global_configuration.AFWEnabled()) {
					g_aswProvider->CachePreFPDepth(eyeIdx, context, nullptr, nullptr);
					if (s_afwMaskControlSequence == s_pBridge->afwControlSequence
					    && (s_afwMaskNativeEyeBits & (1u << eyeIdx))
					    && !s_afwPlayerScopeOnly) {
						static afw_player::ResolvePlayerMaskV1 resolvePlayer = nullptr;
						static uint32_t retryPlayer = 0;
						if (!resolvePlayer && (retryPlayer++ % 180u) == 0) {
							if (auto module = GetModuleHandleW(L"OpenCompositeInput.dll"))
								resolvePlayer = reinterpret_cast<afw_player::ResolvePlayerMaskV1>(
								    GetProcAddress(module, afw_player::ExportName));
							if (resolvePlayer) OOVR_LOG("AFW PlayerMask v1: connected semantic lighting coverage + final-depth resolve");
						}
						afw_player::RequestV1 request;
						request.sequence = s_pBridge->afwControlSequence;
						request.eye = static_cast<uint32_t>(eyeIdx);
						request.mainDepthIdentity = reinterpret_cast<uint64_t>(depthTex);
						request.finalDepth = aswDepthSrc;
						request.rect = depthRegion;
						afw_player::ResultV1 result;
						const HRESULT maskHR = resolvePlayer ? resolvePlayer(context, &request, &result) : E_NOINTERFACE;
						const bool usable = maskHR == S_OK && afw_player::Usable(request, result);
						if (usable)
							g_aswProvider->CachePreFPDepth(eyeIdx, context, result.mask, &depthRegion);
						// The export owns one reference; no producer texture escapes this call.
						if (result.mask) result.mask->Release();
						static uint32_t maskLogs = 0;
						static int previousStatus = -1;
						const int status = usable ? static_cast<int>(result.status) : -static_cast<int>(result.status)-1;
						if (maskLogs++ < 12 || (status != previousStatus && maskLogs < 120) || (maskLogs % 600) == 0)
							OOVR_LOGF("AFW PlayerMask v1: seq=%u eye=%d status=%u usable=%d hr=%08X draws=%u+%u unsupported=%u failures=%u",
							    request.sequence, eyeIdx, static_cast<unsigned>(result.status), usable, static_cast<unsigned>(maskHR),
							    result.strictDraws, result.prepassedDraws, result.unsupportedDraws, result.failureFlags);
						previousStatus = status;
					}
				}
				if (afwFirstPersonMaskSrc) {
					g_aswProvider->CachePreFPDepth(eyeIdx, context,
					    afwFirstPersonMaskSrc, &depthRegion);
					if (!oovr_global_configuration.AFWEnabled())
						s_pBridge->preFPDepthCaptured = 0;
					static int s_fpMaskLog = 0;
					if (s_fpMaskLog++ < 8)
						OOVR_LOGF("AFW: explicit FP mask consumed after eye cache (eye=%d)", eyeIdx);
				}
				// Native hands are the FINAL mask producer for this cache slot.
				// Never let the older geometry-mask route overwrite exact coverage.
				if(s_nativeHandsVisible && s_nativeMaterialSequence==s_pBridge->afwControlSequence){
					static afw_native_hands::ResolveFn resolveHands=nullptr;
					if(!resolveHands)if(auto module=GetModuleHandleW(L"OpenCompositeInput.dll"))
						resolveHands=reinterpret_cast<afw_native_hands::ResolveFn>(GetProcAddress(module,afw_native_hands::ExportName));
					afw_native_hands::RequestV1 request;request.sequence=s_pBridge->afwControlSequence;
					request.eye=eyeIdx;request.mainDepthIdentity=reinterpret_cast<uint64_t>(depthTex);
					request.finalDepth=aswDepthSrc;request.rect=depthRegion;
					afw_native_hands::ResultV1 result;
					const bool domainOK=ValidateAFWNativeHistoryDomain(context,request.sequence,bridgeResources);
					HRESULT hr=S_FALSE;
					if(domainOK && afwFusedDepth.Get()==aswDepthSrc && afwFusedHandsMask){
						// Publication/resize still occurs in CacheFrame first. Preserve
						// the final-mask ownership rule while avoiding a second resolve.
						result.sequence=request.sequence;result.eye=request.eye;result.mainDepthIdentity=request.mainDepthIdentity;
						result.mask=afwFusedHandsMask.Get();result.mask->AddRef();hr=S_OK;
					}else if(domainOK && resolveHands)hr=resolveHands(context,&request,&result);
					const bool ready=hr==S_OK&&afw_native_hands::Usable(request,result)&&
					    g_aswProvider->CacheNativeHands(eyeIdx,context,result.mask,&depthRegion);
					if(!ready)InvalidateAFWNativeHistoryFrame();
					if(result.mask)result.mask->Release();
					static uint64_t handResolveCount=0;
					if(++handResolveCount<=16||handResolveCount%600==0)
						OOVR_LOGF("AFW NativeHands v9: Submit seq=%u eye=%d ready=%d hr=%08X",request.sequence,eyeIdx,ready,static_cast<unsigned>(hr));
					static uint32_t policyLogs[2]{};
					if (++policyLogs[eyeIdx]<=4 || policyLogs[eyeIdx]%600==0)
						OOVR_LOGF("AFW PlayerMask V72 seq=%u eye=%d scopeOnly=%d nativeReady=%d legacyResolveAllowed=%d",
						    request.sequence,eyeIdx,s_afwPlayerScopeOnly?1:0,ready?1:0,s_afwPlayerScopeOnly?0:1);
				}
				// For eye 0: buildSlot hasn't advanced yet. For eye 1: just published.
				int dtSlot = (eyeIdx == 1)
				    ? g_aswProvider->GetPublishedSlot()
				    : g_aswProvider->GetBuildSlot();
				if (dtSlot >= 0)
					g_aswProvider->SetSlotDisplayTime(dtSlot, xr_gbl->nextPredictedFrameTime);
			}

			// Stick locomotion + yaw correction: compute once per real frame (right eye).
			//
			// Uses actorPosPtr (PlayerCharacter::data.location) for world position.
			// This moves only with stick locomotion/physics, NOT head tracking —
			// clean signal for ASW warp correction.
			// RSS view matrix translation is always zero (camera-relative rendering).
			//
			// Uses actorYawPtr (PlayerCharacter::data.angle.z) for stick yaw.
			// PlayerCamera::yaw is broken in Skyrim VR (stuck at 0).
			if (eyeIdx == 1 && s_pBridge->actorPosPtr) {
				static float s_prevActorPos[3] = {};
				static float s_prevActorYaw = 0.0f;
				static bool s_hasPrevActor = false;
				// Smoothed locomotion/yaw — exponential decay on release prevents
				// jarring snap when player releases thumbstick.
				static float s_smoothLocoX = 0.0f, s_smoothLocoY = 0.0f, s_smoothLocoZ = 0.0f;
				static float s_smoothYaw = 0.0f;
				static constexpr float kLocoDecay = 0.3f;  // Per-frame decay (0=instant, 1=no decay)
				static constexpr float kYawDecay = 0.3f;

				const float* actorPos = reinterpret_cast<const float*>(
				    static_cast<uintptr_t>(s_pBridge->actorPosPtr));
				float posX = actorPos[0], posY = actorPos[1], posZ = actorPos[2];

				// Vertical: use NiCamera Z instead of actorPos Z.
				// actorPos.z = character root (captures jumping/terrain but NOT camera bob).
				// NiCamera.z = actual camera position (captures bob + jumping + terrain).
				// This matches the FSR3/DLSS camera MV vertical injection.
				static float s_prevCamZ = 0.0f;
				static bool s_hasPrevCamZ = false;
				float camZ = posZ; // fallback to actorPos Z
				if (s_pBridge->cameraPosPtr) {
					const float* camPos = reinterpret_cast<const float*>(
					    static_cast<uintptr_t>(s_pBridge->cameraPosPtr));
					camZ = camPos[2];
				}

				if (s_hasPrevActor) {
					// World-space delta: horizontal from actorPos, vertical from NiCamera
					float dwx = posX - s_prevActorPos[0];
					float dwy = posY - s_prevActorPos[1];
					float dwz = s_hasPrevCamZ ? (camZ - s_prevCamZ) : (posZ - s_prevActorPos[2]);

					float dist2 = dwx * dwx + dwy * dwy + dwz * dwz;
					if (dist2 > 0.0001f && dist2 < 225.0f) { // dead zone + 15-unit teleport clamp
						// Transform world delta to current view space using RSS view matrix rotation.
						// RSS view matrix is at rssBase + 0x3E0 + eye*0x250 + 0x30.
						// Row-major, row-vector: v_view = v_world * R
						const float* vm = s_pBridge->rssBasePtr
						    ? reinterpret_cast<const float*>(
						          reinterpret_cast<const uint8_t*>(
						              static_cast<uintptr_t>(s_pBridge->rssBasePtr))
						          + 0x3E0 + 1 * 0x250 + 0x30)
						    : nullptr;
						if (vm) {
							float viewX = dwx * vm[0] + dwy * vm[4] + dwz * vm[8];
							float viewY = dwx * vm[1] + dwy * vm[5] + dwz * vm[9];
							float viewZ = dwx * vm[2] + dwy * vm[6] + dwz * vm[10];
							float viewMag2 = viewX * viewX + viewY * viewY + viewZ * viewZ;
							if (viewMag2 < 0.0225f) { // ~0.15 view-space units: suppress idle/physics drift
								viewX = 0.0f;
								viewY = 0.0f;
								viewZ = 0.0f;
							}
							// Active locomotion: use raw values (responsive)
							s_smoothLocoX = viewX;
							s_smoothLocoY = viewY;
							s_smoothLocoZ = viewZ;
							g_aswProvider->SetLocomotionTranslation(viewX, viewY, viewZ);
						}
					} else {
						// Dead zone or teleport: decay smoothly instead of snapping to zero
						s_smoothLocoX *= kLocoDecay;
						s_smoothLocoY *= kLocoDecay;
						s_smoothLocoZ *= kLocoDecay;
						// Zero out when decayed to negligible
						if (s_smoothLocoX * s_smoothLocoX + s_smoothLocoY * s_smoothLocoY +
						    s_smoothLocoZ * s_smoothLocoZ < 1e-8f) {
							s_smoothLocoX = s_smoothLocoY = s_smoothLocoZ = 0.0f;
						}
						g_aswProvider->SetLocomotionTranslation(s_smoothLocoX, s_smoothLocoY, s_smoothLocoZ);
					}

					// Yaw delta from actorYaw (PlayerCharacter::data.angle.z)
					float yaw = s_pBridge->actorYawPtr
					    ? *reinterpret_cast<const float*>(
					          static_cast<uintptr_t>(s_pBridge->actorYawPtr))
					    : 0.0f;
					float yawDelta = s_prevActorYaw - yaw;
					if (yawDelta > 3.14159f)
						yawDelta -= 6.28318f;
					if (yawDelta < -3.14159f)
						yawDelta += 6.28318f;
					if (fabsf(yawDelta) > 0.5f)
						yawDelta = 0.0f;

					// Read the configured turn-stick X directly from OpenXR. The
					// exported handle already follows swapThumbsticks, so this is
					// the physical left stick when the roles are swapped.
					float turnStickX = 0.0f;
					if (xr_rightStickX_action != XR_NULL_HANDLE && xr_session.get() != XR_NULL_HANDLE) {
						XrActionStateGetInfo info = { XR_TYPE_ACTION_STATE_GET_INFO };
						info.action = xr_rightStickX_action;
						XrActionStateFloat state = { XR_TYPE_ACTION_STATE_FLOAT };
						if (XR_SUCCEEDED(xrGetActionStateFloat(xr_session.get(), &info, &state)) && state.isActive)
							turnStickX = state.currentState;
					}

					// Use actorYaw delta for the actual rotation amount (warp correction),
					// but gate it on thumbstick deflection to avoid head-yaw contamination.
					// When stick is released, decay smoothly instead of snapping to zero.
					static constexpr float kStickDeadZone = 0.05f; // ~5% deflection
					bool stickActive = fabsf(turnStickX) > kStickDeadZone;
					if (stickActive) {
						// Active rotation: use raw yaw delta (responsive)
						s_smoothYaw = yawDelta;
					} else if (fabsf(yawDelta) > 0.001f && fabsf(s_smoothYaw) > 0.0001f) {
						// Stick released but game still rotating (momentum): use yaw delta
						// but decay toward zero to smooth the transition
						s_smoothYaw = yawDelta * kYawDecay + s_smoothYaw * (1.0f - kYawDecay);
					} else {
						// Fully stopped: decay residual
						s_smoothYaw *= kYawDecay;
						if (fabsf(s_smoothYaw) < 1e-5f)
							s_smoothYaw = 0.0f;
					}

					g_aswProvider->SetLocomotionYaw(s_smoothYaw, stickActive);
					s_prevActorYaw = yaw;

					// Vertical camera Z is now handled at warp time via live cameraPosPtr
					// reading (SetSlotCameraPosZ + SetCameraPosPtr set above).
				}

				s_prevActorPos[0] = posX;
				s_prevActorPos[1] = posY;
				s_prevActorPos[2] = posZ;
				s_prevCamZ = camZ;
				s_hasPrevCamZ = true;
				s_hasPrevActor = true;
			}
		} else {
			g_aswProvider->InvalidateCachedFrame();
		}
	} else if (g_aswProvider && g_aswProvider->IsReady()
	    && g_aswProvider->IsInjectionWanted()) {
		// Any skipped eye makes the single-buffer stereo pair unusable.
		g_aswProvider->InvalidateCachedFrame();
	}

	// UI color is not a world-depth surface. Suspend DAPA for every gameplay
	// menu as well as loading/main, including menus that do not pause simulation.
	if (g_dapaProvider)
		g_dapaProvider->SetPaused(OCBridge_DapaMenuPaused());

	// Reset optional per-view extension data before the current frame is assembled.


	// OCU ASW: cache frame data (color + MV + depth + pose) for warping
	// A menu pause invalidates the previous pair and forbids caching menu color.
	if (g_dapaProvider && g_dapaProvider->IsReady()
	    && g_dapaProvider->IsInjectionWanted() // auto-native: no injection → skip cache copies
	    && bridgeResourcesReady && bridgeResources.mvTexture
	    && !g_dapaProvider->IsPaused()
	    && ValidateBridgeTexture(bridgeResources.mvTexture, "ASW-MV")) {

		auto* mvTex = bridgeResources.mvTexture;
		auto* depthTex = bridgeResources.depthTexture;
		if (depthTex && !ValidateBridgeTexture(depthTex, "ASW-Depth"))
			depthTex = nullptr;

		D3D11_TEXTURE2D_DESC mvDesc;
		bool mvDescOk = SafeGetTextureDesc(mvTex, &mvDesc);

		if (mvDescOk) {
			uint32_t mvEyeW = mvDesc.Width / 2;
			int eyeIdx = s_currentEyeIdx;

			// Build per-eye MV region (bridge texture is stereo-combined)
			D3D11_BOX mvRegion = {};
			mvRegion.left = eyeIdx * mvEyeW;
			mvRegion.right = mvRegion.left + mvEyeW;
			mvRegion.top = 0;
			mvRegion.bottom = mvDesc.Height;
			mvRegion.front = 0;
			mvRegion.back = 1;

			ID3D11Texture2D* colorSrc = (ID3D11Texture2D*)texture->handle;
			D3D11_TEXTURE2D_DESC colorDesc;
			D3D11_BOX colorRegion = {};
			const bool colorFlipV = ptrBounds && ptrBounds->vMin > ptrBounds->vMax;

#ifdef OC_HAS_FSR3
			// Warp-source selection, gated on motion vectors:
			//  - MV OFF: warp the FSR3 display-res output (crisp). No temporal MVs means
			//    no warp-of-warp, so caching the already-upscaled frame is safe and sharp.
			//  - MV ON: DON'T cache the upscaled output — fall through to the render-res game
			//    frame (colorSrc stays texture->handle) so ASW warps the pre-upscale image and
			//    the runtime upscales the warp. Softer, but it breaks the double-image
			//    (warp-of-warp) that only occurs when FSR3 temporal MVs are active.
			if (!oovr_global_configuration.MotionVectorsEnabled()
			    && !colorFlipV
			    && s_fsr3Upscaler && s_fsr3Upscaler->IsReady()
			    && oovr_global_configuration.FsrEnabled()) {
				ID3D11Texture2D* fsr3Out = s_fsr3Upscaler->GetOutputDX11(eyeIdx);
				if (fsr3Out) {
					colorSrc = fsr3Out;
					if (SafeGetTextureDesc(colorSrc, &colorDesc)) {
						colorRegion = { 0, 0, 0, colorDesc.Width, colorDesc.Height, 1 };
					}
				}
			}
#endif
			if (colorRegion.right == 0 && SafeGetTextureDesc(colorSrc, &colorDesc)) {
				ResolveSubmittedTextureRegion(colorDesc, ptrBounds, colorRegion);
			}

			// Extract bridge depth (R24G8_TYPELESS) to R32F via compute shader.
			// CopySubresourceRegion silently produces zeros for depth-stencil textures
			// due to GPU-internal depth compression. SRV read via CS works correctly.
			ID3D11Texture2D* aswDepthSrc = nullptr;
			D3D11_BOX depthRegion = {};
			if (depthTex) {
				D3D11_TEXTURE2D_DESC depthDesc;
				if (SafeGetTextureDesc(depthTex, &depthDesc)) {
					if (EnsureDepthExtractResources(device, depthDesc.Width, depthDesc.Height)) {
						uint32_t depthEyeW = depthDesc.Width / 2;
						depthRegion.left = eyeIdx * depthEyeW;
						depthRegion.right = depthRegion.left + depthEyeW;
						depthRegion.top = 0;
						depthRegion.bottom = depthDesc.Height;
						depthRegion.front = 0;
						depthRegion.back = 1;

						// Extract main depth (overwrites s_depthR32F)
						auto* depthSRV = GetOrCreateDepthSRV(device, depthTex,
						    depthDesc.Format, depthDesc.Width, depthDesc.Height);
						if (depthSRV && ExtractDepthToR32F(context, depthSRV,
						        depthDesc.Width, depthDesc.Height)) {
							aswDepthSrc = s_depthR32F;
						}
					}
				}
			}

			bool aswEyeCached = false;
			if (!aswDepthSrc) {
				g_dapaProvider->InvalidateCachedFrame();
				static int s_aswNoDepthLog = 0;
				if (s_aswNoDepthLog++ < 5)
					OOVR_LOGF("ASW: skipping cache for eye %d because depth extraction is unavailable", eyeIdx);
			} else if (colorRegion.right <= colorRegion.left || colorRegion.bottom <= colorRegion.top) {
				g_dapaProvider->InvalidateCachedFrame();
				static int s_aswBadColorRegionLog = 0;
				if (s_aswBadColorRegionLog++ < 5)
					OOVR_LOGF("ASW: skipping cache for eye %d because submitted texture bounds are invalid", eyeIdx);
			} else {
				// Hold ownership before the first COM method and through the queued
				// copy. AddRef after reading an unprotected pointer is already too late.
				DapaMaskBridge::Access<OCRenderTargetBridge> mask(
				    s_pBridge.Get(), DapaMaskBridge::AccessMode::Read);
				const bool samePair = eyeIdx == 0 ||
				    (s_dapaMaskCacheFrame == mask.Frame() &&
				        s_dapaMaskCacheConflicts == mask.ConflictSerial());
				if (mask.Clean() && samePair) {
					aswEyeCached = g_dapaProvider->CacheFrame(eyeIdx, context,
					    colorSrc, &colorRegion,
					    colorFlipV,
					    mvTex, &mvRegion,
					    aswDepthSrc, &depthRegion,
					    layer.pose, layer.fov,
					    g_fsr3CameraNear, g_fsr3CameraFar,
					    reinterpret_cast<ID3D11Texture2D*>(mask.Texture()),
					    ocu_effect_foveation::GetState().ReadBlackout());
					// A missed owned draw while we held the lease poisons this pair.
					// Never turn a partially protected player into a synthetic frame.
					aswEyeCached = aswEyeCached && mask.Clean();
				}
				if (eyeIdx == 0) {
					s_dapaMaskCacheFrame = aswEyeCached ? mask.Frame() : 0;
					s_dapaMaskCacheConflicts = mask.ConflictSerial();
				}
				if (!aswEyeCached) {
					g_dapaProvider->InvalidateCachedFrame();
					if (!DapaMaskBridge::Supported(s_pBridge.Get())) {
						OOVR_LOG_LIMITEDF(5000, "DAPA mask handoff unavailable: protocol=%u; matching runtime and SKSE plugin required",
						    unsigned(s_pBridge->_padPreFP[0]));
					} else {
						OOVR_LOG_LIMITEDF(5000, "DAPA mask handoff: skipped incomplete eye=%d frame=%u; retrying next real frame",
						    eyeIdx, mask.Frame());
					}
				}
			}

			// Only BeginVRSGameFrame recycles the producer mask under its lease.
			// Geometry is per eye; actor position is sampled once per complete real pair.
			// Do not mix NiCamera Z with actor XY: it includes tracked HMD movement.
			if (aswEyeCached && s_pBridge->rssBasePtr) {
				const auto* rss = reinterpret_cast<const uint8_t*>(
				    static_cast<uintptr_t>(s_pBridge->rssBasePtr));
				const float* view = reinterpret_cast<const float*>(rss + 0x3E0 + eyeIdx * 0x250 + 0x30);
				const float* vp = reinterpret_cast<const float*>(rss + 0x3E0 + eyeIdx * 0x250 + 0x130);
				g_dapaProvider->SetMotionGeometry(eyeIdx, view, vp);
                DapaNativePlayerMotion::Camera camera{};
                const auto* cameraData=rss+0x3E0+eyeIdx*0x250;
                memcpy(camera.jittered,cameraData+0xB0,sizeof(camera.jittered));
                memcpy(camera.current,cameraData+0x130,sizeof(camera.current));
                memcpy(camera.previous,cameraData+0x170,sizeof(camera.previous));
                memcpy(camera.position,rss+0x3A4+eyeIdx*12,sizeof(camera.position));
                memcpy(camera.previousPosition,rss+0x3BC+eyeIdx*12,sizeof(camera.previousPosition));
                g_dapaProvider->SetNativePlayerCamera(eyeIdx,camera,s_dapaMaskCacheFrame,xr_gbl->nextPredictedFrameTime);
			}
			if (aswEyeCached && eyeIdx == 1 && g_dapaProvider->HasCachedFrame()) {
				if (s_pBridge->actorPosPtr) {
					const auto* pos = reinterpret_cast<const float*>(
					    static_cast<uintptr_t>(s_pBridge->actorPosPtr));
					float turn = 0;
					if (xr_rightStickX_action != XR_NULL_HANDLE && xr_session.get() != XR_NULL_HANDLE) {
						XrActionStateGetInfo info = {XR_TYPE_ACTION_STATE_GET_INFO};
						info.action = xr_rightStickX_action;
						XrActionStateFloat state = {XR_TYPE_ACTION_STATE_FLOAT};
						if (XR_SUCCEEDED(xrGetActionStateFloat(xr_session.get(), &info, &state)) && state.isActive)
							turn = state.currentState;
					}
					const float yaw = s_pBridge->actorYawPtr ? *reinterpret_cast<const float*>(
					    static_cast<uintptr_t>(s_pBridge->actorYawPtr)) : 0.0f;
					g_dapaProvider->SampleLocomotionYaw(s_pBridge->actorYawPtr ? xr_gbl->nextPredictedFrameTime : 0, yaw, std::abs(turn) > 0.05f);
					g_dapaProvider->SampleLocomotion(xr_gbl->nextPredictedFrameTime, {pos[0], pos[1], pos[2]});
				} else {
					g_dapaProvider->SampleLocomotionYaw(0, 0, false);
					g_dapaProvider->SampleLocomotion(0, {});
				}
			}
		} else {
			g_dapaProvider->InvalidateCachedFrame();
		}
	} else if (g_dapaProvider && g_dapaProvider->IsReady()
	    && g_dapaProvider->IsInjectionWanted()) {
		// Any skipped eye makes the single-buffer stereo pair unusable.
		g_dapaProvider->InvalidateCachedFrame();
	}

#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
	// After both eyes: compute NEXT frame's jitter and increment frame counter.
	// This must happen AFTER both eyes have rendered and dispatched with the current jitter.
	// Previously this was in the left-eye block, which caused the right eye to pick up
	// the wrong (next-frame) jitter in GetProjectionRaw — producing temporal instability.
	if (g_fsr3JitterEnabled) {
		s_temporalJitterSubmittedEyeMask |= (uint8_t)(1u << s_currentEyeIdx);
		if ((s_temporalJitterSubmittedEyeMask & 0x3u) == 0x3u) {
			auto* src = (ID3D11Texture2D*)texture->handle;
			D3D11_TEXTURE2D_DESC srcDesc;
			src->GetDesc(&srcDesc);
			D3D11_BOX submittedRegion = {};
			if (ResolveSubmittedTextureRegion(srcDesc, ptrBounds, submittedRegion)) {
				uint32_t renderW = submittedRegion.right - submittedRegion.left;
				uint32_t displayW = s_fsr3ViewportW ? s_fsr3ViewportW : createInfo.width;

#ifdef OC_HAS_FSR3
				g_fsr3JitterPhaseCount = Fsr3Upscaler::GetJitterPhaseCount(renderW, displayW);
				Fsr3Upscaler::GetJitterOffset(&g_fsr3JitterX, &g_fsr3JitterY,
				    g_fsr3FrameIndex, g_fsr3JitterPhaseCount);
#else
				// DLSS-only build: use DlssUpscaler's jitter helpers
				g_fsr3JitterPhaseCount = DlssUpscaler::GetJitterPhaseCount(renderW, displayW);
				DlssUpscaler::GetJitterOffset(&g_fsr3JitterX, &g_fsr3JitterY,
				    g_fsr3FrameIndex, g_fsr3JitterPhaseCount);
#endif
				// Apply jitter scale — lower values reduce temporal instability in VR.
				// DLSS has its own jitter scale config to allow independent tuning.
				float jScale = oovr_global_configuration.Fsr3JitterScale();
#ifdef OC_HAS_DLSS
				if (oovr_global_configuration.DlssEnabled())
					jScale = oovr_global_configuration.DlssJitterScale();
#endif
				g_fsr3JitterX *= jScale;
				g_fsr3JitterY *= jScale;
				g_fsr3FrameIndex++;
			}
			s_temporalJitterSubmittedEyeMask = 0;
		}
	}
#endif

	// Capture the actual submitted atlas and per-eye bounds. The next
	// WaitGetPoses call consumes this geometry and binds one correctly-sized VRS
	// resource before Skyrim draws either eye of the following frame.
	if (oovr_global_configuration.VrsAnyEnabled()) {
		int eyeIdx = (eye == XruEyeLeft) ? 0 : 1;

		// Extract this eye's optical center from its asymmetric OpenXR FOV.
		float tanL = tanf(layer.fov.angleLeft);
		float tanR = tanf(layer.fov.angleRight);
		float tanU = tanf(layer.fov.angleUp);
		float tanD = tanf(layer.fov.angleDown);
		s_vrsTanL[eyeIdx] = tanL;
		s_vrsTanR[eyeIdx] = tanR;
		s_vrsTanU[eyeIdx] = tanU;
		s_vrsTanD[eyeIdx] = tanD;
		s_vrsOpticalX[eyeIdx] = (-tanL) / (tanR - tanL);
		s_vrsOpticalY[eyeIdx] = tanU / (tanU - tanD);

		auto* vrsSource = (ID3D11Texture2D*)gameTexture->handle;
		D3D11_TEXTURE2D_DESC vrsSourceDesc{};
		vrsSource->GetDesc(&vrsSourceDesc);
		D3D11_BOX vrsSubmittedRegion{};
		if (ResolveSubmittedTextureRegion(vrsSourceDesc, ptrBounds, vrsSubmittedRegion)) {
			s_vrsRenderWidth[eyeIdx] = (int)vrsSourceDesc.Width;
			s_vrsRenderHeight[eyeIdx] = (int)vrsSourceDesc.Height;
			s_vrsRenderTexture[eyeIdx] = vrsSource;
			s_vrsEyeRegion[eyeIdx] = {
				(int)vrsSubmittedRegion.left,
				(int)vrsSubmittedRegion.top,
				(int)(vrsSubmittedRegion.right - vrsSubmittedRegion.left),
				(int)(vrsSubmittedRegion.bottom - vrsSubmittedRegion.top)
			};
			s_vrsGeometryMask |= (std::uint8_t)(1u << eyeIdx);
			static bool loggedVrsInput[2] = { false, false };
			if (!loggedVrsInput[eyeIdx]) {
				loggedVrsInput[eyeIdx] = true;
				const float uMin = ptrBounds ? ptrBounds->uMin : 0.0f;
				const float uMax = ptrBounds ? ptrBounds->uMax : 1.0f;
				const float vMin = ptrBounds ? ptrBounds->vMin : 0.0f;
				const float vMax = ptrBounds ? ptrBounds->vMax : 1.0f;
				OOVR_LOGF(
				    "VRS eye input %s: texture=%ux%u region=(%u,%u)-(%u,%u) bounds=(%.3f,%.3f,%.3f,%.3f) fovTan=(L%.4f,R%.4f,U%.4f,D%.4f) opticalUV=(%.4f,%.4f)",
				    eyeIdx == 0 ? "left" : "right", vrsSourceDesc.Width, vrsSourceDesc.Height,
				    vrsSubmittedRegion.left, vrsSubmittedRegion.top,
				    vrsSubmittedRegion.right, vrsSubmittedRegion.bottom,
				    uMin, uMax, vMin, vMax, tanL, tanR, tanU, tanD,
				    s_vrsOpticalX[eyeIdx], s_vrsOpticalY[eyeIdx]);
			}
		} else {
			s_vrsGeometryMask &= (std::uint8_t)~(1u << eyeIdx);
			s_vrsRenderTexture[eyeIdx] = nullptr;
		}
	}

	// Keep a separate pair for UI capture: this must also work with foveation
	// disabled. Full-eye external submissions never qualify as a stereo atlas.
	if (OCUMenusUseTemporalUpscaling()) {
		auto& submitted = s_menuSubmitted[s_currentEyeIdx];
		submitted.texture = static_cast<ID3D11Texture2D*>(gameTexture->handle);
		submitted.texture->GetDesc(&submitted.desc);
		if (ResolveSubmittedTextureRegion(submitted.desc, ptrBounds, submitted.region)) {
			submitted.outputWidth = createInfo.width;
			submitted.outputHeight = createInfo.height;
			s_menuSubmittedMask |= 1u << s_currentEyeIdx;
		} else {
			submitted = {};
			s_menuSubmittedMask &= ~(1u << s_currentEyeIdx);
		}
	}

	// Set the viewport up
	// TODO deduplicate with dx11compositor, and use for all compositors
	XrSwapchainSubImage& subImage = layer.subImage;
	subImage.swapchain = chain;
	subImage.imageArrayIndex = 0; // This is *not* the swapchain index
	XrRect2Di& viewport = subImage.imageRect;
	if (ptrBounds) {
		vr::VRTextureBounds_t bounds = *ptrBounds;

		if (bounds.vMin > bounds.vMax && !oovr_global_configuration.InvertUsingShaders()) {
			std::swap(layer.fov.angleUp, layer.fov.angleDown);
			std::swap(bounds.vMin, bounds.vMax);
		}

		viewport.offset.x = 0;
		viewport.offset.y = 0;
#if defined(OC_HAS_FSR3) || defined(OC_HAS_DLSS)
		// When upscaler has produced output, use display-res viewport
		if (s_fsr3ViewportW > 0 && s_fsr3ViewportH > 0) {
			viewport.extent.width = s_fsr3ViewportW;
			viewport.extent.height = s_fsr3ViewportH;
		} else
#endif
		{
			viewport.extent.width = createInfo.width;
			viewport.extent.height = createInfo.height;
		}
	} else {
		viewport.offset.x = viewport.offset.y = 0;
		viewport.extent.width = createInfo.width;
		viewport.extent.height = createInfo.height;
	}
	if(oovr_global_configuration.AFWSourceCanvasTest()){
		const auto canvas=afw_source_canvas::Snapshot();
		afw_finished_eye::Canvas crop;afw_finished_eye::Fov display;
		if(!afw_source_canvas::ResolveSubmittedEye(canvas,static_cast<unsigned>(eye),createInfo.width,createInfo.height,crop,display))
			OOVR_ABORTF("AFW Canvas V96: invalid submitted grid eye=%u actual=%ux%u recommended=%ux%u projectionReady=%u",
				static_cast<unsigned>(eye),createInfo.width,createInfo.height,canvas.width,canvas.height,unsigned(canvas.ready));
		viewport.offset.x=crop.realLeft;
		viewport.offset.y=ptrBounds&&ptrBounds->vMin>ptrBounds->vMax?crop.height-crop.realTop-crop.realHeight:crop.realTop;
		viewport.extent.width=crop.realWidth;viewport.extent.height=crop.realHeight;
		layer.fov={float(atan(display.left)),float(atan(display.right)),float(atan(display.up)),float(atan(display.down))};
		if(ptrBounds&&ptrBounds->vMin>ptrBounds->vMax)std::swap(layer.fov.angleUp,layer.fov.angleDown);
		static uint32_t loggedWidth[2]{},loggedHeight[2]{};
		const auto i=static_cast<unsigned>(eye);
		if(loggedWidth[i]!=crop.width||loggedHeight[i]!=crop.height){
			loggedWidth[i]=crop.width;loggedHeight[i]=crop.height;
			OOVR_LOGF("AFW Canvas V96 R3: submitted eye=%u actual=%ux%u recommended=%ux%u crop=%u,%u,%u,%u projectionUnchanged=1",
				i,crop.width,crop.height,canvas.width,canvas.height,crop.realLeft,crop.realTop,crop.realWidth,crop.realHeight);
		}
	}
    if(!isOverlay)ObserveRenderOnly(context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResources,bridgeResourcesReady,true);
    if(!isOverlay)ObserveNativeReference(context,static_cast<unsigned>(eye),texture,ptrBounds,layer,bridgeResourcesReady,true);
}

bool DX11Compositor::CheckChainCompatible(D3D11_TEXTURE2D_DESC& inputDesc, vr::EColorSpace colourSpace)
{
	bool usable = true;
#define FAIL(name)                             \
	do {                                       \
		usable = false;                        \
		OOVR_LOG("Resource mismatch: " #name); \
	} while (0);
#define CHECK(name, chainName)                  \
	if (inputDesc.name != createInfo.chainName) \
		FAIL(name);

	CHECK(Width, width)
	CHECK(Height, height)
	CHECK(MipLevels, mipCount)

	if (inputDesc.Format != createInfoFormat) {
		FAIL("Format");
	}

	// CHECK_ADV(SampleDesc.Count, SampleCount);
	// CHECK_ADV(SampleDesc.Quality);
#undef CHECK
#undef FAIL

	return usable;
}

bool DX11Compositor::GetFormatInfo(DXGI_FORMAT format, DX11Compositor::DxgiFormatInfo& out)
{
#define DEF_FMT_BASE(typeless, linear, srgb, bpp, bpc, channels)            \
	{                                                                       \
		out = DxgiFormatInfo{ srgb, linear, typeless, bpp, bpc, channels }; \
		return true;                                                        \
	}

#define DEF_FMT_NOSRGB(name, bpp, bpc, channels) \
	case name##_TYPELESS:                        \
	case name##_UNORM:                           \
		DEF_FMT_BASE(name##_TYPELESS, name##_UNORM, DXGI_FORMAT_UNKNOWN, bpp, bpc, channels)

#define DEF_FMT(name, bpp, bpc, channels) \
	case name##_TYPELESS:                 \
	case name##_UNORM:                    \
	case name##_UNORM_SRGB:               \
		DEF_FMT_BASE(name##_TYPELESS, name##_UNORM, name##_UNORM_SRGB, bpp, bpc, channels)

#define DEF_FMT_UNORM(linear, bpp, bpc, channels) \
	case linear:                                  \
		DEF_FMT_BASE(DXGI_FORMAT_UNKNOWN, linear, DXGI_FORMAT_UNKNOWN, bpp, bpc, channels)

	// Note that this *should* have pretty much all the types we'll ever see in games
	// Filtering out the non-typeless and non-unorm/srgb types, this is all we're left with
	// (note that types that are only typeless and don't have unorm/srgb variants are dropped too)
	switch (format) {
		// The relatively traditional 8bpp 32-bit types
		DEF_FMT(DXGI_FORMAT_R8G8B8A8, 32, 8, 4)
		DEF_FMT(DXGI_FORMAT_B8G8R8A8, 32, 8, 4)
		DEF_FMT(DXGI_FORMAT_B8G8R8X8, 32, 8, 3)

		// Some larger linear-only types
		DEF_FMT_NOSRGB(DXGI_FORMAT_R16G16B16A16, 64, 16, 4)
		DEF_FMT_NOSRGB(DXGI_FORMAT_R10G10B10A2, 32, 10, 4)

		// A jumble of other weird types
		DEF_FMT_UNORM(DXGI_FORMAT_B5G6R5_UNORM, 16, 5, 3)
		DEF_FMT_UNORM(DXGI_FORMAT_B5G5R5A1_UNORM, 16, 5, 4)
		DEF_FMT_UNORM(DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM, 32, 10, 4)
		DEF_FMT_UNORM(DXGI_FORMAT_B4G4R4A4_UNORM, 16, 4, 4)
		DEF_FMT(DXGI_FORMAT_BC1, 64, 16, 4)

	default:
		// Unknown type
		return false;
	}

#undef DEF_FMT
#undef DEF_FMT_NOSRGB
#undef DEF_FMT_BASE
#undef DEF_FMT_UNORM
}

#endif
