"""V327: capture all native water color terms together; rendering otherwise V326."""
import os
import subprocess
from pathlib import Path
from afw_direct_stereo_benchmark import ROOT, INPUT, ARTIFACTS, read, write, sha
from prepare_afw_source_diagnostic import main as prepare_source


def main():
    prepare_source(327,326,True)
    out=ARTIFACTS/'v327-direct-render-benchmark';overlay=out/'water-terms-overlay'
    (overlay/'Common').mkdir(parents=True,exist_ok=True)
    native=ARTIFACTS/'v132-native-catalog/20261002-175833-526307/staged/native'
    code=(native/'Water.hlsl').read_text()
    code=code.replace('float4 Lighting: SV_Target0;', 'float4 Lighting: SV_Target0;\n'+
        '\n'.join(f'float4 AFWTerm{i}: SV_Target{i};' for i in range(1,8)))
    marker='PS_OUTPUT main(PS_INPUT input)'
    assert code.count(marker)==2
    code=code.replace(marker,'cbuffer AFWMaterialEvidence : register(b10) { float4 AFWDrawInfo; };\n'+
        'PS_OUTPUT main(PS_INPUT input, uint AFWPrimitive : SV_PrimitiveID)')
    marker='float3 finalColor = lerp(refractionColor, finalColorPreFog, diffuseOutput.refractionMul);'
    assert code.count(marker)==1
    code=code.replace(marker,marker+'''
    // Diagnostic MRTs only. Target0 and every native color expression above
    // remain intact. No term is disabled, replaced, or fed into rendering.
    psout.AFWTerm1 = float4(normal, fresnel);
    psout.AFWTerm2 = float4(specularColor, specularFraction);
    psout.AFWTerm3 = float4(diffuseOutput.refractionColor, diffuseOutput.refractionMul);
    psout.AFWTerm4 = float4(diffuseOutput.refractionDiffuseColor, surfaceShadow);
    psout.AFWTerm5 = float4(preFogColor * PosAdjust[eyeIndex].w, Color::FogAlpha(fogDistanceFactor));
    psout.AFWTerm6 = float4(fogColor, Color::FogAlpha(fogFactor));
    psout.AFWTerm7 = float4(AFWPrimitive, AFWDrawInfo.x, depth, diffuseOutput.skylightingDiffuse);
''')
    (overlay/'Water.hlsl').write_text(code)
    (overlay/'Common/AFWCompactDomain.hlsli').write_text('// No camera or coordinate changes in this diagnostic.\n')
    job=read(ARTIFACTS/'v191-water-materials/camera-job.json')
    job['compilerSHA256']=sha(Path(os.environ['SystemRoot'])/'System32/D3DCompiler_47.dll')
    job['bytecodeOutput']=str(out/'water-terms-bytecode')
    write(out/'water-terms-job.json',job)
    write(out/'water-terms-overlay.json',dict(overlayFiles=[dict(path=p.relative_to(overlay).as_posix(),sha256=sha(p)) for p in overlay.rglob('*') if p.is_file()]))
    with (out/'water-terms-compile.txt').open('w') as log:
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),str(native),str(overlay),
            str(out/'water-terms-job.json'),str(out/'water-terms-overlay.json'),str(out/'water-terms-results.jsonl')],check=True,stdout=log,stderr=subprocess.STDOUT)
    import json
    rows=[json.loads(l) for l in (out/'water-terms-results.jsonl').read_text().splitlines()]
    assert len(rows)==2
    programs=[]
    for row in rows:
        assert row['native']['matched'],row
        a,b=row['variants'];assert a['compiled'] and b['compiled'] and a['sha256']==b['sha256'],row
        # The extra outputs/diagnostic CB are intentional, not a drop-in ABI.
        programs.append(dict(nativeSHA256=row['native']['reproducedSHA256'],diagnostic=dict(path=a['bytecodeFile'],sha256=a['sha256'])))
    manifest=read(out/'warp-programs.json');manifest['waterMaterialEvidence']=programs;write(out/'warp-programs.json',manifest)
    write(out/'water-terms-preparation.json',dict(passed=True,programs=programs,nativeSourceSHA256=sha(native/'Water.hlsl'),
        diagnosticSourceSHA256=sha(overlay/'Water.hlsl'),sameCameraAndCoordinates=True,terms=['normal_fresnel','reflection_fraction',
        'refraction_fraction','diffuse_surfaceShadow','aboveFog_alpha','underFog_alpha','primitive_draw_depth_skylight'],
        nativeOutputExpressionUnchanged=True,performanceBenchmark=False))
    preparation=read(out/'source-preparation.json')
    preparation.update(materialFrames=8,materialFramesPerWindow=2,materialPlanesPerFrame=7,budgetBytes=768*1024**2,
        expectedCaptureBytes=32*896*384*44+8*896*384*64,
        retainedMaterialGPUBytes=7294*3647*64,
        shaderInstrumentation='Seven additional owned MRTs on existing material draws; target0 expression retained')
    write(out/'source-preparation.json',preparation)
    print('V327 water-material diagnostic compiled; both native programs reproduced exactly.')


if __name__=='__main__':main()
