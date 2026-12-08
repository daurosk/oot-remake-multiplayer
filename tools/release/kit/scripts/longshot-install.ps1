# Squadala on the player's Longshot 4 (design-longshot4-install, phase I1, Windows; reports/design-longshot4-install.md).
# Dot-source it (with longshot-find.ps1, coop-ini.ps1, kit-paths.ps1) and call Invoke-SquadalaV4Start, or the steps one by one (tests).
#
# The ONE mechanism (design section 2): Squadala is a version folder of its own, <Squadala home>\longshot-<tag>\ with
# OUR Longshot.exe (v4.0.0 + hookshot/patches-v4), its own profile (<home>\profile, seeded once from the player's), and
# the co-op module in <version>\squadala\ (the bridge loads it there: patch-v4 0027). It builds with
# LONGSHOT_CACHE = the player's own builder cache, so only our changed files are compiled again (p0: 147 s vs 664 s).
# Nothing under a Longshot folder is written (section 4.1); the cache is only named to the builder, never touched.
# I1: the program comes from the kit (longshot4\Longshot.exe + longshot4\squadala-program.json, make_kit_hookshot.ps1
# -Longshot4Program); I2 replaces that source with the release's delta / full download.

$script:SquadalaFreeBytes = 4GB   # program 0.16 + game ~1.5 + pack 1.7 GB (p1-longshot4.md:130), said before anything is written
# The puppet pack made beside the build (phase I6): puppet-pack.ps1's Squadala functions (dot-sourced: functions only).
$script:SquadalaPackScript = Join-Path $PSScriptRoot 'puppet-pack.ps1'
if (Test-Path -LiteralPath $script:SquadalaPackScript) { . $script:SquadalaPackScript }

# The program the kit carries and what it is made from: $null when this kit has no v4 program (the 0.13 start then).
#   { Exe; MadeFor ('v4.0.0', PIN-v4 tag); Bases (released SHA-256s of the Longshot it is made from, PIN-v4) }
function Get-SquadalaProgramSource([string]$Kit) {
    $dir = Join-Path $Kit 'longshot4'
    $exe = Join-Path $dir 'Longshot.exe'
    $info = Read-LongshotJson (Join-Path $dir 'squadala-program.json')
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf) -or -not $info -or -not $info.made_for) { return $null }
    return [pscustomobject]@{
        Exe = $exe; MadeFor = [string]$info.made_for
        Bases = @($info.bases | ForEach-Object { ([string]$_).ToLowerInvariant() })
    }
}

function Read-SquadalaInstallJson([string]$SqHome) { return (Read-LongshotJson (Join-Path $SqHome 'install.json')) }

# install.json: what was found and made (design section 3). Written whole, beside, then moved over the old one.
function Write-SquadalaInstallJson([string]$SqHome, [hashtable]$Values) {
    $path = Join-Path $SqHome 'install.json'
    $tmp = "$path.new"
    $json = ([pscustomobject]$Values | ConvertTo-Json -Depth 4)
    [System.IO.File]::WriteAllText($tmp, $json + "`n", (New-Object System.Text.UTF8Encoding($false)))
    Move-Item -LiteralPath $tmp -Destination $path -Force
}

function Get-SquadalaSha256([string]$Path) { return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }

# Our program into <home>\longshot-<tag>\Longshot.exe: written beside as Longshot.exe.new, checked, then moved over (a
# program that is whole stays until the new one is). Same bytes already there: nothing written. Returns its SHA-256.
# Phase I4 (design 4.4 "Squadala updates", "Repair"):
#   $Known: install.json as the last start left it. When its record of the installed program and of the kit's program
#     (size + time, Get-SquadalaProgramRecord) still matches both files, nothing is hashed (a start in seconds); any
#     difference falls back to the SHA-256 compare.
#   A program that changes keeps the last one a game was built with as Longshot.exe.previous until the new game folder
#     is built (Complete-SquadalaProgram removes it after a good build). Nothing starts or restores it: it is a file
#     for going back by hand only. A second update before a good build keeps the .previous there (the last good one).
#     $script:SquadalaProgramChanged says the installed file was written.
#   -Force (Start Squadala.bat -Repair): no fast check: the installed program's SHA-256 is compared with the kit's,
#     and one that differs (damaged, changed by hand) is written again.
$script:SquadalaProgramChanged = $false
function Install-SquadalaProgram([string]$From, [string]$VersionDir, $Known = $null, [switch]$Force) {
    $script:SquadalaProgramChanged = $false
    New-Item -ItemType Directory -Force -Path $VersionDir | Out-Null
    $to = Join-Path $VersionDir 'Longshot.exe'
    if (-not $Force -and $Known -and $Known.program_sha256 -and (Test-Path -LiteralPath $to -PathType Leaf)) {
        $now = Get-SquadalaProgramRecord $From $to
        $same = $true
        foreach ($k in $now.Keys) { if ("$($Known.$k)" -ne "$($now[$k])") { $same = $false } }
        if ($same) { return [string]$Known.program_sha256 }
    }
    $want = Get-SquadalaSha256 $From
    $had = Test-Path -LiteralPath $to -PathType Leaf
    # (the installed program hashed once, only when its size could make it the same file)
    if ($had -and (Get-Item -LiteralPath $to).Length -eq (Get-Item -LiteralPath $From).Length -and
        (Get-SquadalaSha256 $to) -eq $want) { return $want }
    $new = "$to.new"
    Copy-Item -LiteralPath $From -Destination $new -Force
    if ((Get-SquadalaSha256 $new) -ne $want) { Remove-Item -LiteralPath $new -Force; throw "The copy of Squadala's Longshot.exe is damaged ($new)." }
    $prev = "$to.previous"
    if ($had -and -not (Test-Path -LiteralPath $prev)) {
        # (the last program a game was built with is kept beside until the new game is built. A .previous that is
        # already there is that program, from an update whose build never finished: it is kept, and the program over
        # which the new one is written now was never built with)
        Move-Item -LiteralPath $to -Destination $prev -Force
    }
    $script:SquadalaProgramChanged = $true
    Move-Item -LiteralPath $new -Destination $to -Force
    return $want
}

# Size and time of the kit's program ($From) and the installed one ($To), as install.json keeps them (the fast check).
function Get-SquadalaProgramRecord([string]$From, [string]$To) {
    $f = Get-Item -LiteralPath $From; $t = Get-Item -LiteralPath $To
    return [ordered]@{
        program_size = [long]$t.Length; program_time = [long]$t.LastWriteTimeUtc.Ticks
        source_size = [long]$f.Length; source_time = [long]$f.LastWriteTimeUtc.Ticks
    }
}

# After a good build: the program before an update (Longshot.exe.previous) is not needed any more. True when one went.
function Complete-SquadalaProgram([string]$VersionDir) {
    $prev = Join-Path $VersionDir 'Longshot.exe.previous'
    if (-not (Test-Path -LiteralPath $prev)) { return $false }
    try { Remove-Item -LiteralPath $prev -Force -ErrorAction Stop; return $true } catch { return $false }
}

# The kit's version (VERSION.txt's first word that is one, '' for a test build) and its co-op module's SHA-256: what
# install.json keeps, so a start from another kit says "Updating Squadala" and what changes.
function Get-SquadalaKitStamp([string]$Kit) {
    $ver = ''
    $vf = Join-Path $Kit 'VERSION.txt'
    if (Test-Path -LiteralPath $vf) {
        $m = [regex]::Match(([System.IO.File]::ReadAllText($vf)), 'v?\d+\.\d+\.\d+(-[0-9A-Za-z.]+)?')
        if ($m.Success) { $ver = $m.Value.TrimStart('v') }
    }
    $dll = Join-Path $Kit 'hookshot\hookshot_coop.dll'
    $mod = if (Test-Path -LiteralPath $dll) { Get-SquadalaSha256 $dll } else { '' }
    return [pscustomobject]@{ Version = $ver; Module = $mod }
}

# The line a start from another kit says (OWNER LOOK; design 4.4 "Squadala updates"), '' when nothing changed.
function Get-SquadalaUpdateWords($Was, $Stamp, [bool]$ProgramChanged) {
    if (-not $Was) { return '' }
    $from = if ($Was.kit_version) { [string]$Was.kit_version } else { 'an older version' }
    $to = if ($Stamp.Version) { $Stamp.Version } else { 'a test build' }
    if ($ProgramChanged) {
        return "Updating Squadala ($from -> $to): its game program changed, so the changed parts of the game are built again (about 3 minutes). Your saves are kept."
    }
    if ("$($Was.module_sha256)" -ne $Stamp.Module -or "$($Was.kit_version)" -ne $Stamp.Version) {
        return "Updating Squadala ($from -> $to): co-op files only, seconds. Your saves are kept."
    }
    return ''
}

# The Squadala profile (<home>\profile): made once from the player's profile $From ($null: none, a fresh profile).
# profile.json {v, name, game, upscalers, language, copy_of}; saves\, settings\, longshot_env.txt copied once; never
# mods\ or trust.json (design 7, Q2: the kit's own tested mods only). An existing Squadala profile is left as it is
# (its saves are the player's from then on; nothing is synced back). Returns $true when it was made now.
# Phase I4: $V3Game, the 0.13 kit's own game folder (kit-paths.ps1 Get-KitHookshotGame): its save slots come first
# (design 4.4 "Coming from 0.13.6"), the Longshot profile's saves only when it has none. A saves\ folder already in
# $Dir (kept by "Uninstall Squadala.bat") is the player's Squadala saves: left as it is, nothing copied over it.
# $script:SquadalaSavesFrom says where the saves came from: 'v3', 'longshot', 'kept' or ''.
$script:SquadalaSavesFrom = ''
function New-SquadalaProfile([string]$Dir, [string]$From, [string]$Game, [string[]]$Upscalers, [string]$V3Game = '') {
    $script:SquadalaSavesFrom = ''
    $file = Join-Path $Dir 'profile.json'
    if (Test-Path -LiteralPath $file) { return $false }
    New-Item -ItemType Directory -Force -Path $Dir | Out-Null
    $theirs = if ($From) { Read-LongshotJson (Join-Path $From 'profile.json') } else { $null }
    $p = [ordered]@{ v = 1; name = 'Squadala' }
    if ($Game) { $p.game = $Game }
    $ups = if ($theirs -and $theirs.upscalers) { @($theirs.upscalers) } else { @($Upscalers | Where-Object { $_ }) }
    if ($ups.Count) { $p.upscalers = $ups }
    if ($theirs -and $theirs.language) { $p.language = [string]$theirs.language }
    if ($From) { $p.copy_of = (Split-Path -Leaf $From) }
    $saves = Join-Path $Dir 'saves'
    if (Test-Path -LiteralPath $saves -PathType Container) { $script:SquadalaSavesFrom = 'kept' }
    elseif ($V3Game -and (Copy-SquadalaV3Saves $V3Game (Join-Path $saves 'save'))) { $script:SquadalaSavesFrom = 'v3' }
    if ($From) {
        foreach ($sub in 'saves', 'settings') {
            if ($sub -eq 'saves' -and $script:SquadalaSavesFrom) { continue }
            $src = Join-Path $From $sub
            if (Test-Path -LiteralPath $src -PathType Container) {
                Copy-Item -LiteralPath $src -Destination (Join-Path $Dir $sub) -Recurse -Force
                if ($sub -eq 'saves') { $script:SquadalaSavesFrom = 'longshot' }
            }
        }
        $envFile = Join-Path $From 'longshot_env.txt'
        if (Test-Path -LiteralPath $envFile -PathType Leaf) { Copy-Item -LiteralPath $envFile -Destination (Join-Path $Dir 'longshot_env.txt') -Force }
    }
    # (written last: a profile.json means the copy is whole; a start cut off before it copies again)
    $tmp = "$file.new"
    [System.IO.File]::WriteAllText($tmp, (([pscustomobject]$p) | ConvertTo-Json -Depth 4) + "`n", (New-Object System.Text.UTF8Encoding($false)))
    Move-Item -LiteralPath $tmp -Destination $file -Force
    return $true
}

# The save slots of the 0.13 kit's game (<image dir>\user\save\<account>\slot_NN, account.sav, option.sav; kit-paths.ps1
# Copy-KitLongshotSaves reads the same files) into a v4 profile's saves\save\<account>\ (the same account folder: its one
# user id is a constant, kit-paths.ps1 Copy-KitLongshotSaves; v4 keeps it there, p1-longshot4.md:84). The co-op guest
# folders (<account>-coop) are not copied. Returns the number of slots copied (0: none, nothing written).
function Copy-SquadalaV3Saves([string]$V3Game, [string]$ToSaveDir) {
    $image = if (Get-Command Get-KitLongshotImageDir -ErrorAction SilentlyContinue) { Get-KitLongshotImageDir $V3Game } else { '' }
    if (-not $image) { return 0 }
    $from = Join-Path $image 'user\save'
    if (-not (Test-Path -LiteralPath $from -PathType Container)) { return 0 }
    $n = 0
    foreach ($acct in @(Get-ChildItem -LiteralPath $from -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -notlike '*-coop' })) {
        $files = @(Get-ChildItem -LiteralPath $acct.FullName -Force -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -like 'slot_*' -or $_.Name -in @('account.sav', 'option.sav') })
        if (-not @($files | Where-Object { $_.Name -like 'slot_*' }).Count) { continue }
        $to = Join-Path $ToSaveDir $acct.Name
        New-Item -ItemType Directory -Force -Path $to | Out-Null
        foreach ($f in $files) {
            Copy-Item -LiteralPath $f.FullName -Destination (Join-Path $to $f.Name) -Recurse -Force
            if ($f.Name -like 'slot_*') { $n++ }
        }
    }
    return $n
}

# The co-op module's one home, <version>\squadala\ (patch-v4 0027: two folders above the game program, whichever
# builds\<name>\ the builder plays): hookshot_coop.dll and the runtime DLLs the kit carries beside it, the window icon,
# coop.ini (made from the template when there is none) and coop-options.ini (the kit's, when there is none),
# coop-kit.txt (this kit's folder: the module's FindKit). Returns the folder.
function Install-SquadalaModule([string]$Kit, [string]$VersionDir) {
    $home_ = Join-Path $VersionDir 'squadala'
    New-Item -ItemType Directory -Force -Path $home_ | Out-Null
    $hs = Join-Path $Kit 'hookshot'
    $module = Join-Path $hs 'hookshot_coop.dll'
    if (-not (Test-Path -LiteralPath $module)) { throw "No hookshot\hookshot_coop.dll in this kit ($Kit): co-op cannot be put in." }
    Get-ChildItem -LiteralPath $hs -Filter '*.dll' -File | Copy-Item -Destination $home_ -Force
    $icon = Join-Path $Kit 'scripts\squadala-icon.png'
    if (Test-Path -LiteralPath $icon) { Copy-Item -LiteralPath $icon -Destination $home_ -Force }
    $ini = Join-Path $home_ 'coop.ini'
    $template = Join-Path $Kit 'scripts\coop.ini.template'
    if (-not (Test-Path -LiteralPath $ini) -and (Test-Path -LiteralPath $template)) { Write-CoopIni $template $ini '' '27510' '' }
    $options = Join-Path $home_ 'coop-options.ini'
    if (-not (Test-Path -LiteralPath $options)) {
        foreach ($o in @((Join-Path $Kit 'coop-options.ini'), (Join-Path $Kit 'scripts\coop-options.default.ini'))) {
            if (Test-Path -LiteralPath $o) { Copy-Item -LiteralPath $o -Destination $options; break }
        }
    }
    [System.IO.File]::WriteAllText((Join-Path $home_ 'coop-kit.txt'), "$Kit`n", (New-Object System.Text.UTF8Encoding($false)))
    return $home_
}

# One command line from arguments, each quoted as Windows' CommandLineToArgvW reads it (Start-Process in PowerShell
# 5.1 joins an array with spaces only: a path with a space would be two arguments).
function Join-SquadalaArgs([string[]]$Arguments) {
    return (($Arguments | ForEach-Object {
        if ($_ -and $_ -notmatch '[\s"]') { $_ } else { '"' + ($_ -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"' }
    }) -join ' ')
}

# How long the build will take, in honest words (OWNER LOOK 4/6): a game folder built before -> seconds (the
# builder's fast check); a builder cache with files -> about 3 minutes (p0: 147 s on a stock-warmed cache); none ->
# about 10 minutes (a first build, 8-11 min).
# $Built: the builder's info says this profile's game folder is there (kit-paths.ps1 Get-KitV4Layout .Present).
function Get-SquadalaBuildWords([string]$VersionDir, [string]$Cache, [bool]$Built = $false) {
    if ($Built) { return 'Checking the game (seconds; longer if something changed).' }
    if ($Cache -and (Test-Path -LiteralPath (Join-Path $Cache 'work')) -and @(Get-ChildItem -LiteralPath (Join-Path $Cache 'work') -Force -ErrorAction SilentlyContinue).Count) {
        return 'Building the game from the files your PC already built: about 3 minutes. Longshot''s own window shows the progress.'
    }
    return 'Building the game for the first time on this PC: about 10 minutes. Longshot''s own window shows the progress.'
}

# The builder's lines about the shaders from the newest build log in the cache (N4: a shader preparation on a warm
# cache is logged, for a DESIGN QUESTION when its reason is not a changed translator). '' when none.
function Get-SquadalaShaderLines([string]$Cache) {
    $work = Join-Path $Cache 'work'
    if (-not (Test-Path -LiteralPath $work)) { return '' }
    $log = Get-ChildItem -LiteralPath $work -Filter 'build.log' -File -Recurse -Depth 1 -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    if (-not $log) { return '' }
    return ((Get-Content -LiteralPath $log.FullName -ErrorAction SilentlyContinue | Select-String -Pattern 'shader' | Select-Object -Last 5 | ForEach-Object { $_.Line }) -join "`n")
}

# Runs our program ($Exe) with $Arguments, LONGSHOT_CACHE = $Cache, and prints a line at least every 10 s while it
# runs (its own window shows the progress; design-fix-526 fault 2: a silent console looks stuck). Returns its exit code.
# $Beside: a puppet pack make running beside it (puppet-pack.ps1 Start-SquadalaPackMake, design-longshot4-install I6):
# its lines and its own line every 10 s go to the window too, so both are seen moving.
function Invoke-SquadalaBuilder([string]$Exe, [string[]]$Arguments, [string]$Cache, [string]$What, $Beside = $null) {
    $had = $env:LONGSHOT_CACHE
    $env:LONGSHOT_CACHE = $Cache
    try {
        $p = Start-Process -FilePath $Exe -ArgumentList (Join-SquadalaArgs $Arguments) -WorkingDirectory (Split-Path -Parent $Exe) -PassThru
        $t0 = [DateTime]::UtcNow
        $said = $t0
        while (-not $p.WaitForExit($(if ($Beside) { 1000 } else { 10000 }))) {
            if ($Beside) { [void](Update-SquadalaPackMake $Beside) }
            if (([DateTime]::UtcNow - $said).TotalSeconds -lt 9.5) { continue }
            $said = [DateTime]::UtcNow
            $s = [int]($said - $t0).TotalSeconds
            Write-Host ("  {0}... {1}:{2:00} so far" -f $What, [int][math]::Floor($s / 60), ($s % 60))
        }
        $p.WaitForExit()
        return $p.ExitCode
    } finally { $env:LONGSHOT_CACHE = $had }
}

# Where install.json, the finder and the question put the player's Longshot. $Remembered: install.json's folder.
# Asks once when none is found ("Where is your Longshot? (Enter = I don't have it)"); the answer is kept by the caller.
function Read-SquadalaLongshotFolder {
    if (Get-Command Clear-KitKeysAhead -ErrorAction SilentlyContinue) { [void](Clear-KitKeysAhead) }
    $line = Read-Host 'Where is your Longshot? Paste its folder (the one with Longshot.exe, or your Longshot launcher''s folder). (Enter = I don''t have it)'
    return ($line.Trim().Trim('"'))
}

# The game file when there is no Longshot profile to take it from: the 0.13 kit's remembered file
# (hookshot\game-files.txt), else asked once.
function Get-SquadalaGameFile([string]$Kit) {
    $note = Join-Path $Kit 'hookshot\game-files.txt'
    if (Test-Path -LiteralPath $note) {
        foreach ($l in Get-Content -LiteralPath $note) {
            $f = $l.Trim().Trim('"')
            if ($f -and $f -like '*.nup' -and (Test-Path -LiteralPath $f -PathType Leaf)) { return $f }
        }
    }
    if (Get-Command Clear-KitKeysAhead -ErrorAction SilentlyContinue) { [void](Clear-KitKeysAhead) }
    $line = Read-Host 'Drag your game file (the .nup) into this window, then press Enter'
    return ($line.Trim().Trim('"'))
}

# The desktop shortcut "Squadala": runs this kit's Start Squadala.bat, never Longshot.exe (only the script sets
# LONGSHOT_CACHE and --profile; the program alone would play its default profile on its default cache).
function Set-SquadalaShortcut([string]$Kit) {
    try {
        $desk = if ($env:OOT_COOP_DESKTOP) { $env:OOT_COOP_DESKTOP } else { [Environment]::GetFolderPath('Desktop') }
        $s = (New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path $desk 'Squadala.lnk'))
        $bat = Join-Path $Kit 'Start Squadala.bat'
        if ($s.TargetPath -ine $bat) {
            $s.TargetPath = $bat; $s.WorkingDirectory = $Kit
            $ico = Join-Path $Kit 'scripts\squadala.ico'
            if (Test-Path -LiteralPath $ico) { $s.IconLocation = $ico }
            $s.Save()
        }
    } catch { }
}

# The kit's own mods in the profile (design-v4-kit-mods P1): the folders under <profile>\mods the kit puts there, by
# folder name; Longshot names such a folder (no mod.toml) row local/<folder> (loader find_mods). One source per name:
# the pack's folder is puppet-pack.ps1's (Get-SquadalaPackPaths). P4 adds Character Select's folder here.
function Get-SquadalaKitModFolders([string]$SqHome, [string]$ProfileDir) {
    return @(Split-Path -Leaf (Get-SquadalaPackPaths $SqHome $ProfileDir).Mod)
}

# profile.json's entry for the manual mod <profile>\mods\$Folder: { On; Copied } (an entry without "on" is on, as
# Test-KitModListOff reads it), or $null when the list has none (or no readable profile.json).
function Get-SquadalaModEntry([string]$ProfileDir, [string]$Folder) {
    $pj = Join-Path $ProfileDir 'profile.json'
    if (-not (Test-Path -LiteralPath $pj -PathType Leaf)) { return $null }
    try { $j = [System.IO.File]::ReadAllText($pj) | ConvertFrom-Json } catch { return $null }
    foreach ($e in @($j.mods)) {
        if (-not $e) { continue }
        if ("$($e.id)" -ieq "local/$Folder" -or "$($e.path)" -ieq "mods/$Folder") {
            return [pscustomobject]@{ On = ($null -eq $e.on -or $e.on -eq $true); Copied = ($e.copied -eq $true) }
        }
    }
    return $null
}

# Runs $Exe (our Longshot.exe) with $Arguments and LONGSHOT_CACHE = $Cache, no window: { Code; Out } (its stdout).
function Invoke-SquadalaModTool([string]$Exe, [string[]]$Arguments, [string]$Cache) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $psi.Arguments = Join-SquadalaArgs $Arguments
    $psi.WorkingDirectory = Split-Path -Parent $Exe
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.EnvironmentVariables['LONGSHOT_CACHE'] = $Cache
    try { $p = [System.Diagnostics.Process]::Start($psi) }
    catch { return [pscustomobject]@{ Code = -1; Out = ''; Err = $_.Exception.Message } }
    $err = $p.StandardError.ReadToEndAsync()
    $out = $p.StandardOutput.ReadToEnd()
    $p.WaitForExit()
    return [pscustomobject]@{ Code = $p.ExitCode; Out = "$out"; Err = "$($err.Result)" }
}

# Switches the kit's own mods on in Longshot's list with Longshot's own command (design-v4-kit-mods P1, round 2 R1-R4):
# `Longshot.exe mod --profile <p> --output json enable local/<folder>` (the builder's flags before the subcommand,
# main.rs split_mod_args; enable records first, then switches on under the profile lock: modtool service.rs Enable).
# The cause it mends: a folder the list does not name is entered OFF ("on": false, "copied": true) once
# mods_recorded is set (record.rs), so a pack switched in after a build stayed off and its ExeFS was not applied.
# Per folder in $Folders: absent folder -> nothing (enable of an unrecorded id is not_found); no entry, or an entry off
# with "copied" (Longshot's own record, never the player's choice) -> enable; on -> nothing; off without "copied" (the
# player switched it off) -> left off, said in one line. A failed enable (exit != 0; --output json's error.code) is
# one line with the player's hint; the start goes on without that mod and the next start tries again.
# $Failed (optional): folders whose enable failed this start, added to and skipped (one try, one line per start).
# Returns how many it switched on (the list changed: a build follows).
function Enable-SquadalaMods([string]$Exe, [string]$ProfileDir, [string]$Cache, [string[]]$Folders, [hashtable]$Failed = $null) {
    $on = 0
    foreach ($f in @($Folders)) {
        if (-not $f -or -not (Test-Path -LiteralPath (Join-Path $ProfileDir "mods\$f") -PathType Container)) { continue }
        if ($Failed -and $Failed.ContainsKey($f)) { continue }
        $name = if ($f -eq 'coop-puppet') { 'co-op pack' } else { $f }
        $e = Get-SquadalaModEntry $ProfileDir $f
        if ($e -and $e.On) { continue }
        if ($e -and -not $e.Copied) {
            Write-Host "  ${name}: left off (switched off in Squadala's Mods tab; switch it on there to have it in the game)." -ForegroundColor Yellow
            continue
        }
        $id = "local/$f"
        $r = Invoke-SquadalaModTool $Exe @('mod', '--profile', $ProfileDir, '--output', 'json', 'enable', $id) $Cache
        if ($r.Code -eq 0) {
            $why = if ($e) { "it was off in Longshot's list" } else { "it was not in Longshot's list yet" }
            Write-Host "  ${name}: switched on ($why)" -ForegroundColor Green
            $on++
            continue
        }
        $code = ''; $text = ''
        foreach ($l in @("$($r.Out)" -split "`n")) {
            $t = $l.Trim()
            if (-not $t.StartsWith('{')) { continue }
            try { $j = $t | ConvertFrom-Json } catch { continue }
            if ($j.error) { $code = "$($j.error.code)"; $text = "$($j.error.text)" }
        }
        if ($Failed) { $Failed[$f] = $true }
        if (-not $code) { $code = "exit $($r.Code)" }
        if (-not $text) { $text = (("$($r.Err)" -split "`n" | Where-Object { $_.Trim() } | Select-Object -Last 1) -as [string]).Trim() }
        $hint = switch ($code) {
            'needs_trust' { 'accept it in the Mods tab' }
            'not_found' { 'its folder is missing: Start Squadala puts it back next start' }
            default { $text }
        }
        Write-Host "  ${f}: not switched on (${code}: ${text}). ${hint}" -ForegroundColor Yellow
    }
    return $on
}

# The whole start (OWNER LOOK 1-7): find, say, install (nothing old removed before the new is whole), build on the
# player's cache, play. Returns the exit code for start.ps1.
# -Repair (Start Squadala.bat -Repair, design 4.4 "Repair"): our program written again from the kit and, after the
# build, the builder's own `verify --profile <ours> --repair` (build.md: every file the build put in the game folder
# checked, a damaged one put back).
# How many games this v4 start opens (design-local-coop-layouts phase 2, Round 4). No -Ask (kit-mode autotest, a restart
# from the game's menu): OOT_COOP_LOCAL_PLAYERS 2-4, else 1, as before. -Ask: local-coop.ps1 Read-KitLocalPlayers, the
# same choice as the 0.13 start (play.ps1): OOT_COOP_LOCAL_PLAYERS answers outright, OOT_COOP_LOCAL_SETUP=1 opens the
# setup window, a key pressed while Squadala started (2-4, L, S) asks, L starts the saved setup.
function Get-SquadalaV4LocalPlayers([string]$Kit, [switch]$Ask, [string]$Game = '') {
    if (-not $Ask) {
        if ("$env:OOT_COOP_LOCAL_PLAYERS" -match '^[2-4]$') { return [int]$env:OOT_COOP_LOCAL_PLAYERS }
        return 1
    }
    . (Join-Path $PSScriptRoot 'local-coop.ps1')
    $script:KitLocalPadGame = $Game   # (phase 3: the setup window lists the pads with the built game's SDL; '' = by order)
    return [int](Read-KitLocalPlayers $Kit)
}

# $AskLocal: the kit's own start (play.ps1: no OOT_COOP_TEST_KIT, not a restart), Get-SquadalaV4LocalPlayers -Ask.
function Invoke-SquadalaV4Start([string]$Kit, $Source, [switch]$Repair, [switch]$AskLocal) {
    $sq = Get-SquadalaHome
    $was = Read-SquadalaInstallJson $sq
    $remembered = if ($was -and $was.longshot_from) { [string]$was.longshot_from } else { '' }
    $installs = @(Find-LongshotInstalls $remembered)
    $asked = ''
    if (-not $installs -and -not ($was -and $was.longshot_none)) {
        $asked = Read-SquadalaLongshotFolder
        if ($asked) {
            $installs = @(Find-LongshotIn $asked 'asked' (Get-LongshotLocalAppData))
            if (-not $installs) { Write-Host "No Longshot.exe in $asked. Squadala goes on with its own copy." -ForegroundColor Yellow }
        }
    }
    $base = Select-LongshotBase $installs $Source.Bases
    $tag = $Source.MadeFor.TrimStart('v')
    if ($base -and (Test-LongshotKnown $base $Source.Bases)) {
        Write-Host "Found your Longshot $($base.Tag.TrimStart('v')). Squadala will be added next to it. Your Longshot is not changed."
    } elseif ($base) {
        $theirs = if ($base.Tag) { $base.Tag.TrimStart('v') } else { 'of an unknown version' }
        Write-Host "Your Longshot is $theirs. Squadala is made for Longshot $tag, so it uses its own copy. Your Longshot stays as it is."
    } else {
        Write-Host 'No Longshot found: Squadala brings what it needs.'
    }
    # (4 GB free before anything is written)
    New-Item -ItemType Directory -Force -Path $sq | Out-Null
    $drive = [System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($sq))
    try {
        $free = (New-Object System.IO.DriveInfo($drive)).AvailableFreeSpace
        if ($free -lt $script:SquadalaFreeBytes) {
            Write-Host ("Squadala needs about 4 GB free on {0} (it has {1:N1} GB). Free some space, then start Squadala again." -f $drive, ($free / 1GB)) -ForegroundColor Yellow
            return 1
        }
    } catch { }

    $versionDir = Join-Path $sq "longshot-$tag"
    Write-Host $(if ($base) { 'Making Squadala from your Longshot...' } else { 'Setting up Squadala...' }) -NoNewline
    $sha = Install-SquadalaProgram $Source.Exe $versionDir $(if ($was -and "$($was.version_dir)" -eq $versionDir) { $was } else { $null }) -Force:$Repair
    $changed = $script:SquadalaProgramChanged
    Write-Host ' done'
    $stamp = Get-SquadalaKitStamp $Kit
    # ("Updating" only when the kit's program differs from the one install.json says was installed: -Repair writing a
    # damaged program again from the same kit is no update)
    $words = Get-SquadalaUpdateWords $was $stamp ($changed -and [bool]$was -and "$($was.program_sha256)" -ne $sha)
    if ($words) { Write-Host $words }
    if ($Repair) { Write-Host 'Repair: Squadala''s game program was checked against this kit (and written again if it differed); the game folder is checked after the build.' }
    [void](Install-SquadalaModule $Kit $versionDir)
    $profileDir = Join-Path $sq 'profile'
    $game = ''
    $pj = Read-LongshotJson (Join-Path $profileDir 'profile.json')
    if ($pj -and $pj.game) { $game = [string]$pj.game }
    elseif ($base -and $base.Game -and (Test-Path -LiteralPath $base.Game)) { $game = $base.Game }
    else { $game = Get-SquadalaGameFile $Kit }
    if (-not $game -or -not (Test-Path -LiteralPath $game)) {
        Write-Host 'Squadala needs your game file (the .nup) to build the game. Start Squadala again and drag it into the window.' -ForegroundColor Yellow
        return 1
    }
    $v3Game = if (Get-Command Get-KitHookshotGame -ErrorAction SilentlyContinue) { Get-KitHookshotGame $Kit } else { '' }
    $made = New-SquadalaProfile $profileDir $(if ($base) { $base.Profile } else { '' }) $game $(if ($base) { $base.Upscalers } else { @() }) $v3Game
    if ($made) {
        switch ($script:SquadalaSavesFrom) {
            'v3' { Write-Host 'Your saves from this kit''s 0.13 game were copied once into Squadala. That game folder is left as it is.' }
            'kept' { Write-Host 'Your Squadala saves kept by the last uninstall are used again.' }
            'longshot' { Write-Host "Your Longshot saves were copied once (from $($base.Profile)). Squadala keeps its own from now on." }
        }
        if ($base -and $base.Profile) { Write-Host "Your Longshot settings were copied once (from $($base.Profile))." }
    }
    $cache = if ($base) { $base.Cache } else { Join-Path (Get-LongshotLocalAppData) 'Longshot\cache\longshot-builder' }
    $from = if ($base) { $base.Version } elseif ($asked) { $asked } else { '' }
    $record = @{
        v = 1; kit = $Kit; version_dir = $versionDir; program_sha256 = $sha; made_for = $Source.MadeFor; base = 'kit'
        longshot_from = $from; longshot_none = (-not $base); longshot_tag = $(if ($base) { $base.Tag } else { '' })
        longshot_sha256 = $(if ($base) { $base.Sha256 } else { '' }); cache = $cache
        profile_from = $(if ($base) { $base.Profile } else { '' }); game = $game
        kit_version = $stamp.Version; module_sha256 = $stamp.Module
    }
    # (the fast check's sizes and times only once the game is built with this program: a build cut off checks again)
    Write-SquadalaInstallJson $sq $record
    Set-SquadalaShortcut $Kit

    $exe = Join-Path $versionDir 'Longshot.exe'
    $v4 = Get-KitV4Install $sq
    $built = $false
    if ($v4) { $l = Get-KitV4Layout $v4 $profileDir -Fresh; $built = [bool]($l -and $l.Present) }
    Write-Host (Get-SquadalaBuildWords $versionDir $cache $built)
    $env:OOT_COOP_KIT = $Kit
    # (Original game: profile.json in step before the builder reads it for the build and its stamp; kit-paths.ps1)
    $orig = Sync-KitV4OriginalGame $profileDir (Join-Path $versionDir 'squadala')
    if ($orig) { Write-Host $orig }
    # The puppet pack beside the build (design-longshot4-install I6; puppet-pack.ps1): made from the same game file into
    # the profile's mods\_coop-puppet.new while the builder compiles; the game is started only once it is in place.
    $pack = $null
    if (Get-Command Start-SquadalaPackMake -ErrorAction SilentlyContinue) {
        try { $pack = Start-SquadalaPackMake $Kit $sq $profileDir $game }
        catch { Write-Host "  The puppet pack could not be started: $($_.Exception.Message)" -ForegroundColor Yellow }
    }
    # (the kit's own mods on in Longshot's list before the build reads it, design-v4-kit-mods P1: a pack put back or
    # switched in by the make's start above is in place now; one being made goes in after the build, below)
    $kitMods = Get-SquadalaKitModFolders $sq $profileDir
    $modsFailed = @{}
    [void](Enable-SquadalaMods $exe $profileDir $cache $kitMods $modsFailed)
    $code = Invoke-SquadalaBuilder $exe @('build', '--profile', $profileDir, '--game', $game, '--output', 'user') $cache 'Building' $pack
    if ($pack -and -not $pack.Done) {
        if ($code -eq 0) { Write-Host '  The game is built; the puppet pack is still being made (the game starts when it is done).' }
        [void](Wait-SquadalaPackMake $pack)
    }
    # (the build records the list: a pack switched in after it began is entered off ("copied") by Longshot, so the
    # same rule runs again; when it switched a mod on, the game is built again with it, at most two builds a start)
    if ($code -eq 0 -and (Enable-SquadalaMods $exe $profileDir $cache $kitMods $modsFailed) -gt 0) {
        Write-Host '  Putting the co-op pack into the game: Longshot builds once more (seconds to a few minutes; its window shows the progress).'
        $code = Invoke-SquadalaBuilder $exe @('build', '--profile', $profileDir, '--game', $game, '--output', 'user') $cache 'Building with the co-op pack'
    }
    $shaders = Get-SquadalaShaderLines $cache
    if ($shaders) { Write-Host "  (the builder on the shaders: $($shaders -replace "`n", ' | '))" }
    if ($code -eq 123) { Write-Host 'Squadala is already running (or building in another window).' -ForegroundColor Yellow; return 1 }
    if ($code -ne 0) {
        Write-Host "The game build did not finish (code $code). Longshot's window said why; its log is build.log in $cache\work." -ForegroundColor Yellow
        if (Test-Path -LiteralPath "$exe.previous") { Write-Host 'Squadala''s program from before this update is kept beside it until the new game is built.' }
        return 1
    }
    if (Complete-SquadalaProgram $versionDir) { Write-Host 'The new game is built: the program from before this update was removed.' }
    $r = Get-SquadalaProgramRecord $Source.Exe $exe
    foreach ($k in $r.Keys) { $record[$k] = $r[$k] }
    Write-SquadalaInstallJson $sq $record
    if ($Repair) {
        $vc = Invoke-SquadalaBuilder $exe @('verify', '--profile', $profileDir, '--repair', '--output', 'user') $cache 'Checking the game folder'
        if ($vc -ne 0) { Write-Host "The game folder check did not finish (code $vc). Start Squadala.bat -Repair tries again." -ForegroundColor Yellow; return 1 }
        Write-Host 'Repair: the game folder was checked (a damaged file was put back).'
    }
    # (the places after the build: asked again, kit-paths.ps1 Get-KitV4Layout -Fresh; every game's stderr in its profile's run log)
    $v4 = Get-KitV4Install $sq
    $players = Get-SquadalaV4LocalPlayers $Kit -Ask:$AskLocal -Game $(if ($AskLocal -and $v4) { "$((Get-KitV4Layout $v4).GameDir)" } else { '' })
    if ($players -ge 2) {
        . (Join-Path $PSScriptRoot 'local-coop.ps1')
        $games = @(Start-KitLocalCoopV4 $Kit $v4 $players)
        return $(if ($games.Count) { 0 } else { 1 })
    }
    Write-Host 'Starting Squadala. Host and Join are in the game''s menu.'
    [void](Start-KitV4Play (Get-KitV4Layout $v4 $profileDir -Fresh))
    return 0
}

