$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'AFWTestConfig.ps1')
if (Get-Process SkyrimVR -ErrorAction SilentlyContinue) { throw 'Close Skyrim VR before deployment.' }
$repoRoot = Split-Path -Parent $PSScriptRoot
$workspace = Split-Path -Parent $repoRoot
$artifact = Join-Path $PSScriptRoot 'artifacts/v98-source-inputs'
$game = 'C:/SteamLibrary2/steamapps/common/SkyrimVR'
$receipt = Join-Path $artifact 'deployment.json'
if (Test-Path -LiteralPath $receipt) { throw 'Preserve the existing V98 deployment and rollback files.' }
if (Get-ChildItem -LiteralPath $game -Filter '*.request') { throw 'Existing diagnostic request; resolve it before deploying.' }
$destinations = @(
    @{path=(Join-Path $game 'openvr_api.dll'); backup='V93-openvr_api.dll'; expected='8b8e5742147af9087d366df330faca13441e0670de22c7f3be672688c3ead428'; source='openvr_api.dll'},
    @{path=(Join-Path $game 'opencomposite.ini'); backup='opencomposite-before.ini'; expected='fe412b63dd535e2969a5edf2c2679f6e7c9f07599a250749e2cf2399be981d4c'; source='opencomposite-test.ini'},
    @{path=(Join-Path $game 'Data/SKSE/Plugins/OpenCompositeInput.dll'); backup='V88-game-Input.dll'; expected='5e6d42e854be134ac5dc9d16864f7249893adb9b915738818fec26b73da3109d'; source='OpenCompositeInput.dll'},
    @{path='C:/Users/JLWel/AppData/Roaming/Vortex/skyrimvr/mods/OpenCompositeInput/SKSE/Plugins/OpenCompositeInput.dll'; backup='V88-vortex-Input.dll'; expected='5e6d42e854be134ac5dc9d16864f7249893adb9b915738818fec26b73da3109d'; source='OpenCompositeInput.dll'}
)
New-Item -ItemType Directory -Path $artifact -Force | Out-Null
foreach ($item in $destinations) {
    if ((Get-FileHash -LiteralPath $item.path).Hash.ToLowerInvariant() -ne $item.expected) { throw ('Installed file differs from accepted baseline: '+$item.path) }
    $backup = Join-Path $artifact $item.backup
    if (!(Test-Path -LiteralPath $backup)) { Copy-Item -LiteralPath $item.path -Destination $backup }
    if ((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $item.expected) { throw 'Rollback hash mismatch' }
}
Copy-Item -LiteralPath (Join-Path $repoRoot 'build_clean_vs/bin/Release/vrclient_x64.dll') -Destination (Join-Path $artifact 'openvr_api.dll')
Copy-Item -LiteralPath (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OpenCompositeInput.dll') -Destination (Join-Path $artifact 'OpenCompositeInput.dll')
$settings = [ordered]@{
    afwSourceCanvasTest='true'; afwSourceInputsTest='true'; afwEnabled='false'; aswEnabled='false'; aswCaptureEnabled='false'
    dlssEnabled='false'; dlaaEnabled='false'; fsrEnabled='false'; fsrNativeAA='false'; casEnabled='false'
    fsr3PostAAEnabled='false'; blueSkyDefenderEnabled='false'; invertUsingShaders='false'
    vrsEnabled='false'; vrsEyeTracked='false'; supersampleRatio='0.70'; enableAudioSwitch='false'
}
$text = Set-AfwTestConfigText -Text ([IO.File]::ReadAllText((Join-Path $artifact 'opencomposite-before.ini'))) -Settings $settings
$testIni = Join-Path $artifact 'opencomposite-test.ini'
[IO.File]::WriteAllText($testIni,$text,[Text.UTF8Encoding]::new($false))
$expectedConfig = Join-Path $artifact 'config-expected.json'
@{testSettings=$settings} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $expectedConfig -Encoding utf8
$parserEvidence = Join-Path $artifact ('parser-predeploy-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $artifact 'openvr_api.dll') $testIni $expectedConfig $parserEvidence --dependency-directory $game
if ($LASTEXITCODE -ne 0) { throw 'Production configuration smoke test failed; installed files unchanged.' }
if (Get-Process SkyrimVR -ErrorAction SilentlyContinue) { throw 'Skyrim started during verification.' }
foreach ($item in $destinations) { $item.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $item.source)).Hash.ToLowerInvariant() }
$record = [ordered]@{version='V98-source-inputs'; deployedAt=(Get-Date).ToString('o'); game=$game; artifact=$artifact
    performanceRepresentative=$false; afwReconstructionActive=$false; nativeReferenceOnly=$true
    files=$destinations; parserEvidence=$parserEvidence; testSettings=$settings; marker='UIProducerCapture.request'}
$record | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $artifact 'deployment-prepared.json') -Encoding utf8
try {
    foreach ($item in $destinations) { Copy-Item -LiteralPath (Join-Path $artifact $item.source) -Destination $item.path }
    foreach ($item in $destinations) { if ((Get-FileHash -LiteralPath $item.path).Hash.ToLowerInvariant() -ne $item.deployedSha256) { throw 'Installed hash mismatch' } }
    [IO.File]::WriteAllText((Join-Path $game 'UIProducerCapture.request'),"V98 original UI producer geometry and source inputs`n")
    $record | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $receipt -Encoding utf8
} catch {
    foreach ($item in $destinations) { Copy-Item -LiteralPath (Join-Path $artifact $item.backup) -Destination $item.path }
    $marker=Join-Path $game 'UIProducerCapture.request'
    if (Test-Path -LiteralPath $marker) { Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ('request-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt')) }
    throw
}
$record | ConvertTo-Json -Depth 6
