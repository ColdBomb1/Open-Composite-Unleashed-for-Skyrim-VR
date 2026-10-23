"""Source wiring guards for boundaries the standalone D3D core cannot execute.

These supplement (not replace) AFWNativeRuntimeIntegrationTests.cpp. They assert
explicit cleanup/ordering and diagnostics gates in the real game/DLL glue.
"""
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
INPUT = ROOT / "OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src"
OC = ROOT / "OpenCompositeSkyrimVR"


def code(text):
    """Blank comments/literals, retaining character positions and newlines."""
    pattern = r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\''
    return re.sub(pattern, lambda m: re.sub(r"[^\n]", " ", m.group()), text)


def function(text, name):
    masked = code(text)
    match = re.search(r"\b" + re.escape(name) + r"\s*\([^;{}]*\)[^;{}]*\{", masked)
    if not match:
        raise AssertionError(f"No function definition: {name}")
    start = match.end()
    level = 1
    for pos in range(start, len(masked)):
        level += (masked[pos] == "{") - (masked[pos] == "}")
        if not level:
            return masked[start:pos]
    raise AssertionError(f"Unterminated function: {name}")


class RuntimeWiringTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.main = (INPUT / "Main.cpp").read_text(encoding="utf-8")
        cls.core = (INPUT / "AFWNativeMaterialTrial.h").read_text(encoding="utf-8")
        cls.oracle = (INPUT / "AFWMaterialOracle.h").read_text(encoding="utf-8")
        cls.oc = (OC / "OpenOVR/Compositor/dx11compositor.cpp").read_text(encoding="utf-8")
        cls.provider = (OC / "DrvOpenXR/ASWProvider.h").read_text(encoding="utf-8")

    def test_idle_cleanup_pauses_all_observers(self):
        body = function(self.main, "PauseNativeObserversIfIdle")
        self.assertRegex(body, r"if\s*\([^;]+nativeMaterialTrial\.Live\(\)\s*\|\|[^;]+materialOracle\.Armed\(\)\)\s*return;")
        for call in ("TechniqueProbe::Pause()", "fogTechnique.Reset()",
                     "FinalColorHooks::Pause()", "ComputeReadObserver::Pause()"):
            self.assertIn(call, body)

    def test_both_control_exports_cleanup_after_control(self):
        for name, call in (("OCUAFWMaterialOracleControlV1", "nativeMaterialTrial.Control("),
                           ("NativeRuntimeControlExport", "runtime.RuntimeControl(")):
            body = function(self.main, name)
            self.assertLess(body.index("fogTechnique.CloseWindow()"), body.index(call))
            self.assertGreater(body.index("PauseNativeObserversIfIdle()", body.index(call)), body.index(call))
        for name in ("OCUAFWNativeRuntimeControlV1", "OCUAFWNativeRuntimeControlV2"):
            self.assertIn("NativeRuntimeControlExport(control)", function(self.main, name))
        body = function(self.main, "NativeRuntimeControlExport")
        self.assertRegex(body, r"catch\s*\(\.\.\.\)\s*\{\s*runtime\.Abort\([^;]+;\s*PauseNativeObserversIfIdle\(\)")

    def test_runtime_bypasses_legacy_capture_and_benchmark(self):
        body = function(self.main, "UpdateNativeDepthTrial")
        early = re.search(r"if\s*\([^;]+RuntimeConfigured\(\)\s*&&\s*!afw_probe::nativeMaterialTrial\.DiagnosticRequested\(\)\)\s*return;", body)
        self.assertIsNotNone(early)
        for later in ("std::filesystem::current_path()", "probe.TryRequest("):
            self.assertLess(early.end(), body.index(later))

    def test_fog_owner_only_bound_after_successful_attach(self):
        body = function(self.main, "UpdateNativeDepthTrial")
        gate = body.index("nativeMaterialTrial.TechniqueHooksReady(techniqueGameplay)")
        attach = body.index("TechniqueProbe::Attach(", gate)
        failure = body.index("if (!attached)", attach)
        setter = body.index("fogTechnique.SetFrame(", failure)
        self.assertLess(gate, attach)
        self.assertRegex(body[failure:setter], r"\}\s*else\s*\{\s*afw_probe::$")
        self.assertIn("nativeMaterialTrial.Abort(", body[failure:setter])
        self.assertIn("NativeFogCandidateFrame(ctx)", body[setter:])

    def test_oracle_dispatch_and_final_pass_callbacks_are_opt_in(self):
        before = function(self.main, "BeforeNativeMaterialDispatch")
        self.assertRegex(before, r"if\s*\(afw_probe::materialOracle\.Armed\(\)\)\s*afw_probe::materialOracle\.BeforeDispatch")
        after = function(self.main, "AfterNativeMaterialDispatch")
        self.assertRegex(after, r"if\s*\([^;]+materialOracle\.Armed\(\)\)\s*afw_probe::materialOracle\.AfterDispatch")
        update = function(self.main, "UpdateNativeDepthTrial")
        self.assertRegex(update, r"if\s*\(afw_probe::materialOracle\.Armed\(\)\)\s*\{\s*if\s*\(before\)\s*afw_probe::materialOracle\.BeforeFinalPass\([^;]+;\s*else\s*afw_probe::materialOracle\.AfterFinalPass")

    def test_runtime_control_has_no_capture_or_performance_work(self):
        body = function(self.core, "RuntimeControl")
        for forbidden in ("filesystem", "oracle.", "materialOracle", "ofstream", "GpuSample", "perf_", "perfControl_", "timing."):
            self.assertNotIn(forbidden, body)
        binds = function(self.core, "ResolveRuntimeBindings")
        for forbidden in ("PerfExport", "PerfControlExport", "perf_", "perfControl_"):
            self.assertNotIn(forbidden, binds)

    def test_marker_filesystem_remains_single_startup_discovery(self):
        core = function(self.core, "Control")
        start = core.index("if(!checked_)")
        end = core.index("if(!requested_)")
        self.assertIn("std::filesystem::current_path()", core[start:end])
        self.assertNotIn("std::filesystem", core[end:])
        oracle = function(self.oracle, "Control")
        start = oracle.index("if(!requestChecked_)")
        end = oracle.index("if(!Armed())")
        self.assertIn("std::filesystem::current_path()", oracle[start:end])
        self.assertNotIn("std::filesystem", oracle[end:])

    def test_oc_diagnostics_run_before_runtime_and_frame_publication(self):
        body = function(self.oc, "OCBridge_SetAFWRenderControl")
        diagnostic = body.index("materialControl(&request)")
        runtime = body.index("UpdateAFWNativeRuntimeControl(safeToSkip")
        self.assertLess(diagnostic, runtime)
        self.assertIn("materialControl && s_materialOracleSubmit", body[runtime:])
        # The no-bridge path explicitly revokes instead of leaving last grant live.
        self.assertIn("UpdateAFWNativeRuntimeControl(false, 0, 0, false)", body)

    def test_oc_runtime_policy_requires_afw_only_without_capture(self):
        body = function(self.oc, "AFWNativeRuntimePolicy")
        self.assertIn("AFWNativeRuntimeConfiguration()", body)
        body += function(self.oc, "AFWNativeRuntimeConfiguration")
        for gate in ("safeToSkip", "status == 1", "!s_pBridge->isMainMenu", "!s_pBridge->isLoadingScreen",
                     "AFWNativeHands()", "AFWEnabled()", "AFWRenderSkip()", "AFWNativeSceneDepth()"):
            self.assertIn(gate, body)
        for exclusion in ("ASWCaptureEnabled", "DlssEnabled", "DlaaEnabled", "FsrEnabled", "FsrNativeAA"):
            self.assertIn("!oovr_global_configuration." + exclusion + "()", body)

    def test_journal_requires_qualified_layers_and_same_frame_permission(self):
        control = function(self.oc, "OCBridge_SetAFWRenderControl")
        self.assertIn("s_uiLayers.Ready(s_pBridge->afwControlSequence)", control)
        self.assertIn("uiReady && AFWJournalOnly()", control)
        self.assertIn("&& !menuBlocks", control)
        self.assertIn("InvalidateCachedFrame()", control)
        permission = function(self.oc, "OCUAFWUILayerMenuPermissionV1")
        self.assertIn("==sequence && AFWJournalOnly()", permission)
        composite = function(self.oc, "OCBridge_CompositeAFWUI")
        self.assertIn("s_uiLayers.Submitted(s_pBridge->afwControlSequence)", composite)

    def test_ui_producer_preserves_raster_and_instances_only_on_qualified_target(self):
        target = function(self.oc, "Hook_OMSetRenderTargets")
        self.assertLess(target.index("s_uiProducerBound=false"), target.index("s_uiLayers.ProducerTarget"))
        self.assertIn("isMainDS && s_uiHistoryMode", target)
        self.assertIn("activeBridgeResources.depthTexture", target)
        self.assertIn("UpdateAFWRasterScopeForTarget(ctx, isMainDS && !stereoUI)", target)
        lease = function(self.oc, "OCUAFWUIStereoProducerV1")
        self.assertIn("sequence==s_uiProducerSequence", lease)
        self.assertIn("context==s_uiProducerContext", lease)
        instances = function(self.main, "TryGetAFWRenderEye")
        self.assertIn("stereoUI(ctx,g_pBridge->afwControlSequence)", instances)
        self.assertLess(instances.index("stereoUI(ctx"), instances.index("renderEye ="))
        self.assertIn("ObserveCurrentUIOutput", function(self.oc, "OCBridge_CompositeAFWUI"))

    def test_v2_menu_resume_is_domain_and_pair_gated(self):
        body = function(self.oc, "UpdateAFWNativeRuntimeControl")
        self.assertIn("if (configurationReady || s_nativeHandsVisible) AcquireBridgeResourceSnapshot(snapshot)", body)
        self.assertIn("!afw_native_runtime::SameDomain(s_nativeRuntimeDomain, domain)", body)
        self.assertIn("if(s_nativeRuntimeRequalify) {if(!++domainEpoch)++domainEpoch;}", body)
        self.assertIn("if(recovery==1)request.eligible=0", body)
        self.assertIn("requestV2.menuRecovery=recovery", body)
        backend = (OC / "DrvOpenXR/XrBackend.cpp").read_text(encoding="utf-8")
        self.assertIn("afwSourceEye, afwMenuGate.RuntimeRecoveryState()", backend)
        self.assertIn("afwNativeRecoveryFrames == 0", backend)
        core = function(self.core, "RuntimeControl")
        self.assertIn("generation!=runtime_.Generation()||(wasActive&&!runtime_.Active())", core)
        self.assertIn("ReleaseNativeResources()", core)
        self.assertIn("BeginFrame(ctl.sequence)", core)

    def test_oc_grant_is_sequence_and_resource_validated(self):
        body = function(self.oc, "UpdateAFWNativeRuntimeControl")
        call = body.index("runtimeControl(&request)")
        self.assertLess(body.index("s_nativeRuntimeActive = false"), call)
        self.assertIn("request.eligible = baseEligible && resourceReady && !s_nativeRuntimeRequalify", body)
        self.assertLess(call, body.index("afw_native_runtime::CanActivate("))
        self.assertIn("sequence != s_nativeRuntimePreviousSequence + uint32_t(1)", body)
        self.assertIn("HistoryContinuous(s_nativeHistoryKey, current)", body)
        self.assertIn("InvalidateNativeHandsHistory()", body)
        validate = function(self.oc, "ValidateAFWNativeHistoryDomain")
        for gate in ("s_nativeHistoryFrameRejected", "sequence == s_nativeHistoryKey.sequence",
                     "SameDomain(s_nativeHistoryKey.domain, domain)", "AFWNativeRuntimePolicy("):
            self.assertIn(gate, validate)
        self.assertIn("if (!valid) InvalidateAFWNativeHistoryFrame(true)", validate)

    def test_submit_failure_revokes_all_native_history(self):
        body = code(self.oc)
        self.assertIn("if (s_nativeHandsVisible && !aswEyeCached) InvalidateAFWNativeHistoryFrame()", body)
        start = body.index("const bool domainOK=ValidateAFWNativeHistoryDomain(context,request.sequence,bridgeResources)")
        end = body.index("if(result.mask)result.mask->Release()", start)
        block = body[start:end]
        self.assertIn("domainOK && resolveHands?resolveHands", block)
        self.assertIn("afw_native_hands::Usable(request,result)", block)
        self.assertIn("CacheNativeHands(eyeIdx,context,result.mask,&depthRegion)", block)
        self.assertIn("if(!ready)InvalidateAFWNativeHistoryFrame()", block)
        revoke = function(self.oc, "InvalidateAFWNativeHistoryFrame")
        self.assertIn("s_nativeHistoryFrameRejected = true", revoke)
        self.assertIn("if (requalify && s_nativeRuntimeActive) s_nativeRuntimeRequalify = true", revoke)
        self.assertIn("InvalidateNativeHandsHistory()", revoke)

    def test_provider_invalidation_preserves_world_cache_but_clears_native_preparation(self):
        body = function(self.provider, "InvalidateNativeHandsHistory")
        for reset in ("for (auto& slot : m_slotNativeHands) slot[0] = slot[1] = false",
                      "m_preparedSourceSlot[0] = m_preparedSourceSlot[1] = -1",
                      "m_preparedTemporalAFW[0] = m_preparedTemporalAFW[1] = false"):
            self.assertIn(reset, body)
        for world in ("m_publishedSlot", "m_buildSlot", "m_slotHasCameraMV", "m_slotColor"):
            self.assertNotIn(world, body)
        self.assertIn("InvalidateNativeHandsHistory()", function(self.provider, "InvalidateCachedFrame"))


if __name__ == "__main__":
    unittest.main()
