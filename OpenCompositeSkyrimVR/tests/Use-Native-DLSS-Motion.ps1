# Disable the optional motion expansion passes in the verified ed843f8 runtime.
# Retain native animated-object motion, jitter correction, model, and render scale.
$ErrorActionPreference = 'Stop'
$game = 'C:\SteamLibrary2\steamapps\common\SkyrimVR'
$stage = 'C:\Users\JLWel\AppData\Roaming\Vortex\skyrimvr\mods\open_composite_fsr3'
$expectedRuntime = 'AB31F683AD9ECF315403F6693DC9197A62AC4A44D67B2CE33BBD9C761FD49818'
function Hash($path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash }
function AssertStopped {
    if (Get-Process SkyrimVR,'OC Unleashed Configurator for Skyrim VR' -ErrorAction SilentlyContinue) { throw 'Close the game and configurator first.' }
    foreach ($root in @($game,(Join-Path $game 'Data\SKSE\Plugins'))) {
        foreach ($name in @('TemporalCapture.request','TemporalPoseCapture.request','TemporalWakeTrial.request')) {
            if (Test-Path -LiteralPath (Join-Path $root $name)) { throw "Pending experimental request: $root\$name" }
        }
    }
}
function Put($source,$target) {
    $temp = $target + '.native-motion-' + [guid]::NewGuid().ToString('N')
    [IO.File]::Copy($source,$temp,$false)
    [IO.File]::Replace($temp,$target,[System.Management.Automation.Language.NullString]::Value)
}
AssertStopped
foreach ($root in @($game,$stage)) {
    if ((Hash (Join-Path $root 'openvr_api.dll')) -ne $expectedRuntime) { throw "Unexpected runtime in $root" }
}
$protectedPaths = @((Join-Path $game 'openvr_api.dll'),(Join-Path $stage 'openvr_api.dll'),
    (Join-Path $game 'Data\SKSE\Plugins\OpenCompositeInput.dll'),
    (Join-Path $game 'Data\Shaders\Lighting.hlsl'),
    (Join-Path $game 'nvngx_dlss.dll'),(Join-Path $game 'amd_fidelityfx_upscaler_dx12.dll'))
$protected = @($protectedPaths | ForEach-Object { [pscustomobject]@{path=$_;sha256=(Hash $_)} })
if ($protected[2].sha256 -ne '5E6D42E854BE134AC5DC9D16864F7249893ADB9B915738818FEC26B73DA3109D') { throw 'Unexpected companion; audit its NPC experiments before using this profile.' }
$gameIni = Join-Path $game 'opencomposite.ini'
$text = [IO.File]::ReadAllText($gameIni)
foreach ($pair in @(@('actorMV','true'),@('dlssLegacyInputDiagnostic','false'),@('dlssBiasBase','0.00'),@('dlssBiasEdgeBoost','0.00'),@('afwEnabled','false'),@('aswEnabled','false'))) {
    if ($text -notmatch ('(?m)^' + $pair[0] + '=' + [regex]::Escape($pair[1]) + '\r?$')) { throw "Unexpected required setting: $($pair[0])" }
}
$changes = @('dlssOutputResolutionMotion','dlssOutputMotionSkyExtension','dlssMotionDilation')
foreach ($key in $changes) {
    $pattern = '(?m)^' + $key + '=(true|false)\r?$'
    if ([regex]::Matches($text,$pattern).Count -ne 1) { throw "Missing or duplicate switch: $key" }
    $text = [regex]::Replace($text,'(?m)^' + $key + '=(true|false)', $key + '=false')
}
$out = Join-Path $game ('OCU-Native-DLSS-Motion-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
[IO.Directory]::CreateDirectory($out) | Out-Null
$candidate = Join-Path $out 'native-motion-opencomposite.ini'
[IO.File]::WriteAllText($candidate,$text,[Text.UTF8Encoding]::new($false))
$candidateHash = Hash $candidate
$before = @()
$i=0
foreach ($root in @($game,$stage)) {
    $path = Join-Path $root 'opencomposite.ini'
    $backup = Join-Path $out ("before-$i-opencomposite.ini")
    $entry = [pscustomobject]@{path=$path;backup=$backup;sha256=(Hash $path);timeUtc=(Get-Item -LiteralPath $path).LastWriteTimeUtc}
    [IO.File]::Copy($path,$backup,$false)
    if ((Hash $backup) -ne $entry.sha256) { throw 'INI backup verification failed.' }
    $before += $entry
    $i++
}
$receipt = [ordered]@{state='prepared';runtime=$expectedRuntime;candidate=$candidate;candidateHash=$candidateHash;disabled=$changes;before=$before;protected=$protected;note='Vortex receives the current game profile, including the user-selected quality preset. No DLL, shader, AFW, or FSR changes.'}
$receiptPath = Join-Path $out 'deployment.json'
$receipt | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $receiptPath -Encoding utf8
try {
    AssertStopped
    foreach ($entry in $before) { if ((Hash $entry.path) -ne $entry.sha256) { throw 'INI changed during preparation.' } }
    foreach ($entry in $before) { Put $candidate $entry.path }
    foreach ($entry in $before) { if ((Hash $entry.path) -ne $candidateHash) { throw 'Installed profile verification failed.' } }
    foreach ($entry in $protected) { if ((Hash $entry.path) -ne $entry.sha256) { throw "Protected file changed: $($entry.path)" } }
    $receipt.state='deployed-and-verified'
} catch {
    $failure=$_
    foreach ($entry in $before) { Put $entry.backup $entry.path; [IO.File]::SetLastWriteTimeUtc($entry.path,[datetime]$entry.timeUtc) }
    $receipt.state='failed-rolled-back'
    $receipt | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $receiptPath -Encoding utf8
    throw $failure
}
$receipt | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $receiptPath -Encoding utf8
[pscustomobject]@{state=$receipt.state;receipt=$receiptPath;profileSha256=$candidateHash;disabled=$changes} | ConvertTo-Json
