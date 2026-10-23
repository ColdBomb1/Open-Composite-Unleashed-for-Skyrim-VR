$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v98-source-inputs'
$revision=Join-Path $artifact 'r4'
$receipt=Join-Path $artifact 'deployment-r4.json'
if(Test-Path -LiteralPath $receipt){throw 'R4 already deployed; preserve its receipt.'}
$previous=Get-Content -LiteralPath (Join-Path $artifact 'deployment-r3.json') -Raw | ConvertFrom-Json
foreach($item in $previous.files){
    if((Get-FileHash -LiteralPath $item.path).Hash.ToLowerInvariant() -ne $item.deployedSha256){throw ('Installed R3 file changed: '+$item.path)}
    if((Get-FileHash -LiteralPath (Join-Path $artifact $item.source)).Hash.ToLowerInvariant() -ne $item.deployedSha256){throw 'R3 rollback source changed'}
    if((Get-FileHash -LiteralPath (Join-Path $artifact $item.backup)).Hash.ToLowerInvariant() -ne $item.expected){throw 'Accepted baseline backup changed'}
}
if(Get-ChildItem -LiteralPath $previous.game -Filter '*.request'){throw 'Another diagnostic request is present'}
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OpenCompositeInput.dll') -Destination (Join-Path $revision 'OpenCompositeInput.dll')
foreach($test in @('menu-hardware.txt','menu-warp.txt')){
    if((Get-Content -LiteralPath (Join-Path $revision $test) -Raw) -notmatch '82087 checks passed'){throw 'Required R4 regression evidence missing'}
}
$record=$previous | ConvertTo-Json -Depth 8 | ConvertFrom-Json
$record.version='V98-R4-ui-layout-metadata'
$record.deployedAt=(Get-Date).ToString('o')
foreach($item in $record.files){
    if($item.source -eq 'r3/OpenCompositeInput.dll'){$item.source='r4/OpenCompositeInput.dll'}
    $item.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $item.source)).Hash.ToLowerInvariant()
}
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $revision 'deployment-prepared.json') -Encoding utf8
$marker=Join-Path $record.game $record.marker
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Skyrim started during verification.'}
try{
    foreach($item in $record.files){if($item.source -eq 'r4/OpenCompositeInput.dll'){Copy-Item -LiteralPath (Join-Path $artifact $item.source) -Destination $item.path}}
    foreach($item in $record.files){if((Get-FileHash -LiteralPath $item.path).Hash.ToLowerInvariant() -ne $item.deployedSha256){throw 'R4 installed hash mismatch'}}
    [IO.File]::WriteAllText($marker,"V98 R4 original raster UI producer, menu-only follow-up`n")
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $receipt -Encoding utf8
}catch{
    foreach($item in $previous.files){if($item.source -eq 'r3/OpenCompositeInput.dll'){Copy-Item -LiteralPath (Join-Path $artifact $item.source) -Destination $item.path}}
    if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $revision ('request-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}
    throw
}
$record | ConvertTo-Json -Depth 8
