"""Match the installed renderer's PDB source checksums to local Git history.

Read-only with respect to sources and the game. A matching file is evidence of
source identity only; compiler flags, dependencies and binary behavior differ.
"""
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import uuid

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v132-native-catalog/20261002-175833-526307'
CS = Path('C:/Users/JLWel/Documents/GitHub/cs-afw-172')


def git(*args):
    return subprocess.check_output(['git', *args], cwd=CS)


def matches(data, expected):
    if hashlib.sha256(data).hexdigest() == expected: return 'git'
    crlf = data.replace(b'\r\n', b'\n').replace(b'\n', b'\r\n')
    return 'crlf' if hashlib.sha256(crlf).hexdigest() == expected else None


def main():
    summary = (OUT / 'baseline-pdb-files.txt').read_text(encoding='utf-8-sig')
    image = (OUT / 'CommunityShaders-baseline-172.dll').read_bytes()
    codeview = image.index(b'RSDS')
    guid = str(uuid.UUID(bytes_le=image[codeview + 4:codeview + 20])).upper()
    age = struct.unpack_from('<I', image, codeview + 20)[0]
    assert f'GUID: {{{guid}}}' in summary and f'Age: {age}' in summary
    report = json.loads((OUT / 'baseline-source-comparison.json').read_text(encoding='utf-8'))
    pending = [r for r in report['files'] if not r['baseMatch']]
    requests = []
    for row in pending:
        commits = git('log', '--all', '--since=2026-05-01', '--format=%H', '--', row['path']).decode().splitlines()
        requests.extend((commit, row) for commit in commits)
    query = ''.join(f"{commit}:{row['path']}\n" for commit, row in requests).encode()
    data = subprocess.run(['git', 'cat-file', '--batch'], input=query, capture_output=True, cwd=CS, check=True).stdout
    pos = 0
    found = {}
    for commit, row in requests:
        end = data.index(b'\n', pos); header = data[pos:end].split(); pos = end + 1
        if header[-1] == b'missing': continue
        size = int(header[-1]); blob = data[pos:pos + size]; pos += size + 1
        newline = matches(blob, row['pdbSHA256'])
        if newline:
            found.setdefault(row['path'], []).append(dict(commit=commit, blob=header[0].decode(), newline=newline))
    result = dict(pdbMatchesBaselineCodeView=True, pdbGUID=guid, pdbAge=age, baseSource='4ecec677', checkedFiles=len(report['files']),
                  baseMatchingFiles=report['matching'], differingBaseFiles=report['differing'],
                  historyMatches=found, unmatched=[r['path'] for r in pending if r['path'] not in found],
                  binaryBehaviorIdentityProven=False)
    (OUT / 'baseline-source-history.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(baseMatching=report['matching'], checked=len(report['files']),
                         historyMatched=len(found), unmatched=result['unmatched'],
                         firstMatches={k: v[0]['commit'][:8] for k, v in found.items()})))


if __name__ == '__main__': main()
