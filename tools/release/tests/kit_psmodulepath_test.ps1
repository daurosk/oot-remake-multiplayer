# Every kit .bat/.cmd that starts Windows PowerShell clears PSModulePath first. A PowerShell 7 parent hands its own
# module list down through cmd, and Windows PowerShell 5.1 then cannot load its built-in modules ("Get-FileHash is not
# recognized"): the kit's start stopped there (2026-12-07).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\kit_psmodulepath_test.ps1
$ErrorActionPreference = 'Stop'
$kit = Join-Path (Split-Path -Parent $PSScriptRoot) 'kit'
$bad = @()
$seen = 0
foreach ($f in @(Get-ChildItem -LiteralPath $kit -File) + @(Get-ChildItem -LiteralPath (Join-Path $kit 'Tools') -File) + @(Get-ChildItem -LiteralPath (Join-Path $kit 'scripts') -File) |
        Where-Object { $_.Extension -in '.bat', '.cmd' }) {
    $cleared = $false
    foreach ($line in [System.IO.File]::ReadAllLines($f.FullName)) {
        if ($line -match '^\s*rem\b') { continue }
        if ($line -match '^setlocal & set "PSModulePath="( & |$)') { $cleared = $true }
        if ($line -match '(?i)powershell -') {
            $seen++
            if (-not $cleared) { $bad += $f.Name }
            break
        }
    }
}
if ($seen -lt 15) { throw "only $seen kit batch files with PowerShell found" }   # (19 since the 0.13 build bats went, I6)
if ($bad) { throw "start PowerShell without clearing PSModulePath: $($bad -join ', ')" }
Write-Host "ok: $seen kit batch files clear PSModulePath before PowerShell"

# Run one as a player's PC would, with a module list that hides the built-in Utility module (as PowerShell 7's does).
$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('psmp-' + [guid]::NewGuid().ToString('N'))
$had = $env:PSModulePath
try {
    $mod = Join-Path $tmp 'modules\Microsoft.PowerShell.Utility'
    New-Item -ItemType Directory -Force -Path $mod, (Join-Path $tmp 'kit\Squadala files\scripts'), (Join-Path $tmp 'kit\Tools') | Out-Null
    Set-Content -LiteralPath (Join-Path $mod 'Microsoft.PowerShell.Utility.psd1') -Value "@{ ModuleVersion = '7.0.0.0'; PowerShellVersion = '7.0'; CompatiblePSEditions = @('Core'); CmdletsToExport = @('Get-FileHash') }"
    Copy-Item -LiteralPath (Join-Path $kit 'Tools\check-hosting.cmd') -Destination (Join-Path $tmp 'kit\Tools')   # (a clean kit: Tools\ calls into Squadala files\)
    Set-Content -LiteralPath (Join-Path $tmp 'kit\Squadala files\scripts\check-hosting.ps1') -Value "try { 'hash ' + (Get-FileHash -LiteralPath `$PSCommandPath).Algorithm } catch { 'no Get-FileHash' }"
    $env:PSModulePath = Join-Path $tmp 'modules'
    $probe = Join-Path $tmp 'kit\Squadala files\scripts\check-hosting.ps1'
    $plain = (cmd /c "powershell -NoProfile -ExecutionPolicy Bypass -File `"$probe`"" 2>&1) -join '|'
    if ($plain -notmatch 'no Get-FileHash') { throw "the module list does not reproduce the fault: $plain" }
    $out = (cmd /c "`"$(Join-Path $tmp 'kit\Tools\check-hosting.cmd')`" < nul" 2>&1) -join '|'
    if ($out -notmatch 'hash SHA256') { throw "check-hosting.cmd under a foreign module list: $out" }
    Write-Host 'ok: a kit batch file runs Get-FileHash under a foreign module list'
} finally {
    $env:PSModulePath = $had
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
