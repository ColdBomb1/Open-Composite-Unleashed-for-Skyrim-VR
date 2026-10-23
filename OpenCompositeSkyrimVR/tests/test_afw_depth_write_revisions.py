import copy
import unittest

from afw_depth_write_revisions import POLICY, UI, WATER, accept_revisions, census, may_write


def fixture():
    atlas={'complete':True,'frames':[dict(run='r',frame=i) for i in (1,2)]}
    expected={('r',i):dict(writing=5,readOnly=7,clears=2) for i in (1,2)}
    events=[]
    for i in (1,2):
        events.append(('r',dict(event='native_coordinate_depth_end',frame=i,readbackBudgetAvailable=True,
            report=dict(ready=True,failure='',depthRevisionPolicy=POLICY,nativeDepthImports=0,
                depthWritingDraws=5,depthReadOnlyDraws=7,draws=12,clears=2,depthRevision=(2<<32)|5),
            results=[dict(eye=e,comparison=dict(available=True,changedBytes=0)) for e in (0,1)])))
        events.append(('r',dict(event='depth_stream_end',frame=i,
            report=dict(ownedDepthImports=3,ownedDepthFullCopies=3,ownedDepthFullBytes=300))))
    return atlas,expected,events


def descriptor(**changes):
    d=dict(depthEnabled=True,depthWriteMask=0,stencilEnabled=False,stencilWriteMask=255,
        frontOperations=[1,1,1],backOperations=[1,1,1])
    d.update(changes);return d


def targets(frame=1):
    return dict(event='native_targets',frame=frame,slots=[
        dict(kind=1,target=0,resource=10),dict(kind=0,target=18,resource=18),dict(kind=0,target=14,resource=14)])


def state(outputs,ds=None,pair=UI):
    return dict(event='state',id=1,kind='raster',depth=dict(resource=10),
        depthStencil=ds or descriptor(),outputs=[dict(resource=r) if r else None for r in outputs],
        vs=dict(sha256=pair[0]),ps=dict(sha256=pair[1]))


def command(frame=1):return dict(event='command',frame=frame,kind=3,state=1)


class DepthWriteRevisions(unittest.TestCase):
    def accept(self,mutate=None,pipeline=True):
        atlas,expected,events=fixture()
        if mutate:mutate(atlas,expected,events)
        return accept_revisions(atlas,pipeline,events,expected)['complete']

    def test_accept_exact(self):self.assertTrue(self.accept())

    def test_reject_wrong_draw_classification(self):
        self.assertFalse(self.accept(lambda a,x,e:e[0][1]['report'].update(depthWritingDraws=6,depthReadOnlyDraws=6)))

    def test_reject_old_version_policy(self):
        self.assertFalse(self.accept(lambda a,x,e:e[0][1]['report'].update(depthRevision=(2<<32)|12)))

    def test_reject_bad_pixels(self):
        self.assertFalse(self.accept(lambda a,x,e:e[0][1]['results'][1]['comparison'].update(changedBytes=1)))

    def test_reject_missing_frame(self):
        self.assertFalse(self.accept(lambda a,x,e:e.pop()))

    def test_reject_duplicate_event(self):
        self.assertFalse(self.accept(lambda a,x,e:e.append(copy.deepcopy(e[0]))))

    def test_require_prior_pipeline(self):self.assertFalse(self.accept(pipeline=False))

    def test_reject_invalid_copy_counts(self):
        self.assertFalse(self.accept(lambda a,x,e:e[1][1]['report'].update(ownedDepthFullCopies=6)))

    def test_possible_writers(self):
        self.assertFalse(may_write(descriptor()))
        self.assertFalse(may_write(descriptor(depthEnabled=False,depthWriteMask=1)))
        self.assertTrue(may_write(descriptor(depthWriteMask=1)))
        for face in ('frontOperations','backOperations'):
            for slot in range(3):
                operations=[1,1,1];operations[slot]=3
                with self.subTest(face=face,slot=slot):
                    self.assertTrue(may_write(descriptor(stencilEnabled=True,**{face:operations})))
                    self.assertFalse(may_write(descriptor(stencilEnabled=True,stencilWriteMask=0,**{face:operations})))
                    self.assertFalse(may_write(descriptor(stencilEnabled=False,**{face:operations})))

    def test_census_excludes_other_depth_and_shadow(self):
        s=state([18,None,None,None,None,None,None,None],descriptor(depthWriteMask=1))
        self.assertEqual(census([targets(),s,command()],'r')[('r',1)]['writing'],0)
        s=state([None]*8,descriptor(depthWriteMask=1));s['depth']['resource']=11
        self.assertEqual(census([targets(),s,command()],'r')[('r',1)]['writing'],0)

    def test_readonly_output_routes(self):
        for outputs,pair,want in [([14]+[None]*7,UI,1),([1,2]+[None]*6,WATER,1),
                (list(range(1,9)),('other','other'),1),([1]+[None]*7,('other','other'),0)]:
            with self.subTest(outputs=outputs,pair=pair):
                r=census([targets(),state(outputs,pair=pair),command()],'r')
                self.assertEqual(r[('r',1)]['readOnly'],want)

    def test_clears_and_frame_scope(self):
        records=[targets(),state([None]*8,descriptor(depthWriteMask=1)),
            dict(event='resource_operation',frame=1,operation='ClearDepthStencilView',view=dict(resource=10)),
            dict(event='resource_operation',frame=1,operation='ClearDepthStencilView',destination=11),
            command(),targets(2),command(2)]
        self.assertEqual(census(records,'r'),{('r',1):dict(clears=1,writing=1,readOnly=0),
            ('r',2):dict(clears=0,writing=1,readOnly=0)})


if __name__=='__main__':unittest.main()
