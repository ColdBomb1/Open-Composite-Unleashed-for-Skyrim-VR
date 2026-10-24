param(
    [ValidateSet('K','M')][string]$Model = 'M',
    [switch]$Capture,
    [string]$KitDirectory = $PSScriptRoot
)
$ErrorActionPreference = 'Stop'
# Reuse the deployed profile's game/process/hash guards, evidence backup,
# Quality settings, AFW-off configuration and optional passive capture request.
$profile = Join-Path $KitDirectory 'Test-Profile.ps1'
$mode = if ($Capture) { 'CaptureDLSS' } else { 'DLSS' }
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $profile -Mode $mode
if ($LASTEXITCODE -ne 0) { throw 'Could not select the guarded DLSS profile.' }

$receipt = Get-Content -LiteralPath (Join-Path $KitDirectory 'deployment.json') -Raw | ConvertFrom-Json
$paths = @((Join-Path $receipt.gameDirectory 'opencomposite.ini'),
           (Join-Path $receipt.stagingDirectory 'opencomposite.ini'))
$utf8 = [Text.UTF8Encoding]::new($false)
$updates = @($paths | ForEach-Object {
    $original = [IO.File]::ReadAllText($_)
    $pattern = '(?m)^dlssModel=K(?=\r?$)'
    if ([regex]::Matches($original,$pattern).Count -ne 1) { throw "Unexpected model setting: $_" }
    [pscustomobject]@{ path=$_; text=[regex]::Replace($original,$pattern,('dlssModel='+$Model)) }
})
# Stage both texts first: the game and Vortex files may be hardlinks.
foreach ($update in $updates) { [IO.File]::WriteAllText($update.path,$update.text,$utf8) }
foreach ($update in $updates) {
    if ([IO.File]::ReadAllText($update.path) -cne $update.text) { throw "Model setting verification failed: $($update.path)" }
}
$activePath = Join-Path $KitDirectory 'active-profile.json'
$active = Get-Content -LiteralPath $activePath -Raw | ConvertFrom-Json
$active.mode = $mode + '-Model-' + $Model
$active.values.dlssModel = $Model
$active.configuredAtUtc = [datetime]::UtcNow.ToString('o')
$active | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $activePath -Encoding UTF8
Write-Host "DLSS Quality model $Model selected. Same resolution and tuning as Use-DLSS.cmd; AFW/ASW off."
Write-Host 'Compare foliage in motion, NPCs and frame timing. Use-DLSS.cmd returns to model K.'
