"""Regression checks for independent native-command coverage of omitted draws."""
import contextlib
import copy
import io
import json
from pathlib import Path
import tempfile
import unittest

import afw_material_sole_writer as runner


class MaterialRouteCoverage(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.prior_base = runner.BASE
        runner.BASE = Path(self.temp.name)
        self.runtime = runner.BASE / 'runtime/test'
        self.runtime.mkdir(parents=True)
        self.policy = dict(depthEnabled=True, depthWriteMask=0, stencilEnabled=False,
                           stencilWriteMask=255, frontOperations=[1, 1, 1], backOperations=[1, 1, 1])
        self.state = dict(event='state', id=1, outputs=[{'resource': x} for x in range(8)],
                          ps={'sha256': 'material'}, depthStencil=self.policy)
        self.commands = [self.state] + [dict(event='command', frame=f, kind=2, state=1) for f in (8, 10, 11)]
        self.routes = [dict(event='native_material_route_end', frame=f,
                            report=dict(materialDraws=1, nativeOwnerCommittedDraws=1,
                                        delegatedReadOnlyDraws=1, retainedDepthWritingDraws=0,
                                        delegatedPrograms={'material': 1})) for f in (10, 11)]
        runner.write(runner.BASE / 'material-depth-lifecycle-report.json', dict(
            expectedMaterials=[dict(run='test', frame=f, draws=1) for f in (10, 11)],
            missingPrograms=[], comparisons=[{'available': True}]))
        runner.write(runner.BASE / 'screen-shadow-isolation-report.json', {'diagnosticComplete': True})

    def tearDown(self):
        runner.BASE = self.prior_base
        self.temp.cleanup()

    def collect(self):
        for name, rows in [('execution.jsonl', self.commands), ('compact-scene.jsonl', self.routes)]:
            (self.runtime / name).write_text(''.join(json.dumps(r) + '\n' for r in rows))
        with contextlib.redirect_stdout(io.StringIO()):
            runner.collect_material_routes()
        return runner.read(runner.BASE / 'material-sole-writer-report.json')

    def test_uncaptured_native_frame_does_not_pollute_coverage(self):
        self.assertTrue(self.collect()['complete'])

    def test_duplicate_frame_cannot_replace_missing_frame(self):
        self.routes[1] = copy.deepcopy(self.routes[0])
        self.assertFalse(self.collect()['complete'])

    def test_writing_pipeline_cannot_claim_delegation(self):
        self.policy['depthWriteMask'] = 1
        self.assertFalse(self.collect()['complete'])

    def test_stencil_mutation_cannot_claim_delegation(self):
        self.policy.update(stencilEnabled=True, frontOperations=[1, 1, 3])
        self.assertFalse(self.collect()['complete'])

    def test_missing_native_policy_is_not_assumed_readonly(self):
        del self.state['depthStencil']
        with self.assertRaisesRegex(AssertionError, 'Missing independent native'):
            self.collect()


if __name__ == '__main__':
    unittest.main()
