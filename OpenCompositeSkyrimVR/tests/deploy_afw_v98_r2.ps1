$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v98-source-inputs'
$revision=Join-Path $artifact 'r2'
$receipt=Join-Path $artifact 'deployment-r2.json'
if(Test-Path -LiteralPath $receipt){throw 'R2 already deployed; preserve its receipt.'}
$previous=Get-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Raw | ConvertFrom-Json
foreach($item in $previous.files){
    if((Get-FileHash -LiteralPath $item.path).Hash.ToLowerInvariant() -ne $item.deployedSha256){throw ('Installed V98 file changed: '+$item.path)}
    if((Get-FileHash -LiteralPath (Join-Path $artifact $item.source)).Hash.ToLowerInvariant() -ne $item.deployedSha256){throw 'V98 rollback source changed'}
    if((Get-FileHash -LiteralPath (Join-Path $artifact $item.backup)).Hash.ToLowerInvariant() -ne $item.expected){throw 'Accepted baseline backup changed'}
}
$marker=Join-Path $previous.game $previous.marker
foreach($request in Get-ChildItem -LiteralPath $previous.game -Filter '*.request'){
    if($request.Name -ne $previous.marker){throw 'Another diagnostic request is present'}
}
if(!(Test-Path -LiteralPath $marker)){throw 'Expected unconsumed UI request is missing'}
New-Item -ItemType Directory -Path $revision -Force | Out-Null
$repoRoot=Split-Path -Parent $PSScriptRoot
$workspace=Split-Path -Parent $repoRoot
Copy-Item -LiteralPath (Join-Path $repoRoot 'build_clean_vs/bin/Release/vrclient_x64.dll') -Destination (Join-Path $revision 'openvr_api.dll')
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OpenCompositeInput.dll') -Destination (Join-Path $revision 'OpenCompositeInput.dll')
$parserEvidence=Join-Path $revision ('parser-predeploy-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $revision 'openvr_api.dll') (Join-Path $artifact 'opencomposite-test.ini') (Join-Path $artifact 'config-expected.json') $parserEvidence --dependency-directory $previous.game
if($LASTEXITCODE -ne 0){throw 'R2 production config verification failed; game files unchanged.'}
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Skyrim started during verification.'}
$record=$previous | ConvertTo-Json -Depth 8 | ConvertFrom-Json
$record.version='V98-R2-independent-capture-startup'
$record.deployedAt=(Get-Date).ToString('o')
$record.parserEvidence=$parserEvidence
foreach($item in $record.files){
    if($item.source -ne 'opencomposite-test.ini'){$item.source='r2/'+$item.source}
    $item.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $item.source)).Hash.ToLowerInvariant()
}
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $revision 'deployment-prepared.json') -Encoding utf8
try{
    foreach($item in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $item.source) -Destination $item.path}
    foreach($item in $record.files){if((Get-FileHash -LiteralPath $item.path).Hash.ToLowerInvariant() -ne $item.deployedSha256){throw 'R2 installed hash mismatch'}}
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $receipt -Encoding utf8
}catch{
    foreach($item in $previous.files){Copy-Item -LiteralPath (Join-Path $artifact $item.source) -Destination $item.path}
    throw
}
$record | ConvertTo-Json -Depth 8
