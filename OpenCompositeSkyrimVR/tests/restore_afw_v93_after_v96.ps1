$ErrorActionPreference = 'Stop'
if (Get-Process SkyrimVR -ErrorAction SilentlyContinue) { throw 'Close Skyrim VR before restoration.' }
$artifact = Join-Path $PSScriptRoot 'artifacts/v96-source-canvas'
$receipt = Get-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Raw | ConvertFrom-Json
$dll = Join-Path $receipt.game 'openvr_api.dll'
$ini = Join-Path $receipt.game 'opencomposite.ini'
$backupDll = Join-Path $artifact 'V93-openvr_api.dll'
$backupIni = Join-Path $artifact 'opencomposite-before.ini'
foreach ($pair in @(@($dll,$receipt.dllSha256),@($ini,$receipt.iniSha256),@($backupDll,$receipt.rollbackDllSha256),@($backupIni,$receipt.rollbackIniSha256))) {
    if ((Get-FileHash -LiteralPath $pair[0]).Hash.ToLowerInvariant() -ne $pair[1]) {
        throw "Changed file: $($pair[0]). Review it before overwriting."
    }
}
Copy-Item -LiteralPath $backupDll -Destination $dll
Copy-Item -LiteralPath $backupIni -Destination $ini
Write-Output 'Restored the exact pre-V96 DLL and settings (including their prior DLSS setting).'
