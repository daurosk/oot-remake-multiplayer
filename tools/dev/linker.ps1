# tools/dev/linker.ps1: which linker a build dir links with and which one linked a file (dev-build.ps1, kit.ps1).

# the linker a build dir's ninja rules get: CMakeFiles/<cmake>/CMake*Compiler.cmake holds CMAKE_LINKER as a plain
# variable from the FIRST configure and it hides the cache one, so both are read ($true: any of them is lld-link)
function Get-LinkerFiles([string]$buildDir) {
    @(Get-ChildItem -Path (Join-Path $buildDir 'CMakeFiles\*\CMake*Compiler.cmake') -ErrorAction SilentlyContinue)
}
function Test-BuildLinkerStale([string]$buildDir, [bool]$wantLld) {
    foreach ($f in Get-LinkerFiles $buildDir) {
        foreach ($l in [IO.File]::ReadAllLines($f.FullName)) {
            if ($l -match '^set\(CMAKE_LINKER "(.*)"\)' -and ([bool]($Matches[1] -match 'lld-link') -ne $wantLld)) { return $true }
        }
    }
    return $false
}
# writes the wanted linker there; the next configure then changes only the link commands, so ninja relinks, no compile
function Set-BuildLinker([string]$buildDir, [string]$linker) {
    $line = 'set(CMAKE_LINKER "' + ($linker -replace '\\', '/') + '")'
    foreach ($f in Get-LinkerFiles $buildDir) {
        $old = [IO.File]::ReadAllText($f.FullName)
        $new = [regex]::Replace($old, '(?m)^set\(CMAKE_LINKER "[^"\r\n]*"\)', $line.Replace('$', '$$'))
        if ($new -cne $old) { [IO.File]::WriteAllText($f.FullName, $new) }
    }
}
# the linker version in a PE file's optional header ('14.44' = link.exe of VS 2022, '14.0' = lld-link); '' = not a PE
function Get-PeLinker([string]$path) {
    $s = [IO.File]::OpenRead($path)
    try {
        $r = New-Object IO.BinaryReader($s)
        if ($s.Length -lt 64 -or $r.ReadUInt16() -ne 0x5A4D) { return '' }
        $s.Position = 60; $pe = $r.ReadInt32()
        if ($pe -lt 0 -or $pe + 28 -gt $s.Length) { return '' }
        $s.Position = $pe; if ($r.ReadUInt32() -ne 0x4550) { return '' }
        $s.Position = $pe + 26
        return "$($r.ReadByte()).$($r.ReadByte())"
    } finally { $s.Dispose() }
}
# link.exe of the v14x toolsets writes 14.<20 and up>; anything else must not go into a kit
function Test-MsvcLinker([string]$version) { return ($version -match '^14\.(\d+)$' -and [int]$Matches[1] -ge 20) }
