import unittest
from afw_deferred_coordinates import OLD, NEW, patch


class DeferredCoordinatesTests(unittest.TestCase):
    def test_exact_source_contract(self):
        self.assertEqual(patch('before\n'+OLD+'\nafter'),'before\n'+NEW+'\nafter')

    def test_missing_contract_rejected(self):
        with self.assertRaises(AssertionError):patch('changed source')

    def test_ambiguous_contract_rejected(self):
        with self.assertRaises(AssertionError):patch(OLD+'\n'+OLD)

    def test_native_branch_and_no_storage_change(self):
        self.assertIn('#else\n'+OLD+'\n#endif',NEW)
        self.assertIn('uint2 nativePixel = dispatchID.xy;',NEW)
        self.assertIn('uint eyeIndex = (uv.x >= 0.5) ? 1 : 0;',NEW)
        self.assertNotIn('dispatchID.x =',NEW)


if __name__=='__main__':unittest.main()
