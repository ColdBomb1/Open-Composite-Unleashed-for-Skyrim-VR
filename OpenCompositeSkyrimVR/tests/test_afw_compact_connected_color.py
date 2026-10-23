import unittest
from afw_compact_connected_color import TARGETS, producer_coverage


def fixture():
    rows=[dict(event='state',id=1,kind='raster',vs=dict(sha256='v'),ps=dict(sha256='p'),
               outputs=[dict(resource=t) for t in TARGETS]),
          dict(event='state',id=2,kind='compute',cs=dict(bindings=[dict(type=2,view=dict(resource=t)) for t in TARGETS[:-1]])),
          dict(event='native_targets',phase=3,slots=[dict(kind=0,target=t,resource=t) for t in TARGETS]),
          dict(event='frame_begin',phase=3,frame=10)]
    rows += [dict(event='resource_operation',frame=10,operation='ClearRenderTargetView',view=dict(resource=t),order=i+1) for i,t in enumerate(TARGETS)]
    rows += [dict(event='command',frame=10,state=1,order=10),dict(event='command',frame=10,state=2,order=20)]
    return rows,dict(programs=[dict(original=dict(sha256=c)) for c in ('v','p')])


class ProducerCoverage(unittest.TestCase):
    def test_six_outputs_and_unused_attachment(self):
        rows,job=fixture();r=producer_coverage(rows,job)
        self.assertEqual(len(r['targets']),6)
        self.assertIsNone(r['targets'][-1]['firstRead'])

    def test_missing_clear_rejected(self):
        rows,job=fixture();del rows[4]
        with self.assertRaises(AssertionError):producer_coverage(rows,job)

    def test_read_before_final_write_rejected(self):
        rows,job=fixture();rows[-1]['order']=9
        with self.assertRaises(AssertionError):producer_coverage(rows,job)

    def test_missing_shader_rejected(self):
        rows,job=fixture();job['programs'].pop()
        with self.assertRaises(AssertionError):producer_coverage(rows,job)


if __name__=='__main__':unittest.main()
