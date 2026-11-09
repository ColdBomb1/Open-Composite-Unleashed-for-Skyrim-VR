param([ValidateSet('CameraOnly','Native')][string]$Mode='Native')
$ErrorActionPreference='Stop'
$receipt=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'comparison.json') -Raw | ConvertFrom-Json
if(Get-Process SkyrimVR,'OC Unleashed Configurator for Skyrim VR' -ErrorAction SilentlyContinue){throw 'Close Skyrim VR and the configurator before switching'}
$target=$receipt.iniPath
function Hash($p){(Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash}
$beforeHash=Hash $target
# Round-trip every original byte; only replace the ASCII setting value.
$encoding=[Text.Encoding]::GetEncoding(28591)
$text=$encoding.GetString([IO.File]::ReadAllBytes($target))
$pattern='(?im)^(actorMV=)(true|false)(\r?)$'
if([regex]::Matches($text,$pattern).Count -ne 1){throw 'Missing or duplicate actorMV setting'}
if($Mode -eq 'CameraOnly'){
 if((Hash $receipt.runtimePath) -ne $receipt.runtimeSha256){throw 'Runtime changed since this comparison was prepared'}
 foreach($setting in @('fsrEnabled=true','fsr3CameraMV=true','dlssEnabled=false','dlaaEnabled=false','afwEnabled=false','aswEnabled=false')){
  if($text -notmatch ('(?im)^'+[regex]::Escape($setting)+'\r?$')){throw "Comparison requires $setting"}
 }
}
$value=if($Mode -eq 'CameraOnly'){'false'}else{'true'}
$next=[regex]::Replace($text,$pattern,('$1'+$value+'$3'))
if($next -eq $text){Write-Output "$Mode already selected";exit 0}
$backup=Join-Path $PSScriptRoot ('settings-before-'+$Mode+'-'+(Get-Date -Format 'yyyyMMdd-HHmmss-fffffff')+'.ini')
[IO.File]::Copy($target,$backup,$false)
if((Hash $backup) -ne $beforeHash){throw 'Backup verification failed'}
$temp=$target+'.motion-compare-'+[guid]::NewGuid().ToString('N')
[IO.File]::WriteAllBytes($temp,$encoding.GetBytes($next));$afterHash=Hash $temp
if((Hash $target) -ne $beforeHash){Remove-Item -LiteralPath $temp;throw 'Settings changed concurrently'}
[IO.File]::Replace($temp,$target,[System.Management.Automation.Language.NullString]::Value)
if((Hash $target) -ne $afterHash){throw 'Written settings checksum mismatch; original retained in backup'}
[pscustomobject]@{mode=$Mode;ini=$target;beforeSha256=$beforeHash;afterSha256=$afterHash;backup=$backup;timeUtc=[datetime]::UtcNow} |
 ConvertTo-Json | Set-Content -LiteralPath (Join-Path $PSScriptRoot 'last-switch.json') -Encoding utf8
Write-Output "Selected ${Mode}: actorMV=$value. Only the game INI changed; runtime and Vortex staging unchanged."
