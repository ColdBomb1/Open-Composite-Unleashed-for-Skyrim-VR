"""Freeze V149 provider allocation and derived-resource lifecycle evidence."""
from datetime import datetime
import json
from pathlib import Path
import shutil
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha
from verify_afw_owned_pipeline import validate_receipt as validate_owned

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v149-provider-creation'


def verify():
    original=baseline();sources=installed_sources();owned=validate_owned()
    proof=json.loads((BASE/'allocation-replay.json').read_text())
    assert proof['passed'] and proof['allocationPaths']==11 and proof['liveDescriptorsMatched']==10
    assert proof['providerSHA256']==sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')
    assert proof['captureSHA256']==sha(Path(proof['capture'])/'execution.jsonl')
    assert len(proof['cases'])==4 and proof['cacheReuseAndResizeChecked']
    assert proof['nativeExternalCallsModeled'] and not proof['changedProviderInstructions']
    assert not proof['changedAllocationArguments'] and not proof['wholePipelineReady']
    coverage=json.loads((BASE/'expanded-ownership.json').read_text())
    assert coverage['closedOutputResources']==93 and coverage['creationLinkedOutputs']==88
    assert coverage['missingOutputOrigins']==[2515,2518,2639,2643,2700] and not coverage['errors']
    assets=[BASE/'allocation-replay.json',BASE/'provider-symbols.txt',BASE/'creator-symbol-joins.json',BASE/'expanded-ownership.json']
    for device in ('hardware','warp'):
        path=BASE/f'{device}.json';result=json.loads(path.read_text())
        assert result['passed'] and result['device']==device and result['cases']==3
        assert result['allocationRoles']==11 and result['pixelsCompared']==258676
        assert result['negativeChecks']==60 and result['debugWarnings']==0
        assert result['independentOwnerPreserved'] and result['lazyReplacementAndRootReset']
        assert not result['wholePipelineReady'] and not result['performanceMeasured']
        assets.append(path)
    assets.append(INPUT/'build/vs/Release/OCUAFWCompactDerivedTargetTests.exe')
    paths=[INPUT/'src/AFWCompactDerivedTargets.h',INPUT/'tests/AFWCompactDerivedTargetTests.cpp',
           Path(__file__),Path(__file__).with_name('afw_provider_creation_replay.py')]
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True)
    source_files=[]
    for path in paths:
        target=snapshots/path.name;shutil.copyfile(path,target)
        source_files.append(dict(path=str(path),snapshot=str(target),sha256=sha(path)))
    report=dict(passed=True,verified=datetime.now().isoformat(),baseline=original['files'],installedSourcesUnchanged=len(sources),
                sourceFiles=source_files,ownedTargets=owned,assets=[dict(path=str(p),sha256=sha(p)) for p in assets],
                providerAllocationPaths=11,liveDescriptorsMatched=10,wholePipelineReady=False,performanceMeasured=False)
    (BASE/'verification.json').write_text(json.dumps(report,indent=2)+'\n')
    print('V149 verified: 11 allocation paths, 10 live descriptor matches, derived-resource lifecycle on hardware/WARP')


def validate_receipt():
    path=BASE/'verification.json';report=json.loads(path.read_text())
    assert report['passed'] and not report['wholePipelineReady'] and not report['performanceMeasured']
    assert report['ownedTargets']==validate_owned()
    for item in report['sourceFiles']:
        assert sha(Path(item['path']))==sha(Path(item['snapshot']))==item['sha256']
    for item in report['assets']:assert sha(Path(item['path']))==item['sha256']
    return dict(path=str(path),sha256=sha(path))


if __name__=='__main__':verify()
