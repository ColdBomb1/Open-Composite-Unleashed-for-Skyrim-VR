param([Parameter(Mandatory=$true)][string]$OutputDirectory)
$ErrorActionPreference='Stop'
if(Test-Path -LiteralPath $OutputDirectory){throw 'Choose a new fixture directory'}
$root=New-Item -ItemType Directory -Path $OutputDirectory
$game=New-Item -ItemType Directory -Path (Join-Path $root 'game')
$stage=New-Item -ItemType Directory -Path (Join-Path $root 'stage')
$enc=[Text.UTF8Encoding]::new($false)
$base="dlssOutputMotionSkyExtension=true`r`ndlssOutputResolutionMotion=true`r`ndlssEnabled=true`r`ndlssModel=K`r`ndlssPreset=1`r`nfsrEnabled=false`r`nafwEnabled=false`r`naswEnabled=false`r`ndlssJitterScale=1.0`r`nmipBiasEnabled=true`r`n[Controller]`r`nvalue=untouched`r`n"
$profiles=@{}
foreach($mode in @('Control','Middle','Candidate')){
    $radius=switch($mode){'Control'{4} 'Middle'{8} default{12}}
    $text=if($mode -eq 'Control'){$base}else{"dlssOutputMotionSkyRadius=$radius`r`n$base"}
    $name=$mode+'.ini';$path=Join-Path $root $name
    [IO.File]::WriteAllText($path,$text,$enc)
    $profiles[$mode]=@{radius=$radius;path=$name;sha256=(Get-FileHash -LiteralPath $path).Hash}
}
$ini=Join-Path $game 'opencomposite.ini';$dll=Join-Path $game 'openvr_api.dll'
[IO.File]::WriteAllText($ini,$base,$enc);[IO.File]::WriteAllBytes($dll,[byte[]]@(1,2,3))
New-Item -ItemType HardLink -Path (Join-Path $stage 'opencomposite.ini') -Target $ini | Out-Null
New-Item -ItemType HardLink -Path (Join-Path $stage 'openvr_api.dll') -Target $dll | Out-Null
$runtimeHash=(Get-FileHash -LiteralPath $dll).Hash
@{gameDirectory=$game.FullName;stagingDirectory=$stage.FullName;runtimeSha256=$runtimeHash;profiles=$profiles} |
    ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $root 'wide-sky-deployment.json') -Encoding utf8
@{gameDirectory=$game.FullName;stagingDirectory=$stage.FullName;candidateSha256=$runtimeHash;
    roiCaptureDiagnostic=$true;outputMotionDiagnostic=$true;outputMotionSkyExtensionDiagnostic=$true} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $root 'deployment.json') -Encoding utf8
[IO.File]::WriteAllText((Join-Path $root 'Test-Profile.ps1'),'exit 0',$enc)
foreach($name in @('Select-WideSkyMotion.ps1','Capture-Current-DLSS.ps1')){Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) -Destination (Join-Path $root $name)}
function Select-Test([string]$Mode,[bool]$Check,[bool]$Pass){
    $params=@('-NoProfile','-ExecutionPolicy','Bypass','-File',(Join-Path $root 'Select-WideSkyMotion.ps1'),'-Mode',$Mode)
    if($Check){$params+='-CheckOnly'}
    $log=Join-Path $root ('selector-'+[guid]::NewGuid().ToString('N')+'.log')
    $old=$ErrorActionPreference
    try{$ErrorActionPreference='Continue'; & powershell.exe @params *> $log;$code=$LASTEXITCODE}finally{$ErrorActionPreference=$old}
    if(($code -eq 0) -ne $Pass){throw "Unexpected selector status; see $log"}
}
Select-Test Candidate $true $true
if([IO.File]::ReadAllText($ini) -cne $base){throw 'CheckOnly wrote settings'}
foreach($mode in @('Candidate','Middle','Control','Candidate')){
    Select-Test $mode $false $true
    foreach($path in @($ini,(Join-Path $stage 'opencomposite.ini'))){if((Get-FileHash -LiteralPath $path).Hash -ne $profiles[$mode].sha256){throw 'Wrong profile contents'}}
}
# A write through the game path must remain visible through the staging link.
[IO.File]::AppendAllText($ini,'; unrelated edit',$enc)
if([IO.File]::ReadAllText((Join-Path $stage 'opencomposite.ini')) -cne [IO.File]::ReadAllText($ini)){throw 'Hardlink was broken'}
$edited=(Get-FileHash -LiteralPath $ini).Hash
Select-Test Control $false $false
if((Get-FileHash -LiteralPath $ini).Hash -ne $edited){throw 'Unrelated-edit guard wrote settings'}
[IO.File]::WriteAllBytes($ini,[IO.File]::ReadAllBytes((Join-Path $root 'Candidate.ini')))
[IO.File]::WriteAllBytes($dll,[byte[]]@(9))
Select-Test Control $false $false
[IO.File]::WriteAllBytes($dll,[byte[]]@(1,2,3))
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Capture-Current-DLSS.ps1') -TreeMotionRegion -FrameCount 64 -WarmupSeconds 20
if($LASTEXITCODE -ne 0){throw 'Capture helper failed'}
$capture=Get-Content -LiteralPath (Join-Path $root 'current-settings-capture.json') -Raw | ConvertFrom-Json
if($capture.outputMotionSkyRadius -ne 12 -or $capture.request -ne '64 20 roi 900 400 800 1000 440 400 800 1000'){throw 'Capture provenance/coordinates wrong'}
Select-Test Control $false $false
if((Get-FileHash -LiteralPath $ini).Hash -ne $profiles.Candidate.sha256){throw 'Capture guard wrote settings'}
Write-Host 'Wide-sky profiles: byte-exact control, single-key candidates, hardlinks, no-op check, mismatch guards and capture provenance passed.'
