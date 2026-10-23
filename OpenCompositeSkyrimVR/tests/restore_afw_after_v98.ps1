$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before restoration.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v98-source-inputs'
$receipt=Join-Path $artifact 'deployment-r4.json'
if(!(Test-Path -LiteralPath $receipt)){$receipt=Join-Path $artifact 'deployment-r3.json'}
if(!(Test-Path -LiteralPath $receipt)){$receipt=Join-Path $artifact 'deployment-r2.json'}
if(!(Test-Path -LiteralPath $receipt)){$receipt=Join-Path $artifact 'deployment.json'}
$record=Get-Content -LiteralPath $receipt -Raw | ConvertFrom-Json
foreach($item in $record.files){
    if((Get-FileHash -LiteralPath (Join-Path $artifact $item.backup)).Hash.ToLowerInvariant() -ne $item.expected){throw 'Rollback backup changed'}
    $hash=(Get-FileHash -LiteralPath $item.path).Hash.ToLowerInvariant()
    if($hash -ne $item.deployedSha256 -and $hash -ne $item.expected){throw ('Installed file changed since deployment: '+$item.path)}
}
foreach($item in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $item.backup) -Destination $item.path}
foreach($item in $record.files){if((Get-FileHash -LiteralPath $item.path).Hash.ToLowerInvariant() -ne $item.expected){throw 'Restoration hash mismatch'}}
$marker=Join-Path $record.game $record.marker
if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ('unused-request-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}
@{restoredAt=(Get-Date).ToString('o'); baseline='V93 backend, V88 Input, exact pre-test INI including DLSS setting'; verified=$true} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $artifact 'restoration-latest.json') -Encoding utf8
