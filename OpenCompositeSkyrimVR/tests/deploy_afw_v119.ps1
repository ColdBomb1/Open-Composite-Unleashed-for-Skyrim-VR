$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$artifact=Join-Path $PSScriptRoot 'artifacts/v119-native-reference'
$old=Join-Path $PSScriptRoot 'artifacts/v118-scene-transitions'
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve the existing V119 receipt.'}
$prior=Get-Content -LiteralPath (Join-Path $old 'deployment.json') -Raw | ConvertFrom-Json
$validation=Get-Content -LiteralPath (Join-Path $artifact 'local-validation/final-validation-manifest.json') -Raw | ConvertFrom-Json
if(!$validation.passed -or !$validation.backendBuildCurrent -or !$validation.inputReusedFromV118 -or !$validation.timerUnchanged -or !$validation.hardwareAndWARP -or !$validation.noNativeRenderingReduction -or !$validation.actualOutputWitness -or $validation.configurations -ne 7){throw 'Native reference proof incomplete.'}
foreach($entry in $validation.files){if((Get-FileHash -LiteralPath (Join-Path $workspace $entry.path)).Hash.ToLowerInvariant() -ne $entry.sha256){throw ('Validated file changed: '+$entry.path)}}
if($prior.game -ne 'C:/SteamLibrary2/steamapps/common/SkyrimVR'){throw 'Unexpected game directory.'}
if(Get-ChildItem -LiteralPath $prior.game -Filter '*.request'){throw 'Another diagnostic request is present.'}
$shaders=Get-Content -LiteralPath (Join-Path $artifact 'installed-shader-integrity-before.json') -Raw | ConvertFrom-Json
foreach($entry in $shaders.files){if((Get-FileHash -LiteralPath $entry.path).Hash.ToLowerInvariant() -ne $entry.sha256){throw 'Installed shader changed.'}}
foreach($file in $prior.files){
    if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Accepted baseline changed: '+$file.path)}
    $backup=Join-Path $artifact $file.backup
    if(!(Test-Path -LiteralPath $backup)){Copy-Item -LiteralPath $file.path -Destination $backup}
    if((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup changed.'}
    $file.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $file.source)).Hash.ToLowerInvariant()
}
$settings=Get-Content -LiteralPath (Join-Path $artifact 'native-settings.json') -Raw | ConvertFrom-Json
$record=[pscustomobject][ordered]@{
    version='V119-native-reference';deployedAt=(Get-Date).ToString('o');game=$prior.game;artifact=$artifact
    files=$prior.files;testSettings=$settings.testSettings;ordinaryNativeReference=$true
    afwReconstructionActive=$false;nativeReferenceOnly=$true;singleEyeRendering=$false
    originalNativePostProcessing=$true;sourceCanvasEnabled=$false;noNativeRenderingReduction=$true
    gpuBoundary='player_view_entry_to_second_XR_image_queued';timingIncludesQueueIdle=$true
    timingIncludesPrePlayerWork=$false;appGPUBusyTime=$false;acceptedV93Comparison=$false
    comparisonSequentialRuns=$true;referenceRun=$validation.referenceRun
    referenceReportSha256=$validation.referenceReportSha256;completePairBlocks=2;blockPairs=512;settleSamples=120
    marker='NativeFrameTiming.request'
    markers=@('FinishedEyeMonoDepth.request','FinishedEyeEngine.request','FinishedEyeTiming.request','NativeFrameTiming.request')
    markerText="V119 ordinary native reference; both original eyes and postprocessing; no canvas/AFW/capture; 1024 complete pairs; asynchronous matching GPU intervals`n"
    scope='Ordinary native stereo at the normal game allocation/projection. Timing-only owner uses V118 observation; no selected-eye frame is armed. Two 512-pair native blocks, first120 samples each excluded, menus pause. Actual source and XR rectangle/FOV witnesses. Compare sequentially against completed V118 only if visible output matches. Intervals include queue idle/exclude pre-player work; no whole-frame busy-time claim. No image readback.'
    parserEvidence=Join-Path $artifact ('parser-predeploy-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
}
$prepared=Join-Path $artifact 'deployment-prepared.json'
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $prepared -Encoding utf8
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $artifact 'openvr_api.dll') (Join-Path $artifact 'opencomposite-test.ini') $prepared $record.parserEvidence --dependency-directory $record.game --binding-runner (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OCUAFWBindingReadinessSmoke.exe') --binding-ready 1
if($LASTEXITCODE -ne 0){throw 'Native configuration/readiness smoke failed; installed files unchanged.'}
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Skyrim started during verification.'}
if(Get-ChildItem -LiteralPath $record.game -Filter '*.request'){throw 'A diagnostic request appeared.'}
foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw 'Baseline changed during verification.'}}
try{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.source) -Destination $file.path}
    foreach($file in $record.files){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.deployedSha256){throw 'Installed hash mismatch.'}}
    foreach($name in $record.markers){[IO.File]::WriteAllText((Join-Path $record.game $name),$record.markerText)}
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Encoding utf8
}catch{
    foreach($file in $record.files){Copy-Item -LiteralPath (Join-Path $artifact $file.backup) -Destination $file.path}
    foreach($name in $record.markers){
        $marker=Join-Path $record.game $name
        if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ($name+'-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}
    }
    throw
}
$verified=[pscustomobject]@{version=$record.version;verified=$true;verifiedAt=(Get-Date).ToString('o');files=$record.files;markers=$record.markers;ordinaryNativeReference=$true;captureReadback=$false}
$verified | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'installed-verification.json') -Encoding utf8
@{version=$record.version;deployedAt=$record.deployedAt;backend=$record.files[0].deployedSha256;input=$record.files[2].deployedSha256;markers=$record.markers;ordinaryNativeReference=$true;captureReadback=$false} | ConvertTo-Json -Depth 3
