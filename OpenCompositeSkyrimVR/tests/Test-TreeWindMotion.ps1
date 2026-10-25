param(
    [Parameter(Mandatory=$true)][string]$ShaderDirectory,
    [Parameter(Mandatory=$true)][string]$OutputDirectory,
    [Parameter(Mandatory=$true)][string]$TestExecutable,
    [string]$Compiler='C:/Program Files (x86)/Windows Kits/10/bin/10.0.22621.0/x64/fxc.exe'
)
$ErrorActionPreference='Stop'
$original=Join-Path $ShaderDirectory 'Lighting.hlsl'
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$candidate=Join-Path $OutputDirectory 'Lighting.hlsl'
& python (Join-Path $PSScriptRoot 'patch_tree_wind_motion.py') $original $candidate
if($LASTEXITCODE -ne 0) {throw 'Candidate preparation failed'}
foreach($version in @('original','candidate')) {
    $source=if($version -eq 'original') {$original} else {$candidate}
    foreach($skin in @('rigid','skin')) {
        foreach($tree in @('plain','tree')) {
            $arguments=@('/nologo','/T','vs_5_0','/E','main','/D','VSHADER','/D','VR','/D','VC')
            if($skin -eq 'skin') {$arguments+=@('/D','SKINNED')}
            if($tree -eq 'tree') {$arguments+=@('/D','TREE_ANIM')}
            $arguments+=@('/I',$ShaderDirectory,'/Fo',(Join-Path $OutputDirectory "$version-$skin-$tree.cso"),$source)
            & $Compiler @arguments
            if($LASTEXITCODE -ne 0) {throw "Compile failed: $version/$skin/$tree"}
        }
    }
}
& $TestExecutable $OutputDirectory
if($LASTEXITCODE -ne 0) {throw 'Actual shader GPU test failed'}
