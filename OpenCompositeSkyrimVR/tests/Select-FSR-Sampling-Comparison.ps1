param([ValidateSet('CSBias','Detailed')][string]$Mode='Detailed')
$ErrorActionPreference='Stop'
$receipt=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'comparison.json') -Raw | ConvertFrom-Json
if(Get-Process SkyrimVR,'OC Unleashed Configurator for Skyrim VR' -ErrorAction SilentlyContinue){throw 'Close Skyrim VR and the configurator before switching'}
function Hash($p){(Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash}
$target=$receipt.iniPath;$beforeHash=Hash $target
$encoding=[Text.Encoding]::GetEncoding(28591)
$text=$encoding.GetString([IO.File]::ReadAllBytes($target))
# Check semantic scope, not only key presence: [configurator] ignores runtime keys.
$section='';$values=@{}
foreach($line in ($text -split "`n")){
 $entry=$line.Trim()
 if($entry -match '^\[(.*)\]$'){$section=$Matches[1];continue}
 if($entry -match '^(fsr3MipBiasOffset|fsr3MipBiasViaShaders|fsr3MotionAudit)=(.*)$'){
  $key=$Matches[1];if($section -ne '' -or $values.ContainsKey($key)){throw "Wrong section or duplicate $key"};$values[$key]=$Matches[2]
 }
}
if($values.Count -ne 3 -or $values.fsr3MipBiasViaShaders -ne 'true'){throw 'Requires explicit global shader-owned mip configuration'}
if($Mode -eq 'CSBias'){
 if((Hash $receipt.runtimePath) -ne $receipt.runtimeSha256){throw 'Runtime changed since comparison preparation'}
 foreach($setting in @('fsrEnabled=true','fsrRenderScale=0.59','dlssEnabled=false','dlaaEnabled=false','afwEnabled=false','aswEnabled=false','mipBiasEnabled=true')){
  if($text -notmatch ('(?im)^'+[regex]::Escape($setting)+'\r?$')){throw "Comparison requires $setting"}
 }
}
$offset=if($Mode -eq 'CSBias'){'0.00'}else{'-1.00'}
$next=[regex]::Replace($text,'(?m)^(fsr3MipBiasOffset=)[^\r\n]*(\r?)$',('${1}'+$offset+'${2}'))
$next=[regex]::Replace($next,'(?m)^(fsr3MotionAudit=)(true|false)(\r?)$','${1}false${3}')
if($next -eq $text){Write-Output "$Mode already selected";exit 0}
$backup=Join-Path $PSScriptRoot ('settings-before-'+$Mode+'-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fffffff')+'.ini')
[IO.File]::Copy($target,$backup,$false)
if((Hash $backup) -ne $beforeHash){throw 'Backup verification failed'}
$temp=$target+'.sampling-'+[guid]::NewGuid().ToString('N')
[IO.File]::WriteAllBytes($temp,$encoding.GetBytes($next));$afterHash=Hash $temp
if((Hash $target) -ne $beforeHash){throw 'Settings changed concurrently; original retained'}
[IO.File]::Replace($temp,$target,[System.Management.Automation.Language.NullString]::Value)
if((Hash $target) -ne $afterHash){throw 'Written settings checksum mismatch'}
[pscustomobject]@{mode=$Mode;beforeSha256=$beforeHash;afterSha256=$afterHash;backup=$backup;timeUtc=[datetime]::UtcNow}|
 ConvertTo-Json|Set-Content -LiteralPath (Join-Path $PSScriptRoot 'last-switch.json') -Encoding utf8
Write-Output "Selected ${Mode}: fsr3MipBiasOffset=$offset; shader ownership retained; background pixel audit off."
