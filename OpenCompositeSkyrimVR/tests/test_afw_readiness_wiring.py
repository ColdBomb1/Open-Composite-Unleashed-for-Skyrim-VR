"""Cover the game hook boundary omitted by V34's readiness fixtures."""
import unittest
from test_afw_depth_provenance_integration import INPUT, function, read


class ReadinessWiring(unittest.TestCase):
    def test_utility_uses_depth_specific_gate_before_original_setup(self):
        hook = function(read(INPUT / "Main.cpp"), "Hook_NativeUtilitySetup")
        # The isolation-only branch deliberately bypasses AFW collectors and
        # returns. Check the retained-depth gate in the actual AFW branch.
        isolation = hook[:hook.index("UpdateNativeDepthTrial(")]
        self.assertIn("if(afw_engine::IsolationClient::Mode())", isolation)
        self.assertIn("return;", isolation)
        hook = hook[hook.index("UpdateNativeDepthTrial("):]
        gate = "nativeMaterialTrial.RetainSceneDepth(g_setupGeomCtx,g_pBridge->afwControlSequence)"
        self.assertIn(gate, hook)
        self.assertLess(hook.index("UpdateNativeDepthTrial("), hook.index(gate))
        self.assertLess(hook.index(gate), hook.index("g_origNativeUtilitySetup("))
        self.assertNotIn("nativeMaterialTrial.Retain()", hook)


if __name__ == "__main__":
    unittest.main()
