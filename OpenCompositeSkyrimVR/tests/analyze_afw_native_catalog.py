"""Verify saved native catalog integrity and stage offline compiler replay.

Does not touch Skyrim, installed cache/shaders or renderer configuration.
Creation/class metadata is not execution, full pipeline coverage or timing.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('artifact', type=Path)
    parser.add_argument('--all-recipes', action='store_true', help='Replay every distinct captured compiler recipe, including cache hits.')
    args = parser.parse_args()
    out = args.artifact.resolve()
    catalog, = (out / 'runtime').glob('*.jsonl')
    events, origins, profiles, paths = Counter(), Counter(), Counter(), Counter()
    codes = {}; classes = []; resources = []; requests = []; representatives = set(); groups = defaultdict(Counter)
    start = None; ordinal = 0; recipe_codes = {}
    with catalog.open(encoding='utf-8') as file:
        for line in file:
            row = json.loads(line); ordinal += 1
            assert row['ordinal'] == ordinal and row['version'] == 132
            event = row['event']; events[event] += 1
            if event == 'start':
                assert start is None; start = row['metadata']
                assert not row['compactAllocated'] and row['readinessMask'] == 0
            elif event == 'resources_ready': resources.append(row['main'])
            elif event == 'image_space_class': classes.append(row)
            elif event == 'shader_recipe':
                recipe = row['recipe']; path = recipe['path']; profile = recipe['profile']
                paths[path] += 1; profiles[profile] += 1; origins[row['origin']] += 1
                assert row['qualifiedCompilerRecipe'] == (row['origin'] == 'compiled')
                code = (catalog.parent / row['bytecodeFile']).resolve()
                assert code.is_relative_to(catalog.parent.resolve()) and code.suffix == '.dxbc'
                h = row['nativeSHA256']
                if h not in codes:
                    assert code.stat().st_size == row['nativeBytes'] and sha(code) == h
                    codes[h] = dict(path=str(code.relative_to(out)), bytes=row['nativeBytes'])
                macro_names = {m['name'] for m in recipe['macros']}
                assert 'VR' in macro_names and not any(m.startswith('AFW_COMPACT') for m in macro_names)
                for binding in row['abi']['resources']:
                    if binding['type'] == 0:
                        groups[path][f"b{binding['slot']}:{binding['name']}"] += 1
                # Every compute invocation, plus every path/stage and relevant
                # skinned/deferred/motion-vector/terrain raster combination.
                traits = tuple(n for n in ('SKINNED', 'DEFERRED', 'MOTIONVECTORS_NORMALS', 'LANDSCAPE', 'LOD_LAND_BLEND') if n in macro_names)
                key = (path, profile, traits)
                recipe_key = json.dumps(recipe, sort_keys=True, separators=(',', ':'))
                if recipe_key in recipe_codes:
                    assert recipe_codes[recipe_key] == h, 'One compiler recipe produced different native code'
                distinct_recipe = recipe_key not in recipe_codes
                recipe_codes[recipe_key] = h
                select = distinct_recipe if args.all_recipes else profile == 'cs_5_0' or key not in representatives
                if select:
                    requests.append({k: row[k] for k in ('ordinal', 'recipe', 'origin', 'nativeSHA256')})
                    representatives.add(key)
            else: raise AssertionError(f'Unqualified catalog event: {event}')
    assert start and len(start['sources']) == 150
    frozen = out / 'staged/native'
    for path, expected in start['sources'].items(): assert sha(frozen / path) == expected
    assert sum(c['bytes'] for c in codes.values()) <= 128 * 1024 * 1024
    inventory = dict(catalog=str(catalog.relative_to(out)), catalogSHA256=sha(catalog), events=events, origins=origins,
                     profiles=profiles, paths=paths, bytecodes=codes, bytecodeBytes=sum(c['bytes'] for c in codes.values()),
                     sourceFiles=len(start['sources']), packedResources=resources, imageSpaceClasses=classes,
                     constantBindings={path: dict(bindings) for path, bindings in groups.items()},
                     shaderExecutionCoverageProven=False, compactAllocated=False, readinessMask=0,
                     compilerRecipesQualifiedAtCapture=origins['compiled'], nativeSourceReproductionRequired=origins['disk_cache'] + origins['memory_cache'],
                     userRegression='Flashing object copies in opposite directions in the two eyes.',
                     observedFailure='Input compute_policy_lost at 19:13:29.035; backend EyeSkip and warp remained active afterward.',
                     causeProven=False, timingComparisonValid=False)
    inventory['distinctCompilerRecipes'] = len(recipe_codes)
    prefix = 'all-' if args.all_recipes else ''
    (out / (prefix + 'catalog-analysis.json')).write_text(json.dumps(inventory, indent=2) + '\n', encoding='utf-8')
    job = dict(compilerSHA256=start['compiler']['sha256'], sources=start['sources'], requests=requests)
    (out / (prefix + 'replay-job.json')).write_text(json.dumps(job, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(verified=True, events=events, origins=origins, uniqueDXBC=len(codes),
                         bytecodeBytes=inventory['bytecodeBytes'], replayRequests=len(requests),
                         unmappedClasses=sum(not c['replacementMapped'] for c in classes), compactAllocated=False)))


if __name__ == '__main__': main()
