param(
    [Parameter(Mandatory=$true)][string]$KitDirectory,
    [Parameter(Mandatory=$true)][string]$Runtime,
    [Parameter(Mandatory=$true)][string]$ExpectedRuntimeSha256,
    [Parameter(Mandatory=$true)][string]$ExpectedSourceCommit
)
$ErrorActionPreference='Stop'
$receiptPath=Join-Path $KitDirectory 'deployment.json'
$receipt=Get-Content -LiteralPath $receiptPath -Raw | ConvertFrom-Json
$wind=Get-Content -LiteralPath (Join-Path $KitDirectory 'tree-wind-deployment.json') -Raw | ConvertFrom-Json
$oldRuntime='EE660EED64D2C2FA35929B1FCDA89CF36E557F918B4CFAF179B0202E741D4173'
$oldIni='DACAEB5E2C463AA3F6EFF4F7EA39D9EFA378D94DFC04C8989420B97A8DC32289'
$backupName='before-wide-sky-20261025'
$backup=Join-Path $KitDirectory $backupName
$candidateName='wide-sky-candidate-20261025'
$candidate=Join-Path $KitDirectory $candidateName
$afw='C:/Users/JLWel/Documents/GitHub/Open-Composite-Unleashed-for-Skyrim-VR'
if((Get-Process SkyrimVR -ErrorAction SilentlyContinue) -or (Get-Process | Where-Object {$_.ProcessName -match 'Configurator'})){throw 'Close game/configurator first'}
if(Test-Path -LiteralPath (Join-Path $receipt.gameDirectory 'TemporalCapture.request')){throw 'A capture is pending'}
if((git rev-parse HEAD).Trim() -ne $ExpectedSourceCommit -or (git status --porcelain -uno)){throw 'Source revision differs or has tracked changes'}
if((Get-FileHash -LiteralPath $Runtime).Hash -ne $ExpectedRuntimeSha256){throw 'Runtime differs from tested artifact'}
if((Test-Path -LiteralPath $backup) -or (Test-Path -LiteralPath $candidate) -or (Test-Path -LiteralPath (Join-Path $KitDirectory 'wide-sky-deployment.json'))){throw 'Wide-sky backup/receipt already exists; inspect, never overwrite'}
$folders=@($receipt.gameDirectory,$receipt.stagingDirectory)
$changedPaths=@()
foreach($folder in $folders){
    $dll=Join-Path $folder 'openvr_api.dll';$ini=Join-Path $folder 'opencomposite.ini'
    if((Get-FileHash -LiteralPath $dll).Hash -ne $oldRuntime){throw 'Unexpected installed runtime'}
    if((Get-FileHash -LiteralPath $ini).Hash -ne $oldIni){throw 'Unexpected installed INI; preserve user edits'}
    $changedPaths+=@($dll,$ini)
}
foreach($file in $wind.protected){if((Get-FileHash -LiteralPath $file.path).Hash -ne $file.sha256){throw "Protected baseline differs: $($file.path)"}}
$protected=@($wind.protected | Where-Object {$_.path -notin $changedPaths})
if($protected.Count -ne $wind.protected.Count-4){throw 'Runtime/INI targets do not match the preservation ledger'}
foreach($path in @($wind.shader,$wind.stagingShader)){if((Get-FileHash -LiteralPath $path).Hash -ne $wind.candidate.sha256){throw 'Wind candidate is not installed'}}
$afwHead=(git -C $afw rev-parse HEAD).Trim()
if(git -C $afw status --porcelain -uno){throw 'AFW checkout has tracked changes'}
$helpers=@('Select-WideSkyMotion.ps1','Tree-Sky-Candidate.cmd','Tree-Sky-Control.cmd','Capture-Current-DLSS.ps1','WideSkyMotionResults-20261025.txt')
New-Item -ItemType Directory -Path $backup | Out-Null
New-Item -ItemType Directory -Path $candidate | Out-Null
for($i=0;$i -lt 2;$i++){
    $prefix=if($i -eq 0){'game'}else{'vortex'}
    foreach($name in @('openvr_api.dll','opencomposite.ini')){Copy-Item -LiteralPath (Join-Path $folders[$i] $name) -Destination (Join-Path $backup ($prefix+'-'+$name))}
}
$restore=@('deployment.json','active-profile.json')
foreach($name in $helpers){if(Test-Path -LiteralPath (Join-Path $KitDirectory $name)){$restore+=$name}}
foreach($name in $restore){Copy-Item -LiteralPath (Join-Path $KitDirectory $name) -Destination (Join-Path $backup $name)}
Copy-Item -LiteralPath $Runtime -Destination (Join-Path $candidate 'openvr_api.dll')
if((Get-FileHash -LiteralPath (Join-Path $candidate 'openvr_api.dll')).Hash -ne $ExpectedRuntimeSha256){throw 'Candidate copy differs'}
$base=[IO.File]::ReadAllBytes((Join-Path $backup 'game-opencomposite.ini'))
if([Text.Encoding]::UTF8.GetString($base) -match '(?im)^\s*dlssOutputMotionSkyRadius\s*='){throw 'Baseline already defines a sky radius'}
$profiles=[ordered]@{}
foreach($mode in @('Control','Middle','Candidate')){
    $radius=switch($mode){'Control'{4} 'Middle'{8} default{12}}
    $bytes=$base
    if($mode -ne 'Control'){
        $prefix=[Text.UTF8Encoding]::new($false).GetBytes("dlssOutputMotionSkyRadius=$radius`r`n")
        $bom=if($base.Length -ge 3 -and $base[0] -eq 239 -and $base[1] -eq 187 -and $base[2] -eq 191){3}else{0}
        $bytes=New-Object byte[] ($base.Length+$prefix.Length)
        [Array]::Copy($base,0,$bytes,0,$bom)
        [Array]::Copy($prefix,0,$bytes,$bom,$prefix.Length)
        [Array]::Copy($base,$bom,$bytes,$bom+$prefix.Length,$base.Length-$bom)
    }
    $name=$mode+'.ini';$path=Join-Path $candidate $name
    [IO.File]::WriteAllBytes($path,$bytes)
    $profiles[$mode]=@{radius=$radius;path=($candidateName+'/'+$name);sha256=(Get-FileHash -LiteralPath $path).Hash}
}
if($profiles.Control.sha256 -ne $oldIni){throw 'Control is not byte-exact'}
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $KitDirectory 'Test-Profile.ps1') -Mode SaveRun
if($LASTEXITCODE -ne 0){throw 'Could not archive current run'}
try {
    foreach($folder in $folders){[IO.File]::WriteAllBytes((Join-Path $folder 'openvr_api.dll'),[IO.File]::ReadAllBytes((Join-Path $candidate 'openvr_api.dll')))}
    foreach($name in $helpers){Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) -Destination (Join-Path $KitDirectory $name)}
    [ordered]@{sourceCommit=$ExpectedSourceCommit;runtimeSha256=$ExpectedRuntimeSha256;
        gameDirectory=$receipt.gameDirectory;stagingDirectory=$receipt.stagingDirectory;
        profiles=$profiles;backup=$backupName;previousRuntimeSha256=$oldRuntime;
        protected=$protected;windShaderSha256=$wind.candidate.sha256;afwCheckoutHead=$afwHead} |
        ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $KitDirectory 'wide-sky-deployment.json') -Encoding utf8
    $receipt.sourceCommit=$ExpectedSourceCommit;$receipt.candidateSha256=$ExpectedRuntimeSha256
    $receipt.candidateBytes=(Get-Item -LiteralPath $Runtime).Length
    $receipt.deployedAtUtc=[DateTime]::UtcNow.ToString('o');$receipt.previousDeploymentBackup=$backupName
    $receipt.activeProfile='TreeSky-Candidate: K/Balanced with sky-only output radius12; tight foreground motion and existing wind shader retained'
    $receipt | Add-Member -NotePropertyName wideSkyMotionDiagnostic -NotePropertyValue $true -Force
    $receipt | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $receiptPath -Encoding utf8
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $KitDirectory 'Select-WideSkyMotion.ps1') -Mode Candidate
    if($LASTEXITCODE -ne 0){throw 'Candidate selection failed'}
    foreach($folder in $folders){
        if((Get-FileHash -LiteralPath (Join-Path $folder 'openvr_api.dll')).Hash -ne $ExpectedRuntimeSha256){throw 'Runtime verification failed'}
        if((Get-FileHash -LiteralPath (Join-Path $folder 'opencomposite.ini')).Hash -ne $profiles.Candidate.sha256){throw 'INI verification failed'}
    }
    foreach($file in $protected){if((Get-FileHash -LiteralPath $file.path).Hash -ne $file.sha256){throw "Protected file changed: $($file.path)"}}
    foreach($path in @($wind.shader,$wind.stagingShader)){if((Get-FileHash -LiteralPath $path).Hash -ne $wind.candidate.sha256){throw 'Tree shader changed'}}
    if((git -C $afw rev-parse HEAD).Trim() -ne $afwHead -or (git -C $afw status --porcelain -uno)){throw 'AFW checkout changed'}
    [ordered]@{verifiedAtUtc=[DateTime]::UtcNow.ToString('o');sourceCommit=$ExpectedSourceCommit;
        runtimeSha256=$ExpectedRuntimeSha256;iniSha256=$profiles.Candidate.sha256;
        protectedFilesVerified=$protected.Count;backup=$backup;captureArmed=$false;liveValidationPending=$true} |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $KitDirectory 'post-deploy-wide-sky.json') -Encoding utf8
    Write-Host 'Wide-sky candidate verified. Previous runtime/configuration backed up; original AFW baseline preserved. No capture armed.'
} catch {
    for($i=0;$i -lt 2;$i++){
        $prefix=if($i -eq 0){'game'}else{'vortex'}
        foreach($name in @('openvr_api.dll','opencomposite.ini')){[IO.File]::WriteAllBytes((Join-Path $folders[$i] $name),[IO.File]::ReadAllBytes((Join-Path $backup ($prefix+'-'+$name))))}
    }
    foreach($name in $restore){Copy-Item -LiteralPath (Join-Path $backup $name) -Destination (Join-Path $KitDirectory $name)}
    throw
}
