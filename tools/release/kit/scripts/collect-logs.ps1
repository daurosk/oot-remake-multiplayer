# Zips what is needed to see what went wrong: the emulator logs, coop.ini, the server
# logs, VERSION.txt, each game's crash records (kit-paths.ps1 Get-KitGameCrashFiles) and a short note about this PC.
# Crash dumps (the emulator's, Longshot's minidumps *.dmp) only with -WithCrashDumps
# (they are memory images and cannot be masked).
# Every text file is masked in the copy (log-mask.ps1): IP addresses become their kind
# (<lan-1>, <public-1>, ...), MAC addresses <mac>, the Windows user name <user>, the PC
# name <pc>. The originals are not changed.
# Files still open (a running emulator or server) are copied as they are.
param([switch]$WithCrashDumps)
$ErrorActionPreference = 'Stop'
# Says at once that it runs, then one line per step and file: masking a 30 MB game log takes a while, and a blank
# window looked dead to players (issue #67). collect-logs.cmd says the first line itself (before windows-checks).
if (-not $env:OOT_COOP_COLLECT_SAID) { Write-Host 'Collecting your logs (this can take a few minutes)...' }
# QuickEdit off first: a click in this window would pause the collecting (issue #68; console-mode.ps1, never fails).
$consoleMode = Join-Path $PSScriptRoot 'console-mode.ps1'
if (Test-Path -LiteralPath $consoleMode) { . $consoleMode; [void](Disable-KitQuickEdit) }
. (Join-Path $PSScriptRoot 'log-mask.ps1')
$mask = New-MaskState
$kit = Split-Path -Parent $PSScriptRoot
$user = Join-Path $kit 'emulator\user'
$stamp = '{0:yyyyMMdd-HHmmss}' -f (Get-Date)
$zip = Join-Path $kit "coop-logs-$stamp.zip"
$stage = Join-Path ([System.IO.Path]::GetTempPath()) "coop-logs-$stamp-$PID"
New-Item -ItemType Directory -Force -Path $stage | Out-Null

$utf8 = New-Object System.Text.UTF8Encoding($false)
function Format-KitSize([long]$Bytes) {
    if ($Bytes -ge 1MB) { return '{0:N1} MB' -f ($Bytes / 1MB) }
    if ($Bytes -ge 1KB) { return '{0:N0} KB' -f ($Bytes / 1KB) }
    return "$Bytes bytes"
}
function Copy-Shared([string]$From, [string]$To, [bool]$Binary, [long]$GameLogCap = -1) {
    # Opens with read/write sharing so a log the emulator still writes can be read.
    # Text is masked on the way; only the copy is written. A game log ($GameLogCap 0 or more) is thinned and cut to
    # $GameLogCap characters on the way (log-mask.ps1 Compress-KitGameLog).
    # Gives back the characters the copy kept before masking (a game log's share of the budget below), 0 for a binary file.
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $To) | Out-Null
    $kept = [long]0
    $in = [System.IO.File]::Open($From, 'Open', 'Read', 'ReadWrite, Delete')
    try {
        if ($Binary) {
            $out = [System.IO.File]::Create($To)
            try { $in.CopyTo($out) } finally { $out.Dispose() }
        } else {
            $reader = New-Object System.IO.StreamReader($in, $utf8, $true)
            $text = $reader.ReadToEnd()
            if ($GameLogCap -ge 0) { $text = Compress-KitGameLog $text $GameLogCap }
            $kept = [long]$text.Length
            [System.IO.File]::WriteAllText($To, (Protect-LogText $text $mask), $utf8)
        }
    } finally { $in.Dispose() }
    $kept
}

$picked = @()
# A game folder's crash records, crash window reports, stuck records and driver faults (kit-paths.ps1
# Get-KitGameCrashFiles), under the zip folder $To; Longshot's minidumps too with -WithCrashDumps.
function Get-GameCrashPicks([string]$Dir, [string]$To) {
    foreach ($c in @(Get-KitGameCrashFiles $Dir -WithDumps:$WithCrashDumps)) {
        @($c.File.FullName, $(if ($c.Sub) { "$To\$($c.Sub)\$($c.File.Name)" } else { "$To\$($c.File.Name)" }))
    }
}
$hasEmulator = Test-Path -LiteralPath $user   # (a Longshot-only kit has none: its files are not "missing")
if ($hasEmulator) {
    $picked += Get-ChildItem (Join-Path $user 'log') -File -ErrorAction SilentlyContinue | ForEach-Object { @($_.FullName, "emulator\log\$($_.Name)") }
    $picked += @((Join-Path $user 'config\coop.ini'), 'emulator\coop.ini')
}
$picked += Get-ChildItem (Join-Path $kit 'logs') -Filter '*.log' -File -ErrorAction SilentlyContinue | ForEach-Object { @($_.FullName, "server\$($_.Name)") }
# What Windows itself may block (windows-checks.ps1, written by every start): Smart App Control, the internet mark, policies.
foreach ($wcLog in @((Join-Path $kit 'logs\windows-checks.txt'), $(if ($env:LOCALAPPDATA) { Join-Path $env:LOCALAPPDATA 'OoT-Coop\windows-checks.txt' }))) {
    # (the second when the kit's folder took no file)
    if ($wcLog -and (Test-Path -LiteralPath $wcLog)) { $picked += @($wcLog, 'windows-checks.txt'); break }
}
$picked += @((Join-Path $kit 'VERSION.txt'), 'VERSION.txt')
$picked += @((Join-Path $kit 'coop-options.ini'), 'coop-options.ini')
# The last local co-op answer (how many players; local-coop.ps1). Only when there is one: a solo kit has none.
$lpAnswer = Join-Path $kit 'hookshot\local-players.txt'
if (Test-Path -LiteralPath $lpAnswer) { $picked += @($lpAnswer, 'local-players.txt') }
# The last failed puppet pack make's own lines (puppet-pack.ps1 Save-SquadalaPackFailTail, fix-pack-make-crash-0144).
$packFail = Join-Path $kit 'logs\pack-make-failed.txt'
if (Test-Path -LiteralPath $packFail) { $picked += @($packFail, 'pack-make-failed.txt') }
# What Start Squadala's window and the update said, this start and the one before (kit-paths.ps1 Start-KitStartLog,
# update.ps1 Start-KitUpdateLog; player report 266: a message on the start window was not in the zip).
foreach ($startLog in 'start-log.txt', 'start-log.1.txt', 'start-log.2.txt') {
    $startPath = Join-Path $kit "hookshot\logs\$startLog"
    if (Test-Path -LiteralPath $startPath) { $picked += @($startPath, $startLog) }
}
# What the puppet pack was built from (file names and hashes only, no game data).
if ($hasEmulator) {
    $picked += @((Join-Path $user 'load\0400486024DEC000\coop-puppet\coop_puppet.json'), 'emulator\coop_puppet.json')
}
# The Longshot game: its logs, coop.ini and pack manifest, and the build's logs. A kit-built game has longshot.exe in
# bin\ and Longshot writes its log and coop.ini into the game folder above it (Get-KitHookshotLogDirs): both looked in.
. (Join-Path $PSScriptRoot 'kit-paths.ps1')
$hsGame = Get-KitHookshotGame $kit
# The start's game first, then the other places a kit's game can be (Get-KitLogGameExes): the first with a log.
$hsExes = @(Get-KitLogGameExes $kit)
$hsExe = $hsExes | Where-Object { @(Get-KitHookshotLogDirs $_ | ForEach-Object { Get-KitHookshotLogFiles $_ -LongshotOnly }).Count } | Select-Object -First 1
if (-not $hsExe) { $hsExe = $hsExes | Select-Object -First 1 }
$gameLogs = 0
# Logs a player copied into the kit's logs folder (what to do when the game is not found, below).
$copied = @(Get-KitCopiedGameLogs (Join-Path $kit 'logs'))
$gameLogs += $copied.Count
$picked += $copied | ForEach-Object { @($_.FullName, "hookshot\copied\$($_.Name)") }
if ($hsExe) {
    $hsDirs = @(Get-KitHookshotLogDirs $hsExe)
    foreach ($hsDir in $hsDirs) {
        $to = if ($hsDir -ne $hsDirs[0]) { 'hookshot\bin' } else { 'hookshot' }
        # (Longshot rc.4 writes its log into logs\, older games beside the exe: Get-KitHookshotLogFiles has both)
        $logs = @(Get-KitHookshotLogFiles $hsDir)
        $gameLogs += $logs.Count
        $picked += $logs | ForEach-Object { @($_.File.FullName, $(if ($_.Sub) { "$to\$($_.Sub)\$($_.File.Name)" } else { "$to\$($_.File.Name)" })) }
        # (last-build.txt: OOTRR's output when a randomizer seed failed; masked like every text file)
        # (tools\ootrr-setup.txt: how the kit's last OOTRR setup went; tools\ootrr\coop-ootrr.txt: the OOTRR in place)
        foreach ($f in 'coop.ini', 'mods\contents\0400486024DEC000\coop-puppet\coop_puppet.json', 'mods\oot-remake-randomizer\last-build.txt',
                'tools\ootrr-setup.txt', 'tools\ootrr\coop-ootrr.txt') {
            $p = Join-Path $hsDir $f
            if (Test-Path -LiteralPath $p) { $picked += @($p, "$to\$(Split-Path -Leaf $p)") }
        }
        $picked += @(Get-GameCrashPicks $hsDir $to)
    }
}
# Split screen with Nucleus Co-op (tools\nucleus\OoTCoop.js): each player's game runs from its own instance folder in
# Nucleus's folder and keeps its log and coop.ini there. The handler lists them in nucleus-players\instances.txt beside
# the game ("<player>=<folder>"); without that file (an older handler) Nucleus's usual C:\Nucleus\content\OoTCoopLongshot.
# Nothing is added when Nucleus is not used.
$nucInst = @()
foreach ($hsExe2 in $hsExes) {
    foreach ($d in (Get-KitHookshotLogDirs $hsExe2)) {
        $list = Join-Path $d 'nucleus-players\instances.txt'
        if (Test-Path -LiteralPath $list) {
            $nucInst += @(Get-Content -LiteralPath $list -ErrorAction SilentlyContinue | Where-Object { $_ -match '^\d+=(.+)$' } | ForEach-Object { $Matches[1].Trim() })
        }
    }
}
if (-not $nucInst) { $nucInst = @(Get-ChildItem 'C:\Nucleus\content\OoTCoopLongshot' -Directory -Filter 'Instance*' -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName }) }
foreach ($inst in @($nucInst | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Container) } | Select-Object -Unique)) {
    $to = "nucleus\$(Split-Path -Leaf $inst)"
    # (an instance made by an older handler has logs\ linked to the game's own: that log is the kit's, zipped above)
    $logs = @(Get-KitNucleusLogFiles $inst)
    $gameLogs += $logs.Count
    $picked += $logs | ForEach-Object { @($_.File.FullName, $(if ($_.Sub) { "$to\$($_.Sub)\$($_.File.Name)" } else { "$to\$($_.File.Name)" })) }
    foreach ($f in 'coop.ini', 'coop-options.ini', 'coop-player.ini') {
        $picked += @((Join-Path $inst $f), "$to\$f")
    }
    $picked += @(Get-GameCrashPicks $inst $to)
}
# Row 508 F8: Nucleus's own debug-log.txt (in its folder, <root>\content\OoTCoopLongshot\InstanceN up three; the
# instances' roots, else its usual folders): GenericGameHandler's "HANDLER:" lines, only when its debug log is on
# ("Symlinking game folder..." with nothing after it = its link step failed). Our handler's own lines are in app.log, below.
$nucRoots = @($nucInst | Where-Object { $_ } | ForEach-Object { Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $_)) }) +
    @('C:\NucleusApp', 'C:\Nucleus', 'C:\Nucleus Coop')
$nucN = 0
foreach ($root in @($nucRoots | Where-Object { $_ } | Select-Object -Unique)) {
    $dl = Join-Path $root 'debug-log.txt'
    if (Test-Path -LiteralPath $dl -PathType Leaf) {
        $nucN++
        $picked += @($dl, $(if ($nucN -eq 1) { 'nucleus\debug-log.txt' } else { "nucleus\debug-log-$nucN.txt" }))
    }
}
# Row 508 (review of fix-508-nucleus): our handler's Context.Log lines ("Game.Play reached": absent after a Play = Nucleus's
# own link step failed before our script; "preflight failed: <step>") and Nucleus's "ERROR - ..." line are in Nucleus's
# app.log (%APPDATA%\Nucleus Coop, or <Nucleus>\content), not debug-log.txt: its newest one, bounded (kit-paths.ps1
# Get-KitNucleusAppLog), masked like the rest; and its newest error files (the error dialog's stack trace: which step threw).
$nucDirs = @(Get-KitNucleusLogDirs @($nucRoots | Where-Object { $_ } | Select-Object -Unique))
$nucApp = Get-KitNucleusAppLog $nucDirs
if ($nucApp) {
    New-Item -ItemType Directory -Force -Path (Join-Path $stage 'nucleus') | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $stage 'nucleus\app.log'), (Protect-LogText $nucApp.Text $mask), $utf8)
    Write-Host "  nucleus\app.log (its last lines; the whole file is $(Format-KitSize $nucApp.File.Length))"
}
$picked += @(Get-KitNucleusErrorFiles $nucDirs | ForEach-Object { @($_.FullName, "nucleus\error-$($_.Name)") })
# Local co-op (Start Squadala with 2 to 4 players on this PC, scripts\local-coop.ps1): games 2 to 4 run from
# <game>\local-players\playerN, each with its own logs and coop.ini / coop-player.ini (game 1 is the kit's own game, above).
foreach ($hsExe2 in $hsExes) {
    foreach ($d in (Get-KitHookshotLogDirs $hsExe2)) {
        # (row 508: what the in-game Start answered its page, and the session's games)
        foreach ($f in 'start-result.txt', 'instances.txt') {
            $lp = Join-Path $d "local-players\$f"
            if (Test-Path -LiteralPath $lp) { $picked += @($lp, "local-players\$f") }
        }
        foreach ($inst in @(Get-ChildItem (Join-Path $d 'local-players') -Directory -Filter 'player*' -ErrorAction SilentlyContinue)) {
            $to = "local-players\$($inst.Name)"
            $logs = @(Get-KitHookshotLogFiles $inst.FullName)
            $gameLogs += $logs.Count
            $picked += $logs | ForEach-Object { @($_.File.FullName, $(if ($_.Sub) { "$to\$($_.Sub)\$($_.File.Name)" } else { "$to\$($_.File.Name)" })) }
            foreach ($f in 'coop.ini', 'coop-player.ini') {
                $picked += @((Join-Path $inst.FullName $f), "$to\$f")
            }
            $picked += @(Get-GameCrashPicks $inst.FullName $to)
        }
    }
}
# Longshot 4 (longshot-install.ps1: install.json in the Squadala home; design-longshot4-install appendix A2): each
# profile's run log (its game's whole output, squadala-run.log and the one before), coop.ini and coop-player.ini, and
# once per game folder the folder's rotated logs and crash records (every profile plays the same game folder).
$v4 = Get-KitV4Install
$v4Where = @()
if ($v4) {
    $v4Games = @{}
    foreach ($lay in @(Get-KitV4Layouts $v4)) {
        $to = "longshot4\$(Split-Path -Leaf $lay.Profile)"
        $gameTo = ''
        if ($lay.GameDir -and -not $v4Games.ContainsKey($lay.GameDir.ToLowerInvariant())) {
            $v4Games[$lay.GameDir.ToLowerInvariant()] = $true
            $gameTo = "longshot4\game-$(Split-Path -Leaf $lay.GameDir)"
            $v4Where += @($lay.LogDir)
            $picked += @(Get-GameCrashPicks $lay.GameDir $gameTo)
        }
        $v4Where += @($lay.Profile)
        foreach ($f in @(Get-KitV4LogFiles $lay)) {
            if ($f.Sub -eq 'game' -and -not $gameTo) { continue }
            $gameLogs++
            $picked += @($f.File.FullName, $(if ($f.Sub -eq 'game') { "$gameTo\$($f.File.Name)" } else { "$to\$($f.File.Name)" }))
        }
        foreach ($ini in $lay.CoopIni, $lay.CoopPlayerIni) { $picked += @($ini, "$to\$(Split-Path -Leaf $ini)") }
    }
}
$logHelp = @()
if ($gameLogs -eq 0 -and ($hsExe -or $v4 -or -not $hasEmulator)) {
    # The log we need most: say where it is and how to add it.
    $where = if ($v4Where) { $v4Where -join ' or ' } elseif ($hsExe) { (@(Get-KitHookshotLogDirs $hsExe | ForEach-Object { $_; Join-Path $_ 'logs' }) -join ' or ') } else { $hsGame }
    $logHelp += "The game's log ($(Get-KitGameLogName)) is not in this zip: none in $where."
    $logHelp += $(if ($hsExe -or $v4) { '  Start the game once (it writes the log when it starts), close it, then run collect-logs.cmd again.' }
        else { '  The game was not found. Its log is in the co-op game''s folder, in its logs folder or beside longshot.exe (normally hookshot\game in this kit).' })
    $logHelp += "  Found it somewhere else? Copy $(Get-KitGameLogName) into $(Join-Path $kit 'logs') and run collect-logs.cmd again,"
    $logHelp += '  or send it with this zip.'
}
$picked += Get-ChildItem (Join-Path $kit 'hookshot') -Filter '*.log' -File -ErrorAction SilentlyContinue | ForEach-Object { @($_.FullName, "hookshot\build\$($_.Name)") }
if ($WithCrashDumps) {
    $picked += Get-ChildItem (Join-Path $user 'crash_dumps') -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 2 | ForEach-Object { @($_.FullName, "emulator\crash_dumps\$($_.Name)") }
}

# Player report (Discord 2026-12-09, fix-discord-u16): the game logs' copies share one budget, so the zip fits a
# /bugreport upload (Discord takes 10 MB; 48 MB of log text zips to about 7 MB). The newest log first: the newest of
# each folder up to 20 MB, a run before it (the numbered copies, name.1 to name.4) up to 6 MB, each at
# least 1 MB, all of them 48 MB; each copy is thinned first (log-mask.ps1 Compress-KitGameLog).
# fix-collect-logs-budget: the game logs are copied first, newest first, and each takes from the budget what its copy
# kept (thinned, then cut to its cap), not its whole cap: a 6 MB thinned newest log leaves 42 MB to the runs before it.
# OOT_COOP_LOG_UNIT (tests only): the bytes of one "MB" here, so a small log can run over a small budget.
$logUnit = [long]1MB
if ($env:OOT_COOP_LOG_UNIT -match '^[1-9]\d{0,9}$') { $logUnit = [long]$env:OOT_COOP_LOG_UNIT }
$logBudget = 48 * $logUnit
$gamePicks = @(for ($i = 0; $i -lt $picked.Count; $i += 2) {
    if ((Test-KitGameLogPath $picked[$i + 1]) -and (Test-Path -LiteralPath $picked[$i] -PathType Leaf)) {
        [pscustomobject]@{ I = $i; At = (Get-Item -LiteralPath $picked[$i] -Force).LastWriteTimeUtc }
    }
})
$isGameLog = @{}
$copyOrder = @(@($gamePicks | Sort-Object At -Descending) | ForEach-Object { $isGameLog[$_.I] = $true; $_.I })
$copyOrder += @(for ($i = 0; $i -lt $picked.Count; $i += 2) { if (-not $isGameLog.ContainsKey($i)) { $i } })
$found = 0
Write-Host 'Copying the files (addresses and names are masked in each):'
foreach ($i in $copyOrder) {
    if (Test-Path -LiteralPath $picked[$i]) {
        $size = try { (Get-Item -LiteralPath $picked[$i] -Force).Length } catch { 0 }
        Write-Host "  $($picked[$i + 1]) ($(Format-KitSize $size))"
        $cap = -1
        if ($isGameLog.ContainsKey($i)) {
            $base = if ($picked[$i + 1] -match '\.\d+\.(txt|log)$') { 6 * $logUnit } else { 20 * $logUnit }
            $cap = [Math]::Max($logUnit, [Math]::Min($base, $logBudget))
        }
        $kept = Copy-Shared $picked[$i] (Join-Path $stage $picked[$i + 1]) ($picked[$i + 1] -like 'emulator\crash_dumps\*' -or $picked[$i + 1] -like '*.dmp') $cap
        if ($cap -ge 0) { $logBudget -= [Math]::Min([long]$kept, $cap) }
        $found++
    } else {
        Write-Host "Missing: $(Protect-LogText $picked[$i] $mask)"
    }
}

Write-Host 'Noting this PC (Windows version, graphics, CPU, memory and what uses it, network adapters)...'
# No PC name and no addresses: only each adapter's name and the kind of its address.
$about = @(
    "collected: $((Get-Date).ToUniversalTime().ToString('yyyy-MM-dd HH:mm:ss')) UTC",
    "windows: $([System.Environment]::OSVersion.VersionString)"
)
# Which graphics adapter drives a monitor (row 428: a black window on a PC with an NVIDIA card and
# Intel graphics; the game drew and presented on the card, and nothing said where the monitor was
# plugged in). Windows fills the current mode only for an adapter with a monitor on it.
try {
    $about += Get-CimInstance Win32_VideoController -ErrorAction Stop | ForEach-Object {
        $shows = if ($_.CurrentHorizontalResolution) {
            "monitor on it: $($_.CurrentHorizontalResolution)x$($_.CurrentVerticalResolution) at $($_.CurrentRefreshRate) Hz"
        } else { 'no monitor on it' }
        "gpu: $($_.Name), driver $($_.DriverVersion), $shows"
    }
} catch {}
# (row 508 B2: each game of a local co-op session needs its own graphics memory; Win32_VideoController stops at 4 GB)
$about += Get-KitGpuMemory | ForEach-Object { "gpu memory: $($_.Name), $($_.GB) GB" }
# For low frame rates (docs/setup.md, "Low frame rate"): the CPU, memory, battery and power plan.
try { $about += Get-CimInstance Win32_Processor -ErrorAction Stop | ForEach-Object { "cpu: $($_.Name.Trim()), $($_.NumberOfCores) cores, $($_.NumberOfLogicalProcessors) threads" } } catch {}
try { $about += Get-CimInstance Win32_ComputerSystem -ErrorAction Stop | ForEach-Object { 'memory: {0:N1} GB' -f ($_.TotalPhysicalMemory / 1GB) } } catch {}
# Memory now (issue 85: a host's game crashed with the PC's commit limit nearly used up). RAM,
# the commit charge and its limit, the page files' sizes, and the 10 programs holding the most
# private (committed) memory, by name only (no paths); each name is masked like the rest.
try {
    $os = Get-CimInstance Win32_OperatingSystem -ErrorAction Stop
    $about += 'memory now: RAM {0:N1} GB free of {1:N1} GB; commit {2:N1} GB used of {3:N1} GB limit' -f (
        $os.FreePhysicalMemory / 1MB), ($os.TotalVisibleMemorySize / 1MB),
        (($os.TotalVirtualMemorySize - $os.FreeVirtualMemory) / 1MB), ($os.TotalVirtualMemorySize / 1MB)
} catch {}
try {
    $auto = (Get-CimInstance Win32_ComputerSystem -ErrorAction Stop).AutomaticManagedPagefile
    $about += "page file: $(if ($auto) { 'managed by Windows' } else { 'set by hand' })"
    $about += Get-CimInstance Win32_PageFileUsage -ErrorAction Stop | ForEach-Object {
        'page file: drive {0}, {1:N1} GB, {2:N1} GB in use, peak {3:N1} GB' -f $_.Name.Substring(0, 1),
            ($_.AllocatedBaseSize / 1KB), ($_.CurrentUsage / 1KB), ($_.PeakUsage / 1KB)
    }
} catch {}
try {
    $about += Get-Process -ErrorAction Stop | Group-Object ProcessName | ForEach-Object {
        [pscustomobject]@{ Name = $_.Name; Count = $_.Count; Bytes = ($_.Group | Measure-Object PrivateMemorySize64 -Sum).Sum }
    } | Sort-Object Bytes -Descending | Select-Object -First 10 | ForEach-Object {
        'top memory: {0} ({1} running), {2:N2} GB private' -f (Protect-LogText $_.Name $mask), $_.Count, ($_.Bytes / 1GB)
    }
} catch {}
try {
    $about += Get-CimInstance Win32_Battery -ErrorAction Stop | ForEach-Object {
        "battery: $($_.EstimatedChargeRemaining)%, $(if ($_.BatteryStatus -eq 2) { 'plugged in' } else { 'NOT plugged in' })"
    }
} catch {}
try { $plan = (& powercfg /getactivescheme) -join ' '; if ($plan) { $about += "power plan: $($plan.Trim())" } } catch {}
# The emulator's graphics and speed settings: only these keys from qt-config.ini, never the
# whole file (it can hold an account token).
$qtConfig = Join-Path $user 'config\qt-config.ini'
if (Test-Path -LiteralPath $qtConfig) {
    $keys = 'backend|vulkan_device|resolution_setup|gpu_accuracy|use_vsync|oot_30fps|use_asynchronous_shaders|use_disk_shader_cache|scaling_filter|anti_aliasing|oot_anti_aliasing|use_speed_limit|speed_limit|cpu_accuracy|use_multi_core|astc_recompression|nvidia_dlss|frame_gen|frame_gen_multiplier'
    try {
        $about += [System.IO.File]::ReadAllLines($qtConfig) | Where-Object { $_ -match "^($keys)=" } | ForEach-Object { "setting: $_" }
    } catch {}
}
try {
    $about += Get-NetIPAddress -AddressFamily IPv4 -ErrorAction Stop |
        Where-Object { $_.IPAddress -notlike '169.254.*' } | ForEach-Object { "ip: $(Protect-LogText $_.IPAddress $mask) ($(Protect-LogText $_.InterfaceAlias $mask))" }
} catch {}
$about += Get-Process lichii, coop_server, longshot -ErrorAction SilentlyContinue | ForEach-Object { "running: $($_.ProcessName) $(Protect-LogText "$($_.Path)" $mask)" }
# Row 508 F8 (N5): the game or Nucleus marked "run as administrator" (or another compatibility mode) in Windows'
# compatibility settings: one line each, none when nothing is marked.
foreach ($hive in 'HKCU', 'HKLM') {
    try {
        $layers = Get-ItemProperty -LiteralPath "$($hive):\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers" -ErrorAction Stop
        foreach ($p in $layers.PSObject.Properties) {
            if ($p.Name -match '(?i)\\(longshot[^\\]*|NucleusCoop)\.exe$') { $about += "compatibility ($hive): $(Protect-LogText $p.Name $mask) = $($p.Value)" }
        }
    } catch {}
}
[System.IO.File]::WriteAllLines((Join-Path $stage 'about-this-pc.txt'), [string[]]$about)

# Row 508: what Windows logged about the game in the last 7 days: Controlled folder access blocks (Defender 1123
# blocked / 1124 audited: the app and the file) and the game's crashes / hangs (Application 1000 / 1001 / 1002 naming
# longshot.exe). Bounded (MaxEvents), never stops the zip; every line masked (they hold user paths).
Write-Host 'Noting what Windows logged about the game (blocked files, crashes)...'
$events = @()
$weekAgo = (Get-Date).AddDays(-7)
function Get-KitEventLines([hashtable]$Filter, [int]$Max, [string]$Must, [int]$Lines) {
    try {
        Get-WinEvent -FilterHashtable $Filter -MaxEvents $Max -ErrorAction Stop | Where-Object { -not $Must -or "$($_.Message)" -match $Must } | ForEach-Object {
            $text = @("$($_.Message)" -split "`r?`n" | Where-Object { $_.Trim() } | Select-Object -First $Lines) -join ' | '
            "$($_.TimeCreated.ToUniversalTime().ToString('yyyy-MM-dd HH:mm:ss')) UTC event $($_.Id): $(Protect-LogText $text $mask)"
        }
    } catch { "($($Filter.LogName): $(Protect-LogText "$($_.Exception.Message)" $mask))" }
}
$events += Get-KitEventLines @{ LogName = 'Microsoft-Windows-Windows Defender/Operational'; Id = 1123, 1124; StartTime = $weekAgo } 50 '' 12
$events += Get-KitEventLines @{ LogName = 'Application'; Id = 1000, 1001, 1002; StartTime = $weekAgo } 200 '(?i)longshot' 20
# (row 508 N0: Defender found / acted on Nucleus's StartGame.exe, the game or the kit: 1116 detected, 1117 action taken.
# Nucleus's "Access is denied" before its handler runs is most probably its StartGame.exe start refused: then app.log, above,
# has no "Game.Play reached" line. Other antiviruses log elsewhere.)
$events += Get-KitEventLines @{ LogName = 'Microsoft-Windows-Windows Defender/Operational'; Id = 1116, 1117; StartTime = $weekAgo } 50 '(?i)startgame|nucleus|longshot|squadala|coop_server' 12
[System.IO.File]::WriteAllLines((Join-Path $stage 'windows-events.txt'), [string[]]@($events | Select-Object -First 60))

# A standard zip on every PC ('/' names, one entry per file; log-mask.ps1). Not tar.exe or
# Compress-Archive: a player's PC without tar.exe got Compress-Archive's '\' names.
Write-Host 'Making the zip...'
Write-LogZip $stage $zip
Remove-Item -LiteralPath $stage -Recurse -Force
$zipBytes = (Get-Item -LiteralPath $zip).Length
Write-Host ''
Write-Host "Wrote $zip"
Write-Host "  ($($found + 1) files, $gameLogs of them game logs, $(Format-KitSize $zipBytes); the folder opens with the zip selected)"
if ($zipBytes -gt 10MB) { Write-Host "It is over the 10 MB Discord takes: send it another way (a file sharing link) and say so in /bugreport." -ForegroundColor Yellow }
if (-not $env:CI) { try { Start-Process explorer.exe "/select,`"$zip`"" } catch {} }
Write-Host 'IP addresses, MAC addresses, passwords, your Windows user name and PC name are masked in it.'
if ($logHelp) { Write-Host ''; foreach ($l in $logHelp) { Write-Host (Protect-LogText $l $mask) -ForegroundColor Yellow } }
Write-Host ''
Write-Host 'To report it: on the Squadala! Discord (https://discord.gg/GwtRKAqng5) type /bugreport, say what happened'
Write-Host 'and attach this zip. Do not attach it to a public issue.'
Write-Host "Send this zip: $zip" -ForegroundColor Green
