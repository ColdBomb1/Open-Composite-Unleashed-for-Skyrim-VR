$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before archiving the completed run.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v120-full-resolution-native'
$receipt=Get-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Raw | ConvertFrom-Json
if($receipt.version -ne 'V120-full-resolution-native'){throw 'Unexpected deployment identity.'}
$run=Join-Path $artifact ('run-'+(Get-Date -Format 'yyyyMMdd-HHmmss'))
if(Test-Path -LiteralPath $run){throw 'Preserve existing archive.'}
$files=@()
foreach($entry in $receipt.files){
    $hash=(Get-FileHash -LiteralPath $entry.path).Hash.ToLowerInvariant()
    if($hash -ne $entry.deployedSha256){throw ('Run candidate changed: '+$entry.path)}
    $files+=@{path=$entry.path;sha256=$hash}
}
foreach($name in $receipt.markers){
    $path=Join-Path $receipt.game $name
    if(!(Test-Path -LiteralPath $path) -or [IO.File]::ReadAllText($path) -ne $receipt.markerText){throw ('Marker changed: '+$name)}
}
$logRoot=Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games/Skyrim VR/SKSE'
foreach($name in @('OCUnleashedSKSE.log','OpenCompositeInput.log','sksevr.log')){
    if(!(Test-Path -LiteralPath (Join-Path $logRoot $name))){throw ('Required log missing: '+$name)}
}
New-Item -ItemType Directory -Path $run | Out-Null
Copy-Item -LiteralPath (Join-Path $artifact 'deployment.json') -Destination (Join-Path $run 'deployment.json')
foreach($name in $receipt.markers){Copy-Item -LiteralPath (Join-Path $receipt.game $name) -Destination (Join-Path $run ($name+'.txt'))}
$logs=@()
foreach($name in @('OCUnleashedSKSE.log','OpenCompositeInput.log','sksevr.log')){
    $source=Join-Path $logRoot $name
    $target=Join-Path $run $name
    Copy-Item -LiteralPath $source -Destination $target
    $hash=(Get-FileHash -LiteralPath $source).Hash.ToLowerInvariant()
    if((Get-FileHash -LiteralPath $target).Hash.ToLowerInvariant() -ne $hash){throw 'Log changed during archiving.'}
    $logs+=@{path=$name;sha256=$hash;length=(Get-Item -LiteralPath $source).Length}
}
@{version=$receipt.version;archivedAt=(Get-Date).ToString('o');installedFiles=$files;markers=$receipt.markers;logs=$logs;beforeRestoration=$true} |
    ConvertTo-Json -Depth 7 | Set-Content -LiteralPath (Join-Path $run 'run-manifest.json') -Encoding utf8
[IO.File]::WriteAllText((Join-Path $artifact 'latest-run.txt'),$run+"`n")
$run
