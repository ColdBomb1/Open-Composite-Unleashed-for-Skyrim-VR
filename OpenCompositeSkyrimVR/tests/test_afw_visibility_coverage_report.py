import unittest
from afw_visibility_coverage_report import report


def fixture():
    lines = []
    for eye in (0, 1):
        lines.append(f'AFW Visibility V121 input eye={eye} vertices=4 indices=6 source=100x100 display=80x80 minimumDepth=0.185185185 filterHaloPixels=2 renderFov=-1.25,1.25,1.25,-1.25 displayFov=-1,1,1,-1 renderingChanges=0 filterCertified=0 grid=recommended')
        for row in range(4):
            value = ','.join(str(int(row == col)) for col in range(4))
            lines.append(f'AFW Visibility V121 transform eye={eye} row={row} value={value}')
        for index, point in enumerate(('-1,-1', '1,-1', '1,1', '-1,1')):
            lines.append(f'AFW Visibility V121 vertex eye={eye} index={index} xy={point}')
        for index, tri in enumerate(('0,1,2', '0,2,3')):
            lines.append(f'AFW Visibility V121 triangle eye={eye} index={index} vertices={tri}')
        lines.append(f'AFW Visibility V121 plan eye={eye} hiddenFraction=0.2604 hullVertices=4 hiddenTriangles=8 renderingChanges=0 filterCertified=0 actualHeadsetGeometry=1')
    lines.append('AFW Visibility V121 complete=1 renderingChanges=0 filterCertified=0 imageReadback=0')
    return '\n'.join(lines)


class VisibilityReportTests(unittest.TestCase):
    def test_reproduction_without_rendering_claim(self):
        r = report(fixture()); self.assertTrue(r['complete'], r['reasons'])
        self.assertEqual(set(r['eyes']), {0, 1})
        self.assertAlmostEqual(r['eyes'][0]['reproducedHiddenFraction'], .2604)
        self.assertTrue(r['actualHeadsetGeometry'])
        self.assertFalse(r['gpuSavingsMeasured'] or r['filterCertified'] or r['renderingChanges'] or r['imageReadback'])

    def test_unavailable_and_missing_identity(self):
        self.assertFalse(report('AFW Visibility V121 unavailable reason=extension_or_session renderingChanges=0')['complete'])
        for changed in (fixture().replace('vertex eye=1 index=3', 'vertex eye=1 index=2'),
                        fixture().replace('triangle eye=0 index=1', 'triangle eye=0 index=0'),
                        fixture().replace('vertices=4 indices=6', 'vertices=5 indices=6'),
                        fixture().replace('transform eye=0 row=3', 'transform eye=0 row=4'),
                        fixture().replace('complete=1', 'complete=0')):
            self.assertFalse(report(changed)['complete'])

    def test_corrupt_geometry_or_claim(self):
        for changed in (fixture().replace('vertices=0,2,3', 'vertices=0,2,4'),
                        fixture().replace('xy=-1,-1', 'xy=nan,-1'),
                        fixture().replace('xy=-1,-1', 'xy=-2,-1'),
                        fixture().replace('minimumDepth=0.185185185', 'minimumDepth=0'),
                        fixture().replace('row=3 value=0,0,0,1', 'row=3 value=0,0,1,1'),
                        fixture().replace('renderFov=-1.25,1.25,1.25,-1.25', 'renderFov=1.25,-1.25,1.25,-1.25'),
                        fixture().replace('filterCertified=0', 'filterCertified=1'),
                        fixture().replace('renderingChanges=0', 'renderingChanges=1'),
                        fixture().replace('hiddenFraction=0.2604', 'hiddenFraction=0.1'),
                        fixture().replace('hullVertices=4', 'hullVertices=3'),
                        fixture().replace('grid=recommended', 'grid=actual')):
            self.assertFalse(report(changed)['complete'])


if __name__ == '__main__':
    unittest.main()
