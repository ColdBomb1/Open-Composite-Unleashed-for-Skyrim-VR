"""Qualify source-backed static post programs missing from the compiler catalog.

Work is confined to a workspace overlay. Native code must reproduce exactly
before a compact variant is eligible for the GPU comparison, let alone runtime.
"""
import json
import shutil
from pathlib import Path

from prepare_afw_world_camera_replay import REPLAY
from prepare_afw_compact_domain import replace_once
from verify_afw_compact_boundaries import ROOT, sha

BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v151-cache-boundaries'
SOURCES = REPLAY / 'camera-sources'
PS = '614c53fcdaddfc180ec99536dccf508a96b221d580bbe4e5f9799125bb81ae6f'
VS = 'afe349b6b89c310c23681e61d2cd370ce38c925002bf14908279386d00007998'


def prepare():
    BASE.mkdir(exist_ok=True)
    known = json.loads((ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v150-native-execution/known-programs.json').read_text())
    manifest = json.loads((SOURCES / 'shader-domain-manifest.json').read_text())
    overlay = BASE / 'static-post-overlay'
    shutil.copytree(SOURCES / 'overlay', overlay, dirs_exist_ok=True)
    relative = 'Upscaling/UnderwaterMaskUpscalePS.hlsl'
    source = (SOURCES / 'native' / relative).read_text(encoding='utf-8')
    source = replace_once(source, 'uint eyeIndex = (input.TexCoord.x >= 0.5) ? 1 : 0;', '''#if AFW_COMPACT_DOMAIN
    uint eyeIndex = AFW_COMPACT_EYE;
#else
    uint eyeIndex = (input.TexCoord.x >= 0.5) ? 1 : 0;
#endif''')
    source = replace_once(source, 'float2 eyeUV = float2(input.TexCoord.x * 2.0 - (float)eyeIndex, input.TexCoord.y);', '''#if AFW_COMPACT_DOMAIN
        float2 eyeUV = input.TexCoord;
#else
        float2 eyeUV = float2(input.TexCoord.x * 2.0 - (float)eyeIndex, input.TexCoord.y);
#endif''')
    target = overlay / relative
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(source, encoding='utf-8')
    manifest['overlayFiles'] = [r for r in manifest['overlayFiles'] if r['path'] != relative]
    manifest['overlayFiles'].append(dict(path=relative, sha256=sha(target)))
    (BASE / 'static-post-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    job = json.loads((REPLAY / 'camera-job.json').read_text())
    # This recipe is a hypothesis until the replay reproduces captured DXBC.
    recipe = dict(entry='main', flags=34818, path=relative, profile='ps_5_0',
                  macros=[dict(name=n, value='') for n in ('PSHADER', 'VR', 'WINPC', 'DX11')])
    path = Path(known['bytecodeFiles'][PS])
    assert sha(path) == PS
    job.update(requests=[dict(ordinal=151001, recipe=recipe, origin='static_source_candidate',
                             nativeSHA256=PS, nativeBytecodeFile=str(path))],
               bytecodeOutput=str(BASE / 'static-post-bytecode'))
    (BASE / 'static-post-job.json').write_text(json.dumps(job, indent=2) + '\n')
    vertex = Path(known['bytecodeFiles'][VS])
    assert sha(vertex) == VS
    (BASE / 'static-post-test.json').write_text(json.dumps(dict(
        vertex=dict(path=str(vertex), sha256=VS),
        native=dict(path=str(path), sha256=PS),
        variants=str(BASE / 'static-post-result.jsonl')), indent=2) + '\n')
    print(json.dumps(dict(nativeRoot=str(SOURCES / 'native'), overlayRoot=str(overlay),
                          wholePipelineReady=False, deployed=False)))


if __name__ == '__main__':
    prepare()
