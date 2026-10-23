$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v103-reconstruction-quality'
$previous=Join-Path $PSScriptRoot 'artifacts/v102-world-reconstruction'
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve the existing V103 receipt.'}
$record=Get-Content -LiteralPath (Join-Path $previous 'deployment.json') -Raw | ConvertFrom-Json
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'Another diagnostic request is present.'}
foreach($file in $record.files){
    if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Accepted baseline changed: '+$file.path)}
    $backup=Join-Path $artifact $file.backup
    if(!(Test-Path -LiteralPath $backup)){Copy-Item -LiteralPath $file.path -Destination $backup}
    if((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup hash mismatch.'}
}
if((Get-Content -LiteralPath (Join-Path $artifact 'compact-frustum.txt') -Raw) -notmatch 'PASS checks=207511'){throw 'Compact frustum validation missing.'}
if((Get-Content -LiteralPath (Join-Path $artifact 'source-capture-tests.txt') -Raw) -notmatch 'PASS checks=89592'){throw 'Source capture validation missing.'}
# The capture producer is the exact live-verified V102 binary, not a new build.
foreach($pair in @(@('OpenCompositeInput.dll','df134a8db11990a7288dd1416ac5b4df6f1da6c9b719cb027ac9737bbbb17efd'),@('opencomposite-test.ini','b680d16ad8c59260e411b24023820c2ae53da97459d8b9af533f2d119d6e8ce8'))){
    $source=Join-Path $previous $pair[0]
    if((Get-FileHash -LiteralPath $source).Hash.ToLowerInvariant() -ne $pair[1]){throw 'Verified reference producer/config changed.'}
    Copy-Item -LiteralPath $source -Destination (Join-Path $artifact $pair[0])
}
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll') -Destination (Join-Path $artifact 'openvr_api.dll')
$record.version='V103-compact-source-canvas'
$record.deployedAt=(Get-Date).ToString('o')
$record.artifact=$artifact
$record.scope='Native reference on a projection-sized source canvas. Same angular density, near coverage and edge guard. Two four-frame captures; no runtime reconstruction or frame-time claim.'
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
    foreach($marker in $record.markers){[IO.File]::WriteAllText((Join-Path $record.game $marker),"V103 compact source canvas; native two-burst reference capture`n")}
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
