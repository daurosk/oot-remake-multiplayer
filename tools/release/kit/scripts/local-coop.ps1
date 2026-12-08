# Local co-op: 2 to 4 games on this PC from one start of "Start Squadala.bat", one per player, each with its own
# controller (docs/play-lan.md, "Two to four players on one PC"). Dot-sourced by play.ps1, which asks how many players
# (Read-KitLocalPlayers) after its update and game build, then calls Start-KitLocalCoop instead of starting one game.
#
# What it does:
#  - Game 1 is the kit's own game (its own saves, coop.ini, logs). It HOSTS the session itself at its start
#    (OOT_COOP_LOCAL_HOST=port:password, the module's CoopPause LocalHostStep: a private game on 127.0.0.1 only).
#  - Games 2..N run from <game>\local-players\playerN: the game's big files hard-linked (no admin; the folder is on the
#    game's drive), its folders as junctions, the small files a game writes in place copied, and the player's own
#    user\ (saves), logs\, coop.ini (the session: 127.0.0.1, the port, the password, the name), coop-player.ini (the
#    controller and the look: the module reads the kit's coop-options.ini with it over it, so a setting changed in the
#    kit reaches every game) and player-key.txt. They join game 1 at their start (the game keeps trying until it is up).
#  - Controllers (patch 0015, read behind other windows): game 1 pad 1 and the keyboard/mouse, game N pad N with no
#    keyboard. A player's own choice in Multiplayer > Settings > Controller stays (coop-player.ini).
#  - Every game in a window, side by side (2: each the whole height of its half) or in quarters (3, 4) of the primary
#    monitor, placed in physical pixels (DPI aware), each drawing a picture of its window's own shape and size
#    (HOS_ASPECT + HOS_OUTPUT_RES on v3 / LONGSHOT_SET output_res on v4, patch 0047 / patch-v4 0029: no bars, no 16:9 band in a tall half); games 2..N open without
#    taking the focus. While 2+ games run on this PC each holds itself to 60 at most (the module's local pace, patch
#    0071; rows 436 + 83: no launcher code, LICHII_COOP_LOCAL_PACE=off keeps the player's own cap); a PC that cannot
#    hold 60 in every window still gives the windows behind uneven leftovers: local_fps = 30 there. Discord's status
#    comes from game 1 only.
#  - Nobody's title is pressed: each player loads a save (or presses Continue) as in any join.
#  - Game 1 closing ends its server, so the others get the usual "the host left".

# The v3 instance folders' places (KitLocalDirsNotLinked, KitLocalCopied) and every Longshot 4 place: kit-paths.ps1, the one layout source.
if (-not (Get-Command Get-KitV4Layout -ErrorAction SilentlyContinue)) { . (Join-Path $PSScriptRoot 'kit-paths.ps1') }
# The game's own files that every game shares as they are (by name: the per-player text files the game writes beside
# its exe, coop-*.ini/.txt and the rest, stay each game's own).
$script:KitLocalLinkedPattern = '^(?i)(.+\.(exe|dll|bin|idx|png)|exefs_patches\.txt|longshot_title\.txt|coop-built-from\.txt)$'
# The folders a game does not start without (its files, the mods its built code needs).
$script:KitLocalDirsNeeded = @('romfs', 'mods')
$script:KitLocalKeys = @('LICHII_COOP_PAD', 'LICHII_COOP_KEYBOARD', 'LICHII_COOP_COLOR')
# Every variable a game of the session starts with (Set-KitLocalEnvironment), put back after the starts.
$script:KitLocalRunKeys = $script:KitLocalKeys + @('OOT_COOP_LOCAL_HOST', 'HOS_WINDOW_NOACTIVATE', 'HOS_FULLSCREEN', 'HOS_FPS_MAX',
    'HOS_ASPECT', 'HOS_OUTPUT_RES', 'HOS_WINDOW_SIZE', 'HOS_FOV_DEFAULT', 'LONGSHOT_SET')
# Row 325 (owner): every game of a local co-op session starts with its Field of view at 150% (each sees a half or a quarter
# of the screen), where the player kept the row's own 100%: Hookshot patch 0048, HOS_FOV_DEFAULT. Never saved; a game
# started alone is unchanged, and a Field of view the player chose stays theirs.
$script:KitLocalFov = 150
# The same on Longshot v4 (design-longshot4-ui 0048; v4 has no HOS_FOV_DEFAULT and its Field of view, system mod
# system/fov, no switch): LONGSHOT_SET, the run's own value over the player's, never written (game/crates/longshot-game/
# src/run_set.rs:1-8). It always wins, so the kit sets it only where the player kept the row's own 100%: their profile's
# settings/settings.toml (docs/dev/reference/switches.md:50, :121) has no other ["system/fov"] field_of_view (the file
# holds only what differs from the default; game/crates/longshot-game/src/settings_file.rs:1-28). A v3 game reads neither
# variable (as v4 reads no HOS_FOV_DEFAULT): each line takes its own. A game already running (local co-op started from
# its own page) keeps its own Field of view: v4 has no value for one run once started (coordinator answer (a)).
$script:KitLocalFovSet = "system/fov:field_of_view=$script:KitLocalFov"
# Longshot v4's Skip title screen (system/skip-title's skip_title_screen, off by default) decides at the game's start,
# before co-op runs (game/crates/longshot-game/src/runtime.rs arm_title_skip, which reads LONGSHOT_SET's run value
# before the settings file). A start that begins a session (local co-op, Host, Join) sets that one row off for the run,
# never written, so the title waits for the session as in 0.13.6 (design-longshot4-ui 0028). Only that row: the mod's
# other row (Skip opening) stays as the player set it (not HOS_SYSTEM_MODS_OFF, which would turn the whole mod off).
$script:KitSkipTitleOff = 'system/skip-title:skip_title_screen=0'
# LONGSHOT_SET as this script found it (the player's own entries are kept; ours are added to them).
$script:KitLocalListsAtLoad = @{ LONGSHOT_SET = $env:LONGSHOT_SET }

# (Add-KitEnvEntry: kit-paths.ps1, used by Start-KitV4Play too)

# The LONGSHOT_SET entry for local co-op's Field of view in a v4 game with that profile folder, '' when its player chose
# another Field of view (a number other than 100 in its settings.toml's ["system/fov"] table). No profile: the game has
# the system mods' defaults and writes nothing (docs/modding/system-mods.md:165-166): the entry.
function Get-KitLocalFovRunSet([string]$ProfileDir) {
    if (-not $ProfileDir) { return $script:KitLocalFovSet }
    $text = ''
    try { $text = [System.IO.File]::ReadAllText((Join-Path $ProfileDir 'settings\settings.toml')) } catch { return $script:KitLocalFovSet }
    $inFov = $false
    foreach ($line in ($text -split "`r?`n")) {
        if ($line -match '^\s*\[') { $inFov = $line -match '^\s*\[\s*"system/fov"\s*\]\s*(#.*)?$'; continue }
        if ($inFov -and $line -match '^\s*field_of_view\s*=\s*(-?\d+)\s*(#.*)?$') {
            return $(if ([int]$Matches[1] -ne 100) { '' } else { $script:KitLocalFovSet })
        }
    }
    return $script:KitLocalFovSet   # (no line: the default, 100%; a value that is no number reads the default too)
}

# The v4 run values a game of a co-op session starts with (local co-op, Host, Join): Skip title screen off for the run
# and, for local co-op ($Fov), the Field of view entry for its profile. Put back by the caller with the other run keys.
function Set-KitSessionLists([switch]$Fov, [string]$ProfileDir = '') {
    $set = Add-KitEnvEntry $script:KitLocalListsAtLoad.LONGSHOT_SET $script:KitSkipTitleOff
    if ($Fov) {
        $entry = Get-KitLocalFovRunSet $ProfileDir
        if ($entry) { $set = Add-KitEnvEntry $set $entry }
    }
    $env:LONGSHOT_SET = $set
}

# How many players on this PC: 1 (just you, as before) or 2 to 4 (local co-op). C2-2 (owner, 0.12.0): a key is never
# the answer by itself. A solo start asks nothing and is 1 game, always. More games only after the question
# (Read-KitLocalPlayersAnswer) is answered with 2, 3 or 4; it is asked when a digit 2 to 4 was pressed while Squadala
# started (Show-KitLocalPlayersHint says so) or when the last answer (hookshot\local-players.txt, written only from an
# answer) was 2 to 4. No key, Enter, N or 1 = 1 game. OOT_COOP_LOCAL_PLAYERS (1-4) sets it outright. A start with no
# console (input from a file or a pipe: unattended) is always 1 player and waits for nothing.
function Get-KitLocalPlayersLast([string]$Kit) {
    # (phase 2: coop-options.ini local_players, written by the setup window; a 0.13.x local-players.txt is read, never written)
    $text = ''
    try { $text = [System.IO.File]::ReadAllText((Join-Path $Kit 'coop-options.ini')) } catch { }
    $v = "$(Get-KitLocalIniValue $text 'local_players')"
    if ($v -match '^[1-4]$') { return [int]$v }
    $file = Join-Path $Kit 'hookshot\local-players.txt'
    try { if (Test-Path -LiteralPath $file) { $n = [int]"$(Get-Content -LiteralPath $file -TotalCount 1)".Trim(); if ($n -ge 1 -and $n -le 4) { return $n } } } catch { }
    return 1
}

function Test-KitLocalConsole {
    try { return -not [Console]::IsInputRedirected } catch { return $false }
}

# The digit pressed while Squadala starts (row 302: players pressed 2 and no question came). Between this hint and the
# question come other questions and key reads that throw typed-ahead keys away (the Character Select line at every
# start, the update and problem-report questions, the game build's questions in a process of its own). Each of them
# hands every key it reads or throws away to kit-paths.ps1 Save-KitLocalDigit, which keeps a 2, 3 or 4 in the file
# named here ($env:OOT_COOP_LOCAL_PRESSED: a file, so a child process's reads count too). It only makes the question
# come (C2-2). $env:OOT_COOP_LOCAL_HINT_AT: when the hint was said (UTC ticks), for the short window on a quick start.
$script:KitLocalPressedName = 'hookshot\local-players-pressed.txt'
$script:KitLocalWindowSeconds = 3
$script:KitLocalInGame = 'or in the game: the - menu, Multiplayer, Local co-op, Start the games'

function Show-KitLocalPlayersHint([string]$Kit) {
    $env:OOT_COOP_LOCAL_PRESSED = ''
    $env:OOT_COOP_LOCAL_HINT_AT = ''
    # (OOT_COOP_LOCAL_SETUP=1, Start Squadala Local Co-op.bat: the setup window opens anyway, nothing to press or keep)
    if ("$env:OOT_COOP_LOCAL_PLAYERS".Trim() -match '^[1-4]$' -or "$env:OOT_COOP_LOCAL_SETUP".Trim() -eq '1' -or -not (Test-KitLocalConsole)) { return }
    $file = Join-Path $Kit $script:KitLocalPressedName
    try { if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file -Force } } catch { }   # (a start before's)
    $env:OOT_COOP_LOCAL_PRESSED = $file
    $env:OOT_COOP_LOCAL_HINT_AT = "$([DateTime]::UtcNow.Ticks)"
    if (Test-KitLocalSaved $Kit) {
        Write-Host "Local co-op: press L = last setup ($(Get-KitLocalSetupSummary $Kit)), S or 2-4 = set up local co-op ($($script:KitLocalInGame))." -ForegroundColor Cyan
    } else {
        Write-Host "Local co-op (2 to 4 players on this PC): press S or 2-4 = set up local co-op ($($script:KitLocalInGame))." -ForegroundColor Cyan
    }
}

# The key kept by Save-KitLocalDigit since the hint ('2' to '4', 'L' or 'S'; '' none): once, the file taken out and the
# keeping ended (the question's own keys are not kept for a next start).
function Receive-KitLocalDigit {
    $file = "$env:OOT_COOP_LOCAL_PRESSED"
    $env:OOT_COOP_LOCAL_PRESSED = ''
    if (-not $file) { return '' }
    $got = ''
    try {
        if (Test-Path -LiteralPath $file) {
            $c = "$(Get-Content -LiteralPath $file -TotalCount 1)".Trim().ToUpperInvariant()
            if ($c -match '^[2-4LS]$') { $got = $c }
            Remove-Item -LiteralPath $file -Force
        }
    } catch { }
    return $got
}

# (a key that asks for local co-op: 2, 3, 4, L or S, upper case; '' for any other)
function Get-KitLocalKey($Key) {
    if (-not $Key) { return '' }
    $c = "$($Key.KeyChar)".ToUpperInvariant()
    if ($c -match '^[2-4LS]$') { return $c }
    return ''
}

# The seconds still to wait for a digit on a quick start: the hint stays on screen $script:KitLocalWindowSeconds from
# when it was said (a start with an update or a build is long past it: 0). No hint said: 0.
function Get-KitLocalWindowLeft {
    $at = "$env:OOT_COOP_LOCAL_HINT_AT"
    if ($at -notmatch '^\d+$') { return 0 }
    $gone = ([DateTime]::UtcNow - [DateTime]::new([long]$at, [DateTimeKind]::Utc)).TotalSeconds
    return [Math]::Max(0, $script:KitLocalWindowSeconds - $gone)
}

# The question (the kit's rule for a timed question, as Read-KitCharacterSelectAnswer: its line says what each key does
# and what no key does, with the seconds left; one line after says what happened). 2, 3 or 4 = that many games; 1, N,
# Enter = 1; no key in $Seconds = 1 and nothing written (no answer). Keys pressed before it are thrown away first, so the
# digit that made it ask never answers it. $ReadKey: tests (a scriptblock giving a key object or $null). Returns the
# count and whether it was answered: @{ Players; Answered }.
function Read-KitLocalPlayersAnswer([int]$Last = 1, [int]$Seconds = 15, [scriptblock]$ReadKey = $null) {
    $q = 'Players on this PC: press 2, 3 or 4 for local co-op (a game and a controller each), 1 or N for just you'
    Write-Host ''
    if ($Last -gt 1) { Write-Host "Last time: $Last players on this PC." }
    if (-not $ReadKey) { try { while ([Console]::KeyAvailable) { [void][Console]::ReadKey($true) } } catch { } }
    $end = (Get-Date).AddSeconds($Seconds)
    $left = -1
    while ((Get-Date) -lt $end) {
        $now = [int][Math]::Ceiling(($end - (Get-Date)).TotalSeconds)
        if ($now -ne $left) { $left = $now; Write-Host -NoNewline "`r$q (no key in $left s: just you)  " }
        $key = if ($ReadKey) { & $ReadKey } elseif ([Console]::KeyAvailable) { [Console]::ReadKey($true) } else { $null }
        if ($key) {
            $c = "$($key.KeyChar)"
            if ($c -match '^[2-4]$') { Write-Host $c; return @{ Players = [int]$c; Answered = $true } }
            if ($c -eq '1' -or "$($key.Key)" -eq 'N' -or "$($key.Key)" -eq 'Enter') { Write-Host '1'; return @{ Players = 1; Answered = $true } }
        }
        Start-Sleep -Milliseconds 100
    }
    Write-Host 'no key'
    return @{ Players = 1; Answered = $false }
}

# The key counts from wherever it was pressed since the hint: a key still waiting here, or one an earlier key read
# kept (Receive-KitLocalDigit). A quick start (no update, no build: a second or two) waits out the hint's short window
# with one line, so there is time to press it. design-local-coop-layouts phase 2: 2-4 or S = the setup window (that
# count, S: the last one); L = the last setup (coop-options.ini local_layout; none saved: L = S), started without the
# window when its plan has no Problems, else the window opens with them. No key = 1 game, no question (a saved setup
# too: the hint line says L). OOT_COOP_LOCAL_SETUP=1 (Start Squadala Local Co-op.bat) = the window, pre-filled.
# OOT_COOP_LOCAL_PLAYERS (1-4) answers outright (2-4 checked first: Problems open the window). $ReadKey and $Pressed
# (the characters pressed while the start ran): tests only. $Window: tests (seconds; -1 = what is left of the hint's
# window). $Monitors: tests (a monitor list instead of Windows').
function Read-KitLocalPlayers([string]$Kit, [int]$Seconds = 15, [scriptblock]$ReadKey = $null, [string[]]$Pressed = @(), [double]$Window = -1,
    [object[]]$Monitors = $null) {
    $given = "$env:OOT_COOP_LOCAL_PLAYERS".Trim()
    $console = $ReadKey -or (Test-KitLocalConsole)
    if ($given -match '^[1-4]$') {
        $n = [int]$given
        if ($n -ge 2 -and $console) {
            $problems = @(Get-KitLocalProblems $Kit $n $Monitors)
            if ($problems) { return Invoke-KitLocalSetup $Kit $n $problems $Seconds $ReadKey $Monitors }
        }
        return $n
    }
    # (the window needs a desktop, not a console: Start Squadala Local Co-op.bat's start opens it either way)
    if ("$env:OOT_COOP_LOCAL_SETUP".Trim() -eq '1') { return Invoke-KitLocalSetup $Kit 0 @() $Seconds $ReadKey $Monitors }
    if (-not $console) { return 1 }
    $asked = Receive-KitLocalDigit
    if (-not $ReadKey) {
        try {
            while ([Console]::KeyAvailable) {   # (only what was pressed already: no wait; the last such key counts)
                $k = Get-KitLocalKey ([Console]::ReadKey($true))
                if ($k) { $asked = $k }
            }
        } catch { }
    } else {
        foreach ($c in $Pressed) { $k = Get-KitLocalKey ([pscustomobject]@{ KeyChar = "$c" }); if ($k) { $asked = $k } }   # (tests: keys pressed during the start)
    }
    $left = if ($Window -ge 0) { $Window } else { Get-KitLocalWindowLeft }
    if (-not $asked -and $left -gt 0) {
        $end = (Get-Date).AddSeconds($left)
        $shown = -1
        $keys = if (Test-KitLocalSaved $Kit) { 'L, S, 2, 3 or 4' } else { 'S, 2, 3 or 4' }
        while (-not $asked -and (Get-Date) -lt $end) {
            $now = [int][Math]::Ceiling(($end - (Get-Date)).TotalSeconds)
            if ($now -ne $shown) { $shown = $now; Write-Host -NoNewline "`rLocal co-op: press $keys now (the game starts in $now s; $($script:KitLocalInGame))  " }
            $key = if ($ReadKey) { & $ReadKey } else { try { if ([Console]::KeyAvailable) { [Console]::ReadKey($true) } } catch { $null } }
            $asked = Get-KitLocalKey $key
            if (-not $asked) { Start-Sleep -Milliseconds 100 }
        }
        Write-Host ''
    }
    if (-not $asked) { return 1 }
    if ($asked -eq 'L' -and (Test-KitLocalSaved $Kit)) {
        $n = [Math]::Max(2, (Get-KitLocalPlayersLast $Kit))
        $problems = @(Get-KitLocalProblems $Kit $n $Monitors)
        if ($problems) { return Invoke-KitLocalSetup $Kit $n $problems $Seconds $ReadKey $Monitors }
        Write-Host "Starting the last setup: $(Get-KitLocalSetupSummary $Kit). Next start: press S to change it."
        return $n
    }
    $n = if ($asked -match '^[2-4]$') { [int]$asked } else { 0 }
    return Invoke-KitLocalSetup $Kit $n @() $Seconds $ReadKey $Monitors
}

# ---- The setup's saved keys (design-local-coop-layouts phase 2; the window itself: local-setup.ps1) ----
# A saved setup = the kit's coop-options.ini has local_layout (written by the setup window's Start, or by hand). A
# 0.13.x hookshot\local-players.txt alone is not one: it only pre-fills the count.
function Test-KitLocalSaved([string]$Kit) {
    $text = ''
    if ($Kit) { try { $text = [System.IO.File]::ReadAllText((Join-Path $Kit 'coop-options.ini')) } catch { } }
    return [bool]"$(Get-KitLocalIniValue $text 'local_layout')"
}

# Is this a Longshot 4 kit (the 0.14 start, longshot-install.ps1 Get-SquadalaProgramSource: longshot4\Longshot.exe and its
# squadala-program.json)? Longshot 4 has no split screen (Start-KitLocalSplit is the 0.13 game's, patch 0047's views).
# (the same rule, read here: the hint at Start Squadala's start comes before longshot-install.ps1 is loaded)
function Test-KitLocalV4([string]$Kit) {
    if (-not $Kit) { return $false }
    $dir = Join-Path $Kit 'longshot4'
    if (-not (Test-Path -LiteralPath (Join-Path $dir 'Longshot.exe') -PathType Leaf)) { return $false }
    try { return [bool]"$(([System.IO.File]::ReadAllText((Join-Path $dir 'squadala-program.json')) | ConvertFrom-Json).made_for)" } catch { return $false }
}

# The ONE plan a setup starts (the setup window's picture, its Problems, Get-KitLocalProblems, Get-KitLocalSetupSummary):
# $Choice = @{ Players; Split; Layout; Monitors; Share; Fit } (Get-KitLocalSetupStart's or the window's). Split screen is
# only on the 0.13 game (-V4: never): one game, full screen on player 1's monitor (Start-KitLocalSplit; the views are
# the game's own), else $Choice.Players games by Get-KitLocalPlan. Returns @{ Split (what the start does); Plan }.
function Get-KitLocalSetupPlan([object[]]$Monitors, [hashtable]$Choice, [switch]$V4) {
    $split = [bool]$Choice.Split -and -not $V4
    $planChoice = if ($split) { @{ Layout = 'monitors'; Monitors = @(@($Choice.Monitors) | Select-Object -First 1); Share = 'side'; Fit = 'fill' } } else { $Choice }
    return @{ Split = $split; Plan = (Get-KitLocalPlan $Monitors $(if ($split) { 1 } else { [int]$Choice.Players }) $planChoice) }
}

# The Problems of the saved setup for $Players games (Get-KitLocalSetupPlan's: split- and v4-aware; none when no layout is saved).
function Get-KitLocalProblems([string]$Kit, [int]$Players, [object[]]$Monitors = $null) {
    if ($Players -lt 2 -or -not (Get-KitLocalChoice $Kit).Layout) { return @() }
    if (-not $Monitors) { $Monitors = Get-KitLocalMonitors }
    $c = Get-KitLocalSetupStart $Kit $Players
    return @((Get-KitLocalSetupPlan $Monitors $c -V4:$c.V4).Plan.Problems)
}

# The words for each local_layout (the setup window's list, the hint's "last setup").
$script:KitLocalLayoutWords = [ordered]@{
    auto = 'Auto: own monitor each if there are enough, else shared'
    monitors = 'Full screen, one monitor each'
    side = 'Side by side (one monitor)'
    stacked = 'Top and bottom (one monitor)'
    quarters = 'Quarters (one monitor)'
    tile = 'Shared monitor (as before)'
    free = 'Free: windows as the game opens them'
}
$script:KitLocalLayoutShort = @{ auto = 'auto'; monitors = 'own monitor each'; side = 'side by side'; stacked = 'top and bottom'
    quarters = 'quarters'; tile = 'shared monitor'; free = 'free windows' }

# "2 players, own monitor each" (the saved setup, for the hint and the L line; split only where the start does it:
# Get-KitLocalSetupStart's Split, never on Longshot 4).
function Get-KitLocalSetupSummary([string]$Kit) {
    $c = Get-KitLocalSetupStart $Kit
    $how = if ($c.Split) { 'split screen' } else { $w = $script:KitLocalLayoutShort[$c.Layout]; if ($w) { $w } else { $c.Layout } }
    return "$($c.Players) players, $how"
}

# What the setup window starts with: the saved keys (Get-KitLocalChoice), the count $Players (0: the saved local_players,
# else local-players.txt, else 2), local_split (off on Longshot 4: V4, Test-KitLocalV4), layout auto when none is saved
# (phase 2's default). Looks: per player @{ Name; Color } ('' = keep that player's own).
function Get-KitLocalSetupStart([string]$Kit, [int]$Players = 0) {
    $c = Get-KitLocalChoice $Kit
    if ($Players -lt 2 -or $Players -gt 4) { $Players = [Math]::Max(2, (Get-KitLocalPlayersLast $Kit)) }
    $looks = @(1..4 | ForEach-Object { @{ Name = ''; Color = '' } })
    $v4 = Test-KitLocalV4 $Kit
    return @{ Players = $Players; V4 = $v4; Split = ((Get-KitLocalSplitWanted $Kit) -and -not $v4); Layout = $(if ($c.Layout) { $c.Layout } else { 'auto' })
        Monitors = @($c.Monitors); Share = $(if ($c.Share) { $c.Share } else { 'side' }); Fit = $(if ($c.Fit) { $c.Fit } else { 'fill' }); Looks = $looks }
}

# The window's Start: every key into the kit's coop-options.ini (local_players, local_split (not on Longshot 4: it has
# no split screen, the key stays as it is), local_layout, local_monitors, local_share, local_fit). The looks, this start
# ($script:KitLocalSetupLooks; '' = keep): player 1's colour is the kit's own color (the file the game's look row writes
# for game 1, coop_title.cpp LookFile) and LICHII_COOP_COLOR (play.ps1 read it before; the start hands it to game 1);
# player 1's name: Set-KitLocalPlayer1Name at the start; players 2-4: Write-KitLocalPlayer.
function Save-KitLocalSetup([string]$Kit, [hashtable]$Choice) {
    $file = Join-Path $Kit 'coop-options.ini'
    $text = ''
    try { $text = [System.IO.File]::ReadAllText($file) } catch { }
    $mon = @($Choice.Monitors | ForEach-Object { "$_".Trim() })
    while ($mon.Count -and -not $mon[-1]) { $mon = @($mon | Select-Object -First ($mon.Count - 1)) }
    $set = @(, @('local_players', "$($Choice.Players)"))
    if (-not (Test-KitLocalV4 $Kit)) { $set += , @('local_split', $(if ($Choice.Split) { 'on' } else { 'off' })) }
    $set += @(@('local_layout', "$($Choice.Layout)"), @('local_monitors', ($mon -join ',')), @('local_share', "$($Choice.Share)"), @('local_fit', "$($Choice.Fit)"))
    $script:KitLocalSetupLooks = @($Choice.Looks)
    $c1 = "$((Get-KitLocalSetupLook 1).Color)"
    if ($c1) { $set += , @('color', $c1); $env:LICHII_COOP_COLOR = $c1 }
    foreach ($kv in $set) { $text = Set-KitLocalIniValue $text $kv[0] $kv[1] -Spaced }
    [System.IO.File]::WriteAllText($file, $text)
}

# Player $Player's look from the setup window at this start: @{ Name; Color } ('' = keep that player's own). A name the
# game would not take (coop-ini.ps1 Test-CoopName) is kept as the player's own.
function Get-KitLocalSetupLook([int]$Player) {
    $want = $null
    if ($script:KitLocalSetupLooks -and @($script:KitLocalSetupLooks).Count -ge $Player) { $want = @($script:KitLocalSetupLooks)[$Player - 1] }
    $name = if ($want) { "$($want.Name)".Trim() } else { '' }
    if ($name -and (Get-Command Test-CoopName -ErrorAction SilentlyContinue) -and -not (Test-CoopName $name)) { $name = '' }
    return @{ Name = $name; Color = $(if ($want) { "$($want.Color)".Trim() } else { '' }) }
}

# Player 1's name from the setup window into game 1's own coop.ini ($CoopIni: v3 beside the game's exe, v4 profile 1's,
# Get-KitV4Layout CoopIni), where the game reads its name (Options::Read). Nothing when the window left it empty.
function Set-KitLocalPlayer1Name([string]$CoopIni) {
    $name = (Get-KitLocalSetupLook 1).Name
    if (-not $name -or -not $CoopIni) { return }
    $text = ''
    try { $text = [System.IO.File]::ReadAllText($CoopIni) } catch { }
    [System.IO.File]::WriteAllText($CoopIni, (Set-KitLocalIniValue $text 'name' $name -Spaced))
}

# The setup window for $Players games (0: the saved count), $Problems said at its top (why it opened). Start: the keys
# saved, the count returned; Start alone (Esc): 1. Windows.Forms not there (no desktop, server core): one console line
# and the console question (Read-KitLocalPlayersAnswer), its answer saved as local_players.
function Invoke-KitLocalSetup([string]$Kit, [int]$Players, [string[]]$Problems = @(), [int]$Seconds = 15, [scriptblock]$ReadKey = $null,
    [object[]]$Monitors = $null) {
    $start = Get-KitLocalSetupStart $Kit $Players
    $choice = $null
    try {
        if (-not (Get-Command Show-KitLocalSetup -ErrorAction SilentlyContinue)) { . (Join-Path $PSScriptRoot 'local-setup.ps1') }
        $choice = Show-KitLocalSetup $Kit $start $Problems $Monitors
    } catch {
        Write-Host "The local co-op setup window could not open ($($_.Exception.Message)); the question here instead." -ForegroundColor Yellow
        foreach ($p in $Problems) { Write-Host $p -ForegroundColor Yellow }
        if (-not $ReadKey -and -not (Test-KitLocalConsole)) { Write-Host 'Starting 1 game (just you).'; return 1 }
        $a = Read-KitLocalPlayersAnswer (Get-KitLocalPlayersLast $Kit) $Seconds $ReadKey
        if ($a.Answered) {
            $file = Join-Path $Kit 'coop-options.ini'
            try { $t = ''; try { $t = [System.IO.File]::ReadAllText($file) } catch { }; [System.IO.File]::WriteAllText($file, (Set-KitLocalIniValue $t 'local_players' "$($a.Players)" -Spaced)) } catch { }
        }
        if ($a.Players -gt 1) { Write-Host "Starting $($a.Players) games (local co-op)." } else { Write-Host 'Starting 1 game (just you).' }
        return $a.Players
    }
    if (-not $choice -or [int]$choice.Players -lt 2) { Write-Host 'Starting 1 game (just you).'; return 1 }
    Save-KitLocalSetup $Kit $choice
    Write-Host "Starting $($choice.Players) games (local co-op: $(Get-KitLocalSetupSummary $Kit)). Next start: L = this setup again, S = change it."
    return [int]$choice.Players
}

# A UDP port on 127.0.0.1 nobody holds, from $From up (the session's; a Host.bat server may hold the kit's 27510).
function Get-KitLocalPort([int]$From = 27560) {
    for ($p = $From; $p -lt $From + 40; $p++) {
        $u = $null
        try {
            $u = New-Object System.Net.Sockets.UdpClient (New-Object System.Net.IPEndPoint ([System.Net.IPAddress]::Loopback, $p))
            return $p
        } catch { } finally { if ($u) { $u.Close() } }
    }
    return $From
}

function New-KitLocalPassword {
    return [guid]::NewGuid().ToString('N').Substring(0, 24)
}

# The value of $Key in an ini text (the last active line), '' when none.
function Get-KitLocalIniValue([string]$Text, [string]$Key) {
    $v = ''
    foreach ($l in ($Text -split "`r?`n")) {
        $t = $l.Trim()
        if ($t -match '^[#;]') { continue }
        $eq = $t.IndexOf('=')
        if ($eq -gt 0 -and $t.Substring(0, $eq).Trim() -ieq $Key) { $v = $t.Substring($eq + 1).Trim() -replace '\s+[#;].*$', '' }
    }
    return $v
}

# $Text with $Key = $Value (the active line replaced, else added); $Spaced: "key = value", else "KEY=value".
function Set-KitLocalIniValue([string]$Text, [string]$Key, [string]$Value, [switch]$Spaced) {
    $line = if ($Spaced) { "$Key = $Value" } else { "$Key=$Value" }
    $lines = @($Text -split "`r?`n")
    $done = $false
    for ($i = 0; $i -lt $lines.Count; $i++) {
        $t = $lines[$i].Trim()
        if ($t -match '^[#;]') { continue }
        $eq = $t.IndexOf('=')
        if ($eq -gt 0 -and $t.Substring(0, $eq).Trim() -ieq $Key) { $lines[$i] = if ($done) { "# $($lines[$i])" } else { $line }; $done = $true }
    }
    if (-not $done) {
        $lines = @($lines | Where-Object { $_ -ne '' }) + $line
        return ($lines -join "`r`n") + "`r`n"
    }
    return ($lines -join "`r`n")
}

# The frame cap every local game runs at: coop-options.ini local_fps = 30 or 60 (Longshot's 30 FPS cap or the
# console's 60), else 0: no cap of ours, each game keeps the player's own frame_rate_cap (uncapped, as up to 0.11.12).
function Get-KitLocalFps([string]$Kit) {
    $text = ''
    try { $text = [System.IO.File]::ReadAllText((Join-Path $Kit 'coop-options.ini')) } catch { }
    $v = Get-KitLocalIniValue $text 'local_fps'
    if ($v -eq '30') { return 30 }
    if ($v -eq '60') { return 60 }
    return 0
}

# Same file (a hard link to it, or a copy that is still the same): length and time agree.
function Test-KitLocalSame([System.IO.FileInfo]$A, [string]$B) {
    if (-not (Test-Path -LiteralPath $B -PathType Leaf)) { return $false }
    $b = Get-Item -LiteralPath $B -Force
    return $A.Length -eq $b.Length -and $A.LastWriteTimeUtc -eq $b.LastWriteTimeUtc
}

# Brings player N's folder ($Inst) up to the game's ($Game): links what is shared, copies once what a game writes in
# place, leaves the player's own files. A file the game changed since (a rebuild, an update) is linked again.
# Returns the lines to say (problems only).
function Sync-KitLocalInstance([string]$Game, [string]$Inst) {
    $said = @()
    New-Item -ItemType Directory -Force -Path $Inst | Out-Null
    foreach ($d in @(Get-ChildItem -LiteralPath $Game -Directory -Force -ErrorAction SilentlyContinue)) {
        if ($script:KitLocalDirsNotLinked -contains $d.Name -or $d.Name -like 'autotest*' -or $d.Name -like '*.old*' -or $d.Name -like '*.bak*') { continue }
        $to = Join-Path $Inst $d.Name
        $item = Get-Item -LiteralPath $to -Force -ErrorAction SilentlyContinue   # (also a link whose folder is gone)
        if ($item) {
            if ($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
                # (a junction made before: kept while it names this game's folder; a game folder moved since, its kit
                # copied or the game built somewhere else, left it naming the old place: made again)
                $target = "$(@($item.Target)[0])" -replace '^\\\\[?]\\|^\\[?][?]\\', ''
                $target = $target.TrimEnd('\')
                if ($target -ieq $d.FullName.TrimEnd('\')) { continue }
                try { [System.IO.Directory]::Delete($to, $false) } catch { $said += "Local co-op: could not renew the link $to ($($_.Exception.Message))."; continue }
            } else {
                # (a folder of its own, made by that game before the game's folder had one of that name: an empty one holds
                # nothing to keep and is linked; one with things in it is the player's. Never removed with its content.)
                $empty = $false
                try {
                    if (-not @(Get-ChildItem -LiteralPath $to -Force -ErrorAction Stop)) { [System.IO.Directory]::Delete($to, $false); $empty = $true }
                } catch { }
                if (-not $empty) { $said += "Local co-op: $to is a folder of its own, not the game's: left as it is."; continue }
            }
        }
        try { New-Item -ItemType Junction -Path $to -Target $d.FullName -ErrorAction Stop | Out-Null }
        catch { $said += "Local co-op: could not link $($d.Name) into $Inst ($($_.Exception.Message))." }
    }
    foreach ($f in @(Get-ChildItem -LiteralPath $Game -File -Force -ErrorAction SilentlyContinue)) {
        $to = Join-Path $Inst $f.Name
        if ($script:KitLocalCopied -contains $f.Name) {
            if (-not (Test-Path -LiteralPath $to)) { try { Copy-Item -LiteralPath $f.FullName -Destination $to -ErrorAction Stop } catch { } }
            continue
        }
        if ($f.Name -notmatch $script:KitLocalLinkedPattern) { continue }
        if (Test-KitLocalSame $f $to) { continue }
        try {
            if (Test-Path -LiteralPath $to) { Remove-Item -LiteralPath $to -Force -ErrorAction Stop }
            try { New-Item -ItemType HardLink -Path $to -Target $f.FullName -ErrorAction Stop | Out-Null }
            catch { Copy-Item -LiteralPath $f.FullName -Destination $to -ErrorAction Stop }   # (a drive without hard links)
        } catch { $said += "Local co-op: could not put $($f.Name) into $Inst ($($_.Exception.Message))." }
    }
    New-Item -ItemType Directory -Force -Path (Join-Path $Inst 'user') | Out-Null
    return $said
}

# The game's folders as player N's game will see them (romfs, mods, ...): one line for each link that is missing or does
# not show what the game's own folder holds. Such a game starts without the game's files or mods and stops at its start:
# it is not started, and the line says why. A folder of the instance's own (Sync-KitLocalInstance leaves it) counts only
# when a game does not start without it (KitLocalDirsNeeded) and it lacks something of the game's; what it has more than
# the game's is the player's. Nothing when all is well.
function Test-KitLocalLinks([string]$Game, [string]$Inst) {
    $bad = @()
    foreach ($d in @(Get-ChildItem -LiteralPath $Game -Directory -Force -ErrorAction SilentlyContinue)) {
        if ($script:KitLocalDirsNotLinked -contains $d.Name -or $d.Name -like 'autotest*' -or $d.Name -like '*.old*' -or $d.Name -like '*.bak*') { continue }
        $to = Join-Path $Inst $d.Name
        $item = Get-Item -LiteralPath $to -Force -ErrorAction SilentlyContinue
        $own = $item -and -not ($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint)
        if ($own -and $script:KitLocalDirsNeeded -notcontains $d.Name) { continue }
        # (read twice when something lacks: game 1 runs and may be writing in a shared folder such as cache right then)
        for ($try = 0; $try -lt 2; $try++) {
            if ($try) { Start-Sleep -Milliseconds 300 }
            $want = @(Get-ChildItem -LiteralPath $d.FullName -Force -Name -ErrorAction SilentlyContinue)
            $seen = @(Get-ChildItem -LiteralPath $to -Force -Name -ErrorAction SilentlyContinue)
            $lacks = @($want | Where-Object { $seen -notcontains $_ })
            if (-not $lacks) { break }
        }
        if (-not $lacks) { continue }
        $line = "Local co-op: $to shows $($want.Count - $lacks.Count) of the $($want.Count) things in the game's $($d.Name) folder"
        if ($own) { $bad += "$line. It is a folder of its own: move it somewhere else, then start again."; continue }
        $names = if ($item) { "$(@($item.Target)[0])" } else { 'nothing' }
        $bad += "$line (it names $names). Close every game and start again; if it says this again, run collect-logs."
    }
    return $bad
}

# Player N's own files for this session (N 2 to 4): coop.ini (the session; the name kept, else "Player N"),
# coop-player.ini (the controller: pad N and no keyboard unless the player chose another there), coop-kit.txt,
# player-key.txt (made once), and on the v3 start the game's options file (Get-KitV3OptionsFile: a window, no Discord status, the pad's camera; the frame cap only
# with local_fps, else the player's own stays). -V4: no options file (the kit never writes settings.toml; game N's
# window, camera and cap are play --set run settings, Get-KitV4LocalSet).
function Write-KitLocalPlayer([string]$Inst, [string]$Kit, [int]$Player, [int]$Port, [string]$Password, [int]$Fps, [switch]$V4) {
    New-Item -ItemType Directory -Force -Path $Inst | Out-Null
    $ini = Join-Path $Inst 'coop.ini'
    $before = ''
    try { $before = [System.IO.File]::ReadAllText($ini) } catch { }
    $name = Get-KitLocalIniValue $before 'name'
    $want = Get-KitLocalSetupLook $Player   # (the setup window's, this start)
    if ($want.Name) { $name = $want.Name }
    if (-not $name) { $name = "Player $Player" }
    $look = @(($before -split "`r?`n") | Where-Object { $_ -match '^\s*(color|look_[a-z_]+)\s*=' })
    $text = "# Local co-op (Start Squadala, scripts\local-coop.ps1): player $Player of this PC, written at each start.`r`n" +
        "server = 127.0.0.1`r`nport = $Port`r`nname = $name`r`npassword = $Password`r`n" + $(if ($look) { ($look -join "`r`n") + "`r`n" } else { '' })
    [System.IO.File]::WriteAllText($ini, $text)

    $own = Join-Path $Inst 'coop-player.ini'
    $mine = ''
    try { $mine = [System.IO.File]::ReadAllText($own) } catch { }
    if (-not $mine) {
        $mine = "# This player's own co-op settings (controller, keyboard, look) on a PC where several games share one kit.`r`n" +
            "# Everything else is in the kit's coop-options.ini. Written by the game.`r`n"
    }
    if (-not (Get-KitLocalIniValue $mine 'LICHII_COOP_PAD')) { $mine = Set-KitLocalIniValue $mine 'LICHII_COOP_PAD' "$Player" }
    if (-not (Get-KitLocalIniValue $mine 'LICHII_COOP_KEYBOARD')) { $mine = Set-KitLocalIniValue $mine 'LICHII_COOP_KEYBOARD' 'off' }
    # (the window's tunic: this game's look file, coop-player.ini over the kit's coop-options.ini; coop_title.cpp LookFile.
    # coop.ini's color is read only by a game with neither file, never by a local co-op game.)
    if ($want.Color) { $mine = Set-KitLocalIniValue $mine 'color' $want.Color -Spaced }
    [System.IO.File]::WriteAllText($own, $mine)
    [System.IO.File]::WriteAllText((Join-Path $Inst 'coop-kit.txt'), "$Kit`r`n")
    $key = Join-Path $Inst 'player-key.txt'
    if (-not (Test-Path -LiteralPath $key) -or -not "$(Get-Content -LiteralPath $key -TotalCount 1)".Trim()) {
        [System.IO.File]::WriteAllText($key, [guid]::NewGuid().ToString('N') + "`r`n")
    }
    if ($V4) { return }
    $ls = Get-KitV3OptionsFile $Inst
    $o = ''
    try { $o = [System.IO.File]::ReadAllText($ls) } catch { }
    # (fullscreen_monitor_id empty = Auto: a full-screen slot fills the monitor its window is on, not player 1's saved one,
    # design-local-coop-layouts R1)
    $set = @(@('fullscreen', '0'), @('fullscreen_monitor_id', ''), @('discord_status', '0'), @('mouse_camera', '0'))
    if ($Fps -gt 0) { $set += , @('frame_rate_cap', $(if ($Fps -eq 30) { '-1' } else { '0' })) }
    foreach ($kv in $set) {
        $o = Set-KitLocalIniValue $o $kv[0] $kv[1]
    }
    [System.IO.File]::WriteAllText($ls, $o)
}

# The windows' places: 2 side by side, each the whole height of its half (row 301: a split screen's half, not a 16:9
# band in its middle), 3 and 4 in quarters of $Work (left, top, right, bottom), in physical pixels. [x, y, w, h] each.
# Each game draws a picture of its own window's shape (Get-KitLocalClient, Set-KitLocalEnvironment: Hookshot patch 0047).
# $Shape (design-local-coop-layouts phase 1; Get-KitLocalGrid): tile = the above (the default), side, stacked, quarters.
function Get-KitLocalRects([int[]]$Work, [int]$Count, [string]$Shape = 'tile') {
    $w = $Work[2] - $Work[0]; $h = $Work[3] - $Work[1]
    $g = Get-KitLocalGrid $Work $Count $Shape
    $cols = $g[0]; $rows = $g[1]
    $cw = [int][math]::Floor($w / $cols); $ch = [int][math]::Floor($h / $rows)
    $out = @()
    for ($i = 0; $i -lt $Count; $i++) {
        $out += , @(($Work[0] + ($i % $cols) * $cw), ($Work[1] + [math]::Floor($i / $cols) * $ch), $cw, $ch)
    }
    return , $out
}

# How $Count windows share one work area ([left, top, right, bottom]): @(columns, rows, the shape used). tile = as before
# (2 side by side, 3-4 quarters); side = columns, the whole height (4 -> 2x2: a 4th column is narrower than 1:2);
# stacked = rows, the whole width, unless a row is under 360 px (the game's least picture) or wider than 48:9 (its widest
# shape): then 2x2 for 3-4, side by side for 2; quarters = 2x2. One window: the whole area.
function Get-KitLocalGrid([int[]]$Work, [int]$Count, [string]$Shape = 'tile') {
    $w = [double]($Work[2] - $Work[0]); $h = [double]($Work[3] - $Work[1])
    if ($Count -le 1) { return , @(1, 1, $Shape) }
    switch ($Shape) {
        'side' { if ($Count -ge 4) { return , @(2, 2, 'side') }; return , @($Count, 1, 'side') }
        'stacked' {
            $rh = $h / $Count
            if ($rh -ge 360 -and $w / $rh -le 48.0 / 9) { return , @(1, $Count, 'stacked') }
            if ($Count -ge 3) { return , @(2, 2, 'quarters') }
            return , @(2, 1, 'side')
        }
        'quarters' { return , @(2, 2, 'quarters') }
    }
    return , @(2, $(if ($Count -le 2) { 1 } else { 2 }), 'tile')
}

# The client area (the picture's part, without the title bar and frame) of a game window placed at $Rect, in physical
# pixels: [w, h]. $Frame is the window frame's [left, top, right, bottom] at the monitor's DPI (KitLocalWin32.Frame: the
# game's window is WS_OVERLAPPEDWINDOW, host/display.c). @(0, 0) when it would be too small for a picture.
function Get-KitLocalClient([int[]]$Rect, [int[]]$Frame) {
    $w = $Rect[2] - ($Frame[2] - $Frame[0]); $h = $Rect[3] - ($Frame[3] - $Frame[1])
    if ($w -lt 320 -or $h -lt 360) { return , @(0, 0) }
    return , @([int]$w, [int]$h)
}

# The game's own output size in $Folder's options file (v3, Get-KitV3OptionsFile) (output_res=<w>x<h>, or a number saved before:
# host/nn_applet.c hos_output_parse; a number is 16:9 at its height), @(0, 0) when it has none (the game picks its own then).
function Get-KitLocalOutputSize([string]$Folder) {
    $text = ''
    try { $text = [System.IO.File]::ReadAllText((Get-KitV3OptionsFile $Folder)) } catch { return , @(0, 0) }
    $v = Get-KitLocalIniValue $text 'output_res'
    if ($v -match '^\s*(\d+)\s*[xX]\s*(\d+)\s*$') { return , @([int]$Matches[1], [int]$Matches[2]) }
    $h = 0
    switch ("$v".Trim()) { '1' { $h = 1440 } '2' { $h = 2160 } '3' { $h = 1080 } '4' { $h = 1440 } '5' { $h = 2880 } }
    if ($h -le 0) { return , @(0, 0) }
    return , @([int][math]::Round($h * 16 / 9), $h)
}

# (its height only, 0 when none)
function Get-KitLocalOutputHeight([string]$Folder) { return (Get-KitLocalOutputSize $Folder)[1] }

# A game's run switches for its window's shape (Hookshot patch 0047, patch-v4 0029): HOS_OUTPUT_RES (a v3 game) and
# OutputSet (a v4 game: LONGSHOT_SET's system/graphics:output_res, v4 has no HOS_OUTPUT_RES; Set-KitLocalEnvironment adds
# it after Set-KitSessionLists, which builds LONGSHOT_SET again for each game) the client area's size in physical
# pixels (a multiple of 8 each way; at most 5120 x 2880's pixels, the shape kept), HOS_ASPECT its shape (w:h, also when
# the size is not taken), HOS_WINDOW_SIZE the client at 96 dpi (so the window opens at its size). @{} for no client
# (Get-KitLocalClient @(0, 0)): the game's own picture.
# $Own (the player's own output_res, Get-KitLocalOutputSize; @(0, 0) none) lowers the size only as much as it lowered the
# picture before the fill (row 451): its pixels over the width its shape had letterboxed in this window. A 4K screen
# at 150 % with output_res 1920x1080: a 1898 x 2032 half had a 1898-wide 16:9 band, 1920 >= 1898: the full 1896x2032
# (it was 1008x1080, the own HEIGHT kept, a picture stretched 1.9x); output_res 1280x720 there: two thirds each way.
function Get-KitLocalShapeEnv([int[]]$Client, [int]$Dpi, [int[]]$Own = @(0, 0)) {
    if (-not $Client -or $Client[0] -le 0 -or $Client[1] -le 0) { return @{} }
    $w = [double]$Client[0]; $h = [double]$Client[1]
    $k = 1.0
    if ($Own -and $Own.Count -ge 2 -and $Own[0] -gt 0 -and $Own[1] -gt 0) {
        $band = [math]::Min($w, $h * $Own[0] / $Own[1])   # (the width the player's own shape had in this window)
        if ($Own[0] -lt $band) { $k = $Own[0] / $band }
    }
    if ($w * $h * $k * $k -gt 5120.0 * 2880) { $k = [math]::Sqrt(5120.0 * 2880 / ($w * $h)) }
    $ow = [int]([math]::Floor($w * $k / 8) * 8); $oh = [int]([math]::Floor($h * $k / 8) * 8)
    if ($Dpi -le 0) { $Dpi = 96 }
    $out = @{ HOS_ASPECT = "$($Client[0]):$($Client[1])" }
    if ($ow -ge 320 -and $oh -ge 360) {
        $out['HOS_OUTPUT_RES'] = "${ow}x${oh}"
        $out['OutputSet'] = "system/graphics:output_res=${ow}x${oh}"
    }
    $out['HOS_WINDOW_SIZE'] = "$([int][math]::Round($w * 96 / $Dpi))x$([int][math]::Round($h * 96 / $Dpi))"
    return $out
}

function Initialize-KitLocalWin32 {
    if ('KitLocalWin32' -as [type]) { return }
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class KitLocalWin32 {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr h, uint cmd);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hh, uint flags);
    [DllImport("user32.dll")] public static extern bool SystemParametersInfo(uint a, uint b, int[] r, uint c);
    public static IntPtr MainWindow(uint pid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid && IsWindowVisible(h) && GetWindow(h, 4) == IntPtr.Zero) { found = h; return false; } return true; }, IntPtr.Zero);
        return found;
    }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, int[] r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, int[] r);
    [DllImport("user32.dll")] public static extern IntPtr MonitorFromWindow(IntPtr h, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr MonitorFromPoint(long pt, uint flags);
    [DllImport("user32.dll")] public static extern bool GetMonitorInfo(IntPtr m, int[] info);
    [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] static extern bool AdjustWindowRectExForDpi(int[] r, uint style, bool menu, uint ex, uint dpi);
    [DllImport("shcore.dll")] static extern int GetDpiForMonitor(IntPtr m, int kind, out uint x, out uint y);
    // Row 301 (a 4K screen at 150 %): Windows PowerShell is not DPI aware, so Windows answered it in scaled pixels
    // (2560 x 1400 for 3840 x 2100) and the windows came out two thirds of their size. Every call here runs with this
    // thread per-monitor aware (v2, -4), as the game is (host/hos_main.c SetProcessDpiAwarenessContext): physical pixels.
    static IntPtr Aware() { try { return SetThreadDpiAwarenessContext(new IntPtr(-4)); } catch (Exception) { return IntPtr.Zero; } }
    static void Back(IntPtr old) { if (old != IntPtr.Zero) { try { SetThreadDpiAwarenessContext(old); } catch (Exception) { } } }
    public static int[] WorkArea() { IntPtr o = Aware(); try { int[] r = new int[4]; SystemParametersInfo(0x30, 0, r, 0); return r; } finally { Back(o); } }
    // (the primary monitor's DPI: 96 at 100 %, 144 at 150 %)
    public static int Dpi() { return DpiAt(0, 0); }
    // (the DPI of the monitor at x, y: the nearest one)
    public static int DpiAt(int px, int py) {
        IntPtr o = Aware();
        try {
            long pt = ((long)py << 32) | (uint)px; uint x, y;
            return GetDpiForMonitor(MonitorFromPoint(pt, 2), 0, out x, out y) == 0 && x > 0 ? (int)x : 96;
        }
        catch (Exception) { return 96; } finally { Back(o); }
    }
    // (the game window's frame at that DPI, [left, top, right, bottom] around a client at 0,0: WS_OVERLAPPEDWINDOW)
    public static int[] Frame(int dpi) {
        int[] r = new int[4];
        try { if (AdjustWindowRectExForDpi(r, 0x00CF0000, false, 0, (uint)dpi)) return r; } catch (Exception) { }
        int b = 8 * dpi / 96; return new int[] { -b, -(b + 23 * dpi / 96), b, b };
    }
    public static bool Place(IntPtr h, int x, int y, int w, int hh) {
        IntPtr o = Aware(); try { return SetWindowPos(h, IntPtr.Zero, x, y, w, hh, 0x0010 | 0x0004 | 0x0200); } finally { Back(o); }   // NOACTIVATE|NOZORDER|NOOWNERZORDER
    }
    public static int[] Rect(IntPtr h) { IntPtr o = Aware(); try { int[] r = new int[4]; return GetWindowRect(h, r) ? r : null; } finally { Back(o); } }
    public static int[] Client(IntPtr h) { IntPtr o = Aware(); try { int[] r = new int[4]; return GetClientRect(h, r) ? r : null; } finally { Back(o); } }
    // (a window as big as its whole monitor: full screen, left as it is)
    public static bool FillsScreen(IntPtr h) {
        IntPtr o = Aware();
        try {
            int[] w = new int[4]; if (!GetWindowRect(h, w)) return false;
            int[] mi = new int[10]; mi[0] = 40; if (!GetMonitorInfo(MonitorFromWindow(h, 2), mi)) return false;
            return w[0] <= mi[1] && w[1] <= mi[2] && w[2] >= mi[3] && w[3] >= mi[4];
        } finally { Back(o); }
    }
    // ---- design-local-coop-layouts phase 1: every monitor, the game's own full screen ----
    [DllImport("user32.dll")] static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] static extern int GetWindowLong(IntPtr h, int index);
    public delegate bool MonitorProc(IntPtr m, IntPtr dc, IntPtr r, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumDisplayMonitors(IntPtr dc, IntPtr clip, MonitorProc f, IntPtr l);
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct MonitorInfoEx {
        public int Size; public int L, T, R, B, WL, WT, WR, WB; public uint Flags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Device;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "GetMonitorInfoW")] static extern bool GetMonitorInfoEx(IntPtr m, ref MonitorInfoEx info);
    // (every monitor, physical pixels: "l|t|r|b|work l|t|r|b|dpi|primary 1/0|device name (\\.\DISPLAYn)")
    public static string[] Monitors() {
        IntPtr o = Aware();
        try {
            System.Collections.Generic.List<string> list = new System.Collections.Generic.List<string>();
            EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, (m, dc, r, l) => {
                MonitorInfoEx mi = new MonitorInfoEx(); mi.Size = Marshal.SizeOf(typeof(MonitorInfoEx));
                if (GetMonitorInfoEx(m, ref mi)) {
                    uint x = 96, y;
                    try { if (GetDpiForMonitor(m, 0, out x, out y) != 0 || x == 0) x = 96; } catch (Exception) { x = 96; }
                    list.Add(string.Join("|", new string[] { mi.L.ToString(), mi.T.ToString(), mi.R.ToString(), mi.B.ToString(),
                        mi.WL.ToString(), mi.WT.ToString(), mi.WR.ToString(), mi.WB.ToString(), x.ToString(),
                        ((mi.Flags & 1) != 0 ? "1" : "0"), mi.Device ?? "" }));
                }
                return true;
            }, IntPtr.Zero);
            return list.ToArray();
        } finally { Back(o); }
    }
    // (the game's own Fullscreen request: WM_APP + 7, wParam 1 = full screen, 0 = window; v4 host/display.c:898, v3 display.c:577)
    public static bool FullScreen(IntPtr h, bool on) { return PostMessage(h, 0x8000 + 7, new IntPtr(on ? 1 : 0), IntPtr.Zero); }
    // (the game's full screen has no caption: v4 host/posix/windows.h:554 reads it the same way)
    public static bool Captionless(IntPtr h) { return (GetWindowLong(h, -16) & 0x00C00000) == 0; }
    // (the monitor the window is on: [left, top, right, bottom])
    public static int[] MonitorOf(IntPtr h) {
        IntPtr o = Aware();
        try { int[] mi = new int[10]; mi[0] = 40; return GetMonitorInfo(MonitorFromWindow(h, 2), mi) ? new int[] { mi[1], mi[2], mi[3], mi[4] } : null; } finally { Back(o); }
    }
}
'@
}

# The primary monitor's work area (the screen without the taskbar): [left, top, right, bottom].
function Get-KitLocalWorkArea {
    try { Initialize-KitLocalWin32; $r = [KitLocalWin32]::WorkArea(); if ($r[2] -gt $r[0]) { return $r } } catch { }
    return @(0, 0, 1920, 1040)
}

# ---- Layouts (design-local-coop-layouts phase 1: coop-options.ini local_layout, local_monitors, local_share, local_fit) ----
# Every monitor, ordered left to right, then top to bottom ("monitor 1..M"): @{ Index; Name (\\.\DISPLAYn); Rect and Work
# ([left, top, right, bottom], physical pixels); Dpi; Primary }. Windows not asked: the primary's work area, 96 dpi.
function Get-KitLocalMonitors {
    $out = @()
    try {
        Initialize-KitLocalWin32
        foreach ($l in @([KitLocalWin32]::Monitors())) {
            $f = "$l" -split '\|'
            if ($f.Count -lt 11) { continue }
            $n = @($f[0..9] | ForEach-Object { [int]$_ })
            if ($n[2] -le $n[0] -or $n[3] -le $n[1]) { continue }
            $out += , @{ Name = $f[10]; Rect = @($n[0..3]); Work = @($n[4..7]); Dpi = $(if ($n[8] -gt 0) { $n[8] } else { 96 }); Primary = ($n[9] -ne 0) }
        }
    } catch { }
    if (-not $out) { $w = Get-KitLocalWorkArea; $out = @(@{ Name = ''; Rect = $w; Work = $w; Dpi = 96; Primary = $true }) }
    $out = @($out | Sort-Object { $_.Rect[0] }, { $_.Rect[1] })
    for ($i = 0; $i -lt $out.Count; $i++) { $out[$i].Index = $i + 1 }
    return , $out
}

# The layout keys of the kit's coop-options.ini (lower case; '' when not set). Read as local_fps is (Get-KitLocalFps):
# the kit's file only, every player's game shares one screen plan.
function Get-KitLocalChoice([string]$Kit) {
    $text = ''
    if ($Kit) { try { $text = [System.IO.File]::ReadAllText((Join-Path $Kit 'coop-options.ini')) } catch { } }
    $mon = @(("$(Get-KitLocalIniValue $text 'local_monitors')" -split ',') | ForEach-Object { $_.Trim() })   # (positional: '' = that player's monitor chosen for them)
        while ($mon.Count -and -not $mon[-1]) { $mon = @($mon | Select-Object -First ($mon.Count - 1)) }
    return @{
        Layout = "$(Get-KitLocalIniValue $text 'local_layout')".ToLowerInvariant()
        Monitors = $mon
        Share = "$(Get-KitLocalIniValue $text 'local_share')".ToLowerInvariant()
        Fit = "$(Get-KitLocalIniValue $text 'local_fit')".ToLowerInvariant()
    }
}

# A monitor of $Monitors named by $Spec: its device name (\\.\DISPLAY2 or DISPLAY2), else its number 1..M; $null.
function Find-KitLocalMonitor([object[]]$Monitors, [string]$Spec) {
    $s = "$Spec".Trim()
    if (-not $s) { return $null }
    $bare = $s -replace '^\\\\\.\\', ''
    foreach ($m in $Monitors) { if ($m.Name -and ($m.Name -replace '^\\\\\.\\', '') -ieq $bare) { return $m } }
    if ($s -match '^\d+$' -and [int]$s -ge 1 -and [int]$s -le $Monitors.Count) { return $Monitors[[int]$s - 1] }
    return $null
}

# "monitor 2 (2560x1440, Windows: 1)": our number (left to right) and Windows Settings' usual one (DISPLAYn; usually,
# not always, the same as Settings shows).
function Get-KitLocalMonitorLabel($Monitor) {
    $r = $Monitor.Rect
    $win = if ("$($Monitor.Name)" -match '(\d+)\s*$') { ", Windows: $($Matches[1])" } else { '' }
    return "monitor $($Monitor.Index) ($($r[2] - $r[0])x$($r[3] - $r[1])$win)"
}

# The plan: where each of $Players games goes on $Monitors (Get-KitLocalMonitors's) for $Choice (Get-KitLocalChoice's).
# Pure. @{ Layout; Fit; Share; Slots = per player @{ Player; Monitor (index); Name; Rect = [x, y, w, h] (physical
# pixels; $null: free); Full (the game's own full screen on its monitor); Dpi; Screen = the monitor's [x, y, w, h] };
# Notes (said, the start goes on); Problems (said in yellow; phase 1 has no setup window: the start still goes on) }.
# local_layout: tile (missing: as before), side, stacked, quarters (all on player 1's monitor, the primary unless
# local_monitors says), monitors (own monitor each, full screen), auto (monitors when there are enough, else shared),
# free (no place, no shape). local_monitors: each player's monitor by device name or number. local_share: how 2+
# players on one monitor tile under monitors/auto (side). local_fit: fill (the window's own shape) or 16:9.
function Get-KitLocalPlan([object[]]$Monitors, [int]$Players, [hashtable]$Choice) {
    $notes = @(); $problems = @()
    if (-not $Choice) { $Choice = @{} }
    $Monitors = @($Monitors); $count = $Monitors.Count
    $layout = "$($Choice.Layout)"; if (-not $layout) { $layout = 'tile' }
    if ($layout -notin @('tile', 'auto', 'monitors', 'side', 'stacked', 'quarters', 'free')) {
        $notes += "local_layout = $layout is not a layout (tile, side, stacked, quarters, monitors, auto, free): shared monitor, as before."
        $layout = 'tile'
    }
    $fit = "$($Choice.Fit)"; if (-not $fit) { $fit = 'fill' }
    if ($fit -in @('16:9', '16x9', '169')) { $fit = '16:9' } elseif ($fit -ne 'fill') { $notes += "local_fit = $fit is not known (fill or 16:9): fill."; $fit = 'fill' }
    $share = "$($Choice.Share)"; if (-not $share) { $share = 'side' }
    if ($share -notin @('side', 'stacked', 'quarters')) { $notes += "local_share = $share is not known (side, stacked or quarters): side."; $share = 'side' }
    if ($layout -eq 'auto') { $layout = if ($count -ge $Players) { 'monitors' } else { 'auto' } }
    $own = $layout -in @('monitors', 'auto')
    $primary = @($Monitors | Where-Object { $_.Primary })[0]
    if (-not $primary) { $primary = $Monitors[0] }
    $specs = @($Choice.Monitors)
    $on = @()
    for ($p = 1; $p -le $Players; $p++) {
        $spec = if ($specs.Count -ge $p) { "$($specs[$p - 1])" } else { '' }
        $m = $null
        if ($spec) {
            $m = Find-KitLocalMonitor $Monitors $spec
            if (-not $m) { $problems += "Player $p's monitor $spec (local_monitors) is not connected: player $p is on another monitor." }
        }
        if (-not $m) { $m = if ($own) { $Monitors[($p - 1) % $count] } elseif ($p -gt 1) { $on[0] } else { $primary } }
        $on += , $m
    }
    $groups = [ordered]@{}
    for ($i = 0; $i -lt $Players; $i++) {
        $k = "m$($on[$i].Index)"
        if (-not $groups.Contains($k)) { $groups[$k] = @() }
        $groups[$k] += ($i + 1)
    }
    $words = @{ side = 'side by side'; stacked = 'top and bottom'; quarters = 'in quarters'; tile = 'side by side or in quarters' }
    $slots = New-Object object[] $Players
    $shared = @()
    foreach ($k in @($groups.Keys)) {
        $ps = @($groups[$k]); $m = $on[$ps[0] - 1]
        $scr = @($m.Rect[0], $m.Rect[1], ($m.Rect[2] - $m.Rect[0]), ($m.Rect[3] - $m.Rect[1]))
        $wk = $m.Work
        $full = $own -and $ps.Count -eq 1
        $rects = @()
        if ($layout -eq 'free') {
            $rects = New-Object object[] $ps.Count
        } elseif ($full) {
            $rects = @(, @($wk[0], $wk[1], ($wk[2] - $wk[0]), ($wk[3] - $wk[1])))
        } else {
            $shape = if ($own) { $share } else { $layout }
            $g = Get-KitLocalGrid $wk $ps.Count $shape
            if ($g[2] -ne $shape) { $notes += "$(Get-KitLocalMonitorLabel $m): $($ps.Count) windows top and bottom would be too thin or too wide; they go $($words[$g[2]])." }
            $rects = Get-KitLocalRects $wk $ps.Count $shape
            if ($own) { $shared += "players $($ps -join ' and ') share $(Get-KitLocalMonitorLabel $m) $($words[$g[2]])" }
        }
        for ($j = 0; $j -lt $ps.Count; $j++) {
            $slots[$ps[$j] - 1] = @{ Player = $ps[$j]; Monitor = $m.Index; Name = $m.Name; Rect = $rects[$j]; Full = $full; Dpi = $m.Dpi; Screen = $scr }
        }
    }
    if ($shared) {
        $line = "$count monitor$(if ($count -ne 1) { 's' }) for $Players players: $($shared -join '; ')."
        if ($layout -eq 'monitors' -and $count -lt $Players) { $problems += $line } else { $notes += $line }
    }
    if ($layout -eq 'free') { $notes += 'Free: move each window yourself; F11 in a game for full screen.' }
    return @{ Layout = $layout; Fit = $fit; Share = $share; Slots = $slots; Notes = $notes; Problems = $problems }
}

# (the game window's frame at $Dpi, KitLocalWin32.Frame; 100 % values when Windows cannot be asked)
function Get-KitLocalFrame([int]$Dpi) {
    try { Initialize-KitLocalWin32; return , [KitLocalWin32]::Frame($Dpi) } catch { }
    $b = [int](8 * $Dpi / 96); return , @(-$b, -($b + [int](23 * $Dpi / 96)), $b, $b)
}

# The session's layout for $Count games: @{ Rects (per player [x, y, w, h], $null = free); Dpi, Frame (player 1's, as
# before); Dpis, Frames (each player's monitor's); Clients (each window's picture area; @(0, 0) = no shape switches);
# Full (each player's game full screen on its monitor); Plan (Get-KitLocalPlan's); Kit }.
# $Work: one work area instead of the monitors, tiled as before (the in-game test's display: tools/autotest/ingame/
# split_layout.ps1). $Kit: its coop-options.ini's layout keys (none: as before), and the plan said and logged.
# $Monitors: a monitor list instead of Windows' (tests).
function Get-KitLocalLayout([int]$Count, [int[]]$Work = $null, [string]$Kit = '', [object[]]$Monitors = $null) {
    if ($Work) {
        $dpi = 96
        try { Initialize-KitLocalWin32; $dpi = [KitLocalWin32]::DpiAt($Work[0], $Work[1]) } catch { }
        $Monitors = @(@{ Index = 1; Name = ''; Rect = $Work; Work = $Work; Dpi = $dpi; Primary = $true })
        $choice = @{}
    } else {
        if (-not $Monitors) { $Monitors = Get-KitLocalMonitors }
        $choice = Get-KitLocalChoice $Kit
    }
    $plan = Get-KitLocalPlan $Monitors $Count $choice
    $rects = @(); $dpis = @(); $frames = @(); $clients = @(); $full = @()
    foreach ($s in $plan.Slots) {
        $frame = Get-KitLocalFrame $s.Dpi
        $rects += , $s.Rect; $dpis += $s.Dpi; $frames += , $frame; $full += [bool]$s.Full
        $c = if (-not $s.Rect -or $plan.Fit -eq '16:9') { @(0, 0) } elseif ($s.Full) { @($s.Screen[2], $s.Screen[3]) } else { Get-KitLocalClient $s.Rect $frame }
        $clients += , $c
    }
    $layout = @{ Rects = $rects; Dpi = $dpis[0]; Frame = $frames[0]; Clients = $clients; Dpis = $dpis; Frames = $frames; Full = $full; Plan = $plan; Kit = $Kit; Monitors = $Monitors }
    if ($Kit) { Write-KitLocalPlan $Kit $layout }
    return $layout
}

# Says the plan (console: when a layout key is set or there is a Note or Problem) and logs it (logs\local-coop.log, always).
function Write-KitLocalPlan([string]$Kit, [hashtable]$Layout) {
    $plan = $Layout.Plan
    $lines = @("Local co-op layout: $($plan.Layout)$(if ($plan.Fit -ne 'fill') { ", picture $($plan.Fit)" }), $(@($Layout.Monitors).Count) monitor(s)")
    foreach ($s in $plan.Slots) {
        $m = @($Layout.Monitors | Where-Object { $_.Index -eq $s.Monitor })[0]
        $where = if (-not $s.Rect) { 'free (where the game opens it)' } elseif ($s.Full) { 'full screen' } else { "at $($s.Rect[0]),$($s.Rect[1]) $($s.Rect[2])x$($s.Rect[3])" }
        $lines += "  player $($s.Player): $(Get-KitLocalMonitorLabel $m), $where"
    }
    foreach ($n in $plan.Notes) { $lines += "  Note: $n" }
    foreach ($p in $plan.Problems) { $lines += "  Problem: $p" }
    if ($plan.Layout -ne 'tile' -or $plan.Notes -or $plan.Problems) {
        foreach ($l in $lines) { Write-Host $l -ForegroundColor $(if ($l -like '  Problem:*') { 'Yellow' } else { 'Gray' }) }
    }
    Write-KitLocalLog $Kit $lines
}

# The switches for player $Player's window in $Layout, with the player's own output_res from $Folder's options file.
# A full-screen slot: the picture is the monitor's shape; the window opens at its monitor's work area's size.
function Get-KitLocalPlayerShape([hashtable]$Layout, [int]$Player, [string]$Folder) {
    if (-not $Layout -or $Player -lt 1 -or $Player -gt $Layout.Clients.Count) { return @{} }
    $dpi = if ($Layout.Dpis) { $Layout.Dpis[$Player - 1] } else { $Layout.Dpi }
    $s = Get-KitLocalShapeEnv $Layout.Clients[$Player - 1] $dpi (Get-KitLocalOutputSize $Folder)
    if ($Layout.Full -and $Layout.Full[$Player - 1] -and $s['HOS_WINDOW_SIZE'] -and $Layout.Rects[$Player - 1]) {
        $c = Get-KitLocalClient $Layout.Rects[$Player - 1] $Layout.Frames[$Player - 1]
        if ($c[0] -gt 0) { $s['HOS_WINDOW_SIZE'] = "$([int][math]::Round($c[0] * 96 / $dpi))x$([int][math]::Round($c[1] * 96 / $dpi))" }
    }
    return $s
}

# One window to its slot of $Layout: placed (none for free), then for a full-screen slot the game's own full screen
# (Set-KitLocalFullScreen; its line said and logged).
function Set-KitLocalSlotWindow([IntPtr]$Handle, [int[]]$Rect, [int]$Player, [hashtable]$Layout = $null) {
    if (-not $Rect) { Write-Host "  window $Player free (where the game opened it)"; return }
    Set-KitLocalWindowPlace $Handle $Rect $Player
    if ($Layout -and $Layout.Full -and $Layout.Full[$Player - 1]) {
        $l = Set-KitLocalFullScreen $Handle $Layout.Plan.Slots[$Player - 1] $Rect $Player
        Write-Host "  $l" -ForegroundColor $(if ($l -match ': yes$') { 'Gray' } else { 'Yellow' })
        if ($Layout.Kit) { Write-KitLocalLog $Layout.Kit @($l) }
    }
}

# The game's own full screen for a window already on its monitor (its Insert menu's Fullscreen row, WM_APP + 7: it fills
# the window's monitor, display.c fullscreen_target). Confirmed within $Seconds: whole monitor and no caption. Not taken:
# the window stays filling the work area. Full screen on another monitor (R1: the player's saved Fullscreen monitor
# wins over the window's): back to a window, placed again. Returns "window N full screen on monitor M: yes/no ...".
function Set-KitLocalFullScreen([IntPtr]$Handle, $Slot, [int[]]$Rect, [int]$Player, [int]$Seconds = 5) {
    $head = "window $Player full screen on monitor $($Slot.Monitor)"
    if (-not [KitLocalWin32]::FullScreen($Handle, $true)) { return "$($head): no (the request was not sent). It fills the monitor as a window; F11 in that game for full screen." }
    $until = (Get-Date).AddSeconds($Seconds); $fills = $false
    do {
        Start-Sleep -Milliseconds 250
        $fills = [KitLocalWin32]::FillsScreen($Handle) -and [KitLocalWin32]::Captionless($Handle)
    } while (-not $fills -and (Get-Date) -lt $until)
    if (-not $fills) { return "$($head): no (the game did not go full screen in $Seconds s). It fills the monitor as a window; F11 in that game for full screen." }
    $r = [KitLocalWin32]::MonitorOf($Handle); $w = $Slot.Screen
    if ($r -and $r[0] -eq $w[0] -and $r[1] -eq $w[1] -and ($r[2] - $r[0]) -eq $w[2] -and ($r[3] - $r[1]) -eq $w[3]) { return "$($head): yes" }
    [void][KitLocalWin32]::FullScreen($Handle, $false)
    Start-Sleep -Milliseconds 500
    Set-KitLocalWindowPlace $Handle $Rect $Player
    return "$($head): no (it went full screen on another monitor: the game's Fullscreen monitor setting (Insert menu) wins; set it to Auto). It fills monitor $($Slot.Monitor) as a window instead."
}

# True when a window rect (GetWindowRect: left, top, right, bottom) is the place asked (x, y, width, height). No rect read: true.
function Test-KitLocalRectIs([int[]]$Window, [int[]]$Rect) {
    if (-not $Window -or $Window.Count -lt 4) { return $true }
    return ($Window[0] -eq $Rect[0] -and $Window[1] -eq $Rect[1] -and ($Window[2] - $Window[0]) -eq $Rect[2] -and ($Window[3] - $Window[1]) -eq $Rect[3])
}

# One window to its place (physical pixels, not activated); a line for the log: the rect asked, the client it got.
# The one placer of the kit (Set-KitLocalSlotWindow, Set-KitLocalFullScreen, split_layout.ps1). A place on a monitor with
# another scale than the window's (local_monitors / monitors with a 150 % monitor) crosses a DPI change: the game applies
# Windows' suggested rect on WM_DPICHANGED (host/display.c) and the size asked is lost. So the window is read back
# ($Settle ms at most) and, when it is not where it was asked, placed once more: now on that monitor, no DPI change.
function Set-KitLocalWindowPlace([IntPtr]$Handle, [int[]]$Rect, [int]$Player, [int]$Settle = 300) {
    $ok = [KitLocalWin32]::Place($Handle, $Rect[0], $Rect[1], $Rect[2], $Rect[3])
    $again = ''
    if ($ok) {
        $until = (Get-Date).AddMilliseconds($Settle)
        while (($same = Test-KitLocalRectIs ([KitLocalWin32]::Rect($Handle)) $Rect) -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 50 }
        if (-not $same) {
            $ok = [KitLocalWin32]::Place($Handle, $Rect[0], $Rect[1], $Rect[2], $Rect[3])
            $again = if (Test-KitLocalRectIs ([KitLocalWin32]::Rect($Handle)) $Rect) { ', placed again (monitor scale)' } else { ', placed again (monitor scale), still not that size' }
        }
    }
    $c = [KitLocalWin32]::Client($Handle)
    $got = if ($c) { "$($c[2] - $c[0])x$($c[3] - $c[1])" } else { '?' }
    Write-Host "  window $Player at $($Rect[0]),$($Rect[1]) $($Rect[2])x$($Rect[3]) (picture area $got$again)$(if (-not $ok) { ': not moved' })"
}

# Puts each game's window in its place once it shows ($Seconds at most for all), without activating any.
# Returns @{ Placed = windows placed; Closed = the players (1..N, game i+1 = $Games[i], or $Who[i]) whose game exited before its
# window was placed }. Row 508: a game that closed is NOT a placed window (it was, and "3 of 3 windows placed" was said
# while games 2 and 3 had died).
# $Who: each game's player (its part of the screen; v4 starts only the missing players), else game i is player i+1.
function Set-KitLocalWindows($Games, [int]$Seconds = 120, [hashtable]$Layout = $null, [int[]]$Who = $null) {
    $Games = @($Games)
    $placed = @{}; $closed = @{}
    $win = $true
    try { Initialize-KitLocalWin32 } catch { $win = $false }
    $rects = if ($Layout) { $Layout.Rects } elseif ($win) { Get-KitLocalRects (Get-KitLocalWorkArea) $Games.Count } else { @() }
    $until = (Get-Date).AddSeconds($Seconds)
    while ($win -and ($placed.Count + $closed.Count) -lt $Games.Count -and (Get-Date) -lt $until) {
        for ($i = 0; $i -lt $Games.Count; $i++) {
            if ($placed[$i] -or $closed[$i]) { continue }
            if ($Games[$i].HasExited) { $closed[$i] = $true; continue }
            $h = [KitLocalWin32]::MainWindow([uint32]$Games[$i].Id)
            if ($h -eq [IntPtr]::Zero) { continue }
            $n = if ($Who) { $Who[$i] } else { $i + 1 }
            Set-KitLocalSlotWindow $h $rects[$n - 1] $n $Layout
            $placed[$i] = $true
        }
        Start-Sleep -Milliseconds 500
    }
    for ($i = 0; $i -lt $Games.Count; $i++) { if (-not $placed[$i] -and -not $closed[$i] -and $Games[$i].HasExited) { $closed[$i] = $true } }
    return @{ Placed = $placed.Count; Closed = @($closed.Keys | ForEach-Object { if ($Who) { $Who[$_] } else { $_ + 1 } } | Sort-Object) }
}

# Row 508: the games of $Games (game i+1 = $Games[i]; $Who: their player numbers, else 1..N) that have exited, once
# $Settle s have passed since $LastStart (a game that dies at its start does so within seconds). Returns player numbers.
function Get-KitLocalClosed($Games, [datetime]$LastStart, [int]$Settle = 10, [int[]]$Who = $null) {
    $Games = @($Games)
    $wait = ($LastStart.AddSeconds($Settle) - (Get-Date)).TotalMilliseconds
    if ($wait -gt 0) { Start-Sleep -Milliseconds ([int]$wait) }
    $out = @()
    for ($i = 0; $i -lt $Games.Count; $i++) {
        $gone = $false
        try { $gone = [bool]$Games[$i].HasExited } catch { }
        if ($gone) { $out += $(if ($Who) { $Who[$i] } else { $i + 1 }) }
    }
    return @($out)
}

# Row 508: a started game's exit code, or '?' when Windows did not keep it. (PowerShell 5.1: a Process from
# Start-Process -PassThru has an empty ExitCode unless its Handle was taken while it ran: Start-KitLocalGame does.)
function Get-KitLocalExitCode($Game) {
    try { $c = $Game.ExitCode; if ($null -ne $c -and "$c" -ne '') { return "$c" } } catch { }
    return '?'
}

# Starts one local game ($Launch: tests, a scriptblock taking the exe and the player, returning the process) and takes
# its Handle at once so its exit code can be read after it exits (Get-KitLocalExitCode).
function Start-KitLocalGame([string]$Exe, [int]$Player, [scriptblock]$Launch = $null) {
    $g = if ($Launch) { & $Launch $Exe $Player } else { Start-Process -FilePath $Exe -WorkingDirectory (Split-Path -Parent $Exe) -PassThru -ErrorAction Stop }
    if ($g) { try { $null = $g.Handle } catch { } }
    return $g
}

# Row 508 (cause B1): Windows Security's Controlled folder access allows apps by their exe PATH; each extra local
# game is its own longshot.exe (local-players\playerN), an app it does not know. The folder it protects that holds the
# kit ($Kit), or '' (Controlled folder access off, not known, or the kit not in a protected folder): windows-checks.ps1
# Get-WcProtectedFolder (its own checks do not run here: $k stays empty). $script:KitLocalProtectedOf: tests.
$script:KitLocalProtectedOf = $null
function Get-KitLocalProtected([string]$Kit) {
    if ($script:KitLocalProtectedOf) { return "$(& $script:KitLocalProtectedOf $Kit)" }
    $k = $null
    try { . (Join-Path $PSScriptRoot 'windows-checks.ps1'); return "$(Get-WcProtectedFolder $Kit)" } catch { return '' }
}

# Row 508 (cause B1): the exes of $Exes that Defender's Controlled folder access blocked since $Since (events 1123
# blocked / 1124 audited, Microsoft-Windows-Windows Defender/Operational). Bounded (20 events), never fails: @() when
# the log cannot be read. $script:KitLocalBlockEvents: tests (a scriptblock taking $Since, returning message texts).
$script:KitLocalBlockEvents = $null
function Get-KitLocalBlocked([datetime]$Since, [string[]]$Exes) {
    $texts = @()
    try {
        $texts = if ($script:KitLocalBlockEvents) { @(& $script:KitLocalBlockEvents $Since) } else {
            @(Get-WinEvent -FilterHashtable @{ LogName = 'Microsoft-Windows-Windows Defender/Operational'; Id = 1123, 1124; StartTime = $Since } -MaxEvents 20 -ErrorAction Stop | ForEach-Object { "$($_.Message)" })
        }
    } catch { return @() }
    return @($Exes | Where-Object { $e = $_; @($texts | Where-Object { "$_".IndexOf($e, [StringComparison]::OrdinalIgnoreCase) -ge 0 }).Count })
}

# Row 508: the red line for player $Player's game ($Game, from $Exe) that closed right after its start, and why when
# Defender says it blocked it. Written to the kit's logs\local-coop.log too (collect-logs takes logs\*.log).
# $Log: the game's log to name (v4: the profile's run log), else the v3 game's beside $Exe (kit-paths.ps1 Get-KitV3GameLog).
# $Layout: the caller's layout, v3 (Start-KitLocalCoop / Add-KitLocalCoop) or v4 (Start-KitLocalCoopV4 / Add-KitLocalCoopV4);
# never guessed from $Exe's path (a v3 game 1 is the kit's own exe, not local-players\playerN).
function Get-KitLocalClosedLine([int]$Player, $Game, [string]$Exe, [datetime]$Since, [string]$Log = '', [ValidateSet('', 'v3', 'v4')][string]$Layout = '') {
    $who = if ($Player -eq 1) { 'game 1 (the host)' } else { "game $Player" }
    $log = if ($Log) { $Log } else { Get-KitV3GameLog (Split-Path -Parent $Exe) }
    $lines = @("Local co-op: $who closed right after its start (exit code $(Get-KitLocalExitCode $Game)). Its log: $log. Run collect-logs.cmd and send the zip.")
    if (@(Get-KitLocalBlocked $Since @($Exe)).Count) {
        # (B1: v3 runs game 1 from the kit's own exe and game N from local-players\playerN\longshot.exe, each an app of its
        # own for Controlled folder access; Longshot 4 runs every player from the one game exe)
        $add = switch ($Layout) {
            'v3' { "add each player's $(Split-Path -Leaf $Exe) (game 1: the kit's game; games 2 and up: its local-players\playerN)" }
            'v4' { "add $Exe (every player's game is this one exe)" }
            default { "add $Exe" }
        }
        $lines += "  Windows Security (Controlled folder access) blocked $who ($Exe). Allow it: Windows Security > Virus & threat protection > Ransomware protection > Allow an app through Controlled folder access > $add, or move the kit to C:\Squadala."
    }
    $gfx = Get-KitLocalGraphicsError $log
    if ($gfx) {
        $lines += "  Its log ends with a graphics error: '$gfx'. Each game needs its own graphics memory ($(Get-KitLocalGpuText)): try fewer players, or a lower resolution scale and DLSS off, and close other programs that use the GPU."
    }
    return $lines
}

# Row 508 (cause B2): the last line of a game's log ($Log) that says its graphics device or memory failed (Vulkan
# errors, out of device/video memory, a lost device), cut to 200 characters; '' when none or unreadable.
function Get-KitLocalGraphicsError([string]$Log) {
    try {
        if (-not $Log -or -not (Test-Path -LiteralPath $Log -PathType Leaf)) { return '' }
        $hit = @(Get-Content -LiteralPath $Log -Tail 80 -ErrorAction Stop | Where-Object { $_ -match '(?i)VK_ERROR|vulkan\b.*\b(fail|error|lost)|out of (device |video |gpu |graphics )?memory|device[ _]?lost|DXGI_ERROR|failed to (create|allocate)\b.*\b(device|memory|image|buffer|swapchain)' }) | Select-Object -Last 1
        if (-not $hit) { return '' }
        $t = "$hit".Trim()
        if ($t.Length -gt 200) { $t = $t.Substring(0, 200) + '...' }
        return $t
    } catch { return '' }
}

# Row 508 (cause B2): "<GPU> <N> GB" for each adapter (Get-KitGpuMemory, kit-paths.ps1), 'GPU memory unknown' when none.
function Get-KitLocalGpuText {
    $g = @(Get-KitGpuMemory | ForEach-Object { "$($_.Name) $($_.GB) GB" })
    if ($g.Count) { return "GPU: $($g -join ', ')" }
    return 'GPU memory unknown'
}

# Writes $Lines to the kit's logs\local-coop.log (the console lines of a local start that the zip must have).
function Write-KitLocalLog([string]$Kit, [string[]]$Lines) {
    try {
        $log = Join-Path $Kit 'logs\local-coop.log'
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $log) | Out-Null
        $t = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
        [System.IO.File]::AppendAllText($log, (($Lines | ForEach-Object { "$t $_" }) -join "`r`n") + "`r`n")
    } catch { }
}

# The variables a game of this session starts with, set in this process for the next Start-Process ($Player 1: the
# host's; N: a joiner's, whose controller and colour come from its coop-player.ini, not the kit's for player 1).
# $Shape: Get-KitLocalShapeEnv's switches for the game's window (its picture of the window's own shape), @{} for none.
# $ProfileDir: a Longshot v4 game's profile folder (its LONGSHOT_PROFILE), for the Field of view rule (Get-KitLocalFovRunSet).
function Set-KitLocalEnvironment([int]$Player, [int]$Port, [string]$Password, [int]$Fps, [hashtable]$Shape = @{},
        [string]$ProfileDir = '') {
    foreach ($k in $script:KitLocalRunKeys) {
        Remove-Item -Path "env:$k" -ErrorAction SilentlyContinue
    }
    foreach ($k in $Shape.Keys) {   # (OutputSet is no variable: LONGSHOT_SET's entry, below)
        if ($k -ne 'OutputSet') { [Environment]::SetEnvironmentVariable($k, "$($Shape[$k])") }
    }
    $env:HOS_FOV_DEFAULT = "$script:KitLocalFov"   # (every player, row 325)
    Set-KitSessionLists -Fov -ProfileDir $ProfileDir   # (v4: the same Field of view, and the title waits: 0048, 0028)
    # (v4, patch-v4 0029: the window's output size for the run; with HOS_ASPECT the game takes its narrow shape)
    if ($Shape['OutputSet']) { $env:LONGSHOT_SET = Add-KitEnvEntry $env:LONGSHOT_SET "$($Shape['OutputSet'])" }
    if ($Player -eq 1) {
        $env:OOT_COOP_LOCAL_HOST = "${Port}:$Password"
        $env:LICHII_COOP_PAD = '1'
        $env:LICHII_COOP_KEYBOARD = 'focus'
        $env:HOS_FULLSCREEN = '0'                 # (this run only: the player's own options file stays as it is)
        if ($Fps -gt 0) { $env:HOS_FPS_MAX = "$Fps" }   # (local_fps only: else the player's own cap)
        if ($script:KitLocalPlayer1Color) { $env:LICHII_COOP_COLOR = $script:KitLocalPlayer1Color }
    } else {
        $env:HOS_WINDOW_NOACTIVATE = '1'          # (opens behind: the focus stays where it is)
    }
}

# Notes the games of this session for collect-logs.cmd: <game>\local-players\instances.txt ("<player>=<folder>").
function Write-KitLocalInstances([string]$Game, [string[]]$Folders) {
    $lines = @()
    for ($i = 0; $i -lt $Folders.Count; $i++) { $lines += "$($i + 2)=$($Folders[$i])" }
    [System.IO.File]::WriteAllText((Join-Path $Game 'local-players\instances.txt'), (($lines -join "`r`n") + "`r`n"))
}

# Split screen (docs/local-coop.md, "The other players' views"): ONE game with a view per player. The game starts with
# LICHII_COOP_LOCAL_SPLIT=<players>; at its world's set-up the module makes the views and writes coop-local-split.txt
# beside the game: "on <views>" (split screen; local co-op then starts by itself in play, a controller each) or
# "failed: <why>". Failed, no answer in $WaitSeconds (a module that was not loaded yet when the world was set up), or
# the game closed: that game is closed and $null comes back, so the caller starts one window per player as before
# (said once). Off unless coop-options.ini says local_split = on (row 439: never seen working in a player's game; after a
# local co-op start that went to it, players said nothing happened): $null at once (one window per player). $Launch and
# $Close: tests (a scriptblock starting the game: the process; one closing it). Returns the game's process when it is on.
$script:KitLocalSplitFile = 'coop-local-split.txt'
function Get-KitLocalSplitWanted([string]$Kit) {
    $text = ''
    try { $text = [System.IO.File]::ReadAllText((Join-Path $Kit 'coop-options.ini')) } catch { }
    return ((Get-KitLocalIniValue $text 'local_split') -eq 'on')   # (row 439: off by default, a window per player; only local_split = on tries it)
}
# What the game's answer file says: @{ State = 'on' | 'failed' | 'none'; Views; Why }.
function Read-KitLocalSplitAnswer([string]$Path) {
    $text = ''
    try { $text = [System.IO.File]::ReadAllText($Path) } catch { return @{ State = 'none'; Views = 0; Why = '' } }
    if ($text -match '^on ([2-4])') { return @{ State = 'on'; Views = [int]$Matches[1]; Why = '' } }
    if ($text -match '^failed: (.*)') { return @{ State = 'failed'; Views = 0; Why = $Matches[1].Trim() } }
    return @{ State = 'none'; Views = 0; Why = '' }
}
function Start-KitLocalSplit([string]$Kit, [string]$Exe, [int]$Players, [int]$WaitSeconds = 120, [int]$PollMs = 500,
        [scriptblock]$Launch = $null, [scriptblock]$Close = $null) {
    if ($Players -lt 2 -or $Players -gt 4 -or -not (Get-KitLocalSplitWanted $Kit)) { return $null }
    $dir = Split-Path -Parent $Exe
    $answer = Join-Path $dir $script:KitLocalSplitFile
    Remove-Item -LiteralPath $answer -Force -ErrorAction SilentlyContinue   # (a stale answer from an earlier start)
    $keys = $script:KitLocalRunKeys + @('LICHII_COOP_LOCAL_SPLIT')
    $saved = @{}
    foreach ($k in $keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
    $g = $null
    try {
        foreach ($k in $keys) { Remove-Item -Path "env:$k" -ErrorAction SilentlyContinue }
        $env:LICHII_COOP_LOCAL_SPLIT = "$Players"
        $env:HOS_FOV_DEFAULT = "$script:KitLocalFov"   # (each player sees a part of the screen, row 325)
        Set-KitSessionLists -Fov   # (v4: the same Field of view, and the title waits: design-longshot4-ui 0048, 0028)
        if ($script:KitLocalPlayer1Color) { $env:LICHII_COOP_COLOR = $script:KitLocalPlayer1Color }
        if ($Launch) { $g = & $Launch } else { $g = Start-Process -FilePath $Exe -WorkingDirectory $dir -PassThru }
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    }
    if (-not $g) { return $null }
    Write-Host "Local co-op: split screen for $Players players in one game. Waiting for the game to set up its views ..."
    $why = "no answer from the game in $WaitSeconds s"
    $until = (Get-Date).AddSeconds($WaitSeconds)
    while ($true) {
        $a = Read-KitLocalSplitAnswer $answer
        if ($a.State -eq 'on') {
            Write-Host "Local co-op: split screen on ($($a.Views) views). Load your save or press Continue; each controller gets its own Link and view."
            return $g
        }
        if ($a.State -eq 'failed') { $why = $a.Why; break }
        if ($g.HasExited) { $why = 'the game closed'; break }
        if ((Get-Date) -ge $until) { break }
        Start-Sleep -Milliseconds $PollMs
    }
    Write-Host "Local co-op: split screen did not start ($why), so each player gets a window of their own instead." -ForegroundColor Yellow
    if (-not $g.HasExited) {
        if ($Close) { & $Close $g } else {
            try { [void]$g.CloseMainWindow() } catch { }
            try { if (-not $g.WaitForExit(15000)) { $g.Kill() } } catch { }
        }
    }
    return $null
}

# Has the game in $Folder, started at $Since, logged its button-prompts line (host/prompts.c build(): 'prompts: <face>
# icons, ...')? Until then it is writing cache\prompts\ (External.bfotf.zs, rsizetable.zs), which every local player's
# game shares through the cache link (Sync-KitLocalInstance): a second game starting then rewrote the font the first one
# was reading (owner crash 04:33 UTC 12-04, reports/design-crash-0433.md). Each start moves the last log to
# its .1 copy, so a log not written since $Since is the run before's and does not count.
$script:KitLocalPromptsLine = 'prompts: \w+ icons, '
function Test-KitLocalPastPrompts([string]$Folder, [datetime]$Since) {
    $log = Get-KitV3GameLog $Folder
    try {
        $f = Get-Item -LiteralPath $log -ErrorAction Stop
        if ($f.LastWriteTime -lt $Since) { return $false }
        $s = New-Object System.IO.FileStream($log, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read,
            ([System.IO.FileShare]::ReadWrite -bor [System.IO.FileShare]::Delete))
        try { $text = (New-Object System.IO.StreamReader($s)).ReadToEnd() } finally { $s.Dispose() }
        return [regex]::IsMatch($text, $script:KitLocalPromptsLine)
    } catch { return $false }
}

# Before the next local game starts: at least $Pause s after $Game (in $Folder) started at $Since, and then until it is
# past its prompts (Test-KitLocalPastPrompts), it exited, or $Cap s passed since its start (an older game build, a log
# that cannot be read: the next game starts anyway). Returns why it went on: prompts, exited or cap.
# $Tick (row 508): called with the whole seconds waited every $TickSeconds, so the start window never sits silent.
function Wait-KitLocalPastPrompts($Game, [string]$Folder, [datetime]$Since, [int]$Pause = 12, [int]$Cap = 90, [int]$PollMs = 500,
        [scriptblock]$Tick = $null, [int]$TickSeconds = 10) {
    $least = $Since.AddSeconds($Pause)
    $until = $Since.AddSeconds([math]::Max($Cap, $Pause))
    $nextTick = $Since.AddSeconds($TickSeconds)
    while ($true) {
        $now = Get-Date
        if ($Tick -and $now -ge $nextTick) { & $Tick ([int]($now - $Since).TotalSeconds); $nextTick = $now.AddSeconds($TickSeconds) }
        if ($now -ge $least) {
            if (Test-KitLocalPastPrompts $Folder $Since) { return 'prompts' }
            if ($Game -and $Game.HasExited) { return 'exited' }
            if ($now -ge $until) { return 'cap' }
        }
        Start-Sleep -Milliseconds $PollMs
    }
}

# The whole start: $Players games of $Exe (the kit's built game). Returns the game processes (game 1 first); one game
# when split screen is on (Start-KitLocalSplit), else one per player; @() when nothing (or game 1, the host) could start.
# Row 508: it says what it does while it waits (keep this window open, game p of N started, the seconds waited), and a
# game that closed right after its start is said in red (Get-KitLocalClosedLine) and listed in $script:KitLocalClosed
# (play.ps1 then keeps the window open). Game 1 closing during its wait stops the start: no game joins a dead host.
# $Launch: tests (Start-KitLocalGame's); $PlaceSeconds / $Settle: tests (Set-KitLocalWindows' wait, Get-KitLocalClosed's).
$script:KitLocalClosed = @()
function Start-KitLocalCoop([string]$Kit, [string]$Exe, [int]$Players, [int]$Pause = 12, [scriptblock]$Launch = $null,
        [int]$PlaceSeconds = 120, [int]$Settle = 10) {
    $script:KitLocalClosed = @()
    $game = Split-Path -Parent $Exe
    $root = Join-Path $game 'local-players'
    $running = @(Get-Process longshot -ErrorAction SilentlyContinue | Where-Object {
        $_.Path -and $_.Path.StartsWith(($root.TrimEnd('\') + '\'), [StringComparison]::OrdinalIgnoreCase) })
    if ($running) {
        Write-Host 'Local co-op: games of an earlier local session still run. Close them first, then start again.' -ForegroundColor Yellow
        return @()
    }
    $port = Get-KitLocalPort
    $password = New-KitLocalPassword
    $fps = Get-KitLocalFps $Kit
    $script:KitLocalPlayer1Color = "$env:LICHII_COOP_COLOR"   # (with the setup window's colour for player 1: Save-KitLocalSetup)
    Set-KitLocalPlayer1Name (Join-Path $game 'coop.ini')
    $split = Start-KitLocalSplit $Kit $Exe $Players
    if ($split) { return @($split) }
    $folders = @()
    for ($p = 2; $p -le $Players; $p++) {
        $inst = Join-Path $root "player$p"
        foreach ($l in @(Sync-KitLocalInstance $game $inst)) { Write-Host $l -ForegroundColor Yellow }
        Write-KitLocalPlayer $inst $Kit $p $port $password $fps
        $blind = @(Test-KitLocalLinks $game $inst)
        if ($blind) {
            foreach ($l in $blind) { Write-Host $l -ForegroundColor Yellow }
            Write-Host "Local co-op: player $p's game would start without the game's files, so local co-op is not started." -ForegroundColor Yellow
            return @()
        }
        $folders += $inst
    }
    Write-KitLocalInstances $game $folders
    $ram = [math]::Round(((Get-CimInstance Win32_ComputerSystem -ErrorAction SilentlyContinue).TotalPhysicalMemory) / 1GB)
    if ($ram -and $ram -lt 10 * $Players) {
        Write-Host "Local co-op: each game needs about 10 GB of RAM; this PC has $ram GB for $Players games. It may run slowly." -ForegroundColor Yellow
    }
    Write-Host "Local co-op: $Players games on this PC. Game 1 (keyboard and controller 1) hosts; games 2-$Players (controllers 2-$Players) join it."
    if ($fps -gt 0) { Write-Host "  Every game runs at $fps FPS (coop-options.ini local_fps), so the windows not in front stay smooth." }
    $exes = @($Exe) + @($folders | ForEach-Object { Join-Path $_ (Split-Path -Leaf $Exe) })
    Write-Host "Local co-op: $(Get-KitLocalGpuText) for $Players games."   # (row 508 B2: in start-log.txt)
    $prot = Get-KitLocalProtected $Kit
    if ($prot) {
        Write-Host "Local co-op: Controlled folder access (Windows Security) protects $prot, where this kit is. If a game closes at once, allow each player's game there too: $(($exes | Select-Object -Skip 1) -join ', ')" -ForegroundColor Yellow
    }
    $began = Get-Date
    Write-Host "Starting $Players games one after another (up to a minute each). KEEP THIS WINDOW OPEN until it says all games started." -ForegroundColor Yellow
    $games = @(); $starts = @(); $who = @(); $said = @{}
    $hostLost = $false
    $saved = @{}
    foreach ($k in $script:KitLocalRunKeys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
    $layout = Get-KitLocalLayout $Players -Kit $Kit
    try {
        for ($p = 1; $p -le $Players; $p++) {
            $exeN = $exes[$p - 1]
            Set-KitLocalEnvironment $p $port $password $fps (Get-KitLocalPlayerShape $layout $p (Split-Path -Parent $exeN))
            $since = Get-Date
            $g = $null
            try { $g = Start-KitLocalGame $exeN $p $Launch } catch { Write-Host "Local co-op: game $p did not start: $($_.Exception.Message)" -ForegroundColor Red }
            if (-not $g) {
                $said[$p] = $true
                Write-KitLocalLog $Kit @("Local co-op: game $p did not start.")
                if ($p -eq 1) { $hostLost = $true; break }
                continue
            }
            $games += $g; $starts += $since; $who += $p
            if ($p -ge $Players) { continue }
            # (game 1 first: it hosts; the first player in hosts. Each next game only once this one is past its prompts:
            # the games share cache\prompts\, design-crash-0433)
            Write-Host "Local co-op: game $p of $Players started; waiting for it before game $($p + 1) ..."
            $tp = $p
            $why = Wait-KitLocalPastPrompts $g (Split-Path -Parent $exeN) $since $Pause -Tick { param($s) Write-Host "  still waiting for game $tp ($s s) ..." }.GetNewClosure()
            if ($why -ne 'exited') { continue }
            $lines = @(Get-KitLocalClosedLine $p $g $exeN $since -Layout v3)
            $said[$p] = $true
            if ($p -eq 1) {
                $lines += 'Local co-op: no other game was started (they would join game 1, which closed).'
                $hostLost = $true
            }
            foreach ($l in $lines) { Write-Host $l -ForegroundColor Red }
            Write-KitLocalLog $Kit $lines
            if ($hostLost) { break }
        }
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    }
    if ($hostLost) {
        if (-not $said[1]) { Write-KitLocalLog $Kit @('Local co-op: game 1 (the host) did not start; no other game was started.') }
        $script:KitLocalClosed = @(1)
        return @()
    }
    Write-Host $(if ($games.Count -eq $Players) { "Local co-op: all $Players games started." } else { "Local co-op: $($games.Count) of $Players games started." })
    Write-Host 'Local co-op: placing the windows (keep this window open) ...'
    $placing = Set-KitLocalWindows $games $PlaceSeconds $layout
    $closed = @(Get-KitLocalClosed $games $starts[-1] $Settle $who)
    Write-Host "Local co-op: $($placing.Placed) of $Players windows placed."
    foreach ($p in $closed) {
        if ($said[$p]) { continue }
        $i = [array]::IndexOf($who, $p)
        $lines = @(Get-KitLocalClosedLine $p $games[$i] $exes[$p - 1] $began -Layout v3)
        foreach ($l in $lines) { Write-Host $l -ForegroundColor Red }
        Write-KitLocalLog $Kit $lines
    }
    $script:KitLocalClosed = @($closed + @($said.Keys) | Sort-Object -Unique)
    if ($closed -notcontains 1) {
        Write-Host '  In each game, load your save or press Continue as usual. Closing game 1 ends the session.'
    }
    return $games
}

# ---- Longshot 4 local co-op (design-longshot4-install section 3, phase I1b) ----
# One game folder, one PROFILE per player: player 1 the Squadala profile, 2-4 profileB-D (Get-KitV4ProfileDir), each
# played by the same Longshot.exe with play --profile (each profile has its own lock, v4 build.md:392-406). All games
# start at once: the v3 wait past the prompts (shared cache\prompts\ of the instance folders, design-crash-0433) has
# no v4 counterpart, and each game's lines go to its own profile's run log (Start-KitV4Play). Player N's coop.ini,
# coop-player.ini, coop-kit.txt and player-key.txt are in <profile>\squadala\ (the bridge reads that coop.ini first,
# appendix A3 (5)). Game N's window, camera and cap are run settings (play --set: never written, its own saved
# choices stay; profiles.md:228-236); the kit never writes settings.toml.
# $Full: the plan puts this game full screen on its own monitor (Set-KitLocalFullScreen): Borderless (fullscreen_mode
# choice 1, graphics mod.toml:50-64) so a click on another monitor never minimises it. It still starts windowed.
function Get-KitV4LocalSet([int]$Player, [int]$Fps, [switch]$Full) {
    $s = @('system/graphics:fullscreen=0')   # (a toggle; graphics mod.toml:27, switch HOS_FULLSCREEN)
    if ($Full) { $s += 'system/graphics:fullscreen_mode=1' }
    if ($Player -gt 1) {
        $s += 'system/controls:mouse_camera=2'   # (2 = Off: v4 docs/dev/reference/input.md:384)
        # (the cap's INI numbers: -1 = 30, 0 = 60; graphics mod.toml:271-283. Player 1's cap: HOS_FPS_MAX, Set-KitLocalEnvironment)
        if ($Fps -gt 0) { $s += "system/graphics:frame_rate_cap=$(if ($Fps -eq 30) { '-1' } else { '0' })" }
    }
    return $s
}

# Player N's profile: profile.json written at every start from player 1's (the same game and upscalers, so the same
# game folder; its own name), settings\ copied once from player 1's, its own saves.
function Initialize-KitV4LocalProfile($Install, [int]$Player) {
    $main = Get-KitV4ProfileDir $Install 1
    $dir = Get-KitV4ProfileDir $Install $Player
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $pj = Get-Content -LiteralPath (Join-Path $main 'profile.json') -Raw | ConvertFrom-Json
    $pj | Add-Member -NotePropertyName name -NotePropertyValue "Squadala player $Player" -Force
    $file = Join-Path $dir 'profile.json'
    [System.IO.File]::WriteAllText("$file.new", ($pj | ConvertTo-Json -Depth 6) + "`n", (New-Object System.Text.UTF8Encoding($false)))
    Move-Item -LiteralPath "$file.new" -Destination $file -Force
    $set = Join-Path $main 'settings'
    if ((Test-Path -LiteralPath $set) -and -not (Test-Path -LiteralPath (Join-Path $dir 'settings'))) { Copy-Item -LiteralPath $set -Destination (Join-Path $dir 'settings') -Recurse }
    # (design-longshot4-install I6: the puppet pack is player 1's manual mod <profile>\mods\coop-puppet and the list copied
    # above names player 1's mods by "path": mods/<name>. Player N's mods\ is a junction to player 1's, so every game
    # loads the same pack and Character Select without a 1.7 GB copy each; a real folder there is left as it is.)
    $mods = Join-Path $dir 'mods'
    $mainMods = Join-Path $main 'mods'
    if ((Test-Path -LiteralPath $mainMods -PathType Container) -and -not (Test-Path -LiteralPath $mods)) {
        try { New-Item -ItemType Junction -Path $mods -Target $mainMods | Out-Null } catch { }
    }
    return $dir
}

# The whole v4 start: $Players games. Returns the game processes (longshot-game.exe, game 1 first).
function Start-KitLocalCoopV4([string]$Kit, $Install, [int]$Players) {
    $l1 = Get-KitV4Layout $Install (Get-KitV4ProfileDir $Install 1) -Fresh
    if (@(Get-KitV4RunningGames $l1.GameDir).Count) {
        Write-Host 'Local co-op: games of an earlier session still run. Close them first, then start again.' -ForegroundColor Yellow
        return @()
    }
    $port = Get-KitLocalPort
    $password = New-KitLocalPassword
    $fps = Get-KitLocalFps $Kit
    $script:KitLocalPlayer1Color = "$env:LICHII_COOP_COLOR"   # (with the setup window's colour for player 1: Save-KitLocalSetup)
    Set-KitLocalPlayer1Name $l1.CoopIni
    $layouts = @($l1)
    for ($p = 2; $p -le $Players; $p++) {
        $lp = Get-KitV4Layout $Install (Initialize-KitV4LocalProfile $Install $p) -Fresh
        Write-KitLocalPlayer $lp.ProfileCoopDir $Kit $p $port $password $fps -V4
        if ($lp.GameDir -ne $l1.GameDir) { Write-Host "Local co-op: player $p's profile plays another game folder ($($lp.GameDir)); it may build first." -ForegroundColor Yellow }
        $layouts += $lp
    }
    Write-Host "Local co-op: $Players games on this PC. Game 1 (keyboard and controller 1) hosts; games 2-$Players (controllers 2-$Players) join it."
    Write-Host '  In each game, load your save or press Continue as usual. Closing game 1 ends the session.'
    Write-Host "Local co-op: $(Get-KitLocalGpuText) for $Players games."   # (row 508 B2: in start-log.txt)
    $saved = @{}
    foreach ($k in $script:KitLocalRunKeys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
    $place = Get-KitLocalLayout $Players -Kit $Kit
    $builders = @()
    $began = Get-Date
    try {
        for ($p = 1; $p -le $Players; $p++) {
            Set-KitLocalEnvironment $p $port $password $fps (Get-KitLocalPlayerShape $place $p $layouts[$p - 1].GameDir) -ProfileDir $layouts[$p - 1].Profile
            $b = $null
            try { $b = Start-KitV4Play $layouts[$p - 1] (Get-KitV4LocalSet $p $fps -Full:($place.Full[$p - 1])) } catch { Write-Host "Local co-op: game $p did not start: $($_.Exception.Message)" -ForegroundColor Red }
            $builders += , $b
        }
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    }
    # (each game with its player: a game that did not come up leaves no gap that shifts the later windows)
    $games = @(); $who = @(); $none = @()
    for ($i = 0; $i -lt $Players; $i++) {
        $g = if ($builders[$i]) { Get-KitV4GameProcess $builders[$i] 120 } else { $null }
        if ($g) { $games += $g; $who += ($i + 1) } else { $none += ($i + 1) }
    }
    foreach ($p in $none) {
        $l = "Local co-op: game $p did not start. Its run log: $($layouts[$p - 1].RunLog). Run collect-logs.cmd and send the zip."
        Write-Host $l -ForegroundColor Red
        Write-KitLocalLog $Kit @($l)
    }
    $placing = Set-KitLocalWindows $games 120 $place $who
    Write-Host "Local co-op: $($placing.Placed) of $Players windows placed."
    foreach ($p in @($placing.Closed)) {
        $lines = @(Get-KitLocalClosedLine $p $games[[array]::IndexOf($who, $p)] $layouts[$p - 1].GameExe $began $layouts[$p - 1].RunLog -Layout v4)
        foreach ($l in $lines) { Write-Host $l -ForegroundColor Red }
        Write-KitLocalLog $Kit $lines
    }
    $script:KitLocalClosed = @(@($placing.Closed) + $none | Sort-Object -Unique)
    return $games
}

# The player (2 to 9) of a game whose exe is $Path when it is <game>\local-players\playerN\...; 0 for any other path.
# ($Root is <game>\local-players\ with its last \. In a .NET pattern the folder's \ is \\: one \ at its end does not parse.)
function Get-KitLocalPlayerOfPath([string]$Root, [string]$Path) {
    if (-not $Root -or -not $Path -or -not $Path.StartsWith($Root, [StringComparison]::OrdinalIgnoreCase)) { return 0 }
    if ($Path.Substring($Root.Length) -match '^(?i)player([2-9])\\') { return [int]$Matches[1] }
    return 0
}

# The games of players 2..N that run now (a longshot.exe started from <game>\local-players\playerN): @{ Player; Process }.
function Get-KitLocalRunningGames([string]$Game) {
    $root = (Join-Path $Game 'local-players').TrimEnd('\') + '\'
    $out = @()
    foreach ($p in @(Get-Process longshot -ErrorAction SilentlyContinue)) {
        $n = Get-KitLocalPlayerOfPath $root "$($p.Path)"
        if ($n) { $out += @{ Player = $n; Process = $p } }
    }
    return $out
}

# The players 2..N whose game runs now.
function Get-KitLocalRunning([string]$Game) {
    return @(@(Get-KitLocalRunningGames $Game) | ForEach-Object { $_.Player } | Sort-Object -Unique)
}

# Design-local-coop-layouts phase 4: what the page's Start does with a game that runs already (game 1, and every running
# game 2..N: Start places them all again by the plan, so a Layout chosen in game reaches games already open; before, only
# game 1 was moved, and only when it was not full screen). Pure: $Fills = the window fills its monitor (the game's own full
# screen), $On = the monitor it is on (left, top, right, bottom), $Slot = its plan slot, $Full = the plan says full screen.
# 'free' (no place: Free layout), 'keep' (full screen on its slot's monitor already), 'window' (out of the game's full
# screen first: the plan says a window there, or full screen on another monitor), 'place' (Set-KitLocalSlotWindow).
function Get-KitLocalRunningStep([bool]$Fills, [int[]]$On, $Slot, [bool]$Full) {
    if (-not $Slot -or -not $Slot.Rect) { return 'free' }
    if (-not $Fills) { return 'place' }
    $w = $Slot.Screen
    if ($Full -and $On -and $w -and $On[0] -eq $w[0] -and $On[1] -eq $w[1] -and ($On[2] - $On[0]) -eq $w[2] -and ($On[3] - $On[1]) -eq $w[3]) { return 'keep' }
    return 'window'
}

# A running game's window ($Handle, player $Player) to its slot of $Layout by Get-KitLocalRunningStep; one line said and
# logged. $false when there is no window.
function Set-KitLocalRunningWindow([IntPtr]$Handle, [int]$Player, [hashtable]$Layout) {
    if ($Handle -eq [IntPtr]::Zero -or -not $Layout -or $Player -lt 1 -or $Player -gt $Layout.Rects.Count) { return $false }
    $slot = $Layout.Plan.Slots[$Player - 1]
    $full = [bool]($Layout.Full -and $Layout.Full[$Player - 1])
    $step = Get-KitLocalRunningStep ([KitLocalWin32]::FillsScreen($Handle)) ([KitLocalWin32]::MonitorOf($Handle)) $slot $full
    if ($Layout.Kit) { Write-KitLocalLog $Layout.Kit @("running window $($Player): $step") }
    switch ($step) {
        'free' { Write-Host "  window $Player free (where the game opened it)" }
        'keep' { Write-Host "  window $Player full screen on monitor $($slot.Monitor) already" }
        'window' { [void][KitLocalWin32]::FullScreen($Handle, $false); Start-Sleep -Milliseconds 500; Set-KitLocalSlotWindow $Handle $Layout.Rects[$Player - 1] $Player $Layout }
        default { Set-KitLocalSlotWindow $Handle $Layout.Rects[$Player - 1] $Player $Layout }
    }
    return $true
}

# Row 446: game 1 started alone keeps the picture shape it started with (the game reads HOS_ASPECT / its output size
# once, at its start: Hookshot patch 0047), so in its half it showed bars while the games started here filled theirs.
# With -Restart (the module asks it only after the player pressed Start twice: "Save first"), game 1 ($HostPid, the
# exe $Exe) is closed as its window's close button does (WM_CLOSE: the game exits) and started again as
# Start-KitLocalCoop starts game 1: its part's shape, OOT_COOP_LOCAL_HOST on the same $Port and $Password (the same
# session, so the others join it), controller 1 and the keyboard, its own folder and saves (its player loads a save or
# presses Continue, as every player of the session does). Never a lost game: when the window does not take the close or
# the game does not end within $CloseSeconds, game 1 keeps running as it is (it hosts already) and 'kept' comes back.
# Returns @{ State = 'restarted' | 'kept' | 'lost'; Game = the new process or $null; Why = '' or one line }.
# $Launch: tests (a scriptblock starting the game: the process); $Close: tests (closing the old one: $true when asked).
function Restart-KitLocalHost([string]$Exe, [int]$HostPid, [int]$Port, [string]$Password, [int]$Fps, [hashtable]$Layout,
        [int]$CloseSeconds = 20, [scriptblock]$Launch = $null, [scriptblock]$Close = $null) {
    $old = $null
    try { $old = Get-Process -Id $HostPid -ErrorAction Stop } catch { return @{ State = 'kept'; Game = $null; Why = "Game 1 (process $HostPid) was not found, so it was not restarted." } }
    $path = "$($old.Path)"
    $same = $true   # (the process's exe not readable: it is the pid game 1 gave for itself)
    if ($path) { try { $same = [string]::Equals([System.IO.Path]::GetFullPath($path), [System.IO.Path]::GetFullPath($Exe), [StringComparison]::OrdinalIgnoreCase) } catch { $same = $false } }
    if (-not $same) {
        return @{ State = 'kept'; Game = $null; Why = 'Game 1 was not restarted (another program has its process number).' }
    }
    $asked = $false
    try { $asked = if ($Close) { [bool](& $Close $old) } else { $old.CloseMainWindow() } } catch { }
    if (-not $asked) { return @{ State = 'kept'; Game = $null; Why = 'This game did not take the close, so it keeps its picture (bars in its part).' } }
    $ended = $false
    try { $ended = $old.WaitForExit($CloseSeconds * 1000) } catch { }
    if (-not $ended) { return @{ State = 'kept'; Game = $null; Why = "This game did not close in $CloseSeconds s, so it keeps its picture (bars in its part)." } }
    $dir = Split-Path -Parent $Exe
    $saved = @{}
    $keys = $script:KitLocalRunKeys + @('HOS_RESTART_OF')
    foreach ($k in $keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
    $script:KitLocalPlayer1Color = "$($saved['LICHII_COOP_COLOR'])"   # (the colour the kit gave game 1, kept)
    $g = $null; $why = ''
    try {
        Remove-Item -Path 'env:HOS_RESTART_OF' -ErrorAction SilentlyContinue   # (game 1 may itself have been a restart of Longshot's)
        Set-KitLocalEnvironment 1 $Port $Password $Fps (Get-KitLocalPlayerShape $Layout 1 $dir)
        $since = Get-Date   # (its log from here on is the new run's: Wait-KitLocalPastPrompts)
        for ($try = 1; $try -le 2 -and -not $g; $try++) {   # (one more try: the old one's files may still be let go)
            try {
                $g = if ($Launch) { & $Launch } else { Start-Process -FilePath $Exe -WorkingDirectory $dir -PassThru -ErrorAction Stop }
            } catch { $why = $_.Exception.Message }
            if (-not $g -and $try -lt 2) { Start-Sleep -Seconds 2 }
        }
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    }
    if (-not $g) { return @{ State = 'lost'; Game = $null; Why = "Game 1 did not start again: $why" } }
    return @{ State = 'restarted'; Game = $g; Why = ''; Since = $since }
}

# Row 446: a problem the player must see when no game is left to show it (game 1 closed for its restart and did not
# start again): one line in the kit's logs\local-coop.log (collect-logs takes logs\*.log) and a message box on the
# screen (the launcher has no window of its own). $script:KitLocalNotify: tests (a scriptblock taking the text) in place
# of the box.
$script:KitLocalNotify = $null
function Show-KitLocalProblem([string]$Kit, [string]$Text) {
    try {
        $log = Join-Path $Kit 'logs\local-coop.log'
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $log) | Out-Null
        [System.IO.File]::AppendAllText($log, "$((Get-Date).ToString('yyyy-MM-dd HH:mm:ss')) $Text`r`n")
    } catch { }
    if ($script:KitLocalNotify) { & $script:KitLocalNotify $Text; return }
    try {
        Add-Type -AssemblyName System.Windows.Forms
        [void][System.Windows.Forms.MessageBox]::Show($Text, 'Squadala: local co-op', [System.Windows.Forms.MessageBoxButtons]::OK,
            [System.Windows.Forms.MessageBoxIcon]::Warning, [System.Windows.Forms.MessageBoxDefaultButton]::Button1,
            [System.Windows.Forms.MessageBoxOptions]::DefaultDesktopOnly)   # (in front of the games)
    } catch { }
}

# The v4 "Start the games" (Add-KitLocalCoop with game 1 a longshot-game.exe of a v4 install): every player is a profile
# played by the same program and game folder (design section 3), so a running game is found by its builder's
# --profile, not by its exe's folder. Players 2..$Players whose profile has no running builder are started with
# Start-KitV4Play as Start-KitLocalCoopV4 starts them. -Restart (row 446) has no v4 counterpart yet: game 1 keeps its
# shape and the result's problem line says so.
function Get-KitV4LocalRunning($Install, [int]$Players, [object[]]$Builders = $null) {
    if ($null -eq $Builders) {
        $Builders = @(Get-CimInstance Win32_Process -Filter "Name = 'Longshot.exe'" -ErrorAction SilentlyContinue | ForEach-Object { "$($_.CommandLine)" })
    }
    $out = @()
    for ($p = 2; $p -le 4; $p++) {
        $dir = [regex]::Escape((Get-KitV4ProfileDir $Install $p))
        if (@($Builders | Where-Object { $_ -match "--profile\s+""?$dir""?(\s|$)" }).Count) { $out += $p }
    }
    return $out
}
# The games (longshot-game.exe) of players 2..4 that run now, each the child of its Longshot.exe --profile: @{ Player; Process }.
function Get-KitV4LocalRunningGames($Install, [int[]]$Players) {
    $out = @()
    $builders = @(Get-CimInstance Win32_Process -Filter "Name = 'Longshot.exe'" -ErrorAction SilentlyContinue)
    foreach ($p in $Players) {
        $dir = [regex]::Escape((Get-KitV4ProfileDir $Install $p))
        $b = @($builders | Where-Object { "$($_.CommandLine)" -match "--profile\s+""?$dir""?(\s|$)" })[0]
        if (-not $b) { continue }
        $c = @(Get-CimInstance Win32_Process -Filter "ParentProcessId = $($b.ProcessId) AND Name = 'longshot-game.exe'" -ErrorAction SilentlyContinue)
        if ($c) { try { $out += @{ Player = $p; Process = (Get-Process -Id $c[0].ProcessId -ErrorAction Stop) } } catch { } }
    }
    return $out
}
function Add-KitLocalCoopV4([string]$Kit, $Install, [int]$Players, [int]$Port, [string]$Password, [int]$HostPid, [string]$Result, [switch]$Restart) {
    $Players = [math]::Max(2, [math]::Min(4, $Players))   # (profiles B-D only, as the v3 path)
    $running = @(Get-KitV4LocalRunning $Install $Players)
    $fps = Get-KitLocalFps $Kit
    $l1 = Get-KitV4Layout $Install (Get-KitV4ProfileDir $Install 1)
    $started = @(); $failed = @(); $games = @()
    $began = Get-Date
    $problem = if ($Restart) { 'Game 1 keeps its picture shape (a restart is not there yet on Longshot 4).' } else { '' }
    $place = Get-KitLocalLayout $Players -Kit $Kit
    $saved = @{}
    foreach ($k in $script:KitLocalRunKeys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
    try {
        for ($p = 2; $p -le $Players; $p++) {
            if ($running -contains $p) { continue }
            $g = $null
            try {
                $lp = Get-KitV4Layout $Install (Initialize-KitV4LocalProfile $Install $p) -Fresh
                Write-KitLocalPlayer $lp.ProfileCoopDir $Kit $p $Port $Password $fps -V4
                Set-KitLocalEnvironment $p $Port $Password $fps (Get-KitLocalPlayerShape $place $p $l1.GameDir) -ProfileDir $lp.Profile
                $b = Start-KitV4Play $lp (Get-KitV4LocalSet $p $fps -Full:($place.Full[$p - 1]))
                if ($b) { $g = Get-KitV4GameProcess $b 120 }
            } catch { if (-not $problem) { $problem = "Player $p's game did not start: $($_.Exception.Message)" } }
            if ($g) { $started += $p; $games += $g } else { $failed += $p }
        }
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    }
    # (game 1's window and every game that ran already into its player's part by the plan (phase 4: Set-KitLocalRunningWindow,
    # as Add-KitLocalCoop does); then the started ones, each in its player's part. Row 508: a game that closed before its
    # window showed is failed, not started)
    try {
        Initialize-KitLocalWin32
        $h = if ($HostPid -gt 0) { [KitLocalWin32]::MainWindow([uint32]$HostPid) } else { [IntPtr]::Zero }
        [void](Set-KitLocalRunningWindow $h 1 $place)
        foreach ($r in @(Get-KitV4LocalRunningGames $Install @($running | Where-Object { $_ -le $Players }))) {
            [void](Set-KitLocalRunningWindow ([KitLocalWin32]::MainWindow([uint32]$r.Process.Id)) $r.Player $place)
        }
    } catch { }
    if ($games) {
        $gone = @((Set-KitLocalWindows $games 120 $place $started).Closed)
        if ($gone) {
            $said = @()
            foreach ($p in $gone) {
                $lp = Get-KitV4Layout $Install (Get-KitV4ProfileDir $Install $p)
                $cl = @(Get-KitLocalClosedLine $p $games[[array]::IndexOf($started, $p)] $lp.GameExe $began $lp.RunLog -Layout v4)
                foreach ($l in $cl) { Write-Host $l }
                $said += $cl
            }
            $keep = @(); $keepG = @()
            for ($i = 0; $i -lt $started.Count; $i++) { if ($gone -notcontains $started[$i]) { $keep += $started[$i]; $keepG += $games[$i] } }
            $failed = @($failed + $gone | Sort-Object -Unique); $started = $keep; $games = $keepG
            $problem = ($said -join ' ')
            Show-KitLocalProblem $Kit (($problem -replace '[\r\n]+', ' ').Trim())
        }
    }
    $problem = ($problem -replace '[\r\n]+', ' ').Trim()
    $line = "started=$($started -join ',')`r`nrunning=$(@($running | Where-Object { $_ -le $Players }) -join ',')`r`nfailed=$($failed -join ',')`r`nproblem=$problem`r`n"
    if ($Result) { try { [System.IO.File]::WriteAllText($Result, $line) } catch { } }
    return $games
}

# Started from game 1 (its Local co-op page, Start the games / Start missing games: the module runs
# local-coop-start.ps1): game 1 runs already and hosts the session on $Port with $Password; the games of players 2 to
# $Players that do not run are started into it, as Start-KitLocalCoop starts them (the same folders, files, controllers,
# frame cap), and placed in their part of the screen (game 1's own window is moved too unless it fills the screen).
# A game that runs already is left as it is (its player is in, or joins again from its own menu). $Result gets what
# happened, for the game's page: started=2,3 / running=4 / failed=... / problem=<one line>. Returns the started games.
# -Restart (row 446): game 1 is restarted first with its part's shape (Restart-KitLocalHost), then the others start.
# Row 508: a game that closed right after its start (during the next one's wait, or $Settle s after the last start) moves
# from started to failed, with Get-KitLocalClosedLine's line as the problem and in logs\local-coop.log; a restarted game 1
# that closes during its wait starts nothing more (as 'lost'). $Launch: tests (Start-KitLocalGame's).
function Add-KitLocalCoop([string]$Kit, [string]$Exe, [int]$Players, [int]$Port, [string]$Password, [int]$HostPid, [string]$Result,
        [switch]$Restart, [int]$Pause = 12, [scriptblock]$Launch = $null, [int]$Settle = 10, [int]$PlaceSeconds = 120) {
    if ((Split-Path -Leaf $Exe) -ieq 'longshot-game.exe') {
        $v4 = Get-KitV4Install
        if ($v4) { return @(Add-KitLocalCoopV4 $Kit $v4 $Players $Port $Password $HostPid $Result -Restart:$Restart) }
    }
    $game = Split-Path -Parent $Exe
    $Players = [math]::Max(2, [math]::Min(4, $Players))
    $running = @(Get-KitLocalRunning $game)
    $fps = Get-KitLocalFps $Kit
    $folders = @()
    $want = @()
    $cannot = @()   # (a player whose folder does not show the game's: not started, failed)
    $problem = ''
    $note = ''   # (what Sync says and the game starts anyway: said only when nothing failed)
    for ($p = 2; $p -le $Players; $p++) {
        $inst = Join-Path (Join-Path $game 'local-players') "player$p"
        $folders += $inst
        if ($running -contains $p) { continue }
        foreach ($l in @(Sync-KitLocalInstance $game $inst)) { Write-Host $l; if (-not $note) { $note = $l } }
        Write-KitLocalPlayer $inst $Kit $p $Port $Password $fps
        $blind = @(Test-KitLocalLinks $game $inst)
        if ($blind) { $blind | ForEach-Object { Write-Host $_ }; $problem = $blind[0]; $cannot += $p; continue }
        $want += $p
    }
    # (players past $Players that run stay listed, so collect-logs still takes their logs)
    foreach ($r in $running) { if ($r -gt $Players) { $folders += (Join-Path (Join-Path $game 'local-players') "player$r") } }
    Write-KitLocalInstances $game $folders
    $ram = 0
    try { $ram = [math]::Round(((Get-CimInstance Win32_ComputerSystem -ErrorAction Stop).TotalPhysicalMemory) / 1GB) } catch { }
    $slow = if ($ram -and $ram -lt 10 * $Players) { "This PC has $ram GB of RAM for $Players games: it may run slowly." } else { '' }
    $started = @(); $failed = @($cannot); $games = @()
    $saved = @{}
    foreach ($k in $script:KitLocalRunKeys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
    $layout = Get-KitLocalLayout $Players -Kit $Kit
    $host1 = $null   # (row 446: game 1 started again, its window placed with the others)
    if ($Restart -and $HostPid -gt 0) {
        $r = Restart-KitLocalHost $Exe $HostPid $Port $Password $fps $layout
        Write-Host "Local co-op: game 1: $($r.State)$(if ($r.Why) { ": $($r.Why)" })"
        if ($r.State -eq 'restarted') {
            $host1 = $r.Game
            # (game 1 first: it hosts; the others keep trying until it is up. They start once it is past its prompts: the
            # games share cache\prompts\, design-crash-0433)
            $hostSince = if ($r.Since) { $r.Since } else { Get-Date }
            if ($want.Count -and (Wait-KitLocalPastPrompts $host1 $game $hostSince $Pause) -eq 'exited') {
                # (row 508: game 1 started again and closed during its wait: no host for the others, as 'lost')
                $failed += $want; $want = @()
                $closedLines = @(Get-KitLocalClosedLine 1 $host1 $Exe $hostSince -Layout v3)
                Write-KitLocalLog $Kit $closedLines
                $problem = "$($closedLines -join ' ') No other game was started. Start Squadala.bat again (or Start Squadala Local Co-op.bat) to play."
                Show-KitLocalProblem $Kit "Local co-op: game 1 closed after its restart. $problem"
                $host1 = $null
            }
        } elseif ($r.State -eq 'lost') {
            # (game 1 closed and did not start again: no host for the others, so none is started; nobody's page is left
            # to say it, so the player is told on the screen and in the kit's log)
            $failed += $want; $want = @()
            $problem = "$($r.Why) No other game was started. Start Squadala.bat again (or Start Squadala Local Co-op.bat) to play."
            Show-KitLocalProblem $Kit "Local co-op: game 1 closed to restart and did not start again. $problem"
        } elseif ($r.Why) { $problem = $r.Why }
    }
    $began = Get-Date
    $closedSaid = @()   # (row 508: the players whose game closed right after its start, said already)
    try {
        $last = $null   # (the game started before: the next one waits until it is past its prompts, design-crash-0433)
        foreach ($p in $want) {
            $exeN = Join-Path $folders[$p - 2] (Split-Path -Leaf $Exe)
            if ($last -and (Wait-KitLocalPastPrompts $last.Game $last.Folder $last.Since $Pause) -eq 'exited') {
                $cl = @(Get-KitLocalClosedLine $last.Player $last.Game $last.Exe $last.Since -Layout v3)
                foreach ($l in $cl) { Write-Host $l }
                Write-KitLocalLog $Kit $cl
                $closedSaid += $last.Player
                if (-not $problem) { $problem = $cl -join ' ' }
            }
            Set-KitLocalEnvironment $p $Port $Password $fps (Get-KitLocalPlayerShape $layout $p (Split-Path -Parent $exeN))
            $g = $null
            $since = Get-Date
            try { $g = Start-KitLocalGame $exeN $p $Launch } catch { if (-not $problem) { $problem = "Player $p's game did not start: $($_.Exception.Message)" } }
            if ($g) { $started += $p; $games += $g; $last = @{ Game = $g; Folder = (Split-Path -Parent $exeN); Since = $since; Player = $p; Exe = $exeN } } else { $failed += $p }
        }
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    }
    # (row 508: games that closed during the next one's wait are not 'started')
    if ($closedSaid) {
        $keep = @(); $keepG = @()
        for ($i = 0; $i -lt $started.Count; $i++) { if ($closedSaid -notcontains $started[$i]) { $keep += $started[$i]; $keepG += $games[$i] } }
        $failed = @($failed + $closedSaid | Sort-Object -Unique); $started = $keep; $games = $keepG
    }
    if (-not $problem) { $problem = if ($note) { $note } else { $slow } }   # (a restart that did not happen is said first, then a game that did not start, then the RAM)
    $problem = ($problem -replace '[\r\n]+', ' ').Trim()   # (one line of the result file)
    $runningNow = @($running | Where-Object { $_ -le $Players }) -join ','
    # (written right after the starts, as before row 508: the page waits for it, kAnswerMs; the settle below must not delay it)
    if ($Result) { try { [System.IO.File]::WriteAllText($Result, "started=$($started -join ',')`r`nrunning=$runningNow`r`nfailed=$($failed -join ',')`r`nproblem=$problem`r`n") } catch { } }
    # (row 508: a game that died at its start is not 'started': re-checked $Settle s after the last start; one that closed
    # now is moved to failed in a rewritten result, and said on the screen and in logs\local-coop.log: the page may have
    # read the first answer already)
    if ($games.Count) {
        $gone = @(Get-KitLocalClosed $games $last.Since $Settle $started)
        if ($gone) {
            $said = @()
            foreach ($p in $gone) {
                $i = [array]::IndexOf($started, $p)
                $cl = @(Get-KitLocalClosedLine $p $games[$i] (Join-Path $folders[$p - 2] (Split-Path -Leaf $Exe)) $began -Layout v3)
                foreach ($l in $cl) { Write-Host $l }
                $said += $cl
            }
            $keep = @(); $keepG = @()
            for ($i = 0; $i -lt $started.Count; $i++) { if ($gone -notcontains $started[$i]) { $keep += $started[$i]; $keepG += $games[$i] } }
            $failed = @($failed + $gone | Sort-Object -Unique); $started = $keep; $games = $keepG
            $problem = (($said -join ' ') -replace '[\r\n]+', ' ').Trim()
            if ($Result) { try { [System.IO.File]::WriteAllText($Result, "started=$($started -join ',')`r`nrunning=$runningNow`r`nfailed=$($failed -join ',')`r`nproblem=$problem`r`n") } catch { } }
            Show-KitLocalProblem $Kit $problem
        }
    }
    # The windows: every game of the session in its part of the screen by the plan (phase 4: game 1 and every game that
    # ran already too, Set-KitLocalRunningWindow: full screen on its slot or out of full screen into its part). Game 1
    # started alone keeps the picture's shape it started with (the game sets it at its start) unless it was restarted
    # (-Restart, row 446): kept, its picture fits its part with bars at two sides when the shapes differ.
    try {
        Initialize-KitLocalWin32
        $rects = $layout.Rects
        if ($HostPid -gt 0 -and -not $host1) {
            [void](Set-KitLocalRunningWindow ([KitLocalWin32]::MainWindow([uint32]$HostPid)) 1 $layout)
        }
        foreach ($r in @(Get-KitLocalRunningGames $game)) {
            if ($running -contains $r.Player -and $r.Player -le $Players) {
                [void](Set-KitLocalRunningWindow ([KitLocalWin32]::MainWindow([uint32]$r.Process.Id)) $r.Player $layout)
            }
        }
        # (each window once it shows: game 1 started again (row 446) first, player 1's part, then the started ones)
        $place = @(); $who = @()
        if ($host1) { $place += $host1; $who += 1 }
        for ($i = 0; $i -lt $games.Count; $i++) { $place += $games[$i]; $who += $started[$i] }
        $until = (Get-Date).AddSeconds($PlaceSeconds)
        $placed = @{}; $closed = @{}   # (row 508: a game that exited is not a placed window)
        while (($placed.Count + $closed.Count) -lt $place.Count -and (Get-Date) -lt $until) {
            for ($i = 0; $i -lt $place.Count; $i++) {
                if ($placed[$i] -or $closed[$i]) { continue }
                if ($place[$i].HasExited) { $closed[$i] = $true; continue }
                $h = [KitLocalWin32]::MainWindow([uint32]$place[$i].Id)
                if ($h -eq [IntPtr]::Zero) { continue }
                Set-KitLocalSlotWindow $h $rects[$who[$i] - 1] $who[$i] $layout
                $placed[$i] = $true
            }
            Start-Sleep -Milliseconds 500
        }
    } catch { }
    return $games
}
