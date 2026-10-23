"""Join exact V138 code, view descriptors and CPU uploads for native post leases.

Compact extents below are explicit proposed creation-domain fixtures. They are
not inferred resource ownership, live allocation changes or whole-graph coverage.
"""
from __future__ import annotations
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct

PROGRAMS = {
    '514b24ca90c4e4cd804981e4fb027e05c0227e4b3c3fe52e34d3a99d86494bd2': ('gaussian_h', 0, 0, 32, (960, 1)),
    '7f319d9761ae91b57a8a039b619d94a95458e8cb9d914928708dc2b54d3d7edc': ('gaussian_v', 1, 0, 32, (1, 540)),
    'dc0fd6b7c9b85ee86edae933d8cfbd354b8cb2377311c53017003da9efee2ed8': ('copy_region', 2, 0, 32, (8, 8)),
    '0fb7309fdd0fc51e426a86fcd55afc7d2fcee21d4eff61aadda261f88f367df3': ('native_bilateral_h', 3, 0, 32, (960, 1)),
    '200f017ad52cc9704825f5416a16df055728356e8ab28db4a31976f3f51c04ad': ('native_bilateral_v', 4, 0, 32, (1, 540)),
    '8925048969d683bfffac58d2b6e2fd048b8c58847bae6fa66418759b57dd7128': ('tiled_bilateral_h', 5, 1, 16, (232, 1)),
    '49d07b2de10aac48e585707a0a5e4558a14ccd4c0a297dc4974cd6a63be9950f': ('tiled_bilateral_v', 6, 1, 16, (1, 232)),
}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def float32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def qualify(capture, analysis, code_jobs):
    rows = [json.loads(line) for line in capture.read_text(encoding='utf-8').splitlines()]
    audit = json.loads(analysis.read_text(encoding='utf-8'))
    assert audit['sampledPhasesComplete'] and audit['reflectionGapPrograms'] == 0
    assert audit['source']['sha256'] == digest(capture)
    resources = {row['id']: row for row in rows if row['event'] == 'resource'}
    states = {row['id']: row for row in rows if row['event'] == 'state'}
    commands = [row for row in rows if row['event'] == 'command']
    refs = {job['sha256']: Path(job['path']) for job in json.loads(code_jobs.read_text(encoding='utf-8'))}
    jobs = []
    for code, (role, kind, slot, logical, footprint) in PROGRAMS.items():
        assert digest(refs[code]) == code
        program = next(p for p in audit['compute'] if p['sha256'] == code)
        samples = []
        for state in program['states']:
            cb = next(b for b in state['constantBindings'] if b['slot'] == slot)
            content = cb['cpuContents']
            assert content['available'] and content['provenance']['source'] in ('CreateBuffer', 'Map/Unmap', 'UpdateSubresource', 'UpdateSubresource1')
            path = capture.parent / 'cpu-constants' / (content['sha256'] + '.bin')
            data = path.read_bytes()
            assert digest(path) == content['sha256'] and len(data) == content['bytes'] == resources[cb['resource']]['bytes']
            first = cb['firstConstant']*16
            assert logical <= cb['constantCount']*16 and first+logical <= len(data)
            source = next(v['view'] for v in state['views'] if v['access'] == 1 and v['slot'] == 0)
            output = next(v['view'] for v in state['views'] if v['access'] == 2 and v['slot'] == 0)
            assert source['dimension'] == 4 and output['dimension'] == 4
            w, h = source['width'], source['height']
            assert (w, h) == (output['width'], output['height'])
            if kind >= 3:
                depth = next(v['view'] for v in state['views'] if v['access'] == 1 and v['slot'] == 1)
                assert (depth['width'], depth['height']) == (w, h)
            if kind >= 5:
                expected = struct.pack('<4i', w, h, w-1, h-1)
                offsets = (0, 4, 8, 12)
            elif kind == 2:
                expected = struct.pack('<8I', 0, 0, w, h, 0, 0, 0, 0)
                offsets = (0, 4, 8, 12, 16, 20)
            else:
                invw, invh = float32(1/w), float32(1/h)
                expected = struct.pack('<8f', invw, invh, 0, 0, float32(1-invw), float32(1-invh), 0, 0)
                offsets = (0, 4, 16, 20)
            assert data[first:first+logical] == expected, (role, state['state'])
            # Explicit root-domain fixture: native full stereo 7294 x 3647
            # -> one 3647 x 3647 image. Half-resolution chains are derived
            # from the compact parent before rounding (1823, not 1824).
            if kind < 2:
                assert (w, h) == (3647, 1823)
                compact = (1823, 1823)
            else:
                assert (w, h) == (7294, 3647)
                compact = (3647, 3647)
            uses = [c for c in commands if c['state'] == state['state']]
            assert uses and all('groups' in c for c in uses)
            samples.append(dict(state=state['state'], constantResource=cb['resource'],
                cpuPath=str(path.resolve()), cpuSHA256=content['sha256'], bufferBytes=len(data),
                firstConstant=cb['firstConstant'], constantCount=cb['constantCount'],
                logicalBytes=logical, rewriteOffsets=list(offsets),
                nativeExtent=[w, h], proposedCompactExtent=list(compact),
                sourceView=source, outputView=output, provenance=content['provenance'],
                uses=[dict(frame=c['frame'], phase=c['phase'], order=c['order'], groups=c['groups']) for c in uses],
                proposedGroups=[(compact[0]+footprint[0]-1)//footprint[0], (compact[1]+footprint[1]-1)//footprint[1], 1],
                liveOwnershipQualified=False))
        jobs.append(dict(role=role, passKind=kind, sha256=code, path=str(refs[code].resolve()),
                         slot=slot, outputPixelsPerGroup=list(footprint), samples=samples))
    transfers = Counter()
    for op in rows:
        if op['event'] != 'resource_operation' or op['operation'] not in ('CopyResource', 'CopySubresourceRegion', 'ClearView'):
            continue
        dst, src = resources.get(op['destination'], {}), resources.get(op['source'], {})
        if max(dst.get('width', 0), src.get('width', 0)) < 3000:
            continue
        transfers[json.dumps(dict(operation=op['operation'], destination=dst, source=src,
            destinationSubresource=op['subresource'], sourceSubresource=op['sourceSubresource'],
            box=op.get('box'), xyz=op['xyz'], rectangles=op.get('rectangles')), sort_keys=True)] += 1
    gs = next(row for row in rows if row['event'] == 'shader' and row['stage'] == 3)
    return dict(schema=1, source=dict(capture=str(capture.resolve()), captureSHA256=digest(capture),
        analysis=str(analysis.resolve()), analysisSHA256=digest(analysis),
        codeJobs=str(code_jobs.resolve()), codeJobsSHA256=digest(code_jobs)), programs=jobs,
        sampledInvocations=sum(len(s['uses']) for j in jobs for s in j['samples']),
        uniqueCPUUploads=len({s['cpuSHA256'] for j in jobs for s in j['samples']}),
        geometryShader=dict(sha256=gs['sha256'], constantBuffers=gs['constantBuffers'],
            commands=sum(bool(states[c['state']].get('gs')) for c in commands),
            contract='point-to-glyph quad, TransformMatrix, typed glyph buffer; not a scene dimension upload',
            liveOwnershipQualified=False),
        transferCandidates=[dict(json.loads(key), sampledOperations=count, liveOwnershipQualified=False)
                            for key, count in transfers.items()],
        matchedConstantFields=True, originalResolutionChanged=False,
        wholePipelineReady=False, performanceMeasured=False,
        limitations=['CPU field qualification is exact-code specific and covers only sampled states.',
                     'Proposed compact extents describe a creation-domain fixture, not allocation ownership.',
                     'Transfer candidates require native producer/temporal/UI registration before rewriting.',
                     'The captured GS is a glyph program; its matrix must not be resized as a screen field.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    for name in ('capture', 'analysis', 'code_jobs', 'output'):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    report = qualify(args.capture, args.analysis, args.code_jobs)
    args.output.write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    print(json.dumps({key: report[key] for key in ('sampledInvocations', 'uniqueCPUUploads', 'matchedConstantFields')}))
