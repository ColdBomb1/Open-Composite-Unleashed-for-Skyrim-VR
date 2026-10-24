param([string]$KitDirectory = $PSScriptRoot,[switch]$BranchRegion)
$ErrorActionPreference = 'Stop'
$receipt = Get-Content -LiteralPath (Join-Path $KitDirectory 'deployment.json') -Raw | ConvertFrom-Json
$game = $receipt.gameDirectory
if($BranchRegion -and -not $receipt.roiCaptureDiagnostic) { throw 'This runtime has no verified ROI capture support.' }
if ((Get-Process SkyrimVR -ErrorAction SilentlyContinue) -or
    (Get-Process 'OC Unleashed Configurator for Skyrim VR' -ErrorAction SilentlyContinue)) {
    throw 'Exit Skyrim VR and close the configurator before arming the capture.'
}
foreach ($folder in @($game,$receipt.stagingDirectory)) {
    if ((Get-FileHash -LiteralPath (Join-Path $folder 'openvr_api.dll')).Hash -ne $receipt.candidateSha256) {
        throw "The passive-capture test runtime is no longer installed in $folder."
    }
}
$ini = Join-Path $game 'opencomposite.ini'
$before = (Get-FileHash -LiteralPath $ini).Hash
$values = @{}; $section = ''
foreach ($line in [IO.File]::ReadAllLines($ini)) {
    if ($line -match '^\s*\[([^\]]*)\]') { $section=$Matches[1]; continue }
    if ($section -eq '' -and $line -match '^\s*([^;#=\s]+)\s*=\s*([^;#]*?)\s*$') {
        $key=$Matches[1]; $value=$Matches[2].Trim()
        if ($values.ContainsKey($key)) { throw "Duplicate global setting: $key" }
        $values[$key]=$value
    }
}
foreach ($key in @('fsrEnabled','afwEnabled','aswEnabled')) {
    if ($values[$key] -ne 'false') { throw "This diagnostic requires $key=false; settings were not changed." }
}
if ($values['dlssEnabled'] -ne 'true' -or $values['dlssModel'] -ne 'K') {
    throw 'This diagnostic requires DLSS enabled with model K; settings were not changed.'
}
if($BranchRegion -and $values['dlssPreset'] -ne '1') { throw 'These tree regions were selected for the Balanced test; keep that preset.' }
if(Test-Path -LiteralPath (Join-Path $game 'TemporalCapture.request')) { throw 'A capture is already armed; do not overwrite it.' }
# SaveRun only archives current settings/logs. Do not invoke a profile-switching
# mode: those intentionally select Quality and would invalidate a Balanced test.
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $KitDirectory 'Test-Profile.ps1') -Mode SaveRun
if ($LASTEXITCODE -ne 0) { throw 'Could not archive the current run.' }
if ((Get-FileHash -LiteralPath $ini).Hash -ne $before) { throw 'Settings changed while arming; try again after closing the configurator.' }
$utf8 = [Text.UTF8Encoding]::new($false)
$requestText=if($BranchRegion){'32 15 roi 500 250 650 950 100 250 650 950'}else{'32 15'}
[IO.File]::WriteAllText((Join-Path $game 'TemporalCapture.request'),$requestText,$utf8)
[ordered]@{ armedAtUtc=[datetime]::UtcNow.ToString('o'); iniSha256=$before;
    model=$values['dlssModel']; preset=$values['dlssPreset']; settingsPreserved=$true; regionCapture=[bool]$BranchRegion; request=$requestText } |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $KitDirectory 'current-settings-capture.json') -Encoding UTF8
Write-Host "Capture armed: DLSS K, preset $($values['dlssPreset']). Existing INI preserved exactly; AFW/ASW off."
if($BranchRegion) {
    Write-Host 'Tree-region capture: use the same snow tree and viewpoint. Keep it in view and strafe slowly from 5 to 25 seconds into gameplay.'
    Write-Host 'Saves NativeROI-* with explicit crop coordinates. This is not a full-frame SDK replay capture; timing overhead must still be measured.'
} else { Write-Host 'Launch normally. Face the wall edge; from about 10 seconds into gameplay, strafe steadily with your head still for 10 seconds.' }
Write-Host 'The short burst starts after 15 seconds. Saving may pause the game. Exit afterward so the captured sequence and logs can be inspected.'
