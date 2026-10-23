$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'AFWTestConfig.ps1')
$settings=[ordered]@{supersampleRatio='0.70';afwEnabled='false'}
$fixture="[keyboard]`nsupersampleRatio=9`n[]`nsupersampleRatio=1.0`nafwEnabled=true`n[default]`nsupersampleRatio=1.2`n[debug]`nafwEnabled=true`n"
$result=Set-AfwTestConfigText -Text $fixture -Settings $settings
if($result -match 'supersampleRatio=1\.' -or $result -match 'afwEnabled=true'){throw 'A runtime setting survived replacement'}
if($result -notmatch 'supersampleRatio=9'){throw 'An unrelated section was changed'}
if($result -notmatch '^supersampleRatio=0\.70\r?\nafwEnabled=false'){throw 'Global prefix missing'}
if((Set-AfwTestConfigText -Text $result -Settings $settings) -cne $result){throw 'Repeated configuration edit is not idempotent'}
'PASS: empty/general/default sections, unrelated section preservation, idempotence'
