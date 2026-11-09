param([ValidateSet('Bypass','Normal')][string]$Mode='Normal')
$ErrorActionPreference='Stop'
$receipt=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'comparison.json') -Raw | ConvertFrom-Json
if(Get-Process SkyrimVR,'OC Unleashed Configurator for Skyrim VR' -ErrorAction SilentlyContinue){throw 'Close Skyrim VR and the configurator before switching'}
function Hash($p){(Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash}
$target=$receipt.iniPath;$beforeHash=Hash $target
$encoding=[Text.Encoding]::GetEncoding(28591)
$text=$encoding.GetString([IO.File]::ReadAllBytes($target))
$pattern='(?im)^(fsr3CameraMV=)(true|false)(\r?)$'
if([regex]::Matches($text,$pattern).Count -ne 1){throw 'Missing or duplicate fsr3CameraMV setting'}
if($Mode -eq 'Bypass'){
 if((Hash $receipt.runtimePath) -ne $receipt.runtimeSha256){throw 'Runtime changed since comparison preparation'}
 foreach($setting in @('fsrEnabled=true','actorMV=true','fsr3VelocityFactor=1.00','dlssEnabled=false','dlaaEnabled=false','afwEnabled=false','aswEnabled=false')){
  if($text -notmatch ('(?im)^'+[regex]::Escape($setting)+'\r?$')){throw "Comparison requires $setting"}
 }
}
$value=if($Mode -eq 'Bypass'){'false'}else{'true'}
$next=[regex]::Replace($text,$pattern,('${1}'+$value+'${3}'))
if($next -eq $text){Write-Output "$Mode already selected";exit 0}
$backup=Join-Path $PSScriptRoot ('settings-before-'+$Mode+'-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fffffff')+'.ini')
[IO.File]::Copy($target,$backup,$false)
if((Hash $backup) -ne $beforeHash){throw 'Backup verification failed'}
$temp=$target+'.motion-bypass-'+[guid]::NewGuid().ToString('N')
[IO.File]::WriteAllBytes($temp,$encoding.GetBytes($next));$afterHash=Hash $temp
if((Hash $target) -ne $beforeHash){Remove-Item -LiteralPath $temp;throw 'Settings changed concurrently'}
[IO.File]::Replace($temp,$target,[System.Management.Automation.Language.NullString]::Value)
if((Hash $target) -ne $afterHash){throw 'Written settings checksum mismatch; original retained in backup'}
[pscustomobject]@{mode=$Mode;ini=$target;beforeSha256=$beforeHash;afterSha256=$afterHash;backup=$backup;timeUtc=[datetime]::UtcNow} |
 ConvertTo-Json | Set-Content -LiteralPath (Join-Path $PSScriptRoot 'last-switch.json') -Encoding utf8
Write-Output "Selected ${Mode}: fsr3CameraMV=$value. Native object motion and normal history weighting retained."
