$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before deployment.'}
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$artifact=Join-Path $PSScriptRoot 'artifacts/v124-lazy-post'
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve deployed receipt.'}
$prior=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'artifacts/v120-full-resolution-native/deployment.json') -Raw | ConvertFrom-Json
$proof=Get-Content -LiteralPath (Join-Path $artifact 'local-validation/final-validation-manifest.json') -Raw | ConvertFrom-Json
if(!$proof.passed -or !$proof.hardwareAndWARP -or !$proof.configurationPassed -or !$proof.fullConfiguredResolution -or $proof.supersampleRatio -ne '1.0' -or $proof.sourceCanvasEnabled -or $proof.sourceInputsEnabled -or $proof.warpGeneration -or $proof.playerSO -or !$proof.nativeReferenceIncluded -or $proof.balancedPhases -ne 6 -or $proof.postAuditPairs -ne 0 -or !$proof.originalToneOnly -or !$proof.currentSamplingMap -or !$proof.GPUConstantSnapshot -or !$proof.lazyToneEnabled -or !$proof.postRenderingPolicyChanged){throw 'Render-only proof incomplete.'}
foreach($entry in $proof.files){if((Get-FileHash -LiteralPath (Join-Path $workspace $entry.path)).Hash.ToLowerInvariant() -ne $entry.sha256){throw ('Validated file changed: '+$entry.path)}}
foreach($entry in $proof.externalFiles){if((Get-FileHash -LiteralPath $entry.path).Hash.ToLowerInvariant() -ne $entry.sha256){throw ('Engine file changed: '+$entry.path)}}
if($prior.game -ne 'C:/SteamLibrary2/steamapps/common/SkyrimVR'){throw 'Unexpected game directory.'}
if(Get-ChildItem -LiteralPath $prior.game -Filter '*.request'){throw 'Another diagnostic is installed.'}
$shaders=Get-Content -LiteralPath (Join-Path $artifact 'installed-shader-integrity-before.json') -Raw | ConvertFrom-Json
if($shaders.shadersCompared -ne 150){throw 'Installed shader proof incomplete.'}
foreach($entry in $shaders.files){if((Get-FileHash -LiteralPath $entry.path).Hash.ToLowerInvariant() -ne $entry.sha256){throw 'Installed shader changed.'}}
foreach($file in $prior.files){
    if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Baseline changed: '+$file.path)}
    $backup=Join-Path $artifact $file.backup
    if(!(Test-Path -LiteralPath $backup)){Copy-Item -LiteralPath $file.path -Destination $backup}
    if((Get-FileHash -LiteralPath $backup).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rollback backup changed.'}
    $file.deployedSha256=(Get-FileHash -LiteralPath (Join-Path $artifact $file.source)).Hash.ToLowerInvariant()
}
$settings=Get-Content -LiteralPath (Join-Path $artifact 'render-only-settings.json') -Raw | ConvertFrom-Json
$record=[pscustomobject][ordered]@{
    version='V124-lazy-post';deployedAt=(Get-Date).ToString('o');game=$prior.game;artifact=$artifact
    files=$prior.files;testSettings=$settings.testSettings;fullConfiguredResolution=$true
    markers=@('FinishedEyeWorld.request','FinishedEyeMonoPlayer.request','FinishedEyeMonoDepth.request','FinishedEyeEngine.request','FinishedEyePost.request','FinishedEyeTiming.request','FinishedEyeRenderOnly.request','FinishedEyeLazyPost.request')
    markerText="V124 demand-driven original tone mapping; full native grid; native/blank/solid/solid/blank/native 512 pairs each; first120 samples per block excluded; no warp or image readback`n"
    balancedPhases=6;blockPairs=512;settleSamples=120;warpGeneration=$false;sourceCanvasEnabled=$false;sourceInputsEnabled=$false;playerSO=$false
    blankPartner='initialized black 1x1 subimage';solidPartner='full native XR image gray clear'
    realEyeNativeGridUnchanged=$true;gpuBoundary='player_view_entry_to_second_XR_image_queued'
    timingIncludesQueueIdle=$true;timingIncludesPrePlayerWork=$false;appGPUBusyTime=$false
    wholeSingleEyePipelineComplete=$false;toneExposureBloomRetained=$false;exposureBloomRetained=$true;originalToneOnly=$true;currentSamplingMap=$true;GPUConstantSnapshot=$true
    postAuditPairs=0;instrumentedPairsExcluded=$true;postRenderingPolicyChanged=$true;savingsCapEstablished=$false
    postBoundary='world_return_to_first_submit_or_player_return';nestedCostsExclusive=$true
    inventoryCoverage='Immediate draw, dispatch and transfer calls; original bound shader/resource identities and potential reads. No constant value/pixel-read proof or command-list contents.'
    scope='Rendering-only original-tone dependency crop. Retain the exact tone PS and original source inputs/geometry, snapshot only its read constant bytes on GPU, use final copy current parameters and conservative bilinear footprint after strict consumer validation. Intervening operations or unsupported consumers flush the full original draw. Other world/depth/deferred/selected-final policies and full native grid/FOV unchanged. No warp or image readback. No savings-cap or full-pipeline claim. Menus restore native rendering.'
    parserEvidence=Join-Path $artifact ('parser-predeploy-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
}
$prepared=Join-Path $artifact 'deployment-prepared.json'
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $prepared -Encoding utf8
python (Join-Path $PSScriptRoot 'smoke_afw_config.py') (Join-Path $artifact 'openvr_api.dll') (Join-Path $artifact 'opencomposite-test.ini') $prepared $record.parserEvidence --dependency-directory $record.game --binding-runner (Join-Path $workspace 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OCUAFWBindingReadinessSmoke.exe') --binding-ready 1
if($LASTEXITCODE -ne 0){throw 'Full-resolution renderer configuration smoke failed.'}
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
@{version=$record.version;verified=$true;verifiedAt=(Get-Date).ToString('o');files=$record.files;markers=$record.markers;fullConfiguredResolution=$true;captureReadback=$false;warpGeneration=$false} |
    ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'installed-verification.json') -Encoding utf8
@{version=$record.version;deployedAt=$record.deployedAt;supersampleRatio='1.0';markers=$record.markers;captureReadback=$false;phasePairs=512} | ConvertTo-Json -Depth 3
