param([Parameter(Mandatory=$true)][string]$OutputDirectory)
$ErrorActionPreference='Stop'
if(Test-Path -LiteralPath $OutputDirectory){throw 'Choose a new fixture directory.'}
$root=New-Item -ItemType Directory -Path $OutputDirectory
$game=New-Item -ItemType Directory -Path (Join-Path $root 'game')
$stage=New-Item -ItemType Directory -Path (Join-Path $root 'stage')
$ini="; Preserved settings`r`ndlssEnabled=true`r`nfsrEnabled=false`r`nafwEnabled=false`r`naswEnabled=false`r`ndlssModel=K`r`ndlssPreset=1`r`ndlssJitterScale=1.00`r`nmipBiasEnabled=true`r`n[Controller]`r`nvalue=unchanged`r`n"
$enc=[Text.UTF8Encoding]::new($false)
$baseline=Join-Path $root 'baseline.ini';[IO.File]::WriteAllText($baseline,$ini,$enc)
$hash=(Get-FileHash -LiteralPath $baseline).Hash
foreach($folder in @($game,$stage)){
    [IO.File]::WriteAllText((Join-Path $folder 'opencomposite.ini'),$ini,$enc)
    [IO.File]::WriteAllBytes((Join-Path $folder 'openvr_api.dll'),[byte[]]@(1,2,3))
}
$dllHash=(Get-FileHash -LiteralPath (Join-Path $game 'openvr_api.dll')).Hash
[ordered]@{gameDirectory=$game.FullName;stagingDirectory=$stage.FullName;candidateSha256=$dllHash;
    outputMotionDiagnostic=$true;outputMotionSkyExtensionDiagnostic=$true;npcOutputMotionBaseline=@{path='baseline.ini';sha256=$hash}} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $root 'deployment.json') -Encoding utf8
[IO.File]::WriteAllText((Join-Path $root 'Test-Profile.ps1'),'exit 0',$enc)
$selector=Join-Path $root 'Select-NpcMotionProbe.ps1'
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Select-NpcMotionProbe.ps1') -Destination $selector
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Capture-Current-DLSS.ps1') -Destination (Join-Path $root 'Capture-Current-DLSS.ps1')
function Run-Selector([string]$Mode,[bool]$Check,[bool]$ShouldPass){
    $params=@('-NoProfile','-ExecutionPolicy','Bypass','-File',$selector,'-Mode',$Mode)
    if($Check){$params+='-CheckOnly'}
    $log=Join-Path $root ('selector-'+[guid]::NewGuid().ToString('N')+'.log')
    $previousPreference=$ErrorActionPreference
    try {$ErrorActionPreference='Continue'; & powershell.exe @params *> $log; $code=$LASTEXITCODE}
    finally {$ErrorActionPreference=$previousPreference}
    if(($code -eq 0) -ne $ShouldPass){throw "Unexpected selector result; see $log"}
}
Run-Selector Candidate $true $true
if((Get-FileHash -LiteralPath (Join-Path $game 'opencomposite.ini')).Hash -ne $hash){throw 'CheckOnly changed INI'}
Run-Selector Candidate $false $true
foreach($folder in @($game,$stage)){
    if([IO.File]::ReadAllText((Join-Path $folder 'opencomposite.ini')) -ne "dlssOutputResolutionMotion=true`r`n$ini"){
        throw 'Candidate modified unrelated configuration'}
}
Run-Selector Sky $true $true
Run-Selector Sky $false $true
foreach($folder in @($game,$stage)){
    if([IO.File]::ReadAllText((Join-Path $folder 'opencomposite.ini')) -ne "dlssOutputMotionSkyExtension=true`r`ndlssOutputResolutionMotion=true`r`n$ini"){
        throw 'Sky candidate modified unrelated settings'}
}
Run-Selector Candidate $false $true
foreach($folder in @($game,$stage)){
    if([IO.File]::ReadAllText((Join-Path $folder 'opencomposite.ini')) -ne "dlssOutputResolutionMotion=true`r`n$ini"){
        throw 'Sky control did not restore tight candidate exactly'}
}
Run-Selector Control $false $true
foreach($folder in @($game,$stage)){if((Get-FileHash -LiteralPath (Join-Path $folder 'opencomposite.ini')).Hash -ne $hash){throw 'Control not byte-exact'}}
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Capture-Current-DLSS.ps1') -NpcFullFrame
if($LASTEXITCODE -ne 0){throw 'NPC full capture helper failed'}
if([IO.File]::ReadAllText((Join-Path $game 'TemporalCapture.request')) -ne '32 15'){throw 'NPC full capture request wrong'}
Run-Selector Candidate $false $false
if((Get-FileHash -LiteralPath (Join-Path $game 'opencomposite.ini')).Hash -ne $hash){throw 'Pending capture guard changed INI'}
# A fresh fixture checks the longer ROI request without deleting the full burst.
$wakeGame=New-Item -ItemType Directory -Path (Join-Path $root 'wake-game')
[IO.File]::WriteAllBytes((Join-Path $wakeGame 'openvr_api.dll'),[byte[]]@(1,2,3))
$wakeIni="dlssOutputMotionSkyExtension=true`r`ndlssOutputResolutionMotion=true`r`n$ini"
[IO.File]::WriteAllText((Join-Path $wakeGame 'opencomposite.ini'),$wakeIni,$enc)
$wakeReceipt=Get-Content -LiteralPath (Join-Path $root 'deployment.json') -Raw | ConvertFrom-Json
$wakeReceipt.gameDirectory=$wakeGame.FullName
$wakeReceipt | Add-Member -NotePropertyName roiCaptureDiagnostic -NotePropertyValue $true -Force
$wakeReceipt | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $root 'deployment.json') -Encoding utf8
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Capture-Current-DLSS.ps1') -NpcRegion -FrameCount 64
if($LASTEXITCODE -ne 0){throw 'NPC wake capture helper failed'}
if([IO.File]::ReadAllText((Join-Path $wakeGame 'TemporalCapture.request')) -ne '64 15 roi 900 400 800 1000 440 400 800 1000'){throw 'NPC wake request wrong'}
if([IO.File]::ReadAllText((Join-Path $wakeGame 'opencomposite.ini')) -ne $wakeIni){throw 'NPC wake capture changed confirmed sky configuration'}
$captureRecord=Get-Content -LiteralPath (Join-Path $root 'current-settings-capture.json') -Raw | ConvertFrom-Json
if($captureRecord.requestedFrames -ne 64 -or -not $captureRecord.outputMotionSkyExtension -or -not $captureRecord.regionCapture){throw 'NPC wake provenance incorrect'}
$lateGame=New-Item -ItemType Directory -Path (Join-Path $root 'late-game')
[IO.File]::WriteAllBytes((Join-Path $lateGame 'openvr_api.dll'),[byte[]]@(1,2,3))
[IO.File]::WriteAllText((Join-Path $lateGame 'opencomposite.ini'),$wakeIni,$enc)
$wakeReceipt.gameDirectory=$lateGame.FullName
$wakeReceipt | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $root 'deployment.json') -Encoding utf8
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Capture-Current-DLSS.ps1') -NpcRegion -FrameCount 64 -WarmupSeconds 30
if($LASTEXITCODE -ne 0){throw 'Delayed NPC wake helper failed'}
if([IO.File]::ReadAllText((Join-Path $lateGame 'TemporalCapture.request')) -ne '64 30 roi 900 400 800 1000 440 400 800 1000'){throw 'Delayed NPC wake request wrong'}
if([IO.File]::ReadAllText((Join-Path $lateGame 'opencomposite.ini')) -ne $wakeIni){throw 'Delayed wake changed configuration'}
$lateRecord=Get-Content -LiteralPath (Join-Path $root 'current-settings-capture.json') -Raw | ConvertFrom-Json
if($lateRecord.warmupSeconds -ne 30 -or $lateRecord.requestedFrames -ne 64){throw 'Delayed wake provenance incorrect'}
# Reuse the centered projection ROI for the independent vertical-tree test.
$treeGame=New-Item -ItemType Directory -Path (Join-Path $root 'tree-game')
[IO.File]::WriteAllBytes((Join-Path $treeGame 'openvr_api.dll'),[byte[]]@(1,2,3))
[IO.File]::WriteAllText((Join-Path $treeGame 'opencomposite.ini'),$wakeIni,$enc)
$wakeReceipt.gameDirectory=$treeGame.FullName
$wakeReceipt | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $root 'deployment.json') -Encoding utf8
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Capture-Current-DLSS.ps1') -TreeMotionRegion -FrameCount 64 -WarmupSeconds 20
if($LASTEXITCODE -ne 0){throw 'Jump capture helper failed'}
if([IO.File]::ReadAllText((Join-Path $treeGame 'TemporalCapture.request')) -ne '64 20 roi 900 400 800 1000 440 400 800 1000'){throw 'Jump capture request wrong'}
if([IO.File]::ReadAllText((Join-Path $treeGame 'opencomposite.ini')) -ne $wakeIni){throw 'Jump capture changed configuration'}
$treeRecord=Get-Content -LiteralPath (Join-Path $root 'current-settings-capture.json') -Raw | ConvertFrom-Json
if($treeRecord.regionKind -ne 'tree-motion' -or $treeRecord.warmupSeconds -ne 20 -or $treeRecord.requestedFrames -ne 64){throw 'Jump capture provenance incorrect'}
# No deletion needed: change gameDirectory to a fresh fixture to exercise the
# independent modified-settings guard without touching the pending request.
$game2=New-Item -ItemType Directory -Path (Join-Path $root 'changed-game')
[IO.File]::WriteAllBytes((Join-Path $game2 'openvr_api.dll'),[byte[]]@(1,2,3))
[IO.File]::WriteAllText((Join-Path $game2 'opencomposite.ini'),$ini+'userEdit=true',$enc)
$receipt=Get-Content -LiteralPath (Join-Path $root 'deployment.json') -Raw | ConvertFrom-Json
$receipt.gameDirectory=$game2.FullName;$receipt | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $root 'deployment.json') -Encoding utf8
Run-Selector Candidate $false $false
if([IO.File]::ReadAllText((Join-Path $game2 'opencomposite.ini')) -ne ($ini+'userEdit=true')){throw 'User edit overwritten'}
Write-Host 'PASS: three-mode selection, byte-exact control, full/default and 64-frame ROI captures, preserved sky configuration, pending-capture and unrelated-edit guards.'
