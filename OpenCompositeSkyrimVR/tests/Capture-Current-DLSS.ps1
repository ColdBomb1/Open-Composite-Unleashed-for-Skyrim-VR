param([string]$KitDirectory = '',[switch]$BranchRegion,[switch]$NpcRegion,[switch]$NpcFullFrame,[switch]$TreeMotionRegion,
    [ValidateRange(8,64)][int]$FrameCount=32,[ValidateRange(0,60)][int]$WarmupSeconds=15)
$ErrorActionPreference = 'Stop'
if([string]::IsNullOrWhiteSpace($KitDirectory)) { $KitDirectory=$PSScriptRoot }
$receipt = Get-Content -LiteralPath (Join-Path $KitDirectory 'deployment.json') -Raw | ConvertFrom-Json
$game = $receipt.gameDirectory
if(([int][bool]$BranchRegion+[int][bool]$NpcRegion+[int][bool]$NpcFullFrame+[int][bool]$TreeMotionRegion) -gt 1) { throw 'Choose one capture mode.' }
$regionCapture=$BranchRegion -or $NpcRegion -or $TreeMotionRegion
if($regionCapture -and -not $receipt.roiCaptureDiagnostic) { throw 'This runtime has no verified ROI capture support.' }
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
if($values['dlssOutputResolutionMotion'] -eq 'true' -and -not $receipt.outputMotionDiagnostic) {
    throw 'This runtime does not advertise output-resolution motion capture support.'
}
if($values['dlssOutputMotionSkyExtension'] -eq 'true' -and -not $receipt.outputMotionSkyExtensionDiagnostic) {
    throw 'This runtime does not advertise the sky-only output-motion extension.'
}
if($regionCapture -and $values['dlssPreset'] -ne '1') { throw 'These regions were selected for the Balanced test; keep that preset.' }
if(Test-Path -LiteralPath (Join-Path $game 'TemporalCapture.request')) { throw 'A capture is already armed; do not overwrite it.' }
# SaveRun only archives current settings/logs. Do not invoke a profile-switching
# mode: those intentionally select Quality and would invalidate a Balanced test.
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $KitDirectory 'Test-Profile.ps1') -Mode SaveRun
if ($LASTEXITCODE -ne 0) { throw 'Could not archive the current run.' }
if ((Get-FileHash -LiteralPath $ini).Hash -ne $before) { throw 'Settings changed while arming; try again after closing the configurator.' }
$utf8 = [Text.UTF8Encoding]::new($false)
# NPC regions center on the recent headset's measured straight-ahead projection:
# approximately (1296,881) left and (838,884) right in the 2114-square render grid.
# Include surrounding background; do not center on the square texture midpoint.
$requestText=if($BranchRegion){"$FrameCount $WarmupSeconds roi 500 250 650 950 100 250 650 950"}elseif($NpcRegion -or $TreeMotionRegion){"$FrameCount $WarmupSeconds roi 900 400 800 1000 440 400 800 1000"}else{"$FrameCount $WarmupSeconds"}
[IO.File]::WriteAllText((Join-Path $game 'TemporalCapture.request'),$requestText,$utf8)
[ordered]@{ armedAtUtc=[datetime]::UtcNow.ToString('o'); iniSha256=$before;
    model=$values['dlssModel']; preset=$values['dlssPreset']; settingsPreserved=$true; regionCapture=[bool]$regionCapture;
    outputResolutionMotion=($values['dlssOutputResolutionMotion'] -eq 'true');
    outputMotionSkyExtension=($values['dlssOutputMotionSkyExtension'] -eq 'true');
    outputMotionSkyRadius=$(if($values.ContainsKey('dlssOutputMotionSkyRadius')){[int]$values['dlssOutputMotionSkyRadius']}else{4});
    requestedFrames=$FrameCount;
    warmupSeconds=$WarmupSeconds;
    regionKind=$(if($TreeMotionRegion){'tree-motion'}elseif($NpcRegion){'npc'}elseif($NpcFullFrame){'npc-full'}elseif($BranchRegion){'branch'}else{'full'}); request=$requestText } |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $KitDirectory 'current-settings-capture.json') -Encoding UTF8
Write-Host "Capture armed: DLSS K, preset $($values['dlssPreset']). Existing INI preserved exactly; AFW/ASW off."
$watchUntil=$WarmupSeconds+10
if($TreeMotionRegion) {
    Write-Host "Jump capture: $FrameCount stereo frames, centered on your headset's forward view."
    Write-Host 'Aim at thin branch tips against sky near the CENTER of your view, not the whole tree.'
    Write-Host "After loading, jump repeatedly from about $([Math]::Max(0,$WarmupSeconds-10)) to $watchUntil seconds into gameplay. Keep your head direction steady while jumping."
    Write-Host 'This run is vertical motion only; do not strafe or open the console/menu during the burst.'
    Write-Host 'Saves cropped color, depth, native/resolved motion and DLSS output together. Saving can hitch; do not stop jumping at the first hitch.'
    Write-Host 'No Toolkit screenshots are needed during this burst. Exit after the saving pause completes.'
} elseif($NpcFullFrame) {
    Write-Host 'Full-frame NPC capture: stand still facing a moving medium/distant NPC with visible halo, against detailed ground or a wall.'
    Write-Host "Keep the NPC visible and menus/console closed for about $watchUntil seconds after gameplay begins."
    Write-Host 'Saves complete Native-* frames for SDK replay; frame count is limited by the capture memory budget.'
} elseif($NpcRegion) {
    Write-Host "NPC-region capture: $FrameCount stereo frames. Stand still facing a walking medium/distant NPC. Keep the whole NPC and recently uncovered ground near the center of your headset view."
    Write-Host 'Choose an unobstructed body and visible feet, not an NPC hidden behind a wall. Include the trailing wake and, if possible, the shadow as a comparison.'
    Write-Host "Keep menus/console closed and watch from 5 to $watchUntil seconds into gameplay; let the NPC move sideways through your view."
    Write-Host 'Saves NativeROI-*; input/output crops preserve pixels and full-frame coordinates. This is not a full-frame SDK replay capture.'
} elseif($BranchRegion) {
    Write-Host "Tree-region capture: use the same snow tree and viewpoint. Keep it in view and strafe slowly from 5 to $watchUntil seconds into gameplay."
    Write-Host 'Saves NativeROI-* with explicit crop coordinates. This is not a full-frame SDK replay capture; timing overhead must still be measured.'
} else { Write-Host 'Launch normally. Face the wall edge; from about 10 seconds into gameplay, strafe steadily with your head still for 10 seconds.' }
Write-Host "The short burst starts after $WarmupSeconds seconds of eligible gameplay. Saving may pause the game. Exit afterward so the captured sequence and logs can be inspected."
