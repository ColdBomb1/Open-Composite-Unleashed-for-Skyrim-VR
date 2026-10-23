$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v108-selected-player'
$previous=Join-Path $PSScriptRoot 'artifacts/v107-combined-consumer'
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve the existing V108 receipt.'}
$record=Get-Content -LiteralPath (Join-Path $previous 'deployment.json') -Raw | ConvertFrom-Json
$lastRun=Get-Content -LiteralPath (Join-Path $previous 'run-20260929-1737/run-result.json') -Raw | ConvertFrom-Json
if($lastRun.result -ne 'COMPLETE' -or $lastRun.frames -ne 1536 -or $lastRun.playerFrames -ne 1536){throw 'Combined live consumer gate incomplete.'}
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
foreach($device in @('hardware','warp')){
    $world=Get-Content -LiteralPath (Join-Path $evidence "frame-fixed-$device/result.json") -Raw | ConvertFrom-Json
    if(!$world.complete -or $world.cases -ne 4 -or $world.checks -ne 12333 -or !$world.runtimeComponent){throw ('Incomplete world validation: '+$device)}
    $player=Get-Content -LiteralPath (Join-Path $evidence "player-verified2-$device/result.json") -Raw | ConvertFrom-Json
    if(!$player.complete -or $player.cases -ne 4 -or $player.nativeTargetGPUInputs -ne 0 -or $player.performanceRepresentative){throw ('Incomplete player/UI validation: '+$device)}
    $mono=Get-Content -LiteralPath (Join-Path $local "mono-$device/result.json") -Raw | ConvertFrom-Json
    if(!$mono.complete -or $mono.cases -ne 4 -or $mono.originalDraws -ne 100 -or !$mono.sourceRasterExact -or !$mono.deformationExact -or !$mono.partnerRasterEmpty -or $mono.materialPixelsReplayed -or $mono.performanceRepresentative -or [Math]::Abs($mono.selectedVSInvocations*2.0/$mono.nativeVSInvocations-1.0) -gt 0.01){throw ('Incomplete actual-shader single-eye proof: '+$device)}
    $collector=Get-Content -LiteralPath (Join-Path $local "collector-final-$device.txt") -Raw
    if($collector -notmatch 'PASS checks=594 originalColorByteIdentical=1 vertexIdentityVerified=1 noReadbackInProducer=1'){throw ('Incomplete live collector validation: '+$device)}
    foreach($name in @("frame-fixed-$device.txt","player-verified2-$device.txt")){
        Copy-Item -LiteralPath (Join-Path $evidence $name) -Destination (Join-Path $artifact $name)
    }
}
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll') -Destination (Join-Path $artifact 'openvr_api.dll')
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OpenCompositeInput.dll') -Destination (Join-Path $artifact 'OpenCompositeInput.dll')
$config=Join-Path $previous 'opencomposite-test.ini'
if((Get-FileHash -LiteralPath $config).Hash.ToLowerInvariant() -ne 'b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8'){throw 'Reference configuration changed.'}
Copy-Item -LiteralPath $config -Destination (Join-Path $artifact 'opencomposite-test.ini')
$record.version='V108-selected-player'
$record.deployedAt=(Get-Date).ToString('o')
$record.artifact=$artifact
$record.scope='Original player lighting draws issue one selected physical eye and retain only those animated positions; source-only world/player/UI reconstruction remains offscreen. Native world and player depth remain stereo. Visible native hands may alternate between eyes. Validates actual shader contracts, single-instance dispatch and menu reset/reprime; no full-frame performance comparison.'
$record.nativeReferenceOnly=$false
$record | Add-Member NoteProperty selectedPlayerLighting $true -Force
$record | Add-Member NoteProperty nativePlayerDepthStereo $true -Force
$record | Add-Member NoteProperty nativeWorldStereo $true -Force
$record.markers=@('FinishedEyeWorld.request','FinishedEyeMonoPlayer.request')
$record.marker='FinishedEyeWorld.request'
$record.afwReconstructionActive=$true
$record.offscreenOnly=$true
$record.singleEyeRendering=$false
foreach($file in $record.files){$file.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $file.source)).Hash.ToLowerInvariant()}
$record.parserEvidence=Join-Path $artifact ('parser-predeploy-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
$prepared=Join-Path $artifact 'deployment-prepared.json'
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $prepared -Encoding utf8
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $artifact 'openvr_api.dll') (Join-Path $artifact 'opencomposite-test.ini') $prepared $record.parserEvidence --dependency-directory $record.game
if($LASTEXITCODE -ne 0){throw 'Parser smoke failed; installed files unchanged.'}
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Skyrim started during verification.'}
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'A diagnostic request appeared during verification.'}
foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw 'Baseline changed during verification.'}}
try{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.source) -Destination $file.path}
    foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.deployedSha256){throw 'Installed hash mismatch.'}}
    foreach($name in $record.markers){[IO.File]::WriteAllText((Join-Path $record.game $name),"V108 single-eye player LIGHTING; reconstructed output offscreen; native hands may alternate; not a frame-time comparison`n")}
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Encoding utf8
}catch{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.backup) -Destination $file.path}
    foreach($name in $record.markers){$marker=Join-Path $record.game $name
        if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ($name+'-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}}
    throw
}
$record | ConvertTo-Json -Depth 8
