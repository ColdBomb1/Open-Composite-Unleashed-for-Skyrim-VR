"""Run from the repository root with the prior verified gameplay pack and Release test tools available."""
from pathlib import Path
import json,subprocess,hashlib,shutil
root=Path.cwd();out=root/'build-foveated/afw-direct-fixes-20261110';prior=root/'build-foveated/afw-direct-gameplay-20261110'
source=root/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye';exe=root/'build-foveated-input/Release'
out.mkdir(parents=True, exist_ok=True)
# The continuous renderer test loads its native water fixture beside the warp manifest.
shutil.copyfile(prior/'native-water-programs.json', out/'native-water-programs.json')
def compile(name,tool,job):
 p=out/(name+'.json');p.write_text(json.dumps(job,indent=2))
 r=subprocess.run([str(exe/tool),'hardware',str(p),str(out/name)],capture_output=True,text=True)
 (out/(name+'.log')).write_text(r.stdout+r.stderr);print(name,r.returncode)
 if r.returncode:print(r.stderr);raise SystemExit(r.returncode)
 return json.loads((out/name/'programs.json').read_text())
player=compile('player','OCUAFWFinishedPlayerTests.exe',dict(compileSource=str(source),playerDepthRanges=True))
macros=dict(AFW_WORLD_PHASE='1',AFW_HISTORY_PRIMARY='1',AFW_MATERIAL_MOTION='1',AFW_HISTORY_CUBIC='0.5',AFW_HISTORY_DETAIL_GATE='1',AFW_CACHE_USABILITY='1',AFW_GATHER_CACHED_USABILITY='1',AFW_LOOP_GATHER_REFINEMENT='1',AFW_LOOP_GATHER_ROWS='1',AFW_CURRENT_BORDER_VISIBILITY='1')
gather=compile('history-gather','OCUAFWFinishedWarpTests.exe',dict(compileSource=str(source),entries=['GatherSeeds'],macros=macros))
warp=json.loads((prior/'warp-programs.json').read_text())
original=out/'original-source';original.mkdir(exist_ok=True)
for name in ['mesh.hlsl','gather.hlsl']:
 content=subprocess.check_output(['git','show','e097a9f:OpenCompositeSkyrimVR/tests/fixtures/finished-eye/'+name])
 (original/name).write_bytes(content)
old_macros={k:v for k,v in macros.items() if k!='AFW_CURRENT_BORDER_VISIBILITY'}
baseline=compile('baseline-gather','OCUAFWFinishedWarpTests.exe',dict(compileSource=str(original),entries=['GatherSeeds'],macros=old_macros))
assert baseline[0]['sha256']==warp['historyPrimaryWorld'][1]['sha256'], 'baseline gather does not reproduce deployed bytecode'
warp['player'][1]=player[1];warp['player'][2]=player[2];warp['playerDepthRanges']=True
warp['historyPrimaryWorld'][1]=gather[0]
(out/'warp-programs.json').write_text(json.dumps(warp,indent=2))
receipt=dict(baselineReproducesDeployedShader=True,baseline=baseline,sourceSHA256={str(p.relative_to(root)):hashlib.sha256(p.read_bytes()).hexdigest() for p in [source/'mesh.hlsl',source/'gather.hlsl',source/'player-geometry-mask.hlsl',source/'player-geometry-color.hlsl']},macros=macros,player=player,gather=gather)
(out/'compile-receipt.json').write_text(json.dumps(receipt,indent=2))
