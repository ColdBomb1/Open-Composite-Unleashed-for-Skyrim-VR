"""Read-only inventory of AFW capture bytes and existing hard links."""
import collections
import json
import os
import sys
from pathlib import Path

workspace = Path(__file__).resolve().parents[2]
roots = [workspace / 'OpenCompositeSkyrimVR/tests/artifacts',
         Path('C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures')]
files = []
for root in roots:
    for directory, directories, names in os.walk(root, followlinks=False):
        directories[:] = [name for name in directories
                          if not Path(directory, name).is_symlink()]
        for name in names:
            path = Path(directory, name)
            if path.is_symlink():
                continue
            stat = path.stat()
            files.append(dict(root=str(root), relative=str(path.relative_to(root)),
                              bytes=stat.st_size, mtime_ns=stat.st_mtime_ns,
                              device=stat.st_dev, inode=stat.st_ino, links=stat.st_nlink))
groups = collections.defaultdict(list)
for entry in files:
    groups[(entry['device'], entry['inode'])].append(entry)
suffix = '-after' if sys.argv[1:] == ['after'] else ''
output = workspace / f'OpenCompositeSkyrimVR/tests/artifact-cleanup-inventory{suffix}-20261001.json'
output.write_text(json.dumps(dict(roots=list(map(str, roots)), files=files), indent=2))
print('Files:', len(files))
print('Logical GiB:', round(sum(f['bytes'] for f in files) / 2**30, 2))
print('Unique file GiB:', round(sum(g[0]['bytes'] for g in groups.values()) / 2**30, 2))
print('Already linked GiB:', round(sum(g[0]['bytes']*(len(g)-1) for g in groups.values()) / 2**30, 2))
for root in roots:
    totals = collections.Counter()
    ext = collections.Counter()
    for group in groups.values():
        owned = [f for f in group if f['root'] == str(root)]
        if owned:
            first = owned[0]
            totals[Path(first['relative']).parts[0]] += first['bytes']
            ext[Path(first['relative']).suffix.lower()] += first['bytes']
    print(str(root))
    print('Unique file extension GiB:', [(e, round(b/2**30, 2)) for e,b in ext.most_common(10)])
    print('Largest unique file directories:', [(e, round(b/2**30, 2)) for e,b in totals.most_common(20)])
