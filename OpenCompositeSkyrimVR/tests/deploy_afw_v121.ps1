$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$artifact=Join-Path $PSScriptRoot 'artifacts/v121-full-resolution-afw'
$old=Join-Path $PSScriptRoot 'artifacts/v118-scene-transitions'
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve deployed receipt.'}
$record=Get-Content -LiteralPath (Join-Path $old 'deployment.json') -Raw | ConvertFrom-Json
$proof=Get-Content -LiteralPath (Join-Path $artifact 'local-validation/final-validation-manifest.json') -Raw | ConvertFrom-Json
if(!$proof.passed -or !$proof.renderingAndTimingAlgorithmsUnchanged -or !$proof.fullConfiguredResolution -or $proof.supersampleRatio -ne '1.0' -or !$proof.inputReusedFromV118 -or !$proof.hardwareAndWARP -or !$proof.configurationPassed -or !$proof.strictEqualOutputRequired -or !$proof.passiveVisibilityAudit -or $proof.renderingMaskChanged -or $proof.filterCertified -or $proof.imageReadback){throw 'Full-resolution AFW proof incomplete.'}
foreach($entry in $proof.files){if((Get-FileHash -LiteralPath (Join-Path $workspace $entry.path)).Hash.ToLowerInvariant() -ne $entry.sha256){throw ('Validated file changed: '+$entry.path)}}
if((Get-FileHash -LiteralPath (Join-Path $workspace $proof.nativeReferenceReport)).Hash.ToLowerInvariant() -ne $proof.nativeReferenceReportSha256){throw 'Full native reference changed.'}
if($record.game -ne 'C:/SteamLibrary2/steamapps/common/SkyrimVR'){throw 'Unexpected game directory.'}
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'Another diagnostic is installed.'}
$shaders=Get-Content -LiteralPath (Join-Path $artifact 'installed-shader-integrity-before.json') -Raw | ConvertFrom-Json
if($shaders.shadersCompared -ne 150){throw 'Installed shader proof incomplete.'}
foreach($entry in $shaders.files){if((Get-FileHash -LiteralPath $entry.path).Hash.ToLowerInvariant() -ne $entry.sha256){throw 'Installed shader changed.'}}
foreach($file in $record.files){
    if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Baseline changed: '+$file.path)}
    $backup=Join-Path $artifact $file.backup
    if(!(Test-Path -LiteralPath $backup)){Copy-Item -LiteralPath $file.path -Destination $backup}
    if((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup changed.'}
    $file.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $file.source)).Hash.ToLowerInvariant()
}
$settings=Get-Content -LiteralPath (Join-Path $artifact 'afw-settings.json') -Raw | ConvertFrom-Json
if($settings.testSettings.supersampleRatio -ne '1.0' -or $settings.testSettings.dlssEnabled -ne 'false' -or $settings.testSettings.afwSourceCanvasTest -ne 'true' -or $settings.testSettings.afwSourceInputsTest -ne 'true'){throw 'Wrong scale/upscaler/canvas configuration.'}
$record.version='V121-full-resolution-afw'
$record.deployedAt=(Get-Date).ToString('o')
$record.artifact=$artifact
$record.testSettings=$settings.testSettings
$record.markers=@('FinishedEyeWorld.request','FinishedEyeMonoPlayer.request','FinishedEyeMonoDepth.request','FinishedEyeEngine.request','FinishedEyePresent.request','FinishedEyePost.request','FinishedEyeTiming.request','FinishedEyeCompare.request','FinishedEyeVisibilityAudit.request')
$record.markerText="V121 full configured resolution 1.0; V118 complete-pair ABBA rendering/timing; passive actual visibility geometry only; no rendering mask or filter change; no image readback`n"
$record.scope='Full configured resolution 1.0. Four 512-pair blocks: canvas native, finished AFW, finished AFW, canvas native; first120 samples each excluded. V118 renderer/timing unchanged. V120 ordinary native reference compared only after actual grid/FOV equality. One-time CPU visibility union audit changes no rendering. Tone map/exposure/bloom still retained; whole single-eye pipeline and active-AFW menus unfinished. No image readback.'
$extra=@{
    fullConfiguredResolution=$true;logProtocol='V118';nativeLogProtocol='V119';nativeReferenceExperiment='V120'
    nativeReferenceReport=$proof.nativeReferenceReport;nativeReferenceReportSha256=$proof.nativeReferenceReportSha256
    passiveVisibilityAudit=$true;renderingMaskChanged=$false;filterCertified=$false;imageReadback=$false
    renderingAndTimingAlgorithmsUnchanged=$true;strictEqualOutputRequired=$true;lowerResolutionComparisonAllowed=$false
    wholeSingleEyePipelineComplete=$false;geometryFractionIsNotGPUTime=$true
}
foreach($key in $extra.Keys){$record | Add-Member NoteProperty $key $extra[$key] -Force}
$record.parserEvidence=Join-Path $artifact ('parser-predeploy-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
$prepared=Join-Path $artifact 'deployment-prepared.json'
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $prepared -Encoding utf8
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $artifact 'openvr_api.dll') (Join-Path $artifact 'opencomposite-test.ini') $prepared $record.parserEvidence --dependency-directory $record.game --binding-runner (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OCUAFWBindingReadinessSmoke.exe') --binding-ready 1
if($LASTEXITCODE -ne 0){throw 'Full-resolution AFW configuration smoke failed.'}
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Skyrim started during verification.'}
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'A diagnostic appeared.'}
foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw 'Baseline changed during verification.'}}
try{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.source) -Destination $file.path}
    foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.deployedSha256){throw 'Installed hash mismatch.'}}
    foreach($name in $record.markers){[IO.File]::WriteAllText((Join-Path $record.game $name),$record.markerText)}
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Encoding utf8
}catch{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.backup) -Destination $file.path}
    foreach($name in $record.markers){$marker=Join-Path $record.game $name;if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ($name+'-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}}
    throw
}
@{version=$record.version;verified=$true;verifiedAt=(Get-Date).ToString('o');files=$record.files;markers=$record.markers;fullConfiguredResolution=$true;captureReadback=$false;passiveVisibilityAudit=$true} |
    ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'installed-verification.json') -Encoding utf8
@{version=$record.version;deployedAt=$record.deployedAt;supersampleRatio='1.0';markers=$record.markers;captureReadback=$false;phasePairs=512} | ConvertTo-Json -Depth 3
