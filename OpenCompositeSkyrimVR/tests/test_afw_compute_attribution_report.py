import unittest
from afw_attribution_report import attribution_report
from test_afw_attribution_report import logs


def detailed_logs():
    a,b=logs()
    a='AFW Attribution V2: subscribers\nAFW ComputeAttribution V1 requested=1 ready=true\n'+a
    a+='\nAFW ComputeShader id=1 bytes=100 fingerprint=123 label=fixture threads=8,8,1 bindings=Output:4:0:1:4'
    a+='\nAFW ComputeShader id=2 bytes=100 fingerprint=123 label=fixture threads=8,8,1 bindings=Output:4:0:1:4'
    b='\n'.join(line.replace('gpuMs=1','gpuMs=1 calls=1').replace('renderMs=10','renderMs=11')
                if 'AFW Attribution ' in line else line for line in b.splitlines())
    for p in range(4):
        for i in range(8):
            seq=10000+p*100+i
            b+=f'\nAFW Attribution stage seq={seq} attempt=1 stage=after_world gpuMs=1 calls=0'
            # Two equal-bytecode identities, alternating frames. Unknown always
            # present; all three arm averages must partition the original 1 ms.
            key=1 if i%2==0 else 2
            b+=f'\nAFW Attribution compute seq={seq} attempt=1 shader=0 gpuMs=0 calls=0'
            b+=f'\nAFW Attribution compute seq={seq} attempt=1 shader={key} gpuMs=1 calls=1'
    return a,b


class ComputeAttributionTests(unittest.TestCase):
    def test_partitions_and_zero_fills_absent_shader(self):
        r=attribution_report(*detailed_logs())
        self.assertTrue(r['validAttribution'],r['invalidReasons'])
        self.assertEqual(r['schema'],3)
        rows={s['shader']:s for s in r['computeShaders']['shaders']}
        self.assertEqual(rows[1]['singleEyeDiagnosticMs'],.5)
        self.assertEqual(rows[2]['singleEyeDiagnosticMs'],.5)
        self.assertEqual(rows[0]['singleEyeDiagnosticMs'],0)
        self.assertEqual(sum(s['singleEyeDiagnosticMs'] for s in rows.values()),1)
    def test_unknown_is_timed_without_guessing_identity(self):
        a,b=detailed_logs()
        lines=b.splitlines()
        for i,line in enumerate(lines):
            if 'stage=compute_dispatch ' in line:lines[i]=line.replace('calls=1','calls=2')
            elif 'AFW Attribution compute ' in line:
                lines[i]=line.replace('gpuMs=0 calls=0','gpuMs=0.25 calls=1') if 'shader=0 ' in line else line.replace('gpuMs=1','gpuMs=0.75')
        r=attribution_report(a,'\n'.join(lines))
        self.assertTrue(r['validAttribution'],r['invalidReasons'])
        self.assertEqual(next(s for s in r['computeShaders']['shaders'] if not s['shader'])['singleEyeDiagnosticMs'],.25)
    def test_rejects_missing_unknown(self):
        a,b=detailed_logs();b='\n'.join(l for l in b.splitlines() if 'shader=0 ' not in l)
        self.assertFalse(attribution_report(a,b)['validAttribution'])
    def test_rejects_missing_catalog_and_duplicate_ids(self):
        a,b=detailed_logs()
        for altered in (a.replace('id=1 ','id=3 '),a+'\nAFW ComputeShader id=1 bytes=2'):
            self.assertFalse(attribution_report(altered,b)['validAttribution'])
    def test_rejects_duplicate_receipt(self):
        a,b=detailed_logs();b+='\nAFW Attribution compute seq=10000 attempt=1 shader=1 gpuMs=1 calls=1'
        self.assertFalse(attribution_report(a,b)['validAttribution'])
    def test_rejects_duration_count_and_nonfinite_errors(self):
        a,b=detailed_logs()
        for replacement in ('gpuMs=2 calls=1','gpuMs=1 calls=0','gpuMs=nan calls=1','gpuMs=-1 calls=1'):
            self.assertFalse(attribution_report(a,b.replace('shader=1 gpuMs=1 calls=1','shader=1 '+replacement,1))['validAttribution'])
    def test_old_attempt_is_excluded(self):
        a,b=detailed_logs();b+='\nAFW Attribution compute seq=1 attempt=0 shader=511 gpuMs=nan calls=-1'
        self.assertTrue(attribution_report(a,b)['validAttribution'])
    def test_current_attempt_orphan_rejected(self):
        a,b=detailed_logs();b+='\nAFW Attribution compute seq=1 attempt=1 shader=1 gpuMs=1 calls=1'
        self.assertFalse(attribution_report(a,b)['validAttribution'])
    def test_missing_export_rejected(self):
        a,b=detailed_logs()
        self.assertFalse(attribution_report(a.replace('requested=1 ready=true','requested=1 ready=false'),b)['validAttribution'])
    def test_catalog_preserves_paths_namespaces_and_binding_lists(self):
        a,b=detailed_logs()
        name=r'Shader::Data\Shaders\ScreenSpaceShadows\RaymarchCS.hlsl::cs_5_0::main'
        bindings='Output:4:0:1:4;SharedData::SharedData:0:5:1:0:704'
        a=a.replace('threads=8,8,1 bindings=Output:4:0:1:4',f'threads=8,8,1 name={name} bindings={bindings}')
        r=attribution_report(a,b)
        self.assertTrue(r['validAttribution'],r['invalidReasons'])
        row=next(s for s in r['computeShaders']['shaders'] if s['shader']==1)['metadata']
        self.assertEqual(row['threads'],'8,8,1')
        self.assertEqual(row['name'],name)
        self.assertEqual(row['bindings'],bindings)


if __name__=='__main__':unittest.main()
