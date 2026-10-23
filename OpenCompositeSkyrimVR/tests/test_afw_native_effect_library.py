import unittest
from afw_native_effect_library import analyze
from test_afw_selected_eye import selected


def fixture(eye=1):
    rows=selected(eye)
    for _,row in rows:
        if row['event']=='header':row['nativeMaterialPrograms']=13
    return rows


class NativeMaterialLibraryCaptureTests(unittest.TestCase):
    def test_right_eye_with_library(self):
        self.assertTrue(analyze(fixture(),True)['complete'])

    def test_missing_library_rejected(self):
        rows=fixture();rows[0][1].pop('nativeMaterialPrograms')
        self.assertFalse(analyze(rows,True)['complete'])

    def test_left_eye_rejected(self):
        self.assertFalse(analyze(fixture(0),True)['complete'])


if __name__=='__main__':unittest.main()
