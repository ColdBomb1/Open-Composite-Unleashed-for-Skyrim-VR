"""Validate V86 offline outputs and compare native two-pass work with reductions."""
from pathlib import Path
import argparse
import hashlib
import json
import math
import re
import statistics
import struct
from build_afw_late_color import CAPTURED, wrapper


def chunks(path):
    data = path.read_bytes()
    assert data[:4] == b'DXBC' and len(data) >= 32, path
    assert struct.unpack_from('<I', data, 24)[0] == len(data), path
    count = struct.unpack_from('<I', data, 28)[0]
    result = {}
    for off in struct.unpack_from('<' + 'I' * count, data, 32):
        name = data[off:off + 4].decode('ascii')
        size = struct.unpack_from('<I', data, off + 4)[0]
        assert off + 8 + size <= len(data) and name not in result, path
        result[name] = data[off + 8:off + 8 + size]
    return result


def analyze(root):
    for name, expected in CAPTURED.items():
        assert hashlib.sha256((root / name).read_bytes()).hexdigest() == expected, name
    shader_proof = {}
    for name, source in [('tonemap', 'ISHDR.hlsl'), ('fullscreen', 'ISFullScreenVR.hlsl')]:
        assert (root / (name + '-clip.hlsl')).read_text() == wrapper(source)
        original = chunks(root / (name + '.pso'))
        rebuilt = chunks(root / (name + '-rebuilt.pso'))
        assert original.keys() == rebuilt.keys()
        for tag in ('SHEX', 'ISGN', 'OSGN', 'STAT'):
            assert original[tag] == rebuilt[tag], (name, tag)
        # The sole captured/rebuilt difference is one RDEF flags DWORD. Do not
        # generally ignore reflection: C++ separately compares every binding,
        # cbuffer variable/default value and recursive type/member offset.
        a, b = original['RDEF'], rebuilt['RDEF']
        assert len(a) == len(b) and a[:20] == b[:20] and a[24:] == b[24:]
        flags = [struct.unpack_from('<I', v, 20)[0] for v in (a, b)]
        assert flags == [35074, 35072], flags  # only bit 1 differs
        shader_proof[name] = dict(instructionsAndSignaturesIdentical=True, rdefFlags=flags,
                                  allOtherRdefBytesIdentical=True)
    correctness = {}
    for device in ('hardware', 'warp'):
        text = (root / (device + '-final-debug.log')).read_text(encoding='utf-8-sig')
        assert 'FAIL' not in text and 'PASS checks=' in text
        fields = {key: int(value) for key, value in re.findall(r'(\w+)=(\d+)', text)}
        assert fields['retainedPixels'] > 0 and fields['disabledPixels'] > 0
        assert fields['unsupportedDifferences'] > 0 and fields['offlineOnly'] == 1
        consumer = (root / ('consumer-' + device + '.log')).read_text(encoding='utf-8-sig')
        assert 'FAIL' not in consumer
        match = re.search(r'PASS native hand runtime (\d+) pixel checks', consumer)
        assert match and int(match[1]) >= 67494
        correctness[device] = dict(**fields, consumerChecks=int(match[1]))
    log = (root / 'benchmark-final.log').read_text(encoding='utf-8-sig')
    assert 'FAIL' not in log and 'PASS checks=' in log
    results = []
    for variant in (1, 2):
        for eye in (0, 1):
            for coverage in (0, 10, 50, 100):
                label = f'variant{variant}_eye{eye}_coverage{coverage}'
                rows = re.findall(rf'^SAMPLE {label} phase=(\d+) sample=(\d+) gpuMs=([\d.eE+-]+)$', log, re.M)
                assert len(rows) == 48 and len({(p, s) for p, s, _ in rows}) == 48, label
                values = {(int(p), int(s)): float(v) for p, s, v in rows}
                assert set(values) == {(p, s) for p in range(4) for s in range(12)}, label
                assert all(math.isfinite(v) and v > 0 for v in values.values())
                phases = [statistics.median(values[p, s] for s in range(12)) for p in range(4)]
                baseline = statistics.median(v for (p, _), v in values.items() if p in (0, 3))
                candidate = statistics.median(v for (p, _), v in values.items() if p in (1, 2))
                printed = re.search(rf'^BENCH {label} baselineMedianMs=([\d.eE+-]+) optimizedMedianMs=([\d.eE+-]+) savedMs=([\d.eE+-]+) samplesPerMode=24 standalone_fixture=1 not_game_fps=1$', log, re.M)
                assert printed, label
                for measured, stated in zip((baseline, candidate, baseline-candidate), map(float, printed.groups())):
                    assert abs(measured-stated) < 0.000002, (label, measured, stated)
                drift = lambda a, b: abs(a-b) / ((a+b)/2) * 100
                native_drift, candidate_drift = drift(phases[0], phases[3]), drift(phases[1], phases[2])
                results.append(dict(variant=variant, eye=eye, coveragePercent=coverage,
                    nativeTwoPassMs=baseline, candidateMs=candidate, savedMs=baseline-candidate,
                    phaseMediansMs=phases, nativeDriftPercent=native_drift,
                    candidateDriftPercent=candidate_drift,
                    phaseMediansWithinTenPercent=max(native_drift,candidate_drift)<=10))
    return dict(offlineOnly=True, deployed=False, fullGameGainMeasured=False,
                resolution=[5156, 2578], shaderProof=shader_proof, correctness=correctness,
                timings=results, qualification='unit-scale synthetic fixture; runtime mapping and fallback lifetime unresolved')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('artifact', type=Path)
    args = parser.parse_args()
    print(json.dumps(analyze(args.artifact), indent=2))
