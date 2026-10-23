import importlib.util
from pathlib import Path
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1]/'scripts/precompile_afw.py'
spec = importlib.util.spec_from_file_location('precompile_afw', SCRIPT)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

class FakeCompiler:
    identity = 'compiler-a'
    def __call__(self, source, entry, profile='cs_5_0'):
        return b'DXBC' + bytes.fromhex(module.sha(source + entry.encode() + profile.encode() + self.identity.encode()))

class BuildCacheTests(unittest.TestCase):
    def test_shader_stage_is_part_of_cache_identity(self):
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder);provider=root/'shader.cpp';provider.write_text('static const char* s = R"(stage)";')
            entries=[('s','Main','player')];compiler=FakeCompiler()
            for profile in ('vs_5_0','ps_5_0','cs_5_0'):
                self.assertEqual(module.generate(provider,root/'out',compiler,entries,profile=profile),(1,0))
                self.assertEqual(module.generate(provider,root/'out',compiler,entries,profile=profile),(0,1))
    def test_dependency_and_corruption_invalidation(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder); provider = root/'provider.cpp'; out = root/'generated'
            original = '\n'.join('static const char* '+symbol+' = R"(first)" R"(second)";'
                for symbol in dict.fromkeys(row[0] for row in module.ENTRIES))
            provider.write_text(original)
            compiler = FakeCompiler()
            self.assertEqual(module.generate(provider,out,compiler),(11,0))
            header = out/'AFWPrecompiledShaders.h'; stamp = header.stat().st_mtime_ns
            self.assertEqual(module.generate(provider,out,compiler),(0,11))
            self.assertEqual(header.stat().st_mtime_ns,stamp)
            provider.write_text(original+'\n// unrelated C++ change\n')
            self.assertEqual(module.generate(provider,out,compiler),(0,11))
            provider.write_text(original.replace('first','changed',1))
            self.assertEqual(module.generate(provider,out,compiler),(4,7))
            (out/'warp.cso').write_bytes(b'DXBC'+b'x'*32)
            self.assertEqual(module.generate(provider,out,compiler),(1,10))
            (out/'hands.json').write_text('broken')
            self.assertEqual(module.generate(provider,out,compiler),(1,10))
            compiler.identity = 'compiler-b'
            self.assertEqual(module.generate(provider,out,compiler),(11,0))
            old_flags = module.FLAGS
            try:
                module.FLAGS ^= 1
                self.assertEqual(module.generate(provider,out,compiler),(11,0))
            finally: module.FLAGS = old_flags

    def test_extraction_rejects_unsupported_or_ambiguous_source(self):
        self.assertEqual(module.embedded('static const char* s = R"(a)"\n R"(b)";', 's'), b'ab')
        for text in ['static const char* s = "plain";',
                     'static const char* s = R"(a)"; static const char* s = R"(b)";']:
            with self.assertRaises(ValueError): module.embedded(text,'s')

if __name__ == '__main__': unittest.main()
