# The clean kit layout (design-kit-cleanup, phase K2): the kit folder holds exactly Start Squadala.bat, Start Squadala
# Local Co-op.bat, collect-logs.cmd, Tools\ and "Squadala files\"; every launcher reaches its script from any folder it is
# started in; a new kit unzipped over an old kit folder is tidied by its first start. Runs in a path with spaces.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\kit_clean_layout_test.ps1
$ErrorActionPreference = 'Stop'
$release = Split-Path -Parent $PSScriptRoot
$src = Join-Path $release 'kit'
. (Join-Path $release 'kit_text.ps1')
$fails = 0
$oks = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { $script:oks++ } else { $script:fails++; Write-Host "FAIL: $What" -ForegroundColor Red }
}
function Write-File([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Text)
}

# The lists make_kit_hookshot.ps1 lays the kit out from (its own lines, so this test follows them).
$ast = [System.Management.Automation.Language.Parser]::ParseFile((Join-Path $release 'make_kit_hookshot.ps1'), [ref]$null, [ref]$null)
foreach ($a in $ast.FindAll({ param($n) $n -is [System.Management.Automation.Language.AssignmentStatementAst] }, $false)) {
    if ($a.Left.Extent.Text -in '$KitTop', '$KitTools', '$KitHomeTop', '$KitHomeName') { Invoke-Expression $a.Extent.Text }
}
Check ($KitTop.Count -eq 3 -and $KitTools.Count -ge 9 -and $KitHomeName -eq 'Squadala files') "make_kit_hookshot.ps1: the top 3, Tools ($($KitTools.Count)) and home lists found"

$root = Join-Path ([System.IO.Path]::GetTempPath()) ('kcl-' + [guid]::NewGuid().ToString('N').Substring(0, 6))
$top = Join-Path $root 'with spaces\Squadala-v0.14.0'
$homeDir = Join-Path $top $KitHomeName
# A clean kit as make_kit_hookshot.ps1 lays it out, with stub scripts that note each call in home\calls.txt.
function New-CleanKit([string]$Top) {
    $h = Join-Path $Top $KitHomeName
    foreach ($f in $KitTop) { Copy-KitText (Join-Path $src $f) (Join-Path $Top $f) 27510 }
    foreach ($f in $KitTools) { Copy-KitText (Join-Path $src "Tools\$f") (Join-Path $Top "Tools\$f") 27510 }
    foreach ($f in $KitHomeTop) { Copy-KitText (Join-Path $src $f) (Join-Path $h $f) 27510 }
    Write-File (Join-Path $Top 'Tools\Update.bat') "@echo off`r`n>>""%~dp0..\$KitHomeName\calls.txt"" echo Update.bat %*`r`n"
    foreach ($s in 'start', 'character-select', 'check-hosting', 'hookshot-build', 'uninstall', 'collect-logs', 'puppet-pack', 'start-server', 'steam-shortcut') {
        Write-File (Join-Path $h "scripts\$s.ps1") ("Add-Content -LiteralPath (Join-Path (Split-Path -Parent `$PSScriptRoot) 'calls.txt') -Value ('$s.ps1 ' + (`$args -join ' '))`r`n")
    }
    Write-File (Join-Path $h 'scripts\console-mode.ps1') "function Disable-KitQuickEdit { `$true }`r`n"
    Write-File (Join-Path $h 'scripts\windows-checks.ps1') "`$null = 1`r`n"
    Copy-KitText (Join-Path $src 'scripts\collect-logs.cmd') (Join-Path $h 'scripts\collect-logs.cmd') 27510
    Copy-KitText (Join-Path $src 'coop-options.ini') (Join-Path $h 'scripts\coop-options.default.ini') 27510   # (as make_kit_hookshot.ps1)
}
function Get-Calls { $f = Join-Path $homeDir 'calls.txt'; if (Test-Path -LiteralPath $f) { $t = [System.IO.File]::ReadAllText($f); Remove-Item -LiteralPath $f; return $t } else { return '' } }

try {
    New-CleanKit $top
    $names = @(Get-ChildItem -LiteralPath $top -Force | ForEach-Object Name | Sort-Object)
    Check (($names -join '|') -eq ((@($KitTop) + 'Tools' + $KitHomeName | Sort-Object) -join '|')) "the top holds exactly the five entries [$($names -join ', ')]"
    . (Join-Path $src 'scripts\kit-layout.ps1')
    . (Join-Path $src 'scripts\kit-paths.ps1')
    Check ((Get-KitLayout $top) -eq 'clean') 'kit-layout: the made kit is clean (nothing to tidy)'
    Check ((Resolve-KitTop (Join-Path $top 'Tools')) -eq $top -and (Get-KitTop $homeDir) -eq $top) 'Resolve-KitTop / kit-paths Get-KitTop: Tools\ and home -> the top'

    # Every launcher and Tools file: from Tools\, from the top and from C:\ it reaches its script (and only through home).
    $files = @($KitTop | ForEach-Object { Join-Path $top $_ }) + @($KitTools | Where-Object { $_ -match '\.(bat|cmd)$' } | ForEach-Object { Join-Path $top "Tools\$_" })
    foreach ($f in $files) {
        $n = Split-Path -Leaf $f
        $text = [System.IO.File]::ReadAllText($f)
        $want = @([regex]::Matches($text, 'Squadala files\\scripts\\([\w-]+)\.(ps1|cmd)') | ForEach-Object { $_.Groups[1].Value } | Select-Object -Unique)
        $want = @($want | Where-Object { $_ -notin 'console-mode', 'windows-checks' })   # (run as text, not logged)
        if ($text -match '"%~dp0(\.\.\\)?Start Squadala\.bat"') { $want += 'start' }
        if ($n -eq 'collect-logs.cmd') { $want = @('collect-logs') }
        if ($n -eq 'Revert.bat') { $want = @('Update.bat -Revert') }
        $arg = if ($n -like 'Start Squadala Local*') { '2' } else { '' }
        Check ($want.Count -ge 1) "$($n): names a script in Squadala files"
        Check ($text -notmatch '"%~dp0scripts\\' -and $text -notmatch '%~dp0\.\.\\scripts\\') "$($n): no old-layout path"
        if ($text -match '(?i)powershell -') { Check ($text -match '(?m)^setlocal & set "PSModulePath="') "$($n): clears PSModulePath" }
        foreach ($cwd in (Join-Path $top 'Tools'), $top, "$env:SystemDrive\") {
            $null = Get-Calls
            $out = (cmd /c "cd /d `"$cwd`" && call `"$f`" $arg < nul" 2>&1) -join '|'
            $calls = Get-Calls
            $missing = @($want | Where-Object { $calls -notmatch [regex]::Escape($_) })
            Check (-not $missing.Count) "$n from $($cwd): reaches $($want -join ' + ') [$($calls.Trim())] [$out]"
        }
    }

    # A new kit unzipped over an old kit folder (v0.13.7 layout, the player's files in it): the first start tidies it.
    $old = Join-Path $root 'with spaces\Squadala-v0.13.5'
    $oldOwn = @('Start Squadala.bat', 'Start Squadala Local Co-op.bat', 'Revert.bat', 'Update.bat', 'README.txt', 'NVIDIA DLSS.bat',
        'make-puppet-pack.cmd', 'start-server.cmd', 'scripts\start.ps1', 'scripts\play.ps1', 'hookshot\PIN', 'tools\puppet_pack\pack.py')
    foreach ($f in $oldOwn) { Write-File (Join-Path $old $f) "v0.13.7 $f" }
    Write-File (Join-Path $old 'VERSION.txt') "kit: Squadala-v0.13.7-windows (release v0.13.7)`r`n"
    Write-File (Join-Path $old 'MANIFEST.txt') ((@('# Files of Squadala-v0.13.7-windows', 'MANIFEST.txt', 'VERSION.txt') + $oldOwn) -join "`r`n")
    Write-File (Join-Path $old 'coop-options.ini') "colour = 3`r`n"
    Write-File (Join-Path $old 'logs\server-1.log') 'old log'
    Write-File (Join-Path $old 'emulator\user\save.bin') 'save'
    Write-File (Join-Path $old 'my notes.txt') 'mine'
    $new = Join-Path $root 'new'
    New-CleanKit $new
    $nh = Join-Path $new $KitHomeName
    foreach ($f in 'start.ps1', 'start-checks.ps1', 'kit-paths.ps1', 'kit-layout.ps1', 'windows-checks.ps1', 'console-mode.ps1') { Copy-KitText (Join-Path $src "scripts\$f") (Join-Path $nh "scripts\$f") 27510 }
    Write-File (Join-Path $nh 'scripts\play.ps1') "[System.IO.File]::WriteAllText((Join-Path (Split-Path -Parent `$PSScriptRoot) 'played.txt'), `$env:OOT_COOP_KIT)`r`nexit 0`r`n"
    foreach ($d in 'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll') { Write-File (Join-Path $nh "hookshot\$d") 'x' }
    foreach ($d in 'longshot.exe', 'hookshot_coop.dll') { Write-File (Join-Path $nh "hookshot\game\bin\$d") 'x' }   # (a game built: no path question)
    Write-File (Join-Path $nh 'VERSION.txt') "kit: Squadala-v0.14.0-windows (release v0.14.0)`r`n"
    Write-File (Join-Path $nh 'MANIFEST.txt') "# Files`r`nSquadala files\MANIFEST.txt`r`nSquadala files\VERSION.txt`r`nSquadala files\scripts\start.ps1`r`nSquadala files\hookshot\vcruntime140.dll`r`nTools\README.txt`r`nStart Squadala.bat`r`n"
    Copy-Item -Path (Join-Path $new '*') -Destination $old -Recurse -Force   # (Extract All over the old folder)
    $keep = @($env:TEMP, $env:TMP, $env:LOCALAPPDATA)
    $t = Join-Path $root 'tmp'; New-Item -ItemType Directory -Force -Path $t, (Join-Path $root 'appdata'), (Join-Path $root 'desk') | Out-Null
    $env:TEMP = $t; $env:TMP = $t; $env:LOCALAPPDATA = Join-Path $root 'appdata'; $env:OOT_COOP_DESKTOP = Join-Path $root 'desk'
    try { $out = (cmd /c "call `"$old\Start Squadala.bat`" -NoUpdate < nul" 2>&1) -join '|'; $code = $LASTEXITCODE }
    finally { $env:TEMP = $keep[0]; $env:TMP = $keep[1]; $env:LOCALAPPDATA = $keep[2]; Remove-Item env:OOT_COOP_DESKTOP -ErrorAction SilentlyContinue }
    $oh = Join-Path $old $KitHomeName
    $names = @(Get-ChildItem -LiteralPath $old -Force | ForEach-Object Name | Sort-Object)
    Check ($code -eq 0 -and (Test-Path -LiteralPath (Join-Path $oh 'played.txt'))) "zip over an old kit: the start went on to the game [$code] [$out]"
    Check (($names -join '|') -eq ((@($KitTop) + 'Tools' + $KitHomeName + 'my notes.txt' | Sort-Object) -join '|')) "zip over an old kit: the top is clean after the start, the player's note left [$($names -join ', ')]"
    Check ($out -match 'tidied this folder' -and $out -match 'my notes\.txt') "zip over an old kit: the start says it tidied, names what it left [$out]"
    Check ([System.IO.File]::ReadAllText((Join-Path $oh 'coop-options.ini')) -eq "colour = 3`r`n" -and (Test-Path -LiteralPath (Join-Path $oh 'logs\server-1.log')) -and
        (Test-Path -LiteralPath (Join-Path $oh 'emulator\user\save.bin'))) 'zip over an old kit: coop-options.ini, logs and emulator\user moved into Squadala files, unchanged'
    Check ((Test-Path -LiteralPath (Join-Path $oh 'previous\v0.13.7\Revert.bat')) -and (Test-Path -LiteralPath (Join-Path $oh 'previous\v0.13.7\scripts\start.ps1')) -and
        (Test-Path -LiteralPath (Join-Path $oh 'previous\v0.13.7\VERSION.txt'))) 'zip over an old kit: the old version''s own files kept in previous\v0.13.7 (Revert; its Start Squadala.bat the unzip replaced)'
    Check ((Test-Path -LiteralPath (Join-Path $oh 'leftovers\v0.13.7\coop-options.ini')) -and [System.IO.File]::ReadAllText((Join-Path $oh 'leftovers\v0.13.7\coop-options.ini')) -eq [System.IO.File]::ReadAllText((Join-Path $oh 'scripts\coop-options.default.ini'))) 'zip over an old kit: the zip''s own coop-options.ini set aside in leftovers, the player''s is the one in use'
    Check ([System.IO.File]::ReadAllText((Join-Path $old 'Start Squadala.bat')) -match 'Squadala files' -and (Test-Path -LiteralPath (Join-Path $old 'Tools\Revert.bat'))) 'zip over an old kit: the new launchers and Tools\ stay'
    $env:TEMP = $t; $env:TMP = $t; $env:LOCALAPPDATA = Join-Path $root 'appdata'; $env:OOT_COOP_DESKTOP = Join-Path $root 'desk'
    try { $out = (cmd /c "call `"$old\Start Squadala.bat`" -NoUpdate < nul" 2>&1) -join '|'; $code = $LASTEXITCODE }
    finally { $env:TEMP = $keep[0]; $env:TMP = $keep[1]; $env:LOCALAPPDATA = $keep[2]; Remove-Item env:OOT_COOP_DESKTOP -ErrorAction SilentlyContinue }
    Check ($code -eq 0 -and $out -notmatch 'tidied') "a second start: nothing more to tidy [$code] [$out]"
} finally {
    if (-not $env:KIT_CLEAN_KEEP) { Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue } else { Write-Host "kept: $root" }
}
Write-Host "$oks ok, $fails failed"
if ($fails) { exit 1 }
Write-Host 'all clean kit layout checks passed'
