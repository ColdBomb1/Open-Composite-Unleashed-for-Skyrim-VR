param(
    [Parameter(Mandatory=$true)]
    [ValidateSet('Baseline','LowJitter','NoMipBias','CameraOnly','MotionDilation','LegacyInputs','LegacyRasterJitter','LegacyMotionJitterRemoval','ModernMotion','ModernNoDilation','ModernFullJitter','ModernMipBias','NpcNoDilation','SkyMotionExtension')][string]$Mode,
    [string]$KitDirectory = '',
    [switch]$CheckOnly
)
$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($KitDirectory)) { $KitDirectory = $PSScriptRoot }
$receipt = Get-Content -LiteralPath (Join-Path $KitDirectory 'deployment.json') -Raw | ConvertFrom-Json
$reference = Join-Path $KitDirectory 'bush-comparison-20261024/changed-baseline.ini'
$referenceHash = '4B02FAD743154BF06DEDD2FF3CFDFC39E6FCA9D3CFF903FB70B215F13B6DF6B8'
if ((Get-FileHash -LiteralPath $reference -Algorithm SHA256).Hash -ne $referenceHash) {
    throw 'The recorded bush-comparison baseline has changed.'
}
$targets = @((Join-Path $receipt.gameDirectory 'opencomposite.ini'),
             (Join-Path $receipt.stagingDirectory 'opencomposite.ini'))
foreach ($folder in @($receipt.gameDirectory,$receipt.stagingDirectory)) {
    if ((Get-FileHash -LiteralPath (Join-Path $folder 'openvr_api.dll')).Hash -ne $receipt.candidateSha256) {
        throw 'This diagnostic requires the changed temporal build. No settings were written.'
    }
}
$bytes = [IO.File]::ReadAllBytes($reference)
$text = [Text.Encoding]::UTF8.GetString($bytes)
$change = 'Exact changed-build baseline'
if ($Mode -in @('LegacyInputs','LegacyRasterJitter','LegacyMotionJitterRemoval','ModernMotion','ModernNoDilation','ModernFullJitter','ModernMipBias','NpcNoDilation','SkyMotionExtension')) {
    if (-not $receipt.PSObject.Properties['legacyInputDiagnostic']) {
        throw 'This deployment has no verified legacy-input diagnostic.'
    }
    # Restore the original deployment's sampling amplitude/mip setting alongside
    # its motion/jitter/menu-reset conventions. Model and resolution stay fixed.
    foreach ($entry in @(@('dlssJitterScale','0.40'),@('mipBiasEnabled','false'))) {
        $pattern='(?m)^'+$entry[0]+'=[^\r\n]*'
        if([regex]::Matches($text,$pattern).Count -ne 1){throw 'Ambiguous baseline key'}
        $text=[regex]::Replace($text,$pattern,($entry[0]+'='+$entry[1]))
    }
    $text=[regex]::Replace($text,'(?m)^dlssJitterScale=[^\r\n]*',('$0'+"`r`ndlssLegacyInputDiagnostic=true`r`nfsr3LocoInjection=false"))
    if($Mode -in @('LegacyRasterJitter','LegacyMotionJitterRemoval','ModernMotion','ModernNoDilation','ModernFullJitter','ModernMipBias','NpcNoDilation','SkyMotionExtension')) {
        if(-not $receipt.PSObject.Properties['legacySdkJitterDiagnostic']) {
            throw 'This deployment has no verified SDK-jitter isolation diagnostic.'
        }
        $text=$text.Replace('dlssLegacyInputDiagnostic=true',"dlssLegacyInputDiagnostic=true`r`ndlssLegacySdkJitter=false")
    }
    if($Mode -in @('LegacyMotionJitterRemoval','ModernMotion','ModernNoDilation','ModernFullJitter','ModernMipBias','NpcNoDilation','SkyMotionExtension')) {
        if(-not $receipt.PSObject.Properties['legacyMotionJitterDiagnostic']) { throw 'This deployment has no motion-jitter isolation diagnostic.' }
        $text=$text.Replace('dlssLegacySdkJitter=false',"dlssLegacySdkJitter=false`r`ndlssLegacyRemoveMotionJitter=true")
    }
    if($Mode -in @('ModernMotion','ModernNoDilation','ModernFullJitter','ModernMipBias','NpcNoDilation','SkyMotionExtension')) {
        if(-not $receipt.PSObject.Properties['motionDilationDiagnostic']) { throw 'This deployment has no modern-path dilation support.' }
        # The legacy path always dilates; explicitly enable the same pass on the
        # modern path. Keep the now-proven sampling settings and both corrections.
        $text=$text.Replace('dlssLegacyInputDiagnostic=true',"dlssLegacyInputDiagnostic=false`r`ndlssMotionDilation=true")
    }
    if($Mode -in @('ModernNoDilation','NpcNoDilation')) {
        $text=$text.Replace('dlssMotionDilation=true','dlssMotionDilation=false')
    }
    if($Mode -in @('ModernFullJitter','ModernMipBias','NpcNoDilation','SkyMotionExtension')) {
        $text=$text.Replace('dlssJitterScale=0.40','dlssJitterScale=1.00')
    }
    if($Mode -in @('ModernMipBias','NpcNoDilation','SkyMotionExtension')) {
        $text=$text.Replace('mipBiasEnabled=false','mipBiasEnabled=true')
    }
    if($Mode -eq 'SkyMotionExtension') {
        if(-not $receipt.skyMotionExtensionDiagnostic) { throw 'This deployment has no verified sky-motion diagnostic.' }
        $text=$text.Replace('dlssMotionDilation=true',"dlssMotionDilation=true`r`ndlssSkyMotionExtension=true")
    }
    $bytes=[Text.UTF8Encoding]::new($false).GetBytes($text)
    $change='Former DLSS motion/jitter/menu-reset conventions; jitter 0.4 and mip bias off; native stereo only'
    if($Mode -eq 'LegacyRasterJitter') { $change='Same clearer LegacyInputs profile; ONLY SDK jitter coordinates use measured raster displacement' }
    if($Mode -eq 'LegacyMotionJitterRemoval') { $change='Same clear LegacyRasterJitter profile; ONLY subtract projection jitter displacement from selected motion vectors' }
    if($Mode -eq 'ModernMotion') { $change='Modern motion and history policy; retain jitter 0.4, mip bias off, both jitter corrections and 5x5 dilation' }
    if($Mode -in @('ModernNoDilation','NpcNoDilation')) { $change='Same confirmed-clear ModernMotion profile; ONLY disable 5x5 motion dilation' }
    if($Mode -eq 'ModernFullJitter') { $change='Same confirmed-clear ModernMotion profile; ONLY increase jitter amplitude from 0.4 to 1.0' }
    if($Mode -eq 'ModernMipBias') { $change='Same confirmed-clear ModernFullJitter profile; ONLY enable automatic mip bias' }
    if($Mode -eq 'NpcNoDilation') { $change='NPC diagnostic: ModernMipBias with ONLY 5x5 motion dilation disabled; sky extension off in both comparison profiles' }
    if($Mode -eq 'SkyMotionExtension') { $change='Same ModernMipBias profile; ONLY extend motion to sky pixels without 5x5 foreground support, up to radius 4' }
} elseif ($Mode -eq 'MotionDilation') {
    if (-not $receipt.PSObject.Properties['motionDilationDiagnostic']) {
        throw 'This deployment has no verified motion-dilation diagnostic.'
    }
    $pattern = '(?m)^dlssJitterScale=[^\r\n]*'
    if ([regex]::Matches($text,$pattern).Count -ne 1) { throw 'Ambiguous baseline insertion point.' }
    $text = [regex]::Replace($text,$pattern,('$0' + "`r`ndlssMotionDilation=true"))
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes($text)
    $change = 'dlssMotionDilation=true; all other settings restored from the changed-build baseline'
} elseif ($Mode -ne 'Baseline') {
    $key = switch ($Mode) { 'LowJitter' { 'dlssJitterScale' } 'NoMipBias' { 'mipBiasEnabled' } 'CameraOnly' { 'actorMV' } }
    $value = if ($Mode -eq 'LowJitter') { '0.40' } else { 'false' }
    $pattern = '(?m)^' + [regex]::Escape($key) + '=[^\r\n]*'
    if ([regex]::Matches($text,$pattern).Count -ne 1) { throw "Ambiguous baseline key: $key" }
    $text = [regex]::Replace($text,$pattern,($key + '=' + $value))
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes($text)
    $change = "$key=$value; all other settings restored from the changed-build baseline"
}
$hashTool = [Security.Cryptography.SHA256]::Create()
try { $expectedHash = [BitConverter]::ToString($hashTool.ComputeHash($bytes)).Replace('-','') }
finally { $hashTool.Dispose() }
if ($CheckOnly) { Write-Output "$Mode : $change; INI SHA256=$expectedHash"; exit 0 }
if ((Get-Process SkyrimVR -ErrorAction SilentlyContinue) -or
    (Get-Process | Where-Object { $_.ProcessName -match 'Configurator' })) {
    throw 'Close Skyrim VR and the configurator before changing the diagnostic profile.'
}
if (Test-Path -LiteralPath (Join-Path $receipt.gameDirectory 'TemporalCapture.request')) {
    throw 'A capture is already armed. Complete it before switching this diagnostic profile.'
}
# Preserve the most recent run before replacing either hard-linked INI path.
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $KitDirectory 'Test-Profile.ps1') -Mode SaveRun
if ($LASTEXITCODE -ne 0) { throw 'Could not archive the current run.' }
foreach ($target in $targets) { [IO.File]::WriteAllBytes($target,$bytes) }
foreach ($target in $targets) {
    if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $expectedHash) {
        throw "Diagnostic INI verification failed: $target"
    }
}
[ordered]@{mode=('BushProbe-' + $Mode); configuredAtUtc=[datetime]::UtcNow.ToString('o');
    change=$change; iniSha256=$expectedHash; sourceIniSha256=$referenceHash;
    dlssModel='K'; dlssPreset=1; afwEnabled=$false; aswEnabled=$false} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $KitDirectory 'active-profile.json') -Encoding UTF8
Write-Output "Applied $Mode : $change"
if($Mode -eq 'NpcNoDilation') {
    Write-Output 'DLSS K/Balanced, actor motion on, full jitter and automatic mip bias. Watch walking NPC silhouettes near and far, first standing still and then strafing.'
} else {
    Write-Output 'DLSS K/Balanced, same changed DLL, AFW/ASW off. Launch normally and compare the same bush while strafing.'
}
if ($Mode -eq 'CameraOnly') {
    Write-Output 'CameraOnly ignores independent object motion, including NPCs and wind deformation. Use only to isolate this bush regression.'
}
if ($Mode -eq 'NpcNoDilation') {
    Write-Output 'Diagnostic only: foliage may regress. Close the game and run NPC-Test-Dilation-On.cmd for the matched 5x5 control; both profiles leave sky extension off.'
} elseif ($Mode -eq 'SkyMotionExtension') {
    Write-Output 'Diagnostic only. Close the game and run Bush-Test-ModernMipBias.cmd to disable the extension with the same detail settings.'
} elseif ($Mode -eq 'ModernMipBias') {
    Write-Output 'Close the game and run Bush-Test-ModernFullJitter.cmd to restore the latest confirmed-clear profile.'
} elseif ($Mode -eq 'ModernFullJitter') {
    Write-Output 'Restored the confirmed-clear full-jitter profile. Compare during normal gameplay with menus closed.'
} elseif ($Mode -eq 'ModernNoDilation') {
    Write-Output 'Close the game and run Bush-Test-ModernMotion.cmd to restore the last confirmed-clear profile.'
} elseif ($Mode -eq 'ModernMotion') {
    Write-Output 'Restored the confirmed-clear modern profile. Compare during normal gameplay with menus closed.'
} elseif ($Mode -eq 'LegacyMotionJitterRemoval') {
    Write-Output 'This is a diagnostic, not an accepted fix. Close the game and run Bush-Test-LegacyRasterJitter.cmd to return to the confirmed-clearer profile.'
} else {
    Write-Output 'This is a diagnostic, not an accepted fix. Close the game and run Bush-Test-Baseline.cmd to return to the changed baseline.'
}
