"""Validate V125 allocation observations and prepare a non-mutating domain plan.

Dimensions alone never authorize halving a target. Aliases retain their source
identity; shadow/UI allocations remain independent. This report does not claim
compact runtime correctness, complete shader coverage, or performance savings.
"""
import argparse
import json
from pathlib import Path
import re
import struct

TAG = 'AFW TargetDomain V125: '
FIELDS = ('ordinal kind id thread renderer caller callerRVA props readable unchanged texture valid '
          'width height format mips array samples quality usage bind cpu misc').split()
HEX = {'renderer', 'caller', 'callerRVA', 'texture'}
BOOLEANS = {'readable', 'unchanged', 'valid'}
VERIFIED_COLORS = {1: 'main', 2: 'main copy', 4: 'normals', 5: 'normals swap',
                   7: 'motion vectors', 81: 'temporal accumulation'}


def boolean(value):
    if value in ('1', 'true'):
        return True
    if value in ('0', 'false'):
        return False
    raise ValueError('Unknown boolean: ' + value)


def report(text):
    reasons, rows, installed, lifecycle = [], [], False, []
    for line in text.splitlines():
        if TAG not in line:
            continue
        event = line.split(TAG, 1)[1]
        if event.startswith('installed '):
            if installed:
                reasons.append('duplicate_install')
            installed = True
            if event != 'installed colorRVA=dbc440 depthRVA=dbc860 colorBytes=40 depthBytes=28 readOnly=true limit=2048':
                reasons.append('install_contract_mismatch')
        elif event.startswith('record '):
            try:
                values = dict(re.findall(r'(\w+)=(\S+)', event))
                if set(values) != set(FIELDS):
                    raise ValueError('record fields')
                row = {k: (boolean(v) if k in BOOLEANS else v if k == 'props'
                           else int(v, 16 if k in HEX else 10)) for k, v in values.items()}
                if row['kind'] not in (0, 1) or row['id'] not in range(125 if row['kind'] == 0 else 21):
                    raise ValueError('target index')
                raw = bytes.fromhex(row['props'])
                if len(raw) != (40 if row['kind'] == 0 else 28):
                    raise ValueError('opaque VR properties truncated')
                row['requestedWidth'], row['requestedHeight'] = struct.unpack_from('<II', raw)
                if row['kind'] == 0:
                    row['requestedFormat'] = struct.unpack_from('<I', raw, 8)[0]
                    row['mipLevel'], row['aliasTarget'] = struct.unpack_from('<iI', raw, 16)
                else:
                    row['requestedArray'] = struct.unpack_from('<I', raw, 8)[0]
                if not row['readable'] or not row['unchanged']:
                    reasons.append('failed_observation_' + str(row['ordinal']))
                if not row['renderer']:
                    reasons.append('invalid_renderer_' + str(row['ordinal']))
                rows.append(row)
            except (ValueError, KeyError, struct.error) as exc:
                reasons.append('malformed_record: ' + str(exc))
        elif event.startswith('lifecycle '):
            found = re.fullmatch(r'lifecycle message=(\d+) records=(\d+)', event)
            if found:
                lifecycle.append(dict(message=int(found[1]), records=int(found[2])))
            else:
                reasons.append('malformed_lifecycle')
        else:
            reasons.append('observer_error: ' + event)
    if not installed:
        reasons.append('observer_not_installed')
    rows.sort(key=lambda r: r['ordinal'])
    if [r['ordinal'] for r in rows] != list(range(1, len(rows) + 1)):
        reasons.append('record_gap_or_duplicate')
    mains = [r for r in rows if r['kind'] == 0 and r['id'] == 1]
    if not mains:
        reasons.append('main_allocation_missing')
    renderers = {r['renderer'] for r in rows}
    if len(renderers) > 1:
        reasons.append('multiple_renderer_instances_require_review')
    # Each actual main allocation starts a generation. Pre-main allocations are
    # kept distinct instead of assigned an invented generation.
    generation, main, generations, parents = 0, None, [], {}
    for row in rows:
        if row['kind'] == 0 and row['id'] == 1:
            generation += 1
            main = row
            parents = {}
            if main['requestedWidth'] != main['width'] or main['requestedHeight'] != main['height']:
                reasons.append('main_request_descriptor_mismatch')
            if main['width'] % 2 or main['mipLevel'] != -1 or main['array'] != 1 or main['samples'] != 1:
                reasons.append('unsupported_main_storage')
            generations.append(dict(generation=generation, ordinal=row['ordinal'],
                                    packedWidth=main['width'], eyeWidth=main['width'] // 2,
                                    eyeHeight=main['height'], texture=main['texture']))
        row['generation'] = generation
        alias = row['kind'] == 0 and row['mipLevel'] != -1
        if alias:
            parent = parents.get(row['aliasTarget'])
            mip = row['mipLevel']
            # The reviewed native alias branch (dbc5ee..dbc6e4) creates views
            # from the parent's texture and never assigns an owned texture to
            # the alias slot. Keep the absent view descriptors explicit.
            expected = ([max(1, parent['width'] >> mip), max(1, parent['height'] >> mip)]
                        if parent and 0 <= mip < parent['mips'] else None)
            if not parent or not parent['valid'] or expected != [row['requestedWidth'], row['requestedHeight']]:
                reasons.append('invalid_alias_dependency_' + str(row['ordinal']))
            if not row['valid'] and (row['texture'] or any(row[k] for k in ('width', 'height', 'format', 'mips', 'array', 'samples', 'quality', 'usage', 'bind', 'cpu', 'misc'))):
                reasons.append('inconsistent_absent_alias_descriptor_' + str(row['ordinal']))
            row['observation'] = 'alias_properties_and_parent_descriptor_only'
            row['aliasViewDescriptorObserved'] = False
            row['aliasParentOrdinal'] = parent['ordinal'] if parent else None
            row['aliasParentTexture'] = parent['texture'] if parent else None
            row['derivedMipDimensions'] = expected
        else:
            if not row['valid'] or not all(row[k] > 0 for k in ('texture', 'width', 'height', 'mips', 'array', 'samples')):
                reasons.append('invalid_descriptor_' + str(row['ordinal']))
            row['observation'] = 'owned_texture_descriptor'
            if row['kind'] == 0:
                parents[row['id']] = row
        row['staticallyVerifiedFamily'] = (VERIFIED_COLORS.get(row['id']) if row['kind'] == 0
                                          else 'main depth' if row['id'] == 0 else None)
        if row['kind'] == 0 and 115 <= row['id'] <= 124 or row['kind'] == 1 and row['id'] in (9, 11, 12, 13, 16):
            row['plan'] = 'preserve_independent_UI_allocation'
        elif row.get('mipLevel', -1) != -1:
            row['plan'] = 'alias_dependency_requires_view_and_source_audit'
        elif main and (row['width'], row['height']) == (main['width'], main['height']):
            row['plan'] = ('compact_source_candidate_requires_view_shader_history_contract'
                           if row['staticallyVerifiedFamily'] else 'same_grid_is_not_domain_proof')
            row['proposedDimensionsOnly'] = [main['width'] // 2, main['height']]
        else:
            row['plan'] = 'preserve_until_dimension_producer_is_verified'
        row['mutateAuthorized'] = False
    return dict(version='V125 target domain observations', complete=not reasons, reasons=sorted(set(reasons)),
                records=rows, mainGenerations=generations, rendererCount=len(renderers), lifecycle=lifecycle,
                observedCreationCalls=len(rows), descriptorsOnly=True, allocationMutation=False,
                ownedDescriptorCount=sum(r['observation'] == 'owned_texture_descriptor' for r in rows),
                aliasPropertiesCount=sum(r['observation'] != 'owned_texture_descriptor' for r in rows),
                aliasViewDescriptorsObserved=False,
                runtimeCompactPipelineProven=False, performanceSavingsMeasured=False,
                limits='Native color/depth allocator workers only. Does not inventory direct D3D feature allocations, '
                       'view subresources, camera buffers, all dispatch extents or command lists. Alias slots need not '
                       'own textures: their captured requested dimensions are checked against an earlier observed parent '
                       'mip, but the actual alias view descriptors were not captured. No frame GPU readback. '
                       'Generation count describes main allocations, not save loads; a reload may reuse resources.')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('log', type=Path)
    ap.add_argument('output', type=Path)
    args = ap.parse_args()
    result = report(args.log.read_text(encoding='utf-8-sig', errors='replace'))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: result[k] for k in ('complete', 'reasons', 'observedCreationCalls', 'mainGenerations')}))
    return 0 if result['complete'] else 2


if __name__ == '__main__':
    raise SystemExit(main())
