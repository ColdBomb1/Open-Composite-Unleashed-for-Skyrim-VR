#pragma once

#include "XrDriverPrivate.h"
#include <d3d11.h>
#include "../OpenOVR/Compositor/AFWUILayer.h"
#include "../OpenOVR/Compositor/AFWMenuBoundaryContract.h"
#include <vector>
#include <filesystem>
#include "AFWRepairQueue.h"

struct FPReplayData;

// Forward declaration — ASWProvider is accessed from XrBackend for frame injection
class ASWProvider;
extern ASWProvider* g_aswProvider;

class ASWProvider {
public:
	ASWProvider() = default;
	~ASWProvider();

	ASWProvider(const ASWProvider&) = delete;
	ASWProvider& operator=(const ASWProvider&) = delete;

	/// Initialize: compile compute shader, create staging textures + output swapchains.
	/// @param device   D3D11 device (from compositor)
	/// @param eyeWidth  Per-eye render width
	/// @param eyeHeight Per-eye render height
	bool Initialize(ID3D11Device* device, uint32_t eyeWidth, uint32_t eyeHeight);
	bool Initialize(ID3D11Device* device, uint32_t renderWidth, uint32_t renderHeight,
	    uint32_t outputWidth, uint32_t outputHeight);
	void Shutdown();
	bool IsReady() const { return m_ready; }
	void TryFinishShaderCompilation() {}

	/// Cache current frame's data for warping next cycle.
	/// Call on each eye during the real frame's Invoke. Returns true when this
	/// eye was cached successfully; eye 1 only succeeds after eye 0 from the
	/// same cache generation has also succeeded.
	bool CacheFrame(int eye, ID3D11DeviceContext* ctx,
	    ID3D11Texture2D* colorTex, const D3D11_BOX* colorRegion,
	    bool sourceFlipV,
	    ID3D11Texture2D* mvTex, const D3D11_BOX* mvRegion,
	    ID3D11Texture2D* cameraMVTex, const D3D11_BOX* cameraMVRegion,
	    ID3D11Texture2D* depthTex, const D3D11_BOX* depthRegion,
	    const XrPosef& eyePose, const XrFovf& eyeFov,
	    float nearZ, float farZ,const afw_world::Lease& worldSnapshot={},uint32_t worldSequence=0);

	/// Warp cached frame to new pose, write result to output texture.
	/// Call for each eye during the injected frame.
	bool WarpFrame(int eye, ID3D11DeviceContext* ctx,
	    const XrPosef& newPose);

	/// AFW validation path: keep the selected eye from the newest generation
	/// and reconstruct its partner from that eye's previous-generation history.
	/// Skyrim still renders both eyes in this milestone; the current native
	/// partner is retained only for diagnostics and safe fallback.
	bool CompositeCurrentUI(ID3D11DeviceContext* ctx,ID3D11ShaderResourceView* ui,bool measure);
	void ObserveCurrentUIOutput(ID3D11DeviceContext* ctx,uint32_t sequence,afw_menu_boundary::OutputFn observer) {
		if(observer)observer(ctx,sequence,m_warpedOutput[0],m_warpedOutput[1]);
	}
	bool PrepareAlternateFrame(int sourceEye, ID3D11DeviceContext* ctx,
	    const XrPosef targetPoses[2], const XrFovf targetFovs[2]);
	/// Returns true when the diagnostic recorder needs one genuine native-stereo
	/// generation. XrBackend calls this immediately before Skyrim renders so AFW
	/// render suppression can be bypassed for the oracle frame.
	bool ShouldRenderNativeCaptureFrame(const XrPosef targetPoses[2]);
	bool NativeCaptureArmed() const { return m_afwCaptureNativeFrameArmed; }
	// Diagnostic copies only; never used by reconstruction or camera correction.
	void SetCaptureCamera(int eye, const float* currentVP, const float* previousVP,
	    const float* cameraClipToClip);
	void SetCaptureGeometry(int eye, const float* view, const float* actorPosition,
	    const float* cameraPosition, const float* originDelta);
	struct CaptureUpscaleParams {
		float jitter[2] = {}, deltaTimeMs = 0, mvScale[2] = {};
		float nearZ = 0, farZ = 0, sharpness = 0;
		uint32_t renderW = 0, renderH = 0, outputW = 0, outputH = 0;
		uint32_t reset = 0, temporalAFW = 0, dispatchOK = 0, kind = 0; // kind 1=DLSS
		uint32_t featureFlags = 0, handleIndex = 0;
		int32_t preset = 0, model = 0;
	};
	void CaptureUpscalerDispatch(int eye, ID3D11DeviceContext* ctx,
	    const CaptureUpscaleParams& params, ID3D11Texture2D* const textures[5]);
	bool WarpFrame(int eye, const XrPosef& newPose, int slotOverride = -1,
	    XrTime warpDisplayTime = 0)
	{
		(void)slotOverride;
		(void)warpDisplayTime;
		ID3D11DeviceContext* ctx = nullptr;
		if (m_device)
			m_device->GetImmediateContext(&ctx);
		if (!ctx)
			return false;
		bool ok = WarpFrame(eye, ctx, newPose);
		ctx->Release();
		return ok;
	}

	/// Get the output XR swapchain for the warped frame (for layer assembly).
	XrSwapchain GetOutputSwapchain() const { return m_outputSwapchain; }

	/// Get the depth XR swapchain for the warped frame (for XR_KHR_composition_layer_depth).
	XrSwapchain GetDepthSwapchain() const { return m_depthSwapchain; }

	/// False while the depth cache runs at a different resolution than the eye
	/// (external render scale). The parallax warp still works (shader samples
	/// depth by UV), or when reversed submit bounds require shader-side depth
	/// sampling that the unchanged XR depth swapchain cannot represent.
	bool DepthLayerValid() const
	{
		return m_depthLayerValid && m_publishedSlot >= 0
		    && !m_slotSourceFlipV[m_publishedSlot][0]
		    && !m_slotSourceFlipV[m_publishedSlot][1];
	}

	/// Get per-eye sub-image rect for the warped output (stereo-combined).
	XrRect2Di GetOutputRect(int eye) const;

	/// Acquire output swapchain, copy warped textures, release.
	/// Call once after WarpFrame for both eyes.
	bool SubmitWarpedOutput(ID3D11DeviceContext* ctx, bool submitDepth = true);
	bool SubmitBlackOutput(ID3D11DeviceContext* ctx) { (void)ctx; return false; }

	bool HasCachedFrame() const { return m_publishedSlot >= 0; }
	bool HasPreviousCachedFrame() const { return m_previousPublishedSlot >= 0; }
	uint64_t GetPublishedGeneration() const {
		return m_publishedSlot >= 0 ? m_slotGeneration[m_publishedSlot] : 0;
	}
	int GetPublishedSlot() const { return m_publishedSlot; }
	int GetBuildSlot() const { return m_buildSlot; }
	void SetSlotDisplayTime(int slot, XrTime t)
	{
		if (slot >= 0 && slot < (int)kCacheSlotCount)
			m_slotDisplayTime[slot] = t;
	}
	void SetSlotJitter(int eye, float jitterX, float jitterY)
	{
		if (eye >= 0 && eye < 2) {
			m_slotJitter[m_buildSlot][eye][0] = jitterX;
			m_slotJitter[m_buildSlot][eye][1] = jitterY;
		}
	}
	// Native masks and final color are valid only within an uninterrupted
	// producer epoch. Keep ordinary AFW caches, but never reuse native ownership
	// across a runtime pause, resource change, failed submit, or mode switch.
	void InvalidateNativeHandsHistory()
	{
		for (auto& slot : m_slotNativeHands) slot[0] = slot[1] = false;
		m_preparedSourceSlot[0] = m_preparedSourceSlot[1] = -1;
		m_preparedTemporalAFW[0] = m_preparedTemporalAFW[1] = false;
	}
	void InvalidateCachedFrame()
	{
		InvalidateNativeHandsHistory();
		for(auto& slot:m_worldSnapshot)for(auto& lease:slot)lease.reset();
		m_pendingIdentityColorEye=-1;
		m_publishedSlot = -1;
		m_previousPublishedSlot = -1;
		m_buildSlot = 0;
		m_cacheBuildEyeMask = 0;
		m_slotClipToClipMask[0] = 0;
		m_slotClipToClipMask[1] = 0;
		m_slotHasCameraMV[0][0] = m_slotHasCameraMV[0][1] = false;
		m_slotHasCameraMV[1][0] = m_slotHasCameraMV[1][1] = false;
		m_slotHasFPMask[0][0] = m_slotHasFPMask[0][1] = false;
		m_slotHasFPMask[1][0] = m_slotHasFPMask[1][1] = false;
		m_slotTurnStickActive[0] = false;
		m_slotTurnStickActive[1] = false;
		m_preparedSourceSlot[0] = m_preparedSourceSlot[1] = -1;
		m_preparedTemporalAFW[0] = m_preparedTemporalAFW[1] = false;
	}

	/// Cached pose/FOV for building projection views during injection
	XrPosef GetCachedPose(int eye) const
	{
		return (m_publishedSlot >= 0 && eye >= 0 && eye < 2)
		    ? m_slotPose[m_publishedSlot][eye] : XrPosef{};
	}
	XrPosef GetPrecompPose(int eye) const { return GetCachedPose(eye); }
	XrFovf GetCachedFov(int eye) const
	{
		return (m_publishedSlot >= 0 && eye >= 0 && eye < 2)
		    ? m_slotFov[m_publishedSlot][eye] : XrFovf{};
	}

	/// Cached near/far for depth layer submission
	float GetCachedNear() const
	{
		return m_publishedSlot >= 0 ? m_slotNear[m_publishedSlot] : 0.1f;
	}
	float GetCachedFar() const
	{
		return m_publishedSlot >= 0 ? m_slotFar[m_publishedSlot] : 10000.0f;
	}

	/// Get the D3D11 device used during initialization (for obtaining context in XrBackend)
	ID3D11Device* GetDevice() const { return m_device; }

	struct WarpUpscaleParams {
		int eye;
		ID3D11DeviceContext* ctx;
		ID3D11Texture2D* warpedColor;
		ID3D11Texture2D* cachedDepth;
		uint32_t renderW, renderH;
		uint32_t outputW, outputH;
		float nearZ, farZ;
		XrPosef cachedPose;
		XrPosef warpPose;
		XrFovf cachedFov;
		float poseDeltaMatrix[16];
		float sourceJitterX, sourceJitterY;
		// True only for the eye reconstructed from the preceding AFW generation.
		// The authoritative eye can reuse the normal per-eye upscaler output.
		bool temporalAFW;
	};
	using WarpUpscaleCallback = bool (*)(const WarpUpscaleParams& params, ID3D11Texture2D** outResult);
	void SetWarpUpscaleCallback(WarpUpscaleCallback cb) { m_warpUpscaleCallback = cb; }
	bool HasWarpUpscaleCallback() const { return m_warpUpscaleCallback != nullptr; }
	ID3D11Texture2D* GetWarpMVTex(int eye) const
	{
		return eye >= 0 && eye < 2 ? m_warpMotionOutput[eye] : nullptr;
	}

	void CacheStencil(int eye, ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, const D3D11_BOX* region)
	{
		(void)eye; (void)ctx; (void)tex; (void)region;
	}
	/// Cache the renderer bridge's explicit first-person geometry mask into the
	/// same generation as the just-cached eye. This is an R8_UINT per-pixel
	/// identity signal; AFW falls back to motion-vector residual classification
	/// only when the bridge does not provide it.
	void CachePreFPDepth(int eye, ID3D11DeviceContext* ctx,
	    ID3D11Texture2D* tex, const D3D11_BOX* region);
	bool CacheNativeHands(int eye, ID3D11DeviceContext* ctx,
	    ID3D11Texture2D* mask, const D3D11_BOX* region);
	void SetFPDepthTex(ID3D11Texture2D* tex) { (void)tex; }
	void SetClipToClipNoLoco(int eye, const float* m);
	void SetClipToClipWithLoco(int eye, const float* m) { (void)eye; (void)m; }
	void SetSlotControllerUV(int eye, const float* leftUV, const float* rightUV, float radius)
	{
		(void)eye; (void)leftUV; (void)rightUV; (void)radius;
	}
	void SetSlotCameraPosZ(float z) { (void)z; }
	void SetCameraPosPtr(uint64_t ptr) { (void)ptr; }
	void SetFirstPersonRootPtr(uint64_t ptr) { (void)ptr; }
	void SetRSSViewMatPtr(const float* ptr) { (void)ptr; }
	void SetFPReplayPtr(FPReplayData* ptr) { (void)ptr; }
	void SetMenuOpen(bool open) { (void)open; }
	// View-space camera delta per game frame (new − old, game units) from dx11compositor
	void SetLocomotionTranslation(float x, float y, float z) { m_locoX = x; m_locoY = y; m_locoZ = z; }
	void SetLocomotionYaw(float yaw, bool turnStickActive = false)
	{
		m_locoYaw = yaw;
		m_turnStickActive = turnStickActive;
		// dx11compositor computes yaw after publishing the right eye. Attach it
		// and the live stick state to that completed generation. The stick state
		// is important because Skyrim can publish an isolated zero actor-yaw delta
		// during a continuous smooth turn.
		if (m_publishedSlot >= 0 && m_publishedSlot < 2) {
			m_slotLocoYaw[m_publishedSlot] = yaw;
			m_slotTurnStickActive[m_publishedSlot] = turnStickActive;
		}
	}
	// Where this warp sits in the game frame (slot i of n → (i+1)/(n+1)); scales loco shift
	void SetWarpSlotFraction(float f) { m_slotFraction = f; }
	void SetMVConfidenceScale(float scale) { (void)scale; }
	float GetMVConfidenceScale() const { return 1.0f; }
	void SetControllerPos(int hand, float x, float y, float z, bool valid)
	{
		(void)hand; (void)x; (void)y; (void)z; (void)valid;
	}
	bool GetControllerValid(int hand) const { (void)hand; return false; }
	const float* GetControllerPos(int hand) const
	{
		(void)hand;
		static float zero[3] = {};
		return zero;
	}
	void SetPaused(bool paused)
	{
		m_paused = paused;
		// A loading screen invalidates the capture warm-up. Start a fresh ten-second
		// window only after AFW resumes valid gameplay frames.
		if (paused && !m_afwCaptureComplete) {
			m_afwCaptureEligibleAtNs = 0;
			m_afwSustainedMotionEligibleAtNs = 0;
			m_afwCaptureNativeFrameArmed = false;
			m_afwSequenceState = 0;
			m_afwSequencePreWrite = 0;
			m_afwSequencePreCount = 0;
			m_afwSequenceOnsetCount = 0;
			m_afwSequenceTailWrite = 0;
			m_afwSequenceTailCount = 0;
			m_afwSequencePostCount = 0;
			m_afwSequenceInactiveFrames = 0;
			m_afwTemporalWrite = m_afwTemporalCount = m_afwTemporalPost = 0;
			m_afwTemporalTriggered = m_afwTemporalDumpPending = false;
			m_afwPendingSnapshot = -1;
		}
	}
	bool IsPaused() const { return m_paused; }

	// Auto-native: XrBackend signals whether injection will run; compositor skips
	// CacheFrame copies when not. Disabling invalidates the cache so re-engage
	// never warps a stale frame.
	void SetInjectionWanted(bool wanted)
	{
		if (m_injectionWanted && !wanted)
			InvalidateCachedFrame();
		m_injectionWanted = wanted;
	}
	bool IsInjectionWanted() const { return m_injectionWanted; }

private:
	struct WarpConstants;
	bool CreateComputeShader(ID3D11Device* device);
	bool CreateStagingTextures(ID3D11Device* device);
	bool CreateOutputSwapchain(uint32_t width, uint32_t height);
	bool CreateDepthSwapchain(uint32_t width, uint32_t height);

	// Adaptive sizing (external render-scale support, e.g. Community Shaders VR):
	// the color/output path follows the submitted frame size; the depth cache
	// follows the game's depth target size. They may legitimately differ.
	void ReleaseStagingTextures();
	bool ResizeColorPath(uint32_t eyeW, uint32_t eyeH);
	bool ResizeDepthCache(uint32_t w, uint32_t h);
	bool WarpFrameFromSource(int sourceSlot, int sourceEye, int outputEye,
	    ID3D11DeviceContext* ctx, const XrPosef& targetPose,
	    const XrFovf& targetFov, bool temporalAFW,
	    int nativeTargetSlot = -1);
	bool ApplyStereoForwardReprojection(int currentSlot, int currentEye,
	    int historySlot, int historyEye, int outputEye, ID3D11DeviceContext* ctx,
	    const XrPosef& targetPose, const XrFovf& targetFov,
	    const WarpConstants& warpConstants, bool repairDemandReady, bool legacyQueue, bool& targetQueueReady);
	void CaptureAFWDiagnostics(int sourceSlot, int sourceEye, int outputEye,
	    int nativeTargetSlot, ID3D11DeviceContext* ctx,
	    const XrPosef& targetPose, const XrFovf& targetFov,
	    const WarpConstants& constants);
	bool CreateAFWCaptureResources(ID3D11Device* device);
	void ReleaseAFWCaptureResources();
	bool QueueAFWSequenceAtlas(uint32_t slot, uint32_t phase,
	    int sourceSlot, int sourceEye, int outputEye, int nativeTargetSlot,
	    ID3D11DeviceContext* ctx, bool motionActive);
	bool QueueAFWFullSnapshot(uint32_t snapshotIndex, uint32_t phase,
	    int sourceSlot, int sourceEye, int outputEye, int nativeTargetSlot,
	    ID3D11DeviceContext* ctx, const XrPosef& targetPose,
	    const XrFovf& targetFov, const WarpConstants& constants,
	    bool motionActive);
	bool DumpAFWSequenceCapture(ID3D11DeviceContext* ctx);
	bool DumpAFWFullSnapshot(ID3D11DeviceContext* ctx, uint32_t index,
	    const std::filesystem::path& folder, const std::string& phase, bool bitmap);
	void FinishAFWTemporalCapture(ID3D11DeviceContext* ctx);

	// Quaternion math helpers
	static void QuatInverse(const XrQuaternionf& q, XrQuaternionf& out);
	static void QuatMultiply(const XrQuaternionf& a, const XrQuaternionf& b, XrQuaternionf& out);
	static void QuatRotateVec(const XrQuaternionf& q, const XrVector3f& v, XrVector3f& out);
	static void BuildPoseDeltaMatrix(const XrPosef& oldPose, const XrPosef& newPose,
	    float* outMatrix4x4);

	bool m_ready = false;
	bool m_paused = false;
	bool m_injectionWanted = true;
	bool m_afwCaptureComplete = false;
	bool m_afwCaptureNativeFrameArmed = false;
	uint64_t m_afwCaptureEligibleAtNs = 0;
	uint64_t m_afwSustainedMotionEligibleAtNs = 0;
	// Stick locomotion delta for warp correction (view space, new − old, game units)
	float m_locoX = 0.0f, m_locoY = 0.0f, m_locoZ = 0.0f;
	float m_locoYaw = 0.0f; // stick yaw delta (old − new, radians)
	bool m_turnStickActive = false;
	float m_slotFraction = 0.5f; // warp position within the game frame (0..1)
	uint32_t m_eyeWidth = 0, m_eyeHeight = 0;
	// AFW is generated at render resolution, then an optional DLSS/FSR callback
	// produces the display-resolution images copied into this XR swapchain.
	uint32_t m_outputWidth = 0, m_outputHeight = 0;
	// Depth cache dims — differ from eye dims when an external render-scale mod
	// upscales the submitted frame while depth stays at render resolution.
	uint32_t m_depthWidth = 0, m_depthHeight = 0;
	bool m_depthLayerValid = true;
	ID3D11Device* m_device = nullptr; // kept for obtaining immediate context in XrBackend
	WarpUpscaleCallback m_warpUpscaleCallback = nullptr;

	// Compute shader
	ID3D11ComputeShader* m_warpCS = nullptr;
	ID3D11ComputeShader* m_nativeWorldCS = nullptr;
    ID3D11ComputeShader* m_nativeWorldDemandCS = nullptr;
    ID3D11ComputeShader* m_legacyWorldDemandCS = nullptr;
    ID3D11ComputeShader* m_legacyQueuedDepthCS = nullptr;
    ID3D11ComputeShader* m_buildRepairQueueCS = nullptr;
    ID3D11ComputeShader* m_queuedDepthCS = nullptr;
    ID3D11ComputeShader* m_buildQueueArgsCS = nullptr;
    ID3D11ComputeShader* m_buildTargetQueueCS = nullptr;
    ID3D11ComputeShader* m_queuedColorCS = nullptr;
    afw_repair::Queue m_repairQueue;
    afw_repair::Queue m_targetQueue;
	uint32_t m_nativeWorldLoggedEyes = 0;
	ID3D11ComputeShader* m_stereoScatterDepthCS = nullptr;
	ID3D11ComputeShader* m_stereoScatterColorCS = nullptr;
	ID3D11ComputeShader* m_stereoBodyDepthCS = nullptr;
	ID3D11ComputeShader* m_stereoBodyResolveCS = nullptr;
	ID3D11ComputeShader* m_afwCaptureAtlasCS = nullptr;
	ID3D11Buffer* m_constantBuffer = nullptr;
	ID3D11Buffer* m_afwCaptureAtlasConstants = nullptr;
	ID3D11SamplerState* m_linearSampler = nullptr;

	// Debug mode 15 samples the generated eye against the retained native target
	// at several camera-warp strengths. An eight-entry staging ring keeps the
	// readback asynchronous so a continuous thumbstick turn is not disturbed.
	static constexpr uint32_t kAlignmentStatCount = 8;
	static constexpr uint32_t kAlignmentReadbackCount = 8;
	ID3D11Buffer* m_alignmentStats = nullptr;
	ID3D11UnorderedAccessView* m_alignmentStatsUAV = nullptr;
	ID3D11Buffer* m_alignmentReadback[kAlignmentReadbackCount] = {};
	bool m_alignmentReadbackValid[kAlignmentReadbackCount] = {};
	int m_alignmentReadbackEye[kAlignmentReadbackCount] = {};
	float m_alignmentReadbackYaw[kAlignmentReadbackCount] = {};
	float m_alignmentReadbackSourceYaw[kAlignmentReadbackCount] = {};
	uint32_t m_alignmentReadbackIndex = 0;

	// Two complete generations are enough for AFW: the newest generation
	// supplies the authoritative eye while the previous generation supplies
	// same-eye temporal history for its missing partner.
	static constexpr uint32_t kCacheSlotCount = 2;
	ID3D11Texture2D* m_cachedColor[kCacheSlotCount][2] = {};
	afw_world::Lease m_worldSnapshot[kCacheSlotCount][2];
	int m_pendingIdentityColorEye=-1;
	bool m_deferIdentityColor=false;
	ID3D11Texture2D* ColorTexture(int slot,int eye) const {
		return m_worldSnapshot[slot][eye]?m_worldSnapshot[slot][eye]->Color(eye):m_cachedColor[slot][eye];
	}
	ID3D11ShaderResourceView* ColorView(int slot,int eye) const {
		return m_worldSnapshot[slot][eye]?m_worldSnapshot[slot][eye]->View(eye):m_srvColor[slot][eye];
	}
	ID3D11Texture2D* m_cachedMV[kCacheSlotCount][2] = {};
	ID3D11Texture2D* m_cachedCameraMV[kCacheSlotCount][2] = {};
	ID3D11Texture2D* m_cachedDepth[kCacheSlotCount][2] = {};
	ID3D11Texture2D* m_cachedFPMask[kCacheSlotCount][2] = {};
	ID3D11ShaderResourceView* m_srvColor[kCacheSlotCount][2] = {};
	ID3D11ShaderResourceView* m_srvMV[kCacheSlotCount][2] = {};
	ID3D11ShaderResourceView* m_srvCameraMV[kCacheSlotCount][2] = {};
	ID3D11ShaderResourceView* m_srvDepth[kCacheSlotCount][2] = {};
	ID3D11ShaderResourceView* m_srvFPMask[kCacheSlotCount][2] = {};

	afw_ui::Composer m_uiComposer;
	// Per-eye warped output (compute shader writes here)
	ID3D11Texture2D* m_warpedOutput[2] = {};
	ID3D11UnorderedAccessView* m_uavOutput[2] = {};
	ID3D11ShaderResourceView* m_srvWarpedOutput[2] = {};
	ID3D11Texture2D* m_warpMotionOutput[2] = {};
	ID3D11UnorderedAccessView* m_uavWarpMotion[2] = {};
	ID3D11Texture2D* m_warpDepthOutput[2] = {};
	ID3D11UnorderedAccessView* m_uavWarpDepth[2] = {};
	ID3D11ShaderResourceView* m_srvWarpDepth[2] = {};
	// Forward stereo reprojection uses a depth-only ownership buffer. The
	// temporal output underneath naturally fills pixels not covered by the
	// current rendered eye.
	ID3D11Texture2D* m_stereoScatterDepth = nullptr;
	ID3D11UnorderedAccessView* m_uavStereoScatterDepth = nullptr;
	ID3D11Texture2D* m_stereoOwnership = nullptr;
	ID3D11UnorderedAccessView* m_uavStereoOwnership = nullptr;
	ID3D11ShaderResourceView* m_srvStereoOwnership = nullptr;

	// Stereo-combined XR swapchain for warped output (both eyes side-by-side)
	XrSwapchain m_outputSwapchain = {};
	std::vector<ID3D11Texture2D*> m_outputSwapchainImages; // all swapchain images

	// Stereo-combined XR swapchain for depth (R32_FLOAT, both eyes side-by-side)
	XrSwapchain m_depthSwapchain = {};
	std::vector<ID3D11Texture2D*> m_depthSwapchainImages;

	// Cached metadata follows the same generation ring as the GPU resources.
	XrPosef m_slotPose[kCacheSlotCount][2] = {};
	XrFovf m_slotFov[kCacheSlotCount][2] = {};
	bool m_slotSourceFlipV[kCacheSlotCount][2] = {};
	bool m_slotHasMV[kCacheSlotCount][2] = {};
	bool m_slotHasCameraMV[kCacheSlotCount][2] = {};
	bool m_slotHasFPMask[kCacheSlotCount][2] = {};
	bool m_slotNativeHands[kCacheSlotCount][2] = {};
	ID3D11ComputeShader* m_nativeHandsCS = nullptr;
	float m_slotNear[kCacheSlotCount] = { 0.1f, 0.1f };
	float m_slotFar[kCacheSlotCount] = { 10000.0f, 10000.0f };
	XrTime m_slotDisplayTime[kCacheSlotCount] = {};
	float m_slotJitter[kCacheSlotCount][2][2] = {};
	struct CaptureCamera {
		float currentVP[16] = {}, previousVP[16] = {}, cameraClipToClip[16] = {};
		uint32_t valid = 0; // bits: current VP, previous VP, actual camera-MV C2C
		float view[16] = {}, actorPosition[3] = {}, cameraPosition[3] = {}, originDelta[3] = {};
		uint32_t geometryValid = 0; // bits: renderer view, actor position, camera position, origin delta
	};
	CaptureCamera m_captureCamera[kCacheSlotCount][2] = {};
	uint64_t m_slotGeneration[kCacheSlotCount] = {}, m_captureGeneration = 0;
	float m_slotLocoYaw[kCacheSlotCount] = {};
	bool m_slotTurnStickActive[kCacheSlotCount] = {};
	// Exact render-camera motion used by the DLSS/FSR camera-MV path. The
	// transform maps this generation's clip space into the preceding one.
	float m_slotClipToClip[kCacheSlotCount][2][16] = {};
	uint8_t m_slotClipToClipMask[kCacheSlotCount] = {};
	int m_publishedSlot = -1;
	int m_previousPublishedSlot = -1;
	int m_buildSlot = 0;
	// Source generation and target pose used for each eye in the most recently
	// prepared output. The authoritative eye comes from the newest generation;
	// its reconstructed partner comes from the previous generation.
	int m_preparedSourceSlot[2] = { -1, -1 };
	bool m_preparedTemporalAFW[2] = { false, false };
	XrPosef m_preparedTargetPose[2] = {};
	float m_preparedPoseDelta[2][16] = {};
	// Eyes successfully written for the in-progress generation.
	uint8_t m_cacheBuildEyeMask = 0;

	// Constant buffer layout (must match HLSL, 16-byte aligned = 512 bytes).
	// First 496 bytes preserve the legacy replay layout.
	struct WarpConstants {
		float poseDeltaMatrix[16]; // 4x4 row-major
		float resolution[2];
		float nearZ, farZ;
		float targetFovTanLeft, targetFovTanRight, targetFovTanUp, targetFovTanDown;
		float sourceFovTanLeft, sourceFovTanRight, sourceFovTanUp, sourceFovTanDown;
		float depthScale;          // multiplier on linearized depth
		float edgeFadeWidth;       // depth-edge fade threshold (depth ratio units)
		float nearFadeDepth;       // parallax fades to 0 below this depth (game units); 0 = disabled
		float debugMode;           // 1=raw depth, 2=linear depth, 10=red temporal-eye tint
		float depthResolution[2];  // depth grid size (may differ from resolution under external render scale)
		float sourceFlip[2];       // x is reserved; y=1 preserves reversed-V submit bounds
		float targetFlip[2];       // target-eye orientation for native disocclusion fallback
		float mvScale;             // cached MV extrapolation scale; zero disables MVs
		float temporalMode;        // >0.5 for previous-same-eye AFW reconstruction
		float guideFovTanLeft, guideFovTanRight, guideFovTanUp, guideFovTanDown;
		// Native history with guideMode<=-1 aliases guide left/right to the
		// current/history infinite-depth coefficients derived from game VPs.
		// Mode -2 also aliases guide up to the excluded color-border pixels.
		float guideFlip[2];        // orientation of the current authoritative eye's MV texture
		float guideReject;         // fall back to history when the two MV estimates disagree
		float guideMode;           // >0.5 when t1 is current-other-eye MV and t4 is history MV
		float yawMvScale;          // extrapolation calibrated for steady thumbstick yaw
		float yawMode;             // >0.5 selects camera-first world/raw near MV for thumbstick yaw
		float cameraMode;          // >0.5 RSS motion; < -0.5 final native pass uses target work queue
		float cameraMvAvailable;   // 0: absent; 1: camera only; 2: camera + game history MV
		float currentClipToClip[16]; // current target generation -> source generation
		float sourceClipToClip[16];  // source generation -> preceding generation
		float targetToOtherMatrix[16]; // current missing-eye view -> current rendered-eye view
		float otherToTargetMatrix[16]; // current rendered-eye view -> current missing-eye view
		float otherFovTanLeft, otherFovTanRight, otherFovTanUp, otherFovTanDown;
		float otherFlip[2];          // current rendered eye's texture orientation
		float stereoMode;            // >0.5 enables current-other-eye world reconstruction
		float stereoNearThreshold;   // preserve closer first-person geometry on same-eye history
		float historyPlayerMaskAvailable;
		float otherPlayerMaskAvailable;
		float playerMaskPadding[2];
	};
	static_assert(sizeof(WarpConstants) == 512);

	static constexpr uint32_t kAFWSequencePreFrames = 8;
	static constexpr uint32_t kAFWSequenceOnsetFrames = 8;
	static constexpr uint32_t kAFWSequenceTailFrames = 8;
	static constexpr uint32_t kAFWSequencePostFrames = 8;
	static constexpr uint32_t kAFWSequenceFrameCount =
	    kAFWSequencePreFrames + kAFWSequenceOnsetFrames
	    + kAFWSequenceTailFrames + kAFWSequencePostFrames;
	static constexpr uint32_t kAFWFullSnapshotCount = 48;
	static constexpr uint32_t kAFWFullTextureCount = 19;
	struct CaptureUpscaleFrame {
		ID3D11Texture2D* textures[5] = {}; // actual dispatch color, MV, depth, bias, output
		CaptureUpscaleParams params = {};
		uint64_t generation = 0;
		uint32_t present = 0;
		bool valid = false;
	};
	CaptureUpscaleFrame m_captureUpscaleLatest[2] = {};
	uint32_t m_afwTemporalCapacity = 0, m_afwTemporalWrite = 0;
	uint32_t m_afwTemporalPreFrames = 0;
	uint32_t m_afwTemporalCount = 0, m_afwTemporalPost = 0;
	bool m_afwTemporalTriggered = false, m_afwTemporalDumpPending = false;
	int m_afwPendingSnapshot = -1;

	struct AFWSequenceFrame {
		ID3D11Texture2D* atlasReadback = nullptr;
		bool valid = false;
		uint32_t phase = 0;
		uint64_t serial = 0;
		int outputEye = 0;
		float locomotionMagnitude = 0.0f;
		float locomotionYaw = 0.0f;
		bool bodyMotionActive = false;
	};

	struct AFWFullSnapshot {
		ID3D11Texture2D* textures[kAFWFullTextureCount] = {};
		bool valid = false;
		uint32_t phase = 0;
		uint64_t serial = 0;
		int sourceEye = 0;
		int outputEye = 0;
		int currentOtherEye = 0;
		bool sourceFlipV = false;
		bool nativeTargetFlipV = false;
		bool currentOtherFlipV = false;
		bool sourceHasMotionVectors = false;
		bool sourceHasCameraMotionVectors = false;
		bool nativeTargetHasMotionVectors = false;
		bool nativeTargetHasCameraMotionVectors = false;
		bool currentOtherHasMotionVectors = false;
		bool currentOtherHasCameraMotionVectors = false;
		bool sourceHasFirstPersonMask = false;
		bool nativeTargetHasFirstPersonMask = false;
		bool currentOtherHasFirstPersonMask = false;
		bool bodyMotionActive = false;
		XrTime sourceDisplayTime = 0;
		XrTime nativeTargetDisplayTime = 0;
		XrPosef sourcePose = {};
		XrPosef nativeTargetPose = {};
		XrPosef currentOtherPose = {};
		XrPosef warpTargetPose = {};
		XrFovf sourceFov = {};
		XrFovf nativeTargetFov = {};
		XrFovf currentOtherFov = {};
		XrFovf warpTargetFov = {};
		float locomotion[3] = {};
		float locomotionYaw = 0.0f;
		uint64_t sourceGeneration = 0, targetGeneration = 0;
		float jitter[3][2] = {}; // source, target oracle, current other eye
		CaptureCamera cameras[3] = {};
		bool upscalerExpected = false;
		CaptureUpscaleFrame upscale[2] = {};
		WarpConstants warpConstants = {};
		WarpConstants stereoWorldConstants = {};
		WarpConstants stereoBodyConstants = {};
	};

	struct AFWCaptureAtlasConstants {
		uint32_t sourceResolution[2] = {};
		uint32_t tileResolution[2] = {};
		uint32_t motionActive = 0;
		uint32_t outputEye = 0;
		uint32_t padding[2] = {};
	};
	static_assert(sizeof(AFWCaptureAtlasConstants) == 32);

	ID3D11Texture2D* m_afwCaptureAtlas = nullptr;
	ID3D11UnorderedAccessView* m_uavAFWCaptureAtlas = nullptr;
	uint32_t m_afwCaptureTileWidth = 0;
	uint32_t m_afwCaptureTileHeight = 0;
	AFWSequenceFrame m_afwSequenceFrames[kAFWSequenceFrameCount] = {};
	AFWFullSnapshot m_afwFullSnapshots[kAFWFullSnapshotCount] = {};
	WarpConstants m_lastStereoWorldConstants[2] = {};
	WarpConstants m_lastStereoBodyConstants[2] = {};
	bool m_lastStereoConstantsValid[2] = {};
	uint32_t m_afwSequenceState = 0; // 0=warmup, 1=pre-roll, 2=motion, 3=stop candidate
	uint32_t m_afwSequencePreWrite = 0;
	uint32_t m_afwSequencePreCount = 0;
	uint32_t m_afwSequenceOnsetCount = 0;
	uint32_t m_afwSequenceTailWrite = 0;
	uint32_t m_afwSequenceTailCount = 0;
	uint32_t m_afwSequencePostCount = 0;
	uint32_t m_afwSequenceInactiveFrames = 0;
	uint64_t m_afwSequenceSerial = 0;
};
