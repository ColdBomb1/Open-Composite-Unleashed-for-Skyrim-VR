$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v106-packed-mask'
$previous=Join-Path $PSScriptRoot 'artifacts/v105-live-world'
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve the existing V106 receipt.'}
$record=Get-Content -LiteralPath (Join-Path $previous 'deployment.json') -Raw | ConvertFrom-Json
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'Another diagnostic request is present.'}
New-Item -ItemType Directory -Force -Path $artifact | Out-Null
foreach($file in $record.files){
    if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Accepted baseline changed: '+$file.path)}
    $backup=Join-Path $artifact $file.backup
    if(!(Test-Path -LiteralPath $backup)){Copy-Item -LiteralPath $file.path -Destination $backup}
    if((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup hash mismatch.'}
}
$evidence=Join-Path $previous 'run-20260929-0905'
if((Get-Content -LiteralPath (Join-Path $evidence 'producer-regression-before.txt') -Raw) -notmatch 'FAIL source_layout'){throw 'Missing reproduced V105 regression.'}
foreach($device in @('hardware','warp')){
    $result=Get-Content -LiteralPath (Join-Path $evidence "producer-fixed-$device/result.json") -Raw | ConvertFrom-Json
    if(!$result.complete -or $result.cases -ne 4 -or $result.checks -ne 11285 -or !$result.runtimeComponent){throw ('Incomplete runtime component validation: '+$device)}
    $log=Join-Path $evidence "producer-fixed-$device.txt"
    if(([regex]::Matches((Get-Content -LiteralPath $log -Raw),'PACKED PLAYER PRODUCER PASS')).Count -ne 4){throw 'Actual packed player producer was not tested for all four cases.'}
    Copy-Item -LiteralPath $log -Destination (Join-Path $artifact "producer-fixed-$device.txt")
}
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll') -Destination (Join-Path $artifact 'openvr_api.dll')
foreach($pair in @(@('OpenCompositeInput.dll','95b1afe36a0f1d47f6b25d801add0e61c129d02a5a7755caf0205c97a0dfb647'),@('opencomposite-test.ini','b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8'))){
    $source=Join-Path $previous $pair[0]
    if((Get-FileHash -LiteralPath $source).Hash.ToLowerInvariant() -ne $pair[1]){throw 'Verified V104 Input/config changed.'}
    Copy-Item -LiteralPath $source -Destination (Join-Path $artifact $pair[0])
}
$record.version='V106-packed-mask'
$record.deployedAt=(Get-Date).ToString('o')
$record.artifact=$artifact
$record.scope='Continuous source-only GPU world reconstruction, offscreen behind native stereo. Frame/camera/history/state integration and component cost only; no new displayed warp or frame-time comparison.'
$record.markers=@('FinishedEyeWorld.request')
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
    [IO.File]::WriteAllText((Join-Path $record.game $record.marker),"V106 packed player-mask producer integration; native stereo stays visible; no frame-time comparison`n")
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Encoding utf8
}catch{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.backup) -Destination $file.path}
    $marker=Join-Path $record.game $record.marker
    if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ('FinishedEyeWorld-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}
    throw
}
$record | ConvertTo-Json -Depth 8
