import struct
import tempfile
import unittest
from pathlib import Path
from match_afw_graphics_cache import fnv, match


class CacheTests(unittest.TestCase):
    def test_graphics_extensions_and_byte_preservation(self):
        data=bytearray(36);data[:4]=b'DXBC';struct.pack_into('<I',data,24,len(data));data[-4:]=b'test'
        report=dict(validInventory=True,identities={'1':dict(hash=fnv(data),bytes=len(data))})
        with tempfile.TemporaryDirectory() as t:
            root=Path(t);cache=root/'cache';cache.mkdir()
            for ext in ('.vso','.pso','.cso','.txt'):(cache/('shader'+ext)).write_bytes(data)
            before={p:p.read_bytes() for p in cache.iterdir()}
            result=match(report,cache,root/'output')
            self.assertEqual(len(result['matches']),3);self.assertFalse(result['missing'])
            for row in result['matches']:self.assertEqual((root/'output'/row['file']).read_bytes(),data)
            for p,content in before.items():self.assertEqual(p.read_bytes(),content)
    def test_invalid_report_rejected(self):
        with self.assertRaises(ValueError):match(dict(validInventory=False),Path('.'),Path('unused'))


if __name__=='__main__':unittest.main()
