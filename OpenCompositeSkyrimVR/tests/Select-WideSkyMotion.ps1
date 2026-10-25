param(
    [Parameter(Mandatory=$true)][ValidateSet('Candidate','Middle','Control')][string]$Mode,
    [string]$KitDirectory='',
    [switch]$CheckOnly
)
$ErrorActionPreference='Stop'
if([string]::IsNullOrWhiteSpace($KitDirectory)){$KitDirectory=$PSScriptRoot}
$receipt=Get-Content -LiteralPath (Join-Path $KitDirectory 'wide-sky-deployment.json') -Raw | ConvertFrom-Json
$selectedProfile=$receipt.profiles.$Mode
if(!$selectedProfile){throw 'Missing saved profile'}
$source=Join-Path $KitDirectory $selectedProfile.path
if((Get-FileHash -LiteralPath $source).Hash -ne $selectedProfile.sha256){throw 'Saved profile changed'}
if($CheckOnly){Write-Host "$Mode radius=$($selectedProfile.radius), SHA256=$($selectedProfile.sha256)";exit 0}
if((Get-Process SkyrimVR -ErrorAction SilentlyContinue) -or (Get-Process | Where-Object {$_.ProcessName -match 'Configurator'})){
    throw 'Close Skyrim VR and the configurator before switching'
}
if(Test-Path -LiteralPath (Join-Path $receipt.gameDirectory 'TemporalCapture.request')){throw 'A capture is armed; complete it before switching'}
$allowed=@($receipt.profiles.Candidate.sha256,$receipt.profiles.Middle.sha256,$receipt.profiles.Control.sha256)
$targets=@()
foreach($folder in @($receipt.gameDirectory,$receipt.stagingDirectory)){
    if((Get-FileHash -LiteralPath (Join-Path $folder 'openvr_api.dll')).Hash -ne $receipt.runtimeSha256){throw 'The tested wide-sky build is not installed'}
    $path=Join-Path $folder 'opencomposite.ini'
    if((Get-FileHash -LiteralPath $path).Hash -notin $allowed){throw 'Unrelated settings changed; preserve them and review before switching'}
    $targets+=@{path=$path;bytes=[IO.File]::ReadAllBytes($path)}
}
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $KitDirectory 'Test-Profile.ps1') -Mode SaveRun
if($LASTEXITCODE -ne 0){throw 'Could not archive the current run'}
$bytes=[IO.File]::ReadAllBytes($source)
try {
    foreach($target in $targets){[IO.File]::WriteAllBytes($target.path,$bytes)}
    foreach($target in $targets){if((Get-FileHash -LiteralPath $target.path).Hash -ne $selectedProfile.sha256){throw 'Profile verification failed'}}
    [ordered]@{mode=('TreeSky-'+$Mode);configuredAtUtc=[DateTime]::UtcNow.ToString('o');
        change='Only pure-sky motion coverage radius changes; tight foreground motion and all other INI settings preserved';
        iniSha256=$selectedProfile.sha256;sourceIniSha256=$receipt.profiles.Control.sha256;
        dlssModel='K';dlssPreset=1;afwEnabled=$false;aswEnabled=$false;
        outputResolutionMotion=$true;skyExtension=$true;outputMotionSkyRadius=$selectedProfile.radius} |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $KitDirectory 'active-profile.json') -Encoding utf8
} catch {
    foreach($target in $targets){[IO.File]::WriteAllBytes($target.path,$target.bytes)}
    throw
}
Write-Host "Applied Tree Sky ${Mode}: radius $($selectedProfile.radius). K/Balanced, jitter, mip bias, wind fix and tight NPC motion preserved."
Write-Host 'No capture armed. Compare branch tips while strafing and jumping, then bushes and distant walking NPCs.'
