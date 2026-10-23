"""Run both D3D backends and ensure incomplete producer inputs fail closed."""
import argparse
import json
import shutil
import struct
import subprocess
from pathlib import Path
from report_afw_ui_replay import report


def verify(exe, inputs, output):
    output.mkdir(parents=True, exist_ok=True)
    for device in ('hardware', 'warp'):
        run = subprocess.run([str(exe), str(inputs/'gpu-inputs'), str(output/device), device],
                             capture_output=True, text=True)
        (output/f'{device}.log').write_text(run.stdout+run.stderr)
        assert run.returncode == 0, run.stdout+run.stderr
    report(inputs, output/'hardware', output/'warp', output/'report')
    mutations = [
        ('grayscale', 'ps-b4.bin', 4, 0x100000, 'missing texture branch enabled'),
        ('ibl', 'ps-b6.bin', 57*16, 1, 'missing texture branch enabled'),
        ('pixel-eye-override', 'ps-b7.bin', 0, 0x41465736, 'unexpected PS eye control'),
        ('unknown-shader', 'ps-bytecode.bin', 4, 0, 'shader branch audit changed'),
    ]
    cases = []
    for name, leaf, offset, value, expected in mutations:
        root = output/'negative'/name
        sample = root/'gpu-inputs'/'sample-1'
        shutil.copytree(inputs/'gpu-inputs'/'sample-1', sample, dirs_exist_ok=True)
        file = sample/leaf
        data = bytearray(file.read_bytes() if file.exists() else bytes(16))
        struct.pack_into('<I', data, offset, value)
        file.write_bytes(data)
        run = subprocess.run([str(exe), str(root/'gpu-inputs'), str(root/'output'), 'hardware'],
                             capture_output=True, text=True)
        assert run.returncode != 0 and expected in run.stderr, run.stdout+run.stderr
        assert not list((root/'output').glob('*.bin')), 'invalid input produced a certified image'
        cases.append(dict(case=name, rejected=True, reason=run.stderr.strip()))
    result = dict(devices=['hardware', 'warp'], negativeCases=cases, runtimeDeployed=False)
    (output/'verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(result))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('exe', 'inputs', 'output'):
        p.add_argument(name, type=Path)
    a = p.parse_args()
    verify(a.exe, a.inputs, a.output)
