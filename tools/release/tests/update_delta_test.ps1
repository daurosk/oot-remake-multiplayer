# Row bs-13 (design-build-seconds-0144 3.11): the changed-files update (tools/release/make_update_delta.ps1 and
# tools/release/kit/scripts/update.ps1's Get-KitDeltaKit).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\update_delta_test.ps1
# Fake clean releases (no network, no game): v0.14.3 and v0.15.0 (some files changed, one added, one dropped). Checks:
# the delta zip holds only what changed (plus coop-options.ini and FILES.sha256); a v0.14.3 kit takes it and ends with
# the same tree as the whole-zip update; the player's files kept; each fallback (opt-out by coop-options.ini or
# OOT_COOP_UPDATE_WHOLE, a kit file the player changed, a damaged delta, a delta whose content is not its list, a kit of
# another version) takes the whole zip and still updates; times both ways. Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$release = Split-Path -Parent $PSScriptRoot
$updater = Join-Path $release 'kit\scripts\update.ps1'
$layoutLib = Join-Path $release 'kit\scripts\kit-layout.ps1'
$maker = Join-Path $release 'make_update_delta.ps1'
. $updater -NoRun

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('kit delta test ' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $tmp | Out-Null
$ps = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
$env:OOT_COOP_SHORTCUT_DIRS = Join-Path $tmp 'links'
$env:OOT_COOP_STEAM_DIR = Join-Path $tmp 'no steam'
$env:OOT_COOP_VERIFY_NO_AUTH_CHECK = '1'
Remove-Item env:OOT_COOP_UPDATE_KILL, env:OOT_COOP_UPDATE_WHOLE -ErrorAction SilentlyContinue
$NL = [Environment]::NewLine
$LF = [string][char]10
$HomeN = 'Squadala files'

function Write-File([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Text)
}
function Read-File([string]$Path) { if (Test-Path -LiteralPath $Path -PathType Leaf) { [System.IO.File]::ReadAllText($Path) } else { '<none>' } }
# Files and folders with their SHA-256, minus the update's own leftovers (backup-*: the delta backs up only what changed;
# the start log of the run).
function Get-Tree([string]$Dir) {
    $base = [System.IO.Path]::GetFullPath($Dir).TrimEnd('\') + '\'
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $out = foreach ($i in @(Get-ChildItem -LiteralPath $Dir -Recurse -Force)) {
        $rel = $i.FullName.Substring($base.Length)
        if ($rel -like "$HomeN\backup-*" -or $rel -like "$HomeN\hookshot\logs*") { continue }
        if ($i.PSIsContainer) { "D $rel" } else { "F $rel " + [BitConverter]::ToString($sha.ComputeHash([System.IO.File]::ReadAllBytes($i.FullName))) }
    }
    return ((@($out) | Sort-Object) -join $NL)
}

# --- The fake releases: a kit about the real one's size (2 MB "module", 1 MB "server", 200 small files)
$updateBat = Join-Path $tmp 'Update.bat'
& (Join-Path $release 'make_update_bat.ps1') -Out $updateBat | Out-Null
$revertBat = Join-Path $release 'kit\Tools\Revert.bat'
$src = Join-Path $tmp 'src'
$rnd = New-Object System.Random 13
function Get-Bytes([int]$N) { $b = New-Object byte[] $N; $rnd.NextBytes($b); return ,$b }
$dllOld = Get-Bytes 2MB; $srvBytes = Get-Bytes 1MB
function New-CleanRelease([string]$Tag, [bool]$Newer) {
    $k = Join-Path $src "Squadala-$Tag"
    $own = @("$HomeN\scripts\start.ps1", "$HomeN\scripts\update.ps1", "$HomeN\scripts\kit-layout.ps1", "$HomeN\hookshot\PIN",
        "$HomeN\hookshot\hookshot_coop.dll", "$HomeN\server\coop_server.exe", "$HomeN\docs\SETUP.md",
        "$HomeN\scripts\only-$Tag.ps1", 'Tools\Update.bat', 'Tools\Revert.bat', 'Tools\README.txt',
        'Start Squadala.bat', 'Start Squadala Local Co-op.bat', 'collect-logs.cmd')
    foreach ($rel in $own) { Write-File (Join-Path $k $rel) "$rel (same in both)" }
    foreach ($i in 1..200) { $own += "$HomeN\tools\puppet_pack\data\part$i.txt"; Write-File "$k\$HomeN\tools\puppet_pack\data\part$i.txt" ("part $i " * 40) }
    Write-File "$k\$HomeN\scripts\only-$Tag.ps1" "only $Tag"
    if ($Newer) { Write-File "$k\$HomeN\scripts\start.ps1" 'start (changed in the newer one)'; Write-File "$k\$HomeN\tools\puppet_pack\data\part7.txt" 'part 7 changed' }
    foreach ($n in 'Start Squadala.bat', 'Start Squadala Local Co-op.bat') { Write-File "$k\$n" "@call ""%~dp0$HomeN\scripts\start.ps1"" ($n)" }
    Copy-Item -LiteralPath $updateBat -Destination "$k\Tools\Update.bat" -Force
    Copy-Item -LiteralPath $revertBat -Destination "$k\Tools\Revert.bat" -Force
    Copy-Item -LiteralPath $updater -Destination "$k\$HomeN\scripts\update.ps1" -Force
    Copy-Item -LiteralPath $layoutLib -Destination "$k\$HomeN\scripts\kit-layout.ps1" -Force
    $dll = [byte[]]$dllOld.Clone()
    if ($Newer) { $dll[100] = $dll[100] -bxor 1 }
    [System.IO.File]::WriteAllBytes("$k\$HomeN\hookshot\hookshot_coop.dll", $dll)
    [System.IO.File]::WriteAllBytes("$k\$HomeN\server\coop_server.exe", $srvBytes)
    Write-File "$k\$HomeN\coop-options.ini" ('# options' + $NL + 'auto_update = ask' + $NL)
    Write-File "$k\$HomeN\VERSION.txt" ("kit: Squadala-$Tag-windows (release $Tag)" + $NL)
    [System.IO.File]::WriteAllLines("$k\$HomeN\MANIFEST.txt", [string[]](@("# Files of Squadala-$Tag-windows", "$HomeN\MANIFEST.txt", "$HomeN\VERSION.txt") + $own))
    New-Item -ItemType Directory -Force -Path "$k\$HomeN\logs" | Out-Null
    return $k
}
$assets = Join-Path $tmp 'assets'
New-Item -ItemType Directory -Force -Path $assets | Out-Null
function Add-Zip([string]$Dir, [string]$Zip) {
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $Zip -C (Split-Path -Parent $Dir) (Split-Path -Leaf $Dir)
    if ($LASTEXITCODE -ne 0) { throw 'tar failed' }
    $h = (Get-FileHash -LiteralPath $Zip -Algorithm SHA256).Hash.ToLowerInvariant()
    [System.IO.File]::WriteAllText(($Zip -replace '\.zip$', '.sha256'), "$h  $(Split-Path -Leaf $Zip)" + $LF)
}
$c3 = New-CleanRelease 'v0.14.3' $false
$c4 = New-CleanRelease 'v0.15.0' $true
$z3 = Join-Path $assets 'Squadala-v0.14.3-windows.zip'; Add-Zip $c3 $z3
$z4 = Join-Path $assets 'Squadala-v0.15.0-windows.zip'; Add-Zip $c4 $z4
$dz = Join-Path $assets 'Squadala-v0.15.0-windows-from-v0.14.3.zip'
$ds = Join-Path $assets 'Squadala-v0.15.0-windows-from-v0.14.3.sha256'
& $ps -NoProfile -ExecutionPolicy Bypass -File $maker -Kit $c4 -BaseZip $z3 -Out $dz -Sum $ds | Out-Null
Check ($LASTEXITCODE -eq 0 -and (Test-Path $dz) -and (Test-Path $ds)) 'make_update_delta.ps1 makes the zip and its .sha256'

# --- What the delta holds
Add-Type -AssemblyName System.IO.Compression.FileSystem
$za = [System.IO.Compression.ZipFile]::OpenRead($dz)
$names = @($za.Entries | Where-Object { -not $_.FullName.EndsWith('/') } | ForEach-Object { $_.FullName.Replace('\', '/') } | Sort-Object)
$za.Dispose()
$want = @('FILES.sha256', "Squadala-v0.15.0/$HomeN/MANIFEST.txt", "Squadala-v0.15.0/$HomeN/VERSION.txt", "Squadala-v0.15.0/$HomeN/coop-options.ini",
    "Squadala-v0.15.0/$HomeN/hookshot/hookshot_coop.dll", "Squadala-v0.15.0/$HomeN/scripts/only-v0.15.0.ps1", "Squadala-v0.15.0/$HomeN/scripts/start.ps1",
    "Squadala-v0.15.0/$HomeN/tools/puppet_pack/data/part7.txt") | Sort-Object
Check (($names -join '|') -ceq ($want -join '|')) "the delta holds only the changed, new and coop-options.ini files [$($names -join ', ')]"
# (the fake module is random bytes and changed, so it is most of both zips; the 1 MB server and 200 files are not in the delta)
Check ((Get-Item $dz).Length -lt (Get-Item $z4).Length - 900KB) ("the delta is smaller: {0:N0} KB vs the whole {1:N0} KB" -f ((Get-Item $dz).Length / 1KB), ((Get-Item $z4).Length / 1KB))
$fl = Join-Path $tmp 'fl'; New-Item -ItemType Directory -Path $fl | Out-Null
& "$env:SystemRoot\System32\tar.exe" -x -f $dz -C $fl 'FILES.sha256'
$list = Read-KitFileList (Join-Path $fl 'FILES.sha256')
Check ($list.From -eq 'v0.14.3' -and $list.To -eq 'v0.15.0') 'FILES.sha256: from v0.14.3 to v0.15.0'
Check ($list.Files.Count -eq @(Get-ChildItem -LiteralPath $c4 -Recurse -File -Force).Count) "FILES.sha256 names every file of the whole kit ($($list.Files.Count))"
Check ($list.Files["$HomeN\server\coop_server.exe"] -eq (Get-KitSha "$c4\$HomeN\server\coop_server.exe")) 'FILES.sha256: the SHA-256 of a file'
Write-File "$tmp\badlist.txt" ('# from v1 to v2' + $LF + ('0' * 64) + '  ../outside.txt' + $LF)
Check ($(try { [void](Read-KitFileList "$tmp\badlist.txt"); $false } catch { $_.Exception.Message -match 'outside' })) 'FILES.sha256: a path outside the kit is refused'

# --- The release lists
function Asset([string]$Path) { @{ name = (Split-Path -Leaf $Path); browser_download_url = $Path; size = (Get-Item $Path).Length } }
$r3 = @{ tag_name = 'v0.14.3'; draft = $false; prerelease = $false; html_url = 'local'; assets = @((Asset $z3), (Asset ($z3 -replace '\.zip$', '.sha256'))) }
function Write-List([string]$Name, [object[]]$Extra) {
    $r4 = @{ tag_name = 'v0.15.0'; draft = $false; prerelease = $false; html_url = 'local'; assets = @((Asset $z4), (Asset ($z4 -replace '\.zip$', '.sha256')), (Asset $updateBat)) + @($Extra) }
    $p = Join-Path $tmp $Name
    [System.IO.File]::WriteAllText($p, (ConvertTo-Json -Depth 6 @($r3, $r4)))
    return $p
}
$withDelta = Write-List 'delta.json' @((Asset $dz), (Asset $ds))
$noDelta = Write-List 'whole.json' @()
$pick = Select-KitRelease ([System.IO.File]::ReadAllText($withDelta) | ConvertFrom-Json)
Check ($pick.Tag -eq 'v0.15.0' -and $pick.Zip -eq $z4) 'the whole zip is still the one Select-KitRelease names'
$gd = Get-KitReleaseDelta $pick 'v0.14.3'
Check ($gd -and $gd.Zip -eq $dz -and $gd.Sum -eq $ds) 'Get-KitReleaseDelta: the delta for a v0.14.3 kit'
Check (-not (Get-KitReleaseDelta $pick 'v0.14.2')) 'Get-KitReleaseDelta: none for a kit of another version'
Check (-not (Get-KitReleaseDelta (Select-KitRelease ([System.IO.File]::ReadAllText($noDelta) | ConvertFrom-Json)) 'v0.14.3')) 'Get-KitReleaseDelta: none when the release has none'
Check (@($pick.Assets | Where-Object { $_.name -like '*-from-*' -and $_.name -match '^(Squadala|oot-coop)-v0\.14\.4(-windows)?\.zip$' }).Count -eq 0) 'the -from- zip has none of the names an older updater takes'

# --- Updates
function Add-Player([string]$Kit) {
    $h = Get-KitHomeDir $Kit
    Write-File "$h\coop-options.ini" ('# mine' + $NL + 'auto_update = no' + $NL + 'name = dauro' + $NL)
    Write-File "$h\logs\start.log" 'my log'
    Write-File "$h\hookshot\built\game.bin" 'built from my game'
    Write-File "$Kit\my notes.txt" 'mine'
}
function New-Kit([string]$Name) {
    $k = Join-Path $tmp $Name
    New-Item -ItemType Directory -Force -Path $k | Out-Null
    & "$env:SystemRoot\System32\tar.exe" -x -f $z3 -C $k
    $k = Join-Path $k 'Squadala-v0.14.3'
    Add-Player $k
    return $k
}
function Invoke-Up([string]$Kit, [string]$List, [hashtable]$Env = @{}) {
    foreach ($e in $Env.Keys) { Set-Item "env:$e" $Env[$e] }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    try { $o = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $Kit -Yes -Api $List 2>&1; $code = $LASTEXITCODE }
    finally { foreach ($e in $Env.Keys) { Remove-Item "env:$e" -ErrorAction SilentlyContinue } }
    $sw.Stop()
    return @{ Code = $code; All = (@($o | ForEach-Object { "$_" }) -join $LF); Text = (@($o | Select-Object -Last 3) -join ' / '); S = $sw.Elapsed.TotalSeconds }
}
function Test-Updated([string]$Kit, [string]$Run, [string]$Prev = 'v0.14.3') {
    $h = Get-KitHomeDir $Kit
    Check ((Get-KitVersion $Kit) -eq 'v0.15.0') "$($Run): the kit is v0.15.0"
    Check ((Read-File "$h\scripts\start.ps1") -eq 'start (changed in the newer one)' -and (Test-Path "$h\scripts\only-v0.15.0.ps1") -and -not (Test-Path "$h\scripts\only-v0.14.3.ps1")) "$($Run): changed and new files in, the dropped one gone"
    Check ((Read-File "$h\coop-options.ini") -match 'name = dauro' -and (Read-File "$h\logs\start.log") -eq 'my log' -and
        (Read-File "$h\hookshot\built\game.bin") -eq 'built from my game' -and (Read-File "$Kit\my notes.txt") -eq 'mine') "$($Run): the player's files kept"
    Check ((Get-KitVersion "$h\previous\$Prev") -eq $Prev -and (Test-KitComplete "$h\previous\$Prev")) "$($Run): $Prev kept whole in previous\ (Revert)"
    Check (-not (Test-Path "$Kit\update-in-progress.txt")) "$($Run): no marker left"
}

$kw = New-Kit 'whole'
$rw = Invoke-Up $kw $noDelta
Check ($rw.Code -eq 0 -and $rw.All -notmatch 'only what changed') "whole zip (no delta in the release) [$($rw.Text)]"
Test-Updated $kw 'whole zip'
$treeWhole = Get-Tree $kw

$kd = New-Kit 'delta'
$rd = Invoke-Up $kd $withDelta
Check ($rd.Code -eq 0 -and $rd.All -match 'Downloading only what changed since v0\.14\.3' -and $rd.All -match 'unchanged files stay' -and $rd.All -notmatch 'whole kit') "delta: taken [$($rd.Text)]"
Test-Updated $kd 'delta'
Check ((Get-Tree $kd) -ceq $treeWhole) 'delta: the same tree as the whole-zip update (files and folders, byte for byte)'
$bk = @(Get-ChildItem -LiteralPath "$kd\$HomeN" -Directory -Filter 'backup-*')
$bkFiles = if ($bk.Count) { @(Get-ChildItem -LiteralPath $bk[0].FullName -Recurse -File).Count } else { -1 }
Check ($bkFiles -ge 1 -and $bkFiles -le 8) "delta: only the changed files went to the backup ($bkFiles)"
$upd = @($rd.All -split $LF | Where-Object { $_ -match 'Updated to' }) -join ''
Check ($upd -match 'Updated to v0\.15\.0: [1-9] files') "delta: only the changed files were written [$upd]"

# Fallbacks: each one says why (or nothing, when it never looks), takes the whole zip, and ends as the whole-zip update.
function Test-Fallback([string]$Name, [string]$List, [scriptblock]$Prep, [hashtable]$Env, [string]$Why, [string]$Prev = 'v0.14.3') {
    $k = New-Kit $Name
    & $Prep $k
    $r = Invoke-Up $k $List $Env
    $said = if ($Why) { $r.All -match $Why -and $r.All -match 'downloading the whole kit' } else { $r.All -notmatch 'only what changed' }
    Check ($r.Code -eq 0 -and $said) "$($Name): the whole zip [$($r.Text)]"
    Test-Updated $k $Name $Prev
    return $k
}
[void](Test-Fallback 'opt-out' $withDelta { param($k) Add-Content -LiteralPath "$k\$HomeN\coop-options.ini" 'update_changed_files = no' } @{} '')
[void](Test-Fallback 'env-whole' $withDelta { param($k) } @{ OOT_COOP_UPDATE_WHOLE = '1' } '')
$kc = Test-Fallback 'changed-file' $withDelta { param($k) Write-File "$k\$HomeN\docs\SETUP.md" 'edited by the player' } @{} 'is not its v0\.14\.3 file'
Check ((Read-File "$kc\$HomeN\docs\SETUP.md") -eq (Read-File "$c4\$HomeN\docs\SETUP.md")) 'changed-file: the whole zip put the kit''s file back'
$bad = Join-Path $assets 'bad\Squadala-v0.15.0-windows-from-v0.14.3.sha256'
Write-File $bad (('0' * 64) + '  x.zip')
$badList = Write-List 'bad.json' @((Asset $dz), (Asset $bad))
[void](Test-Fallback 'damaged' $badList { param($k) } @{} 'damaged')
# A delta whose content is not its list (the right SHA-256 of a wrong zip): refused.
$tw = Join-Path $tmp 'tw'; New-Item -ItemType Directory -Path $tw | Out-Null
& "$env:SystemRoot\System32\tar.exe" -x -f $dz -C $tw
Write-File "$tw\Squadala-v0.15.0\$HomeN\scripts\start.ps1" 'not the listed file'
$tz = Join-Path $assets 'tampered\Squadala-v0.15.0-windows-from-v0.14.3.zip'
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $tz) | Out-Null
& "$env:SystemRoot\System32\tar.exe" -a -c -f $tz -C $tw 'FILES.sha256' 'Squadala-v0.15.0'
$th = (Get-FileHash -LiteralPath $tz -Algorithm SHA256).Hash.ToLowerInvariant()
Write-File ($tz -replace '\.zip$', '.sha256') "$th  x"
$tList = Write-List 'tampered.json' @((Asset $tz), (Asset ($tz -replace '\.zip$', '.sha256')))
[void](Test-Fallback 'tampered' $tList { param($k) } @{} 'not the one its list names')
# A kit of another version: no delta for it in the list, so it never looks.
[void](Test-Fallback 'other-version' $withDelta { param($k)
    $v = Join-Path $k "$HomeN\VERSION.txt"; [System.IO.File]::WriteAllText($v, ([System.IO.File]::ReadAllText($v) -replace 'v0\.14\.3', 'v0.14.2')) } @{} '' 'v0.14.2')

# --- Time (the row's before -> after): the same update both ways, the faster of 3 each
$tw3 = @(); $td3 = @()
foreach ($i in 1..3) {
    $tw3 += (Invoke-Up (New-Kit "time-whole-$i") $noDelta).S
    $td3 += (Invoke-Up (New-Kit "time-delta-$i") $withDelta).S
}
$bw = ($tw3 | Measure-Object -Minimum).Minimum; $bd = ($td3 | Measure-Object -Minimum).Minimum
$mb = (Get-ChildItem -LiteralPath $c4 -Recurse -File | Measure-Object Length -Sum).Sum / 1MB
Write-Host ('TIME update v0.14.3 -> v0.15.0 (fake kit {0:N1} MB, local files): whole zip {1:N2} s, changed files {2:N2} s; download {3:N0} KB -> {4:N0} KB' -f $mb, $bw, $bd, ((Get-Item $z4).Length / 1KB), ((Get-Item $dz).Length / 1KB))

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
if ($failed) { Write-Host "$failed failed"; exit 1 }
Write-Host 'all passed'
