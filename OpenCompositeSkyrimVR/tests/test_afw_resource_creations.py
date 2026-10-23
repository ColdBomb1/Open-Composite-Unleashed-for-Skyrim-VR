"""Creation coverage must include texture writes outside draw/dispatch outputs."""
import copy
import json
from pathlib import Path
import unittest
from afw_resource_creations import analyze_creations
from verify_afw_compact_boundaries import ROOT


class CreationCoverage(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        report=json.loads((ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v148-native-execution/ownership-hardware.json').read_text())
        cls.rows=[json.loads(s) for s in (Path(report['capture'])/'execution.jsonl').read_text().splitlines()]

    def augmented(self, operation='CopyResource', available=True, **extra):
        rows=copy.deepcopy(self.rows)
        resource=copy.deepcopy(next(r for r in rows if r['event']=='resource' and r['kind']==3 and r.get('creation',{}).get('available')))
        resource['id']=900001
        if not available:resource['creation']={'available':False}
        rows.append(resource)
        end=next(r for r in rows if r['event']=='frame_end')
        end['resourceOperations']+=1
        op=dict(event='resource_operation',operation=operation,phase=end['phase'],frame=end['frame'],
                destination=resource['id'],source=0,**extra)
        rows.append(op)
        return rows,resource,op,end

    def test_copy_only_texture_included_with_its_original_descriptor(self):
        rows,resource,_,_=self.augmented()
        old=analyze_creations(rows)
        result=analyze_creations(rows,True)
        self.assertEqual(result['closedOutputResources'],old['closedOutputResources']+1)
        output=next(r for r in result['outputs'] if r['resource']==resource['id'])
        self.assertEqual(output['passes'][0]['operation'],'CopyResource')
        self.assertTrue(result['completeOutputProvenance'])
        self.assertFalse(result['compactOwnershipAuthorized'])

    def test_unknown_copy_destination_is_a_gap(self):
        rows,resource,_,_=self.augmented(available=False)
        result=analyze_creations(rows,True)
        self.assertIn(resource['id'],result['missingOutputOrigins'])
        self.assertFalse(result['completeOutputProvenance'])

    def test_offscreen_contract_is_forwarded_without_granting_ownership(self):
        rows=copy.deepcopy(self.rows)
        rows[0].update(readOnlyRendering=False,offscreenCompactSceneTrial=True,
                       offscreenNativeSizeReplay=False,visibleFinalColorRequired=True)
        with self.assertRaises(AssertionError):
            analyze_creations(rows,True)
        result=analyze_creations(rows,True,allow_offscreen_compact=True)
        self.assertTrue(result['completeOutputProvenance'])
        self.assertFalse(result['compactOwnershipAuthorized'])

    def test_view_write_and_mip_generation_use_underlying_texture(self):
        for operation in ('ClearRenderTargetView','GenerateMips','DiscardView1'):
            rows,resource,op,_=self.augmented(operation)
            op['view']={'resource':resource['id']};op['destination']=0
            self.assertIn(resource['id'],[r['resource'] for r in analyze_creations(rows,True)['outputs']])

    def test_read_maps_failed_maps_and_open_frames_do_not_add_writes(self):
        for map_type,status,should_include in ((1,0,False),(4,-1,False),(4,0x80004005,False),(4,0,True)):
            rows,resource,_,_=self.augmented('Map',mapType=map_type,result=status)
            self.assertEqual(resource['id'] in [r['resource'] for r in analyze_creations(rows,True)['outputs']],should_include)
        rows,resource,_,end=self.augmented();rows.remove(end)
        self.assertNotIn(resource['id'],[r['resource'] for r in analyze_creations(rows,True)['outputs']])

    def test_mismatched_creation_cannot_qualify(self):
        rows,resource,_,_=self.augmented();resource['creation']['requestedDescriptor'][0]+=1
        result=analyze_creations(rows,True)
        self.assertFalse(result['completeOutputProvenance'])
        self.assertEqual(result['errors'][0]['field'],'width')


if __name__=='__main__':unittest.main()
