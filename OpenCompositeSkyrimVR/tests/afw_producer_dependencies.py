"""Conservative dependency inventory, never authorization to suppress rendering.

Versioned private writes identify candidate images; actual issued GPU bindings
identify residual native reads. Transfers extend image ancestry. This inventory
keeps cross-frame ancestry and intentionally does not infer complete replacement
from dimensions, successful output, or a command-count percentage.
"""
from collections import Counter, defaultdict


def valid_audit(a):
    if not isinstance(a, dict) or a.get('complete') is not True or a.get('authorizedForReplacement') is not False:
        return False
    if a.get('failure') != '' or a.get('unknownStages') != 0: return False
    for key in ('draws', 'dispatches', 'operations', 'diagnosticReadbackCopies'):
        if type(a.get(key)) is not int or a[key] < 0: return False
    for key in ('qualifiedPrivateStreamDraws', 'readOnlyStagingUnmaps'):
        if key in a and (type(a[key]) is not int or a[key] < 0): return False
    for key in ('nativeReads', 'nativeWrites') + (('diagnosticNativeReads',) if 'diagnosticNativeReads' in a else ()):
        if not isinstance(a.get(key), list): return False
        ids = set()
        for e in a[key]:
            if type(e.get('resource')) is not int or e['resource'] <= 0 or e['resource'] in ids: return False
            if type(e.get('count')) is not int or e['count'] <= 0: return False
            ids.add(e['resource'])
    return True


def evidence(rows):
    """rows is a re-openable generator factory, avoiding a 200MB JSON object tree."""
    images, labels, candidates, transfers = set(), defaultdict(set), set(), []
    programs, examples = {}, defaultdict(list)
    frames, boundaries = set(), Counter()
    eligible = audited = 0
    for r in rows():
        if r.get('event') == 'resource' and r.get('kind') in (2, 3, 4): images.add(r['id'])
        if r.get('event') == 'state':
            stages=[]
            for name in ('vs','ps','cs','gs','hs','ds'):
                shader=r.get(name)
                if isinstance(shader,dict) and shader.get('sha256'):stages.append(name+'='+shader['sha256'])
            key=r.get('kind','unknown')+':'+';'.join(stages)
            if stages:
                programs[r['id']]=key
                if len(examples[key])<4:examples[key].append(r['id'])
        if r.get('event') == 'native_targets':
            for s in r['slots']: labels[s['resource']].add(f"{s['kind']}:{s['target']}")
        if r.get('phase') != 3: continue
        if r.get('event') == 'producer_boundary_access': boundaries[(r['frame'], r.get('boundary'))] += 1
        if r.get('event') == 'command' and 'replacementAccess' in r:
            frames.add(r['frame']); audited += 1
            a = r['replacementAccess']
            if a.get('eligibleWriteReceipt') is True:
                eligible += 1
                candidates.update(e['resource'] for e in a['resources'] if e.get('write') and e.get('privateWriteCommitted'))
        if r.get('event') == 'resource_operation' and r.get('operation') in ('CopyResource', 'CopySubresourceRegion', 'CopySubresourceRegion1', 'ResolveSubresource'):
            transfers.append((r.get('source', 0), r.get('destination', 0)))
    candidates &= images
    roots = set(candidates)
    # A copied depth/history image is still downstream of native eye rendering,
    # even if nobody draws directly into its allocation in the sampled frame.
    changed = True
    while changed:
        changed = False
        for source, target in transfers:
            if source in candidates and target in images and target not in candidates:
                candidates.add(target); changed = True
    leaks, native_consumers, imports, failures = Counter(), Counter(), Counter(), Counter()
    diagnostic_reads = Counter()
    counts = Counter(); stale = set(); stale_reads = Counter(); native_writes = Counter()
    for r in rows():
        if r.get('phase') != 3: continue
        event = r.get('event'); audit = r.get('producerAccess')
        context = programs.get(r.get('state'),f"{event}:{r.get('state', r.get('boundary', r.get('operation', 'unknown')))}")
        required = event == 'producer_boundary_access' or (event == 'command' and 'replacementAccess' in r)
        if audit is None:
            if required: failures['missing_producer_access'] += 1
        else:
            counts['reports'] += 1
            if not valid_audit(audit): failures[audit.get('failure') or 'invalid_producer_access'] += 1
            else:
                for name in ('draws', 'dispatches', 'operations', 'diagnosticReadbackCopies'): counts[name] += audit[name]
                for name in ('qualifiedPrivateStreamDraws','readOnlyStagingUnmaps'): counts[name] += audit.get(name,0)
                for e in audit.get('diagnosticNativeReads',[]): diagnostic_reads[(context,e['resource'])] += e['count']
                for e in audit['nativeReads']:
                    rid = e['resource']
                    if rid in candidates: leaks[(context, rid)] += e['count']
                    if rid in stale: stale_reads[(context, rid)] += e['count']
                for e in audit['nativeWrites']: native_writes[e['resource']] += e['count']
        access = r.get('replacementAccess', {})
        if event == 'command':
            if access.get('eligibleWriteReceipt'):
                stale.update(e['resource'] for e in access['resources'] if e['write'] and e['resource'] in images)
            elif access.get('nativeCommandSuppressed') is not True:
                for e in access.get('resources', []):
                    if e.get('read') and e['resource'] in candidates: native_consumers[(context, e['resource'])] += 1
        if event == 'resource_operation' and r.get('source') in candidates:
            source, target = r['source'], r.get('destination', 0)
            t = r.get('privateTransfer', {})
            advanced = (type(t.get('sourceRevision')) is int and t['sourceRevision'] > 0 and
                        type(t.get('destinationBefore')) is int and type(t.get('destinationAfter')) is int and
                        t['destinationAfter'] > t['destinationBefore'] >= 0)
            imports[(r.get('operation'), source, target, advanced)] += 1
            if source in stale and target in images: stale.add(target)
        # A clear/partial native write does not certify restoration of the other
        # eye, mips, stencil, history, or subresources. Keep stale conservatively.
    for frame in frames:
        for boundary in ('begin', 'final', 'end'):
            if boundaries[(frame, boundary)] != 1: failures[f'{boundary}_coverage'] += 1
    if not frames or not audited or not eligible: failures['empty_world_write_evidence'] += 1
    if counts['draws'] == 0 or counts['dispatches'] == 0 or counts['operations'] == 0: failures['empty_issued_gpu_work'] += 1
    def groups(counter):
        return [dict(context=c, sampleStates=examples[c], resource=r, targets=sorted(labels[r]), count=n) for (c, r), n in counter.most_common()]
    return dict(complete=not failures, failures=dict(failures), frames=sorted(frames), auditedCommands=audited,
        eligibleWriteCommands=eligible, candidateImages=sorted(roots), downstreamImages=sorted(candidates-roots),
        observedWork=dict(counts), diagnosticNativeReads=groups(diagnostic_reads), residualNativeReads=groups(leaks), potentialStaleReads=groups(stale_reads),
        unownedNativeConsumers=groups(native_consumers),
        nativeImageWrites=[dict(resource=r, targets=sorted(labels[r]), count=n) for r,n in native_writes.most_common()],
        downstreamTransfers=[dict(operation=op,source=s,destination=d,privateTransferAdvanced=a,count=n)
            for (op,s,d,a),n in imports.most_common()],
        nativeWorldSuppressed=False, performanceMeasured=False, authorizedForReplacement=False,
        scope='Captured world commands, frame/final/submission boundaries; conservative image ancestry; not a complete lifetime or GPU savings proof')
