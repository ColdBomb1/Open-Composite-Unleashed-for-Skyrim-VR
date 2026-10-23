$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before archiving/restoration.'}
$artifact=Join-Path $PSScriptRoot 'artifacts/v125-single-eye-domain'
$record=Get-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Raw | ConvertFrom-Json
if([IO.Path]::GetFullPath($record.game) -ne [IO.Path]::GetFullPath('C:/SteamLibrary2/steamapps/common/SkyrimVR') -or [IO.Path]::GetFullPath($record.pluginPath) -ne [IO.Path]::GetFullPath('C:/SteamLibrary2/steamapps/common/SkyrimVR/Data/SKSE/Plugins/AFWTargetDomainAudit.dll') -or [IO.Path]::GetFullPath($record.iniPath) -ne [IO.Path]::GetFullPath('C:/SteamLibrary2/steamapps/common/SkyrimVR/opencomposite.ini') -or [IO.Path]::GetFullPath($record.markerPath) -ne [IO.Path]::GetFullPath('C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWTargetDomainAudit.request')){throw 'Unexpected restoration paths.'}
$run=Join-Path $artifact ('run-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
New-Item -ItemType Directory -Path $run | Out-Null
Copy-Item -LiteralPath (Join-Path $artifact 'deployment.json') -Destination (Join-Path $run 'deployment.json')
if(Test-Path -LiteralPath $record.logPath){Copy-Item -LiteralPath $record.logPath -Destination (Join-Path $run 'AFWTargetDomainAudit.log')}
# Archive first, then restore even when the observation report is incomplete.
if((Get-FileHash -LiteralPath (Join-Path $artifact 'opencomposite-before.ini')).Hash.ToLowerInvariant() -ne $record.iniBeforeSha256){throw 'Rollback INI changed.'}
if((Get-FileHash -LiteralPath $record.iniPath).Hash.ToLowerInvariant() -ne $record.iniTestSha256){throw 'User changed the active INI; reconcile before restoration.'}
if((Get-FileHash -LiteralPath $record.pluginPath).Hash.ToLowerInvariant() -ne $record.pluginSha256){throw 'Audit plugin changed; reconcile before removal.'}
Copy-Item -LiteralPath (Join-Path $artifact 'opencomposite-before.ini') -Destination $record.iniPath
Move-Item -LiteralPath $record.pluginPath -Destination (Join-Path $run 'AFWTargetDomainAudit.dll')
if(Test-Path -LiteralPath $record.markerPath){Move-Item -LiteralPath $record.markerPath -Destination (Join-Path $run 'AFWTargetDomainAudit-request.txt')}
foreach($file in $record.baselineFiles){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Restored baseline mismatch: '+$file.path)}}
@{verified=$true;restoredAt=(Get-Date).ToString('o');run=$run;baselineFiles=$record.baselineFiles;exactPriorINI=$true;auditPluginRemoved=$true} |
    ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'restoration-latest.json') -Encoding utf8
if(Test-Path -LiteralPath (Join-Path $run 'AFWTargetDomainAudit.log')){
    python (Join-Path $PSScriptRoot 'afw_target_domain_report.py') (Join-Path $run 'AFWTargetDomainAudit.log') (Join-Path $run 'target-domain-report.json')
    if($LASTEXITCODE -ne 0){Write-Warning 'Observation report incomplete; exact baseline was restored.'}
}
@{restored=$true;run=$run;exactPriorINI=$true;backendAndInputUnchanged=$true} | ConvertTo-Json
