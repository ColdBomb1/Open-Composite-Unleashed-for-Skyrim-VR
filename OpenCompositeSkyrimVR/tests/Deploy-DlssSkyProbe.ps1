param(
    [Parameter(Mandatory=$true)][string]$KitDirectory,
    [Parameter(Mandatory=$true)][string]$Runtime,
    [Parameter(Mandatory=$true)][string]$ExpectedRuntimeSha256,
    [Parameter(Mandatory=$true)][string]$ExpectedSourceCommit
)
$ErrorActionPreference='Stop'
$receiptPath=Join-Path $KitDirectory 'deployment.json'
$receipt=Get-Content -LiteralPath $receiptPath -Raw | ConvertFrom-Json
$oldRuntime='ACC95F1856152D77C335603CBA40AE07CD5F77B0750E2E3D2EC7DDB795EC1658'
$oldIni='DDF6F2CD0B06ADCC0DDC9E1279E8477855B0D667AD1F8ABEFCB9DDDAB01133ED'
$backupName='before-sky-output-motion-20261025'
$backup=Join-Path $KitDirectory $backupName
$afw='C:\Users\JLWel\Documents\GitHub\Open-Composite-Unleashed-for-Skyrim-VR'
if((Get-Process SkyrimVR -ErrorAction SilentlyContinue) -or (Get-Process | Where-Object {$_.ProcessName -match 'Configurator'})) {throw 'Close game/configurator first'}
if(Test-Path -LiteralPath (Join-Path $receipt.gameDirectory 'TemporalCapture.request')) {throw 'A capture is pending'}
if((git rev-parse HEAD).Trim() -ne $ExpectedSourceCommit -or (git status --porcelain -uno)) {throw 'Source revision differs or has tracked changes'}
if((Get-FileHash -LiteralPath $Runtime).Hash -ne $ExpectedRuntimeSha256) {throw 'Runtime differs from tested artifact'}
if(Test-Path -LiteralPath $backup) {throw 'Backup already exists; inspect before retrying, never overwrite it'}
$folders=@($receipt.gameDirectory,$receipt.stagingDirectory)
foreach($folder in $folders) {
    if((Get-FileHash -LiteralPath (Join-Path $folder 'openvr_api.dll')).Hash -ne $oldRuntime) {throw 'Unexpected installed runtime'}
    if((Get-FileHash -LiteralPath (Join-Path $folder 'opencomposite.ini')).Hash -ne $oldIni) {throw 'Unexpected installed INI; preserve user edits'}
}
$protected=@($receipt.afwBaseline.assets)+@($receipt.vendorRuntimes)+@($receipt.unchangedCompanion)
foreach($file in $protected) {if((Get-FileHash -LiteralPath $file.path).Hash -ne $file.sha256) {throw "Protected baseline differs: $($file.path)"}}
$afwHead=(git -C $afw rev-parse HEAD).Trim()
if(git -C $afw status --porcelain -uno) {throw 'AFW checkout has tracked changes'}
$helpers=@('Select-NpcMotionProbe.ps1','Capture-Current-DLSS.ps1',
    'Foliage-Sky-Candidate.cmd','Foliage-Sky-Control.cmd','NpcLiveFollowupAndSkyProbe-20261025.txt')
New-Item -ItemType Directory -Path $backup | Out-Null
for($i=0;$i -lt 2;$i++) {
    $prefix=if($i -eq 0){'game'}else{'vortex'}
    foreach($name in @('openvr_api.dll','opencomposite.ini')) {
        Copy-Item -LiteralPath (Join-Path $folders[$i] $name) -Destination (Join-Path $backup ($prefix+'-'+$name))
    }
}
$restore=@('deployment.json','active-profile.json')
foreach($name in $helpers) {if(Test-Path -LiteralPath (Join-Path $KitDirectory $name)) {$restore+=$name}}
foreach($name in $restore) {Copy-Item -LiteralPath (Join-Path $KitDirectory $name) -Destination (Join-Path $backup $name)}
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $KitDirectory 'Test-Profile.ps1') -Mode SaveRun
if($LASTEXITCODE -ne 0) {throw 'Could not archive current run'}
try {
    $runtimeBytes=[IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $Runtime))
    # In-place writes preserve the game's Vortex hardlinks.
    foreach($folder in $folders) {[IO.File]::WriteAllBytes((Join-Path $folder 'openvr_api.dll'),$runtimeBytes)}
    foreach($name in $helpers) {Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) -Destination (Join-Path $KitDirectory $name)}
    $receipt.sourceCommit=$ExpectedSourceCommit
    $receipt.candidateSha256=$ExpectedRuntimeSha256
    $receipt.candidateBytes=$runtimeBytes.Length
    $receipt.previousDeploymentBackup=$backupName
    $receipt.deployedAtUtc=[DateTime]::UtcNow.ToString('o')
    $receipt.activeProfile='NpcOutputMotion-Sky: tight NPC motion plus sky-only radius4; existing K/Balanced, jitter/mip preserved; AFW/ASW off'
    $receipt | Add-Member -NotePropertyName outputMotionSkyExtensionDiagnostic -NotePropertyValue $true -Force
    $receipt | Add-Member -NotePropertyName skyOutputMotionBaseline -NotePropertyValue ([ordered]@{
        path=($backupName+'/game-opencomposite.ini');sha256=$oldIni;runtimeSha256=$oldRuntime}) -Force
    $receipt | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $receiptPath -Encoding utf8
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $KitDirectory 'Select-NpcMotionProbe.ps1') -Mode Sky
    if($LASTEXITCODE -ne 0) {throw 'Sky candidate selection failed'}
    $active=Get-Content -LiteralPath (Join-Path $KitDirectory 'active-profile.json') -Raw | ConvertFrom-Json
    foreach($folder in $folders) {
        if((Get-FileHash -LiteralPath (Join-Path $folder 'openvr_api.dll')).Hash -ne $ExpectedRuntimeSha256) {throw 'Runtime verification failed'}
        if((Get-FileHash -LiteralPath (Join-Path $folder 'opencomposite.ini')).Hash -ne $active.iniSha256) {throw 'INI verification failed'}
    }
    foreach($file in $protected) {if((Get-FileHash -LiteralPath $file.path).Hash -ne $file.sha256) {throw "Protected file changed: $($file.path)"}}
    if((git -C $afw rev-parse HEAD).Trim() -ne $afwHead -or (git -C $afw status --porcelain -uno)) {throw 'AFW checkout changed'}
    if(Test-Path -LiteralPath (Join-Path $receipt.gameDirectory 'TemporalCapture.request')) {throw 'Unexpected pending capture'}
    [ordered]@{verifiedAtUtc=[DateTime]::UtcNow.ToString('o');sourceCommit=$ExpectedSourceCommit;
        runtimeSha256=$ExpectedRuntimeSha256;candidateIniSha256=$active.iniSha256;controlIniSha256=$oldIni;
        afwAssetsVerified=$receipt.afwBaseline.assets.Count;protectedFilesVerified=$protected.Count;
        afwCheckoutHead=$afwHead;captureArmed=$false;liveValidationPending=$true;backup=$backup} |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $KitDirectory 'post-deploy-sky-output-motion.json') -Encoding utf8
    Write-Host 'Deployed sky-only candidate. Tight NPC control and pre-deployment DLL/INI preserved. No capture armed.'
} catch {
    for($i=0;$i -lt 2;$i++) {
        $prefix=if($i -eq 0){'game'}else{'vortex'}
        foreach($name in @('openvr_api.dll','opencomposite.ini')) {
            [IO.File]::WriteAllBytes((Join-Path $folders[$i] $name),[IO.File]::ReadAllBytes((Join-Path $backup ($prefix+'-'+$name))))
        }
    }
    foreach($name in $restore) {Copy-Item -LiteralPath (Join-Path $backup $name) -Destination (Join-Path $KitDirectory $name)}
    throw
}
