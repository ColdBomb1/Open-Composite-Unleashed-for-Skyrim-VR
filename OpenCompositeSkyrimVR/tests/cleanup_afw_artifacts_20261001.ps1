param([switch]$Execute)
$ErrorActionPreference = 'Stop'
$planPath = Join-Path $PSScriptRoot 'artifact-cleanup-plan-20261001.json'
$resultPath = Join-Path $PSScriptRoot 'artifact-cleanup-result-20261001.json'
$plan = Get-Content -LiteralPath $planPath -Raw | ConvertFrom-Json
$workspace = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$allowedRoots = @(
    [IO.Path]::GetFullPath((Join-Path $workspace 'OpenCompositeSkyrimVR/tests/artifacts')),
    [IO.Path]::GetFullPath('C:/SteamLibrary2/steamapps/common/SkyrimVR/AFWCaptures')
)
if ($plan.roots.Count -ne 2) { throw 'Unexpected cleanup roots.' }
foreach ($root in $plan.roots) {
    if ($allowedRoots -notcontains [IO.Path]::GetFullPath($root)) { throw 'Unapproved cleanup root.' }
    if ((Get-Item -LiteralPath $root).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Cleanup root is a reparse point.'
    }
}
if (Get-Process SkyrimVR -ErrorAction SilentlyContinue) { throw 'Game is running; cleanup refused.' }
if (Test-Path -LiteralPath $resultPath) { throw 'Preserve the existing cleanup receipt; this is a one-time plan.' }
if (!(Test-Path -LiteralPath (Join-Path $PSScriptRoot 'artifact-cleanup-verification-before-20261001.json'))) {
    throw 'Run the read-only inventory/proof verifier before cleanup.'
}
$proof = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'artifact-cleanup-verification-before-20261001.json') -Raw | ConvertFrom-Json
if (!$proof.passed) { throw 'Pre-cleanup proof failed.' }
$checkedParents = @{}
$paths = [Collections.Generic.List[string]]::new()
foreach ($entry in $plan.remove) {
    $root = [IO.Path]::GetFullPath($entry.root).TrimEnd('\')
    if ($allowedRoots -notcontains $root) { throw 'Entry outside cleanup roots.' }
    $full = [IO.Path]::GetFullPath((Join-Path $root $entry.relative))
    if (!$full.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw ('Escaping cleanup path: ' + $full)
    }
    $resolved = (Resolve-Path -LiteralPath $full).ProviderPath
    if (![string]::Equals($resolved, $full, [StringComparison]::OrdinalIgnoreCase)) {
        throw ('Unexpected resolved target: ' + $full)
    }
    $file = Get-Item -LiteralPath $resolved
    if ($file.PSIsContainer -or $file.Length -ne $entry.bytes -or
        ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw ('Changed or unsafe cleanup file: ' + $resolved)
    }
    if ($file.Length -lt 1MB -or $file.Extension -notin @('.afw','.afwtex','.bmp','.bin','.f32','.pgm')) {
        throw ('Cleanup scope mismatch: ' + $resolved)
    }
    $parent = $file.DirectoryName
    while ($parent -ne $root -and !$checkedParents.ContainsKey($parent)) {
        if (!$parent.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase) -or
            ((Get-Item -LiteralPath $parent).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw ('Unsafe cleanup ancestor: ' + $parent)
        }
        $checkedParents[$parent] = $true
        $parent = Split-Path -Parent $parent
    }
    $paths.Add($resolved)
}
Write-Output ('Validated {0} obsolete files; expected unique space reclaimed: {1:N2} GiB.' -f $paths.Count, ($plan.expectedReclaimedUniqueBytes / 1GB))
if (!$Execute) { return }
$started = [DateTimeOffset]::Now.ToString('o')
$freeBefore = (Get-PSDrive -Name C).Free
$removed = 0
$complete = $false
try {
    foreach ($path in $paths) {
        # Every target was resolved and checked above. Delete individual files
        # through PowerShell only; no recursive directory or cross-shell delete.
        Remove-Item -LiteralPath $path -Force
        $removed++
        if ($removed % 1000 -eq 0) { Write-Output ('Removed {0}/{1} obsolete files.' -f $removed, $paths.Count) }
    }
    $complete = $true
} finally {
    $freeAfter = (Get-PSDrive -Name C).Free
    [ordered]@{
        startedAt = $started
        completedAt = [DateTimeOffset]::Now.ToString('o')
        complete = $complete
        planSha256 = (Get-FileHash -LiteralPath $planPath -Algorithm SHA256).Hash.ToLowerInvariant()
        removedFiles = $removed
        logicalRemovedBytes = $plan.logicalRemovedBytes
        expectedReclaimedUniqueBytes = $plan.expectedReclaimedUniqueBytes
        freeBytesBefore = $freeBefore
        freeBytesAfter = $freeAfter
        measuredFreeSpaceIncreaseBytes = $freeAfter - $freeBefore
        policy = $plan.policy
    } | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $resultPath -Encoding utf8
}
Write-Output ('Complete: {0} files removed; C: free space increased by {1:N2} GiB.' -f $removed, (($freeAfter - $freeBefore) / 1GB))
