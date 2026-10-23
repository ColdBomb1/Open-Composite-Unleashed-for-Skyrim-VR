param([ValidateSet('initial','r2')][string]$Revision='initial')
$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v101-hand-geometry'
$previousArtifact=Join-Path $PSScriptRoot 'artifacts/v98-source-inputs'
$tests=Join-Path $PSScriptRoot 'artifacts/v100-player-history'
if($Revision -eq 'r2'){$artifact=Join-Path $artifact 'r2';$tests=$artifact}
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve existing V101 deployment receipt.'}
New-Item -ItemType Directory -Path $artifact -Force | Out-Null
$record=Get-Content -LiteralPath (Join-Path $previousArtifact 'deployment-r4.json') -Raw | ConvertFrom-Json
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'Another diagnostic request is present.'}
foreach($file in $record.files){
    if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Accepted baseline changed: '+$file.path)}
    $backup=Join-Path $artifact $file.backup
    if(!(Test-Path -LiteralPath $backup)){Copy-Item -LiteralPath $file.path -Destination $backup}
    if((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup hash mismatch.'}
    $file.source=if($file.path -like '*openvr_api.dll'){'openvr_api.dll'}elseif($file.path -like '*opencomposite.ini'){'opencomposite-test.ini'}else{'OpenCompositeInput.dll'}
}
foreach($name in @('capture-hardware-validated.txt','capture-warp-validated.txt')){
    if((Get-Content -LiteralPath (Join-Path $tests $name) -Raw) -notmatch 'PASS checks='){throw 'Hand recorder tests missing.'}
}
foreach($name in @('menu-hardware-validated.txt','menu-warp-validated.txt')){
    if((Get-Content -LiteralPath (Join-Path $tests $name) -Raw) -notmatch '82087 checks passed'){throw 'World/UI observer regression tests missing.'}
}
if($Revision -eq 'r2' -and (Get-Content -LiteralPath (Join-Path $tests 'source-canvas-validated.txt') -Raw) -notmatch 'PASS checks=89592'){
    throw 'Two/three-burst source capture regression tests missing.'
}
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll') -Destination (Join-Path $artifact 'openvr_api.dll')
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OpenCompositeInput.dll') -Destination (Join-Path $artifact 'OpenCompositeInput.dll')
Copy-Item -LiteralPath (Join-Path $previousArtifact 'opencomposite-test.ini') -Destination (Join-Path $artifact 'opencomposite-test.ini')
$record.version='V101-synchronized-original-player-geometry'
if($Revision -eq 'r2'){$record.version='V101-R2-optional-pixel-metadata-two-bursts'}
$record.deployedAt=(Get-Date).ToString('o')
$record.artifact=$artifact
$record.marker='HandGeometryCapture.request'
foreach($file in $record.files){$file.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $file.source)).Hash.ToLowerInvariant()}
$record.parserEvidence=Join-Path $artifact ('parser-predeploy-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
$prepared=Join-Path $artifact 'deployment-prepared.json'
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $prepared -Encoding utf8
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $artifact 'openvr_api.dll') (Join-Path $artifact 'opencomposite-test.ini') $prepared $record.parserEvidence --dependency-directory $record.game
if($LASTEXITCODE -ne 0){throw 'Production parser smoke test failed; installed files unchanged.'}
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Skyrim started during verification.'}
try{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.source) -Destination $file.path}
    foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.deployedSha256){throw 'Installed hash mismatch.'}}
    [IO.File]::WriteAllText((Join-Path $record.game $record.marker),"V101 original hand geometry paired to the two V98 gameplay source bursts; capture only`n")
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Encoding utf8
}catch{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.backup) -Destination $file.path}
    $marker=Join-Path $record.game $record.marker
    if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ('request-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}
    throw
}
$record | ConvertTo-Json -Depth 8
