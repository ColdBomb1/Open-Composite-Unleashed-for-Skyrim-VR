"""Verify file identity before cleanup, and retained files after cleanup."""
import hashlib
import json
import sys
from pathlib import Path

tests = Path(__file__).resolve().parent
workspace = tests.parents[1]
plan = json.loads((tests / 'artifact-cleanup-plan-20261001.json').read_text())
after = sys.argv[1:] == ['after']
entries = plan['retained'] if after else plan['retained'] + plan['remove']
for entry in entries:
    path = Path(entry['root'], entry['relative'])
    stat = path.stat()
    if (stat.st_size, stat.st_mtime_ns, stat.st_dev, stat.st_ino) != (
            entry['bytes'], entry['mtime_ns'], entry['device'], entry['inode']):
        raise SystemExit('Inventory changed: ' + str(path))
if after:
    for entry in plan['remove']:
        path = Path(entry['root'], entry['relative'])
        if path.exists():
            raise SystemExit('Planned obsolete file remains: ' + str(path))

v114 = tests / 'artifacts/v114-xr-color-capture'
receipt = json.loads((v114 / 'deployment.json').read_text(encoding='utf-8-sig'))
hash_checks = 0
for entry in receipt['files']:
    for path, expected in ((Path(entry['path']), entry['deployedSha256']),
                           (v114 / entry['backup'], entry['expected'])):
        digest = hashlib.file_digest(path.open('rb'), 'sha256').hexdigest()
        if digest != expected:
            raise SystemExit('Installed/rollback hash changed: ' + str(path))
        hash_checks += 1
for name in ('local-validation/final-validation-manifest.json',
             'local-validation/reused-proof.json'):
    manifest = json.loads((v114 / name).read_text(encoding='utf-8-sig'))
    for entry in manifest.get('files', []) + manifest.get('evidence', []):
        path = workspace / (entry.get('path') or entry['evidence'])
        digest = hashlib.file_digest(path.open('rb'), 'sha256').hexdigest()
        if digest != entry['sha256']:
            raise SystemExit('Current proof hash changed: ' + str(path))
        hash_checks += 1
markers = ['FinishedEyeWorld.request', 'FinishedEyeMonoPlayer.request',
           'FinishedEyeMonoDepth.request', 'FinishedEyeEngine.request']
for name in markers:
    path = Path(receipt['game']) / name
    if not path.is_file():
        raise SystemExit('Current diagnostic marker missing: ' + str(path))
result = dict(after=after, checkedRetainedFiles=len(plan['retained']),
              checkedRemovedFiles=len(plan['remove']), currentAndRollbackHashChecks=hash_checks,
              currentDiagnosticMarkersPresent=True, passed=True)
(tests / f'artifact-cleanup-verification-{"after" if after else "before"}-20261001.json').write_text(
    json.dumps(result, indent=2))
print(json.dumps(result))
