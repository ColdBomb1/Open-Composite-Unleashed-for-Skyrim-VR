param(
    [Parameter(Mandatory=$true)][string]$GameRoot,
    [Parameter(Mandatory=$true)][string]$BackupRoot,
    [switch]$Apply
)
$ErrorActionPreference = 'Stop'
# Run after deploying the AFW Lighting include. CS can accept old disk blobs
# without checking changed includes. This only invalidates the Lighting family
# when this deployment's source fingerprint changes; normal launches reuse it.
$gamePath = (Resolve-Path -LiteralPath $GameRoot).Path.TrimEnd('\', '/')
$includePath = Join-Path $gamePath 'Data/Shaders/Common/VR.hlsli'
$lightingPath = Join-Path $gamePath 'Data/Shaders/Lighting.hlsl'
$source = [IO.File]::ReadAllText($includePath)
if (-not $source.Contains('cbuffer AFWEngineEyeV1 : register(b7)')) {
    throw 'Installed VR include does not contain the AFW engine-eye contract.'
}
$fingerprint = [ordered]@{
    Schema = 1
    VR = (Get-FileHash -LiteralPath $includePath -Algorithm SHA256).Hash
    Lighting = (Get-FileHash -LiteralPath $lightingPath -Algorithm SHA256).Hash
}
$manifestPath = Join-Path $gamePath 'Data/SKSE/Plugins/AFWEngineEye.cache.json'
if (Test-Path -LiteralPath $manifestPath) {
    $previous = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    if ($previous.Fingerprint.Schema -eq 1 -and
        $previous.Fingerprint.VR -eq $fingerprint.VR -and
        $previous.Fingerprint.Lighting -eq $fingerprint.Lighting) {
        Write-Output 'AFW Lighting sources unchanged; compiled cache retained.'
        return
    }
}
$cachePath = [IO.Path]::GetFullPath((Join-Path $gamePath 'Data/ShaderCache/Lighting'))
$expectedCacheParent = [IO.Path]::GetFullPath((Join-Path $gamePath 'Data/ShaderCache'))
if ([IO.Path]::GetDirectoryName($cachePath) -ne $expectedCacheParent) {
    throw 'Lighting cache is outside the intended game cache directory.'
}
$cacheExists = Test-Path -LiteralPath $cachePath
if ($cacheExists) {
    $item = Get-Item -LiteralPath $cachePath
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Expected an ordinary Lighting cache directory.'
    }
    if ((Resolve-Path -LiteralPath $cachePath).Path -ne $cachePath) {
        throw 'Resolved Lighting cache path differs from the intended path.'
    }
}
if (-not $Apply) {
    Write-Output "AFW Lighting fingerprint changed; cacheExists=$cacheExists. Use -Apply to archive it."
    return
}
if (Get-Process SkyrimVR -ErrorAction SilentlyContinue) {
    throw 'Exit Skyrim VR before preparing the shader cache.'
}
New-Item -ItemType Directory -Force -Path $BackupRoot | Out-Null
$backupPath = (Resolve-Path -LiteralPath $BackupRoot).Path.TrimEnd('\', '/')
if ($backupPath -eq $cachePath -or $backupPath.StartsWith($cachePath + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Backup must be outside the Lighting cache.'
}
$destination = [IO.Path]::GetFullPath((Join-Path $backupPath ('Lighting-' + [Guid]::NewGuid().ToString('N'))))
if ([IO.Path]::GetDirectoryName($destination) -ne $backupPath) {
    throw 'Resolved backup destination is outside the named backup directory.'
}
$files = @()
if ($cacheExists) {
    $files = @(Get-ChildItem -LiteralPath $cachePath -File | Get-FileHash -Algorithm SHA256 |
        Select-Object Path,Hash)
    Move-Item -LiteralPath $cachePath -Destination $destination
}
$receipt = [ordered]@{
    Fingerprint = $fingerprint
    PreparedUtc = [DateTime]::UtcNow.ToString('o')
    ArchivedCache = $(if ($cacheExists) { $destination } else { $null })
    ArchivedFiles = $files
}
$receipt | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $manifestPath -Encoding utf8
$receipt | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $backupPath 'cache-preparation.json') -Encoding utf8
Write-Output "AFW Lighting cache prepared; archived $($files.Count) files. The next launch compiles and caches the changed shaders."
