"""Build a bounded cleanup plan; never delete files from Python."""
import collections
import json
import re
from pathlib import Path

tests = Path(__file__).resolve().parent
inventory = json.loads((tests / 'artifact-cleanup-inventory-20261001.json').read_text())
workspace = tests.parents[1]
canonical = [
    'v64-live-edge-provenance-20260923-053108/EdgeAudit-79916-762692421',
    'v66-live-locomotion-border-20260923-171502/EdgeAudit-104544-804818718',
    'v88-live-late-color-20260927/capture',
    'v92-live-world-snapshot-20260928-043439',
    'v101-hand-geometry/run-20260928-2216/raw',
    'v102-world-reconstruction/run-20260929-0221/raw',
    'v103-reconstruction-quality/run-20260929-0340/raw',
    'v104-draw-dispatch/run-20260929-0422/raw',
]
protected_files = set()
v114 = tests / 'artifacts/v114-xr-color-capture'
for name in ('local-validation/final-validation-manifest.json',
             'local-validation/reused-proof.json', 'final-checkpoint/manifest.json'):
    manifest = json.loads((v114 / name).read_text(encoding='utf-8-sig'))
    for entry in manifest.get('files', []) + manifest.get('evidence', []):
        relative = entry.get('path') or entry.get('evidence')
        if relative:
            protected_files.add(str((workspace / relative).resolve()).casefold())

def keep(entry):
    relative = entry['relative'].replace('\\', '/')
    parts = relative.split('/')
    path = str(Path(entry['root'], entry['relative']).resolve()).casefold()
    if path in protected_files:
        return True
    if entry['root'] == inventory['roots'][0]:
        version = re.match(r'v(\d+)(?:-|$)', parts[0])
        if version and (int(version[1]) >= 105 or int(version[1]) == 54):
            return True
        if any(relative == prefix or relative.startswith(prefix + '/') for prefix in canonical):
            return True
        if any(part in ('sources', 'before', 'final-checkpoint') or 'checkpoint' in part
               for part in parts[:-1]):
            return True
    else:
        # Preserve the latest submitted-color diagnostic and compact early
        # temporal/material/menu fixtures that have no newer schema equivalent.
        if parts[0].startswith('SubmittedColors'):
            return True
        if parts[0] in ('UIProducerV98-85004-1244267875',
                        'MaterialBoundary-138364-2261006828',
                        'MaterialOracle-148228-2276042406',
                        'MenuBoundary-87864-2572025500',
                        'NativeMaterial-85756-2457359921'):
            return True
        if parts[0] == 'Temporal-20260906-185916' and len(parts) > 1 and parts[1] in (
                'frame-000', 'frame-001', 'frame-002', 'frame-003'):
            return True
    return False

extensions = {'.afw', '.afwtex', '.bmp', '.bin', '.f32', '.pgm'}
remove, retained = [], []
groups = collections.defaultdict(list)
for entry in inventory['files']:
    # Small shader bytecode, constants, metadata and all reports stay intact.
    delete = (Path(entry['relative']).suffix.lower() in extensions
              and entry['bytes'] >= 1024 * 1024 and not keep(entry))
    entry = dict(entry, action='remove' if delete else 'retain')
    (remove if delete else retained).append(entry)
    groups[(entry['device'], entry['inode'])].append(entry)
reclaim = sum(group[0]['bytes'] for group in groups.values()
              if all(f['action'] == 'remove' for f in group)
              and group[0]['links'] <= len(group))
top = collections.Counter()
for entry in remove:
    top[(entry['root'], Path(entry['relative']).parts[0])] += entry['bytes']
plan = dict(schema=1, createdFor='2026-10-01 user-requested artifact cleanup',
            roots=inventory['roots'], canonicalCapturePrefixes=canonical,
            policy='Remove obsolete large raw textures and replay outputs only; preserve '
                   'logs, metadata, reports, sources, checkpoints, DLLs, active proofs, '
                   'representative raw fixtures, and all v105+ artifacts.',
            remove=remove, retained=retained,
            logicalRemovedBytes=sum(e['bytes'] for e in remove),
            expectedReclaimedUniqueBytes=reclaim)
(tests / 'artifact-cleanup-plan-20261001.json').write_text(json.dumps(plan, indent=2))
print('Remove:', len(remove), 'files; logical GiB:', round(plan['logicalRemovedBytes']/2**30, 2))
print('Expected reclaimed unique GiB:', round(reclaim/2**30, 2))
print('Retain logical GiB:', round(sum(e['bytes'] for e in retained)/2**30, 2))
print('Largest removals:', [(Path(r).name, n, round(b/2**30, 2)) for (r,n),b in top.most_common(18)])
