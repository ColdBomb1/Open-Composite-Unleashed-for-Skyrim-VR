param(
    [Parameter(Mandatory=$true)][ValidateSet('Candidate','Control','Sky')][string]$Mode,
    [string]$KitDirectory='',
    [switch]$CheckOnly
)
$ErrorActionPreference='Stop'
if([string]::IsNullOrWhiteSpace($KitDirectory)) { $KitDirectory=$PSScriptRoot }
$receipt=Get-Content -LiteralPath (Join-Path $KitDirectory 'deployment.json') -Raw | ConvertFrom-Json
if(-not $receipt.outputMotionDiagnostic) { throw 'This deployment has no verified output-motion diagnostic.' }
$baseline=Join-Path $KitDirectory $receipt.npcOutputMotionBaseline.path
$baselineHash=$receipt.npcOutputMotionBaseline.sha256
if((Get-FileHash -LiteralPath $baseline).Hash -ne $baselineHash) { throw 'The preserved NPC control configuration changed.' }
$control=[IO.File]::ReadAllBytes($baseline)
$text=[Text.Encoding]::UTF8.GetString($control)
# The immutable baseline is the complete pre-test INI. Insert one global key;
# all existing sampling, SDK and AFW settings remain byte-for-byte intact.
if($text -match '(?m)^\s*dlssOutputResolutionMotion\s*=') { throw 'Baseline already contains the experimental key.' }
$candidate=[Text.UTF8Encoding]::new($false).GetBytes("dlssOutputResolutionMotion=true`r`n"+$text)
function Hash-Bytes([byte[]]$bytes) {
    $sha=[Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($sha.ComputeHash($bytes)).Replace('-','') }
    finally { $sha.Dispose() }
}
$candidateHash=Hash-Bytes $candidate
$sky=[Text.UTF8Encoding]::new($false).GetBytes("dlssOutputMotionSkyExtension=true`r`n"+[Text.Encoding]::UTF8.GetString($candidate))
$skyHash=Hash-Bytes $sky
if($Mode -eq 'Sky' -and -not $receipt.outputMotionSkyExtensionDiagnostic) { throw 'This deployment has no verified sky-only motion extension.' }
$bytes=switch($Mode){'Candidate'{$candidate} 'Sky'{$sky} default{$control}}
$expected=switch($Mode){'Candidate'{$candidateHash} 'Sky'{$skyHash} default{$baselineHash}}
$allowed=@($baselineHash,$candidateHash)
if($receipt.outputMotionSkyExtensionDiagnostic){$allowed+=$skyHash}
if($CheckOnly) { Write-Output "$Mode INI SHA256=$expected; preserved sampling/AFW settings"; exit 0 }
if((Get-Process SkyrimVR -ErrorAction SilentlyContinue) -or
    (Get-Process | Where-Object { $_.ProcessName -match 'Configurator' })) {
    throw 'Close Skyrim VR and the configurator before switching the NPC test.'
}
if(Test-Path -LiteralPath (Join-Path $receipt.gameDirectory 'TemporalCapture.request')) {
    throw 'A capture is armed. Complete it before changing the NPC test mode.'
}
$targets=@()
foreach($folder in @($receipt.gameDirectory,$receipt.stagingDirectory)) {
    if((Get-FileHash -LiteralPath (Join-Path $folder 'openvr_api.dll')).Hash -ne $receipt.candidateSha256) {
        throw 'The expected test build is not installed. No configuration changed.'
    }
    $path=Join-Path $folder 'opencomposite.ini'
    if((Get-FileHash -LiteralPath $path).Hash -notin $allowed) {
        throw 'Settings changed outside this A/B test. Preserve and review them before switching.'
    }
    $targets+=$path
}
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $KitDirectory 'Test-Profile.ps1') -Mode SaveRun
if($LASTEXITCODE -ne 0) { throw 'Could not preserve the previous run.' }
foreach($path in $targets) { [IO.File]::WriteAllBytes($path,$bytes) }
foreach($path in $targets) { if((Get-FileHash -LiteralPath $path).Hash -ne $expected){throw "INI verification failed: $path"} }
[ordered]@{mode=('NpcOutputMotion-'+$Mode);configuredAtUtc=[DateTime]::UtcNow.ToString('o');
    change='Only output-resolution motion / sky-extension diagnostics change; all other settings from preserved control';
    iniSha256=$expected;sourceIniSha256=$baselineHash;dlssModel='K';dlssPreset=1;
    afwEnabled=$false;aswEnabled=$false;outputResolutionMotion=($Mode -ne 'Control');skyExtension=($Mode -eq 'Sky')} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $KitDirectory 'active-profile.json') -Encoding utf8
Write-Host "Applied NPC $Mode. DLSS K/Balanced, jitter and mip bias unchanged. No capture armed."
Write-Host 'Compare walking NPCs near and far, first standing still and then strafing; also check bushes and thin branches.'
Write-Host 'Exit the game before running NPC-Motion-Candidate.cmd or NPC-Motion-Control.cmd for the other mode.'
if($receipt.outputMotionSkyExtensionDiagnostic) { Write-Host 'Foliage-Sky-Candidate.cmd adds only sky coverage; Foliage-Sky-Control.cmd returns to the tight NPC candidate.' }
