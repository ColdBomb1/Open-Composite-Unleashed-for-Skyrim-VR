$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v114-xr-color-capture'
$previous=Join-Path $PSScriptRoot 'artifacts/v113-submitted-stage-trace'
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve the existing V114 receipt.'}
$record=Get-Content -LiteralPath (Join-Path $previous 'deployment.json') -Raw | ConvertFrom-Json
$lastRun=Get-Content -LiteralPath (Join-Path $previous 'run-20261001-0325/run-result.json') -Raw | ConvertFrom-Json
if($lastRun.result -ne 'STOPPED' -or $lastRun.frames -ne 256 -or $lastRun.reason -ne 'color_stage_trace_failed' -or $lastRun.capturedEyeFrames -ne 0 -or $lastRun.stopReceipts -ne 1 -or $lastRun.completeReceipts -ne 0 -or !$lastRun.acceptedSubmitInPlayerVerified){throw 'V113 failed-capture archive gate incomplete.'}
$restored=Get-Content -LiteralPath (Join-Path $previous 'restoration-latest.json') -Raw | ConvertFrom-Json
if(!$restored.verified){throw 'V113 restoration not verified.'}
$proven=Join-Path $PSScriptRoot 'artifacts/v109-selected-player-depth'
$selected=Get-Content -LiteralPath (Join-Path $proven 'run-20260930-1018/run-result.json') -Raw | ConvertFrom-Json
if($selected.result -ne 'COMPLETE' -or $selected.selectedDepthDraws -le 0 -or $selected.selectedPlayerDraws -ne $selected.projectionDraws -or !$selected.menuResetVerified -or $selected.stopReceipts -ne 0){throw 'V109 selected depth/Lighting/reset proof incomplete.'}
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'Another diagnostic request is present.'}
New-Item -ItemType Directory -Force -Path $artifact | Out-Null
foreach($file in $record.files){
    if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Accepted baseline changed: '+$file.path)}
    $backup=Join-Path $artifact $file.backup
    if(!(Test-Path -LiteralPath $backup)){Copy-Item -LiteralPath $file.path -Destination $backup}
    if((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup hash mismatch.'}
}
$evidence=Join-Path $PSScriptRoot 'artifacts/v106-packed-mask/run-20260929-0927'
$local=Join-Path $artifact 'local-validation'
$reused=Join-Path $proven 'local-validation'
$validation=Get-Content -LiteralPath (Join-Path $local 'final-validation-manifest.json') -Raw | ConvertFrom-Json
if(!$validation.passed -or !$validation.productionBuildsCurrent -or !$validation.hardwareAndWARP -or $validation.matchedColorStages -ne 3 -or !$validation.runtimeTypelessFormatVerified){throw 'Fresh stage trace validation incomplete.'}
foreach($entry in $validation.files){if((Get-FileHash -LiteralPath (Join-Path $workspace $entry.path)).Hash.ToLowerInvariant() -ne $entry.sha256){throw 'Validated file changed before deployment.'}}
$reuseProof=Get-Content -LiteralPath (Join-Path $local 'reused-proof.json') -Raw | ConvertFrom-Json
if(!$reuseProof.pixelAndScopeAlgorithmsUnchanged -or !$reuseProof.freshPipelineTests -or !$reuseProof.depthTestsReusedUnchanged){throw 'GPU proof reuse not verified.'}
foreach($entry in $reuseProof.files){
    if((Get-FileHash -LiteralPath (Join-Path $workspace $entry.path)).Hash.ToLowerInvariant() -ne $entry.sha256){throw 'GPU proof dependency changed.'}
}
foreach($entry in $reuseProof.evidence){
    if((Get-FileHash -LiteralPath (Join-Path $workspace $entry.evidence)).Hash.ToLowerInvariant() -ne $entry.sha256){throw 'Reused evidence changed.'}
}
foreach($device in @('hardware','warp')){
    $world=Get-Content -LiteralPath (Join-Path $evidence "frame-fixed-$device/result.json") -Raw | ConvertFrom-Json
    if(!$world.complete -or $world.cases -ne 4 -or $world.checks -ne 12333 -or !$world.runtimeComponent){throw ('Incomplete world validation: '+$device)}
    $player=Get-Content -LiteralPath (Join-Path $evidence "player-verified2-$device/result.json") -Raw | ConvertFrom-Json
    if(!$player.complete -or $player.cases -ne 4 -or $player.nativeTargetGPUInputs -ne 0 -or $player.performanceRepresentative){throw ('Incomplete player/UI validation: '+$device)}
    $mono=Get-Content -LiteralPath (Join-Path $reused "mono-$device/result.json") -Raw | ConvertFrom-Json
    if(!$mono.complete -or $mono.cases -ne 4 -or $mono.originalDraws -ne 100 -or !$mono.sourceRasterExact -or !$mono.deformationExact -or !$mono.partnerRasterEmpty -or $mono.materialPixelsReplayed -or $mono.performanceRepresentative -or [Math]::Abs($mono.selectedVSInvocations*2.0/$mono.nativeVSInvocations-1.0) -gt 0.01){throw ('Incomplete actual-shader single-eye proof: '+$device)}
    $collector=Get-Content -LiteralPath (Join-Path $reused "collector-final-$device.txt") -Raw
    if($collector -notmatch 'PASS checks=594 originalColorByteIdentical=1 vertexIdentityVerified=1 noReadbackInProducer=1'){throw ('Incomplete live collector validation: '+$device)}
    $depth=Get-Content -LiteralPath (Join-Path $local "depth-$device.txt") -Raw
    if($depth -notmatch 'FINISHED DEPTH PASS realInstalledShaders=1 physicalEyes=2 packedGrid=64x48 beforeWorldSequence=1 afterWorldSequence=1 sourceDepthExact=1 sourceMRTExact=1 partnerEmpty=1 cbRangesRestored=1 noD3DWarnings=1'){throw ('Incomplete selected player prepass proof: '+$device)}
    $permutations=Get-Content -LiteralPath (Join-Path $reused "depth-permutations-$device.txt") -Raw
    if($permutations -notmatch 'PASS 104 native/patched shader compilations; family contracts; excluded permutations bytecode unchanged'){throw ('Incomplete depth shader exclusions: '+$device)}
    foreach($proof in @('pipeline','engine','deferred','bindings')){
        $proofText=Get-Content -LiteralPath (Join-Path $local $(if($proof -eq 'pipeline'){"pipeline-$device-final.txt"}else{"$proof-$device.txt"})) -Raw
        $ok=switch($proof){
            'pipeline' {$proofText -match 'PIPELINE PASS frameIdentity=1 resetReprime=1 samePhysicalEye=1 registeredRectangularDepth=1 actualNativeShaders=1 UtilityAndInstancedTree=1 sourceDepthAndMRTExact=1 engineLeaseRestored=1 noD3DWarnings=1'}
            'engine' {$proofText -match 'PASS: 9216 per-eye pixel comparisons, family=0'}
            'deferred' {$proofText -match '2820105 checks, 2819880 exact output components, 11 shader variants'}
            'bindings' {$proofText -match 'checks=565 callbacks=61 discovered=20 old_guard_reproduced=1 lost_hook_rejected=1 late_backend_chain=1 native_reference_bindings=0 readiness_config_aware=1'}
        }
        if(!$ok){throw ("Incomplete $proof validation: $device")}
        if($proof -eq 'pipeline' -and $proofText -notmatch 'submitInsidePlayer=1 submitAfterReturn=1 duplicateWorkRejected=1 failedSealRejected=1 submittedColorsExact=1 submittedSourceUnchanged=1 colorPairsBounded=1 matchedColorStages=3 stageSourcesUnchanged=1 packedAndXRCropsExact=1 stageWindowWrapVerified=1 runtimeTypelessFormat=1 declaredSRGBBytesExact=1 failedEndpointPreservesOtherStages=1'){throw 'Submission barrier/color probe proof incomplete.'}
    }
    foreach($name in @("frame-fixed-$device.txt","player-verified2-$device.txt")){
        Copy-Item -LiteralPath (Join-Path $evidence $name) -Destination (Join-Path $artifact $name)
    }
}
foreach($device in @('hardware','warp')){
    $native=Get-Content -LiteralPath (Join-Path $local "bindings-native-$device.txt") -Raw
    if($native -notmatch 'checks=563 callbacks=61 discovered=20 old_guard_reproduced=1 lost_hook_rejected=1 late_backend_chain=0 native_reference_bindings=1 readiness_config_aware=1'){throw ('Incomplete native-reference binding proof: '+$device)}
}
$exports=Get-Content -LiteralPath (Join-Path $local 'binding-export-summary.json') -Raw | ConvertFrom-Json
if(!$exports.passed -or $exports.configurations -ne 6 -or $exports.deviceChecks -ne 12){throw 'Production readiness export gate incomplete.'}
$candidateBackend=Join-Path $workspace 'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll'
$candidateHash=(Get-FileHash -LiteralPath $candidateBackend).Hash.ToLowerInvariant()
foreach($case in $exports.results){if(!$case.passed -or $case.dllSha256 -ne $candidateHash -or $case.bindings.Count -ne 2 -or ($case.bindings | Where-Object {!$_.passed})){throw 'Production readiness export candidate mismatch.'}}
$regression=Get-Content -LiteralPath (Join-Path $local 'readiness-regression-comparison.json') -Raw | ConvertFrom-Json
if(!$regression.productionExportsVerified -or $regression.oldV110ImmediateReady -or !$regression.correctedV114ImmediateReady -or $regression.newDllSha256 -ne $candidateHash){throw 'V110 readiness deadlock regression proof incomplete.'}
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll') -Destination (Join-Path $artifact 'openvr_api.dll')
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OpenCompositeInput.dll') -Destination (Join-Path $artifact 'OpenCompositeInput.dll')
$config=Join-Path $previous 'opencomposite-test.ini'
if((Get-FileHash -LiteralPath $config).Hash.ToLowerInvariant() -ne 'b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8'){throw 'Reference configuration changed.'}
Copy-Item -LiteralPath $config -Destination (Join-Path $artifact 'opencomposite-test.ini')
$record.version='V114-xr-color-capture'
$record.deployedAt=(Get-Date).ToString('o')
$record.artifact=$artifact
$record.scope='Unchanged audited world/player reductions and offscreen reconstruction; Input V113 unchanged. Matching pre-UI/game-final/XR-copy eye pairs before and after menu. Capture typeless XR storage using actual swapchain declaration, encoded bytes unchanged. Preserve completed other stages if endpoint fails. Finish once both batches saved, at least 512 frames and post-menu reprime, cap 4096. No displayed finished warp or full-frame performance comparison.'
$record.nativeReferenceOnly=$false
$record | Add-Member NoteProperty selectedPlayerLighting $true -Force
$record | Add-Member NoteProperty nativePlayerDepthStereo $null -Force
$record | Add-Member NoteProperty selectedPlayerDepth $true -Force
$record | Add-Member NoteProperty otherUtilityNative $true -Force
$record | Add-Member NoteProperty nativeWorldStereo $null -Force
$record | Add-Member NoteProperty selectedWorldPipeline $true -Force
$record | Add-Member NoteProperty originalPostProcessingRetained $true -Force
$record.markers=@('FinishedEyeWorld.request','FinishedEyeMonoPlayer.request','FinishedEyeMonoDepth.request','FinishedEyeEngine.request')
$record.marker='FinishedEyeWorld.request'
$record.afwReconstructionActive=$true
$record.offscreenOnly=$true
$record.singleEyeRendering=$false
$record | Add-Member NoteProperty configurationAwareBindingReadiness $true -Force
$record | Add-Member NoteProperty submissionBarrierSealing $true -Force
$record | Add-Member NoteProperty submittedColorProbeFrames 24 -Force
$record | Add-Member NoteProperty colorTraceStages @('before-ui','game-final','xr-copy') -Force
$record | Add-Member NoteProperty colorTracePhases @('before-menu','after-menu') -Force
$record | Add-Member NoteProperty whiteOutputStopThreshold $null -Force
$record | Add-Member NoteProperty typelessXRCaptureDeclaredFormat $true -Force
$record | Add-Member NoteProperty failedEndpointPreservesOtherStages $true -Force
foreach($file in $record.files){$file.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $file.source)).Hash.ToLowerInvariant()}
$record.parserEvidence=Join-Path $artifact ('parser-predeploy-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
$prepared=Join-Path $artifact 'deployment-prepared.json'
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $prepared -Encoding utf8
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $artifact 'openvr_api.dll') (Join-Path $artifact 'opencomposite-test.ini') $prepared $record.parserEvidence --dependency-directory $record.game --binding-runner (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OCUAFWBindingReadinessSmoke.exe') --binding-ready 1
if($LASTEXITCODE -ne 0){throw 'Parser smoke failed; installed files unchanged.'}
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Skyrim started during verification.'}
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'A diagnostic request appeared during verification.'}
foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw 'Baseline changed during verification.'}}
try{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.source) -Destination $file.path}
    foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.deployedSha256){throw 'Installed hash mismatch.'}}
    foreach($name in $record.markers){[IO.File]::WriteAllText((Join-Path $record.game $name),"V114 unchanged selected audited world/player; matching three color stages before/after menu; post/XR retained; generated output offscreen; native partner incomplete; not a frame-time comparison`n")}
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Encoding utf8
}catch{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.backup) -Destination $file.path}
    foreach($name in $record.markers){$marker=Join-Path $record.game $name
        if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ($name+'-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}}
    throw
}
$record | ConvertTo-Json -Depth 8
