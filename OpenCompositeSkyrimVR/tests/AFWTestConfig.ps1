function Set-AfwTestConfigText {
    param(
        [Parameter(Mandatory)][AllowEmptyString()][string]$Text,
        [Parameter(Mandatory)][System.Collections.IDictionary]$Settings
    )
    # Config::ini_handler accepts these sections. Insert at the start of the
    # global section, never at EOF where an unrelated section may still apply.
    $runtimeSections = @('', 'default', 'general', 'audio', 'input', 'controller_pose',
        'laser_aim', 'upscaling', 'fsr', 'fsr3', 'dlss', 'motion_vectors', 'asw',
        'cas', 'mip_bias', 'vrs', 'debug')
    $section = ''
    $kept = [Collections.Generic.List[string]]::new()
    foreach ($line in ($Text -split '\r?\n')) {
        if ($line -match '^\s*\[([^\]]*)\]') { $section = $Matches[1] }
        $remove = $false
        if (($runtimeSections -ccontains $section) -or $section -ceq 'configurator') {
            if ($line -match '^\s*([^;#=][^=]*?)\s*=') {
                $remove = $Settings.Contains($Matches[1].Trim())
            }
        }
        if (-not $remove) { $kept.Add($line) }
    }
    $prefix = foreach ($key in $Settings.Keys) { [string]$key + '=' + [string]$Settings[$key] }
    return (($prefix -join "`r`n") + "`r`n" + ($kept -join "`r`n"))
}
