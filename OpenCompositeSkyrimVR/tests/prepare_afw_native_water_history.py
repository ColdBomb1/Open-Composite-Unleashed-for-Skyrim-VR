"""V324: preserve each eye's native water history across skipped eye frames."""
import shutil
import subprocess
from pathlib import Path
from afw_direct_stereo_benchmark import ARTIFACTS, ROOT, read, write, sha


def main():
    source = ARTIFACTS/'v323-direct-render-benchmark'
    out = ARTIFACTS/'v324-direct-render-benchmark'
    out.mkdir(exist_ok=True)
    copied = {}
    def assets(value):
        if isinstance(value, dict):
            if 'path' in value and 'sha256' in value:
                p = Path(value['path']); assert sha(p) == value['sha256']
                if str(p) not in copied:
                    dest = out/'programs'/f'{len(copied):03d}-{p.name}'
                    dest.parent.mkdir(exist_ok=True); shutil.copyfile(p, dest); copied[str(p)] = str(dest)
                return dict(value, path=copied[str(p)])
            return {k: assets(v) for k,v in value.items()}
        if isinstance(value, list): return [assets(v) for v in value]
        return value
    manifest = assets(read(source/'warp-programs.json'))
    write(out/'water-tests.json', assets(read(source/'water-tests.json')))
    (out/'world-test-programs').mkdir(exist_ok=True)
    for p in (source/'world-test-programs').glob('*.cso'): shutil.copyfile(p, out/'world-test-programs'/p.name)
    native = ARTIFACTS/'v132-native-catalog/20261002-175833-526307/staged/native'
    original = (native/'ISWaterBlend.hlsl').read_text()
    header = ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye/native-water-history.hlsli'
    patched = original.replace('PS_OUTPUT main(PS_INPUT input)', header.read_text()+'\nPS_OUTPUT main(PS_INPUT input)')
    old = 'waterHistoryTex.Sample(waterHistorySampler, motionAdjustedScreenPosition).xyzw;'
    assert old in patched
    patched = patched.replace(old, 'AFWReadWaterHistory(adjustedScreenPosition, motion);')
    old = 'historyFactor *= waterHistory.w;'
    assert old in patched
    # Preserve the filter's time constant when an eye updates every two frames.
    patched = patched.replace(old, 'historyFactor = historyFactor * historyFactor * waterHistory.w;')
    ps = out/'native-water-history.hlsl'; ps.write_text(patched)
    compiler = Path('C:/Program Files (x86)/Windows Kits/10/bin/10.0.22621.0/x64/fxc.exe')
    programs = {}
    for name, src in [('baseline',native/'ISWaterBlend.hlsl'), ('history',ps)]:
        dest = out/'programs'/f'native-water-{name}.dxbc'
        with (out/f'compile-{name}.txt').open('w') as log:
            subprocess.run([str(compiler), '/nologo','/T','ps_5_0','/E','main','/O3','/D','VR','/D','PSHADER',
                            '/I',str(native),'/Fo',str(dest),str(src)],check=True,stdout=log,stderr=subprocess.STDOUT)
        programs[name] = dict(path=str(dest),sha256=sha(dest))
    manifest['nativeWaterHistory'] = programs['history']
    write(out/'warp-programs.json',manifest)
    write(out/'native-water-programs.json',programs)
    write(out/'program-preparation.json',dict(passed=True, sourceVersion=323, reconstructionShadersUnchanged=True,
        nativeSourceSHA256=sha(native/'ISWaterBlend.hlsl'), patchSHA256=sha(header), generatedSHA256=sha(ps),
        sourceNativeShader='f3f81d3a33035d38140c304d17e3db542f72e8f87041abc062edc1ae2e2bfeb6',
        compilerSHA256=sha(compiler),programs=programs))
    print('V324 shaders prepared; reconstruction unchanged; native water history addressing updated.')

if __name__ == '__main__': main()
