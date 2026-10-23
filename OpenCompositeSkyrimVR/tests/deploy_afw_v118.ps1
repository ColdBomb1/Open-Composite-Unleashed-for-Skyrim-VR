$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$artifact=Join-Path $PSScriptRoot 'artifacts/v118-scene-transitions'
$old=Join-Path $PSScriptRoot 'artifacts/v115-finished-presentation'
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve the existing V118 receipt.'}
$record=Get-Content -LiteralPath (Join-Path $old 'deployment.json') -Raw | ConvertFrom-Json
if($record.game -ne 'C:/SteamLibrary2/steamapps/common/SkyrimVR'){throw 'Unexpected game directory.'}
$accepted=Get-Content -LiteralPath (Join-Path $old 'run-20261001-042034/run-result.json') -Raw | ConvertFrom-Json
if($accepted.result -ne 'COMPLETE' -or !$accepted.displayedQualityPassed -or !$accepted.menuResetVerified -or $accepted.stopReceipts -ne 0){throw 'V115 visual/reset acceptance incomplete.'}
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'Another diagnostic request is present.'}
$validation=Get-Content -LiteralPath (Join-Path $artifact 'local-validation/final-validation-manifest.json') -Raw | ConvertFrom-Json
if(!$validation.nativeObservationWithoutReduction -or !$validation.guardedSceneWithdrawal){throw 'Scene transition/native timer regression proof incomplete.'}
if(!$validation.passed -or !$validation.productionBuildsCurrent -or !$validation.hardwareAndWARP -or !$validation.partialBoundaryOwnership -or !$validation.originalFinalShaderSelected -or !$validation.nonunitSamplingExact -or !$validation.toneMapFull -or !$validation.asynchronousQueries -or !$validation.completePairABBA -or !$validation.noPartnerPostProcessing){throw 'V118 local proof incomplete.'}
foreach($entry in $validation.files){
    if((Get-FileHash -LiteralPath (Join-Path $workspace $entry.path)).Hash.ToLowerInvariant() -ne $entry.sha256){throw ('Validated file changed: '+$entry.path)}
}
$reuse=Get-Content -LiteralPath (Join-Path $artifact 'local-validation/reused-proof.json') -Raw | ConvertFrom-Json
foreach($entry in $reuse.files){if((Get-FileHash -LiteralPath (Join-Path $workspace $entry.path)).Hash.ToLowerInvariant() -ne $entry.sha256){throw 'Reused shader/reduction source changed.'}}
foreach($entry in $reuse.evidence){if((Get-FileHash -LiteralPath (Join-Path $workspace $entry.evidence)).Hash.ToLowerInvariant() -ne $entry.sha256){throw 'Reused proof changed.'}}
$shaders=Get-Content -LiteralPath (Join-Path $artifact 'installed-shader-integrity-before.json') -Raw | ConvertFrom-Json
if($shaders.shadersCompared -ne 150){throw 'Installed shader proof incomplete.'}
foreach($entry in $shaders.files){if((Get-FileHash -LiteralPath $entry.path).Hash.ToLowerInvariant() -ne $entry.sha256){throw 'Installed shader changed.'}}
foreach($file in $record.files){
    if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Accepted baseline changed: '+$file.path)}
    $backup=Join-Path $artifact $file.backup
    if(!(Test-Path -LiteralPath $backup)){Copy-Item -LiteralPath $file.path -Destination $backup}
    if((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup changed.'}
    $file.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $file.source)).Hash.ToLowerInvariant()
}
if((Get-FileHash -LiteralPath (Join-Path $artifact 'opencomposite-test.ini')).Hash.ToLowerInvariant() -ne 'b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8'){throw 'Reference test INI changed.'}
$record.version='V118-post-chain'
$record.deployedAt=(Get-Date).ToString('o')
$record.artifact=$artifact
$record.performanceRepresentative=$false
$record | Add-Member NoteProperty nativeOwnerWithoutReduction $true -Force
$record | Add-Member NoteProperty expectedSceneWithdrawal $true -Force
$record.scope='Four 512-pair blocks: canvas native, finished AFW, finished AFW, canvas native. Menus pause scheduling and reset 120-sample settling. Asynchronous GPU intervals span native player-view entry to second XR copy; include queue idle and exclude earlier work. Native reference uses the same wider AFW canvas, not ordinary native/V93. Selected source-world and partner-UI boundary copies halve copy volume; original ISFullScreenVR draws only selected output plus one seam texel. Tone map/exposure/bloom retained. Completed partner copied after original postprocess and bypasses all partner compositor postprocessing. Temporary native menus remain a diagnostic limitation. No image capture/readback.'
$record.markers=@('FinishedEyeWorld.request','FinishedEyeMonoPlayer.request','FinishedEyeMonoDepth.request','FinishedEyeEngine.request','FinishedEyePresent.request','FinishedEyePost.request','FinishedEyeTiming.request','FinishedEyeCompare.request')
$record | Add-Member NoteProperty comparisonReference 'overscan_canvas' -Force
$record | Add-Member NoteProperty ordinaryNativeComparison $false -Force
$record | Add-Member NoteProperty acceptedV93Comparison $false -Force
$record | Add-Member NoteProperty gpuBoundary 'player_view_entry_to_second_XR_image_queued' -Force
$record | Add-Member NoteProperty timingIncludesQueueIdle $true -Force
$record | Add-Member NoteProperty timingIncludesPrePlayerWork $false -Force
$record | Add-Member NoteProperty appGPUBusyTime $false -Force
$record | Add-Member NoteProperty compareBlockPairs 512 -Force
$record | Add-Member NoteProperty comparePhases @('canvas_native','finished_afw','finished_afw','canvas_native') -Force
$record | Add-Member NoteProperty settleSamples 120 -Force
$record | Add-Member NoteProperty partialBoundaryCopies $true -Force
$record | Add-Member NoteProperty selectedFinalColorOutput $true -Force
$record | Add-Member NoteProperty toneMapFull $true -Force
$record | Add-Member NoteProperty exposureAndBloomFull $true -Force
$record | Add-Member NoteProperty finalSamplingMapChanges $false -Force
$record | Add-Member NoteProperty markerText "V118 complete-pair ABBA; matched overscan native; selected boundary copies and original final output; no partner postprocess; no capture; temporary native menu diagnostic`n" -Force
$record.parserEvidence=Join-Path $artifact ('parser-predeploy-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
$prepared=Join-Path $artifact 'deployment-prepared.json'
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $prepared -Encoding utf8
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $artifact 'openvr_api.dll') (Join-Path $artifact 'opencomposite-test.ini') $prepared $record.parserEvidence --dependency-directory $record.game --binding-runner (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OCUAFWBindingReadinessSmoke.exe') --binding-ready 1
if($LASTEXITCODE -ne 0){throw 'Production parser/readiness smoke failed; installed files unchanged.'}
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Skyrim started during verification.'}
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'A diagnostic request appeared.'}
foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw 'Baseline changed during verification.'}}
try{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.source) -Destination $file.path}
    foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.deployedSha256){throw 'Installed hash mismatch.'}}
    foreach($name in $record.markers){[IO.File]::WriteAllText((Join-Path $record.game $name),$record.markerText)}
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Encoding utf8
}catch{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.backup) -Destination $file.path}
    foreach($name in $record.markers){
        $marker=Join-Path $record.game $name
        if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ($name+'-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}
    }
    throw
}
@{version=$record.version;deployedAt=$record.deployedAt;backend=$record.files[0].deployedSha256;markers=$record.markers;comparisonReference='overscan_canvas';phasePairs=512;captureReadback=$false} | ConvertTo-Json -Depth 3
