import unittest
from unittest.mock import patch
from afw_vegetation_eye_report import vegetation_report


def logs():
    lines = ['AFW VegetationEye V1 ready=true depth=stereo world=scene_all_phases vegetation=ABBA build=V55']
    for phase in range(4):
        for i in range(6):
            seq = 100+phase*100+i
            lines.append(f'AFW Attribution frame seq={seq} eye={seq&1} phase={phase} attempt=0 token={seq+1000} valid=1')
            for family in (32,64):
                candidate = phase in (1,2)
                lines.append(f'AFW VegetationEye sample token={seq+1000} seq={seq} eye={seq&1} phase={phase+60} attempt=0 candidate={str(candidate).lower()} scene=true family={family} draws=10 mono={10 if candidate else 0} indexWork={500 if candidate else 1000} indexed=0 instanced=10 failures=0 restored=true shaders=25')
    return '\n'.join(lines)


class VegetationReportTests(unittest.TestCase):
    def report(self, source=None, valid=True):
        frame = dict(validFrameProfile=valid,attempt='0',diagnosticScopes={k:dict(stereoVegetationDiagnosticMs=4.,singleVegetationDiagnosticMs=3.5) for k in ('other_world','depth_prepass','light_projection')})
        with patch('afw_vegetation_eye_report.frame_report',return_value=frame):
            return vegetation_report(logs() if source is None else source,'')

    def test_valid(self):
        r=self.report();self.assertTrue(r['validVegetationTrial'],r['invalidReasons'])
        self.assertEqual(r['submittedWork']['32']['totalWorkRatio'],.5)
        self.assertEqual(r['matchedStageCosts']['other_world']['savedMs'],.5)

    def test_invalid_frame(self):
        self.assertFalse(self.report(valid=False)['validVegetationTrial'])

    def test_bad_state_or_coverage(self):
        for old,new in [('token=1100','token=99'),('candidate=false','candidate=true'),('scene=true','scene=false'),('failures=0','failures=1'),('restored=true','restored=false'),('mono=10','mono=0'),('draws=10','draws=0'),('indexWork=500','indexWork=0'),('instanced=10','instanced=0'),('shaders=25','shaders=0')]:
            with self.subTest(new=new):self.assertFalse(self.report(logs().replace(old,new,1))['validVegetationTrial'])

    def test_missing_or_duplicate(self):
        for marker in ('AFW VegetationEye sample','AFW Attribution frame'):
            line=next(x for x in logs().splitlines() if marker in x)
            for replacement in ('',line+'\n'+line):
                self.assertFalse(self.report(logs().replace(line,replacement,1))['validVegetationTrial'])

    def test_no_work_reduction(self):
        r=self.report(logs().replace('indexWork=500','indexWork=1000'))
        self.assertFalse(r['validVegetationTrial']);self.assertIsNone(r['matchedStageCosts'])

    def test_culling_feedback_not_hidden_by_per_draw_normalization(self):
        lines=[]
        for line in logs().splitlines():
            if 'candidate=true' in line:
                line=line.replace('draws=10','draws=20').replace('mono=10','mono=20').replace('instanced=10','instanced=20').replace('indexWork=500','indexWork=1000')
            lines.append(line)
        r=self.report('\n'.join(lines))
        self.assertFalse(r['validVegetationTrial'])
        self.assertEqual(r['submittedWork']['32']['perDrawRatio'],.5)
        self.assertEqual(r['submittedWork']['32']['totalWorkRatio'],1)

    def test_depth_treatment_or_audit_rejected(self):
        for extra in ('AFW DepthEye V1 ready=true','AFW EarlyDepth row token=1'):
            self.assertFalse(self.report(logs()+'\n'+extra)['validVegetationTrial'])

    def test_restarted_attempt(self):
        self.assertTrue(self.report('AFW VegetationEye sample rubbish\nAFW Attribution restart attempt=0\n'+logs())['validVegetationTrial'])


if __name__=='__main__':unittest.main()
