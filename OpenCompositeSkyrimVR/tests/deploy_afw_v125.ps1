$ErrorActionPreference='Stop'
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Close Skyrim before installing the allocation observer.'}
$workspace=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$artifact=Join-Path $PSScriptRoot 'artifacts/v125-single-eye-domain'
$proof=Get-Content -LiteralPath (Join-Path $artifact 'local-validation/validation-manifest.json') -Raw | ConvertFrom-Json
if(!$proof.passed -or !$proof.hardwareAndWARP -or !$proof.standaloneAuditPlugin -or $proof.allocationMutation -or $proof.compactShaderDeployment -or !$proof.backendAndInputUnchanged -or !$proof.fullConfiguredNativeGrid){throw 'Allocation audit proof incomplete.'}
if(Test-Path -LiteralPath (Join-Path $artifact 'deployment.json')){throw 'Preserve deployed receipt.'}
foreach($file in $proof.files){if((Get-FileHash -LiteralPath (Join-Path $workspace $file.path)).Hash.ToLowerInvariant() -ne $file.sha256){throw ('Validated file changed: '+$file.path)}}
foreach($file in $proof.externalFiles){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.sha256){throw 'Native executable identity changed.'}}
$game='C:/SteamLibrary2/steamapps/common/SkyrimVR'
if(Get-ChildItem -LiteralPath $game -Filter '*.request'){throw 'Another diagnostic is installed.'}
foreach($file in $proof.baselineFiles){if((Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw ('Baseline changed: '+$file.path)}}
$shader=Get-Content -LiteralPath (Join-Path $artifact 'compact-shaders/shader-domain-manifest.json') -Raw | ConvertFrom-Json
foreach($file in $shader.nativeFiles){if((Get-FileHash -LiteralPath (Join-Path (Join-Path $game 'Data/Shaders') $file.path)).Hash.ToLowerInvariant() -ne $file.sha256){throw 'Installed shader changed.'}}
$plugin=Join-Path $game 'Data/SKSE/Plugins/AFWTargetDomainAudit.dll'
if(Test-Path -LiteralPath $plugin){throw 'Audit plugin already exists; do not replace it.'}
$ini=Join-Path $game 'opencomposite.ini'
$marker=Join-Path $game 'AFWTargetDomainAudit.request'
$record=[pscustomobject][ordered]@{
    version='V125-single-eye-domain-audit';deployedAt=(Get-Date).ToString('o');game=$game;artifact=$artifact
    pluginPath=$plugin;pluginSha256=(Get-FileHash -LiteralPath (Join-Path $artifact 'AFWTargetDomainAudit.dll')).Hash.ToLowerInvariant()
    iniPath=$ini;iniBeforeSha256=(Get-FileHash -LiteralPath (Join-Path $artifact 'opencomposite-before.ini')).Hash.ToLowerInvariant()
    iniTestSha256=(Get-FileHash -LiteralPath (Join-Path $artifact 'opencomposite-test.ini')).Hash.ToLowerInvariant()
    markerPath=$marker;markerText="V125 read-only native color/depth target allocator observations; no shader or allocation changes`n"
    logPath='C:/Users/JLWel/Documents/My Games/Skyrim VR/SKSE/AFWTargetDomainAudit.log'
    baselineFiles=$proof.baselineFiles;nativeBothEyes=$true;fullConfiguredNativeGrid=$true;supersampleRatio='1.0'
    backendAndInputUnchanged=$true;compactShaderDeployment=$false;allocationMutation=$false;frameGPUReadback=$false;performanceComparison=$false
    scope='Native allocation identities/properties/actual descriptors and SKSE lifecycle only. New isolated audit plugin. Baseline Input/backend and installed shaders/cache untouched. AFW and DLSS off in temporary native configuration; restore the exact prior INI after archiving. No savings or complete single-eye pipeline claim.'
}
$record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'deployment-prepared.json') -Encoding utf8
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){throw 'Skyrim started during verification.'}
try{
    Copy-Item -LiteralPath (Join-Path $artifact 'AFWTargetDomainAudit.dll') -Destination $plugin
    Copy-Item -LiteralPath (Join-Path $artifact 'opencomposite-test.ini') -Destination $ini
    [IO.File]::WriteAllText($marker,$record.markerText)
    if((Get-FileHash -LiteralPath $plugin).Hash.ToLowerInvariant() -ne $record.pluginSha256 -or (Get-FileHash -LiteralPath $ini).Hash.ToLowerInvariant() -ne $record.iniTestSha256){throw 'Installed hash mismatch.'}
    foreach($file in $record.baselineFiles){if([IO.Path]::GetFullPath($file.path) -ne [IO.Path]::GetFullPath($ini) -and (Get-FileHash -LiteralPath $file.path).Hash.ToLowerInvariant() -ne $file.expected){throw 'Rendering binary changed.'}}
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $artifact 'deployment.json') -Encoding utf8
}catch{
    Copy-Item -LiteralPath (Join-Path $artifact 'opencomposite-before.ini') -Destination $ini
    if(Test-Path -LiteralPath $plugin){Move-Item -LiteralPath $plugin -Destination (Join-Path $artifact ('audit-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.dll'))}
    if(Test-Path -LiteralPath $marker){Move-Item -LiteralPath $marker -Destination (Join-Path $artifact ('marker-cancelled-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff')+'.txt'))}
    throw
}
@{version=$record.version;verified=$true;verifiedAt=(Get-Date).ToString('o');backendAndInputUnchanged=$true;compactShaderDeployment=$false;allocationMutation=$false;pluginSha256=$record.pluginSha256;iniTestSha256=$record.iniTestSha256} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $artifact 'installed-verification.json') -Encoding utf8
$record | Select-Object version,deployedAt,nativeBothEyes,allocationMutation,backendAndInputUnchanged | ConvertTo-Json
