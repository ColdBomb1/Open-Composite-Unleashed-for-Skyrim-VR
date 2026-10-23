"""Join independently reconstructed world/player inputs, without native partner planes."""
import argparse
import json
import os
from pathlib import Path
import struct


def prepare(color_inputs, world_inputs, world_replay, output):
    colors=json.loads((color_inputs/'manifest.json').read_text())
    worlds=json.loads((world_inputs/'manifest.json').read_text())
    assert worlds['separatePlayerGeometry'] and colors['nativeTargetGPUInputs']==worlds['targetNativeGPUInputs']==0
    output.mkdir(parents=True,exist_ok=False)
    for case in colors['cases']:
        name=case['name']; eye=case['eye']; sample=case['sample']
        world_name=f'sample-{sample//4-1}-eye-{eye}'
        world=next(r for r in worlds['cases'] if r['name']==world_name)
        assert world['targetMetadata']['controlSequence']==case['sequence']
        assert world['sourceEye']==1-eye and world['targetEye']==eye
        dest=output/name;dest.mkdir()
        for label in ('params.bin','case.txt','current-world.afw','current-depth.afw','current-player-mask.afw',
                      'history-world.afw','history-depth.afw','history-player-mask.afw'):
            os.link(color_inputs/name/label,dest/label)
        for label in ('color','depth'):
            os.link(world_replay/world_name/f'finished-{label}.afw',dest/f'world-{label}.afw')
        (dest/'crop.bin').write_bytes(struct.pack('<4I',*world['targetMetadata']['crop']))
        case['reconstructedWorld']=str((world_replay/world_name).resolve())
    colors['worldPlayerComposite']=True
    (output/'manifest.json').write_text(json.dumps(colors,indent=2)+'\n')
    print(f'Prepared {len(colors["cases"])} world/player composites; both layers reconstructed.')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for n in ('color_inputs','world_inputs','world_replay','output'):p.add_argument(n,type=Path)
    a=p.parse_args();prepare(a.color_inputs,a.world_inputs,a.world_replay,a.output)
