"""Freeze V90 sources/test tools and prepare a hash-checked one-shot deployment."""
from pathlib import Path
import hashlib
import json
import shutil
root=Path(__file__).resolve().parents[2]
sk=root/'OpenCompositeSkyrimVR';artifact=sk/'tests/artifacts/v90-current-first-reconstruction'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
files=['DrvOpenXR/ASWProvider.cpp','DrvOpenXR/ASWProvider.h','DrvOpenXR/AFWRepairQueue.h','DrvOpenXR/XrBackend.cpp',
 'DrvOpenXR/AFWProjectionDepth.h','OpenOVR/Compositor/AFWPerformanceCompare.h','OpenOVR/Compositor/AFWComparisonCapture.h',
 'OpenOVR/Compositor/AFWRuntimeGpuTimer.h','OpenOVR/Compositor/AFWRuntimeProfile.h',
 'scripts/precompile_afw.py','tests/AFWStereoGatherReplay.cpp','tests/AFWRepairQueueTests.cpp','tests/AFWRuntimeReplay.cpp',
 'tests/AFWBandwidthBenchmark.h','tests/AFWRuntimeGpuTests.cpp','tests/AFWViewEdgeTests.cpp','tests/AFWPrecompiledTests.cpp',
 'tests/test_precompile_afw.py','tests/afw_repair_comparison_report.py','tests/test_afw_repair_comparison_report.py',
 'tests/afw_performance_compare_report.py','tests/test_afw_performance_compare_report.py','tests/afw_runtime_profile_report.py',
 'tests/implement_afw_v90.py','tests/prepare_afw_v90.py','doc/AFW-v90-demand-driven-repair-20260927.md','CMakeLists.txt']
for relative in files:
    dest=artifact/'source'/relative;dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(sk/relative,dest)
for path in (sk/'tests/fixtures/stereo-gather').glob('*.hlsl'):
    dest=artifact/'source/tests/fixtures/stereo-gather'/path.name;dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(path,dest)
input_root=root/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'
shutil.copy2(input_root/'CMakeLists.txt',artifact/'source/Input-CMakeLists.txt')
tools=artifact/'tools';tools.mkdir(exist_ok=True)
for name in ['OCUAFWStereoGatherReplay','OCUAFWRepairQueueTests','OCUAFWRuntimeGpuTests','OCUAFWViewEdgeTests']:
    shutil.copy2(input_root/f'build/vs/Release/{name}.exe',tools/f'{name}.exe')
shutil.copy2(sk/'build_clean_vs/Release/OCUAFWPrecompiledTests.exe',tools/'OCUAFWPrecompiledTests.exe')
shaders=artifact/'precompiled';shaders.mkdir(exist_ok=True)
for path in (sk/'build_clean_vs/generated/afw-shaders').glob('*'):
    if path.is_file():shutil.copy2(path,shaders/path.name)
assert len(list(shaders.glob('*.cso')))==11
built=sk/'build_clean_vs/bin/Release/vrclient_x64.dll';shutil.copy2(built,artifact/'openvr_api.dll')
previous=json.loads((sk/'tests/artifacts/v88-passive-late-color/deployment.json').read_text(encoding='utf-8-sig'))
tracked=previous['unchanged']+previous['after']
assert len(tracked)==32
for item in tracked:assert digest(Path(item['path']))==item['sha256'],item['path']
game=Path('C:/SteamLibrary2/steamapps/common/SkyrimVR')
settings=game/'Data/SKSE/Plugins/CommunityShaders/SettingsUser.json'
assert digest(settings)==previous['settingsSha256']
updated=[dict(path=str(game/'openvr_api.dll'),before=digest(game/'openvr_api.dll'),source=str(artifact/'openvr_api.dll'),after=digest(built))]
marker=artifact/'NativePerformanceCompare.request';marker.write_bytes(b'V90 native-dense-queued-queued-dense-native\n')
inputs=dict(version='V90',updated=updated,unchanged=[x for x in tracked if Path(x['path'])!=game/'openvr_api.dll'],
 settings=dict(path=str(settings),sha256=digest(settings)),markerPath=str(game/marker.name),markerSha256=digest(marker))
(artifact/'deployment-inputs.json').write_text(json.dumps(inputs,indent=2)+'\n')
print('Frozen source, tools, 11 shaders and backend; verified 32 installed files plus settings. Deployment prepared, not yet performed.')
