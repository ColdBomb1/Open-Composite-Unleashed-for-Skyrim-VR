import unittest
from afw_engine_eye_report import summarize

def fixture():
    lines = []
    serial = 0
    for phase in range(5):
        candidate = phase in (1, 2, 4)
        lines.append(f'AFW EngineEye phase={phase} candidate={str(candidate).lower()} beginTickMs={1000+phase*1000} frame={phase*256} taggedVS=12 taggedPS=15')
        if phase == 4:
            continue
        for sample in range(20):
            serial += 1
            lines.append(f'AFW EngineEye appGpu serial={serial} beginTickMs={1200+phase*1000+sample*25} gpuMs={9 if candidate else 10}')
        for eye in range(2):
            for sample in range(8):
                lines.append(f'AFW EngineEye sample seq={sample+phase*256} eye={eye} phase={phase} candidate={str(candidate).lower()} worldCpuMs=1 iaVertices=3 iaPrimitives=1 vs=3 gs=0 ps=10 eligible=10 mono={10 if candidate else 0} confirmedMono={10 if candidate else 0}')
    return '\n'.join(lines)

class ReportTests(unittest.TestCase):
    def test_valid_abba(self):
        result = summarize(fixture())
        self.assertTrue(result['validComparison'], result['invalidReasons'])
        self.assertEqual(result['comparison']['savedMs'], 1)
        self.assertEqual(result['comparison']['savedPercent'], 10)
    def test_incomplete_never_invents_comparison(self):
        result = summarize('')
        self.assertFalse(result['validComparison'])
        self.assertIsNone(result['comparison'])
    def test_shader_changes_invalidate(self):
        self.assertFalse(summarize(fixture().replace('taggedVS=12', 'taggedVS=13', 1))['validComparison'])
    def test_unconfirmed_draw_invalidates(self):
        self.assertFalse(summarize(fixture().replace('confirmedMono=10', 'confirmedMono=0', 1))['validComparison'])
    def test_interruption_invalidates(self):
        self.assertFalse(summarize(fixture()+'\nAFW EngineEye profile aborted: interrupted')['validComparison'])
    def test_restart_uses_only_new_complete_attempt(self):
        old = fixture().replace('gpuMs=9', 'gpuMs=2')
        result = summarize(old+'\nAFW EngineEye profile restart attempt=1\n'+fixture())
        self.assertTrue(result['validComparison'], result['invalidReasons'])
        self.assertEqual(result['discardedAttempts'], 1)
        self.assertEqual(result['comparison']['savedMs'], 1)
    def test_incomplete_restart_cannot_reuse_old_results(self):
        result = summarize(fixture()+'\nAFW EngineEye profile restart attempt=1\n')
        self.assertFalse(result['validComparison'])
        self.assertIsNone(result['comparison'])
    def test_restart_cannot_erase_runtime_draw_failure(self):
        result = summarize('AFW EngineEye unexpected instanced draw\nAFW EngineEye profile restart attempt=1\n'+fixture())
        self.assertFalse(result['validComparison'])

if __name__ == '__main__':
    unittest.main()
