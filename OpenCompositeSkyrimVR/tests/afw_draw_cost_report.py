"""V84 observed issued draws, timed only on excluded diagnostic frames.

Shader object/debug names are identities, not bytecode equivalence. RTV0/DSV
identify output domains, not all MRTs, view ranges, or complete pipeline state.
Indirect arguments, DrawAuto, and deferred-list contents are not enumerated.
Costs include marker and scheduling overhead; ordinary ABBA measures net gains.
"""
import argparse
import json
from collections import Counter
from pathlib import Path
from afw_runtime_profile_report import fields
from afw_retained_rendering_report import report as retained


def report(input_log, backend_log, minimum=64):
    base = retained(input_log, backend_log, minimum)
    errors = [] if base['validAttribution'] else ['Invalid enclosing retained attribution']
    objects, draws, summaries, observed = {}, {}, [], Counter()
    try:
        for line in input_log.splitlines():
            if 'AFW DrawObject V84 ' in line:
                row = fields(line); idx = int(row['id'])
                if idx <= 0 or idx in objects: errors.append('Duplicate or invalid draw object')
                if int(row['kind']) not in (1, 2, 3, 4): errors.append('Unknown draw object kind')
                objects[idx] = row
            elif 'AFW DrawCall V84 ' in line:
                row = {k: int(v) for k, v in fields(line).items()}; idx = row['id']
                if idx <= 0 or idx in draws: errors.append('Duplicate or invalid draw identity')
                if row['kind'] not in range(6) or row['observed'] <= 0: errors.append('Invalid draw kind/count')
                if any(v < 0 for v in row.values()): errors.append('Negative draw metadata')
                if row['indirect'] != (row['observed'] if row['kind'] >= 4 else 0): errors.append('Indirect count mismatch')
                draws[idx] = row
            elif 'AFW DrawLedger V84 ' in line:
                summaries.append({k: int(v) for k, v in fields(line).items()})
        for line in backend_log.splitlines():
            if 'AFW Work render detail ' in line and 'stage=game_draws ' in line:
                row = fields(line); observed[int(row['id'])] += int(row['calls'])
        if len(summaries) != 1: errors.append('Missing or duplicate draw ledger')
        summary = summaries[0] if summaries else {}
        if summary.get('complete') != 1 or summary.get('failures') != 0: errors.append('Incomplete draw ledger')
        if summary.get('objects') != len(objects) or summary.get('draws') != len(draws): errors.append('Draw ledger counts mismatch')
        if summary.get('events') != sum(observed.values()) or sum(x['observed'] for x in draws.values()) != sum(observed.values()):
            errors.append('Observed/timed draw count mismatch')
        if not observed or set(observed) != set(draws): errors.append('Timed draw identities mismatch')
        for idx, row in draws.items():
            if observed[idx] != row['observed']: errors.append('Per-identity draw count mismatch')
            for key, kind in [('vs', 1), ('ps', 2), ('gs', 3), ('rt', 4), ('ds', 4)]:
                value = row[key]
                if value and (value not in objects or int(objects[value]['kind']) != kind): errors.append('Unresolved or wrong-kind draw object')
    except (KeyError, ValueError, TypeError, OverflowError) as ex:
        errors.append('Malformed draw ledger: ' + str(ex)); summary = {}
    modes = {}
    for mode, rows in base['modes'].items():
        result = []
        for row in rows:
            if row['stage'] != 'game_draws': continue
            identity = draws.get(row['id'], {})
            obj = {key: objects.get(identity.get(key), {}) for key in ('vs', 'ps', 'gs', 'rt', 'ds')}
            names = {key: (obj[key].get('name', 'unnamed') if identity.get(key) else 'none') for key in obj}
            result.append(dict(row, identity=identity, objects=obj, label=' / '.join(names[k] for k in ('vs', 'ps', 'gs')),
                               identityKnown=bool(identity), shaderNamesKnown=all(names[k] != 'unnamed' for k in ('vs', 'ps', 'gs'))))
        modes[mode] = result
    return dict(schema=1, validAttribution=not errors, invalidReasons=sorted(set(errors)),
                modes=modes, objects=objects, draws=draws, summary=summary, retained=base, limits=__doc__)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path); parser.add_argument('backend', type=Path)
    parser.add_argument('--output', type=Path, required=True); args = parser.parse_args()
    result = report(args.input.read_text(encoding='utf-8-sig'), args.backend.read_text(encoding='utf-8-sig'))
    args.output.write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(dict(validAttribution=result['validAttribution'], invalidReasons=result['invalidReasons'])))
    raise SystemExit(0 if result['validAttribution'] else 1)
