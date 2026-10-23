"""Cross-DLL ownership guards supplement the actual BodyProbe GPU tests."""
import unittest
from test_afw_depth_provenance_integration import INPUT, OC, function, read


class MaskPolicyWiring(unittest.TestCase):
    def test_policy_follows_native_grant_and_precedes_frame_publication(self):
        body = function(read(OC / 'OpenOVR/Compositor/dx11compositor.cpp'), 'OCBridge_SetAFWRenderControl')
        policy = body.index('policy.scopeOnly =')
        self.assertLess(body.index('UpdateAFWNativeRuntimeControl(safeToSkip'), policy)
        self.assertLess(policy, body.index('InterlockedIncrement('))
        guards = body[policy:body.index('control.nativeEyeBits', policy)]
        for required in ('collectPlayer', 's_nativeRuntimeActive', 's_nativeHandsVisible',
                         's_nativeMaterialSequence == control.sequence', '!s_materialOracleFrame',
                         'NativeCaptureArmed()', 's_menuBoundaryActive', 'playerPolicy(&policy) == S_OK'):
            self.assertIn(required, guards)

    def test_native_mask_failure_still_invalidates(self):
        text = read(OC / 'OpenOVR/Compositor/dx11compositor.cpp')
        start = text.index('// Native hands are the FINAL mask producer')
        native = text[start:text.index('// For eye 0:', start)]
        for required in ('ValidateAFWNativeHistoryDomain(', 'afw_native_hands::Usable(',
                         'CacheNativeHands(', 'if(!ready)InvalidateAFWNativeHistoryFrame()'):
            self.assertIn(required, native)
        self.assertNotIn('if (s_afwPlayerScopeOnly)', native)

    def test_player_routing_retains_live_scope(self):
        body = function(read(INPUT / 'Main.cpp'), 'TryNativeSceneDepthDraw')
        self.assertIn('afw_probe::body.PlayerScope()', body)
        self.assertNotIn('ScopeOnly', body)
        export = function(read(INPUT / 'Main.cpp'), 'OCUAFWPlayerMaskPolicyV1')
        self.assertIn('afw_probe::body.MaskPolicy(*policy)', export)


if __name__ == '__main__':
    unittest.main()
