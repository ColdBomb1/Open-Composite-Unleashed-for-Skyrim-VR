$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'AFWTestConfig.ps1')
$settings = [ordered]@{afwSourceCanvasTest='true'; afwEnabled='false'; vrsEyeTracked='false'; supersampleRatio='0.70'}
$fixture = @'
; original global setting
supersampleRatio=1.0
afwEnabled=true
[asw]
afwEnabled=true
[keyboard]
hapticStrength=75
[configurator]
activeBindingPreset=VR Safe
afwSourceCanvasTest=true
'@
$result = Set-AfwTestConfigText -Text $fixture -Settings $settings
if (-not $result.StartsWith("afwSourceCanvasTest=true`r`n")) { throw 'New option not in global section' }
if (($result -split 'afwSourceCanvasTest=').Length -ne 2) { throw 'Misplaced duplicate retained' }
if (($result -split 'afwEnabled=').Length -ne 2) { throw 'Later runtime duplicate overrides test' }
if (-not $result.Contains("[keyboard]`r`nhapticStrength=75")) { throw 'Keyboard setting altered' }
if (-not $result.Contains("[configurator]`r`nactiveBindingPreset=VR Safe")) { throw 'Configurator setting altered' }
if ((Set-AfwTestConfigText -Text $result -Settings $settings) -cne $result) { throw 'Writer is not idempotent' }
$empty = Set-AfwTestConfigText -Text '' -Settings $settings
if (-not $empty.StartsWith('afwSourceCanvasTest=true')) { throw 'Empty file handling failed' }
Write-Output 'PASS section boundaries, duplicate overrides, unrelated sections, idempotence and empty input'
