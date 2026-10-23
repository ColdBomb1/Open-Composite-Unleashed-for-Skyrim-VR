import copy
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch
from afw_native_water_controls import accept
import afw_native_water_controls as controls


def fixture():
    expected={};rows=[]
    for frame in (1,2):
        e=dict(pixels=100,water_material=dict(draws=3,programs={'water':3}),water_blend=dict(draws=1,programs={'blend':1}))
        expected['run',frame]=e
        stages=[]
        for name,n in (('water_material',1),('water_blend',2)):
            stages.append(dict(stage=name,draws=e[name]['draws'],referenceDraws=2*e[name]['draws'],programs=e[name]['programs'],captured=True,
                results=[dict(eye=i,output=j,available=True,comparison=dict(available=True,changedBytes=0)) for i in (0,1) for j in range(n)]))
        rows.append(('run',dict(event='native_water_control_end',frame=frame,results=stages,
            report=dict(failure='',nativeColorSeeds=0,referenceUsedByProduction=False,imageCopies=20,depthCopies=1,
                readbackBytes=3200,readbackBudget=4096,allocatedBytes=2000,memoryBudget=4096))))
    return rows,expected


class WaterControls(unittest.TestCase):
    def run_case(self,change=None,forward=True):
        r,e=fixture()
        if change:change(r,e)
        return accept(r,e,forward)

    def test_complete_exact(self):
        r=self.run_case();self.assertTrue(r['complete']);self.assertTrue(r['exact']);self.assertFalse(r['wholePipelineReady'])
    def test_difference_preserved(self):
        r=self.run_case(lambda r,e:r[0][1]['results'][0]['results'][0]['comparison'].update(changedBytes=4))
        self.assertTrue(r['complete']);self.assertFalse(r['exact'])
    def test_missing_eye(self):self.assertFalse(self.run_case(lambda r,e:r[0][1]['results'][1]['results'].pop())['complete'])
    def test_missing_draw(self):self.assertFalse(self.run_case(lambda r,e:r[0][1]['results'][0].update(draws=2))['complete'])
    def test_native_seed(self):self.assertFalse(self.run_case(lambda r,e:r[0][1]['report'].update(nativeColorSeeds=1))['complete'])
    def test_budget(self):self.assertFalse(self.run_case(lambda r,e:r[0][1]['report'].update(readbackBudget=100))['complete'])
    def test_duplicate(self):self.assertFalse(self.run_case(lambda r,e:r.append(copy.deepcopy(r[0])))['complete'])
    def test_program_mismatch(self):self.assertFalse(self.run_case(lambda r,e:r[0][1]['results'][0].update(programs={'other':3}))['complete'])
    def test_forward_failure(self):self.assertFalse(self.run_case(forward=False)['complete'])
    def test_only_selected_color_frames(self):
        with TemporaryDirectory() as folder:
            root=Path(folder);run=root/'runtime'/'run';run.mkdir(parents=True);(run/'execution.jsonl').write_text('')
            frames={('run',i):{} for i in (1,2,3)}
            rows=[('run',dict(event='frame_end',frame=i,colorFrame=i<3,colorPhase=4)) for i in (1,2,3)]
            with patch.object(controls,'events',return_value=rows),patch.object(controls,'census',return_value=frames):
                self.assertEqual(set(controls.expected(root)),{('run',1),('run',2)})


if __name__=='__main__':unittest.main()
