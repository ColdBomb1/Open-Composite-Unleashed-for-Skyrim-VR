param(
    [Parameter(Mandatory=$true)][ValidateSet('Candidate','Control')][string]$Mode,
    [string]$KitDirectory
)
$ErrorActionPreference='Stop'
if([string]::IsNullOrWhiteSpace($KitDirectory)) {$KitDirectory=$PSScriptRoot}
$receiptPath=Join-Path $KitDirectory 'tree-wind-deployment.json'
$receipt=Get-Content -LiteralPath $receiptPath -Raw | ConvertFrom-Json
if(Get-Process SkyrimVR -ErrorAction SilentlyContinue) {throw 'Close Skyrim VR before switching shaders'}
if(Test-Path -LiteralPath (Join-Path $receipt.gameDirectory 'TemporalCapture.request')) {throw 'Finish or cancel the pending capture before switching'}
if($Mode -eq 'Candidate') {
    $ini=Join-Path $receipt.gameDirectory 'opencomposite.ini'
    if((Test-Path -LiteralPath $ini) -and ([IO.File]::ReadAllText($ini) -match '(?im)^\s*afwEnabled\s*=\s*true\b')) {throw 'Use the original tree shader with the existing AFW baseline'}
    if(Test-Path -LiteralPath (Join-Path $receipt.gameDirectory 'AFWDirectStereo.request')) {throw 'An AFW run is armed; preserve its original tree shaders'}
}
$source=if($Mode -eq 'Candidate') {$receipt.candidate} else {$receipt.control}
if((Get-FileHash -LiteralPath $source.path).Hash -ne $source.sha256) {throw 'Saved shader differs from the verified artifact'}
$beforeHash=(Get-FileHash -LiteralPath $receipt.shader).Hash
if($beforeHash -notin @($receipt.control.sha256,$receipt.candidate.sha256)) {throw 'Installed shader has other edits; preserve them and review manually'}
if((Get-FileHash -LiteralPath $receipt.stagingShader).Hash -ne $beforeHash) {throw 'Game and Vortex shaders differ; review deployment first'}

# Invalidate only Lighting's TreeAnim vertex variants. Pixel shaders and other
# techniques are unchanged by the two previous-position expressions. Preserve
# the source timestamp and invalidate these variants explicitly, so unrelated
# AFW-matched shader bytecode does not get needlessly regenerated.
$cacheRoot=[IO.Path]::GetFullPath((Join-Path $receipt.gameDirectory 'Data/ShaderCache/Lighting'))
$cache=@(Get-ChildItem -LiteralPath $cacheRoot -File | Where-Object {
    $_.Name -match '^([0-9A-Fa-f]+)(?:[^0-9A-Fa-f].*)?\.vso$' -and
    (([Convert]::ToUInt64($Matches[1],16) -shr 24) -band 63) -eq 12
})
foreach($file in $cache) {
    if($file.DirectoryName -ne $cacheRoot) {throw 'Cache target escaped the Lighting directory'}
}
foreach($entry in $receipt.originalCache) {
    if([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($entry.path)) -ne $cacheRoot) {throw 'Original cache target escaped the Lighting directory'}
    if((Get-FileHash -LiteralPath $entry.backup).Hash -ne $entry.sha256) {throw 'Original cache backup differs'}
}
$snapshot=Join-Path $KitDirectory ('tree-wind-switches/'+[DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fffffff')+'-'+$Mode)
New-Item -ItemType Directory -Path $snapshot | Out-Null
$savedShader=Join-Path $snapshot 'Lighting.hlsl'
Copy-Item -LiteralPath $receipt.shader -Destination $savedShader
$beforeTime=(Get-Item -LiteralPath $receipt.shader).LastWriteTimeUtc
$savedCache=@()
foreach($file in $cache) {
    $saved=Join-Path $snapshot $file.Name
    Copy-Item -LiteralPath $file.FullName -Destination $saved
    $hash=(Get-FileHash -LiteralPath $file.FullName).Hash
    if((Get-FileHash -LiteralPath $saved).Hash -ne $hash) {throw 'Cache backup verification failed'}
    $savedCache+=@{path=$file.FullName;backup=$saved;sha256=$hash}
}
@{shaderSHA256=$beforeHash;shaderTimeUtc=$beforeTime.ToString('o');cache=$savedCache} |
    ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $snapshot 'before.json') -Encoding utf8
try {
    # Write in place: the game file is hardlinked to the Vortex staging file.
    [IO.File]::WriteAllBytes($receipt.shader,[IO.File]::ReadAllBytes($source.path))
    (Get-Item -LiteralPath $receipt.shader).LastWriteTimeUtc=([DateTime]$receipt.sourceWriteTimeUtc).ToUniversalTime()
    foreach($path in @($receipt.shader,$receipt.stagingShader)) {
        if((Get-FileHash -LiteralPath $path).Hash -ne $source.sha256) {throw 'Shader deployment verification failed'}
    }
    foreach($file in $cache) {Remove-Item -LiteralPath $file.FullName}
    if($Mode -eq 'Control') {
        foreach($entry in $receipt.originalCache) {Copy-Item -LiteralPath $entry.backup -Destination $entry.path}
    }
    $receipt.activeMode=$Mode
    $receipt.updatedAtUtc=[DateTime]::UtcNow.ToString('o')
    $receipt.lastSwitchBackup=$snapshot
    $receipt | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $receiptPath -Encoding utf8
    Write-Host "$Mode tree-wind shader installed; $($cache.Count) old tree vertex shaders archived. Runtime and INI unchanged."
} catch {
    [IO.File]::WriteAllBytes($receipt.shader,[IO.File]::ReadAllBytes($savedShader))
    (Get-Item -LiteralPath $receipt.shader).LastWriteTimeUtc=$beforeTime
    foreach($entry in $receipt.originalCache) {
        if($entry.path -notin $savedCache.path -and (Test-Path -LiteralPath $entry.path)) {Remove-Item -LiteralPath $entry.path}
    }
    foreach($item in $savedCache) {Copy-Item -LiteralPath $item.backup -Destination $item.path}
    throw
}
