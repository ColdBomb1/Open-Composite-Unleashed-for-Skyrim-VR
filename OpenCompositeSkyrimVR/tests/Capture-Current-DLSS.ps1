param([string]$KitDirectory = $PSScriptRoot)
$ErrorActionPreference = 'Stop'
$receipt = Get-Content -LiteralPath (Join-Path $KitDirectory 'deployment.json') -Raw | ConvertFrom-Json
$game = $receipt.gameDirectory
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
# SaveRun only archives current settings/logs. Do not invoke a profile-switching
# mode: those intentionally select Quality and would invalidate a Balanced test.
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $KitDirectory 'Test-Profile.ps1') -Mode SaveRun
if ($LASTEXITCODE -ne 0) { throw 'Could not archive the current run.' }
if ((Get-FileHash -LiteralPath $ini).Hash -ne $before) { throw 'Settings changed while arming; try again after closing the configurator.' }
$utf8 = [Text.UTF8Encoding]::new($false)
[IO.File]::WriteAllText((Join-Path $game 'TemporalCapture.request'),'32 15',$utf8)
[ordered]@{ armedAtUtc=[datetime]::UtcNow.ToString('o'); iniSha256=$before;
    model=$values['dlssModel']; preset=$values['dlssPreset']; settingsPreserved=$true } |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $KitDirectory 'current-settings-capture.json') -Encoding UTF8
Write-Host "Capture armed: DLSS K, preset $($values['dlssPreset']). Existing INI preserved exactly; AFW/ASW off."
Write-Host 'Launch normally. Face the wall edge; from about 10 seconds into gameplay, strafe steadily with your head still for 10 seconds.'
Write-Host 'The short burst starts after 15 seconds. Saving may pause the game. Exit and run Check-Latest-Capture.cmd afterward.'
