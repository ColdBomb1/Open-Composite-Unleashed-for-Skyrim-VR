$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before restoration.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v120-full-resolution-native'
$record=Get-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Raw | ConvertFrom-Json
if($record.version -ne 'V120-full-resolution-native' -or $record.game -ne 'C:/SteamLibrary2/steamapps/common/SkyrimVR'){throw 'Unexpected deployment identity.'}
foreach($file in $record.files){
    if((Get-FileHash -LiteralPath (Join-Path $artifact $file.backup)).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup changed.'}
    $hash=(Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant()
    if($hash -ne $file.expected -and $hash -ne $file.deployedSha256){throw ('Installed file changed: '+$file.path)}
}
foreach($name in $record.markers){
    $marker=Join-Path $record.game $name
    if((Test-Path -LiteralPath $marker) -and [IO.File]::ReadAllText($marker) -ne $record.markerText){throw 'Diagnostic marker belongs to another run.'}
}
foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.backup) -Destination $file.path}
foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw 'Restoration hash mismatch.'}}
foreach($name in $record.markers){
    $marker=Join-Path $record.game $name
    if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ($name+'-used-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}
}
@{restoredAt=(Get-Date).ToString('o');verified=$true;baseline='V93 backend, V88 Input game/Vortex, exact prior INI including DLSS preference'} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $artifact 'restoration-latest.json') -Encoding utf8
