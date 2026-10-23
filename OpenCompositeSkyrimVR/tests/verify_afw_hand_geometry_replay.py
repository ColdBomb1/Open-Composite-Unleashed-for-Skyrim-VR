"""Offline provenance/rejection checks for the finished-color geometry proof."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import numpy as np
from audit_afw_source_canvas_capture import texture


def verify(exe, geometry, inputs, shader, hardware, warp, output, captured_stream=False, repair=False, completed_prefix=False):
    assert not repair or captured_stream
    output.mkdir(parents=True,exist_ok=False)
    def clone(source,target):
        shutil.copytree(source,target,copy_function=lambda s,d: shutil.copy2(s,d) if Path(s).suffix == '.txt' else os.link(s,d))
    def run(label,geo,data,reason=None):
        command=[str(exe.resolve()),str(geo.resolve()),str((output/label).resolve()),'hardware',str(data.resolve()),str(shader.resolve())]
        if captured_stream:command.append('captured-stream')
        if repair:command.append('repair')
        if completed_prefix:command.append('--completed-prefix')
        p=subprocess.run(command,capture_output=True,text=True)
        (output/f'{label}.log').write_text(p.stdout+p.stderr)
        if reason is None: assert p.returncode==0,p.stdout+p.stderr
        else: assert p.returncode!=0 and reason in p.stderr,(p.returncode,p.stderr)
    # The reconstruction interface must ignore forbidden target images even if
    # they are placed beside allowed resources. Use invalid poison, not native data.
    poison=output/'poison-inputs';clone(inputs,poison)
    for case in poison.glob('sample-*'):
        for plane in ('color','depth','player-mask','motion'):
            (case/f'target-{plane}.afw').write_bytes(b'FORBIDDEN_CURRENT_NATIVE_TARGET')
    replay_geometry=geometry
    if captured_stream:
        replay_geometry=output/'retained-only'
        replay_geometry.mkdir()
        # No original shader bytecode, mesh/layout/index buffer, bones, other
        # vertex resources, pixel shader or material is available to this run.
        for path in geometry.iterdir():
            if path.name=='complete.txt' or (path.name.startswith('sample-') and
                (path.suffix=='.txt' or path.name.endswith(('-stream-vertices.bin','-vs-b12.bin')))):
                os.link(path,replay_geometry/path.name)
    run('poison-replay',replay_geometry,poison)
    if captured_stream:
        result=json.loads((output/'poison-replay/result.json').read_text())
        assert result['readsRecordedStream'] and not result['originalVertexResourcesLoaded']
        assert result['originalDeformationDrawsDuringReplay']==0
    files=list(hardware.glob('sample-*/*.afw'));assert len(files)==(8 if completed_prefix else 16)
    for file in files:
        other=output/'poison-replay'/file.relative_to(hardware)
        with file.open('rb') as a,other.open('rb') as b:
            assert hashlib.file_digest(a,'sha256').digest()==hashlib.file_digest(b,'sha256').digest(),file
    bad=output/'mismatched-frame';clone(inputs,bad)
    path=bad/'sample-4-eye-0/case.txt'
    path.write_text('sample=4\neye=0\nsequence=0\n')
    run('rejected-frame',replay_geometry,bad,'geometry/color frame mismatch')
    missing='sample-4-stream-vertices.bin' if captured_stream else 'sample-4-draw1-vs-bytecode.bin'
    incomplete=output/'missing-required-input'
    shutil.copytree(replay_geometry,incomplete,copy_function=os.link,ignore=shutil.ignore_patterns(missing))
    run('rejected-required-input',incomplete,inputs,missing)
    differences=[]
    for sample in ((4,) if completed_prefix else (4,8)):
        for eye in (0,1):
            a=texture(hardware/f'sample-{sample}/eye-{eye}-color.afw',(28,))
            b=texture(warp/f'sample-{sample}/eye-{eye}-color.afw',(28,))
            known=(a[:,:,3]>0)&(b[:,:,3]>0)
            mismatch=int(np.count_nonzero((a[:,:,3]>0)!=(b[:,:,3]>0)))
            assert mismatch<int(known.sum()*.001)+1,'hardware/software coverage diverged'
            error=abs(a[:,:,:3].astype('i2')-b[:,:,:3]);mae=float(error[known].mean())
            assert mae<.1,'hardware/software sampled color diverged'
            differences.append(dict(sample=sample,eye=eye,coverageMismatchPixels=mismatch,commonRGBMAE=mae))
    result=dict(poisonedNativeTargetFilesIgnored=True,frameMismatchRejected=True,
                missingMandatoryVSRejected=not captured_stream,missingMandatoryStreamRejected=captured_stream,
                originalVertexResourcesNotRequired=captured_stream,
                gapRepairEnabled=repair,completedPrefixOnly=completed_prefix,
                bitIdenticalPoisonOutputs=len(files),hardwareWarp=differences,nativeTargetGPUInputs=0,qualityValidated=False)
    (output/'verification.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for n in ('exe','geometry','inputs','shader','hardware','warp','output'):p.add_argument(n,type=Path)
    p.add_argument('--captured-stream',action='store_true')
    p.add_argument('--repair',action='store_true')
    p.add_argument('--completed-prefix',action='store_true')
    a=p.parse_args();verify(a.exe,a.geometry,a.inputs,a.shader,a.hardware,a.warp,a.output,a.captured_stream,a.repair,a.completed_prefix)
