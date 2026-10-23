"""Independently count depth ownership from original captured commands."""
import copy
import json
from pathlib import Path
import tempfile
import unittest

import afw_geometry_depth_owner as runner


class GeometryDepthCoverage(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.base=Path(self.temp.name)
        self.runtime=self.base/'runtime/test';self.runtime.mkdir(parents=True)
        write=dict(depthEnabled=True,depthWriteMask=1,stencilEnabled=False,
                   stencilWriteMask=255,frontOperations=[1,1,1],backOperations=[1,1,1])
        self.state=dict(event='state',id=1,outputs=[],depth={'resource':5,'descriptor':[45,3,0,0,0,0]},ps=None,depthStencil=write)
        self.material=copy.deepcopy(self.state);self.material.update(id=2,outputs=[{'resource':i+10} for i in range(8)],ps={'sha256':'material'})
        self.commands=[self.state,self.material]
        self.routes=[];self.materialRoutes=[]
        for frame in (10,11):
            self.commands.extend([dict(event='native_targets',frame=frame,slots=[dict(kind=1,target=0,resource=5)]),
                dict(event='command',frame=frame,kind=2,state=1),dict(event='command',frame=frame,kind=2,state=2)])
            self.routes.append(dict(event='native_geometry_route_end',frame=frame,report=dict(
                depthOnlyDelegated=1,depthOnlyPrograms={'none':1},materialDepthDelegated=1,
                materialDepthPrograms={'material':1},geometryDepthImports=1)))
            self.materialRoutes.append(dict(event='native_material_route_end',frame=frame,report=dict(
                nativeOwnerCommittedDraws=1,materialDraws=1,retainedDepthWritingDraws=0,residualDepthDraws=0,delegatedReadOnlyDraws=0)))
        self.report=dict(expectedMaterials=[dict(run='test',frame=f,draws=1) for f in (10,11)],
            streams=[dict(run='test',frame=f,report=dict(geometryDepthImports=1,residualMaterialDepthDraws=0,failures=[],mainValid=True)) for f in (10,11)])

    def tearDown(self):self.temp.cleanup()

    def collect(self):
        runner.write(self.base/'material-depth-lifecycle-report.json',self.report)
        for name,rows in [('execution.jsonl',self.commands),('compact-scene.jsonl',self.routes+self.materialRoutes)]:
            (self.runtime/name).write_text(''.join(json.dumps(r)+'\n' for r in rows))
        return runner.analyze_routes(self.base)

    def test_complete_independent_counts(self):
        result=self.collect();self.assertTrue(result['routeCoverage']);self.assertEqual(result['removedTranslatedDraws'],4)

    def test_duplicate_frame_rejected(self):
        self.routes[1]=copy.deepcopy(self.routes[0]);self.assertFalse(self.collect()['routeCoverage'])

    def test_wrong_root_not_omitted(self):
        self.state['depth']['resource']=6;self.assertFalse(self.collect()['routeCoverage'])

    def test_color_writer_not_depth_only(self):
        self.state['outputs']=[{'resource':10}];self.assertFalse(self.collect()['routeCoverage'])

    def test_stencil_writer_included(self):
        self.state['depthStencil'].update(depthWriteMask=0,stencilEnabled=True,frontOperations=[1,1,3])
        self.assertTrue(self.collect()['routeCoverage'])

    def test_readonly_view_not_counted(self):
        self.state['depth']['descriptor'][2]=3;self.assertFalse(self.collect()['routeCoverage'])

    def test_readonly_not_counted(self):
        self.state['depthStencil']['depthWriteMask']=0;self.assertFalse(self.collect()['routeCoverage'])

    def test_no_residual_fallback(self):
        self.materialRoutes[0]['report']['residualDepthDraws']=1;self.assertFalse(self.collect()['routeCoverage'])

    def test_missing_import_rejected(self):
        self.report['streams'][0]['report']['geometryDepthImports']=0;self.assertFalse(self.collect()['routeCoverage'])

    def test_missing_policy_rejected(self):
        del self.state['depthStencil']
        with self.assertRaisesRegex(AssertionError,'Missing captured native'):self.collect()


if __name__=='__main__':unittest.main()
