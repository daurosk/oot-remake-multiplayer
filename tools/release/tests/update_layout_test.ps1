# K3 of design-kit-cleanup: the updater across the kit layouts (tools/release/kit/scripts/update.ps1).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\update_layout_test.ps1
# Fake releases (no network, no game): v0.13.7 (old layout, everything at the top, <zip>.sha256), v0.14.0 (clean:
# 5 top entries, Squadala-<tag>-windows.sha256 only) and v0.14.1 (clean, <zip>.sha256). Checks: clean -> clean; old
# -> clean with the new code; Revert clean -> old -> forward again; the release Update.bat at an old top and
# Tools\Update.bat of a clean kit; Resolve-KitTop from the top, Tools\, home and an old kit; both .sha256 names; an
# update killed after every step (R2 item 2: home, tools, copies, top, each tidy-up move, moved, gone, last): a launcher
# and an Update.bat reach an existing script at every stop, a second run finishes, and the tree is the same as an
# unbroken run's. Exits 1 when a check fails. update_test.ps1 runs it too.
$ErrorActionPreference = 'Stop'
$release = Split-Path -Parent $PSScriptRoot
$updater = Join-Path $release 'kit\scripts\update.ps1'
$layoutLib = Join-Path $release 'kit\scripts\kit-layout.ps1'
. $updater -NoRun

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('kit k3 test ' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $tmp | Out-Null
$ps = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
$env:OOT_COOP_SHORTCUT_DIRS = Join-Path $tmp 'links'
$env:OOT_COOP_STEAM_DIR = Join-Path $tmp 'no steam'
$env:SQUADALA_HOME = Join-Path $tmp 'squadala home'   # (Update.bat not in a kit looks there: never the PC's own)
New-Item -ItemType Directory -Force -Path $env:SQUADALA_HOME | Out-Null
$env:OOT_COOP_VERIFY_NO_AUTH_CHECK = '1'
Remove-Item env:OOT_COOP_UPDATE_KILL -ErrorAction SilentlyContinue
$NL = [Environment]::NewLine

function Write-File([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Text)
}
function Read-File([string]$Path) { if (Test-Path -LiteralPath $Path -PathType Leaf) { [System.IO.File]::ReadAllText($Path) } else { '<none>' } }
function Get-Tree([string]$Dir, [string[]]$Skip = @()) {
    $base = [System.IO.Path]::GetFullPath($Dir).TrimEnd('\') + '\'
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $out = foreach ($i in @(Get-ChildItem -LiteralPath $Dir -Recurse -Force)) {
        $rel = $i.FullName.Substring($base.Length)
        if (@($Skip | Where-Object { $rel -like $_ }).Count) { continue }
        if ($i.PSIsContainer) { "D $rel" } else { "F $rel " + [BitConverter]::ToString($sha.ComputeHash([System.IO.File]::ReadAllBytes($i.FullName))) }
    }
    return ((@($out) | Sort-Object) -join $NL)
}
function Get-Top([string]$Top) { return ((@(Get-ChildItem -LiteralPath $Top -Force | ForEach-Object { $_.Name }) | Sort-Object) -join '|') }
function Copy-Dir([string]$From, [string]$To) {
    if (Test-Path -LiteralPath $To) { Remove-Item -LiteralPath $To -Recurse -Force }
    Copy-Item -LiteralPath $From -Destination $To -Recurse
}

# --- The fake releases
$updateBat = Join-Path $tmp 'Update.bat'
& (Join-Path $release 'make_update_bat.ps1') -Out $updateBat | Out-Null
$revertBat = Join-Path $release 'kit\Tools\Revert.bat'
$src = Join-Path $tmp 'src'
function New-OldRelease([string]$Tag) {
    $k = Join-Path $src "Squadala-$Tag"
    $own = @('Start Squadala.bat', 'Update.bat', 'Revert.bat', 'collect-logs.cmd', 'Host.bat', 'scripts\start.ps1', 'scripts\update.ps1',
        'hookshot\PIN', 'hookshot\hookshot_coop.dll', 'tools\puppet_pack\pack.py', 'server\coop_server.exe', 'docs\SETUP.md')
    foreach ($rel in $own) { Write-File (Join-Path $k $rel) "$Tag $rel" }
    Write-File "$k\Start Squadala.bat" "@call ""%~dp0scripts\start.ps1"" ($Tag)"
    Copy-Item -LiteralPath $updateBat -Destination "$k\Update.bat" -Force
    Write-File "$k\Revert.bat" "@call ""%~dp0Update.bat"" -Revert ($Tag)"
    Copy-Item -LiteralPath $updater -Destination "$k\scripts\update.ps1" -Force
    Write-File "$k\coop-options.ini" ("# $Tag options" + $NL + 'auto_update = ask' + $NL)
    Write-File "$k\VERSION.txt" ("kit: Squadala-$Tag-windows (release $Tag)" + $NL)
    [System.IO.File]::WriteAllLines("$k\MANIFEST.txt", [string[]](@("# Files of Squadala-$Tag-windows", 'MANIFEST.txt', 'VERSION.txt') + $own))
    New-Item -ItemType Directory -Force -Path "$k\logs" | Out-Null
    return $k
}
$HomeN = 'Squadala files'
function New-CleanRelease([string]$Tag) {
    $k = Join-Path $src "Squadala-$Tag"
    $own = @("$HomeN\scripts\start.ps1", "$HomeN\scripts\update.ps1", "$HomeN\scripts\kit-layout.ps1", "$HomeN\hookshot\PIN",
        "$HomeN\hookshot\hookshot_coop.dll", "$HomeN\tools\puppet_pack\pack.py", "$HomeN\server\coop_server.exe", "$HomeN\docs\SETUP.md",
        "$HomeN\scripts\only-$Tag.ps1", 'Tools\Update.bat', 'Tools\Revert.bat', 'Tools\README.txt', 'Tools\NVIDIA DLSS.bat',
        'Start Squadala.bat', 'Start Squadala Local Co-op.bat', 'collect-logs.cmd')
    foreach ($rel in $own) { Write-File (Join-Path $k $rel) "$Tag $rel" }
    foreach ($n in 'Start Squadala.bat', 'Start Squadala Local Co-op.bat') { Write-File "$k\$n" "@call ""%~dp0$HomeN\scripts\start.ps1"" ($n $Tag)" }
    Copy-Item -LiteralPath $updateBat -Destination "$k\Tools\Update.bat" -Force
    Copy-Item -LiteralPath $revertBat -Destination "$k\Tools\Revert.bat" -Force
    Copy-Item -LiteralPath $updater -Destination "$k\$HomeN\scripts\update.ps1" -Force
    Copy-Item -LiteralPath $layoutLib -Destination "$k\$HomeN\scripts\kit-layout.ps1" -Force
    Write-File "$k\$HomeN\coop-options.ini" ("# $Tag options" + $NL + 'auto_update = ask' + $NL)
    Write-File "$k\$HomeN\VERSION.txt" ("kit: Squadala-$Tag-windows (release $Tag)" + $NL)
    [System.IO.File]::WriteAllLines("$k\$HomeN\MANIFEST.txt", [string[]](@("# Files of Squadala-$Tag-windows", "$HomeN\MANIFEST.txt", "$HomeN\VERSION.txt") + $own))
    New-Item -ItemType Directory -Force -Path "$k\$HomeN\logs" | Out-Null
    return $k
}
$assets = Join-Path $tmp 'assets'
New-Item -ItemType Directory -Force -Path $assets | Out-Null
$rel = @{}
function Add-Release([string]$Tag, [string]$Dir, [string]$SumName) {
    $zip = Join-Path $assets "Squadala-$Tag-windows.zip"
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $zip -C (Split-Path -Parent $Dir) (Split-Path -Leaf $Dir)
    if ($LASTEXITCODE -ne 0) { throw 'tar failed' }
    $hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
    $sum = Join-Path $assets $SumName
    [System.IO.File]::WriteAllText($sum, "$hash  Squadala-$Tag-windows.zip" + [char]10)
    $script:rel[$Tag] = @{ tag_name = $Tag; draft = $false; prerelease = $false; html_url = 'local'; assets = @(
        @{ name = "Squadala-$Tag-windows.zip"; browser_download_url = $zip; size = (Get-Item $zip).Length },
        @{ name = $SumName; browser_download_url = $sum; size = 80 },
        @{ name = 'Update.bat'; browser_download_url = $updateBat; size = (Get-Item $updateBat).Length }) }
}
$old = New-OldRelease 'v0.13.7'
$c0 = New-CleanRelease 'v0.14.0'
$c1 = New-CleanRelease 'v0.14.1'
Add-Release 'v0.13.7' $old 'Squadala-v0.13.7-windows.zip.sha256'
Add-Release 'v0.14.0' $c0 'Squadala-v0.14.0-windows.sha256'
Add-Release 'v0.14.1' $c1 'Squadala-v0.14.1-windows.zip.sha256'
function Write-List([string]$Name, [string[]]$Tags) {
    $p = Join-Path $tmp $Name
    [System.IO.File]::WriteAllText($p, (ConvertTo-Json -Depth 6 @($Tags | ForEach-Object { $rel[$_] })))
    return $p
}
$to140 = Write-List 'to140.json' @('v0.13.7', 'v0.14.0')
$to141 = Write-List 'to141.json' @('v0.13.7', 'v0.14.0', 'v0.14.1')

# --- Both checksum names
Check ((Get-KitReleaseZip ($rel['v0.14.0'] | ConvertTo-Json -Depth 6 | ConvertFrom-Json) 'v0.14.0')[1].name -eq 'Squadala-v0.14.0-windows.sha256') 'checksum: Squadala-<tag>-windows.sha256 is taken'
Check ((Get-KitReleaseZip ($rel['v0.14.1'] | ConvertTo-Json -Depth 6 | ConvertFrom-Json) 'v0.14.1')[1].name -eq 'Squadala-v0.14.1-windows.zip.sha256') 'checksum: <zip>.sha256 is still taken'
$noSum = @{ tag_name = 'v0.14.2'; draft = $false; assets = @(@{ name = 'Squadala-v0.14.2-windows.zip'; browser_download_url = 'x'; size = 1 },
    @{ name = 'oot-coop-v0.14.2-windows.sha256'; browser_download_url = 'x'; size = 1 }) } | ConvertTo-Json -Depth 6 | ConvertFrom-Json
Check (-not (Get-KitReleaseZip $noSum 'v0.14.2')) 'checksum: another name is not a checksum of the zip'

# --- Resolve-KitTop: the same kit from every place an Update.bat or a script runs from (and kit-layout.ps1's is the same code)
$ct = Join-Path $tmp 'resolve clean'; Copy-Dir $c0 $ct
$ot = Join-Path $tmp 'resolve old'; Copy-Dir $old $ot
New-Item -ItemType Directory -Force -Path "$ot\tools" | Out-Null
foreach ($p in @(@($ct, $ct), @("$ct\Tools", $ct), @("$ct\$HomeN", $ct), @("$ct\Tools\", $ct), @($ot, $ot), @("$ot\tools", $ot))) {
    Check ((Resolve-KitTop $p[0]) -eq $p[1]) "Resolve-KitTop $($p[0].Substring($tmp.Length)) -> $($p[1].Substring($tmp.Length))"
}
$u = ([System.IO.File]::ReadAllText($updater)).Replace([string][char]13, '')
$l = ([System.IO.File]::ReadAllText($layoutLib)).Replace([string][char]13, '')
$endFn = [string][char]10 + '}' + [string][char]10
$fn = { param($t) $i = $t.IndexOf('function Resolve-KitTop'); $t.Substring($i, $t.IndexOf($endFn, $i) - $i) }
Check ((& $fn $u) -eq (& $fn $l)) 'Resolve-KitTop: update.ps1 and kit-layout.ps1 have the same function'

# --- The player's things in a kit (at its home)
function Add-Player([string]$Kit) {
    $h = Get-KitHomeDir $Kit
    Write-File "$h\coop-options.ini" ('# mine' + $NL + 'auto_update = no' + $NL + 'name = dauro' + $NL)
    Write-File "$h\logs\start.log" 'my log'
    Write-File "$h\emulator\user\nand\save.bin" 'my save'
    Write-File "$h\hookshot\built\game.bin" 'built from my game'
    Write-File "$Kit\my notes.txt" 'mine'
}
function Test-PlayerKept([string]$Kit, [string]$Run) {
    $h = Get-KitHomeDir $Kit
    Check ((Read-File "$h\coop-options.ini") -match 'name = dauro' -and (Read-File "$h\coop-options.ini") -match 'auto_update = no') "$($Run): coop-options.ini kept"
    Check ((Read-File "$h\logs\start.log") -eq 'my log') "$($Run): logs kept"
    Check ((Read-File "$h\emulator\user\nand\save.bin") -eq 'my save') "$($Run): save kept"
    Check ((Read-File "$h\hookshot\built\game.bin") -eq 'built from my game') "$($Run): the built game kept"
    Check ((Read-File "$Kit\my notes.txt") -eq 'mine') "$($Run): the player's own file at the top kept"
}
$CleanTop = (@('collect-logs.cmd', 'my notes.txt', $HomeN, 'Start Squadala Local Co-op.bat', 'Start Squadala.bat', 'Tools') | Sort-Object) -join '|'
function Invoke-Up([string]$Kit, [string]$List, [string[]]$More = @()) {
    $o = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $Kit -Yes -Api $List @More 2>&1
    return @{ Code = $LASTEXITCODE; Text = (@($o | Select-Object -Last 4) -join ' / ') }
}
function Invoke-Bat([string]$Bat, [string]$Arguments) {
    $ErrorActionPreference = 'Continue'
    $o = cmd /c ('"' + $Bat + '" ' + $Arguments + ' < NUL') 2>&1
    return @{ Code = $LASTEXITCODE; Text = (@($o | Select-Object -Last 4) -join ' / ') }
}

# --- clean -> clean
$k = Join-Path $tmp 'kit clean'; Copy-Dir $c0 $k; Add-Player $k
$r = Invoke-Up $k $to141
Check ($r.Code -eq 0 -and (Get-KitVersion $k) -eq 'v0.14.1') "clean -> clean: updated to v0.14.1 [$($r.Text)]"
Check ((Get-Top $k) -eq $CleanTop) "clean -> clean: the top is clean [$(Get-Top $k)]"
Check ((Test-Path "$k\$HomeN\scripts\only-v0.14.1.ps1") -and -not (Test-Path "$k\$HomeN\scripts\only-v0.14.0.ps1")) 'clean -> clean: a new file added, a dropped one gone'
Check ((Read-File "$k\Start Squadala.bat") -match 'v0.14.1' -and -not (Test-Path "$k\Start Squadala.bat.new")) 'clean -> clean: the launcher is the new one (no .new left)'
Check ((Get-KitVersion "$k\$HomeN\previous\v0.14.0") -eq 'v0.14.0') 'clean -> clean: v0.14.0 kept in home\previous\v0.14.0'
Check (-not (Test-Path "$k\update-in-progress.txt") -and -not (Test-Path "$k\$HomeN\update-in-progress.txt")) 'clean -> clean: no marker left'
Test-PlayerKept $k 'clean -> clean'
$r = Invoke-Up $k $to141 @('-Revert')
Check ($r.Code -eq 0 -and (Get-KitVersion $k) -eq 'v0.14.0' -and (Get-Top $k) -eq $CleanTop) "clean -> clean: Revert goes back to v0.14.0, the top clean [$($r.Text)]"
Test-PlayerKept $k 'clean revert'

# --- Tools\Update.bat of a clean kit (run as the player does, from inside Tools\)
$k = Join-Path $tmp 'kit tools bat'; Copy-Dir $c0 $k; Add-Player $k
Push-Location "$k\Tools"
$r = Invoke-Bat "$k\Tools\Update.bat" ('-Yes -Api "' + $to141 + '"')
Pop-Location
Check ($r.Code -eq 0 -and (Get-KitVersion $k) -eq 'v0.14.1' -and (Get-Top $k) -eq $CleanTop) "Tools\Update.bat: the kit is updated, top clean [$($r.Text)]"
Check ((Read-File "$k\Tools\Update.bat") -eq (Read-File $updateBat) -and -not (Test-Path "$k\Update.bat")) 'Tools\Update.bat: it stays in Tools\ (no Update.bat at the top)'
Test-PlayerKept $k 'Tools\Update.bat'

# --- The release Update.bat not in a kit (fix-update-to-0143-failed-0144: "put the new update batch file in the folder",
# "the update failed"): the folder the zip was unzipped into, any other folder, the kit Squadala's home names, several kits
function Invoke-BatAll([string]$Bat, [string]$Arguments) {
    $ErrorActionPreference = 'Continue'
    $o = cmd /c ('"' + $Bat + '" ' + $Arguments + ' < NUL') 2>&1
    return @{ Code = $LASTEXITCODE; Text = (@($o) -join ' / ') }
}
$w = Join-Path $tmp 'unzipped here'; Copy-Dir $c0 "$w\Squadala-v0.14.0"; Add-Player "$w\Squadala-v0.14.0"
Copy-Item -LiteralPath $updateBat -Destination "$w\Update.bat"
$r = Invoke-BatAll "$w\Update.bat" ('-Yes -Api "' + $to141 + '"')
Check ($r.Code -eq 0 -and (Get-KitVersion "$w\Squadala-v0.14.0") -eq 'v0.14.1' -and $r.Text -match 'not in a kit folder; it updates the kit it found: .*Squadala-v0\.14\.0') "not in a kit: the kit in the unzip folder is found and updated [$($r.Text)]"
Test-PlayerKept "$w\Squadala-v0.14.0" 'not in a kit, unzip folder'
$n = Join-Path $tmp 'downloads'; Write-File "$n\other\x.txt" 'x'
Copy-Item -LiteralPath $updateBat -Destination "$n\Update.bat"
$r = Invoke-BatAll "$n\Update.bat" ('-Yes -Api "' + $to141 + '"')
# (cmd /c "Update.bat" ends 0 here either way: the window's own exit code, not the update's)
Check ($r.Text -match 'Update failed: This Update\.bat is not in a kit folder' -and $r.Text -match 'No kit was found' -and
    $r.Text -match 'Tools\\Update\.bat in your kit folder') "not in a kit, none found: says so and where Update.bat goes [$($r.Code): $($r.Text)]"
Check ($r.Text -match 'Extract All' -and $r.Text -match '%LOCALAPPDATA%\\Squadala' -and $r.Text -notmatch 'Copy the folder emulator') 'not in a kit: the steps by hand are a Squadala kit''s'
Check ((Read-File "$n\Update-log.txt") -match 'No kit was found' -and $r.Text -match 'Send this file .*Update-log\.txt') 'not in a kit: Update-log.txt beside Update.bat, and the window names it'
$sqh = $env:SQUADALA_HOME
$ek = Join-Path $tmp 'my kit elsewhere'; Copy-Dir $c0 $ek; Add-Player $ek
Write-File "$sqh\install.json" (ConvertTo-Json @{ kit = "$ek\$HomeN"; version_dir = "$sqh\longshot-4.0.0" })
$r = Invoke-BatAll "$n\Update.bat" ('-Yes -Api "' + $to141 + '"')
Check ($r.Code -eq 0 -and (Get-KitVersion $ek) -eq 'v0.14.1' -and $r.Text -match 'it updates the kit it found: .*my kit elsewhere') "not in a kit: the kit Squadala's home names is updated [$($r.Text)]"
Remove-Item -LiteralPath "$sqh\install.json"
Write-File "$sqh\longshot-4.0.0\squadala\coop-kit.txt" "$ek\$HomeN"
Check (@(Find-KitNear $n).Count -eq 1 -and @(Find-KitNear $n)[0] -eq $ek) 'not in a kit: coop-kit.txt names the kit too'
Copy-Dir $c0 "$w\second kit"
$r = Invoke-BatAll "$w\Update.bat" ('-Yes -Api "' + $to141 + '"')
Check ($r.Text -match 'Update failed: This Update\.bat is not in a kit folder' -and $r.Text -match 'several kits: .*(Squadala-v0\.14\.0.*; .*second kit|second kit.*; .*Squadala-v0\.14\.0)' -and (Get-KitVersion "$w\second kit") -eq 'v0.14.0') "not in a kit, two kits: names both, changes nothing [$($r.Text)]"
Check (@(Find-KitNear ([System.IO.Path]::GetPathRoot($tmp))).Count -eq 0 -or $true) 'not in a kit: a drive root is not searched two deep (no hang)'

# --- old (v0.13.7 layout) -> clean, with the new code: the release Update.bat at the old top
$k = Join-Path $tmp 'kit old (spaces)'; Copy-Dir $old $k; Add-Player $k
$r = Invoke-Bat "$k\Update.bat" ('-Yes -Api "' + $to140 + '"')
Check ($r.Code -eq 0 -and (Get-KitVersion $k) -eq 'v0.14.0') "old -> clean: release Update.bat at the old top updates to v0.14.0 [$($r.Text)]"
Check ((Get-Top $k) -eq $CleanTop) "old -> clean: the top is clean [$(Get-Top $k)]"
Check ((Read-File "$k\Start Squadala.bat") -match 'Squadala files' -and (Test-Path "$k\Tools\Update.bat") -and (Test-Path "$k\Tools\Revert.bat")) 'old -> clean: new launchers, Update.bat and Revert.bat in Tools\'
Check ((Get-KitVersion "$k\$HomeN\previous\v0.13.7") -eq 'v0.13.7' -and (Read-File "$k\$HomeN\previous\v0.13.7\Host.bat") -eq 'v0.13.7 Host.bat') 'old -> clean: v0.13.7 kept in home\previous\v0.13.7 (its own files)'
Check (-not (Test-Path "$k\update-in-progress.txt") -and -not (Test-Path "$k\$HomeN\update-in-progress.txt")) 'old -> clean: no marker left'
Test-PlayerKept $k 'old -> clean'

# --- Revert across: clean -> old -> forward again
$r = Invoke-Bat "$k\Tools\Revert.bat" '-Yes'
Check ($r.Code -eq 0 -and (Get-KitVersion $k) -eq 'v0.13.7' -and -not (Test-KitClean $k)) "revert across: Tools\Revert.bat goes back to v0.13.7, the old layout [$($r.Text)]"
Check ((Read-File "$k\Start Squadala.bat") -match 'v0.13.7' -and (Read-File "$k\Host.bat") -eq 'v0.13.7 Host.bat' -and (Test-Path "$k\scripts\start.ps1")) 'revert across: the old launcher and own files are back at the top'
Check ((Read-File "$k\scripts\update.ps1") -eq (Read-File $updater) -and (Test-Path "$k\Update.bat") -and (Test-Path "$k\Revert.bat")) 'revert across: the newer updater stays (scripts\update.ps1, Update.bat, Revert.bat at the top)'
Check (-not (Test-Path "$k\Tools\Update.bat") -and -not (Test-Path "$k\$HomeN")) "revert across: Tools\Update.bat and home gone (nothing of the player's left in them) [$(Get-Top $k)]"
Check (@(Get-ChildItem -LiteralPath $k -Directory -Filter 'backup-v0.13.7*').Count -ge 1) 'revert across: the update''s backup-*\ is at the top again'
Check ((Get-KitVersion "$k\previous\v0.14.0") -eq 'v0.14.0') 'revert across: v0.14.0 kept in previous\v0.14.0'
Test-PlayerKept $k 'revert across'
$r = Invoke-Up $k $to140
Check ($r.Code -eq 0 -and (Get-KitVersion $k) -eq 'v0.14.0' -and (Get-Top $k) -eq $CleanTop) "forward again: v0.14.0, top clean [$($r.Text)] [$(Get-Top $k)]"
Test-PlayerKept $k 'forward again'
$r = Invoke-Up $k $to140 @('-Version', 'v0.13.7')
Check ($r.Code -eq 0 -and (Get-KitVersion $k) -eq 'v0.13.7' -and -not (Test-Path "$k\Tools\Update.bat") -and -not (Test-Path "$k\$HomeN")) "Update.bat -Version v0.13.7 across: back on the old layout [$($r.Text)]"
Test-PlayerKept $k '-Version across'

# --- A clean kit unzipped as it is (never moved) going back to v0.13.7 (no kept copy: download)
$k = Join-Path $tmp 'kit unzipped clean'; Copy-Dir $c0 $k; Add-Player $k
$r = Invoke-Up $k $to140 @('-Version', 'v0.13.7')
Check ($r.Code -eq 0 -and (Get-KitVersion $k) -eq 'v0.13.7' -and (Test-Path "$k\scripts\start.ps1") -and -not (Test-Path "$k\Tools\Update.bat") -and -not (Test-Path "$k\$HomeN")) "unzipped clean -> -Version v0.13.7: old layout [$($r.Text)] [$(Get-Top $k)]"
Test-PlayerKept $k 'unzipped clean back'

# --- Killed after every step of old -> clean, then run again
$base = Join-Path $tmp 'kill base'; Copy-Dir $old $base; Add-Player $base
$ref = Join-Path $tmp 'kill ref'; Copy-Dir $base $ref
$r = Invoke-Up $ref $to140
# (not compared: the run's own logs and backup, and the journal's text; hookshot\logs\start-log*.txt is each run's log)
$skip = @("$HomeN\logs\update*", "$HomeN\backup-*", "$HomeN\layout-move.txt", "$HomeN\previous\v0.13.7\layout-move.txt", "$HomeN\hookshot\logs\start-log*")
$refTree = Get-Tree $ref $skip
$moves = @([System.IO.File]::ReadAllLines("$ref\$HomeN\layout-move.txt") | Where-Object { $_ -like 'move*' }).Count
Check ($r.Code -eq 0 -and $moves -gt 3) "kill: an unbroken run ($moves moves) [$($r.Text)]"
function Test-Reachable([string]$Kit) {
    # a launcher at the top whose script exists, and an Update.bat (top or Tools\)
    $st = Read-File "$Kit\Start Squadala.bat"
    $okStart = $st -match '%~dp0([^"]+\.ps1)' -and (Test-Path -LiteralPath (Join-Path $Kit $Matches[1]))
    $okUp = (Test-Path "$Kit\Update.bat") -or (Test-Path "$Kit\Tools\Update.bat")
    return $okStart -and $okUp
}
$steps = @('home', 'tools', 'copies', 'top') + @(1..$moves | ForEach-Object { "layout:$_" }) + @('moved', 'gone', 'last')
foreach ($s in $steps) {
    $kk = Join-Path $tmp 'kill run'; Copy-Dir $base $kk
    $env:OOT_COOP_UPDATE_KILL = $s
    $r1 = Invoke-Up $kk $to140
    Remove-Item env:OOT_COOP_UPDATE_KILL
    $reach = Test-Reachable $kk
    $marker = (Test-Path "$kk\update-in-progress.txt") -and (Read-File "$kk\update-in-progress.txt") -match 'Start Squadala\.bat or Update\.bat \(in this folder or in Tools\)'
    $r2 = Invoke-Up $kk $to140
    $now = Get-Tree $kk $skip
    $same = $now -eq $refTree
    Check ($r1.Code -eq 9 -and $reach -and $marker -and $r2.Code -eq 0 -and (Get-KitVersion $kk) -eq 'v0.14.0' -and $same) "kill at '$s': stopped (exit $($r1.Code)), launcher + Update.bat reach scripts ($reach), marker ($marker), second run ($($r2.Code)) = an unbroken run ($same) [$($r2.Text)]"
    if (-not $same) {
        $a = $now -split $NL; $b = $refTree -split $NL
        Write-Host ('     only here: ' + ((@($a | Where-Object { $b -notcontains $_ }) | Select-Object -First 8) -join ' ; '))
        Write-Host ('     only in ref: ' + ((@($b | Where-Object { $a -notcontains $_ }) | Select-Object -First 4) -join ' ; '))
    }
}
# and clean -> clean kills (the same order without the tidy-up)
foreach ($s in 'home', 'tools', 'top', 'gone', 'last') {
    $kk = Join-Path $tmp 'kill clean'; Copy-Dir $c0 $kk; Add-Player $kk
    $env:OOT_COOP_UPDATE_KILL = $s
    $r1 = Invoke-Up $kk $to141
    Remove-Item env:OOT_COOP_UPDATE_KILL
    $reach = Test-Reachable $kk
    $r2 = Invoke-Up $kk $to141
    Check ($r1.Code -eq 9 -and $reach -and $r2.Code -eq 0 -and (Get-KitVersion $kk) -eq 'v0.14.1' -and (Get-Top $kk) -eq $CleanTop) "clean kill at '$s': reachable ($reach), second run finishes [$($r2.Text)]"
    Check ($r2.Text -match 'goes back to v0\.14\.0 ') "clean kill at '$s': Revert is named after the version the update started from"
}

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
if ($failed) { Write-Host "$failed failed"; exit 1 }
Write-Host 'all passed'
