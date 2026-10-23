"""Prevent shader scheduling edits from under-dispatching native or legacy paths."""
from pathlib import Path
import re
import sys
import unittest

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
from precompile_afw import embedded

class ThreadGroups(unittest.TestCase):
    def test_coverage_and_legacy_groups(self):
        source=(ROOT/'DrvOpenXR/ASWProvider.cpp').read_text(encoding='utf-8')
        for symbol,entries in (
            ('s_warpShaderHLSL',{'CSMain':16,'CSNativeWorld':16,'CSNativeHands':16}),
            ('s_stereoScatterShaderHLSL',{'CSDepth':16,'CSColor':16,'CSBodyDepth':8,'CSBodyResolve':8}),
            ('s_afwCaptureAtlasShaderHLSL',{'CSMain':8})):
            shader=embedded(source,symbol).decode('utf-8')
            for name,y in entries.items():
                self.assertRegex(shader,r'\[numthreads\(8,\s*'+str(y)+r',\s*1\)\]\s*void '+name+r'\(')
        self.assertEqual(source.count('groupsY = (m_eyeHeight + 15) / 16;'),2)
        for stage in ('BodyDepth','BodyResolve'):
            self.assertIn(f'afw_runtime::{stage});ctx->Dispatch(groupsX, (m_eyeHeight + 7) / 8, 1);',source)
        # Deliberately nondivisible full-eye capture/test resolutions.
        for h in (1,23,73,2578):
            groups=(h+15)//16
            self.assertLess((groups-1)*16,h)
            self.assertGreaterEqual(groups*16,h)

if __name__=='__main__':unittest.main()
