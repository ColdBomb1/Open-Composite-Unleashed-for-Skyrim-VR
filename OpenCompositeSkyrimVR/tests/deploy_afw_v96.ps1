$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'AFWTestConfig.ps1')
if (Get-Process SkyrimVR -ErrorAction SilentlyContinue) { throw 'Close Skyrim VR before deployment.' }
$repoRoot = Split-Path -Parent $PSScriptRoot
$artifact = Join-Path $PSScriptRoot 'artifacts/v96-source-canvas'
$game = 'C:/SteamLibrary2/steamapps/common/SkyrimVR'
$dll = Join-Path $game 'openvr_api.dll'
$ini = Join-Path $game 'opencomposite.ini'
$built = Join-Path $repoRoot 'build_clean_vs/bin/Release/vrclient_x64.dll'
$receipt = Join-Path $artifact 'deployment.json'
if (Test-Path -LiteralPath $receipt) { throw 'V96 has already been deployed; preserve its original rollback files.' }
if ((Get-FileHash -LiteralPath $dll).Hash.ToLowerInvariant() -ne '8b8e5742147af9087d366df330faca13441e0670de22c7f3be672688c3ead428') {
    throw 'Installed backend is not the expected accepted V93.'
}
$inputDll = Join-Path $game 'Data/SKSE/Plugins/OpenCompositeInput.dll'
if ((Get-FileHash -LiteralPath $inputDll).Hash.ToLowerInvariant() -ne '5e6d42e854be134ac5dc9d16864f7249893adb9b915738818fec26b73da3109d') {
    throw 'Installed Input is not the expected V88.'
}
New-Item -ItemType Directory -Path $artifact -Force | Out-Null
Copy-Item -LiteralPath $dll -Destination (Join-Path $artifact 'V93-openvr_api.dll')
Copy-Item -LiteralPath $ini -Destination (Join-Path $artifact 'opencomposite-before.ini')
Copy-Item -LiteralPath $built -Destination (Join-Path $artifact 'openvr_api.dll')
$settings = [ordered]@{
    afwSourceCanvasTest='true'; afwEnabled='false'; aswEnabled='false'; aswCaptureEnabled='false'
    dlssEnabled='false'; dlaaEnabled='false'; fsrEnabled='false'; fsrNativeAA='false'; casEnabled='false'
    fsr3PostAAEnabled='false'; blueSkyDefenderEnabled='false'; invertUsingShaders='false'
    vrsEnabled='false'; vrsEyeTracked='false'; supersampleRatio='0.70'
}
$text = [IO.File]::ReadAllText($ini)
$text = Set-AfwTestConfigText -Text $text -Settings $settings
$testIni = Join-Path $artifact 'opencomposite-test.ini'
[IO.File]::WriteAllText($testIni,$text,[Text.UTF8Encoding]::new($false))
$expectedConfig = Join-Path $artifact 'config-expected.json'
@{testSettings=$settings} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $expectedConfig -Encoding utf8
$parserEvidence = Join-Path $artifact ('parser-predeploy-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $artifact 'openvr_api.dll') $testIni $expectedConfig $parserEvidence --dependency-directory $game
if ($LASTEXITCODE -ne 0) { throw 'Production DLL configuration check failed; game files were not changed.' }
if (Get-Process SkyrimVR -ErrorAction SilentlyContinue) { throw 'Skyrim started during verification; close it before deployment.' }
Copy-Item -LiteralPath (Join-Path $artifact 'openvr_api.dll') -Destination $dll
Copy-Item -LiteralPath $testIni -Destination $ini
$record = [ordered]@{
    version='V96-source-canvas'; deployedAt=(Get-Date).ToString('o'); kind='native producer reference capture'
    game=$game; artifact=$artifact; performanceRepresentative=$false; afwReconstructionActive=$false
    dllSha256=(Get-FileHash -LiteralPath $dll).Hash.ToLowerInvariant()
    iniSha256=(Get-FileHash -LiteralPath $ini).Hash.ToLowerInvariant()
    rollbackDllSha256=(Get-FileHash -LiteralPath (Join-Path $artifact 'V93-openvr_api.dll')).Hash.ToLowerInvariant()
    rollbackIniSha256=(Get-FileHash -LiteralPath (Join-Path $artifact 'opencomposite-before.ini')).Hash.ToLowerInvariant()
    unchangedInputSha256=(Get-FileHash -LiteralPath $inputDll).Hash.ToLowerInvariant()
    parserEvidence=$parserEvidence
    testSettings=$settings
}
$record | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $receipt -Encoding utf8
$record | ConvertTo-Json -Depth 5
