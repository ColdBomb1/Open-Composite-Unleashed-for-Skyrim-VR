"""Source-wiring regressions for the passive v23 depth provenance probe.

These checks complement the D3D capture fixtures. They do not execute Skyrim,
prove the meaning of a particular shader, or certify complete writer coverage.
"""
from pathlib import Path
import re
import unittest


WORKSPACE = Path(__file__).resolve().parents[2]
OC = WORKSPACE / "OpenCompositeSkyrimVR"
CURATED = OC / "build_capture_review_source" / "OpenCompositeSkyrimVR"
INPUT = WORKSPACE / "OpenCompositeInput- Skyrim SKSE" / "OpenCompositeInput" / "src"


def read(path):
    return path.read_text(encoding="utf-8-sig")


def cpp_mask(source):
    """Keep offsets/braces while masking comments and ordinary C++ literals."""
    pattern = r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\''
    return re.sub(pattern, lambda m: "".join("\n" if c == "\n" else " " for c in m[0]), source)


def balanced(mask, start, left, right):
    depth = 0
    for index in range(start, len(mask)):
        if mask[index] == left:
            depth += 1
        elif mask[index] == right:
            depth -= 1
            if not depth:
                return index + 1
    raise AssertionError(f"Unclosed {left} at {start}")


def function(source, name):
    mask = cpp_mask(source)
    for match in re.finditer(r"\b" + re.escape(name) + r"\s*\(", mask):
        arguments = mask.index("(", match.start())
        end = balanced(mask, arguments, "(", ")")
        following = re.match(r"\s*(?:const\s*)?(?:noexcept\s*)?\{", mask[end:])
        if following:
            start = end + following.end() - 1
            return source[start:balanced(mask, start, "{", "}")]
    raise AssertionError(f"Function definition not found: {name}")


class DepthProvenanceIntegrationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.main = read(INPUT / "Main.cpp")
        cls.trial = read(INPUT / "AFWNativeMaterialTrial.h")
        cls.oc = [read(root / "OpenOVR/Compositor/dx11compositor.cpp") for root in (OC, CURATED)]

    def test_passive_contract_mirrors_match(self):
        paths = [root / "OpenOVR/Compositor/AFWDepthProvenanceContract.h" for root in (OC, CURATED)]
        text = read(paths[0])
        self.assertEqual(text, read(paths[1]))
        self.assertIn('"OCUAFWDepthProvenanceActiveV1"', text)
        self.assertIn('"OCUAFWDepthProvenanceObserveV1"', text)
        self.assertRegex(text, r"using ActiveFn\s*=\s*bool\(__cdecl\*\)\(ID3D11DeviceContext\*, uint32_t\)")
        self.assertRegex(text, r"using ObserveFn\s*=\s*void\(__cdecl\*\)\(ID3D11DeviceContext\*, uint32_t, uint32_t\)")
        self.assertNotIn("ControlExport", text)
        self.assertNotIn("HRESULT", text)

    def test_capture_implementation_mirrors_match(self):
        self.assertEqual(read(OC / "OpenOVR/Compositor/AFWDepthProvenanceCapture.h"),
                         read(CURATED / "OpenOVR/Compositor/AFWDepthProvenanceCapture.h"))

    def test_new_compositor_boundaries_match_both_mirrors(self):
        for name in ("UpdateAFWDepthProvenanceControl", "OCUAFWDepthProvenanceActiveV1",
                     "OCUAFWDepthProvenanceObserveV1", "OCUAFWNativeSceneDepthDrawV1"):
            with self.subTest(function=name):
                self.assertEqual(function(self.oc[0], name), function(self.oc[1], name))

    def test_capture_observes_already_published_policy(self):
        for source in self.oc:
            body = function(source, "OCBridge_SetAFWRenderControl")
            point = body.index("UpdateAFWDepthProvenanceControl(")
            self.assertGreater(point, body.index("UpdateAFWNativeRuntimeControl("))
            self.assertGreater(point, body.index("InterlockedIncrement("))
            self.assertIn("safeToSkip && s_nativeRuntimeActive && s_nativeHandsVisible", body[point:point+250])
            self.assertNotRegex(body[point:], r"\bsafeToSkip\s*=")

    def test_absent_marker_stops_frame_resource_work(self):
        for source in self.oc:
            body = function(source, "UpdateAFWDepthProvenanceControl")
            gate = body.index("if (!s_depthProvenanceCapture.NeedsControl()) return;")
            self.assertLess(gate, body.index("ReuseOrAcquireBridgeResourceSnapshot"))
            self.assertLess(gate, body.index("GetModuleFileNameW"))
            self.assertIn("sequence, worldEye", body)
            self.assertNotIn("safeToSkip =", body)
            self.assertNotIn("Invalidate", body)

    def test_observer_identity_published_only_after_gpu_owner_claim(self):
        for source in self.oc:
            body = function(source, "UpdateAFWDepthProvenanceControl")
            begin = body.index("s_depthProvenanceCapture.BeginFrame(")
            owner = body.index("if (!s_depthProvenanceCapture.OnOwnerThread()) return;")
            self.assertLess(begin, owner)
            self.assertLess(owner, body.index("s_depthProvenanceContext = captureContext;"))
            self.assertLess(owner, body.index("s_depthProvenanceSequence = sequence;"))
            self.assertIn("if (s_depthProvenanceCapture.OnOwnerThread()) s_depthProvenanceContext = nullptr;", body)

    def test_startup_discovery_does_not_own_gpu_callbacks(self):
        header = read(OC / "OpenOVR/Compositor/AFWDepthProvenanceCapture.h")
        for name in ("ObserveDraw", "FinalDepth", "Poll"):
            body = function(header, name)
            self.assertIn("!OwnerCall()", body)
            self.assertNotIn("PrepareOwner(", body)
        prepare = function(header, "PrepareOwner")
        self.assertLess(prepare.index("eligible?DomainReason("), prepare.index("ownerThread_.store("))
        self.assertLess(prepare.index("if(reason!=12)"), prepare.index("ownerThread_.store("))
        self.assertIn("if(eligible && !startupRejectionWritten_)", prepare)
        self.assertIn('WriteStartup("domain_rejected")', prepare)
        self.assertIn("startupGate_.test_and_set(std::memory_order_acquire)", prepare)
        self.assertIn("now-armedAt_>=180000", prepare)
        owner_call = function(header, "OwnerCall")
        self.assertNotIn("ownerThread_.store", owner_call)
        self.assertNotIn("compare_exchange", owner_call)

    def test_capture_state_does_not_drive_render_gates(self):
        for source in self.oc:
            for name in ("AFWNativeRuntimePolicy", "AFWRasterSuppressionRequested", "AFWSingleEyeRenderActive"):
                with self.subTest(function=name):
                    self.assertNotIn("depthProvenance", function(source, name))
        self.assertNotIn("NativeDepthProvenance.request", self.trial)
        self.assertNotIn("afw_depth_provenance", self.trial)

    def test_retained_original_is_observed_inside_issue_exactly_once(self):
        for source in self.oc:
            body = function(source, "OCUAFWNativeSceneDepthDrawV1")
            self.assertIn("afw_scene_depth::RequestV1 observed = *request;", body)
            self.assertIn("if (OCUAFWDepthProvenanceActiveV1(ctx, request->sequence))", body)
            self.assertEqual(body.count("call.original->draw(call.original->user);"), 1)
            self.assertEqual(body.count("afw_scene_depth::Issue("), 1)
            self.assertIn("afw_scene_depth::Issue(ctx,observed,s_afwLastRequestedRasterizer", body)
            self.assertLess(body.index("afw_scene_depth::Classify("), body.index("observed.draw ="))
            self.assertLess(body.index("s_depthProvenanceCapture.ObserveDraw("), body.index("call.original->draw("))

    def test_public_observer_rechecks_context_sequence_and_kind(self):
        for source in self.oc:
            active = function(source, "OCUAFWDepthProvenanceActiveV1")
            self.assertIn("ctx == s_depthProvenanceContext", active)
            self.assertIn("sequence == s_depthProvenanceSequence", active)
            observe = function(source, "OCUAFWDepthProvenanceObserveV1")
            self.assertIn("!OCUAFWDepthProvenanceActiveV1(ctx, sequence) || kind > 5", observe)
            self.assertEqual(observe.count("ObserveDraw("), 1)
            self.assertIn("ObserveDraw(ctx, false", observe)
            self.assertNotIn("Issue(", observe)

    def test_input_helper_is_observation_not_routing_or_gpu_work(self):
        body = function(self.main, "ObserveWorldDepthProvenance")
        for guard in ("ctx != g_setupGeomCtx", "nativeSceneDepth.utility", "body.PlayerScope()",
                      "nativePlayerReplayDepth", "nativeSceneDepthIssuing"):
            self.assertIn(guard, body)
        self.assertIn("sequence != previousSequence", body)
        self.assertIn("active(ctx, sequence)", body)
        self.assertIn("if (enabled) observe(ctx, sequence", body)
        for operation in ("Replay(", "Issue(", "Draw(", "Dispatch(", "CopyResource(",
                          "CopySubresourceRegion(", "Map(", "GetPredication(", "OMGet", "VSGet", "PSGet",
                          "MH_CreateHook", "afwRenderSkipEnabled ="):
            self.assertNotIn(operation, body)

    def test_foreign_thread_cannot_read_owner_capture_state(self):
        header = read(OC / "OpenOVR/Compositor/AFWDepthProvenanceCapture.h")
        self.assertIn("OnOwnerThread() && recording_", function(header, "Active"))
        control = function(header, "NeedsControl")
        self.assertLess(control.index("owner!=GetCurrentThreadId()"), control.index("return !attempted_"))
        ordinary = function(self.main, "ObserveWorldDepthProvenance")
        for variable in ("active", "observe", "previousSequence", "enabled"):
            self.assertRegex(ordinary, r"static thread_local [^;\n]*\b" + variable + r"\s*=")
        for source in self.oc:
            active = function(source, "OCUAFWDepthProvenanceActiveV1")
            self.assertLess(active.index("s_depthProvenanceCapture.Active()"), active.index("ctx == s_depthProvenanceContext"))

    def test_ordinary_observation_runs_after_native_exceptions(self):
        body = function(self.main, "TryNativeSceneDepthDraw")
        point = body.index("ObserveWorldDepthProvenance(ctx, draw);")
        self.assertLess(body.index("nativePlayerReplayDepth || afw_probe::nativeSceneDepthIssuing"), point)
        self.assertLess(body.index("TryNativeImageSpaceDraw(ctx,draw)"), point)
        self.assertLess(body.index("nativeMaterialTrial.TryShadow("), point)
        self.assertLess(body.index("nativeMaterialTrial.Try("), point)
        self.assertGreater(body.index("return afw_probe::nativeSceneDepth.Try("), point)
        self.assertNotIn("if (ObserveWorldDepthProvenance", body)

    def test_final_depth_capture_is_gated_and_precedes_cache(self):
        for source in self.oc:
            guard = "if (aswDepthSrc && OCUAFWDepthProvenanceActiveV1(context, s_pBridge->afwControlSequence))"
            begin = source.index(guard)
            masked = cpp_mask(source)
            brace = masked.index("{", begin)
            end = balanced(masked, brace, "{", "}")
            body = source[brace:end]
            self.assertIn("s_depthProvenanceCapture.FinalDepth(", body)
            self.assertIn("aswDepthSrc, facts.str()", body)
            self.assertIn("not_native_world_goal=1", body)
            self.assertNotIn("Invalidate", body)
            self.assertNotIn("Dispatch(", body)
            self.assertNotIn("Draw(", body)
            self.assertLess(begin, source.index("g_aswProvider->CacheFrame(", end))

    def test_capture_stays_bounded_and_does_not_claim_per_draw_depth(self):
        header = read(OC / "OpenOVR/Compositor/AFWDepthProvenanceCapture.h")
        self.assertIn('"NativeDepthProvenance.request"', header)
        prepare = function(header, "PrepareOwner")
        self.assertIn("if(!attempted_)", prepare)
        self.assertIn("Arm(gameRoot);", prepare)
        self.assertIn("if(!armed_){if(Busy())Poll(ctx);return;}", header)
        self.assertIn("Budget=16ull<<20", header)
        self.assertIn("Due{10000,12000}", header)
        self.assertIn("per_draw_before_after_depth=0", header)
        self.assertIn("complete_producer_coverage=0", header)
        self.assertIn("observer_records_may_repeat_original_draw=1", header)
        self.assertIn("counters=observer_invocations_not_unique_gpu_draws", header)
        self.assertIn("D3D11_ASYNC_GETDATA_DONOTFLUSH", header)
        self.assertIn("D3D11_MAP_FLAG_DO_NOT_WAIT", header)
        self.assertNotIn("->Flush(", cpp_mask(header))


if __name__ == "__main__":
    unittest.main()
