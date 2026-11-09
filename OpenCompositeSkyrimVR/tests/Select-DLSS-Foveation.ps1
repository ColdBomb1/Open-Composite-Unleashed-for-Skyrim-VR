param([Parameter(Mandatory=$true)][ValidateSet('Foveated','FullEye','PeripheralAAOff','OriginalFoveated','SpatialPeriphery')][string]$Mode,[string]$KitDirectory='')
$ErrorActionPreference='Stop'
if([string]::IsNullOrWhiteSpace($KitDirectory)){$KitDirectory=$PSScriptRoot}
$receipt=Get-Content -LiteralPath (Join-Path $KitDirectory 'deployment.json') -Raw | ConvertFrom-Json
if(Get-Process SkyrimVR,'OC Unleashed Configurator for Skyrim VR' -ErrorAction SilentlyContinue){throw 'Close Skyrim VR and the configurator before switching.'}
foreach($entry in $receipt.runtimeTargets){if((Get-FileHash -LiteralPath $entry).Hash -ne $receipt.candidateSha256){throw "Runtime changed: $entry"}}
foreach($root in @($receipt.gameDirectory,(Join-Path $receipt.gameDirectory 'Data\SKSE\Plugins'))){
    foreach($name in @('TemporalCapture.request','TemporalPoseCapture.request','TemporalWakeTrial.request')){
        if(Test-Path -LiteralPath (Join-Path $root $name)){throw 'A capture/experimental request is pending; finish or cancel it before switching.'}
    }
}
$gameIni=Join-Path $receipt.gameDirectory 'opencomposite.ini'
$text=[IO.File]::ReadAllText($gameIni)
$pattern='(?m)^dlssFoveated=(true|false)\r?$'
if([regex]::Matches($text,$pattern).Count -ne 1){throw 'Missing/duplicate dlssFoveated switch.'}
$enabled=if($Mode -eq 'FullEye'){'false'}else{'true'}
$text=[regex]::Replace($text,'(?m)^dlssFoveated=(true|false)','dlssFoveated='+$enabled)
if($Mode -ne 'FullEye'){
    $sharp=if($Mode -eq 'OriginalFoveated'){'false'}else{'true'}
    $aa=if($Mode -eq 'Foveated' -or $Mode -eq 'SpatialPeriphery'){'0.75'}else{'0.00'}
    $temporal=if($Mode -eq 'Foveated'){'true'}else{'false'}
    foreach($setting in @(@('dlssFoveatedSharpCenter',$sharp),@('dlssFoveatedPeripheralAA',$aa),@('dlssFoveatedPeripheralTemporal',$temporal))){
        $key=$setting[0];$value=$setting[1];$pattern='(?m)^'+[regex]::Escape($key)+'=[^\r\n]*'
        $matches=[regex]::Matches($text,$pattern).Count
        if($matches -gt 1){throw "Duplicate setting: $key"}
        if($matches -eq 1){$text=[regex]::Replace($text,$pattern,$key+'='+$value)}else{$text=$key+'='+$value+"`r`n"+$text}
    }
}
$snapshot=Join-Path $KitDirectory ('switch-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fffffff'))
[IO.Directory]::CreateDirectory($snapshot) | Out-Null
$candidate=Join-Path $snapshot 'selected.ini'
[IO.File]::WriteAllText($candidate,$text,[Text.UTF8Encoding]::new($false))
$hash=(Get-FileHash -LiteralPath $candidate).Hash
$entries=@();$i=0
foreach($root in @($receipt.gameDirectory,$receipt.stagingDirectory)){
    $path=Join-Path $root 'opencomposite.ini';$backup=Join-Path $snapshot ("before-$i.ini")
    $oldHash=(Get-FileHash -LiteralPath $path).Hash
    [IO.File]::Copy($path,$backup,$false)
    if((Get-FileHash -LiteralPath $backup).Hash -ne $oldHash){throw 'Backup mismatch.'}
    $entries+=[pscustomobject]@{path=$path;backup=$backup;hash=$oldHash};$i++
}
function Put($from,$to){$temp=$to+'.switch-'+[guid]::NewGuid().ToString('N');[IO.File]::Copy($from,$temp,$false);[IO.File]::Replace($temp,$to,[System.Management.Automation.Language.NullString]::Value)}
try{
    if(Get-Process SkyrimVR,'OC Unleashed Configurator for Skyrim VR' -ErrorAction SilentlyContinue){throw 'Game/configurator started during preparation.'}
    foreach($e in $entries){if((Get-FileHash -LiteralPath $e.path).Hash -ne $e.hash){throw 'Settings changed during preparation.'}}
    foreach($e in $entries){Put $candidate $e.path}
    foreach($e in $entries){if((Get-FileHash -LiteralPath $e.path).Hash -ne $hash){throw 'Profile verification failed.'}}
}catch{$errorRecord=$_;foreach($e in $entries){Put $e.backup $e.path};throw $errorRecord}
[pscustomobject]@{mode=$Mode;sha256=$hash;backups=$entries;timeUtc=[datetime]::UtcNow} | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $snapshot 'switch.json') -Encoding utf8
Write-Host "Selected $Mode DLSS. Resolution, model, foliage motion helpers, and AFW settings retained."
