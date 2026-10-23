$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v104-draw-dispatch'
$previous=Join-Path $PSScriptRoot 'artifacts/v103-reconstruction-quality'
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve the existing V104 receipt.'}
$record=Get-Content -LiteralPath (Join-Path $previous 'deployment.json') -Raw | ConvertFrom-Json
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'Another diagnostic request is present.'}
New-Item -ItemType Directory -Force -Path $artifact | Out-Null
foreach($file in $record.files){
    if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Accepted baseline changed: '+$file.path)}
    $backup=Join-Path $artifact $file.backup
    if(!(Test-Path -LiteralPath $backup)){Copy-Item -LiteralPath $file.path -Destination $backup}
    if((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup hash mismatch.'}
}
$evidence=Join-Path $previous 'run-20260929-0340'
foreach($name in @('final-capture-hardware-r2.txt','final-capture-warp.txt','scene-depth-hardware.txt','scene-depth-warp.txt','final-draw-detail-hardware.txt','final-draw-detail-warp.txt')){
    if((Get-Content -LiteralPath (Join-Path $evidence $name) -Raw) -notmatch 'PASS'){throw ('Validation missing: '+$name)}
    Copy-Item -LiteralPath (Join-Path $evidence $name) -Destination (Join-Path $artifact $name)
}
foreach($pair in @(@('openvr_api.dll','fd5f23700db5f64ee64568292f6cac8ac985b68e0db9ada1974a18e30b8f6e9e'),@('opencomposite-test.ini','b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8'))){
    $source=Join-Path $previous $pair[0]
    if((Get-FileHash -LiteralPath $source).Hash.ToLowerInvariant() -ne $pair[1]){throw 'Verified V103 backend/config changed.'}
    Copy-Item -LiteralPath $source -Destination (Join-Path $artifact $pair[0])
}
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OpenCompositeInput.dll') -Destination (Join-Path $artifact 'OpenCompositeInput.dll')
$record.version='V104-draw-dispatch'
$record.deployedAt=(Get-Date).ToString('o')
$record.artifact=$artifact
$record.scope='V103 compact native-reference canvas, shared original-draw dispatch guard. Two four-frame captures verify motion and hook composition; no new live warp or performance claim.'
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
    foreach($marker in $record.markers){[IO.File]::WriteAllText((Join-Path $record.game $marker),"V104 guarded draw dispatch; compact native two-window reference capture`n")}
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
