import unittest
from unittest.mock import patch
from afw_frame_scope_report import frame_report, STAGES


def logs():
    source = ['AFW FrameScope V1 requested=1 ready=true',
              'AFW SceneCoverage phase=4 beginTickMs=20000']
    backend = []
    for phase in range(5):
        candidate = phase in (1, 2)
        source.append(f'AFW Attribution phase={phase} candidate={str(candidate).lower()} attempt=2 seq={1000+100*phase} beginTickMs={30000+1000*phase} frame_scope=1 taggedVS=20 taggedPS=40 epoch=1')
        if phase == 4:
            break
        for index in range(8):
            seq, eye = 1000+100*phase+index, index % 2
            source.append(f'AFW FrameScope sample seq={seq} eye={eye} phase={phase} attempt=2 valid=true worlds=1 confirmed=true')
            source.append(f'AFW Attribution draws seq={seq} eye={eye} phase={phase} attempt=2 eligible=10 mono={10 if candidate else 0} confirmedMono={10 if candidate else 0}')
            for kind in ('Deferred', 'Burley', 'Shadow'):
                common = f'AFW {kind}Eye sample seq={seq} eye={eye} phase={60+phase} attempt=2 trace=true ready=true candidate={str(candidate).lower()} rejected=0 taggedCS=2 '
                if kind == 'Shadow':
                    source.append(common+f'seen=2 qualified=2 left=1 right=1 skipped={int(candidate)} syncFallback=0')
                else:
                    source.append(common+f'seen=1 qualified=1 reduced={int(candidate)} nativeGroups=100 issuedGroups={50 if candidate else 100}')
            costs = {'outside_world': 1, 'before_world': 1, 'depth_prepass': 2,
                     'shadow_masks': 1, 'light_projection': 1, 'other_world': 5, 'after_world': 1}
            backend.append(f'AFW Attribution frame seq={seq} eye={eye} phase={phase} attempt=2 coarse=1 valid=1 markers=14 renderMs=12')
            for stage in STAGES:
                backend.append(f'AFW Attribution stage seq={seq} attempt=2 stage={stage} gpuMs={costs.get(stage,0)} calls={int(stage in costs and stage != "outside_world")}')
    return '\n'.join(source), '\n'.join(backend)


class FrameScopeReportTests(unittest.TestCase):
    def test_matched_depth_requires_identical_world_policy(self):
        source, backend = logs()
        lines=[]
        for line in source.splitlines():
            if 'phase=4 candidate=false' not in line:
                line=line.replace('candidate=false','candidate=true')
            line=line.replace('mono=0 confirmedMono=0','mono=10 confirmedMono=10')
            line=line.replace('skipped=0','skipped=1').replace('reduced=0','reduced=1').replace('issuedGroups=100','issuedGroups=50')
            lines.append(line)
        source='AFW DepthEye V1 ready=true\n'+'\n'.join(lines)
        with patch('afw_frame_scope_report.comparison',return_value={'validComparison':True}):
            r=frame_report(source,backend,depth_trial=True)
            self.assertTrue(r['validFrameProfile'],r['invalidReasons'])
            self.assertEqual(r['diagnosticScopes']['depth_prepass']['stereoDepthDiagnosticMs'],2)
            self.assertNotIn('nativeDiagnosticMs',r['diagnosticScopes']['depth_prepass'])
            self.assertFalse(frame_report(source,backend)['validFrameProfile'])
            self.assertFalse(frame_report(source.replace('mono=10 confirmedMono=10','mono=0 confirmedMono=0',1),backend,depth_trial=True)['validFrameProfile'])

    def report(self, source=None, backend=None, benchmark=True):
        a, b = logs()
        with patch('afw_frame_scope_report.comparison', return_value={'validComparison': benchmark}):
            return frame_report(a if source is None else source, b if backend is None else backend)

    def test_valid_and_unobserved_cost_unknown(self):
        r = self.report()
        self.assertTrue(r['validFrameProfile'], r['invalidReasons'])
        self.assertEqual(r['diagnosticScopes']['depth_prepass']['sceneDiagnosticMs'], 2)
        self.assertIsNone(r['diagnosticScopes']['water_effects']['sceneDiagnosticMs'])
        self.assertFalse(r['theoreticalLimitEstablished'])

    def test_bad_boundary_or_policy(self):
        source, backend = logs()
        for a, b in [('ready=true', 'ready=false'), ('frame_scope=1', 'frame_scope=0'),
                     ('phase=4 candidate=false', 'phase=5 candidate=false'),
                     ('seq=1100 beginTickMs=31000', 'seq=900 beginTickMs=29000'),
                     ('beginTickMs=30000', 'beginTickMs=10000'),
                     ('taggedVS=20', 'taggedVS=21')]:
            with self.subTest(b=b):
                self.assertFalse(self.report(source.replace(a, b, 1), backend)['validFrameProfile'])

    def test_wrong_frame_receipts(self):
        source, backend = logs()
        for a, b in [('valid=true worlds=1', 'valid=false worlds=1'),
                     ('worlds=1', 'worlds=2'), ('confirmed=true', 'confirmed=false'),
                     ('sample seq=1000 eye=0', 'sample seq=1000 eye=1'),
                     ('confirmedMono=10', 'confirmedMono=0'),
                     ('skipped=1', 'skipped=0'), ('issuedGroups=50', 'issuedGroups=100')]:
            with self.subTest(b=b):
                self.assertFalse(self.report(source.replace(a, b, 1), backend)['validFrameProfile'])

    def test_bad_gpu_partition(self):
        source, backend = logs()
        for a, b in [('coarse=1', 'coarse=0'), ('valid=1', 'valid=0'), ('markers=14', 'markers=0'),
                     ('gpuMs=2', 'gpuMs=3'), ('gpuMs=2', 'gpuMs=nan'),
                     ('stage=depth_prepass', 'stage=unknown'),
                     ('stage=depth_prepass gpuMs=2 calls=1', 'stage=depth_prepass gpuMs=2 calls=0'),
                     ('stage=compute_dispatch gpuMs=0 calls=0', 'stage=compute_dispatch gpuMs=0 calls=1')]:
            with self.subTest(b=b):
                self.assertFalse(self.report(source, backend.replace(a, b, 1))['validFrameProfile'])

    def test_missing_and_duplicate_receipts(self):
        source, backend = logs()
        for marker in ('AFW FrameScope sample ', 'AFW Attribution draws ', 'AFW DeferredEye sample '):
            row = next(line for line in source.splitlines() if marker in line)
            for replacement in ('', row+'\n'+row):
                self.assertFalse(self.report(source.replace(row, replacement), backend)['validFrameProfile'])
        for marker in ('AFW Attribution frame ', 'AFW Attribution stage '):
            row = next(line for line in backend.splitlines() if marker in line)
            for replacement in ('', row+'\n'+row):
                self.assertFalse(self.report(source, backend.replace(row, replacement))['validFrameProfile'])

    def test_insufficient_eye_coverage(self):
        source, backend = logs()
        source = '\n'.join(line for line in source.splitlines() if 'seq=1001 ' not in line and 'seq=1003 ' not in line)
        backend = '\n'.join(line for line in backend.splitlines() if 'seq=1001 ' not in line and 'seq=1003 ' not in line)
        self.assertFalse(self.report(source, backend)['validFrameProfile'])

    def test_restart_excludes_old_trace_but_not_fatal_error(self):
        source, backend = logs()
        source = 'AFW Attribution restart attempt=2 reason=test\n'+source
        backend += '\nAFW Attribution frame seq=1 eye=0 phase=0 attempt=1 valid=0 markers=0 renderMs=0'
        self.assertTrue(self.report(source, backend)['validFrameProfile'])
        self.assertFalse(self.report('AFW FrameScope failure reason=duplicate_player_view\n'+source, backend)['validFrameProfile'])

    def test_primary_benchmark_required(self):
        self.assertFalse(self.report(benchmark=False)['validFrameProfile'])

    def test_v51_start_boundary_and_quotas(self):
        source, backend = logs()
        source = source.replace('ready=true', 'ready=true start_status=V2', 1)
        source = source.replace('confirmed=true', 'confirmed=true start=depth_prepass')
        for phase in range(4):
            source += f'\nAFW FrameScope starts phase={phase} attempt=2 left=4 right=4'
        source += '\nAFW FrameScope start seq=1000 eye=0 phase=0 attempt=2 boundary=player_view status=timer_closed'
        report = self.report(source, backend)
        self.assertTrue(report['validFrameProfile'], report['invalidReasons'])
        self.assertEqual(report['startBoundaries'], ['depth_prepass'])
        self.assertEqual(report['startDiagnostics'][0]['status'], 'timer_closed')
        for old, new in [('start=depth_prepass', 'start=player_view'),
                         ('start=depth_prepass', 'start=world'),
                         ('start=depth_prepass', ''),
                         ('left=4 right=4', 'left=4 right=2'),
                         ('left=4 right=4', 'left=5 right=4'),
                         ('starts phase=3', 'starts phase=2'),
                         ('starts phase=0 attempt=2', 'starts phase=0 attempt=1')]:
            with self.subTest(new=new):
                self.assertFalse(self.report(source.replace(old, new, 1), backend)['validFrameProfile'])

    def test_no_samples_does_not_fabricate_stage_cost(self):
        source, _ = logs()
        source = '\n'.join(line for line in source.splitlines() if ' sample ' not in line and ' draws ' not in line)
        source += '\nAFW FrameScope failure reason=insufficient_started_samples phase=0 attempt=2 left=0 right=0'
        result = self.report(source, '')
        self.assertFalse(result['validFrameProfile'])
        self.assertIsNone(result['diagnosticScopes'])
        self.assertTrue(result['benchmark']['validComparison'])

    def test_native_timer_identity_and_ownership(self):
        source, backend = logs()
        source = source.replace('ready=true', 'ready=true start_status=V3 timestamps=native_player_timer exclusive_owner=1', 1)
        source = source.replace('confirmed=true', 'confirmed=true start=player_view')
        import re
        source = re.sub(r'seq=(\d+)', r'seq=\1 token=\1', source)
        backend = re.sub(r'seq=(\d+)', r'seq=\1 token=\1', backend).replace('coarse=1', 'coarse=1 bounds=player_view')
        for phase in range(4):
            source += f'\nAFW FrameScope starts phase={phase} attempt=2 left=4 right=4'
        source = 'AFW FrameScope owner acquired=1 automatic_timer=0\n'+source+'\nAFW FrameScope owner released=true native_timer_open=false\n'+backend
        result = self.report(source, '')
        self.assertTrue(result['validFrameProfile'], result['invalidReasons'])
        self.assertEqual(result['diagnosticInterval'], 'native_player_view_entry_to_return')
        # An attempt restart may occur while the same exclusive owner is held.
        restarted = source.replace('AFW FrameScope V1', 'AFW Attribution restart attempt=2 reason=shader_change\nAFW FrameScope V1', 1)
        self.assertTrue(self.report(restarted, '')['validFrameProfile'])
        for old, new in [('automatic_timer=0','automatic_timer=1'),('released=true','released=false'),
                         ('native_timer_open=false','native_timer_open=true'),('exclusive_owner=1','exclusive_owner=0'),
                         ('bounds=player_view','bounds=compositor'),('token=1000','token=1001')]:
            with self.subTest(new=new):
                self.assertFalse(self.report(source.replace(old,new,1), '')['validFrameProfile'])


if __name__ == '__main__':
    unittest.main()
