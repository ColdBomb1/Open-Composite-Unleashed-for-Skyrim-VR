"""Prepare an OFFLINE late-color fixture; never modifies game files or caches."""
from pathlib import Path
import argparse
import hashlib
import json
import shutil

CAPTURED = {
    'original.vso': '390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30',
    'tonemap.pso': '37f49bbf1f093baa0f5df673133e3144635764bef9bbda44643893350d7ab89d',
    'fullscreen.pso': 'eeb552f8b0e74aabab5512044f4cee061504a4b27fe9b32b992b316f73d0099a',
}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def wrapper(source):
    return '''#define main OriginalMain
#include "SOURCE"
#undef main
Texture2D<uint> AFWCoverage:register(t126);
cbuffer AFWControl:register(b13){uint AFWWidth,AFWHeight,AFWRealEye,AFWEnabled;}
PS_OUTPUT main(PS_INPUT input){
 if(AFWEnabled){
  int2 p=int2(input.Position.xy);
  bool keep=AFWRealEye==0?p.x<int(AFWWidth/2)+1:p.x>=int(AFWWidth/2)-1;
  if(!keep){
   keep=AFWCoverage.Load(int3(p,0))==255;
   if(!keep){
    [unroll]for(int y=-1;y<=1;++y)[unroll]for(int x=-1;x<=1;++x){
     int2 q=clamp(p+int2(x,y),int2(0,0),int2(AFWWidth,AFWHeight)-1);
     keep=keep||AFWCoverage.Load(int3(q,0))==255;
    }
   }
  }
  if(!keep)discard;
 }
 return OriginalMain(input);
}
'''.replace('SOURCE', source)


def prepare(shaders, captured, output):
    # New output only: this tool cannot rewrite a live cache or frozen evidence.
    shaders, captured, output = shaders.resolve(), captured.resolve(), output.resolve()
    if output.exists() or shaders in output.parents or captured in output.parents:
        raise ValueError('output must be a new directory outside the source trees')
    for digest in CAPTURED.values():
        if sha(captured / (digest + '.dxbc')) != digest:
            raise ValueError('captured bytecode hash mismatch')
    for source in ('ISHDR.hlsl', 'ISFullScreenVR.hlsl', 'Common'):
        if not (shaders / source).exists():
            raise ValueError('missing shader input: ' + source)
    output.mkdir(parents=True)
    (output / 'shaders').mkdir()
    records = []
    inputs = [shaders / 'ISHDR.hlsl', shaders / 'ISFullScreenVR.hlsl']
    inputs.extend(p for p in (shaders / 'Common').rglob('*') if p.is_file())
    for source in inputs:
        target = output / 'shaders' / source.relative_to(shaders)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        records.append(dict(source=str(source), file=target.relative_to(output).as_posix(), sha256=sha(target)))
    for name, digest in CAPTURED.items():
        source = captured / (digest + '.dxbc')
        shutil.copyfile(source, output / name)
        records.append(dict(source=str(source), file=name, sha256=digest))
    for name, source in [('tonemap', 'ISHDR.hlsl'), ('fullscreen', 'ISFullScreenVR.hlsl')]:
        (output / (name + '-clip.hlsl')).write_text(wrapper(source), encoding='utf-8', newline='\n')
    (output / 'source-manifest.json').write_text(json.dumps(records, indent=2) + '\n')
    print(json.dumps(dict(offlineOnly=True, inputs=len(records), output=str(output))))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('shaders', type=Path, help='read-only installed or frozen shader source directory')
    parser.add_argument('captured', type=Path, help='V85 matched-graphics directory')
    parser.add_argument('output', type=Path, help='new offline directory')
    args = parser.parse_args()
    prepare(args.shaders, args.captured, args.output)
