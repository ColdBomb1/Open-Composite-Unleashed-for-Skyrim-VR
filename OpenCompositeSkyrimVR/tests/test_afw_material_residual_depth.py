"""Independent native-command coverage for color omission and depth residuals."""
import contextlib
import copy
import io
import json
from pathlib import Path
import tempfile
import unittest

import afw_material_residual_depth as runner


class MaterialResidualCoverage(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.prior=runner.BASE;runner.BASE=Path(self.temp.name)
        self.runtime=runner.BASE/'runtime/test';self.runtime.mkdir(parents=True)
        self.policy=dict(depthEnabled=True,depthWriteMask=0,stencilEnabled=False,
            stencilWriteMask=255,frontOperations=[1,1,1],backOperations=[1,1,1])
        self.readonly=dict(event='state',id=1,outputs=[{'resource':i} for i in range(8)],
            ps={'sha256':'readonly'},depthStencil=self.policy)
        self.writable=copy.deepcopy(self.readonly);self.writable['id']=2
        self.writable['ps']['sha256']='writable';self.writable['depthStencil']['depthWriteMask']=1
        self.commands=[self.readonly,self.writable]+[dict(event='command',frame=f,kind=2,state=s)
            for f in (8,10,11) for s in (1,2)]
        self.routes=[dict(event='native_material_route_end',frame=f,report=dict(
            materialDraws=2,nativeOwnerCommittedDraws=2,delegatedReadOnlyDraws=1,retainedDepthWritingDraws=0,
            delegatedPrograms={'readonly':1},residualDepthDraws=1,residualDepthPrograms={'writable':1})) for f in (10,11)]
        self.material=dict(expectedMaterials=[dict(run='test',frame=f,draws=2) for f in (10,11)],
            missingPrograms=[],comparisons=[{'available':True}],streams=[dict(run='test',frame=f,
                report=dict(residualMaterialDepthDraws=1,residualMaterialDepthPrograms={'writable':1},failures=[])) for f in (10,11)])
        runner.write(runner.BASE/'screen-shadow-isolation-report.json',{'diagnosticComplete':True})

    def tearDown(self):
        runner.BASE=self.prior;self.temp.cleanup()

    def collect(self):
        runner.write(runner.BASE/'material-depth-lifecycle-report.json',self.material)
        for name,rows in [('execution.jsonl',self.commands),('compact-scene.jsonl',self.routes)]:
            (self.runtime/name).write_text(''.join(json.dumps(r)+'\n' for r in rows))
        with contextlib.redirect_stdout(io.StringIO()):runner.collect_material_routes()
        return runner.read(runner.BASE/'material-residual-depth-report.json')

    def test_uncaptured_frame_does_not_pollute_counts(self):
        result=self.collect();self.assertTrue(result['complete'])
        self.assertEqual(result['translatedMaterialShadingDrawsRemoved'],4)

    def test_duplicate_frame_cannot_replace_missing_frame(self):
        self.routes[1]=copy.deepcopy(self.routes[0]);self.assertFalse(self.collect()['complete'])

    def test_writable_cannot_claim_readonly_omission(self):
        self.policy['depthWriteMask']=1;self.assertFalse(self.collect()['complete'])

    def test_stencil_mutation_requires_residual(self):
        self.policy.update(stencilEnabled=True,frontOperations=[1,1,3]);self.assertFalse(self.collect()['complete'])

    def test_missing_policy_not_assumed_readonly(self):
        del self.readonly['depthStencil']
        with self.assertRaisesRegex(AssertionError,'Missing independent native'):self.collect()

    def test_legacy_full_material_not_accepted(self):
        self.routes[0]['report']['retainedDepthWritingDraws']=1;self.assertFalse(self.collect()['complete'])

    def test_missing_actual_residual_not_accepted(self):
        self.material['streams'][0]['report']['residualMaterialDepthDraws']=0;self.assertFalse(self.collect()['complete'])


if __name__=='__main__':unittest.main()
