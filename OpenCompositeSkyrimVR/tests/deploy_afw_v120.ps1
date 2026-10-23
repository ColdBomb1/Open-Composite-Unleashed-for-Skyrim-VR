$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$artifact=Join-Path $PSScriptRoot 'artifacts/v120-full-resolution-native'
$old=Join-Path $PSScriptRoot 'artifacts/v119-native-reference'
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve deployed receipt.'}
$prior=Get-Content -LiteralPath (Join-Path $old 'deployment.json') -Raw | ConvertFrom-Json
$proof=Get-Content -LiteralPath (Join-Path $artifact 'local-validation/final-validation-manifest.json') -Raw | ConvertFrom-Json
if(!$proof.passed -or !$proof.reusedV119RenderingAndTimingCode -or !$proof.fullConfiguredResolution -or $proof.supersampleRatio -ne '1.0' -or $proof.sourceCanvasEnabled -or !$proof.noNativeRenderingReduction -or !$proof.hardwareAndWARP -or !$proof.configurationPassed){throw 'Full-resolution native proof incomplete.'}
foreach($entry in $proof.files){if((Get-FileHash -LiteralPath (Join-Path $workspace $entry.path)).Hash.ToLowerInvariant() -ne $entry.sha256){throw ('Validated file changed: '+$entry.path)}}
$reused=Get-Content -LiteralPath (Join-Path $workspace $proof.reusedProof) -Raw | ConvertFrom-Json
if((Get-FileHash -LiteralPath (Join-Path $workspace $proof.reusedProof)).Hash.ToLowerInvariant() -ne $proof.reusedProofSha256){throw 'Reused proof changed.'}
foreach($entry in $reused.files){if((Get-FileHash -LiteralPath (Join-Path $workspace $entry.path)).Hash.ToLowerInvariant() -ne $entry.sha256){throw ('Reused validated file changed: '+$entry.path)}}
if($prior.game -ne 'C:/SteamLibrary2/steamapps/common/SkyrimVR'){throw 'Unexpected game directory.'}
if(Get-ChildItem -LiteralPath $prior.game -Filter '*.request'){throw 'Another diagnostic is installed.'}
$shaders=Get-Content -LiteralPath (Join-Path $artifact 'installed-shader-integrity-before.json') -Raw | ConvertFrom-Json
foreach($entry in $shaders.files){if((Get-FileHash -LiteralPath $entry.path).Hash.ToLowerInvariant() -ne $entry.sha256){throw 'Installed shader changed.'}}
foreach($file in $prior.files){
    if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Baseline changed: '+$file.path)}
    $backup=Join-Path $artifact $file.backup
    if(!(Test-Path -LiteralPath $backup)){Copy-Item -LiteralPath $file.path -Destination $backup}
    if((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup changed.'}
    $file.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $file.source)).Hash.ToLowerInvariant()
}
$settings=Get-Content -LiteralPath (Join-Path $artifact 'native-settings.json') -Raw | ConvertFrom-Json
if($settings.testSettings.supersampleRatio -ne '1.0' -or $settings.testSettings.dlssEnabled -ne 'false'){throw 'Wrong scale/upscaler configuration.'}
$record=[pscustomobject][ordered]@{
    version='V120-full-resolution-native';deployedAt=(Get-Date).ToString('o');game=$prior.game;artifact=$artifact
    files=$prior.files;testSettings=$settings.testSettings;ordinaryNativeReference=$true
    nativeLogProtocol='V119';reusedV119RenderingAndTimingCode=$true;fullConfiguredResolution=$true
    afwReconstructionActive=$false;nativeReferenceOnly=$true;singleEyeRendering=$false
    originalNativePostProcessing=$true;sourceCanvasEnabled=$false;noNativeRenderingReduction=$true
    gpuBoundary='player_view_entry_to_second_XR_image_queued';timingIncludesQueueIdle=$true
    timingIncludesPrePlayerWork=$false;appGPUBusyTime=$false;acceptedV93Comparison=$false
    lowerResolutionComparisonAllowed=$false;completePairBlocks=2;blockPairs=512;settleSamples=120
    marker='NativeFrameTiming.request';markers=$prior.markers
    markerText="V120 full configured native reference; supersampleRatio=1.0; both original eyes/postprocessing; no canvas/AFW/DLSS/capture; exact V119 binary and log protocol`n"
    scope='Full configured linear resolution (supersampleRatio=1.0), original stereo and postprocessing. No selected-eye arming or image readback. V119 log protocol and query boundaries unchanged. No comparison against reduced-resolution V118/V119 is allowed. Two 512-pair native blocks; first120 samples each excluded. Actual source/XR grid and FOV witnessed.'
    parserEvidence=Join-Path $artifact ('parser-predeploy-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
}
$prepared=Join-Path $artifact 'deployment-prepared.json'
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $prepared -Encoding utf8
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $artifact 'openvr_api.dll') (Join-Path $artifact 'opencomposite-test.ini') $prepared $record.parserEvidence --dependency-directory $record.game --binding-runner (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OCUAFWBindingReadinessSmoke.exe') --binding-ready 1
if($LASTEXITCODE -ne 0){throw 'Full native configuration smoke failed.'}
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
@{version=$record.version;verified=$true;verifiedAt=(Get-Date).ToString('o');files=$record.files;markers=$record.markers;fullConfiguredResolution=$true;captureReadback=$false} |
    ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'installed-verification.json') -Encoding utf8
@{version=$record.version;deployedAt=$record.deployedAt;supersampleRatio='1.0';ordinaryNativeReference=$true;captureReadback=$false;markers=$record.markers} | ConvertTo-Json -Depth 3
