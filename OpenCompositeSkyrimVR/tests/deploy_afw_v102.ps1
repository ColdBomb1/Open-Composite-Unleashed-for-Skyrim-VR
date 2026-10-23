$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v102-world-reconstruction'
$previous=Join-Path $PSScriptRoot 'artifacts/v101-hand-geometry/r2'
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve the existing V102 deployment receipt.'}
$record=Get-Content -LiteralPath (Join-Path $previous 'deployment.json') -Raw | ConvertFrom-Json
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'Another diagnostic request is present.'}
foreach($file in $record.files){
    if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Accepted baseline changed: '+$file.path)}
    $backup=Join-Path $artifact $file.backup
    if(!(Test-Path -LiteralPath $backup)){Copy-Item -LiteralPath $file.path -Destination $backup}
    if((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup hash mismatch.'}
}
foreach($renderer in @('hardware','warp')){
    if((Get-Content -LiteralPath (Join-Path $artifact "stream-$renderer-final.txt") -Raw) -notmatch 'PASS checks=426 originalColorByteIdentical=1'){throw 'Retained-vertex regression tests missing.'}
    if((Get-Content -LiteralPath (Join-Path $artifact "capture-$renderer-validated-r2.txt") -Raw) -notmatch 'PASS checks=242 originalDrawsOnly=1 statePreserved=1'){throw 'Stream capture tests missing.'}
    if((Get-Content -LiteralPath (Join-Path $artifact "replay-$renderer-validated.txt") -Raw) -notmatch 'PASS animated geometry replay; color=1 draws=100; no D3D warnings'){throw 'Recorded-stream reconstruction tests missing.'}
    if((Get-Content -LiteralPath (Join-Path $previous "menu-$renderer-validated.txt") -Raw) -notmatch '82087 checks passed'){throw 'World/UI observer regression tests missing.'}
}
if((Get-Content -LiteralPath (Join-Path $previous 'source-canvas-validated.txt') -Raw) -notmatch 'PASS checks=89592'){throw 'Source capture tests missing.'}
# Keep the already validated two-burst backend and exact reference configuration.
foreach($pair in @(@('openvr_api.dll','d905701b816a607341087a1c7b47867ea51ccafb87a9c6d85805eb737bbe5103'),@('opencomposite-test.ini','b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8'))){
    $source=Join-Path $previous $pair[0]
    if((Get-FileHash -LiteralPath $source).Hash.ToLowerInvariant() -ne $pair[1]){throw 'Reference backend/configuration changed.'}
    Copy-Item -LiteralPath $source -Destination (Join-Path $artifact $pair[0])
}
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OpenCompositeInput.dll') -Destination (Join-Path $artifact 'OpenCompositeInput.dll')
$record.version='V102-retain-original-animated-vertices'
$record.deployedAt=(Get-Date).ToString('o')
$record.artifact=$artifact
$record | Add-Member -NotePropertyName markers -NotePropertyValue @('HandGeometryCapture.request','GeometryStreamCapture.request') -Force
$record | Add-Member -NotePropertyName scope -NotePropertyValue 'Native reference; retain animated positions during original player draws. Two four-frame captures. No runtime reconstruction or performance claim.' -Force
foreach($file in $record.files){$file.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $file.source)).Hash.ToLowerInvariant()}
$record.parserEvidence=Join-Path $artifact ('parser-predeploy-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
$prepared=Join-Path $artifact 'deployment-prepared.json'
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $prepared -Encoding utf8
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $artifact 'openvr_api.dll') (Join-Path $artifact 'opencomposite-test.ini') $prepared $record.parserEvidence --dependency-directory $record.game
if($LASTEXITCODE -ne 0){throw 'Production parser smoke test failed; installed files unchanged.'}
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Skyrim started during verification.'}
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'A diagnostic request appeared during verification.'}
foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw 'Baseline changed during verification.'}}
try{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.source) -Destination $file.path}
    foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.deployedSha256){throw 'Installed hash mismatch.'}}
    foreach($marker in $record.markers){[IO.File]::WriteAllText((Join-Path $record.game $marker),"V102 retained original animated vertices; native two-burst reference capture only`n")}
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Encoding utf8
}catch{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.backup) -Destination $file.path}
    foreach($name in $record.markers){
        $marker=Join-Path $record.game $name
        if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ($name+'-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}
    }
    throw
}
$record | ConvertTo-Json -Depth 8
