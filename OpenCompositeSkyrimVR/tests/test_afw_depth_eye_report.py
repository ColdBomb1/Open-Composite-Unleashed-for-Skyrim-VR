import unittest
from unittest.mock import patch
from afw_depth_eye_report import depth_report
from test_afw_early_eye_report import lifecycle


def logs():
    lines = ['AFW DepthEye V1 ready=true', 'AFW EarlyEye V1 ready=true', 'AFW EarlyDepth hooks ready=true']
    for phase in range(4):
        for i in range(6):
            seq = 100+phase*100+i
            token = seq+500
            c = phase in (1, 2)
            lines += lifecycle(token, seq, phase)[:4]
            lines += [f'AFW DepthEye sample token={token} seq={seq} eye={seq&1} phase={phase} attempt=0 candidate={str(c).lower()} scopes=1 rejected=0 qualified=12 mono={12 if c else 0} utility=5 trees=7 retained=3 indexed={5 if c else 0} instanced={7 if c else 0} failures=0 flushes=20 transitions={4 if c else 0} stateFailures=0 restored=true shaders=23 utilityIndexWork={150 if c else 300} treeIndexWork={350 if c else 700}',
                      f'AFW Attribution frame token={token} seq={seq} eye={seq&1} phase={phase} attempt=0 valid=1']
    return '\n'.join(lines)


class DepthEyeReportTests(unittest.TestCase):
    def report(self, source=None, valid=True):
        frame = dict(validFrameProfile=valid, attempt='0', diagnosticScopes={k:dict(stereoDepthDiagnosticMs=.6,singleDepthDiagnosticMs=.4) for k in ('depth_prepass','other_world','light_projection','shadow_masks')})
        with patch('afw_depth_eye_report.frame_report', return_value=frame):
            return depth_report(logs() if source is None else source, '')

    def test_complete(self):
        r = self.report()
        self.assertTrue(r['validDepthTrial'],r['invalidReasons'])
        self.assertEqual(r['joinedSamples']['0/0'],3)
        self.assertAlmostEqual(r['matchedStageCosts']['depth_prepass']['savedMs'],.2)

    def test_bad_frame(self):
        r = self.report(valid=False)
        self.assertFalse(r['validDepthTrial'])
        self.assertIsNone(r['matchedStageCosts'])

    def test_wrong_scope_or_policy(self):
        for old,new in [('ready=true','ready=false'),('candidate=false','candidate=true'),('scopes=1','scopes=0'),('rejected=0','rejected=1'),('qualified=12','qualified=11'),('mono=12','mono=11'),('utility=5','utility=0'),('trees=7','trees=0'),('retained=3','retained=0'),('indexed=5','indexed=0'),('instanced=7','instanced=6'),('failures=0','failures=1'),('stateFailures=0','stateFailures=1'),('restored=true','restored=false'),('transitions=4','transitions=3'),('shaders=23','shaders=0')]:
            with self.subTest(new=new):
                r=self.report(logs().replace(old,new,1));self.assertFalse(r['validDepthTrial']);self.assertIsNone(r['matchedStageCosts'])

    def test_bad_lifecycle(self):
        for old,new in [('valid=true','valid=false'),('entrySeq=99','entrySeq=100'),('currentEye=1','currentEye=0'),('advances=1','advances=2'),('released=true','released=false'),('depths=1','depths=2'),('worlds=1','worlds=0'),('eye=0','eye=1')]:
            with self.subTest(new=new):self.assertFalse(self.report(logs().replace(old,new,1))['validDepthTrial'])

    def test_missing_duplicate_or_orphan(self):
        for marker in ('AFW EarlyEye reserve','AFW EarlyEye depth','AFW EarlyEye world','AFW EarlyEye release','AFW DepthEye sample','AFW Attribution frame'):
            line=next(x for x in logs().splitlines() if marker in x)
            for replacement in ('',line+'\n'+line):
                with self.subTest(marker=marker):self.assertFalse(self.report(logs().replace(line,replacement,1))['validDepthTrial'])
        self.assertFalse(self.report(logs().replace('sample token=600','sample token=999',1))['validDepthTrial'])

    def test_audit_contamination(self):
        self.assertFalse(self.report(logs()+'\nAFW EarlyDepth sample token=600 draws=10')['validDepthTrial'])

    def test_stereo_instances_were_actually_removed(self):
        for field,value in (('utilityIndexWork','150'),('treeIndexWork','350')):
            self.assertFalse(self.report(logs().replace(field+'='+value,field+'='+str(int(value)*2)))['validDepthTrial'])

    def test_restarts(self):
        self.assertTrue(self.report('AFW EarlyEye reserve token=0\nAFW Attribution restart attempt=0\n'+logs())['validDepthTrial'])


if __name__ == '__main__':unittest.main()
